#include "stdafx.h"

#include "CharacterPhysicsSupport.h"
#include "alife_space.h"
#include "hit.h"
#include "PHDestroyable.h"
#include "PHMovementControl.h"
#include "CustomMonster.h"


#include "../Include/xrRender/KinematicsAnimated.h"


#include "../xrphysics/PhysicsShell.h"
#include "../xrphysics/iActivationShape.h"
//#include "../xrphysics/Extendedgeom.h"
#include "../xrphysics/geometry.h"
//#include "../xrphysics/phdynamicdata.h"
#include "../xrphysics/IPHCapture.h"
//#include "../xrphysics/ICollideValidator.h"
#include "../xrphysics/IPHWorld.h"

//#include "Physics.h"


#include "IKLimbsController.h"
#include "Actor.h"
#include "ai/stalker/ai_stalker.h"
#include "imotion_position.h"
#include "imotion_velocity.h"
#include "animation_movement_controller.h"
#include "xrServer_Object_Base.h"
#include "interactive_animation.h"
#include "stalker_animation_manager.h"
#include "inventoryowner.h"
#include "inventory.h"
#include "activatingcharcollisiondelay.h"
#include "stalker_movement_manager_smart_cover.h"
#include "script_attachment_manager.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "xrServer_Objects_ALife.h"

#include "../build_config_defines.h"

//const float default_hinge_friction = 5.f;//gray_wolf comment
#ifdef DEBUG
#	include "PHDebug.h"
extern	BOOL death_anim_debug;
#endif // DEBUG

#include "../xrEngine/device.h"

#define USE_SMART_HITS
#define USE_IK

float IK_CALC_DIST = 100.f;
float IK_ALWAYS_CALC_DIST = 20.f;
float IK_CALC_SSA = 0.006f;

//void  NodynamicsCollide( bool& do_colide, bool bo1, dContact& c, SGameMtl * /*material_1*/, SGameMtl * /*material_2*/ )
//{
//	dBodyID body1=dGeomGetBody( c.geom.g1 );
//	dBodyID body2=dGeomGetBody( c.geom.g2 );
//	if( !body1 || !body2 || ( dGeomUserDataHasCallback( c.geom.g1,NodynamicsCollide )&& dGeomUserDataHasCallback( c.geom.g2, NodynamicsCollide ) ) )
//		return;
//	do_colide = false; 
//}


IC bool is_imotion(interactive_motion* im)
{
	return im && im->is_enabled();
}

CCharacterPhysicsSupport::~CCharacterPhysicsSupport()
{
	xr_delete(m_collision_hit_callback);
	if (m_flags.test(fl_skeleton_in_shell))
	{
		if (m_physics_skeleton)
			m_physics_skeleton->Deactivate();
		xr_delete(m_physics_skeleton); //!b_skeleton_in_shell
	}
	xr_delete(m_PhysicMovementControl);
	xr_delete(m_collision_activating_delay);
	VERIFY(!m_interactive_motion);
	xr_delete(m_collision_activating_delay);
	bone_fix_clear();
}

CCharacterPhysicsSupport::CCharacterPhysicsSupport(EType atype, CEntityAlive* aentity)
	: m_pPhysicsShell(aentity->PPhysicsShell()),
	  m_EntityAlife(*aentity),
	  mXFORM(aentity->XFORM()),
	  m_ph_sound_player(aentity),
	  m_interactive_motion(0),
	  m_PhysicMovementControl(xr_new<CPHMovementControl>(aentity)),
	  m_eType(atype),
	  m_eState(esAlive),
	  m_physics_skeleton(NULL),
	  m_ik_controller(NULL),
	  m_BonceDamageFactor(1.f),
	  m_collision_hit_callback(NULL),
	  m_interactive_animation(NULL),
	  m_physics_shell_animated(NULL),
	  m_physics_shell_animated_time_destroy(u32(-1)),
	  m_weapon_attach_bone(0),
	  m_active_item_obj(0),
	  m_hit_valide_time(u32(-1)),
	  m_collision_activating_delay(NULL),
	  m_dead_hold_time(0),
	  m_dead_hold_updates(0),
	  m_dead_hold_grace(0)
{
	m_flags.assign(0);
	m_flags.set(fl_death_anim_on,FALSE);
	m_flags.set(fl_skeleton_in_shell,FALSE);
	m_flags.set(fl_use_hit_anims,TRUE);
	m_pPhysicsShell = NULL;
	switch (atype)
	{
	case etActor:
		m_PhysicMovementControl->AllocateCharacterObject(CPHMovementControl::actor);
		m_PhysicMovementControl->SetRestrictionType(rtActor);
		break;
	case etStalker:
		m_PhysicMovementControl->AllocateCharacterObject(CPHMovementControl::ai);
		m_PhysicMovementControl->SetRestrictionType(rtStalker);
		m_PhysicMovementControl->SetActorMovable(false);
		break;
	case etBitting:
		m_PhysicMovementControl->AllocateCharacterObject(CPHMovementControl::ai);

		m_PhysicMovementControl->SetRestrictionType(rtMonsterMedium);
		//m_PhysicMovementControl->SetActorMovable(false);
	}
};

void CCharacterPhysicsSupport::SetRemoved()
{
	m_eState = esRemoved;
	if (m_flags.test(fl_skeleton_in_shell))
	{
		if (m_pPhysicsShell->isEnabled())
			m_EntityAlife.processing_deactivate();
		if (m_pPhysicsShell)
			m_pPhysicsShell->Deactivate();
		xr_delete(m_pPhysicsShell);
	}
	else
	{
		if (m_physics_skeleton)
			m_physics_skeleton->Deactivate();
		xr_delete(m_physics_skeleton);
		m_EntityAlife.processing_deactivate();
	}
}

void CCharacterPhysicsSupport::in_Load(LPCSTR section)
{
	m_character_shell_control.Load(section);
	m_flags.set(fl_specific_bonce_demager, TRUE);
	if (pSettings->line_exist(section, "bonce_damage_factor"))
		m_BonceDamageFactor = pSettings->r_float(section, "bonce_damage_factor_for_objects");
	else
		m_BonceDamageFactor = pSettings->r_float("collision_damage", "bonce_damage_factor_for_objects");
	CPHDestroyable::Load(section);
}

void CCharacterPhysicsSupport::run_interactive(CBlend* B)
{
	VERIFY(!m_interactive_animation);
	m_interactive_animation = xr_new<interactive_animation>(&m_EntityAlife, B);
}

void CCharacterPhysicsSupport::update_interactive_anims()
{
	if (Type() != etStalker)
		return;
	VERIFY(m_EntityAlife.cast_stalker( ));
	CAI_Stalker* stalker = m_EntityAlife.cast_stalker();
	CBlend* b = stalker->animation().global().blend();
	if (b && !m_interactive_animation && stalker->animation().global().callback_on_collision())
		run_interactive(b);
	if (m_interactive_animation && !m_interactive_animation->update(m_EntityAlife.XFORM()))
		xr_delete(m_interactive_animation);
}


void CCharacterPhysicsSupport::in_NetSpawn(CSE_Abstract* e)
{
	m_sv_hit = SHit();
	if (m_EntityAlife.use_simplified_visual())
	{
		m_flags.set(fl_death_anim_on, TRUE);
		IKinematics* ka = smart_cast<IKinematics*>(m_EntityAlife.Visual());
		VERIFY(ka);
		ka->CalculateBones_Invalidate();
		ka->CalculateBones(TRUE);
		CollisionCorrectObjPos(m_EntityAlife.Position());
		m_pPhysicsShell = P_build_Shell(&m_EntityAlife, false);
		ka->CalculateBones_Invalidate();
		ka->CalculateBones(TRUE);
		return;
	}
	CPHDestroyable::Init(); //this zerows colbacks !!;
	IRenderVisual* pVisual = m_EntityAlife.Visual();
	IKinematicsAnimated* ka = smart_cast<IKinematicsAnimated*>(pVisual);
	IKinematics* pK = smart_cast<IKinematics*>(pVisual);
	VERIFY(&e->spawn_ini());
	m_death_anims.setup(ka, *e->s_name, pSettings);
	if (!m_EntityAlife.g_Alive())
	{
		if (m_eType == etStalker)
		{
			//pK->LL_GetData( 0 ).shape.flags.set(SBoneShape::sfVisibilityIgnore,TRUE);
			//pK->LL_GetData( pK->LL_BoneID("bip01") ).shape.flags.set(SBoneShape::sfVisibilityIgnore,TRUE);
			ka->PlayCycle("waunded_1_idle_0");
		}
		else
			ka->PlayCycle("death_init");
	}
	else if (!m_EntityAlife.animation_movement_controlled())
		ka->PlayCycle("death_init"); ///непонятно зачем это вообще надо запускать
									  ///этот хак нужен, потому что некоторым монстрам 
									  ///анимация после спона, может быть вообще не назначена
	pK->CalculateBones_Invalidate();
	pK->CalculateBones(TRUE);


	CPHSkeleton::Spawn(e);
	movement()->EnableCharacter();
	movement()->SetPosition(m_EntityAlife.Position());
	movement()->SetVelocity(0, 0, 0);
	if (m_eType != etActor)
	{
		m_flags.set(fl_specific_bonce_demager, TRUE);
		m_BonceDamageFactor = 1.f;
	}
	if (Type() == etStalker)
	{
		m_hit_animations.SetupHitMotions(*smart_cast<IKinematicsAnimated*>(m_EntityAlife.Visual()));
	}
	anim_mov_state.init();

	anim_mov_state.active = m_EntityAlife.animation_movement_controlled();
	CInifile* ini = m_EntityAlife.spawn_ini();
	if (ini && ini->section_exist("physics") && ini->line_exist("physics", "controller_can_be_moved_by_player"))
		m_PhysicMovementControl->SetActorMovable(!! ini->r_bool("physics", "controller_can_be_moved_by_player"));
}

