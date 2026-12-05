#include "stdafx.h"
#include "alife_space.h"
#include "hit.h"
#include "phdestroyable.h"
#include "physicsshellholder.h"
#include "xrMessages.h"
#include "object_factory.h"
#include "xrServer_Objects_ALife.h"
#include "Level.h"
#include "../xrphysics/PhysicsShell.h"
#include "Actor.h"
#include "CharacterPhysicsSupport.h"
#include "ai_object_location.h"
#include "ai_space.h"
#include "game_graph.h"
//#include "PHCollideValidator.h"
//#include "PHShell.h"
#include "../xrphysics/MathUtils.h"
#ifdef DEBUG
#include "../xrphysics/IPHWorld.h"
#endif

#include "../Include/xrRender/Kinematics.h"
#include "../xrEngine/vis_common.h" // LEWD: getVisData().sphere for the chunk impulse falloff

/*
[impulse_transition_to_parts]
random_min              =1       ; х массу объекта = величина случайно направленного импульса 
; с случайн				о выбранной точкой приложения в пределах нового обекта
random_hit_imp         =0.1     ; х величена хит - импульса =............

;ref_bone                       ; кость из по которой определяется скорость для частей у который связь не задана по умолчанию рут
imp_transition_factor  =0.1     ; фактор с которым прикладывается хит по исходному объекту ко всем частям 
lv_transition_factor   =1       ; коэффициент передачи линейной скорости
av_transition_factor   =1       ; коэффициент передачи угловой скорости


[impulse_transition_from_source_bone]
source_bone            =0       ; ref_bone
imp_transition_factor  =1       ; коэффициент передачи импульса     
lv_transition_factor   =1       ; коэффициент передачи линейной скорости 
av_transition_factor   =1       ; коэффициент передачи угловой скорости

*/
CPHDestroyable::CPHDestroyable()
{
	m_flags.flags = 0;
	m_flags.set(fl_released,TRUE);
	m_depended_objects = 0;
}

/////////spawn object representing destroyed item//////////////////////////////////////////////////////////////////////////////////
void CPHDestroyable::GenSpawnReplace(u16 ref_id, LPCSTR section, shared_str visual_name)
{
	CSE_Abstract* D = F_entity_Create(section); //*cNameSect()
	VERIFY(D);
	CSE_Visual* V = smart_cast<CSE_Visual*>(D);
	V->set_visual(*visual_name);
	CSE_PHSkeleton* l_tpPHSkeleton = smart_cast<CSE_PHSkeleton*>(D);
	VERIFY(l_tpPHSkeleton);
	l_tpPHSkeleton->source_id = ref_id;
	//init

	// Send
	D->s_name = section; //*cNameSect()
	D->ID_Parent = u16(-1);
	InitServerObject(D);
	if (OnServer())
	{
		NET_Packet P;
		D->Spawn_Write(P,TRUE);
		Level().Send(P, net_flags(TRUE));
		// Destroy
		F_entity_Destroy(D);
		m_depended_objects++;
	};
};

void CPHDestroyable::InitServerObject(CSE_Abstract* D)
{
	CPhysicsShellHolder* obj = PPhysicsShellHolder();
	CSE_ALifeDynamicObjectVisual* l_tpALifeDynamicObject = smart_cast<CSE_ALifeDynamicObjectVisual*>(D);
	VERIFY(l_tpALifeDynamicObject);


	l_tpALifeDynamicObject->m_tGraphID = obj->ai_location().game_vertex_id();
	l_tpALifeDynamicObject->m_tNodeID = obj->ai_location().level_vertex_id();


	//	l_tpALifePhysicObject->startup_animation=m_startup_anim;

	D->set_name_replace("");
	//.	D->s_gameid			=	u8(GameID());
	D->s_RP = 0xff;
	D->ID = 0xffff;

	D->ID_Phantom = 0xffff;
	D->o_Position = obj->Position();
	if (ai().get_alife())
		l_tpALifeDynamicObject->m_tGraphID = ai().game_graph().current_level_vertex();
	else
		l_tpALifeDynamicObject->m_tGraphID = 0xffff;
	obj->XFORM().getXYZ(D->o_Angle);
	D->s_flags.assign(M_SPAWN_OBJECT_LOCAL);
	D->RespawnTime = 0;
}

