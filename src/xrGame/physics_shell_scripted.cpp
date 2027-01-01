#include "pch_script.h"

#include "physics_shell_scripted.h"
#include "../xrEngine/Stats.h" // LEWD rubble diag

#include "physics_element_scripted.h"
#include "physics_joint_scripted.h"

using namespace luabind;


cphysics_element_scripted* cphysics_shell_scripted::get_Element(LPCSTR bone_name)
{
	CPhysicsElement* E = physics_impl().get_Element(bone_name);
	if (!E)
		return 0;
	return get_script_wrapper<cphysics_element_scripted>(*E);
}

cphysics_element_scripted* cphysics_shell_scripted::get_Element(u16 bone_id)
{
	CPhysicsElement* E = physics_impl().get_Element(bone_id);
	if (!E)
		return 0;
	return get_script_wrapper<cphysics_element_scripted>(*E);
}

cphysics_element_scripted* cphysics_shell_scripted::get_ElementByStoreOrder(u16 idx)
{
	CPhysicsElement* E = physics_impl().get_ElementByStoreOrder(idx);
	R_ASSERT(E);
	return get_script_wrapper<cphysics_element_scripted>(*E);
}


cphysics_joint_scripted* cphysics_shell_scripted::get_Joint(LPCSTR bone_name)
{
	CPhysicsJoint* J = physics_impl().get_Joint(bone_name);
	if (!J)
		return 0;
	return get_script_wrapper<cphysics_joint_scripted>(*J);
}

cphysics_joint_scripted* cphysics_shell_scripted::get_Joint(u16 bone_id)
{
	CPhysicsJoint* J = physics_impl().get_Joint(bone_id);
	if (!J)
		return 0;
	return get_script_wrapper<cphysics_joint_scripted>(*J);
}

cphysics_joint_scripted* cphysics_shell_scripted::get_JointByStoreOrder(u16 idx)
{
	CPhysicsJoint* J = physics_impl().get_JointByStoreOrder(idx);
	R_ASSERT(J);
	return get_script_wrapper<cphysics_joint_scripted>(*J);
}

void cphysics_shell_scripted::freeze()
{
	u16 max_elements = get_ElementsNumber();
	for (u16 i = 0; i < max_elements; ++i)
	{
		get_ElementByStoreOrder(i)->Fix();
	}
	physics_impl().collide_class_bits().set((1 << 1) | (1 << 12) | (1 << 13), TRUE); //cbNCStatic | cbClassFrozen | cbNCClassFrozen
}

void cphysics_shell_scripted::unfreeze()
{
	u16 max_elements = get_ElementsNumber();
	for (u16 i = 0; i < max_elements; ++i)
	{
		get_ElementByStoreOrder(i)->ReleaseFixed();
	}
	physics_impl().collide_class_bits().set((1 << 1) | (1 << 12) | (1 << 13), FALSE); //cbNCStatic | cbClassFrozen | cbNCClassFrozen
}

void cphysics_shell_scripted::SetScale(Fvector scale)
{
	physics_impl().SetScale(scale);
	physics_impl().Enable();
}

Fvector cphysics_shell_scripted::GetScale()
{
	return physics_impl().GetScale();
}

float cphysics_shell_scripted::GetMass()
{
    return physics_impl().getMass();
}

// LEWD B6 ------------------------------------------------------------------------------------
bool cphysics_shell_scripted::set_mass_center(const Fvector& local_mc)
{
	if (!physics_impl().get_ElementsNumber()) return false;
	return physics_impl().get_ElementByStoreOrder(0)->lewd_set_mass_center_live(local_mc);
}

Fvector cphysics_shell_scripted::get_mass_center()
{
	if (!physics_impl().get_ElementsNumber()) return Fvector().set(0.f, 0.f, 0.f);
	return physics_impl().get_ElementByStoreOrder(0)->local_mass_Center();
}

