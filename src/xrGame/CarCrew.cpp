// LEWD vehicle crew: NPCs sitting on CCar seat bones.
//
// Same idea as the NPC stationary-MG path (CAI_Stalker::attach_Holder + CWeaponStatMgun::UpdateEx): the
// stalker's m_holder points at the car, so the stalker's own animation / sight / vision code already
// stays out of the way (see the HOLDERCUSTOM_NEW branches). The car keeps its own crew list, separate
// from Owner(), so the player can drive while NPCs sit in the other seats.
//
// Per frame (end of CCar::VisualUpdate, after the shell transform and the bones are current):
//   NPC XFORM = car XFORM * seat bone * seat offset, character controller parked there with no
//   collision and no gravity (the capsule would push the hull), seat idle anims played.
// Hidden seat: visual off, not collideable (bullets / explosions pass), not visible for AI.
// Death in the seat: the body is not moved, the ragdoll starts from the seated pose and takes the car's
// velocity at the seat. Optional "seatbelt": the pelvis is pulled to the seat point by a damped spring
// until the force it needs passes break_force (N).
// Hidden crew that die are put at their exit point and shown, so the body and loot can be reached.
// Car destroyed (CarExplode): every crew member is killed, credited to the car's killer / last hitter.
// crew_set_exit (2026-12-06, MT-LB #4: a seated pose put out by script stays seated for ~6 frames): a death while
// attached puts the body at the exit point, visible, in a death pose (switched without blending, bones recomputed)
// BEFORE the ragdoll is built, then gives it a small outward push: the ragdoll is never born in the seated pose.

// crew_set_dead_pose (2026-12-07, M163 #1-#3: belt and script forces could not keep a shot gunner's ragdoll on the gun):
// a death in that seat makes NO ragdoll. The car carries the body on the seat bone (turns with the turret) in the given
// motion, hits do not move it, the state is saved. crew_release_dead / the car's blast make the normal ragdoll from it.

#include "stdafx.h"
#include "Car.h"
#include "../Include/xrRender/Kinematics.h"
#include "../Include/xrRender/KinematicsAnimated.h"
#include "../xrphysics/PhysicsShell.h"
#include "level.h"
#include "script_game_object.h"
#include "CharacterPhysicsSupport.h"
#include "IKLimbsController.h"
#include "PHMovementControl.h"
#include "../xrphysics/PHCollideValidator.h"
#include "../xrphysics/icollidevalidator.h"
#include "../xrphysics/phCharacter.h"
#include "../xrphysics/iphworld.h"
#include "stalker_animation_manager.h"
#include "stalker_movement_manager_smart_cover.h"
#include "ai/stalker/ai_stalker.h"

static const u32 crew_belt_max_time = 120000; // ms a seatbelt holds at most
static const float crew_belt_omega = 9.f; // spring stiffness (rad/s)
static const float crew_belt_zeta = 0.8f; // damping ratio
static const float crew_belt_max_dist = 1.5f; // m pelvis off the seat point
static const u32 crew_ragdoll_group_min = 1500; // ms a seated-death ragdoll ignores its own car at least
static const u32 crew_belt_grace = 250; // ms a limit must be exceeded without a break before the belt lets go

struct SCrewBlast
{
	u32 until;
	Fvector center;
	bool logged;
	bool seat; // death in a seat (shot, not the car's blast): tight cap, the ragdoll spawns partly in the hull
};
static xr_map<u16, SCrewBlast>& crew_blasts()
{
	static xr_map<u16, SCrewBlast> m;
	return m;
}
static const u32 crew_blast_window = 2500; // ms after the kill

static CAI_Stalker* crew_stalker(CScriptGameObject* npc)
{
	return npc ? smart_cast<CAI_Stalker*>(&npc->object()) : nullptr;
}

static CAI_Stalker* crew_stalker_by_id(u16 id)
{
	CObject* o = Level().Objects.net_Find(id);
	return o ? smart_cast<CAI_Stalker*>(o) : nullptr;
}

CCar::SCrewSeat* CCar::crew_find(u16 npc_id)
{
	for (SCrewSeat& s : m_crew)
		if (s.npc_id == npc_id)
			return &s;
	return nullptr;
}

void CCar::crew_processing_check()
{
	const bool need = !m_crew.empty() || !m_crew_belts.empty() || !m_crew_holds.empty() || !m_crew_pose_blends.empty();
	if (need && !m_crew_processing)
	{
		processing_activate();
		m_crew_processing = true;
	}
	else if (!need && m_crew_processing)
	{
		processing_deactivate();
		m_crew_processing = false;
	}
}

void CCar::crew_seat_world(const SCrewSeat& s, Fmatrix& out)
{
	IKinematics* K = smart_cast<IKinematics*>(Visual());
	Fmatrix off;
	off.setHPB(s.off_hpb.x, s.off_hpb.y, s.off_hpb.z);
	off.translate_over(s.off_pos);
	Fmatrix seat;
	if (K && s.bone != BI_NONE)
		seat.mul_43(K->LL_GetTransform(s.bone), off);
	else
		seat.set(off);
	out.mul_43(XFORM(), seat);
}

static void crew_bone_world(CCar* car, u16 bone, Fmatrix& out)
{
	IKinematics* K = smart_cast<IKinematics*>(car->Visual());
	if (K && bone != BI_NONE)
		out.mul_43(car->XFORM(), K->LL_GetTransform(bone));
	else
		out.set(car->XFORM());
}

Fvector CCar::crew_point_vel(const Fvector& world_point)
{
	Fvector v;
	v.set(0.f, 0.f, 0.f);
	CPhysicsShell* P = PPhysicsShell();
	if (P && P->isActive())
	{
		CPhysicsElement* E = P->get_ElementByStoreOrder(0);
		if (E)
			E->GetPointVel(v, world_point);
	}
	return v;
}

Fvector CCar::crew_default_exit(const SCrewSeat& s)
{
	// 1.8 m out to the side the seat is on (left seats out left, right seats out right), seat height
	Fmatrix W;
	crew_seat_world(s, W);
	Fvector local;
	Fmatrix inv;
	inv.invert(XFORM());
	inv.transform_tiny(local, W.c);
	Fvector side = XFORM().i;
	side.y = 0.f;
	if (side.square_magnitude() < EPS)
		side.set(1.f, 0.f, 0.f);
	side.normalize();
	if (local.x < 0.f)
		side.invert();
	Fvector p;
	p.mad(W.c, side, 1.8f);
	return p;
}

void CCar::crew_apply_hidden(SCrewSeat& s, CAI_Stalker* npc, bool hide)
{
	if (hide == s.hidden_applied)
		return;
	if (hide)
	{
		s.was_visible_for_ai = !!(npc->SpatialComponent->spatial.type & STYPE_VISIBLEFORAI);
		npc->setVisible(FALSE);
		npc->setEnabled(FALSE); // not collideable: bullets and blast rays pass
		npc->SpatialComponent->spatial.type &= ~STYPE_VISIBLEFORAI;
	}
	else
	{
		npc->setVisible(TRUE);
		npc->setEnabled(TRUE);
		if (s.was_visible_for_ai)
			npc->SpatialComponent->spatial.type |= STYPE_VISIBLEFORAI;
	}
	s.hidden_applied = hide;
}