void CPHDestroyable::PhysicallyRemoveSelf()
{
	CPhysicsShellHolder* obj = PPhysicsShellHolder();

	CActor* A = smart_cast<CActor*>(obj);
	if (A)
	{
		A->character_physics_support()->SetRemoved();
	}
	else
	{
		//obj->PPhysicsShell()->PureStep();
		obj->PPhysicsShell()->Disable();
		obj->PPhysicsShell()->DisableCollision();
	}

	obj->setVisible(FALSE);
	obj->setEnabled(FALSE);
}

void CPHDestroyable::PhysicallyRemovePart(CPHDestroyableNotificate* dn)
{
	CPhysicsShellHolder* sh = dn->PPhysicsShellHolder();
	CPhysicsShell* s = sh->PPhysicsShell();
	sh->setVisible(FALSE);
	sh->setEnabled(FALSE);
	s->Disable();
	s->DisableCollision();
}

void CPHDestroyable::Destroy(u16 source_id/*=u16(-1)*/, LPCSTR section/*="ph_skeleton_object"*/)
{
	if (!CanDestroy())return;
	m_notificate_objects.clear();
	CPhysicsShellHolder* obj = PPhysicsShellHolder();
	CPHSkeleton* phs = obj->PHSkeleton();
	if (phs)phs->SetNotNeedSave();
	if (obj->PPhysicsShell()) obj->PPhysicsShell()->Enable();
	if (obj->PPhysicsShell() && obj->PPhysicsShell()->lewd_get_oneway_pushed())
		m_lewd_oneway_pushed = true; // LEWD oneway_contacts: chunks inherit it (NotificatePart)
	obj->processing_activate();
	if (source_id == obj->ID())
	{
		m_flags.set(fl_released,FALSE);
	}
	xr_vector<shared_str>::iterator i = m_destroyed_obj_visual_names.begin(), e = m_destroyed_obj_visual_names.end();

	if (IsGameTypeSingle())
	{
		// LEWD 2026-12-03 (A-10 v7 hang: 11 breakable pieces died in one frame -> ~400 debris chunks spawned at once):
		// a per-frame budget for the debris parts of LEWD breakables (visuals under dynamics\lewd_mh / lewd_lb). Past
		// LEWD_CHUNKS_PER_FRAME parts in one frame a piece spawns every n-th part only (thinned, still spread over its
		// whole volume), so any number of simultaneous breaks costs at most ~the budget. Other destroyables unchanged.
		static u32 lewd_frame = u32(-1), lewd_used = 0;
		const u32 LEWD_CHUNKS_PER_FRAME = 160;
		// t74c (2026-12-03): 1-6 s frames for ~2 min after 20 pieces broke - the debris island, not the spawn frame.
		// A live-debris estimate (spawned parts decaying with the 6 s autoremove) caps the total: past LEWD_LIVE_MAX
		// every further breaking piece spawns 1 token part.
		static float lewd_live = 0.f, lewd_live_t = 0.f;
		const float LEWD_LIVE_MAX = 350.f;
		const u32 n_parts = (u32)m_destroyed_obj_visual_names.size();
		bool lewd = n_parts && (strstr(*m_destroyed_obj_visual_names[0], "lewd_mh") || strstr(*m_destroyed_obj_visual_names[0], "lewd_lb"));
		u32 step = 1;
		if (lewd)
		{
			if (lewd_frame != Device.dwFrame) { lewd_frame = Device.dwFrame; lewd_used = 0; }
			float now = Device.fTimeGlobal;
			lewd_live *= _max(0.f, 1.f - (now - lewd_live_t) / 6.f);
			lewd_live_t = now;
			u32 left = lewd_used < LEWD_CHUNKS_PER_FRAME ? LEWD_CHUNKS_PER_FRAME - lewd_used : 0;
			u32 want = left >= n_parts ? n_parts : (left > 0 ? left : 1);
			if (lewd_used >= LEWD_CHUNKS_PER_FRAME) want = n_parts > 2 ? 2 : n_parts;    // past the budget: 1-2 token parts
			if (lewd_live >= LEWD_LIVE_MAX) want = 1;                                     // debris island full: 1 token part
			else if (lewd_live + want > LEWD_LIVE_MAX) want = _max(1u, (u32)(LEWD_LIVE_MAX - lewd_live));
			step = (n_parts + want - 1) / want;
			if (step < 1) step = 1;
		}
		u32 k = 0;
		for (; e != i; i++, k++)
		{
			if (k % step) continue;
			GenSpawnReplace(source_id, section, *i);
			if (lewd) { lewd_used++; lewd_live += 1.f; }
		}
	};
	///////////////////////////////////////////////////////////////////////////
	m_flags.set(fl_destroyed,TRUE);
	return;
}