// mass-weighted world centre of mass of all active elements
Fvector cphysics_shell_scripted::get_mass_center_world()
{
	Fvector c;
	c.set(0.f, 0.f, 0.f);
	float m = 0.f;
	const u16 n = physics_impl().get_ElementsNumber();
	for (u16 i = 0; i < n; ++i)
	{
		CPhysicsElement* E = physics_impl().get_ElementByStoreOrder(i);
		if (!E->isActive()) continue;
		const float em = E->getMass();
		c.mad(E->mass_Center(), em);
		m += em;
	}
	if (m > 0.f) c.mul(1.f / m);
	return c;
}

// scales every element so the shell totals M, keeping the mass ratios between elements
void cphysics_shell_scripted::set_mass(float M)
{
	const float cur = physics_impl().getMass();
	if (!_valid(M) || M <= 0.f || cur <= 0.f) return;
	const float k = M / cur;
	const u16 n = physics_impl().get_ElementsNumber();
	for (u16 i = 0; i < n; ++i)
	{
		CPhysicsElement* E = physics_impl().get_ElementByStoreOrder(i);
		E->lewd_set_mass_live(E->getMass() * k);
	}
	physics_impl().lewd_mass_changed(); // ignore_light caches shell masses
}

// LEWD oneway_contacts: lewd_oneway_stats() -> { oneway_contacts, fixed_releases, skipped_hull_reactions,
// fixed_skipped } since the last lewd_oneway_stats_reset(). Table built on the caller's lua_State (raw<1>).
static ::luabind::object lewd_oneway_stats_lua(lua_State* L)
{
	SLewdOnewayStats s;
	lewd_oneway_stats_get(s);
	::luabind::object t = ::luabind::newtable(L);
	t["oneway_contacts"] = int(s.oneway_contacts);
	t["fixed_releases"] = int(s.fixed_releases);
	t["skipped_hull_reactions"] = int(s.skipped_hull_reactions);
	t["fixed_skipped"] = int(s.fixed_skipped);
	t["hull_release_blocked"] = int(lewd_hull_release_blocked()); // light hull x fixed piece: normal contacts
	t["site_dynamic"] = int(s.site_dynamic); // per-path pusher/pushed pairs
	t["site_raymotion"] = int(s.site_raymotion);
	t["site_other"] = int(s.site_other);
	return t;
}

static void lewd_oneway_stats_reset_lua() { lewd_oneway_stats_reset(); }

// LEWD rubble cost diagnostic: lewd_rubble_diag(reset) -> per-frame averages since the last reset (PhysicObject.cpp)
// plus the engine's rs_stats timers (filled only while rs_stats is on).
void lewd_rubble_diag_get(u32& frames, u32& upd_calls, u32& upd_rest, float& upd_ms, u32& rnd_main, u32& rnd_shadow, bool reset);
static ::luabind::object lewd_rubble_diag_lua(lua_State* L, bool reset)
{
	u32 frames, uc, ur, rm, rs;
	float ums;
	lewd_rubble_diag_get(frames, uc, ur, ums, rm, rs, reset);
	const float f = frames ? float(frames) : 1.f;
	::luabind::object t = ::luabind::newtable(L);
	t["frames"] = int(frames);
	t["phobj_updates"] = uc / f; // CPhysicObject::UpdateCL calls per frame
	t["phobj_resting"] = ur / f; // of those: resting shells
	t["phobj_update_ms"] = ums / f; // time in the ones that ran (ms per frame)
	t["phobj_render_main"] = rm / f; // renderable_Render calls per frame, main / light passes
	t["phobj_render_shadow"] = rs / f; // ... shadow-map passes
	CStats* S = Device.Statistic;
	t["uclients_ms"] = S->UpdateClient.result;
	t["crows"] = int(S->UpdateClient_crows);
	t["objects_active"] = int(S->UpdateClient_active);
	t["objects_total"] = int(S->UpdateClient_total);
	t["physics_ms"] = S->Physics.result;
	t["engine_ms"] = S->EngineTOTAL.result;
	t["render_ms"] = S->RenderTOTAL.result;
	t["r_calc_ms"] = S->RenderCALC.result;
	t["skeletons_ms"] = S->Animation.result;
	t["skeletons_n"] = int(S->Animation.count);
	t["r_dump_ms"] = S->RenderDUMP.result;
	t["s_calc_ms"] = S->RenderDUMP_Scalc.result;
	t["s_render_ms"] = S->RenderDUMP_Srender.result;
	t["frame_ms"] = Device.fTimeDelta * 1000.f;
	return t;
}
static u32 lewd_set_hull_pass_materials_lua(LPCSTR list) { return lewd_hull_pass_set(list); }
static u32 lewd_hull_pass_skips_lua() { return lewd_hull_pass_skips(); }

