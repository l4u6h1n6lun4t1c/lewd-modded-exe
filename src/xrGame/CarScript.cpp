#include "pch_script.h"
#include "alife_space.h"
#include "Car.h"
#include "CarWeapon.h"
#include "script_game_object.h"

using namespace luabind;

#pragma optimize("s",on)
void lewd_engine_feature_add(LPCSTR name); // script_ini_file_script.cpp

// LEWD vehicle crew: overloads instead of default args, and the crew list as a table built on the caller's state
static bool car_crew_attach2(CCar* c, CScriptGameObject* npc, LPCSTR bone) { return c->crew_attach(npc, bone, "", "", false); }
static bool car_crew_attach4(CCar* c, CScriptGameObject* npc, LPCSTR bone, LPCSTR body, LPCSTR legs) { return c->crew_attach(npc, bone, body, legs, false); }
static bool car_crew_attach5(CCar* c, CScriptGameObject* npc, LPCSTR bone, LPCSTR body, LPCSTR legs, bool hidden) { return c->crew_attach(npc, bone, body, legs, hidden); }
static ::luabind::object car_crew_list(CCar* c, lua_State* L)
{
	::luabind::object t = ::luabind::newtable(L);
	int n = 1;
	for (const CCar::SCrewSeat& s : c->crew())
	{
		::luabind::object e = ::luabind::newtable(L);
		e["id"] = s.npc_id;
		e["seat"] = s.bone_name.c_str();
		e["hidden"] = s.hidden;
		e["anim_body"] = s.anim_body.c_str();
		e["anim_legs"] = s.anim_legs.c_str();
		e["belt"] = s.belt_force;
		e["dying"] = s.dying;
		t[n++] = e;
	}
	return t;
}