// take 14: the capsule, re-activated for a frame in a physics step, still pushed the hull (1.2 m jumps after the
// driver / commander seats were raised into the roof). Seated capsules now never collide with dynamic shells or
// other characters, whatever the pose, offset or activation state; the bits are restored on detach / death.
static void crew_capsule_nocollide(CCar::SCrewSeat& s, CAI_Stalker* npc, bool seated)
{
	CCharacterPhysicsSupport* cps = npc ? npc->character_physics_support() : nullptr;
	CPHMovementControl* mvm = cps ? cps->movement() : nullptr;
	CPHCharacter* ch = mvm ? mvm->PHCharacter() : nullptr;
	if (!ch)
		return;
	if (seated)
	{
		if (!s.capsule_cl_saved)
		{
			s.capsule_cl_bits = ch->collide_class_bits().get();
			s.capsule_cl_saved = true;
		}
		// = CPHCollideValidator::SetDynamicNotCollide + SetCharacterClassNotCollide, inline (those are not exported from xrPhysics)
		ch->collide_class_bits().set(CPHCollideValidator::cbNCClassDynamic | CPHCollideValidator::cbNCClassCharacter, TRUE);
	}
	else if (s.capsule_cl_saved)
	{
		ch->collide_class_bits().assign(s.capsule_cl_bits);
		s.capsule_cl_saved = false;
	}
}

void CCar::crew_place(SCrewSeat& s, CAI_Stalker* npc)
{
	Fmatrix W;
	crew_seat_world(s, W);
	npc->XFORM().set(W);

	CCharacterPhysicsSupport* cps = npc->character_physics_support();
	if (cps && cps->movement())
	{
		CPHMovementControl* mvm = cps->movement();
		// take 9: collision_disable only hides the capsule from OTHER objects' broadphase queries; the capsule's own
		// Collide still found the hull it sits in and pushed it (hull jumps at boarding, drag held the Tigr at 9 km/h).
		// Take 10: CPHObject Freeze fixed that (0.00 m lift, 125 km/h) but asserted in CPHWorld::Freeze (actor
		// detach_Vehicle -> ActivateBoxDynamic freezes the whole world, FreezeContent on an already frozen object).
		// Now: DisableCharacter = CPHObject::deactivate + dBodyDisable: out of the active list (no Collide, no step) and
		// no frozen flag, so world freezes never see it. Re-applied every frame (any Enable re-activates it), never
		// during a physics step. EnableCharacter again on detach.
		mvm->SetPosition(W.c);
		mvm->SetVelocity(Fvector().set(0.f, 0.f, 0.f));
		mvm->CollisionEnable(FALSE);
		if (mvm->CharacterExist() && !physics_world()->Processing())
			mvm->DisableCharacter();
		// the parked capsule is teleported every frame: the movement code reads that as crash speed and the stalker's
		// CMovementManager::apply_collision_hit killed seated crew at ~28 km/h (bench take 3). No contact damage on a seat.
		mvm->BlockDamageSet(4);
	}
	if (npc->g_Alive())
		crew_capsule_nocollide(s, npc, true);
}

// instant: no blend from the previous cycle (crew_set_anims on a seated NPC; MT-LB #4 measured the old pose 330 ms
// after a switch with the default mix-in)
void CCar::crew_animate(SCrewSeat& s, CAI_Stalker* npc, bool instant)
{
	IKinematicsAnimated* A = npc->Visual() ? npc->Visual()->dcast_PKinematicsAnimated() : nullptr;
	if (!A)
		return;

	if (npc->animation_movement_controlled())
		npc->destroy_anim_mov_ctrl();

	if (s.anim_body.size())
	{
		MotionID mid = A->ID_Cycle_Safe(s.anim_body);
		if (mid.valid() && !(mid == npc->animation().torso().animation()) /* slot + idx: an idx-only test skipped a same-idx motion of another omf */)
		{
			A->PlayCycle(mid, instant ? FALSE : TRUE);
			npc->animation().torso().animation(mid);
			npc->CStepManager::on_animation_start(MotionID(), nullptr);
		}
	}
	if (s.anim_legs.size())
	{
		MotionID mid = A->ID_Cycle_Safe(s.anim_legs);
		if (mid.valid() && !(mid == npc->animation().legs().animation()) /* slot + idx: an idx-only test skipped a same-idx motion of another omf */)
		{
			A->PlayCycle(mid, (instant && !s.anim_body.size()) ? FALSE : TRUE); // a no-mix legs cycle would stop the body one
			npc->animation().legs().animation(mid);
			npc->CStepManager::on_animation_start(MotionID(), nullptr);
		}
	}
	npc->movement().set_desired_direction(0);
}

static const u32 crew_die_exit_ms = 1500; // crew_detach_to_die: way out when the death never lands

void CCar::crew_update()
{
	if (m_crew.empty() && m_crew_belts.empty() && m_crew_holds.empty() && m_crew_pose_blends.empty())
		return;

	for (u32 i = 0; i < m_crew.size();)
	{
		SCrewSeat& s = m_crew[i];
		CAI_Stalker* npc = crew_stalker_by_id(s.npc_id);
		if (!npc || npc->Holder() != this)
		{
			// object gone without a detach (should not happen): drop the entry
			m_crew.erase(m_crew.begin() + i);
			continue;
		}
		if (npc->g_Alive() && s.die_exit)
		{
			if (Device.dwTimeGlobal > s.die_until)
			{
				// the death never landed: nobody stays frozen in a seat pose at the door
				Msg("! [LEWD crew] detach_to_die %d: still alive after %u ms, normal detach", npc->ID(), crew_die_exit_ms);
				s.die_exit = false;
				s.dying = false;
				if (CCharacterPhysicsSupport* cps = npc->character_physics_support())
					if (cps->ik_controller())
						cps->ik_controller()->lewd_off = false;
				npc->detach_Holder(); // erases m_crew[i]
				continue;
			}
			const bool diag = s.die_diag < 3;
			if (diag)
			{
				++s.die_diag;
				crew_die_exit_diag(s, npc, "wait_in");
			}
			crew_die_exit_place(s, npc, false);
			if (diag)
				crew_die_exit_diag(s, npc, "wait_out");
			++i;
			continue;
		}
		if (npc->g_Alive())
		{
			crew_apply_hidden(s, npc, s.hidden);
			crew_place(s, npc);
			crew_animate(s, npc);
		}
		++i;
	}

	crew_pose_blends_update(); // SKETCH: before the holds, so a release this frame hands the bones back first
	crew_holds_update(); // before the belts: a released body gets its belt entry here
	crew_belts_update();
	crew_processing_check();
}

CCar::SCrewHold* CCar::crew_hold_find(u16 npc_id)
{
	for (SCrewHold& h : m_crew_holds)
		if (h.seat.npc_id == npc_id)
			return &h;
	return nullptr;
}