bool CCharacterPhysicsSupport::CollisionCorrectObjPos()
{
	return CollisionCorrectObjPos(m_EntityAlife.Position(), true);
}

void CCharacterPhysicsSupport::CreateCharacterSafe()
{
	if (m_PhysicMovementControl->CharacterExist())return;
	CollisionCorrectObjPos(m_EntityAlife.Position(), true);
	CreateCharacter();
}

void CCharacterPhysicsSupport::CreateCharacter()
{
	m_PhysicMovementControl->CreateCharacter();
	m_PhysicMovementControl->SetPhysicsRefObject(&m_EntityAlife);
	m_PhysicMovementControl->SetPosition(m_EntityAlife.Position());
}

// LEWD vehicle crew: dead body held in a car seat (see the header)
static const u32 dead_hold_grace_car = 1500; // ms
static const u32 dead_hold_grace_load = 5000; // ms after a spawn, until the crew script has run
static const u32 dead_hold_min_updates = 60; // a long frame (loading, hitch) alone never releases him

bool CCharacterPhysicsSupport::dead_hold_begin()
{
	if (m_eType != etStalker || m_pPhysicsShell || m_eState == esRemoved)
		return false;
	destroy(m_interactive_motion);
	xr_delete(m_interactive_animation);
	destroy_animation_collision();
	DestroyIKController();
	m_flags.set(fl_dead_hold, TRUE);
	m_flags.set(fl_dead_hold_release, FALSE);
	dead_hold_keep();
	dead_hold_server_flag(true);
	return true;
}

void CCharacterPhysicsSupport::dead_hold_keep()
{
	m_dead_hold_time = Device.dwTimeGlobal;
	m_dead_hold_updates = 0;
	m_dead_hold_grace = dead_hold_grace_car;
}

void CCharacterPhysicsSupport::dead_hold_release()
{
	if (m_flags.test(fl_dead_hold))
		m_flags.set(fl_dead_hold_release, TRUE);
}

// the server object's bit decides the next spawn (offline -> online without a save in between)
void CCharacterPhysicsSupport::dead_hold_server_flag(bool v)
{
	if (!ai().get_alife())
		return;
	CSE_Abstract* se = ai().alife().objects().object(m_EntityAlife.ID(), true);
	CSE_PHSkeleton* sk = se ? smart_cast<CSE_PHSkeleton*>(se) : nullptr;
	if (sk)
		sk->_flags.set(CSE_PHSkeleton::flCrewHold, v ? TRUE : FALSE);
}

void CCharacterPhysicsSupport::dead_hold_update()
{
	if (m_EntityAlife.g_Alive())
	{
		// revived by a script
		m_flags.set(fl_dead_hold, FALSE);
		m_flags.set(fl_dead_hold_release, FALSE);
		dead_hold_server_flag(false);
		return;
	}
	++m_dead_hold_updates;
	const bool lost = m_dead_hold_updates > dead_hold_min_updates &&
		Device.dwTimeGlobal > m_dead_hold_time + m_dead_hold_grace;
	if (!m_flags.test(fl_dead_hold_release) && !lost)
		return;
	if (physics_world()->Processing())
		return; // next frame
	Msg("[LEWD crew] held body %d: ragdoll made (%s)", m_EntityAlife.ID(),
	    m_flags.test(fl_dead_hold_release) ? "released" : "no car holds it");
	m_flags.set(fl_dead_hold, FALSE);
	m_flags.set(fl_dead_hold_release, FALSE);
	dead_hold_server_flag(false);
	ActivateShell(NULL);
	m_PhysicMovementControl->DestroyCharacter();
}

bool HACK_TERRIBLE_DONOT_COLLIDE_ON_SPAWN(CEntityAlive& ea)
{
	if (pSettings->line_exist(ea.cNameSect().c_str(), "hack_terrible_donot_collide_on_spawn") &&
		pSettings->r_bool(ea.cNameSect().c_str(), "hack_terrible_donot_collide_on_spawn")
	)
		return true;
	return false;
}

void CCharacterPhysicsSupport::SpawnInitPhysics(CSE_Abstract* e)
{
	if (m_EntityAlife.g_Alive())
	{
#ifdef DEBUG
		if( ph_dbg_draw_mask1.test(ph_m1_DbgTrackObject)&&stricmp( PH_DBG_ObjectTrackName( ), *m_EntityAlife.cName( ) )==0 )
		{
			Msg("CCharacterPhysicsSupport::SpawnInitPhysics obj %s before collision correction %f,%f,%f", PH_DBG_ObjectTrackName(), m_EntityAlife.Position().x, m_EntityAlife.Position().y, m_EntityAlife.Position( ).z );
		}
#endif
#ifdef	USE_IK
		if (etStalker == m_eType || etActor == m_eType || (m_EntityAlife.Visual()->dcast_PKinematics()->LL_UserData() &&
			m_EntityAlife.Visual()->dcast_PKinematics()->LL_UserData()->section_exist("ik")))
			CreateIKController();
#endif
		VERIFY(pSettings);


		SpawnCharacterCreate();

#ifdef DEBUG
		if( ph_dbg_draw_mask1.test( ph_m1_DbgTrackObject ) && stricmp( PH_DBG_ObjectTrackName( ), *m_EntityAlife.cName()) == 0 )
		{
			Msg( "CCharacterPhysicsSupport::SpawnInitPhysics obj %s after collision correction %f,%f,%f", PH_DBG_ObjectTrackName(),m_EntityAlife.Position( ).x, m_EntityAlife.Position().y, m_EntityAlife.Position().z );
		}
#endif
	}
	else
	{
		// LEWD vehicle crew: saved while held in a car seat. No ragdoll yet, the crew script puts him back into the seat
		// (CCar::crew_hold_dead); without that the ragdoll is made after the grace time
		CSE_PHSkeleton* hs = smart_cast<CSE_PHSkeleton*>(e);
		if (m_eType == etStalker && hs && hs->_flags.test(CSE_PHSkeleton::flCrewHold) && !m_EntityAlife.use_simplified_visual())
		{
			m_EntityAlife.Visual()->dcast_PKinematics()->LL_SetBoneRoot(0);
			dead_hold_begin();
			m_dead_hold_grace = dead_hold_grace_load;
		}
		else
			ActivateShell(NULL);
	}

	CSE_PHSkeleton* po = smart_cast<CSE_PHSkeleton*>(e);
	VERIFY(po);

	PHNETSTATE_VECTOR& saved_bones = po->saved_bones.bones;
	if (po->_flags.test(CSE_PHSkeleton::flSavedData) &&
		saved_bones.size() != m_EntityAlife.PHGetSyncItemsNumber()
	)
	{
#ifdef DEBUG
		Msg("! saved bones %d , current bones %d, object :%s", saved_bones.size(), m_EntityAlife.PHGetSyncItemsNumber(), m_EntityAlife.cName().c_str() );
#endif
		po->_flags.set(CSE_PHSkeleton::flSavedData, FALSE);
		saved_bones.clear();
	}
}

