#include "pch_script.h"
#include "lewd_root_lift.h"
#include "script_game_object.h"
#include "GameObject.h"
#include "../Include/xrRender/Kinematics.h"

// LEWD Winter (packed snow): game_object:set_root_lift(y) lifts the object's whole skeleton by y metres
// (-2..2) above its origin. Rendering, hit boxes, bone positions, attachments and the actor's eye follow;
// the physics capsule, XFORM and AI paths stay on the real ground. Foot IK is off while lifted.
// 0 (the default) changes nothing. Lost when the visual changes: scripts set it every update.
static IKinematics* lewd_lift_kinematics(CScriptGameObject* obj)
{
	if (!obj)
		return nullptr;
	IRenderVisual* v = obj->object().Visual();
	return v ? v->dcast_PKinematics() : nullptr;
}

void lewd_set_root_lift(CScriptGameObject* obj, float y)
{
	if (IKinematics* k = lewd_lift_kinematics(obj))
		k->LL_SetRootLift(y);
}

float lewd_get_root_lift(CScriptGameObject* obj)
{
	IKinematics* k = lewd_lift_kinematics(obj);
	return k ? k->LL_GetRootLift() : 0.f;
}