static const u32 crew_dead_blend_ms = 300; // SKETCH 2026-12-13: owner card ~0.3 s fall into the dead pose; 0 = old snap
// play the dead pose; nothing else animates a dead stalker, so once per visual is enough
bool CCar::crew_dead_pose(CAI_Stalker* npc, const shared_str& anim, bool instant)
{
	IKinematicsAnimated* A = npc->Visual() ? npc->Visual()->dcast_PKinematicsAnimated() : nullptr;
	IKinematics* K = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr;
	if (!A || !K || !anim.size())
		return false;
	MotionID mid = A->ID_Cycle_Safe(anim);
	if (!mid.valid())
		return false;
	if (npc->animation_movement_controlled())
		npc->destroy_anim_mov_ctrl();
	// SKETCH: the last living frame, taken BEFORE the callbacks are reset, so the head/spine look-at turn is in it too
	const bool blend = !instant && crew_dead_blend_ms > 0;
	xr_vector<Fmatrix> from;
	if (blend)
	{
		crew_pose_snapshot(K, from);
		// diagnostic for the M163 #4 snap: what the engine still had playing when he died
		u32 cycles = 0;
		for (u16 part = 0; part < MAX_PARTS; ++part)
			cycles += A->LL_PartBlendsCount(part);
		Msg("[LEWD crew] dead pose %d: %u cycle blends at death, blending %u ms from the living frame", npc->ID(), cycles,
		    crew_dead_blend_ms);
	}
	// aiming / look-at callbacks would turn the spine and head of the dead body (the ragdoll resets them all too)
	for (u16 i = 0; i < K->LL_BoneCount(); ++i)
		K->LL_GetBoneInstance(i).reset_callback();
	// no engine mixing any more: M163 #4 (2026-12-13) showed a 1-frame snap with PlayCycle(mid, TRUE). The fall is our
	// bone callback blend now, which does not depend on what cycles were left playing
	A->PlayCycle(mid, FALSE);
	K->CalculateBones_Invalidate();
	if (blend)
		crew_pose_blend_begin(npc, K, from);
	if (instant)
		K->CalculateBones(TRUE);
	return true;
}

// ---- SKETCH 2026-12-13: blend from the living frame into the dead pose (not built, not tested) ----------------------

// model-space bone transforms of the last calculated frame -> local to each parent
void CCar::crew_pose_snapshot(IKinematics* K, xr_vector<Fmatrix>& from)
{
	const u16 n = K->LL_BoneCount();
	from.resize(n);
	for (u16 i = 0; i < n; ++i)
	{
		const Fmatrix& M = K->LL_GetTransform(i);
		const u16 par = K->LL_GetData(i).GetParentID();
		if (i == K->LL_GetBoneRoot() || par == BI_NONE)
		{
			from[i].set(M);
			continue;
		}
		Fmatrix Pi;
		Pi.invert(K->LL_GetTransform(par));
		from[i].mul_43(Pi, M);
	}
}

// runs after the bone's dead-pose matrix is built and BEFORE its children (CKinematics::CLBone), so the parent's
// matrix read here is already the blended one: blending in local space keeps the hierarchy (no stretched limbs)
void _BCL CCar::crew_pose_blend_cb(CBoneInstance* B)
{
	SCrewPoseBlendBone* p = (SCrewPoseBlendBone*)B->callback_param();
	SCrewPoseBlend& b = *p->owner;
	float w = float(Device.dwTimeGlobal - b.t0) / float(b.dur);
	clamp(w, 0.f, 1.f);
	w = w * w * (3.f - 2.f * w); // ease in and out: no visible start or stop
	const u16 par = b.K->LL_GetData(p->bone).GetParentID();
	Fmatrix P;
	P.identity();
	Fmatrix L = B->mTransform; // the dead pose, model space
	if (p->bone != b.K->LL_GetBoneRoot() && par != BI_NONE)
	{
		P.set(b.K->LL_GetTransform(par));
		Fmatrix Pi;
		Pi.invert(P);
		L.mul_43(Pi, B->mTransform);
	}
	const Fmatrix& F = b.from[p->bone];
	Fquaternion qf, qd, q;
	qf.set(F);
	qd.set(L);
	q.slerp(qf, qd, w);
	Fvector t;
	t.lerp(F.c, L.c, w);
	Fmatrix R;
	R.mk_xform(q, t);
	B->mTransform.mul_43(P, R);
}

void CCar::crew_pose_blend_begin(CAI_Stalker* npc, IKinematics* K, xr_vector<Fmatrix>& from)
{
	crew_pose_blends_drop_npc(npc->ID(), true);
	SCrewPoseBlend* b = xr_new<SCrewPoseBlend>();
	b->npc_id = npc->ID();
	b->visual = npc->Visual();
	b->K = K;
	b->t0 = Device.dwTimeGlobal;
	b->dur = crew_dead_blend_ms;
	b->from.swap(from);
	const u16 n = K->LL_BoneCount();
	b->bones.resize(n);
	for (u16 i = 0; i < n; ++i)
	{
		b->bones[i].owner = b;
		b->bones[i].bone = i;
		K->LL_GetBoneInstance(i).set_callback(bctCustom, crew_pose_blend_cb, &b->bones[i], FALSE);
	}
	m_crew_pose_blends.push_back(b);
	crew_processing_check();
}

// touch_bones = false when the visual may be gone or replaced: never write callbacks into a destroyed kinematics
void CCar::crew_pose_blend_drop(u32 i, bool touch_bones)
{
	SCrewPoseBlend* b = m_crew_pose_blends[i];
	if (touch_bones)
		for (u16 j = 0; j < b->K->LL_BoneCount(); ++j)
		{
			CBoneInstance& B = b->K->LL_GetBoneInstance(j);
			if (B.callback() == crew_pose_blend_cb) // the ragdoll (ActivateShell) puts its own callbacks: leave those
				B.reset_callback();
		}
	xr_delete(b);
	m_crew_pose_blends.erase(m_crew_pose_blends.begin() + i);
}

void CCar::crew_pose_blends_drop_npc(u16 npc_id, bool touch_bones)
{
	for (u32 i = 0; i < m_crew_pose_blends.size();)
		if (m_crew_pose_blends[i]->npc_id == npc_id)
			crew_pose_blend_drop(i, touch_bones);
		else
			++i;
}

void CCar::crew_pose_blends_update()
{
	for (u32 i = 0; i < m_crew_pose_blends.size();)
	{
		SCrewPoseBlend* b = m_crew_pose_blends[i];
		CAI_Stalker* npc = crew_stalker_by_id(b->npc_id);
		if (!npc || npc->Visual() != b->visual)
		{
			crew_pose_blend_drop(i, false);
			continue;
		}
		// done, or the ragdoll is being made: hand the bones back (the held cycle alone gives the same end pose)
		CCharacterPhysicsSupport* cps = npc->character_physics_support();
		if (Device.dwTimeGlobal >= b->t0 + b->dur + 100 || !cps || !cps->dead_held())
		{
			crew_pose_blend_drop(i, true);
			continue;
		}
		++i;
	}
}
// ---- end SKETCH --------------------------------------------------------------------------------------------------