void CCharacterPhysicsSupport::SpawnCharacterCreate()
{
	if (HACK_TERRIBLE_DONOT_COLLIDE_ON_SPAWN(m_EntityAlife)) //||  m_EntityAlife.animation_movement_controlled( )
		return;
	CreateCharacterSafe();
	//if( m_eType != etStalker )
	//	CreateCharacterSafe();
	//VERIFY( movement() );

	//if( movement()->CharacterExist() )
	//	return;
	//else
	//{
	//	VERIFY( !m_collision_activating_delay );
	//	m_collision_activating_delay = xr_new<activating_character_delay>(this);
	//}
}

extern void disable_bone_calculation(IKinematics& K, bool v); // imotion_position.cpp

// LEWD: a death motion whose shell or skeleton is no longer the NPC's own crashed in imotion_position::move_update
// (its skeleton pointer was 0 once and garbage once). Pointers are compared, the suspect ones are never followed.
// The motion, and a shell with a wrong skeleton, are left allocated on purpose: both may already be freed, and the
// animation blend still points at the motion. Returns true when something was dropped.
bool CCharacterPhysicsSupport::drop_broken_death_motion(LPCSTR where)
{
	if (!is_imotion(m_interactive_motion))
		return false;

	IKinematics* K = m_EntityAlife.Visual() ? m_EntityAlife.Visual()->dcast_PKinematics() : NULL;
	const void* motion_shell = m_interactive_motion->motion_shell();
	const void* shell_K = m_pPhysicsShell ? m_pPhysicsShell->PKinematics() : NULL;
	const bool shell_ok = m_pPhysicsShell && K && shell_K == K;
	if (shell_ok && motion_shell == m_pPhysicsShell)
		return false;

	Msg("! LEWD death motion dropped in %s: [%s] id %d alive %d | motion shell %p, npc shell %p%s | shell skeleton %p, npc skeleton %p%s | t %u, died %u",
	    where, m_EntityAlife.cName().c_str(), m_EntityAlife.ID(), m_EntityAlife.g_Alive() ? 1 : 0,
	    motion_shell, (void*)m_pPhysicsShell, motion_shell == m_pPhysicsShell ? "" : " (DIFFERENT)",
	    shell_K, (void*)K, shell_ok ? "" : " (DIFFERENT)",
	    Device.dwTimeGlobal, m_EntityAlife.GetLevelDeathTime());

	if (K)
	{
		if (IKinematicsAnimated* KA = m_EntityAlife.Visual()->dcast_PKinematicsAnimated())
			KA->SetUpdateTracksCalback(0);
		CBoneInstance& root = K->LL_GetBoneInstance(0);
		if (root.callback_param() == (void*)m_interactive_motion)
			root.reset_callback();
		disable_bone_calculation(*K, false);
	}
	m_interactive_motion = NULL;

	if (shell_ok)
	{
		m_pPhysicsShell->Enable();
		m_pPhysicsShell->EnabledCallbacks(TRUE);
	}
	else
		m_pPhysicsShell = NULL;
	return true;
}

void CCharacterPhysicsSupport::destroy_imotion()
{
	drop_broken_death_motion("destroy_imotion");
	destroy(m_interactive_motion);
}

void CCharacterPhysicsSupport::in_NetDestroy()
{
	drop_broken_death_motion("in_NetDestroy");
	destroy(m_interactive_motion);
	m_PhysicMovementControl->DestroyCharacter();

	if (m_physics_skeleton)
	{
		m_physics_skeleton->Deactivate();
		xr_delete(m_physics_skeleton);
	}
	if (m_pPhysicsShell)
	{
		m_pPhysicsShell->Deactivate();
		xr_delete(m_pPhysicsShell);
	}

	m_flags.set(fl_skeleton_in_shell, FALSE);
	m_flags.set(fl_dead_hold, FALSE); // LEWD vehicle crew
	m_flags.set(fl_dead_hold_release, FALSE);
	CPHSkeleton::RespawnInit();
	CPHDestroyable::RespawnInit();
	m_eState = esAlive;

	xr_delete(m_interactive_animation);
	destroy_animation_collision();
	DestroyIKController();
	xr_delete(m_collision_activating_delay);
}

void CCharacterPhysicsSupport::in_NetSave(NET_Packet& P)
{
	SetCrewHoldFlag(dead_held()); // LEWD vehicle crew
	CPHSkeleton::SaveNetState(P);
}

void CCharacterPhysicsSupport::in_Init()
{
}

void CCharacterPhysicsSupport::UpdateCollisionActivatingDellay()
{
	VERIFY(m_collision_activating_delay);
	VERIFY(movement());
	m_collision_activating_delay->update();
	if (!m_collision_activating_delay->active())
		xr_delete(m_collision_activating_delay);
}

void CCharacterPhysicsSupport::in_shedule_Update(u32 DT)
{
	PROF_EVENT(PROF_CAT(Physics));
	///VERIFY( 0 );

	//CPHSkeleton::Update(DT);
	if (m_collision_activating_delay)
		UpdateCollisionActivatingDellay();

	if (!m_EntityAlife.use_simplified_visual())
		CPHDestroyable::SheduleUpdate(DT);
	else if (m_pPhysicsShell && m_pPhysicsShell->isFullActive() && !m_pPhysicsShell->isEnabled())
		m_EntityAlife.deactivate_physics_shell();
	movement()->in_shedule_Update(DT);
#if	0
	if( anim_mov_state.active )
	{
		DBG_OpenCashedDraw( );
		DBG_DrawMatrix( mXFORM, 0.5f );
		DBG_ClosedCashedDraw( 5000 );
	}
#endif
}

#ifdef DEBUG
	string64 sdbg_stalker_death_anim = "none";
	LPSTR dbg_stalker_death_anim = sdbg_stalker_death_anim;
#endif
BOOL b_death_anim_velocity = TRUE;
const float cmp_angle = M_PI / 10.f;
const float cmp_ldisp = 0.1f;
IC bool cmp(const Fmatrix& f0, const Fmatrix& f1)
{
	Fmatrix if0;
	if0.invert(f0);
	Fmatrix cm;
	cm.mul_43(if0, f1);

	Fvector ax;
	float ang;
	Fquaternion q;
	q.set(cm);
	q.get_axis_angle(ax, ang);

	return ang < cmp_angle && cm.c.square_magnitude() < cmp_ldisp * cmp_ldisp;
}

bool is_similar(const Fmatrix& m0, const Fmatrix& m1, float param)
{
	Fmatrix tmp1;
	tmp1.invert(m0);
	Fmatrix tmp2;
	tmp2.mul(tmp1, m1);
	Fvector ax;
	float ang;
	Fquaternion q;
	q.set(tmp2);
	q.get_axis_angle(ax, ang);
	return _abs(ang) < M_PI / 2.f;
}

//static struct callback_tracks_disable: public IUpdateTracksCallback
//{
//	virtual	bool	operator () ( float dt, IKinematicsAnimated& k ){return false;}
//} tracks_disable_update;

void CCharacterPhysicsSupport::KillHit(SHit& H)
{
#ifdef	DEBUG
	if( death_anim_debug )
			Msg( "death anim: kill hit  " );
#endif
	VERIFY(m_EntityAlife.Visual( ));
	VERIFY(m_EntityAlife.Visual( )->dcast_PKinematics( ));

	//IKinematicsAnimated * KA = m_EntityAlife.Visual( )->dcast_PKinematicsAnimated	();
	//VERIFY( KA );
	//KA->SetUpdateTracksCalback( &tracks_disable_update );

	m_character_shell_control.TestForWounded(m_EntityAlife.XFORM(), m_EntityAlife.Visual()->dcast_PKinematics());
	Fmatrix prev_pose;
	prev_pose.set(mXFORM);

	Fvector start;
	start.set(m_EntityAlife.Position());
	Fvector velocity;
	Fvector death_position;

	CreateShell(H.who, death_position, velocity);
	//ActivateShell( H.who );

	//	if(Type() == etStalker && xr_strcmp(dbg_stalker_death_anim, "none") != 0)
	float hit_angle = 0;
	MotionID m = m_death_anims.motion(m_EntityAlife, H, hit_angle);

	CAI_Stalker* const holder = m_EntityAlife.cast_stalker();
	if (holder && (holder->wounded() || holder->movement().current_params().cover()))
		m = MotionID();
	if (lewd_no_death_motion)
	{
		if (m.valid())
			Msg("[LEWD crew] detach_to_die %d: hit death motion skipped (ragdoll from the seat pose)", m_EntityAlife.ID());
		m = MotionID(); // LEWD vehicle crew: ragdoll from the seat pose at the exit point
	}


	if (m.valid()) //&& cmp( prev_pose, mXFORM ) 
	{
		destroy(m_interactive_motion);
		if (false && b_death_anim_velocity)
			m_interactive_motion = xr_new<imotion_velocity>();
		else
			m_interactive_motion = xr_new<imotion_position>();
		m_interactive_motion->setup(m, m_pPhysicsShell, hit_angle);
	}
	else
		DestroyIKController();
	//KA->SetUpdateTracksCalback( 0 );

	if (is_imotion(m_interactive_motion))
		m_interactive_motion->play();


	m_character_shell_control.set_fatal_impulse(H);

	if (!is_imotion(m_interactive_motion))
	{
#ifdef	DEBUG
		if( death_anim_debug )
		{
			Msg( "death anim: kill hit use free ragdoll " );
			Msg( "death anim: fatal impulse: %f, ", H.impulse );
		}
#endif

		EndActivateFreeShell(H.who, start, death_position, velocity);
		m_flags.set(fl_block_hit, TRUE);
	}
}

