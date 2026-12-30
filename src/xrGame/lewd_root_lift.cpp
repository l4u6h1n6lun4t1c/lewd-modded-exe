#include "pch_script.h"
#include "lewd_root_lift.h"
#include "script_game_object.h"
#include "GameObject.h"
#include "../Include/xrRender/Kinematics.h"
#include "entity_alive.h"
#include "Actor.h"
#include "ai/stalker/ai_stalker.h"

// LEWD Winter (packed snow): game_object:set_root_lift(y) lifts the object's whole skeleton by y metres
// (-2..2) above its origin. Rendering, hit boxes, bone positions, attachments and the actor's eye follow;
// the physics capsule, XFORM and AI paths stay on the real ground. Foot IK is off while lifted.
// 0 (the default) changes nothing. Lost when the visual changes: scripts set it every update.
// Dead characters and characters attached to a holder (car seat, mounted gun) always get 0: the setter refuses,
// and lewd_root_lift_guard() drops an active lift on death and on boarding.
static IKinematics* lewd_lift_kinematics(CScriptGameObject* obj)
{
	if (!obj)
		return nullptr;
	IRenderVisual* v = obj->object().Visual();
	return v ? v->dcast_PKinematics() : nullptr;
}

static bool lewd_lift_allowed(CGameObject* o)
{
	CEntityAlive* e = smart_cast<CEntityAlive*>(o);
	if (e && !e->g_Alive())
		return false;
	if (CActor* a = smart_cast<CActor*>(o))
		if (a->Holder())
			return false;
	if (CAI_Stalker* s = smart_cast<CAI_Stalker*>(o))
		if (s->Holder())
			return false;
	return true;
}

void lewd_set_root_lift(CScriptGameObject* obj, float y)
{
	if (IKinematics* k = lewd_lift_kinematics(obj))
		k->LL_SetRootLift(lewd_lift_allowed(&obj->object()) ? y : 0.f);
}

void lewd_root_lift_guard(CEntityAlive* e)
{
	if (!e)
		return;
	IRenderVisual* v = e->Visual();
	IKinematics* k = v ? v->dcast_PKinematics() : nullptr;
	if (k && k->LL_GetRootLift() != 0.f && !lewd_lift_allowed(e))
		k->LL_SetRootLift(0.f);
}

float lewd_get_root_lift(CScriptGameObject* obj)
{
	IKinematics* k = lewd_lift_kinematics(obj);
	return k ? k->LL_GetRootLift() : 0.f;
}

void lewd_root_lift_clear(CEntityAlive* e)
{
	if (!e)
		return;
	IRenderVisual* v = e->Visual();
	if (IKinematics* k = v ? v->dcast_PKinematics() : nullptr)
		k->LL_SetRootLift(0.f);
}