void CCar::crew_holds_update()
{
	for (u32 i = 0; i < m_crew_holds.size();)
	{
		SCrewHold& h = m_crew_holds[i];
		CAI_Stalker* npc = crew_stalker_by_id(h.seat.npc_id);
		CCharacterPhysicsSupport* cps = npc ? npc->character_physics_support() : nullptr;
		if (!cps || npc->g_Alive())
		{
			m_crew_holds.erase(m_crew_holds.begin() + i);
			continue;
		}
		if (!cps->dead_held())
		{
			// the ragdoll exists: the car's velocity at the seat, and it ignores its own car for a moment (1 N belt =
			// the same short group window as a living gunner thrown at the blast)
			SCrewBelt b;
			b.npc_id = h.seat.npc_id;
			b.bone = h.seat.bone;
			b.off_pos = h.seat.off_pos;
			b.break_force = b_exploded ? 0.f : 1.f;
			b.until = Device.dwTimeGlobal + 2000;
			b.vel_applied = false;
			b.over_since = 0;
			b.anchor_set = false;
			b.anchor.set(0.f, 0.f, 0.f);
			b.grouped = false;
			b.grouped_at = 0;
			b.out_vel_set = false;
			b.out_vel.set(0.f, 0.f, 0.f);
			m_crew_belts.push_back(b);
			m_crew_holds.erase(m_crew_holds.begin() + i);
			continue;
		}
		if (npc->Visual() != h.visual)
		{
			h.visual = npc->Visual();
			if (!crew_dead_pose(npc, h.seat.dead_anim, true))
			{
				Msg("! [LEWD crew] held body %d: no cycle '%s' on the new visual, released", h.seat.npc_id, h.seat.dead_anim.c_str());
				h.releasing = true;
			}
		}
		crew_place(h.seat, npc);
		cps->dead_hold_keep();
		if (h.releasing)
			cps->dead_hold_release();
		++i;
	}
}

void CCar::crew_belts_update()
{
	for (u32 i = 0; i < m_crew_belts.size();)
	{
		SCrewBelt& b = m_crew_belts[i];
		const u32 now = Device.dwTimeGlobal;
		LPCSTR why = nullptr;
		bool drop = now > b.until;
		if (drop)
			why = "time limit";
		CAI_Stalker* npc = drop ? nullptr : crew_stalker_by_id(b.npc_id);
		if (!drop && !npc)
		{
			drop = true;
			why = "body gone";
		}
		CPhysicsShell* body = npc ? npc->PPhysicsShell() : nullptr;
		if (!drop && body && body->isActive() && !b.vel_applied)
		{
			// the ragdoll may be made a frame after Die(): give it the car's velocity at the seat once it exists
			if (b.out_vel_set)
				body->set_LinearVel(b.out_vel);
			else
			{
				SCrewSeat tmp0;
				tmp0.bone = b.bone;
				tmp0.off_pos = b.off_pos;
				tmp0.off_hpb.set(0.f, 0.f, 0.f);
				Fmatrix W0;
				crew_seat_world(tmp0, W0);
				body->set_LinearVel(crew_point_vel(W0.c));
			}
			b.vel_applied = true;
			if (b.break_force <= 0.f)
				drop = true; // velocity only, no belt: nothing to log
		}
		if (!drop && body && body->isActive() && b.break_force > 0.f && !b.grouped)
		{
			CPhysicsShell* car = PPhysicsShell();
			if (car)
			{
				if (!car->IsGroupObject())
					car->RegisterToCLGroup(RegisterGroup());
				body->RegisterToCLGroup(car->GetCLGroup());
				b.grouped = true;
				b.grouped_at = now;
				Msg("[LEWD crew] seated death %d: ragdoll ignores its car while the belt holds (min %u ms)", b.npc_id,
				    crew_ragdoll_group_min);
			}
		}
		if (!drop && body && body->isActive() && b.break_force > 0.f)
		{
			CPhysicsElement* pel = body->get_Element("bip01_pelvis");
			if (!pel)
				pel = body->get_ElementByStoreOrder(0);
			if (pel)
			{
				Fmatrix W;
				if (b.anchor_set)
				{
					// hold the pelvis where it was at death, carried with the seat bone
					Fmatrix BW;
					crew_bone_world(this, b.bone, BW);
					W.identity();
					BW.transform_tiny(W.c, b.anchor);
				}
				else
				{
					SCrewSeat tmp;
					tmp.bone = b.bone;
					tmp.off_pos = b.off_pos;
					tmp.off_hpb.set(0.f, 0.f, 0.f);
					crew_seat_world(tmp, W);
				}

				Fvector pos = pel->mass_Center();
				Fvector v_el, v_car;
				pel->GetPointVel(v_el, pos);
				v_car = crew_point_vel(W.c);

				Fvector d, dv, a;
				d.sub(W.c, pos);
				dv.sub(v_car, v_el);
				a.mul(d, crew_belt_omega * crew_belt_omega);
				a.mad(dv, 2.f * crew_belt_zeta * crew_belt_omega);
				Fvector F;
				F.mul(a, body->getMass());
				const float fm = F.magnitude(), dm = d.magnitude();
				const bool over = fm > b.break_force || dm > crew_belt_max_dist;
				if (!over)
					b.over_since = 0;
				else if (!b.over_since)
					b.over_since = now;
				if (over && now - b.over_since >= crew_belt_grace)
				{
					drop = true;
					why = dm > crew_belt_max_dist ? "distance" : "force";
					Msg("[LEWD crew] seatbelt %d released: %s for %u ms (force %.0f N of %.0f, pelvis %.2f m off the seat)",
					    b.npc_id, why, now - b.over_since, fm, b.break_force, dm);
					why = nullptr; // logged here with the numbers
				}
				else
				{
					// a one-frame spike (hit, bump) does not tear the belt: hold with at most break_force meanwhile
					if (fm > b.break_force)
						F.mul(b.break_force / fm);
					pel->applyForce(F.x, F.y, F.z);
				}
			}
		}
		if (drop)
		{
			if (why && b.break_force > 0.f)
				Msg("[LEWD crew] seatbelt %d released: %s", b.npc_id, why);
			if (b.grouped && !body)
			{
				CAI_Stalker* n2 = crew_stalker_by_id(b.npc_id); // time-limit drops skip the lookup above
				body = n2 ? n2->PPhysicsShell() : nullptr;
			}
			if (b.grouped && body && now < b.grouped_at + crew_ragdoll_group_min)
			{
				// belt gone, but the launch window still runs: no spring, still ignoring the car
				b.break_force = 0.f;
				b.until = b.grouped_at + crew_ragdoll_group_min;
				++i;
				continue;
			}
			if (b.grouped && body)
			{
				body->collide_class_bits().set(CPHCollideValidator::cbNCGroupObject, FALSE); // collides with the car again
				Msg("[LEWD crew] seated death %d: ragdoll collides with its car again", b.npc_id);
			}
			m_crew_belts.erase(m_crew_belts.begin() + i);
			continue;
		}
		++i;
	}
}