const u32 hit_valide_time = 1000;

void CCharacterPhysicsSupport::in_Hit(SHit& H, bool is_killing)
{
	if (m_flags.test(fl_dead_hold))
		return; // LEWD vehicle crew: no ragdoll to push, no hit animation on a dead body
	m_sv_hit = H;
	m_hit_valide_time = Device.dwTimeGlobal + hit_valide_time;
	if (m_EntityAlife.use_simplified_visual() || esRemoved == m_eState)
		return;
	if (m_flags.test(fl_block_hit))
	{
		VERIFY2(!m_EntityAlife.g_Alive( ),
		        make_string("entity [%s][%d] is dead", m_EntityAlife.Name(), m_EntityAlife.ID()).c_str());
		if (Device.dwTimeGlobal - m_EntityAlife.GetLevelDeathTime() >= 2000)
			m_flags.set(fl_block_hit,FALSE);
		else return;
	}

	//is_killing = is_killing || ( m_eState==esAlive && !m_EntityAlife.g_Alive( ) );
	if (m_EntityAlife.g_Alive() && is_killing && H.type() == ALife::eHitTypeExplosion && H.damage() > 70.f)
		CPHDestroyable::Destroy();

	if ((!m_EntityAlife.g_Alive() || is_killing))
		m_character_shell_control.set_kill_hit(H);

	if (!m_pPhysicsShell && is_killing)
		KillHit(H);

	if (m_flags.test(fl_use_hit_anims) && Type() != etBitting && !m_flags.test(fl_death_anim_on))
		//&& Type() == etStalker
	{
		m_hit_animations.PlayHitMotion(H.direction(), H.bone_space_position(), H.bone(), m_EntityAlife);
	}

	if (!(m_pPhysicsShell && m_pPhysicsShell->isActive()))
	{
		if (!is_killing && m_EntityAlife.g_Alive())
			m_PhysicMovementControl->ApplyHit(H.direction(), H.phys_impulse(), H.type());
	}
	else
	{
#ifdef	DEBUG
		if( is_killing && death_anim_debug &&  !is_imotion( m_interactive_motion ) )
		{
				Msg( "death anim: applied fatal impulse dir: (%f,%f,%f), value: (%f) ", H.dir.x,H.dir.y,H.dir.z, H.impulse );
		}
#endif
		m_pPhysicsShell->applyHit(H.bone_space_position(), H.direction(), H.phys_impulse(), H.bone(), H.type());
	}
}


IC void CCharacterPhysicsSupport::UpdateDeathAnims()
{
	VERIFY(m_pPhysicsShell->isFullActive());

	if (!m_flags.test(fl_death_anim_on) && !is_imotion(m_interactive_motion))
		//!m_flags.test(fl_use_death_motion)//!b_death_anim_on&&m_pPhysicsShell->isFullActive()
	{
		DestroyIKController();
		smart_cast<IKinematicsAnimated*>(m_EntityAlife.Visual())->PlayCycle("death_init");
		m_flags.set(fl_death_anim_on,TRUE);
	}
}
#ifdef DEBUG
void	DBG_PhysBones( CObject &O );
void	DBG_DrawBones( CObject &O );
void	DBG_DrawBind ( CObject &O );
BOOL dbg_draw_character_bones			=false;
BOOL dbg_draw_character_physics			=false;
BOOL dbg_draw_character_binds			=false;
BOOL dbg_draw_character_physics_pones	=false;

void dbg_draw_geoms(xr_vector<CODEGeom*>& m_weapon_geoms)
{
	xr_vector<CODEGeom*>::iterator ii =m_weapon_geoms.begin(), ee = m_weapon_geoms.end();
	for( ;ii!=ee; ++ii )
	{
		CODEGeom *g  =(*ii);

		g->dbg_draw( 0.01f, D3DCOLOR_XRGB( 0, 255, 100 ), Flags32() );
	}
}
#endif


void CCharacterPhysicsSupport::in_UpdateCL()
{
	if (m_eState == esRemoved)
	{
		return;
	}
#ifdef DEBUG
	if( dbg_draw_character_bones )
				dbg_draw_geoms( m_weapon_geoms );

	if( dbg_draw_character_bones )
				DBG_DrawBones( m_EntityAlife );

	if( dbg_draw_character_binds )
				DBG_DrawBind( m_EntityAlife );

	if( dbg_draw_character_physics_pones )
				DBG_PhysBones( m_EntityAlife );

	if( dbg_draw_character_physics && m_pPhysicsShell )
				m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_ARGB( 100 ,255, 0, 0 ) );
#endif
	update_animation_collision();
	m_character_shell_control.CalculateTimeDelta();
	if (m_flags.test(fl_dead_hold))
		dead_hold_update(); // LEWD vehicle crew: may make the ragdoll now
	drop_broken_death_motion("in_UpdateCL");
	if (m_pPhysicsShell)
	{
		VERIFY(m_pPhysicsShell->isFullActive( ));
		m_pPhysicsShell->SetRagDoll(); //Теперь шела относиться к классу объектов cbClassRagDoll

		if (!is_imotion(m_interactive_motion)) //!m_flags.test(fl_use_death_motion)
			m_pPhysicsShell->InterpolateGlobalTransform(&mXFORM);
		else
			m_interactive_motion->update();

		UpdateDeathAnims();

		m_character_shell_control.UpdateFrictionAndJointResistanse(m_pPhysicsShell);
	}
		//else if ( !m_EntityAlife.g_Alive( ) && !m_EntityAlife.use_simplified_visual( ) )
		//{
		//ActivateShell( NULL );
		//m_PhysicMovementControl->DestroyCharacter( );
		//} 
	else if (ik_controller())
	{
		CFrustum& view_frust = ::Render->ViewBase;
		vis_data& vis = m_EntityAlife.Visual()->getVisData();
		Fvector p;

		m_EntityAlife.XFORM().transform_tiny(p, vis.sphere.P);

		// demonized: use screen space area to check if need update
		float perceived_dist = Device.GetPerceivedDist(p);
		float ssa = Device.CalcSSADynamic(m_EntityAlife.SpatialComponent->spatial.sphere.P, m_EntityAlife.SpatialComponent->spatial.sphere.R);
		if (ssa > IK_CALC_SSA)
		{
			if (view_frust.testSphere_dirty(m_EntityAlife.SpatialComponent->spatial.sphere.P, m_EntityAlife.SpatialComponent->spatial.sphere.R) || perceived_dist < IK_ALWAYS_CALC_DIST)
			{
				update_interactive_anims();
				ik_controller()->Update();
			}
		}
	}

#ifdef DEBUG
	if(Type()==etStalker && ph_dbg_draw_mask1.test(phDbgHitAnims))
	{
		Fmatrix m;
		m_hit_animations.GetBaseMatrix(m,m_EntityAlife);
		DBG_DrawMatrix(m,1.5f);
/*
		IKinematicsAnimated	*K = smart_cast<IKinematicsAnimated*>(m_EntityAlife.Visual());
		u16 hb = K->LL_BoneID("bip01_head");
		u16 pb = K->LL_GetBoneRoot();
		u16 nb = K->LL_BoneID("bip01_neck");
		u16 eb = K->LL_BoneID("eye_right");
		Fmatrix &mh  = K->LL_GetTransform(hb);
		Fmatrix &mp  = K->LL_GetTransform(pb);
		Fmatrix &me	 = K->LL_GetTransform(eb);
		Fmatrix &mn	 = K->LL_GetTransform(nb);
		float d = DET(mh);
		if(Fvector().sub(mh.c,mp.c).magnitude() < 0.3f||d<0.7 )//|| Fvector().sub(me.c,mn.c) < 0.5
		{
			
			K->CalculateBones_Invalidate();
			K->CalculateBones();
			;
		}
*/
	}