#pragma optimize("s",on)
void lewd_engine_feature_add(LPCSTR name); // script_ini_file_script.cpp

void cphysics_shell_scripted::script_register(lua_State* L)
{
	lewd_engine_feature_add("collision_filters"); // LEWD B1
	lewd_engine_feature_add("ignore_light"); // LEWD B1+ ignore_light
	lewd_engine_feature_add("oneway_contacts"); // LEWD oneway hull contacts
	lewd_engine_feature_add("oneway_fixed_release"); // v2: fixed pushed pieces released post-step + stats
	lewd_engine_feature_add("oneway_chunks"); // v3: set_oneway_candidate alias, chunks inherit oneway_pushed
	lewd_engine_feature_add("oneway_hull_release_mass"); // fixed pieces released only by hulls >= lewd_hull_release_min_mass (20 t)
	lewd_engine_feature_add("sleep_factor"); // t72: shell:set_sleep_factor(k)
	lewd_engine_feature_add("collide_snd_gate"); // t72: lewd_collide_snd_min_speed / _gap_ms
	lewd_engine_feature_add("hull_pass_mtls"); // t72: lewd_set_hull_pass_materials(list), console lewd_hull_ignore_mtl
	module(L)
	[
		class_<cphysics_shell_scripted>("physics_shell")
		.def("apply_force",
		     (void (cphysics_shell_scripted::*)(float, float, float))(&cphysics_shell_scripted::applyForce))

		// demonized: apply_torque
		.def("apply_torque",
			(void (cphysics_shell_scripted::*)(float, float, float))(&cphysics_shell_scripted::applyTorque))

		.def("set_force_exact_integration", &cphysics_shell_scripted::setForceExactIntegration)
		.def("apply_rel_torque",
			(void (cphysics_shell_scripted::*)(float, float, float))(&cphysics_shell_scripted::applyRelTorque))

		.def("get_element_by_bone_name",
		     (cphysics_element_scripted*(cphysics_shell_scripted::*)(LPCSTR))(&cphysics_shell_scripted::get_Element))
		.def("get_element_by_bone_id",
		     (cphysics_element_scripted*(cphysics_shell_scripted::*)(u16))(&cphysics_shell_scripted::get_Element))
		.def("get_element_by_order",
		     (cphysics_element_scripted*(cphysics_shell_scripted::*)(u16))(&cphysics_shell_scripted::
			     get_ElementByStoreOrder))
		.def("get_elements_number", &cphysics_shell_scripted::get_ElementsNumber)
		.def("get_joint_by_bone_name",
		     (cphysics_joint_scripted*(cphysics_shell_scripted::*)(LPCSTR))(&cphysics_shell_scripted::get_Joint))
		.def("get_joint_by_bone_id",
		     (cphysics_joint_scripted*(cphysics_shell_scripted::*)(u16))(&cphysics_shell_scripted::get_Joint))
		.def("get_joint_by_order", &cphysics_shell_scripted::get_JointByStoreOrder)
		.def("get_joints_number", &cphysics_shell_scripted::get_JointsNumber)
		.def("block_breaking", &cphysics_shell_scripted::BlockBreaking)
		.def("unblock_breaking", &cphysics_shell_scripted::UnblockBreaking)
		.def("is_breaking_blocked", &cphysics_shell_scripted::IsBreakingBlocked)
		.def("is_breakable", &cphysics_shell_scripted::isBreakable)
		.def("get_linear_vel", &cphysics_shell_scripted::get_LinearVel)
		.def("set_linear_vel", &cphysics_shell_scripted::set_LinearVel)
		.def("get_angular_vel", &cphysics_shell_scripted::get_AngularVel)
		.def("set_angular_vel", &cphysics_shell_scripted::set_AngularVel)
		.def("freeze", &cphysics_shell_scripted::freeze)
		.def("unfreeze", &cphysics_shell_scripted::unfreeze)
		.def("set_scale", (void (cphysics_shell_scripted::*)(Fvector)) & cphysics_shell_scripted::SetScale)
		.def("set_scale", (void (cphysics_shell_scripted::*)(float)) & cphysics_shell_scripted::SetScale)
		.def("get_scale", &cphysics_shell_scripted::GetScale)
		.def("get_mass", &cphysics_shell_scripted::GetMass)
		.def("set_velocity_divisors", &cphysics_shell_scripted::set_velocity_divisors)
		.def("set_air_resistance", &cphysics_shell_scripted::set_air_resistance)
		.def("set_dynamic_limits", &cphysics_shell_scripted::set_DynamicLimits)

		// LEWD B1: collision filters (two-way, whole shell, persistent)
		.def("set_ignore_static", &cphysics_shell_scripted::set_ignore_static)
		.def("get_ignore_static", &cphysics_shell_scripted::get_ignore_static)
		.def("set_dynamic_class", &cphysics_shell_scripted::set_dynamic_class)
		.def("is_dynamic_class", &cphysics_shell_scripted::is_dynamic_class)
		.def("set_ignore_dynamic", &cphysics_shell_scripted::set_ignore_dynamic)
		.def("get_ignore_dynamic", &cphysics_shell_scripted::get_ignore_dynamic)
		.def("set_ignore_character", &cphysics_shell_scripted::set_ignore_character)
		.def("get_ignore_character", &cphysics_shell_scripted::get_ignore_character)
		.def("set_small", &cphysics_shell_scripted::set_small)
		.def("is_small", &cphysics_shell_scripted::is_small)
		.def("set_ignore_small", &cphysics_shell_scripted::set_ignore_small)
		.def("get_ignore_small", &cphysics_shell_scripted::get_ignore_small)
		.def("set_ragdoll", &cphysics_shell_scripted::set_ragdoll)
		.def("is_ragdoll", &cphysics_shell_scripted::is_ragdoll)
		.def("set_ignore_ragdoll", &cphysics_shell_scripted::set_ignore_ragdoll)
		.def("get_ignore_ragdoll", &cphysics_shell_scripted::get_ignore_ragdoll)
		.def("set_animated_class", &cphysics_shell_scripted::set_animated_class)
		.def("is_animated_class", &cphysics_shell_scripted::is_animated_class)
		.def("set_ignore_animated", &cphysics_shell_scripted::set_ignore_animated)
		.def("get_ignore_animated", &cphysics_shell_scripted::get_ignore_animated)
		.def("get_collide_class_bits", &cphysics_shell_scripted::get_collide_class_bits)
		.def("set_collide_class_bits", &cphysics_shell_scripted::set_collide_class_bits)
		// LEWD B1+: ignore collisions with dynamic shells lighter than kg (0 = off)
		.def("set_ignore_light", &cphysics_shell_scripted::set_ignore_light)
		.def("get_ignore_light", &cphysics_shell_scripted::get_ignore_light)
		// LEWD oneway_contacts: hull (pusher) x piece (pushed) contacts move the piece only
		.def("set_oneway_pusher", &cphysics_shell_scripted::set_oneway_pusher)
		.def("get_oneway_pusher", &cphysics_shell_scripted::get_oneway_pusher)
		.def("set_oneway_pushed", &cphysics_shell_scripted::set_oneway_pushed)
		.def("get_oneway_pushed", &cphysics_shell_scripted::get_oneway_pushed)
		// alias used by LEWD Levels for live pieces (same flag as oneway_pushed)
		.def("set_oneway_candidate", &cphysics_shell_scripted::set_oneway_pushed)
		.def("get_oneway_candidate", &cphysics_shell_scripted::get_oneway_pushed)

		// LEWD B6: centre of mass / mass
		.def("set_mass_center", &cphysics_shell_scripted::set_mass_center)
		.def("get_mass_center", &cphysics_shell_scripted::get_mass_center)
		.def("get_mass_center_world", &cphysics_shell_scripted::get_mass_center_world)
		.def("set_sleep_factor", &cphysics_shell_scripted::set_sleep_factor)
		.def("set_mass", &cphysics_shell_scripted::set_mass),

		// LEWD oneway_contacts: global counters since the last reset
		def("lewd_oneway_stats", &lewd_oneway_stats_lua, raw<1>()),
		def("lewd_oneway_stats_reset", &lewd_oneway_stats_reset_lua),
		def("lewd_rubble_diag", &lewd_rubble_diag_lua, raw<1>()),
		// LEWD t72: oneway pusher hulls drive through these static materials (bushes)
		def("lewd_set_hull_pass_materials", &lewd_set_hull_pass_materials_lua),
		def("lewd_hull_pass_skips", &lewd_hull_pass_skips_lua)
	];
}