bool CCar::crew_attach(CScriptGameObject* npc_obj, LPCSTR seat_bone, LPCSTR anim_body, LPCSTR anim_legs, bool hidden)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	if (!npc || !npc->g_Alive() || npc->Holder())
		return false;
	if (CPHDestroyable::Destroyed() || b_exploded || !g_Alive())
		return false;
	if (crew_find(npc->ID()))
		return false;

	IKinematics* K = smart_cast<IKinematics*>(Visual());
	u16 bone = BI_NONE;
	if (K && seat_bone && *seat_bone)
	{
		bone = K->LL_BoneID(seat_bone);
		if (bone == BI_NONE)
		{
			Msg("! [LEWD crew] %s: no seat bone '%s'", cName().c_str(), seat_bone);
			return false;
		}
	}

	SCrewSeat s;
	s.npc_id = npc->ID();
	s.bone = bone;
	s.bone_name = seat_bone ? seat_bone : "";
	s.off_pos.set(0.f, 0.f, 0.f);
	s.off_hpb.set(0.f, 0.f, 0.f);
	s.anim_body = anim_body ? anim_body : "";
	s.anim_legs = anim_legs ? anim_legs : "";
	s.hidden = hidden;
	s.hidden_applied = false;
	s.was_visible_for_ai = true;
	s.exit_set = false;
	s.exit_pos.set(0.f, 0.f, 0.f);
	s.dying = false;
	s.belt_force = 0.f;
	s.capsule_cl_bits = 0;
	s.capsule_cl_saved = false;
	s.exit_death = false;
	s.exit_anim = "";
	s.exit_speed = 0.f;
	s.dead_anim = "";

	if (!npc->attach_Crew(this))
		return false;

	m_crew.push_back(s);
	SCrewSeat& ns = m_crew.back();

	// the capsule stays parked on the seat: no collision with the hull, no gravity
	CCharacterPhysicsSupport* cps = npc->character_physics_support();
	if (cps && cps->movement())
	{
		cps->movement()->CollisionEnable(FALSE);
		cps->movement()->SetApplyGravity(FALSE);
	}
	crew_apply_hidden(ns, npc, ns.hidden);
	crew_place(ns, npc);
	crew_animate(ns, npc);
	crew_processing_check();
	return true;
}

bool CCar::crew_detach(CScriptGameObject* npc_obj, const Fvector& exit_pos)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->exit_set = true;
	s->exit_pos = exit_pos;
	npc->detach_Holder(); // -> crew_on_npc_detach
	return true;
}

// script path for crew killed at the exit (lewd_aw_crew): CEntity::KillEntity only sends GE_DIE, the death lands a frame
// later. A plain living detach stood the NPC up for that frame (awmt4). Here he stays on the seat list (m_holder keeps the
// stalker's own animation / XFORM code aside) at the exit point in his seat pose until Die(); then the exit-death path
// builds the ragdoll there.
bool CCar::crew_detach_to_die(CScriptGameObject* npc_obj, const Fvector& exit_pos)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s || !npc->g_Alive())
		return false;
	s->exit_set = true;
	s->exit_pos = exit_pos;
	s->die_exit = true;
	s->die_until = Device.dwTimeGlobal + crew_die_exit_ms;
	s->dying = true; // no dead pose / hold for this death
	crew_die_exit_diag(*s, npc, "pre");
	crew_die_exit_place(*s, npc, true);
	crew_die_exit_diag(*s, npc, "call");
	return true;
}

void CCar::crew_die_exit_place(SCrewSeat& s, CAI_Stalker* npc, bool bones)
{
	crew_apply_hidden(s, npc, false);
	Fmatrix M;
	M.setHPB(npc->XFORM().k.getH(), 0.f, 0.f);
	M.translate_over(s.exit_pos);
	npc->XFORM().set(M);
	CCharacterPhysicsSupport* cps = npc->character_physics_support();
	if (cps && cps->movement())
		cps->movement()->SetPosition(s.exit_pos);
	// no foot IK on the seat pose at the exit: it pulled the seated feet to the ground and stretched the legs. Set again
	// each frame (a visual change makes a new controller); the ragdoll skips IK anyway, the 1.5 s way out turns it back on
	if (cps && cps->ik_controller())
		cps->ik_controller()->lewd_off = true;
	// awmt7: aboard the pelvis is 0.07-0.17 m above the lower foot, in the waiting frame it was 0.25-0.61 m (half stretched).
	// A hidden seat gets its cycles with mixing while invisible and an invisible visual is never animated, and the legs
	// cycle is always played mixed, so the seat cycles can sit at a low weight under the stalker's old stand blends. On the
	// first placement (bones) both seat cycles are played again WITHOUT mixing (legs first, so the body one is not stopped
	// by it), and on every frame of the wait they are held at full weight, so the last living frame is the seat pose.
	IKinematicsAnimated* A = npc->Visual() ? npc->Visual()->dcast_PKinematicsAnimated() : nullptr;
	MotionID body, legs;
	if (A && s.anim_body.size())
		body = A->ID_Cycle_Safe(s.anim_body);
	if (A && s.anim_legs.size())
		legs = A->ID_Cycle_Safe(s.anim_legs);
	if (A && bones)
	{
		if (npc->animation_movement_controlled())
			npc->destroy_anim_mov_ctrl();
		if (legs.valid())
		{
			A->PlayCycle(legs, FALSE);
			npc->animation().legs().animation(legs);
		}
		if (body.valid())
		{
			A->PlayCycle(body, FALSE);
			npc->animation().torso().animation(body);
		}
	}
	else if (!A)
		crew_animate(s, npc, false);
	if (A && (body.valid() || legs.valid()))
	{
		struct full : public IterateBlendsCallback
		{
			MotionID body, legs;
			bool both = false;
			void operator()(CBlend& B) override
			{
				if ((body.valid() && B.motionID == body) || (legs.valid() && B.motionID == legs))
					B.blendAmount = B.blendPower; // full weight now, no fade-in
				else if (both)
					B.blendAmount = 0.f; // body + legs cover the whole skeleton: leftovers (stand, idle) have no say
			}
		} cb;
		cb.body = body;
		cb.legs = legs;
		cb.both = body.valid() && legs.valid();
		A->LL_IterateBlends(cb);
	}
	if (!bones)
		return;
	if (IKinematics* K = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr)
	{
		K->CalculateBones_Invalidate();
		K->CalculateBones(TRUE);
	}
}

// DIAG (bench only): what the body is made of in the frames around crew_detach_to_die. One line per call, < 1 KB.
void CCar::crew_die_exit_diag(SCrewSeat& s, CAI_Stalker* npc, LPCSTR tag)
{
	IKinematics* K = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr;
	IKinematicsAnimated* A = npc->Visual() ? npc->Visual()->dcast_PKinematicsAnimated() : nullptr;
	if (!K)
		return;
	Fmatrix W;
	crew_seat_world(s, W);
	float wh, wp, wb, xh, xp, xb;
	W.getHPB(wh, wp, wb);
	npc->XFORM().getHPB(xh, xp, xb);
	string1024 b;
	int n = xr_sprintf(b, "[LEWD crew] DIAG %s %d f%u: seatW hpb %.0f %.0f %.0f y %.2f | xform hpb %.0f %.0f %.0f y %.2f | bones obj y/z:",
	    tag, npc->ID(), Device.dwFrame, rad2deg(wh), rad2deg(wp), rad2deg(wb), W.c.y, rad2deg(xh), rad2deg(xp), rad2deg(xb),
	    npc->XFORM().c.y);
	LPCSTR names[] = {"bip01_pelvis", "bip01_l_foot", "bip01_r_foot", "bip01_head"};
	LPCSTR shorts[] = {"pel", "lf", "rf", "head"};
	for (int i = 0; i < 4; ++i)
	{
		const u16 id = K->LL_BoneID(names[i]);
		if (id == BI_NONE)
			continue;
		const Fvector& p = K->LL_GetTransform(id).c;
		Fvector w;
		npc->XFORM().transform_tiny(w, p);
		n += xr_sprintf(b + n, sizeof(b) - n, " %s %.2f/%.2f w%.2f", shorts[i], p.y, p.z, w.y);
	}
	CCharacterPhysicsSupport* cps = npc->character_physics_support();
	n += xr_sprintf(b + n, sizeof(b) - n, " | ik %s%s | blends:", cps && cps->ik_controller() ? "on" : "none",
	    cps && cps->ik_controller() && cps->ik_controller()->lewd_off ? "(off)" : "");
	if (A)
	{
		struct lst : public IterateBlendsCallback
		{
			char* b; int* n; int cnt = 0; MotionID body, legs;
			void operator()(CBlend& B) override
			{
				if (cnt++ >= 10 || *n > 900)
					return;
				LPCSTR who = B.motionID == body ? "B" : (B.motionID == legs ? "L" : "-");
				*n += xr_sprintf(b + *n, 1024 - *n, " %s%u:%u p%u a%.2f/%.2f t%.2f/%.2f", who, B.motionID.slot, B.motionID.idx,
				    B.bone_or_part, B.blendAmount, B.blendPower, B.timeCurrent, B.timeTotal);
			}
		} l;
		l.b = b; l.n = &n;
		if (s.anim_body.size()) l.body = A->ID_Cycle_Safe(s.anim_body);
		if (s.anim_legs.size()) l.legs = A->ID_Cycle_Safe(s.anim_legs);
		A->LL_IterateBlends(l);
	}
	Msg("%s", b);
}