#endif
}

void CCharacterPhysicsSupport::CreateSkeleton(CPhysicsShell* & pShell)
{
	R_ASSERT2(!pShell, "pShell already initialized!!");
	if (!m_EntityAlife.Visual())
		return;
#ifdef DEBUG
	CTimer t;t.Start();
#endif
	pShell = P_create_Shell();

	IKinematics* k = smart_cast<IKinematics*>(m_EntityAlife.Visual());

	phys_shell_verify_object_model(m_EntityAlife);
	pShell->preBuild_FromKinematics(k);


	pShell->mXFORM.set(mXFORM);

	pShell->SmoothElementsInertia(0.3f);
	pShell->set_PhysicsRefObject(&m_EntityAlife);
	SAllDDOParams disable_params;
	disable_params.Load(smart_cast<IKinematics*>(m_EntityAlife.Visual())->LL_UserData());
	pShell->set_DisableParams(disable_params);

	pShell->Build();


#ifdef DEBUG
	Msg("shell for %s[%d] created in %f ms",*m_EntityAlife.cName(),m_EntityAlife.ID(),t.GetElapsed_sec()*1000.f);
#endif
}

bool CCharacterPhysicsSupport::DoCharacterShellCollide()
{
	if (m_eType == etStalker)
	{
		CAI_Stalker* OBJ = smart_cast<CAI_Stalker*>(&m_EntityAlife);
		VERIFY(OBJ);
		return !OBJ->wounded();
	}
	return true;
}


bool CCharacterPhysicsSupport::CollisionCorrectObjPos(const Fvector& start_from, bool character_create/*=false*/)
{
	//Fvector shift;shift.sub( start_from, m_EntityAlife.Position() );
	Fvector shift;
	shift.set(0, 0, 0);
	Fbox box;
	if (character_create)
		box.set(movement()->Box());
	else
	{
		if (m_pPhysicsShell)
		{
			VERIFY(m_pPhysicsShell->isFullActive());
			Fvector sz, c;
			get_box(m_pPhysicsShell, mXFORM, sz, c);
			box.setb(Fvector().sub(c, m_EntityAlife.Position()), Fvector(sz).mul(0.5f));
			m_pPhysicsShell->DisableCollision();
		}
		else
			box.set(m_EntityAlife.BoundingBox());
	}

	Fvector vbox;
	Fvector activation_pos;
	box.get_CD(activation_pos, vbox);
	shift.add(activation_pos);
	vbox.mul(2.f);
	activation_pos.add(shift, m_EntityAlife.Position());
	bool not_collide_characters = !DoCharacterShellCollide() && !character_create;
	bool set_rotation = !character_create;

	Fvector activation_res = Fvector().set(0, 0, 0);
	////////////////

	bool ret = ActivateShapeCharacterPhysicsSupport(activation_res, vbox, activation_pos, mXFORM,
	                                                not_collide_characters, set_rotation, &m_EntityAlife);
	//////////////////


	m_EntityAlife.Position().sub(activation_res, shift);


	if (m_pPhysicsShell)
		m_pPhysicsShell->EnableCollision();
	return ret;
}

void CCharacterPhysicsSupport::set_movement_position(const Fvector& pos)
{
	VERIFY(movement());

	CollisionCorrectObjPos(pos, true);

	movement()->SetPosition(m_EntityAlife.Position());
}

void CCharacterPhysicsSupport::ForceTransform(const Fmatrix& m)
{
	if (!m_EntityAlife.g_Alive())
		return;
	VERIFY(_valid(m));
	m_EntityAlife.XFORM().set(m);
	if (movement()->CharacterExist())
		movement()->EnableCharacter();
	set_movement_position(m.c);
	movement()->SetVelocity(0, 0, 0);
}

/*
void reset_root_bone_start_pose( CPhysicsShell& shell )
{
	VERIFY( &shell );
	CPhysicsElement * physics_root_element = shell.get_ElementByStoreOrder( 0 );
	VERIFY( physics_root_element );

	IKinematics * K = shell.PKinematics();
	VERIFY( K );
	
	u16	animation_root_bone_id = K->LL_GetBoneRoot();

	CODEGeom	*physics_root_bone_geom = physics_root_element->geometry( 0 );
	VERIFY( physics_root_bone_geom );

	u16 physics_root_bone_id = physics_root_bone_geom->bone_id();
	VERIFY( physics_root_bone_id != BI_NONE );

	if( animation_root_bone_id == physics_root_bone_id )
		return ;

	//u16 anim_bones_number = K->LL_BoneCount();

	//buffer_vector<u32>	anim_bones_bind_positions( _alloca(anim_bones_number*sizeof(u32)),
	//												anim_bones_number
	//											);
#pragma todo("LL_GetBindTransform shoud use buffer_vector")

	xr_vector<Fmatrix> anim_bones_bind_positions;
	K->LL_GetBindTransform( anim_bones_bind_positions );


	const Fmatrix physics_root_to_anim_root_bind_transformation 
		= Fmatrix().mul_43( Fmatrix().invert( anim_bones_bind_positions[ physics_root_bone_id ] ), 
											  anim_bones_bind_positions[ animation_root_bone_id ] );

	const Fmatrix &physics_root_bone_anim_transform = K->LL_GetTransform( physics_root_bone_id );

	const Fmatrix physics_root_bone_corrected_pos = Fmatrix().mul_43( physics_root_bone_anim_transform ,
																	  physics_root_to_anim_root_bind_transformation
																	  );

	physics_root_element->SetTransform( Fmatrix().mul_43( shell.mXFORM, physics_root_bone_corrected_pos ) );

	//physics_root_element->TransformPosition( Fmatrix().mul_43( Fmatrix().invert( K->LL_GetTransform( animation_root_bone_id ) ), physics_root_bone_corrected_pos ) );
}
*/
static const u32 physics_shell_animated_destroy_delay = 3000;

void CCharacterPhysicsSupport::destroy_animation_collision()
{
	xr_delete(m_physics_shell_animated);
	m_physics_shell_animated_time_destroy = u32(-1);
}

void CCharacterPhysicsSupport::create_animation_collision()
{
	m_physics_shell_animated_time_destroy = Device.dwTimeGlobal + physics_shell_animated_destroy_delay;
	if (m_physics_shell_animated)
		return;
	m_physics_shell_animated = xr_new<physics_shell_animated>(&m_EntityAlife, true);
}

void CCharacterPhysicsSupport::update_animation_collision()
{
	if (animation_collision())
	{
		animation_collision()->update(mXFORM);
		//animation_collision( )->shell()->set_LinearVel( movement()->GetVelocity() );
		if (Device.dwTimeGlobal > m_physics_shell_animated_time_destroy)
			destroy_animation_collision();
	}
}
#ifdef	DEBUG
BOOL dbg_draw_ragdoll_spawn = FALSE;
#endif
void CCharacterPhysicsSupport::ActivateShell(CObject* who)
{
    if (!_valid(m_EntityAlife.Position()))
    {
        Debug.fatal(DEBUG_INFO, "CCharacterPhysicsSupport::ActivateShell Fatal error, invalid position for m_EntityAlife %s, id %d, x %.5f, y %.5f, z %.5f", m_EntityAlife.cNameSect().c_str(), m_EntityAlife.ID(), m_EntityAlife.Position().x, m_EntityAlife.Position().y, m_EntityAlife.Position().z);
    }
	Fvector start;
	start.set(m_EntityAlife.Position());
	Fvector velocity;
	Fvector death_position;
	CreateShell(who, death_position, velocity);
	EndActivateFreeShell(who, start, death_position, velocity);
	VERIFY(m_pPhysicsShell);
	m_pPhysicsShell->Enable();
	m_pPhysicsShell->set_LinearVel(Fvector().set(0, -1, 0));
}

//void	CCharacterPhysicsSupport::	on_active_weapon_shell_activate()
//{
//	if( !m_weapon_geoms.empty() )
//		RemoveActiveWeaponCollision		();
//}
bool CCharacterPhysicsSupport::has_shell_collision_place(const CPhysicsShellHolder* obj) const
{
	return m_active_item_obj && obj == m_active_item_obj;
}

