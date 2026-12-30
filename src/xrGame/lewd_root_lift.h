#pragma once
// LEWD Winter (packed snow): lift a character's whole skeleton above its real ground position.
class CScriptGameObject;
void lewd_set_root_lift(CScriptGameObject* obj, float y);
float lewd_get_root_lift(CScriptGameObject* obj);
class CEntityAlive;
// engine side: a dead character or one attached to a holder (car seat, mounted gun) never keeps a lift
void lewd_root_lift_guard(CEntityAlive* e);
void lewd_root_lift_clear(CEntityAlive* e);