void CPHDestroyable::Load(CInifile* ini, LPCSTR section)
{
	m_flags.set(fl_destroyable,FALSE);
	if (ini->line_exist(section, "destroyed_vis_name"))
	{
		m_flags.set(fl_destroyable,TRUE);
		m_destroyed_obj_visual_names.push_back(ini->r_string(section, "destroyed_vis_name"));
	}
	else
	{
		CInifile::Sect& data = ini->r_section(section);
		if (data.Data.size() > 0) m_flags.set(fl_destroyable,TRUE);
		for (CInifile::SectCIt I = data.Data.begin(); I != data.Data.end(); I++)
			if (I->first.size()) m_destroyed_obj_visual_names.push_back(I->first);
	}
}

void CPHDestroyable::Load(LPCSTR section)
{
	m_flags.set(fl_destroyable,FALSE);

	if (pSettings->line_exist(section, "destroyed_vis_name"))
	{
		m_flags.set(fl_destroyable,TRUE);
		m_destroyed_obj_visual_names.push_back(pSettings->r_string(section, "destroyed_vis_name"));
	}
}

void CPHDestroyable::Init()
{
	m_depended_objects = 0;
}

void CPHDestroyable::RespawnInit()
{
	m_flags.set(fl_destroyed,FALSE);
	m_flags.set(fl_released,TRUE);
	m_destroyed_obj_visual_names.clear();
	m_notificate_objects.clear();
	m_depended_objects = 0;
	m_lewd_oneway_pushed = false;
}

void CPHDestroyable::SheduleUpdate(u32 dt)
{
	if (!m_flags.test(fl_destroyed) || !m_flags.test(fl_released)) return;
	CPhysicsShellHolder* obj = PPhysicsShellHolder();

	if (CanRemoveObject())
	{
		if (obj->Local()) obj->DestroyObject();
	}
}