void CCharacterPhysicsSupport::on_child_shell_activate(CPhysicsShellHolder* obj)
{
	if (!has_shell_collision_place(obj))
		return;

	VERIFY(obj->PPhysicsShell());
#if	0
	//	DBG_OpenCashedDraw();
	//m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 100, 0 ) );
	m_pPhysicsShell->dbg_draw_velocity( 0.01f, D3DCOLOR_XRGB( 100, 255, 0 ) );
	m_pPhysicsShell->dbg_draw_force( 0.1f, D3DCOLOR_XRGB( 100, 0, 255 ) );
	DBG_ClosedCashedDraw( 50000 );
#endif
	//DBG_OpenCashedDraw();
	//obj->PPhysicsShell()->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 100, 0 ) );

	RemoveActiveWeaponCollision();


	//DBG_ClosedCashedDraw( 50000 );
}

void CCharacterPhysicsSupport::RemoveActiveWeaponCollision()
{
	VERIFY(m_pPhysicsShell);
	VERIFY(m_weapon_attach_bone);
	VERIFY(!m_weapon_geoms.empty());
	xr_vector<CODEGeom*>::iterator ii = m_weapon_geoms.begin(), ee = m_weapon_geoms.end();
	Fmatrix m0;
	(*ii)->get_xform(m0);
	CPhysicsElement* root = m_active_item_obj->PPhysicsShell()->get_ElementByStoreOrder(0);
	CODEGeom* rg = root->geometry(0);
	VERIFY(rg);
	Fmatrix m1;
	rg->get_xform(m1);

	Fmatrix me;
	root->GetGlobalTransformDynamic(&me);

	Fmatrix m1_to_e = Fmatrix().mul_43(Fmatrix().invert(m1), me);

	Fmatrix m0e = Fmatrix().mul_43(m0, m1_to_e);
	root->SetTransform(m0e, mh_unspecified);

	for (; ii != ee; ++ii)
	{
		CODEGeom* g = (*ii);

		//g->dbg_draw( 0.01f, D3DCOLOR_XRGB( 0, 0, 255 ), Flags32() );

		m_weapon_attach_bone->remove_geom(g);
		g->destroy();
		xr_delete(g);
	}


	//m_active_item_obj->PPhysicsShell()->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 0, 100 ) );

	Fvector a_vel, l_vel;
	const Fvector& mc = root->mass_Center();
	//dBodyGetPointVel( m_weapon_attach_bone->get_body(),mc.x, mc.y, mc.z, cast_fp(l_vel) );
	m_weapon_attach_bone->GetPointVel(l_vel, mc);
	m_weapon_attach_bone->get_AngularVel(a_vel);

	root->set_AngularVel(a_vel);
	root->set_LinearVel(l_vel);

	m_weapon_geoms.clear();
	m_weapon_attach_bone = 0;
	m_active_item_obj = 0;

	bone_fix_clear();
}

void CCharacterPhysicsSupport::bone_fix_clear()
{
	xr_vector<anim_bone_fix*>::iterator i = m_weapon_bone_fixes.begin(), e = m_weapon_bone_fixes.end();
	for (; i != e; ++i)
	{
		(*i)->deinit();
		xr_delete(*i);
	}
	m_weapon_bone_fixes.clear();
}


void CCharacterPhysicsSupport::bone_chain_disable(u16 bone, u16 r_bone, IKinematics& K)
{
	VERIFY(&K);
	u16 bid = bone;
	//K.LL_GetBoneInstance( bid ).set_callback( bctCustom, 0, 0, TRUE );

	while (bid != r_bone && bid != K.LL_GetBoneRoot())
	{
		CBoneData& bd = K.LL_GetData(bid);
		if (K.LL_GetBoneInstance(bid).callback() != anim_bone_fix::callback)
		{
			anim_bone_fix* fix = xr_new<anim_bone_fix>();
			if (fix->fix(bid, K))
				m_weapon_bone_fixes.push_back(fix);
			else
			{
				xr_delete(fix);
				Msg("* LEWD bone fix guard: [%s] id %d, bone [%s] skipped, its parent is hidden or not valid",
				    m_EntityAlife.cName().c_str(), m_EntityAlife.ID(), bd.name.c_str());
			}
		}
		bid = bd.GetParentID();


		//K.LL_GetBoneInstance( bid ).set_callback( bctCustom, 0, 0, TRUE );
	}
}

void CCharacterPhysicsSupport::AddActiveWeaponCollision()
{
	if (m_eType != etStalker)
		return;
	VERIFY(!m_weapon_attach_bone);
	VERIFY(!m_active_item_obj);
	VERIFY(m_weapon_geoms.empty());
	VERIFY(m_weapon_bone_fixes.empty());

	CInventoryOwner* inv_owner = smart_cast<CInventoryOwner*>(&m_EntityAlife);
	VERIFY(inv_owner);
	PIItem active_weapon_item = inv_owner->inventory().ActiveItem();
	if (!active_weapon_item)
		return;
	int bl = -1, br = -1, br2 = -1;
	m_EntityAlife.g_WeaponBones(bl, br, br2);
	if (br == -1)
		return;

	active_weapon_item->UpdateXForm();

	CPhysicsShell* weapon_shell = P_build_Shell(&active_weapon_item->object(), true, (BONE_P_MAP*)(0), true);
	active_weapon_item->object().scale_physic_shell(weapon_shell);

	VERIFY(m_pPhysicsShell);
	CPhysicsElement* weapon_attach_bone = m_pPhysicsShell->get_PhysicsParrentElement((u16)br);

	bone_chain_disable((u16)br, weapon_attach_bone->m_SelfID, *m_pPhysicsShell->PKinematics());
	if (bl != br && bl != -1)
	{
		CPhysicsElement* p = m_pPhysicsShell->get_PhysicsParrentElement((u16)bl);
		VERIFY(p);
		bone_chain_disable((u16)bl, p->m_SelfID, *m_pPhysicsShell->PKinematics());
	}
	if (br2 != bl && br2 != br && br2 != -1)
	{
		CPhysicsElement* p = m_pPhysicsShell->get_PhysicsParrentElement((u16)br2);
		VERIFY(p);
		bone_chain_disable((u16)br2, weapon_attach_bone->m_SelfID, *m_pPhysicsShell->PKinematics());
	}

	CPhysicsElement* weapon_element = weapon_shell->get_ElementByStoreOrder(0);

	u16 geom_num = weapon_element->numberOfGeoms();
	for (u16 i = 0; i < geom_num; ++i)
		m_weapon_geoms.push_back(weapon_element->geometry(i));
	xr_vector<CODEGeom*>::iterator ii = m_weapon_geoms.begin(), ee = m_weapon_geoms.end();


	//DBG_OpenCashedDraw();

	for (; ii != ee; ++ii)
	{
		CODEGeom* g = (*ii);
		//g->dbg_draw( 0.01f, D3DCOLOR_XRGB( 255, 0, 0 ), Flags32() );
		weapon_element->remove_geom(g);
		g->set_bone_id(weapon_attach_bone->m_SelfID);
		weapon_attach_bone->add_geom(g);
		//g->dbg_draw( 0.01f, D3DCOLOR_XRGB( 0, 255, 0 ), Flags32() );
	}
	m_weapon_attach_bone = weapon_attach_bone;
	m_active_item_obj = &(active_weapon_item->object());


	destroy_physics_shell(weapon_shell);

	//m_pPhysicsShell->dbg_draw_geometry( 1, D3DCOLOR_XRGB( 0, 0, 255 ) );
	//DBG_ClosedCashedDraw( 50000 );
}

void CCharacterPhysicsSupport::AddAllAttachmentsCollision()
{
	CGameObject* obj = smart_cast<CGameObject*>(&m_EntityAlife);
	VERIFY(obj);
	auto attachments = obj->GetAttachments();
	if (!attachments || !attachments->size())
		return;

	for (auto& pair : *attachments)
		pair.second->OnParentCreatePhysicsShell();
}

void CCharacterPhysicsSupport::RemoveAllAttachmentsCollision()
{
	CGameObject* obj = smart_cast<CGameObject*>(&m_EntityAlife);
	VERIFY(obj);
	auto attachments = obj->GetAttachments();
	if (!attachments || !attachments->size())
		return;

	for (auto& pair : *attachments)
		pair.second->OnParentDestroyPhysicsShell();
}