bool CCar::crew_detach_default(CScriptGameObject* npc_obj)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	if (!npc || !crew_find(npc->ID()))
		return false;
	npc->detach_Holder();
	return true;
}

bool CCar::crew_set_offset(CScriptGameObject* npc_obj, const Fvector& pos, const Fvector& hpb_deg)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->off_pos = pos;
	s->off_hpb.set(deg2rad(hpb_deg.x), deg2rad(hpb_deg.y), deg2rad(hpb_deg.z));
	if (npc->g_Alive())
		crew_place(*s, npc);
	return true;
}

bool CCar::crew_set_hidden(CScriptGameObject* npc_obj, bool hidden)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->hidden = hidden;
	if (npc->g_Alive())
		crew_apply_hidden(*s, npc, hidden);
	return true;
}

bool CCar::crew_set_anims(CScriptGameObject* npc_obj, LPCSTR anim_body, LPCSTR anim_legs)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->anim_body = anim_body ? anim_body : "";
	s->anim_legs = anim_legs ? anim_legs : "";
	if (npc->g_Alive())
	{
		crew_animate(*s, npc, true);
		IKinematics* K = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr;
		if (K)
		{
			K->CalculateBones_Invalidate();
			K->CalculateBones(TRUE);
		}
	}
	return true;
}

bool CCar::crew_seatbelt(CScriptGameObject* npc_obj, float break_force)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->belt_force = break_force > 0.f ? break_force : 0.f;
	return true;
}

bool CCar::crew_set_exit(CScriptGameObject* npc_obj, const Fvector& exit_pos, LPCSTR death_anim, float out_speed)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->exit_set = true;
	s->exit_pos = exit_pos;
	s->exit_death = true;
	s->exit_anim = death_anim ? death_anim : "";
	s->exit_speed = out_speed > 0.f ? out_speed : 0.f;
	return true;
}

// a death in this seat holds the body in 'anim' instead of making a ragdoll ("" = off)
bool CCar::crew_set_dead_pose(CScriptGameObject* npc_obj, LPCSTR anim)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewSeat* s = npc ? crew_find(npc->ID()) : nullptr;
	if (!s)
		return false;
	s->dead_anim = anim ? anim : "";
	return true;
}

// after a load / offline -> online: take a body that was saved while held (no ragdoll yet) back into its seat
bool CCar::crew_hold_dead(CScriptGameObject* npc_obj, LPCSTR seat_bone, LPCSTR anim, const Fvector& pos, const Fvector& hpb_deg)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	CCharacterPhysicsSupport* cps = npc ? npc->character_physics_support() : nullptr;
	if (!cps || npc->g_Alive() || !cps->dead_held())
		return false;
	if (crew_hold_find(npc->ID()))
		return true;
	if (CPHDestroyable::Destroyed() || b_exploded || !g_Alive())
		return false;
	IKinematics* K = smart_cast<IKinematics*>(Visual());
	const u16 bone = K && seat_bone && *seat_bone ? K->LL_BoneID(seat_bone) : BI_NONE;
	if (bone == BI_NONE)
	{
		Msg("! [LEWD crew] %s: no seat bone '%s'", cName().c_str(), seat_bone ? seat_bone : "");
		return false;
	}
	SCrewHold h;
	SCrewSeat& s = h.seat;
	s.npc_id = npc->ID();
	s.bone = bone;
	s.bone_name = seat_bone;
	s.off_pos = pos;
	s.off_hpb.set(deg2rad(hpb_deg.x), deg2rad(hpb_deg.y), deg2rad(hpb_deg.z));
	s.anim_body = "";
	s.anim_legs = "";
	s.hidden = false;
	s.hidden_applied = false;
	s.was_visible_for_ai = true;
	s.exit_set = false;
	s.exit_pos.set(0.f, 0.f, 0.f);
	s.dying = false;
	s.belt_force = 0.f;
	s.capsule_cl_bits = 0;
	s.capsule_cl_saved = false;
	s.exit_death = false;
	s.exit_anim = "";
	s.exit_speed = 0.f;
	s.dead_anim = anim ? anim : "";
	h.visual = npc->Visual();
	h.releasing = false;
	crew_place(s, npc);
	if (!crew_dead_pose(npc, s.dead_anim, true))
	{
		Msg("! [LEWD crew] held body %d: no cycle '%s'", npc->ID(), s.dead_anim.c_str());
		return false; // the grace time makes the ragdoll
	}
	cps->dead_hold_keep();
	m_crew_holds.push_back(h);
	crew_processing_check();
	Msg("[LEWD crew] dead body %d back in seat '%s', pose '%s'", npc->ID(), seat_bone, s.dead_anim.c_str());
	return true;
}

// the ragdoll is made at the body's next update, from the held pose
bool CCar::crew_release_dead(CScriptGameObject* npc_obj)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	SCrewHold* h = npc ? crew_hold_find(npc->ID()) : nullptr;
	if (!h)
		return false;
	h->releasing = true;
	npc->character_physics_support()->dead_hold_release();
	return true;
}

bool CCar::crew_dead_held(CScriptGameObject* npc_obj)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	return npc && crew_hold_find(npc->ID());
}

bool CCar::crew_has(CScriptGameObject* npc_obj)
{
	CAI_Stalker* npc = crew_stalker(npc_obj);
	return npc && crew_find(npc->ID());
}