void CPHDestroyable::NotificatePart(CPHDestroyableNotificate* dn)
{
	CPhysicsShell* own_shell = PPhysicsShellHolder()->PPhysicsShell();
	CPhysicsShell* new_shell = dn->PPhysicsShellHolder()->PPhysicsShell();
	IKinematics* own_K = smart_cast<IKinematics*>(PPhysicsShellHolder()->Visual());
	IKinematics* new_K = smart_cast<IKinematics*>(dn->PPhysicsShellHolder()->Visual());
	VERIFY(own_K&&new_K&&own_shell&&new_shell) ;
	CInifile* own_ini = own_K->LL_UserData();
	CInifile* new_ini = new_K->LL_UserData();
	//////////////////////////////////////////////////////////////////////////////////	
	Fmatrix own_transform;
	own_shell->GetGlobalTransformDynamic(&own_transform);
	new_shell->SetGlTransformDynamic(own_transform);
	////////////////////////////////////////////////////////////

	////////////////////////////////////////////////////////////////////////////////////
	float random_min = 1.f;
	float random_hit_imp = 1.f;
	////////////////////////////////////////////////////////////////////////////////////
	u16 ref_bone = own_K->LL_GetBoneRoot();

	float imp_transition_factor = 1.f;
	float lv_transition_factor = 1.f;
	float av_transition_factor = 1.f;
	////////////////////////////////////////////////////////////////////////////////////
	if (own_ini && own_ini->section_exist("impulse_transition_to_parts"))
	{
		random_min = own_ini->r_float("impulse_transition_to_parts", "random_min");
		random_hit_imp = own_ini->r_float("impulse_transition_to_parts", "random_hit_imp");
		////////////////////////////////////////////////////////
		if (own_ini->line_exist("impulse_transition_to_parts", "ref_bone"))
			ref_bone = own_K->LL_BoneID(own_ini->r_string("impulse_transition_to_parts", "ref_bone"));
		imp_transition_factor = own_ini->r_float("impulse_transition_to_parts", "imp_transition_factor");
		lv_transition_factor = own_ini->r_float("impulse_transition_to_parts", "lv_transition_factor");
		av_transition_factor = own_ini->r_float("impulse_transition_to_parts", "av_transition_factor");

		if (own_ini->section_exist("collide_parts"))
		{
			if (own_ini->line_exist("collide_parts", "small_object"))
			{
				new_shell->SetSmall();
			}
			if (own_ini->line_exist("collide_parts", "ignore_small_objects"))
			{
				new_shell->SetIgnoreSmall();
			}
		}
	}

	if (new_ini && new_ini->section_exist("impulse_transition_from_source_bone"))
	{
		//random_min				=new_ini->r_float("impulse_transition_from_source_bone","random_min");
		//random_hit_imp			=new_ini->r_float("impulse_transition_from_source_bone","random_hit_imp");
		////////////////////////////////////////////////////////
		if (new_ini->line_exist("impulse_transition_from_source_bone", "ref_bone"))
			ref_bone = own_K->LL_BoneID(new_ini->r_string("impulse_transition_from_source_bone", "ref_bone"));
		imp_transition_factor = new_ini->r_float("impulse_transition_from_source_bone", "imp_transition_factor");
		lv_transition_factor = new_ini->r_float("impulse_transition_from_source_bone", "lv_transition_factor");
		av_transition_factor = new_ini->r_float("impulse_transition_from_source_bone", "av_transition_factor");
	}
	//////////////////////////////////////////////////////////////////////////////////////////////////////


	//dBodyID own_body=own_shell->get_Element(ref_bone)->get_body()			;
	CPhysicsElement* own_element = own_shell->get_Element(ref_bone);
	u16 new_el_number = new_shell->get_ElementsNumber();

	// LEWD oneway_contacts: chunks of a oneway_pushed piece are pushed too, from their first step on (they are
	// enabled and collide only below), so a fresh chunk never slows a pusher hull
	const bool lewd_oneway_part = m_lewd_oneway_pushed || own_shell->lewd_get_oneway_pushed();
	if (lewd_oneway_part)
		new_shell->lewd_set_oneway_pushed(true);
	// LEWD: for those (LEWD Levels) pieces only, the fatal-hit impulse falls off with the chunk's distance d from
	// the hit point: k = 1 / (1 + (d/r)^2), r = the parent visual's bounding radius (0.5..5 m). Vanilla
	// destroyables keep the old "same impulse for every part".
	// LEWD t79 (LL 2026-12-05: parts spawned far from the hit got ~0 impulse, started at rest and auto-slept in
	// mid-air): k never drops below lewd_debris_min_imp (console, default 0.3; 0 = the old pure falloff)
	extern float g_lewd_debris_min_imp;
	// ... and (12-03: 30-40 m flying plates) the impulse a LEWD part gets is capped so its launch speed stays under
	// lewd_debris_max_vel (console, default 9 m/s = LL's kick cap; 0 = no cap): directed + random <= vmax * mass.
	// The impulse is a force for the next step, so the cap is on the impulse, not on a velocity set here.
	extern float g_lewd_debris_max_vel;
	float lewd_imp_r = 1.f;
	if (lewd_oneway_part && PPhysicsShellHolder()->Visual())
		lewd_imp_r = _min(_max(PPhysicsShellHolder()->Visual()->getVisData().sphere.R, 0.5f), 5.f);

	for (u16 i = 0; i < new_el_number; ++i)
	{
		CPhysicsElement* e = new_shell->get_ElementByStoreOrder(i);
		float random_hit = random_min * e->getMass();
		if (m_fatal_hit.is_valide() && m_fatal_hit.bone() != BI_NONE)
		{
			Fvector pos;
			Fmatrix m;
			m.set(own_K->LL_GetTransform(m_fatal_hit.bone()));
			m.mulA_43(PPhysicsShellHolder()->XFORM());
			m.transform_tiny(pos, m_fatal_hit.bone_space_position());
			float lewd_k = 1.f;
			if (lewd_oneway_part)
			{
				const float d = e->mass_Center().distance_to(pos) / lewd_imp_r;
				lewd_k = _max(1.f / (1.f + d * d), g_lewd_debris_min_imp);
			}
			float lewd_dir_imp = m_fatal_hit.phys_impulse() * imp_transition_factor * lewd_k;
			float lewd_rnd_imp = random_hit_imp * m_fatal_hit.phys_impulse() * lewd_k;
			if (lewd_oneway_part && g_lewd_debris_max_vel > 0.f)
			{
				const float cap = g_lewd_debris_max_vel * e->getMass();
				lewd_dir_imp = _min(lewd_dir_imp, cap);
				random_hit = _min(random_hit, _max(cap - lewd_dir_imp, 0.f));
				lewd_rnd_imp = _min(lewd_rnd_imp, _max(cap - lewd_dir_imp - random_hit, 0.f));
			}
			e->applyImpulseVsGF(pos, m_fatal_hit.direction(), lewd_dir_imp);
			random_hit += lewd_rnd_imp;
		}
		Fvector rnd_dir;
		rnd_dir.random_dir();
		e->applyImpulse(rnd_dir, random_hit);
		Fvector mc;
		mc.set(e->mass_Center());

		//dVector3 res_lvell;
		//dBodyGetPointVel(own_body,mc.x,mc.y,mc.z,res_lvell);
		Fvector res_lvell;
		own_element->GetPointVel(res_lvell, mc);

		res_lvell.mul(lv_transition_factor);
		e->set_LinearVel(res_lvell);

		//Fvector res_avell;res_avell.set(cast_fv(dBodyGetAngularVel(own_body)));
		Fvector res_avell;
		own_element->get_AngularVel(res_avell);
		res_avell.mul(av_transition_factor);
		e->set_AngularVel(res_avell);
	}


	new_shell->Enable();
	new_shell->EnableCollision();
	dn->PPhysicsShellHolder()->setVisible(TRUE);
	dn->PPhysicsShellHolder()->setEnabled(TRUE);

	if (own_shell->IsGroupObject())
		new_shell->RegisterToCLGroup(own_shell->GetCLGroup()); //CollideBits
	CPHSkeleton* ps = dn->PPhysicsShellHolder()->PHSkeleton();
	if (ps)
	{
		if (own_ini && own_ini->section_exist("autoremove_parts"))
		{
			ps->SetAutoRemove(
				1000 * (READ_IF_EXISTS(own_ini, r_u32, "autoremove_parts", "time", ps->DefaultExitenceTime())));
		}

		if (new_ini && new_ini->section_exist("autoremove"))
		{
			ps->SetAutoRemove(1000 * (READ_IF_EXISTS(new_ini, r_u32, "autoremove", "time", ps->DefaultExitenceTime())));
		}
	}
}

float g_lewd_debris_max_vel = 9.f;  // LEWD t79: launch speed cap of LEWD debris parts (console lewd_debris_max_vel)
float g_lewd_debris_min_imp = 0.3f; // LEWD t79: floor of the LEWD debris impulse falloff (console lewd_debris_min_imp)

void CPHDestroyable::NotificateDestroy(CPHDestroyableNotificate* dn)
{
	CPhysicsShellHolder	*obj = PPhysicsShellHolder();
	obj->setVisible(false);		
	VERIFY(m_depended_objects);
#ifdef DEBUG
	VERIFY(!physics_world()->Processing());
#endif
	m_depended_objects--;
	PhysicallyRemovePart(dn);
	m_notificate_objects.push_back(dn);
	if (!m_depended_objects)
	{
		xr_vector<CPHDestroyableNotificate*>::iterator i = m_notificate_objects.begin(), e = m_notificate_objects.end();
		for (; i < e; i++)NotificatePart(*i);
		PhysicallyRemoveSelf();
		m_notificate_objects.clear();
		m_flags.set(fl_released,TRUE);
	}
}

void CPHDestroyable::SetFatalHit(const SHit& hit)
{
	m_fatal_hit = hit;
}