void CCharacterPhysicsSupport::CreateShell(CObject* who, Fvector& dp, Fvector& velocity)
{
	xr_delete(m_collision_activating_delay);
	xr_delete(m_interactive_animation);
	destroy_animation_collision();
	//DestroyIKController( );
	IKinematics* K = smart_cast<IKinematics*>(m_EntityAlife.Visual());
	//animation movement controller issues
	bool anim_mov_ctrl = m_EntityAlife.animation_movement_controlled();
	CBoneInstance& BR = K->LL_GetBoneInstance(K->LL_GetBoneRoot());
	Fmatrix start_xform;
	start_xform.identity();
	CBlend* anim_mov_blend = 0;
	if (anim_mov_ctrl)
	{
		m_EntityAlife.animation_movement()->ObjStartXform(start_xform);
		anim_mov_blend = m_EntityAlife.animation_movement()->ControlBlend();

		m_EntityAlife.destroy_anim_mov_ctrl();
		BR.set_callback_overwrite(TRUE);
	}
	//
	u16 anim_root = K->LL_GetBoneRoot();
	u16 physics_root = anim_root;

	if (m_eType != etBitting)
	{
		physics_root = K->LL_BoneID("bip01_pelvis");
		K->LL_SetBoneRoot(physics_root);
	}
	//
	if (!m_physics_skeleton)
		CreateSkeleton(m_physics_skeleton);

	if (m_eType == etActor)
	{
		CActor* A = smart_cast<CActor*>(&m_EntityAlife);
		R_ASSERT2(A, "not an actor has actor type");
		if (A->Holder()) return;
		if (m_eState == esRemoved)return;
	}


	//////////////////////this needs to evaluate object box//////////////////////////////////////////////////////
	if (m_eType != etBitting)
		K->LL_SetBoneRoot(anim_root);

	for (u16 I = K->LL_BoneCount() - 1; I != u16(-1); --I)
		K->LL_GetBoneInstance(I).reset_callback();
	//
	if (anim_mov_ctrl) //we do not whant to move by long animation in root 
		BR.set_callback_overwrite(TRUE);
	//
	K->CalculateBones_Invalidate();
	K->CalculateBones(TRUE);
	if (m_eType != etBitting)
		K->LL_SetBoneRoot(physics_root);
	////////////////////////////////////////////////////////////////////////////

	if (m_pPhysicsShell)
		return;

	m_PhysicMovementControl->GetCharacterVelocity(velocity);


	if (!m_PhysicMovementControl->CharacterExist())
		dp.set(m_EntityAlife.Position());
	else m_PhysicMovementControl->GetDeathPosition(dp);
	m_PhysicMovementControl->DestroyCharacter();

	//shell create
	R_ASSERT2(m_physics_skeleton, "No skeleton created!!");
	m_pPhysicsShell = m_physics_skeleton;
	m_physics_skeleton = NULL;
	m_pPhysicsShell->set_Kinematics(K);
	m_pPhysicsShell->RunSimulation();
	m_pPhysicsShell->mXFORM.set(mXFORM);
	m_pPhysicsShell->SetCallbacks();
	//

	if (anim_mov_ctrl) //we do not whant to move by long animation in root 
		BR.set_callback_overwrite(TRUE);

	if (!DoCharacterShellCollide())
		m_pPhysicsShell->SetDeadBody();

	if (m_eType != etBitting)
		K->LL_SetBoneRoot(anim_root);


	K->CalculateBones_Invalidate();
	K->CalculateBones(TRUE);


	if (m_eType != etBitting)
		K->LL_SetBoneRoot(physics_root);
	//reset_root_bone_start_pose( *m_pPhysicsShell );

	m_flags.set(fl_death_anim_on,FALSE);
	m_eState = esDead;
	m_flags.set(fl_skeleton_in_shell,TRUE);

	if (IsGameTypeSingle())
	{
		m_pPhysicsShell->SetPrefereExactIntegration(); //use exact integration for ragdolls in single
		m_pPhysicsShell->SetDeadBody();
	}
	else
		m_pPhysicsShell->SetIgnoreDynamic();
	m_pPhysicsShell->SetIgnoreSmall();
	AddActiveWeaponCollision();
}

void CCharacterPhysicsSupport::EndActivateFreeShell(CObject* who, const Fvector& inital_entity_position,
                                                    const Fvector& dp, const Fvector& velocity)
{
	VERIFY(m_pPhysicsShell);
	VERIFY(m_eState==esDead);
#ifdef	DEBUG
if( dbg_draw_ragdoll_spawn )
{
	DBG_OpenCashedDraw();
	m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 100, 0 ) );
	DBG_ClosedCashedDraw( 50000 );
}
#endif

	CollisionCorrectObjPos(dp);
	m_pPhysicsShell->SetGlTransformDynamic(mXFORM);

#ifdef	DEBUG
if( dbg_draw_ragdoll_spawn )
{
	DBG_OpenCashedDraw();
	m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 0, 100 ) );
	DBG_ClosedCashedDraw( 50000 );
}
#endif
	//fly back after correction
	FlyTo(Fvector().sub(inital_entity_position, m_EntityAlife.Position()));

#ifdef	DEBUG
if( dbg_draw_ragdoll_spawn )
{
	DBG_OpenCashedDraw();
	m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 100, 255, 100 ) );
	DBG_ClosedCashedDraw( 50000 );
}
#endif
	Fvector v = velocity;
	m_character_shell_control.apply_start_velocity_factor(who, v);

#ifdef	DEBUG
		if( death_anim_debug )
		{
			Msg( "death anim: ragdoll velocity picked from char controller =(%f,%f,%f), velocity applied to ragdoll =(%f,%f,%f)  ", velocity.x, velocity.y, velocity.z, v.x, v.y, v.z );
		}
#endif

	m_pPhysicsShell->set_LinearVel(v);
	//actualize
	m_pPhysicsShell->GetGlobalTransformDynamic(&mXFORM);
	m_pPhysicsShell->mXFORM.set(mXFORM);


	//if( false &&  anim_mov_ctrl && anim_mov_blend && anim_mov_blend->blend != CBlend::eFREE_SLOT &&  anim_mov_blend->timeCurrent + Device.fTimeDelta*anim_mov_blend->speed < anim_mov_blend->timeTotal-SAMPLE_SPF-EPS)//.
	//{
	//	const Fmatrix sv_xform = mXFORM;
	//	mXFORM.set( start_xform );
	//	//anim_mov_blend->blendPower = 1;
	//	anim_mov_blend->timeCurrent  += Device.fTimeDelta * anim_mov_blend->speed;
	//	m_pPhysicsShell->AnimToVelocityState( Device.fTimeDelta, 2 * default_l_limit, 10.f * default_w_limit );
	//	mXFORM.set( sv_xform );
	//}
	IKinematics* K = smart_cast<IKinematics*>(m_EntityAlife.Visual());
	//u16 root =K->LL_GetBoneRoot();
	//if( root!=0 )
	//{
	//	K->LL_GetTransform( 0 ).set( Fidentity );
	//	
	//	K->LL_SetBoneVisible( 0, FALSE, FALSE );
	//}

	K->CalculateBones_Invalidate();
	K->CalculateBones(TRUE);
}

void CCharacterPhysicsSupport::in_ChangeVisual()
{
	IKinematicsAnimated* KA = smart_cast<IKinematicsAnimated*>(m_EntityAlife.Visual());
	if (m_ik_controller)
	{
		DestroyIKController();
		if (KA)
			CreateIKController();
	}
	xr_delete(m_interactive_animation);
	destroy_animation_collision();
	destroy(m_interactive_motion);

	if (KA)
	{
		m_death_anims.setup(KA, m_EntityAlife.cNameSect().c_str(), pSettings);
		if (Type() != etBitting)
			m_hit_animations.SetupHitMotions(*KA);
	}

	RecreateSkeleton();
}

void CCharacterPhysicsSupport::end_death_motion_for_new_shell()
{
	if (!m_interactive_motion)
		return;

	// the fall animation can outlive the motion object: its blends must not call back into it
	IKinematicsAnimated* KA = m_EntityAlife.Visual() ? m_EntityAlife.Visual()->dcast_PKinematicsAnimated() : NULL;
	if (KA)
	{
		struct clear_motion_callback : public IterateBlendsCallback
		{
			void* param;

			virtual void operator ()(CBlend& B)
			{
				if (B.CallbackParam != param)
					return;
				B.Callback = 0;
				B.CallbackParam = 0;
			}
		} clear;
		clear.param = m_interactive_motion;
		KA->LL_IterateBlends(clear);
	}

	if (is_imotion(m_interactive_motion))
		Msg("* LEWD death motion ended before the shell rebuild: [%s] id %d | t %u, died %u",
		    m_EntityAlife.cName().c_str(), m_EntityAlife.ID(), Device.dwTimeGlobal, m_EntityAlife.GetLevelDeathTime());

	destroy_imotion(); // drops a motion with a foreign shell first, so nothing freed is touched
}