void CCar::crew_on_npc_before_die(CAI_Stalker* npc)
{
	SCrewSeat* s = crew_find(npc->ID());
	if (!s)
		return;
	if (s->die_exit)
	{
		// crew_detach_to_die: the ragdoll is built in this Die() from the seat pose at the exit point
		crew_die_exit_diag(*s, npc, "die_in");
		crew_die_exit_place(*s, npc, true);
		crew_die_exit_diag(*s, npc, "die_out");
		Msg("[LEWD crew] detach_to_die %d: died at the exit point in the seat pose", npc->ID());
		return;
	}
	// (take 10 freeze removed: a deactivated character is destroyed normally when the ragdoll is made)
	if (s->hidden || s->exit_death)
	{
		// hidden crew / crew_set_exit: the body comes out at the exit point (a ragdoll inside the hull would fight it).
		// Shown BEFORE the ragdoll is built (BMP-3 #5: a ragdoll made from hidden bones)
		Fvector p = s->exit_set ? s->exit_pos : crew_default_exit(*s);
		crew_apply_hidden(*s, npc, false);
		Fmatrix M;
		M.setHPB(npc->XFORM().k.getH(), 0.f, 0.f);
		M.translate_over(p);
		npc->XFORM().set(M);
		CCharacterPhysicsSupport* cps = npc->character_physics_support();
		if (cps && cps->movement())
			cps->movement()->SetPosition(p);
		if (s->exit_death)
		{
			// the ragdoll is built in this Die() from the current bones (in_Die -> ActivateShell, no pending hit for a
			// script kill): pose it now, without blending, and recompute the bones at the new XFORM
			IKinematicsAnimated* A = npc->Visual() ? npc->Visual()->dcast_PKinematicsAnimated() : nullptr;
			IKinematics* K = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr;
			bool posed = false;
			if (A && s->exit_anim.size())
			{
				// any motion of the visual (death clips such as ragdoll_inertion_front_0 are not all cycles: the engine's
				// death_anims resolves them with LL_MotionID too), played without blending and jumped to its LAST frame,
				// so the ragdoll is built lying (BMP-3 #12: norm_dead_stop_0 is a standing pose)
				MotionID mid = A->ID_Cycle_Safe(s->exit_anim);
				if (!mid.valid())
					mid = A->LL_MotionID(s->exit_anim.c_str());
				if (mid.valid())
				{
					A->PlayCycle(mid, FALSE);
					struct to_end : public IterateBlendsCallback
					{
						MotionID m;
						u32 n = 0;
						void operator()(CBlend& B) override
						{
							if (!(B.motionID == m))
								return;
							B.timeCurrent = B.timeTotal > 0.05f ? B.timeTotal - 0.034f : 0.f; // one frame before the end
							B.blendAmount = B.blendPower;
							++n;
						}
					} cb;
					cb.m = mid;
					A->LL_IterateBlends(cb);
					npc->animation().torso().animation(mid);
					posed = cb.n > 0;
					if (!posed)
						Msg("! [LEWD crew] exit death %d: '%s' found but no blend to move to its end", npc->ID(), s->exit_anim.c_str());
				}
				else
					Msg("! [LEWD crew] exit death %d: no cycle '%s', seated pose kept", npc->ID(), s->exit_anim.c_str());
			}
			if (K)
			{
				K->CalculateBones_Invalidate();
				K->CalculateBones(TRUE);
			}
			float pel_h = -1.f, pel_d = -1.f;
			const u16 pb = K ? K->LL_BoneID("bip01_pelvis") : BI_NONE;
			if (pb != BI_NONE)
			{
				Fvector pw;
				npc->XFORM().transform_tiny(pw, K->LL_GetTransform(pb).c);
				pel_h = pw.y - p.y;
				pel_d = Fvector().set(pw.x - p.x, 0.f, pw.z - p.z).magnitude();
			}
			Msg("[LEWD crew] exit death %d: body at (%.2f %.2f %.2f), pose %s%s, pelvis %.2f m up / %.2f m out, push %.1f m/s",
			    npc->ID(), p.x, p.y, p.z, posed ? s->exit_anim.c_str() : "seated", posed ? " (last frame)" : "", pel_h, pel_d,
			    s->exit_speed);
		}
	}
	else
	{
		// final seat transform for the ragdoll
		crew_place(*s, npc);
		// crew_set_dead_pose: no ragdoll in this Die() (in_Die returns while held). Not for the car's own blast
		CCharacterPhysicsSupport* cps = npc->character_physics_support();
		if (s->dead_anim.size() && !s->dying && !b_exploded && cps && !cps->physics_shell())
		{
			if (crew_dead_pose(npc, s->dead_anim, false))
				cps->dead_hold_begin();
			else
				Msg("! [LEWD crew] dead pose %d: no cycle '%s', ragdoll as usual", npc->ID(), s->dead_anim.c_str());
		}
	}
}

void CCar::crew_on_npc_detach(CAI_Stalker* npc)
{
	SCrewSeat* sp = crew_find(npc->ID());
	if (!sp)
		return;
	SCrewSeat s = *sp;
	m_crew.erase(m_crew.begin() + (sp - &m_crew.front()));
	if (!npc->g_Alive() && npc->character_physics_support() && npc->character_physics_support()->dead_held())
	{
		// shot in a seat with a dead pose: the capsule stays parked and the car goes on carrying him
		SCrewHold h;
		h.seat = s;
		h.visual = npc->Visual();
		h.releasing = false;
		m_crew_holds.push_back(h);
		crew_processing_check();
		Msg("[LEWD crew] dead body %d held in seat '%s', pose '%s'", s.npc_id, s.bone_name.c_str(), s.dead_anim.c_str());
		return;
	}
	crew_capsule_nocollide(s, npc, false); // exit or death: the capsule collides normally again

	CCharacterPhysicsSupport* cps = npc->character_physics_support();
	CPHMovementControl* mvm = cps ? cps->movement() : nullptr;
	if (!npc->g_Alive() && s.die_exit && s.exit_speed <= 0.f)
	{
		// crew_detach_to_die with no exit push: the script throws the body itself (lewd_aw_crew topple, 250 ms) - no seat
		// death launch cap and no velocity set on the ragdoll's first frame
		crew_processing_check();
		return;
	}
	if (!npc->g_Alive())
	{
		if (crew_blasts().find(s.npc_id) == crew_blasts().end())
		{
			Fmatrix SW;
			crew_seat_world(s, SW);
			SCrewBlast bl;
			bl.until = Device.dwTimeGlobal + 1500;
			bl.center = SW.c;
			bl.logged = false;
			bl.seat = true;
			crew_blasts()[s.npc_id] = bl;
		}
		if (s.exit_death || s.die_exit)
		{
			// crew_set_exit / crew_detach_to_die: ragdoll at the exit point, pushed outward from the seat (horizontal) + a little up
			Fmatrix SW;
			crew_seat_world(s, SW);
			Fvector out;
			out.sub(npc->Position(), SW.c);
			out.y = 0.f;
			if (out.square_magnitude() < EPS)
				out.set(XFORM().i.x, 0.f, XFORM().i.z);
			if (out.square_magnitude() < EPS)
				out.set(1.f, 0.f, 0.f);
			out.normalize();
			SCrewBelt b;
			b.npc_id = s.npc_id;
			b.bone = s.bone;
			b.off_pos = s.off_pos;
			b.break_force = 0.f;
			b.until = Device.dwTimeGlobal + 2000;
			b.vel_applied = false;
			b.over_since = 0;
			b.anchor_set = false;
			b.anchor.set(0.f, 0.f, 0.f);
			b.grouped = false;
			b.grouped_at = 0;
			b.out_vel_set = true;
			b.out_vel.mul(out, s.exit_speed);
			b.out_vel.y = 0.3f * s.exit_speed;
			m_crew_belts.push_back(b);
			crew_processing_check();
			return;
		}
		// dead in the seat: body stays, ragdoll moves on with the car
		if (!s.hidden)
		{
			// velocity on the ragdoll's first frame, plus the seatbelt spring when one is set (not after the blast)
			SCrewBelt b;
			b.npc_id = s.npc_id;
			b.bone = s.bone;
			b.off_pos = s.off_pos;
			b.break_force = b_exploded ? 0.f : s.belt_force;
			b.until = Device.dwTimeGlobal + (b.break_force > 0.f ? crew_belt_max_time : 2000);
			b.vel_applied = false;
			b.over_since = 0;
			b.anchor_set = false;
			b.anchor.set(0.f, 0.f, 0.f);
			b.grouped = false;
			b.grouped_at = 0;
			b.out_vel_set = false;
			b.out_vel.set(0.f, 0.f, 0.f);
			// take 7: the seat foot point is ~1 m below a standing gunner's pelvis -> released at once. Anchor = the
			// pelvis at death (seat pose, before the ragdoll moves), in seat-bone space so it rides with the car.
			IKinematics* NK = npc->Visual() ? npc->Visual()->dcast_PKinematics() : nullptr;
			const u16 pid = NK ? NK->LL_BoneID("bip01_pelvis") : BI_NONE;
			if (NK && pid != BI_NONE)
			{
				Fmatrix PW;
				PW.mul_43(npc->XFORM(), NK->LL_GetTransform(pid));
				Fmatrix BW, inv;
				crew_bone_world(this, s.bone, BW);
				inv.invert(BW);
				inv.transform_tiny(b.anchor, PW.c);
				b.anchor_set = true;
			}
			m_crew_belts.push_back(b);
		}
		crew_processing_check();
		return;
	}

	crew_apply_hidden(s, npc, false);

	if (!s.dying)
	{
		Fvector p = s.exit_set ? s.exit_pos : crew_default_exit(s);
		// stand upright facing the way the seat faced
		float h = npc->XFORM().k.getH();
		Fmatrix M;
		M.setHPB(h, 0.f, 0.f);
		M.translate_over(p);
		npc->ForceTransform(M);
		npc->movement().m_body.current.yaw = -h;
		npc->movement().m_body.target.yaw = -h;
		npc->movement().m_head.current.yaw = -h;
		npc->movement().m_head.target.yaw = -h;
		npc->movement().m_body.current.pitch = 0.f;
		npc->movement().m_body.target.pitch = 0.f;
		if (mvm)
			mvm->SetPosition(p);
	}
	if (mvm)
	{
		mvm->SetVelocity(Fvector().set(0.f, 0.f, 0.f));
		mvm->SetApplyGravity(TRUE);
		mvm->CollisionEnable(TRUE);
		mvm->EnableCharacter(); // back into the active physics list
	}
	crew_processing_check();
}

