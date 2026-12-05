#pragma once

#include "script_export_space.h"

struct shader_bus_registrator
{
DECLARE_SCRIPT_REGISTER_FUNCTION
};

class CScriptGameObject;
// LEWD t80: per-object base colour tint of an object's whole visual (game_object:set_visual_tint / clear_visual_tint)
void lewd_set_visual_tint(CScriptGameObject* obj, float r, float g, float b, float a_char);
void lewd_clear_visual_tint(CScriptGameObject* obj);
