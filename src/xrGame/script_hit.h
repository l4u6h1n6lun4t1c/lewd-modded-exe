////////////////////////////////////////////////////////////////////////////
//	Module 		: script_hit.h
//	Created 	: 06.02.2004
//  Modified 	: 24.06.2004
//	Author		: Dmitriy Iassenev
//	Description : XRay Script hit class
////////////////////////////////////////////////////////////////////////////

#pragma once

#include "alife_space.h"
#include "script_export_space.h"

struct SHit;
class CScriptGameObject;

class CScriptHit
{
public:
	float m_fPower;
	Fvector m_tDirection;
	shared_str m_caBoneName;
	CScriptGameObject* m_tpDraftsman;
	float m_fImpulse;
	int m_tHitType;
	u16 m_tpWeaponID;
	u32 bulletId;
	// LEWD hit_world_point: world impact point set from Lua (hit:set_world_point(v)); game_object:hit() then
	// sends it in the hit's bone space (root bone when the hit has no valid bone). Unset = vanilla.
	Fvector m_lewd_world_point;
	bool m_lewd_has_world_point;

public:
	IC CScriptHit();
	IC CScriptHit(const CScriptHit* tpLuaHit);
	IC CScriptHit(const SHit* tpHit);
	virtual ~CScriptHit();
	IC LPCSTR get_bone_name() const;
	IC void set_bone_name(LPCSTR bone_name);
	IC void set_world_point(const Fvector& p);
	IC void clear_world_point();
DECLARE_SCRIPT_REGISTER_FUNCTION
};

#include "script_hit_inline.h"