// LEWD: the weapon's collision geoms belong to the shell that is deleted next, and the bone fixes to its pose.
// RemoveActiveWeaponCollision can not be used here: it moves the weapon's own shell, which a held weapon does not have.
// The saved bones are not touched either: after a visual change they belong to the old, already deleted model.
void CCharacterPhysicsSupport::drop_weapon_collision_for_new_shell()
{
	IKinematics* K = m_EntityAlife.Visual() ? m_EntityAlife.Visual()->dcast_PKinematics() : NULL;
	if (K)
	{
		for (u16 i = 0, count = K->LL_BoneCount(); i < count; ++i)
		{
			CBoneInstance& bi = K->LL_GetBoneInstance(i);
			if (bi.callback() == anim_bone_fix::callback)
				bi.reset_callback();
		}
	}

	for (anim_bone_fix*& fix : m_weapon_bone_fixes)
	{
		fix->bone = NULL;
		fix->parent = NULL;
		xr_delete(fix);
	}
	m_weapon_bone_fixes.clear();

	m_weapon_geoms.clear(); // deleted with the old shell
	m_weapon_attach_bone = 0;
	m_active_item_obj = 0;
}

void CCharacterPhysicsSupport::RecreateSkeleton()
{
	if (!m_physics_skeleton && !m_pPhysicsShell) return;

	// LEWD: a running death motion works on m_pPhysicsShell, so it must end before that shell is deleted below
	// (set_bone_visible on a fresh corpse gets here in the middle of the motion)
	end_death_motion_for_new_shell();

	if (m_pPhysicsShell)
	{
		VERIFY(m_eType!=etStalker);
		drop_weapon_collision_for_new_shell();
		if (m_physics_skeleton)
		{
			m_EntityAlife.processing_deactivate();
			m_physics_skeleton->Deactivate();
			xr_delete(m_physics_skeleton);
		}
		if (m_EntityAlife.Visual())
			CreateSkeleton(m_physics_skeleton);
		if (m_pPhysicsShell)
			m_pPhysicsShell->Deactivate();
		xr_delete(m_pPhysicsShell);
		if (m_EntityAlife.Visual())
			ActivateShell(NULL);
	}
}

bool CCharacterPhysicsSupport::CanRemoveObject()
{
	if (m_eType == etActor)
	{
		return false;
	}
	else
	{
		return !m_EntityAlife.IsPlaying();
	}
}

void CCharacterPhysicsSupport::PHGetLinearVell(Fvector& velocity)
{
	if (m_pPhysicsShell && m_pPhysicsShell->isActive())
	{
		m_pPhysicsShell->get_LinearVel(velocity);
	}
	else
		movement()->GetCharacterVelocity(velocity);
}

void CCharacterPhysicsSupport::CreateIKController()
{
	VERIFY(!m_ik_controller);
	m_ik_controller = xr_new<CIKLimbsController>();
	m_ik_controller->Create(&m_EntityAlife);
}

void CCharacterPhysicsSupport::DestroyIKController()
{
	if (!m_ik_controller)return;
	m_ik_controller->Destroy(&m_EntityAlife);
	xr_delete(m_ik_controller);
}

void CCharacterPhysicsSupport::in_NetRelcase(CObject* O)
{
	m_PhysicMovementControl->NetRelcase(O);

	if (m_sv_hit.is_valide() && m_sv_hit.initiator() == O)
		m_sv_hit = SHit();
}

void CCharacterPhysicsSupport::set_collision_hit_callback(ICollisionHitCallback* cc)
{
	xr_delete(m_collision_hit_callback);
	m_collision_hit_callback = cc;
}

ICollisionHitCallback* CCharacterPhysicsSupport::get_collision_hit_callback()
{
	return m_collision_hit_callback;
}


void CCharacterPhysicsSupport::FlyTo(const Fvector& disp)
{
	R_ASSERT(m_pPhysicsShell);
	float ammount = disp.magnitude();
	if (fis_zero(ammount, EPS_L)) return;
	physics_world()->Freeze();
	bool g = m_pPhysicsShell->get_ApplyByGravity();
	m_pPhysicsShell->set_ApplyByGravity(false);
	m_pPhysicsShell->add_ObjectContactCallback(StaticEnvironmentCB);
	void* cd = m_pPhysicsShell->get_CallbackData();
	m_pPhysicsShell->set_CallbackData(m_pPhysicsShell->PIsland());
	m_pPhysicsShell->UnFreeze();
	Fvector vel;
	vel.set(disp);
	const u16 steps_num = 10;
	const float fsteps_num = steps_num;
	vel.mul(1.f / fsteps_num / fixed_step);


	for (u16 i = 0; steps_num > i; ++i)
	{
		m_pPhysicsShell->set_LinearVel(vel);
#if	0
	DBG_OpenCashedDraw();
	//m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 100, 0 ) );
	m_pPhysicsShell->dbg_draw_velocity( 0.01f, D3DCOLOR_XRGB( 0, 255, 0 ) );
	m_pPhysicsShell->dbg_draw_force( 0.1f, D3DCOLOR_XRGB( 0, 0, 255 ) );
//	DBG_ClosedCashedDraw( 50000 );
#endif
		physics_world()->Step();
#if	0
		//	DBG_OpenCashedDraw();
	//m_pPhysicsShell->dbg_draw_geometry( 0.2f, D3DCOLOR_XRGB( 255, 100, 0 ) );
	m_pPhysicsShell->dbg_draw_velocity( 0.01f, D3DCOLOR_XRGB( 100, 255, 0 ) );
	m_pPhysicsShell->dbg_draw_force( 0.1f, D3DCOLOR_XRGB( 100, 0, 255 ) );
	DBG_ClosedCashedDraw( 50000 );
#endif
	}
	//u16 step_num=disp.magnitude()/fixed_step;
	m_pPhysicsShell->set_ApplyByGravity(g);
	m_pPhysicsShell->set_CallbackData(cd);
	m_pPhysicsShell->remove_ObjectContactCallback(StaticEnvironmentCB);
	physics_world()->UnFreeze();
}

void CCharacterPhysicsSupport::on_create_anim_mov_ctrl()
{
	VERIFY(!anim_mov_state.active);
	//anim_mov_state.character_exist = m_PhysicMovementControl->CharacterExist(); 
	//if(anim_mov_state.character_exist)
	//m_PhysicMovementControl->DestroyCharacter();
	m_PhysicMovementControl->SetNonInteractive(true);
	anim_mov_state.active = true;
}

void CCharacterPhysicsSupport::on_destroy_anim_mov_ctrl()
{
	VERIFY(anim_mov_state.active);
	//if( anim_mov_state.character_exist )
	//CreateCharacter();
	m_PhysicMovementControl->SetNonInteractive(false);
	anim_mov_state.active = false;
}

bool CCharacterPhysicsSupport::interactive_motion()
{
	return is_imotion(m_interactive_motion);
}

bool CCharacterPhysicsSupport::can_drop_active_weapon()
{
	return !interactive_motion() && m_flags.test(fl_death_anim_on);
};

void CCharacterPhysicsSupport::in_Die(bool hit)
{
	if (m_flags.test(fl_dead_hold))
		return; // LEWD vehicle crew: the ragdoll is made when the car lets go
	if (m_hit_valide_time < Device.dwTimeGlobal || !m_sv_hit.is_valide())
	{
		if (m_EntityAlife.use_simplified_visual())
			return;
		ActivateShell(NULL);
		m_PhysicMovementControl->DestroyCharacter();
		return;
	}

	if (hit)
		in_Hit(m_sv_hit, true);
}

u16 CCharacterPhysicsSupport::PHGetSyncItemsNumber()
{
	if (movement()->CharacterExist())
		return 1;
	else
		return m_EntityAlife.CPhysicsShellHolder::PHGetSyncItemsNumber();
}

CPHSynchronize* CCharacterPhysicsSupport::PHGetSyncItem(u16 item)
{
	if (movement()->CharacterExist())
		return movement()->GetSyncItem();
	else
		return m_EntityAlife.CPhysicsShellHolder::PHGetSyncItem(item);
}