u16 CCar::crew_killer_id(CObject* who)
{
	if (who && who->ID() != ID())
		return who->ID();
	if (m_crew_killer != u16(-1))
		return m_crew_killer;
	if (m_crew_last_hitter != u16(-1))
		return m_crew_last_hitter;
	u16 ini = Initiator();
	if (ini != u16(-1))
		return ini;
	return ID();
}

// crew killed by their car's explosion: the blast throws ragdolls 12-21 m up (take 7). For a short window after the
// kill the launch is capped: up to 2..6 m/s up and 2..7 m/s sideways, less the farther the body is from the blast.
// The car itself may be gone by then, so the list is static and ticked by the dead stalker (CAI_Stalker::UpdateCL).

void CCar::crew_blast_tick(CAI_Stalker* npc)
{
	xr_map<u16, SCrewBlast>& m = crew_blasts();
	if (m.empty() || !npc)
		return;
	xr_map<u16, SCrewBlast>::iterator it = m.find(npc->ID());
	if (it == m.end())
		return;
	SCrewBlast& b = it->second;
	if (Device.dwTimeGlobal > b.until)
	{
		m.erase(it);
		return;
	}
	CPhysicsShell* sh = npc->PPhysicsShell();
	if (!sh || !sh->isActive())
		return;
	CPhysicsElement* e = sh->get_Element("bip01_pelvis");
	if (!e)
		e = sh->get_ElementByStoreOrder(0);
	if (!e)
		return;
	Fvector p = e->mass_Center();
	Fvector v;
	e->GetPointVel(v, p);
	Fvector d;
	d.sub(p, b.center);
	const float k = clampr(1.f - d.magnitude() / 10.f, 0.2f, 1.f);
	// take 10b: a gunner shot in the hatch flew 15 m up (ragdoll born half inside the hull, penetration pop)
	const float vup = b.seat ? 2.f : 2.f + 4.f * k, vh = b.seat ? 3.f : 2.f + 5.f * k;
	Fvector h;
	h.set(v.x, 0.f, v.z);
	const float hm = h.magnitude();
	bool capped = false;
	if (v.y > vup)
	{
		v.y = vup;
		capped = true;
	}
	if (hm > vh)
	{
		h.mul(vh / hm);
		v.x = h.x;
		v.z = h.z;
		capped = true;
	}
	if (capped)
	{
		sh->set_LinearVel(v);
		if (!b.logged)
		{
			Msg("[LEWD crew] %s launch of %d capped (%.1f m from the centre, max up %.1f side %.1f m/s)",
			    b.seat ? "seat death" : "blast", npc->ID(), d.magnitude(), vup, vh);
			b.logged = true;
		}
	}
}

void CCar::crew_kill_all(u16 who_id)
{
	m_crew_belts.clear();
	Fvector center = XFORM().c;
	center.y += 1.f;
	for (SCrewSeat& s : m_crew)
	{
		CAI_Stalker* npc = crew_stalker_by_id(s.npc_id);
		if (!npc || !npc->g_Alive() || s.dying)
			continue;
		s.dying = true;
		SCrewBlast bl;
		bl.until = Device.dwTimeGlobal + crew_blast_window;
		bl.center = center;
		bl.logged = false;
		bl.seat = false;
		crew_blasts()[s.npc_id] = bl;
		npc->KillEntity(who_id);
	}
	// bodies shot earlier and held: ragdoll now, thrown by the blast with the same cap. One the script released first
	// keeps its own throw
	for (SCrewHold& h : m_crew_holds)
	{
		CAI_Stalker* npc = h.releasing ? nullptr : crew_stalker_by_id(h.seat.npc_id);
		if (!npc || npc->g_Alive())
			continue;
		h.releasing = true;
		SCrewBlast bl;
		bl.until = Device.dwTimeGlobal + crew_blast_window;
		bl.center = center;
		bl.logged = false;
		bl.seat = false;
		crew_blasts()[h.seat.npc_id] = bl;
		npc->character_physics_support()->dead_hold_release();
	}
}

void CCar::crew_release_all()
{
	m_crew_belts.clear();
	// not released here: the car may only go offline, the body follows. If it stays, its own grace time makes the ragdoll
	m_crew_holds.clear();
	while (!m_crew_pose_blends.empty()) // SKETCH: our callback params die with the car
	{
		CAI_Stalker* bn = crew_stalker_by_id(m_crew_pose_blends.back()->npc_id);
		crew_pose_blend_drop(m_crew_pose_blends.size() - 1, bn && bn->Visual() == m_crew_pose_blends.back()->visual);
	}
	while (!m_crew.empty())
	{
		const u16 id = m_crew.back().npc_id;
		CAI_Stalker* npc = crew_stalker_by_id(id);
		if (npc && npc->Holder() == this)
			npc->detach_Holder(); // erases the entry
		else
			m_crew.pop_back();
		if (!m_crew.empty() && m_crew.back().npc_id == id)
			m_crew.pop_back(); // detach did not remove it
	}
	crew_processing_check();
}
