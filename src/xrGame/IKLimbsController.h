#pragma once


#include "IK/IKLimb.h"
#include "pose_extrapolation.h"
#include "ik_object_shift.h"
class IKinematicsAnimated;
class CGameObject;
class CBlend;
struct SIKCrlCalcData;


class CIKLimbsController
{
private:
	static const u16 max_size = 4;

public:
	CIKLimbsController();
	void Create(CGameObject* O);
	void Destroy(CGameObject* O);
public:
	void PlayLegs(CBlend* b);
	void Update();
	float Shift() { return _object_shift.shift(); }
	// LEWD vehicle crew: no foot IK while a crew member waits at the exit point in his seat pose (crew_detach_to_die);
	// the feet of a seat pose reached for the ground and stretched the legs (awmt7: pelvis 0.25-0.61 m over the foot)
	bool lewd_off = false;
private:
	void Calculate();
	void LimbCalculate(SCalculateData& cd);
	void ShiftObject(const SCalculateData cd[max_size]);
	float StaticObjectShift(const SCalculateData cd[max_size]);
	float LegLengthShiftLimit(float current_shift, const SCalculateData cd[max_size]);
	bool PredictObjectShift(const SCalculateData cd[max_size]);
	void ObjectShift(float static_shift, const SCalculateData cd[max_size]);
	bool LimbUpdate(CIKLimb& L, ik_anim_error& error);
	void SkipAnimation(const ik_anim_error& error);
	void LimbSetup();

private:
	static void __stdcall IKVisualCallback(IKinematics* K);

private:
	CBlend* m_legs_blend;
	CGameObject* m_object;
	xr_vector<CIKLimb> _bone_chains;
	object_shift _object_shift;
	extrapolation::points _pose_extrapolation;
	u32 m_last_animation_error_time = 0;
	bool m_animation_error_logged = false;

#ifdef	DEBUG
	LPCSTR			anim_name;
	LPCSTR			anim_set_name;
#endif
};