/*
void CPhysicsJoint::script_register(lua_State *L)
{
	module(L)
		[
			class_<CPhysicsJoint>("physics_joint")
			.def("get_bone_id",							&CPhysicsJoint::BoneID)
			.def("get_first_element",					&CPhysicsJoint::PFirst_element)
			.def("get_stcond_element",					&CPhysicsJoint::PSecond_element)
			.def("set_anchor_global",					(void(CPhysicsJoint::*)(const float,const float,const float))(&CPhysicsJoint::SetAnchor))
			.def("set_anchor_vs_first_element",			(void(CPhysicsJoint::*)(const float,const float,const float))(&CPhysicsJoint::SetAnchorVsFirstElement))
			.def("set_anchor_vs_second_element",		(void(CPhysicsJoint::*)(const float,const float,const float))(&CPhysicsJoint::SetAnchorVsSecondElement))
			.def("get_axes_number",						&CPhysicsJoint::GetAxesNumber)
			.def("set_axis_spring_dumping_factors",		&CPhysicsJoint::SetAxisSDfactors)
			.def("set_joint_spring_dumping_factors",	&CPhysicsJoint::SetJointSDfactors)
			.def("set_axis_dir_global",					(void(CPhysicsJoint::*)(const float,const float,const float,const int ))(&CPhysicsJoint::SetAxisDir))
			.def("set_axis_dir_vs_first_element",		(void(CPhysicsJoint::*)(const float,const float,const float,const int ))(&CPhysicsJoint::SetAxisDirVsFirstElement))
			.def("set_axis_dir_vs_second_element",		(void(CPhysicsJoint::*)(const float,const float,const float,const int ))(&CPhysicsJoint::SetAxisDirVsSecondElement))
			.def("set_limits",							&CPhysicsJoint::SetLimits)
			.def("set_max_force_and_velocity",			&CPhysicsJoint::SetForceAndVelocity)
			.def("get_max_force_and_velocity",			&CPhysicsJoint::GetMaxForceAndVelocity)
			.def("get_axis_angle",						&CPhysicsJoint::GetAxisAngle)
			.def("get_limits",							&CPhysicsJoint::GetLimits,out_value<2>() + out_value<3>())
			.def("get_axis_dir",						&CPhysicsJoint::GetAxisDirDynamic)
			.def("get_anchor",							&CPhysicsJoint::GetAnchorDynamic)
			.def("is_breakable",						&CPhysicsJoint::isBreakable)
		];
}*/