void CCar::script_register(lua_State* L)
{
#ifdef CAR_NEW
	lewd_engine_feature_add("car_contact"); // LEWD B2
	lewd_engine_feature_add("car_drive_input"); // LEWD B13
#endif
	lewd_engine_feature_add("vehicle_crew"); // LEWD vehicle crew
	lewd_engine_feature_add("vehicle_crew_exit"); // LEWD vehicle crew: crew_set_exit (die at the exit point, death pose)
	lewd_engine_feature_add("vehicle_crew_exit_end"); // crew_set_exit plays the death clip from its last frame (any motion)
	lewd_engine_feature_add("vehicle_crew_dead_pose"); // crew_set_dead_pose / crew_hold_dead / crew_release_dead / crew_dead_held
	module(L)
	[
#ifdef CAR_NEW
		class_<CCar, bases<CGameObject, CHolderCustom, CExplosive>>("CCar")
#else
		class_<CCar, bases<CGameObject, CHolderCustom>>("CCar")
#endif
		.enum_("wpn_action")
		[
			value("eWpnDesiredDir", int(CCarWeapon::eWpnDesiredDir)),
			value("eWpnDesiredPos", int(CCarWeapon::eWpnDesiredPos)),
			value("eWpnActivate", int(CCarWeapon::eWpnActivate)),
			value("eWpnFire", int(CCarWeapon::eWpnFire)),
			value("eWpnAutoFire", int(CCarWeapon::eWpnAutoFire)),
			value("eWpnToDefaultDir", int(CCarWeapon::eWpnToDefaultDir))
		]
		.def("Action", &CCar::Action)
		//		.def("SetParam",		(void (CCar::*)(int,Fvector2)) &CCar::SetParam)
		.def("SetParam", (void (CCar::*)(int, Fvector))&CCar::SetParam)
		.def("CanHit", &CCar::WpnCanHit)
		.def("FireDirDiff", &CCar::FireDirDiff)
		.def("IsObjectVisible", &CCar::isObjectVisible)
		.def("HasWeapon", &CCar::HasWeapon)
		.def("CurrentVel", &CCar::CurrentVel)
		.def("GetSpeed", &CCar::GetSpeed)
		.def("SetTargetSpeed", &CCar::SetTargetSpeed)
		.def("ClearTargetSpeed", &CCar::ClearTargetSpeed)
		.def("SetThrottle", &CCar::SetThrottle)
		.def("SetSteer", &CCar::SetSteer)
		.def("GetWheelFriction", &CCar::GetWheelFriction)
		.def("SetWheelFriction", &CCar::SetWheelFriction)
		.def("TransmissionUp", &CCar::TransmissionUp)
		.def("TransmissionDown", &CCar::TransmissionDown)
		.def("CurrentTransmission", &CCar::CurrentTransmission)
		.def("Transmission", &CCar::Transmission)
		.def("RefWheelMaxSpeed", &CCar::RefWheelMaxSpeed)
		.def("EnginePower", &CCar::EnginePower)
		.def("EngineCurTorque", &CCar::EngineCurTorque)
		.def("DoorOpen", &CCar::DoorOpen)
		.def("DoorClose", &CCar::DoorClose)
		.def("DoorUse", &CCar::DoorUse)
		.def("DoorSwitch", &CCar::DoorSwitch)
		.def("IsDoor", (bool (CCar::*)(u16))&CCar::is_Door)
		.def("GetfHealth", &CCar::GetfHealth)
		.def("SetfHealth", &CCar::SetfHealth)
		.def("SetExplodeTime", &CCar::SetExplodeTime)
		.def("ExplodeTime", &CCar::ExplodeTime)
		.def("CarExplode", &CCar::CarExplode)
		/************************************************** added by Ray Twitty (aka Shadows) START **************************************************/
		.def("GetfFuel", &CCar::GetfFuel)
		.def("SetfFuel", &CCar::SetfFuel)
		.def("GetfFuelTank", &CCar::GetfFuelTank)
		.def("SetfFuelTank", &CCar::SetfFuelTank)
		.def("GetfFuelConsumption", &CCar::GetfFuelConsumption)
		.def("SetfFuelConsumption", &CCar::SetfFuelConsumption)
		.def("ChangefFuel", &CCar::ChangefFuel)
		.def("ChangefHealth", &CCar::ChangefHealth)
		.def("PlayDamageParticles", &CCar::PlayDamageParticles)
		.def("StopDamageParticles", &CCar::StopDamageParticles)
		.def("StartEngine", &CCar::StartEngine)
		.def("StopEngine", &CCar::StopEngine)
		.def("IsActiveEngine", &CCar::isActiveEngine)
		.def("HandBreak", &CCar::HandBreak)
		.def("ReleaseHandBreak", &CCar::ReleaseHandBreak)
		.def("GetRPM", &CCar::GetRPM)
		.def("SetRPM", &CCar::SetRPM)
		/*************************************************** added by Ray Twitty (aka Shadows) END ***************************************************/

#ifdef CAR_NEW
		.def("SetUseAction", &CCar::SetUseAction)
		.def("GetZoomFactor", &CCar::GetZoomFactor)
		.def("GetViewportNear", &CCar::GetViewportNear)
		.def("SetViewportNear", &CCar::SetViewportNear)
		.def("IsScopeEnable", &CCar::IsScopeEnable)
		.def("GetScopeSize", &CCar::GetScopeSize)
		.def("GetScopeActive", &CCar::GetScopeActive)
		.def("SetScopeActive", &CCar::SetScopeActive)

		.def("CCarDrone_GetPowerEfficiency", &CCar::CCarDrone_GetPowerEfficiency)
		.def("CCarDrone_SetPowerEfficiency", &CCar::CCarDrone_SetPowerEfficiency)

		.def("VisualCamera_GetDesireAngle", &CCar::VisualCamera_GetDesireAngle)
		.def("VisualCamera_GetRotXCur", &CCar::VisualCamera_GetRotXCur)
		.def("VisualCamera_GetRotYCur", &CCar::VisualCamera_GetRotYCur)

		// LEWD B2: contact callback (callback.car_on_contact), default off
		.def("set_contact_callback_enabled", &CCar::set_contact_callback_enabled)
		.def("get_contact_callback_enabled", &CCar::get_contact_callback_enabled)
		.def("set_contact_callback_filter", &CCar::set_contact_callback_filter)
		.def("set_contact_callback_max", &CCar::set_contact_callback_max)
		.def("get_contact_callback_stats", &CCar::get_contact_callback_stats)
		.def("reset_contact_callback_stats", &CCar::reset_contact_callback_stats)
		// LEWD B13: drive input for driverless cars (no-op, returns false, while an actor owns the car)
		.def("SetDriveInput", &CCar::SetDriveInput)
#endif
		// LEWD vehicle crew (CarCrew.cpp)
		.def("crew_attach", &car_crew_attach2)
		.def("crew_attach", &car_crew_attach4)
		.def("crew_attach", &car_crew_attach5)
		.def("crew_detach", &CCar::crew_detach)
		.def("crew_detach", &CCar::crew_detach_default)
		.def("crew_detach_to_die", &CCar::crew_detach_to_die)
		.def("crew_list", &car_crew_list, raw<2>())
		.def("crew_count", &CCar::crew_count)
		.def("crew_has", &CCar::crew_has)
		.def("crew_set_offset", &CCar::crew_set_offset)
		.def("crew_set_hidden", &CCar::crew_set_hidden)
		.def("crew_set_anims", &CCar::crew_set_anims)
		.def("crew_seatbelt", &CCar::crew_seatbelt)
		.def("crew_set_exit", &CCar::crew_set_exit)
		.def("crew_set_exit", &CCar::crew_set_exit2)
		.def("crew_set_dead_pose", &CCar::crew_set_dead_pose)
		.def("crew_hold_dead", &CCar::crew_hold_dead)
		.def("crew_release_dead", &CCar::crew_release_dead)
		.def("crew_dead_held", &CCar::crew_dead_held)
		.def("crew_kill_all", &CCar::crew_kill_all_lua)
		.def("crew_release_belts", &CCar::crew_release_belts)
		.def(constructor<>())
	];
}
