#pragma once

//#if 0

#include "entity.h"
//#include "../xrphysics/PHDynamicData.h"
#include "../xrphysics/PhysicsShell.h"
#include "../xrphysics/phupdateobject.h"
#include "script_entity.h"
#include "CarLights.h"
//#include "phobject.h"
#include "holder_custom.h"
#include "PHSkeleton.h"
#include "DamagableItem.h"
#include "phcollisiondamagereceiver.h"
#include "CarDamageParticles.h"
#include "xrserver_objects_alife.h"
#include "CarDamageParticles.h"
#include "hit_immunity.h"
#include "Explosive.h"
#include "PHDestroyable.h"
#include "DelayedActionFuse.h"
// refs
class ENGINE_API CBoneInstance;
class CActor;
class CInventory;
class CSE_PHSkeleton;
class CCarWeapon;
struct dxGeomUserData;
struct dSurfaceParameters;
// defs

#ifdef DEBUG
	#include "../xrEngine/StatGraph.h"
	#include "PHDebug.h"
#endif

#ifdef CAR_NEW
#include "CarDrone.h"
#endif

class CScriptEntityAction;
class car_memory;
class CAI_Stalker;
class CScriptGameObject;

class CCar :
	public CEntity,
	public CScriptEntity,
	public CPHUpdateObject,
	public CHolderCustom,
	public CPHSkeleton,
	public CDamagableItem,
	public CPHDestroyable,
	public CPHCollisionDamageReceiver,
	public CHitImmunity,
	public CExplosive,
	public CDelayedActionFuse
{
private:
	collide::rq_results RQR;

#ifdef DEBUG
	CFunctionGraph 					m_dbg_power_rpm			;
	CFunctionGraph 					m_dbg_torque_rpm		;
	CStatGraph	   					*m_dbg_dynamic_plot		;
	bool							b_plots					;
	float _stdcall			TorqueRpmFun		(float rpm)		{return Parabola(rpm)/rpm;}
	void 					InitDebug			()				;
	void 					DbgSheduleUpdate	()				;
	void 					DbgUbdateCl			()				;
	void 					DbgCreatePlots		()				;
	void 					DBgClearPlots		()				;
#endif
	////////////////////////////////////////////////////////////////////	
	Flags16 async_calls;
	static const u16 cAsCallsnum = 3;

	enum EAsyncCalls
	{
		ascSndTransmission = 1 << 0,
		ascSndStall = 1 << 1,
		ascExhoustStop = 1 << 2,
		ascLast = 1 << cAsCallsnum
	};

	void ASCUpdate();
	void ASCUpdate(EAsyncCalls c);
	void AscCall(EAsyncCalls c);
	////////////////////////////////////////////////////////////////////////////////////////
	virtual bool CanRemoveObject();
	////////////////////////////////////////////////////////////////////////
	static BONE_P_MAP bone_map; //interface for PhysicsShell
	static void ActorObstacleCallback(bool& do_colide, bool bo1, dContact& c, SGameMtl* material_1,
	                                  SGameMtl* material_2);
	virtual void PhDataUpdate(float step);
	virtual void PhTune(float step);
	/////////////////////////////////////////////////////////////////////////
	virtual void ApplyDamage(u16 level);
	virtual float Health() { return GetfHealth(); }
	virtual void ChangeCondition(float fDeltaCondition);

	virtual void StartTimerEffects()
	{
	};
	//////////////////////////////////////////////////////////////////////////////////////////////////////////////
	virtual CPhysicsShellHolder* PPhysicsShellHolder() { return static_cast<CPhysicsShellHolder*>(this); }
	virtual ICollisionDamageReceiver* PHCollisionDamageReceiver() { return this; }

	////////////////////////////////////////////////////////////////////////
	CCarDamageParticles m_damage_particles;
	///////////////////////////////////////////////////////////////////////
protected:
	enum ECarCamType
	{
		ectFirst = 0,
		ectChase,
		ectFree
	};

public:


	bool rsp, lsp, fwp, bkp, brp;
	Fmatrix m_root_transform;
	Fvector m_exit_position;

	enum eStateDrive
	{
		drive,
		neutral
	};

	eStateDrive e_state_drive;

	enum eStateSteer
	{
		right,
		idle,
		left
	};

	eStateSteer e_state_steer;

	bool b_wheels_limited;
	bool b_engine_on;
	bool b_clutch;
	bool b_starting;
	bool b_stalling;
	bool b_breaks;
	bool b_transmission_switching;

	u32 m_dwStartTime;
	float m_fuel;
	float m_fuel_tank;
	float m_fuel_consumption;
	u16 m_driver_anim_type;

	float m_break_start;
	float m_break_time;
	float m_breaks_to_back_rate;
	float m_power_neutral_factor; //multiplier for power when accelerator is not pressed (0-1,0.25)
	bool b_exploded;

	struct SWheel :
		public CDamagableHealthItem
	{
		typedef CDamagableHealthItem inherited;
		u16 bone_id;
		bool inited;
		float radius;
		CPhysicsJoint* joint;
		CCar* car;

		struct SWheelCollisionParams
		{
			float spring_factor;
			float damping_factor;
			float mu_factor;
			SWheelCollisionParams();
		} collision_params;

		IC static void applywheelCollisionParams(const dxGeomUserData* ud, bool& do_colide, dContact& c,
		                                         SGameMtl* material_1, SGameMtl* material_2);
		static void WheellCollisionCallback(bool& do_colide, bool bo1, dContact& c, SGameMtl* material_1,
		                                    SGameMtl* material_2);

		void Init(); //asumptions: bone_map is 1. ini parsed 2. filled in 3. bone_id is set 
		void Load(LPCSTR section);
		void RestoreNetState(const CSE_ALifeCar::SWheelState& a_state);
		void SaveNetState(NET_Packet& P);
		void ApplyDriveAxisVel(float vel);
		void ApplyDriveAxisTorque(float torque);
		void ApplyDriveAxisVelTorque(float vel, float torque);
		void ApplySteerAxisVel(float vel);
		void ApplySteerAxisTorque(float torque);
		void ApplySteerAxisVelTorque(float vel, float torque);
		void SetSteerLoLimit(float lo);
		void SetSteerHiLimit(float hi);
		void SetSteerLimits(float hi, float lo);

		virtual void ApplyDamage(u16 level);

		SWheel(CCar* acar)
		{
			radius = 0.0f;
			bone_id = BI_NONE;
			car = acar;
			joint = NULL;
			inited = false;
		}
	};

	struct SWheelDrive
	{
		SWheel* pwheel;
		float pos_fvd;
		float gear_factor;
		void Init();
		void Drive();
		void Neutral();
		void UpdatePower();
		float ASpeed();

		void Load(LPCSTR /*section*/)
		{
		} ;
	};

	struct SWheelSteer
	{
		SWheel* pwheel;
		float pos_right;
		float lo_limit;
		float hi_limit;
		float steering_velocity;
		float steering_torque;
		bool limited; //zero limited for idle steering drive
		float GetSteerAngle();

		void Init();
		void SteerRight();
		void SteerLeft();
		void SteerIdle();
		void SteerTo(float k);
		void Limit();

		void Load(LPCSTR /*section*/)
		{
		} ;
	};

	struct SWheelBreak
	{
		SWheel* pwheel;
		float break_torque;
		float hand_break_torque;
		void Init();
		void Break(float k);
		void HandBreak();
		void Neutral();
		void Load(LPCSTR section);
	};

	struct SExhaust
	{
		u16 bone_id;
		Fmatrix transform;
		//Fvector				velocity;
		intrusive_ptr<CParticlesObject> p_pgobject;
		CPhysicsElement* pelement;
		CCar* pcar;
		void Init();
		void Play();
		void Stop();
		void Update();
		void Clear();

		SExhaust(CCar* acar)
		{
			bone_id = BI_NONE;
			pcar = acar;
			p_pgobject = NULL;
			pelement = NULL;
		}

		~SExhaust();
	};

	struct SDoor;

	struct SDoor :
		public CDamagableHealthItem
	{
		typedef CDamagableHealthItem inherited;
		u16 bone_id;
		CCar* pcar;
		bool update;
		CPhysicsJoint* joint;
		float torque;
		float a_vel;
		float pos_open;
		float opened_angle;
		float closed_angle;
		u32 open_time;

		struct SDoorway
		{
			Fvector2 door_plane_ext;
			_vector2<int> door_plane_axes;
			SDoor* door;
			SDoorway();
			void SPass();
			void Init(SDoor* adoor);
			void Trace(const Fvector& point, const Fvector& dir);
		};

		Fvector2 door_plane_ext;
		_vector2<int> door_plane_axes;
		Fvector door_dir_in_door;
		Fmatrix closed_door_form_in_object;
		void Use();
		void Switch();
		void Init();
		void Open();
		void Close();
		void Break();
		virtual void ApplyDamage(u16 level);
		void Update();
		float GetAngle();
		bool CanEnter(const Fvector& pos, const Fvector& dir, const Fvector& foot_pos);
		bool IsInArea(const Fvector& pos, const Fvector& dir);
		bool IsFront(const Fvector& pos, const Fvector& dir);
		bool CanExit(const Fvector& pos, const Fvector& dir);
		bool TestPass(const Fvector& pos, const Fvector& dir);
		//bool TestPass1(const Fvector& pos,const Fvector& dir);
		void GetExitPosition(Fvector& pos);
		void ApplyOpenTorque();
		void ApplyTorque(float atorque, float aa_vel);
		void ApplyCloseTorque();
		void NeutralTorque(float atorque);
		void ClosingToClosed();
		void ClosedToOpening();
		void PlaceInUpdate();
		void RemoveFromUpdate();
		void SaveNetState(NET_Packet& P);
		void RestoreNetState(const CSE_ALifeCar::SDoorState& a_state);
		void SetDefaultNetState();

		enum eState
		{
			opening,
			closing,
			opened,
			closed,
			broken
		};

		eState state;

		SDoor(CCar* acar)
		{
			update = false;
			pos_open = 0.0f;
			opened_angle = 0.0f;
			closed_angle = 0.0f;
			open_time = 0;
			bone_id = BI_NONE;
			pcar = acar;
			joint = NULL;
			state = closed;
			torque = 500.f;
			a_vel = M_PI;
		}
	};

	struct SCarSound
	{
		ref_sound snd_engine;
		ref_sound snd_engine_start;
		ref_sound snd_engine_stop;
		ref_sound snd_transmission;

		enum ESoundState
		{
			sndOff,
			sndStalling,
			sndStoping,
			sndStarting,
			sndDrive
		} eCarSound;

		void Update();
		void UpdateStarting();
		void UpdateStoping();
		void UpdateStalling();
		void UpdateDrive();
		void SwitchState(ESoundState new_state);
		void SetSoundPosition(ref_sound& snd);
		void SwitchOff();
		void SwitchOn();
		void Init();
		void Destroy();
		void Start();
		void Stop();
		void Stall();
		void Drive();
		void TransmissionSwitch();

		SCarSound(CCar* car);
		~SCarSound();
		Fvector relative_pos;
		float volume;
		u32 engine_start_delay; //snd_engine starts after engine_start_delay ms by snd_engine_start
		u32 time_state_start;
		CCar* pcar;
	} * m_car_sound;

private:
	typedef CEntity inherited;
private:
	CCarWeapon* m_car_weapon;
	float m_steer_angle;
	bool m_repairing;
	u16 m_bone_steer;
	CCameraBase* camera[3];
	CCameraBase* active_camera;

	Fvector m_camera_position;

	////////////////////////////////////////////////////
	friend struct SWheel;
	friend struct SDoor;

	xr_map<u16, SWheel> m_wheels_map;
	xr_vector<SWheelDrive> m_driving_wheels;
	xr_vector<SWheelSteer> m_steering_wheels;
	xr_vector<SWheelBreak> m_breaking_wheels;
	xr_vector<SExhaust> m_exhausts;
	shared_str m_exhaust_particles;
	xr_map<u16, SDoor> m_doors;
	xr_vector<SDoor*> m_doors_update;
	xr_vector<Fvector> m_gear_ratious;
	xr_vector<Fmatrix> m_sits_transforms; // m_sits_transforms[0] - driver_place
	float m_current_gear_ratio;

	/////////////////////////////////////////////////////////////
	bool b_auto_switch_transmission;

	/////////////////////////////////////////////////////////////
	float m_doors_torque_factor;
	/////////////////////////////////////////////////////////////

	float m_max_power; //best rpm
	float m_power_increment_factor;
	float m_power_decrement_factor;
	float m_rpm_increment_factor;
	float m_rpm_decrement_factor;
	/////////////////////porabola
	float m_a, m_b, m_c;

	float m_current_engine_power;
	float m_current_rpm;

	float m_axle_friction;

	float m_fSaveMaxRPM;
	float m_max_rpm;
	float m_min_rpm;
	float m_power_rpm; //max power
	float m_torque_rpm; //max torque


	float m_steering_speed;
	float m_ref_radius;
	bool m_speed_governed;
	float m_target_speed;
	float m_throttle;
	size_t m_current_transmission_num;
	///////////////////////////////////////////////////
	CCarLights m_lights;
	////////////////////////////////////////////////////
	/////////////////////////////////////////////////
	void InitParabola();
	float _stdcall Parabola(float rpm);
	//float GetSteerAngle();
	void LimitWheels();
	void Drive();
	void Starter();
	void StartEngine();
	void StopEngine();
	void Stall();
	void Clutch();
	void Unclutch();
	void SwitchEngine();
	void NeutralDrive();
	void UpdatePower();
	void ReleasePedals();
	void ResetKeys();

	////////////////////////////////////////////////////////////////////////////
	float RefWheelMaxSpeed();
	float EngineCurTorque();
	float RefWheelCurTorque();
	float EnginePower();
	float EngineDriveSpeed();
	float DriveWheelsMeanAngleRate();
	IC float EngineRpmFromWheels() { return _abs(DriveWheelsMeanAngleRate() * m_current_gear_ratio); }
	/////////////////////////////////////////////////////////////////////////	
	void SteerRight();
	void SteerLeft();
	void SteerIdle();
	void Transmission(size_t num);
	void CircleSwitchTransmission();
	void TransmissionUp();
	void TransmissionDown();
	IC size_t CurrentTransmission() { return m_current_transmission_num; }
	void PressRight();
	void PressLeft();
	void PressForward();
	void PressBack();
	void PressBreaks();

	void ReleaseRight();
	void ReleaseLeft();
	void ReleaseForward();
	void ReleaseBack();
	void ReleaseBreaks();
	void Revert();
	float EffectiveGravity();
	float AntiGravityAccel();
	float GravityFactorImpulse();
	void StartBreaking();
	void StopBreaking();
	void UpdateBack();

	void HandBreak();
	void ReleaseHandBreak();
	void DriveForward();
	void DriveBack();
	void ParseDefinitions();
	void CreateSkeleton(CSE_Abstract* po); //creates m_pPhysicsShell
	void Init();

	void PlayExhausts();
	void StopExhausts();
	void UpdateExhausts();
	void ClearExhausts();
	void UpdateFuel(float time_delta);
	float AddFuel(float ammount); //ammount - fuel to load, ret - fuel loaded
	void CarExplode();
	/************************************************** added by Ray Twitty (aka Shadows) START **************************************************/
	//Alundaio
#ifdef ENABLE_CAR
	float GetfFuel();
	void SetfFuel(float fuel);
	float GetfFuelTank();
	void SetfFuelTank(float fuel_tank);
	float GetfFuelConsumption();
	void SetfFuelConsumption(float fuel_consumption);
	void ChangefFuel(float fuel);
	void ChangefHealth(float health);

	void PlayDamageParticles()
	{
		m_damage_particles.Play1(this);
		m_damage_particles.Play2(this);
	}

	void StopDamageParticles()
	{
		m_damage_particles.Stop1(this);
		m_damage_particles.Stop2(this);
	}

	bool isActiveEngine();
	float GetRPM() { return m_current_rpm; }
	void SetRPM(float val) { m_current_rpm = val; }
#endif
	//-Alundaio
	/*************************************************** added by Ray Twitty (aka Shadows) END ***************************************************/
	////////////////////////////////////////////		////////

	void OnCameraChange(int type);


	bool HUDview() { return IsFocused(); }

	static void _BCL cb_Steer(CBoneInstance* B);
	virtual void Hit(SHit* pHDS);
	virtual void Die(CObject* who);
	virtual void PHHit(SHit& H);
	bool WheelHit(float P, s16 element, ALife::EHitType hit_type);
	bool DoorHit(float P, s16 element, ALife::EHitType hit_type);
public:
	virtual bool allowWeapon() const { return true; };
	virtual bool HUDView() const;
	virtual Fvector ExitPosition();
	virtual Fvector ExitVelocity();
	void GetVelocity(Fvector& vel) { m_pPhysicsShell->get_LinearVel(vel); }
	void cam_Update(float dt, float fov);
	void detach_Actor();
	bool attach_Actor(CGameObject* actor);
	bool is_Door(u16 id, xr_map<u16, SDoor>::iterator& i);
	bool is_Door(u16 id);
	bool DoorOpen(u16 id);
	bool DoorClose(u16 id);
	bool DoorUse(u16 id);
	bool DoorSwitch(u16 id);
	bool Enter(const Fvector& pos, const Fvector& dir, const Fvector& foot_pos);
	bool Exit(const Fvector& pos, const Fvector& dir);
	bool Use(const Fvector& pos, const Fvector& dir, const Fvector& foot_pos);
	u16 DriverAnimationType();
	// Core events
	virtual DLL_Pure* _construct();
	virtual void Load(LPCSTR section);
	virtual BOOL net_Spawn(CSE_Abstract* DC);
	virtual void net_Destroy();
	virtual void UpdateCL();
	virtual void UpdateEx(float fov); //called by owner

	virtual void shedule_Update(u32 dt);
	virtual void renderable_Render(IDSGraphManager* DM);
	virtual bool bfAssignMovement(CScriptEntityAction* tpEntityAction);
	virtual bool bfAssignObject(CScriptEntityAction* tpEntityAction);

	// Network
	virtual void net_Export(NET_Packet& P); // export to server
	virtual void net_Import(NET_Packet& P); // import from server
	virtual BOOL net_Relevant() { return getLocal(); }; // relevant for export to server
	virtual BOOL UsedAI_Locations();
	virtual void net_Relcase(CObject* O);
	// Input
	virtual void OnMouseMove(int x, int y);
	virtual void OnKeyboardPress(int dik);
	virtual void OnKeyboardRelease(int dik);
	virtual void OnKeyboardHold(int dik);
	virtual void vfProcessInputKey(int iCommand, bool bPressed);
	virtual void OnEvent(NET_Packet& P, u16 type);
	virtual void OnAfterExplosion();
	virtual void OnBeforeExplosion();
	virtual void GetRayExplosionSourcePos(Fvector& pos);

	virtual void ActivateExplosionBox(const Fvector& size, Fvector& in_out_pos)
	{
	};
	virtual void ResetScriptData(void* P = 0);

	virtual void Action(u16 id, u32 flags);
	virtual void SetParam(int id, Fvector2 val);
	virtual void SetParam(int id, Fvector val);
	bool HasWeapon();
	bool WpnCanHit();
	float FireDirDiff();
	bool isObjectVisible(CScriptGameObject* O);
	Fvector CurrentVel();
	float GetSpeed();
	void SetTargetSpeed(float mps);
	void ClearTargetSpeed();
	void SetThrottle(float k);
	void SetSteer(float k);
	// wheel-ground friction multiplier (SWheelCollisionParams::mu_factor)
	float GetWheelFriction();
	void SetWheelFriction(float mu_factor);
	bool IsSpeedGoverned() const { return m_speed_governed; }
	float ThrottleFactor() const { return m_throttle; }
	float DriveRefSpeed();
	virtual float GetfHealth() const { return CEntity::GetfHealth(); };
	virtual float SetfHealth(float value) { return CEntity::SetfHealth(value); };

	// Hits
	virtual void HitSignal(float /**HitAmount/**/, Fvector& /**local_dir/**/, CObject* /**who/**/, s16 /**element/**/)
	{
	};

	virtual void HitImpulse(float /**amount/**/, Fvector& /**vWorldDir/**/, Fvector& /**vLocalDir/**/)
	{
	};

	virtual void g_fireParams(const CHudItem* /**pHudItem/**/, Fvector& /**P/**/, Fvector& /**D/**/)
	{
	};
	virtual u16 Initiator();
	// HUD
	virtual void OnHUDDraw(CCustomHUD* hud, IDSGraphManager* DM);

	CCameraBase* Camera() { return active_camera; }
	void SetExplodeTime(u32 et);
	u32 ExplodeTime();
	// Inventory for the car	
	CInventory* GetInventory() { return inventory; }
	void VisualUpdate(float fov = 90.0f);

protected:
	virtual void SpawnInitPhysics(CSE_Abstract* D);
	virtual void net_Save(NET_Packet& P);
	virtual BOOL net_SaveRelevant();
	void SaveNetState(NET_Packet& P);
	virtual void RestoreNetState(CSE_PHSkeleton* po);
	void SetDefaultNetState(CSE_PHSkeleton* po);

	virtual bool IsHudModeNow() { return false; };

public:
	CCar(void);
	virtual ~CCar(void);
	virtual BOOL AlwaysTheCrow();

public:
	virtual CEntity* cast_entity() { return this; }
	virtual CGameObject* cast_game_object() { return this; }
	virtual CExplosive* cast_explosive() { return this; }
	virtual CPhysicsShellHolder* cast_physics_shell_holder() { return this; }
	virtual CParticlesPlayer* cast_particles_player() { return this; }
	virtual CScriptEntity* cast_script_entity() { return this; }
	virtual IDamageSource* cast_IDamageSource() { return this; }
	virtual CHolderCustom* cast_holder_custom() { return this; }
	virtual CCar* cast_car() { return this; }
private:
	template <class T>
	IC void fill_wheel_vector(LPCSTR S, xr_vector<T>& type_wheels);
	IC void fill_exhaust_vector(LPCSTR S, xr_vector<SExhaust>& exhausts);
	IC void fill_doors_map(LPCSTR S, xr_map<u16, SDoor>& doors);

	//Inventory for the car
	CInventory* inventory;

	virtual void reinit();
	virtual void reload(LPCSTR section);

private:
	car_memory* m_memory;

#ifdef CAR_NEW
private:
	bool m_remote_control;

	u16 m_camera_bone_def;
	u16 m_camera_bone_aim;
	float m_zoom_factor_def;
	float m_zoom_factor_aim;
	bool m_zoom_status;
    float m_viewport_near;

    struct SScope
    {
        u16 camera_bone;
        float zoom_factor;
    };
    xr_vector<SScope> m_scopes;
    u16 m_scope_active;

	LPCSTR m_on_before_hit_callback;
	LPCSTR m_on_before_use_callback;
	LPCSTR m_on_before_engine_callback;

public:
    virtual bool is_ai_obstacle() const;
    void SetUseAction(LPCSTR txt);
    bool IsRemoteControl() { return m_remote_control; };
    bool IsCameraZoom() { return m_zoom_status; };
    u16 GetCameraBone();
    float GetZoomFactor();
    float GetViewportNear() { return m_viewport_near; };
    void SetViewportNear(float val) { m_viewport_near = val; };

    bool IsScopeEnable() { return m_scopes.size() > 0; };
    u16 GetScopeSize() { return m_scopes.size(); };
    u16 GetScopeActive() { return m_scope_active; };
    void SetScopeActive(u16 val);
    void ScopeOnMouseWheel(int direction);

/*----------------------------------------------------------------------------------------------------
    LEWD B2: contact callback (callback.car_on_contact)
    Contacts are only collected inside the ODE collision callback (no Lua there); CCar::UpdateCL
    dispatches them once per frame, merged per other object (strongest impulse kept).
----------------------------------------------------------------------------------------------------*/
private:
    struct SLewdContact
    {
        u16 other_id;        // u16(-1) = static geometry or an object without a game object
        bool is_static;      // other geom has no body (level geometry)
        u16 self_bone;
        Fvector pos;         // world
        Fvector normal;      // world, pushes the car away from the other
        float depth;
        float speed;         // closing speed along the normal at the contact point, m/s
        float impulse;       // speed * reduced mass, kg*m/s
        float energy;        // 0.5 * reduced mass * speed^2, J
        float other_mass;    // other body's mass, 0 = no body (static / static-form object)
        SGameMtl* material;  // other side's material
    };
    struct SLewdContactStats
    {
        u32 seen, own, wheel, static_off, below_min, queued, merged, dispatched;
        float max_impulse;   // strongest impulse seen, before the min_impulse filter
    };
    SLewdContactStats m_lewd_contact_stats;
    bool m_lewd_contact_processing; // holds a processing_activate() so UpdateCL keeps running
    xr_vector<SLewdContact> m_lewd_contacts;
    bool m_lewd_contact_enabled;
    bool m_lewd_contact_hooked;
    bool m_lewd_contact_wheels;
    bool m_lewd_contact_static;
    float m_lewd_contact_min_impulse;
    u32 m_lewd_contact_max;
    static void LewdContactCallback(bool& do_colide, bool bo1, dContact& c, SGameMtl* material_1, SGameMtl* material_2);
    void LewdContactHook(bool on);
    void LewdContactDispatch();

public:
    void set_contact_callback_enabled(bool v);
    bool get_contact_callback_enabled() { return m_lewd_contact_enabled; }
    void set_contact_callback_filter(float min_impulse, bool wheels, bool static_geom);
    void set_contact_callback_max(u32 n) { m_lewd_contact_max = n ? n : 1; }
    LPCSTR get_contact_callback_stats();
    void reset_contact_callback_stats();

/*----------------------------------------------------------------------------------------------------
    LEWD B13: script drive input for driverless (NPC / scripted) cars
----------------------------------------------------------------------------------------------------*/
private:
    float m_lewd_drive_t, m_lewd_drive_s, m_lewd_drive_b;
    int m_lewd_drive_dir;          // -1 reverse, 0 neutral, 1 forward (what the drive train is set to)
    bool m_lewd_drive_braking;
    bool m_lewd_drive_active;
    bool m_lewd_drive_processing;  // holds a processing_activate() so UpdateCL/physics updates keep running
    void LewdDriveClear();
public:
    bool SetDriveInput(float throttle, float steer, float brake);

/*----------------------------------------------------------------------------------------------------
    CCarDrone
----------------------------------------------------------------------------------------------------*/
private:
    CCarDrone* m_car_drone;
    void CCarDrone_OnKeyboardPress(int dik);
    void CCarDrone_OnKeyboardRelease(int dik);
    void CCarDrone_OnKeyboardHold(int dik);

public:
    CCarDrone* CarDrone() { return m_car_drone; };
    /* Find a way to export CCarDrone to LUA then obj:get_car():CarDrone():CCarDrone_function() instead of doing these. */
    float CCarDrone_GetPowerEfficiency();
    void CCarDrone_SetPowerEfficiency(int val);

/*----------------------------------------------------------------------------------------------------
    SVisualCamera
----------------------------------------------------------------------------------------------------*/
public:
    struct SVisualCamera
    {
        /* 
        A physical camera model on the vehicle.
        If used, camera will lock fixed on this "turret".
        Mouse movement will rotate this "turret" instead of camera.
        */
        CCar* m_car;
        CCar* Car() { return m_car; }

        bool m_enable;
        bool IsEnable() { return m_enable; }

        bool m_active;
        bool IsActive() { return m_active; }
        void Activate(bool val);
        bool m_snap;
        bool Snap() { return m_snap; }

        u16 m_rotate_x_bone;
        u16 m_rotate_y_bone;
        float m_rotate_x_speed;
        float m_rotate_y_speed;
        float m_tgt_x_rot;
        float m_tgt_y_rot;
        float m_cur_x_rot;
        float m_cur_y_rot;
        Fvector2 m_lim_x_rot;
        Fvector2 m_lim_y_rot;

        Fvector m_desire_ang;
        Fvector GetDesireAngle() { return m_desire_ang; }
        void SetDesireAngle(Fvector vec);

        SVisualCamera(CCar* obj);
        ~SVisualCamera();
        void VisualUpdate(float fov);
        void UpdateDir();
        void UpdateCam();

        static void _BCL BoneCallbackX(CBoneInstance* B);
        static void _BCL BoneCallbackY(CBoneInstance* B);
        void SetBoneCallbacks(bool val);
        bool attach_Actor(CGameObject* obj);
        void detach_Actor();
        void net_Spawn(CSE_Abstract* DC);
        void OnMouseMove(int x, int y);
    } m_visual_camera;
    Fvector VisualCamera_GetDesireAngle() { return m_visual_camera.GetDesireAngle(); }
    float VisualCamera_GetRotXCur() { return -m_visual_camera.m_cur_x_rot; }
    float VisualCamera_GetRotYCur() { return -m_visual_camera.m_cur_y_rot; }
#endif

/*----------------------------------------------------------------------------------------------------
    LEWD vehicle crew (CarCrew.cpp): NPCs sitting on seat bones, separate from Owner()
----------------------------------------------------------------------------------------------------*/
public:
	struct SCrewSeat
	{
		u16 npc_id;
		u16 bone;
		shared_str bone_name;
		Fvector off_pos; // seat offset in bone space
		Fvector off_hpb; // radians
		shared_str anim_body;
		shared_str anim_legs;
		bool hidden;
		bool hidden_applied;
		bool was_visible_for_ai;
		bool exit_set;
		Fvector exit_pos; // world
		bool dying; // killed by the car's explosion, death event pending
		float belt_force; // > 0: dead body is held at the seat until this force (N) is needed
		u32 capsule_cl_bits; // the capsule's collide class bits before seating (restored on detach)
		bool capsule_cl_saved;
		// crew_set_exit (die in the seat, ragdoll at the exit point): a death while attached puts the body at exit_pos,
		// visible, optionally switched to death_anim first (the ragdoll is built from that pose, not the seated one),
		// and gives the ragdoll exit_speed m/s outward on its first frame
		bool exit_death;
		shared_str exit_anim;
		float exit_speed;
		bool die_exit = false; // crew_detach_to_die: kept on the seat list at the exit point until Die() lands
		u32 die_until = 0; // ms; the death never landed by then -> normal living detach
		// crew_detach_to_die: the seat frame's rotation (heading, pitch and roll) when he was put out. awdiag2: the seat clips
		// are authored in the seat bone's frame (pitched 37-56 deg); an upright XFORM at the exit turned the whole seated
		// pose (bones unchanged in object space, legs hanging). Kept until Die(), so the ragdoll is built from that pose.
		Fmatrix die_rot = Fidentity;
		float die_lift = 0.f; // m above exit_pos so no bone of the tilted pose is under the exit point
		shared_str dead_anim; // crew_set_dead_pose: shot in the seat = held in this motion, no ragdoll until released
	};
	// a dead body held in its seat (crew_set_dead_pose / crew_hold_dead): carried by the seat bone, no ragdoll
	struct SCrewHold
	{
		SCrewSeat seat;
		void* visual; // the visual the pose was played on (a visual change plays it again)
		bool releasing; // waiting for the ragdoll, then the car's velocity and collide group go on it
	};
	// SKETCH 2026-12-13 (not built): short fall into the dead pose. M163 #4 showed a 1-frame snap with the engine's own
	// cycle mixing, so the dead cycle is played WITHOUT mixing and a bone callback slerps each bone's LOCAL transform from
	// a snapshot of the last living frame (look-at turns included) to the dead pose over crew_dead_blend_ms.
	struct SCrewPoseBlend;
	struct SCrewPoseBlendBone
	{
		SCrewPoseBlend* owner;
		u16 bone;
	};
	struct SCrewPoseBlend
	{
		u16 npc_id;
		void* visual; // the visual the snapshot belongs to (a new visual drops the blend without touching bones)
		IKinematics* K;
		u32 t0, dur; // ms
		xr_vector<Fmatrix> from; // per bone, local to its parent
		xr_vector<SCrewPoseBlendBone> bones; // callback params (stable: the vector is never resized after setup)
	};
	static void _BCL crew_pose_blend_cb(CBoneInstance* B);
	struct SCrewBelt
	{
		u16 npc_id;
		u16 bone;
		Fvector off_pos;
		float break_force; // 0 = no spring, only the car's velocity on the first frame the ragdoll exists
		u32 until; // Device.dwTimeGlobal limit
		bool vel_applied;
		u32 over_since; // 0 = within limits; else time the force / distance limit was first exceeded
		bool anchor_set; // anchor = pelvis position at death in seat-bone space (else the seat foot point)
		Fvector anchor;
		bool grouped; // ragdoll shares the car's collide group (ignores its own car)
		u32 grouped_at; // Device.dwTimeGlobal when grouped (kept at least crew_ragdoll_group_min ms)
		bool out_vel_set; // exit death: out_vel on the first ragdoll frame instead of the car's velocity at the seat
		Fvector out_vel;
	};

	// Lua
	bool crew_attach(CScriptGameObject* npc, LPCSTR seat_bone, LPCSTR anim_body, LPCSTR anim_legs, bool hidden);
	bool crew_detach(CScriptGameObject* npc, const Fvector& exit_pos);
	bool crew_detach_default(CScriptGameObject* npc);
	// a LIVING crew member the script kills next (npc:kill lands a frame later): he waits at exit_pos in his seat pose,
	// still held by the seat code, so neither a stand-up nor AI animation shows before the ragdoll. No death within
	// 1.5 s -> normal detach (stands up). Call kill right after it.
	bool crew_detach_to_die(CScriptGameObject* npc, const Fvector& exit_pos);
	bool crew_set_offset(CScriptGameObject* npc, const Fvector& pos, const Fvector& hpb_deg);
	bool crew_set_hidden(CScriptGameObject* npc, bool hidden);
	bool crew_set_anims(CScriptGameObject* npc, LPCSTR anim_body, LPCSTR anim_legs);
	bool crew_seatbelt(CScriptGameObject* npc, float break_force);
	bool crew_set_exit(CScriptGameObject* npc, const Fvector& exit_pos, LPCSTR death_anim, float out_speed);
	bool crew_set_exit2(CScriptGameObject* npc, const Fvector& exit_pos) { return crew_set_exit(npc, exit_pos, "", 1.5f); }
	bool crew_has(CScriptGameObject* npc);
	bool crew_set_dead_pose(CScriptGameObject* npc, LPCSTR anim);
	bool crew_hold_dead(CScriptGameObject* npc, LPCSTR seat_bone, LPCSTR anim, const Fvector& pos, const Fvector& hpb_deg);
	bool crew_release_dead(CScriptGameObject* npc);
	bool crew_dead_held(CScriptGameObject* npc);
	u32 crew_count() const { return (u32)m_crew.size(); }
	void crew_kill_all_lua() { crew_kill_all(crew_killer_id(nullptr)); }
	void crew_release_belts() { m_crew_belts.clear(); crew_processing_check(); }
	// engine
	void crew_on_npc_detach(CAI_Stalker* npc); // called by CAI_Stalker::detach_Holder
	void crew_on_npc_before_die(CAI_Stalker* npc); // called by CAI_Stalker::Die before the ragdoll
	SCrewSeat* crew_find(u16 npc_id);
	static void crew_blast_tick(CAI_Stalker* npc); // dead crew after the car blew up: cap the launch (CAI_Stalker::UpdateCL)
	const xr_vector<SCrewSeat>& crew() const { return m_crew; }

private:
	xr_vector<SCrewSeat> m_crew;
	xr_vector<SCrewBelt> m_crew_belts;
	xr_vector<SCrewHold> m_crew_holds;
	xr_vector<SCrewPoseBlend*> m_crew_pose_blends; // SKETCH: owned, deleted by crew_pose_blend_drop
	static void crew_pose_snapshot(IKinematics* K, xr_vector<Fmatrix>& from);
	void crew_pose_blend_begin(CAI_Stalker* npc, IKinematics* K, xr_vector<Fmatrix>& from);
	void crew_pose_blends_update();
	void crew_pose_blend_drop(u32 i, bool touch_bones);
	void crew_pose_blends_drop_npc(u16 npc_id, bool touch_bones);
	bool m_crew_processing = false;
	u16 m_crew_last_hitter = u16(-1);
	u16 m_crew_killer = u16(-1);
	void crew_update();
	void crew_place(SCrewSeat& s, CAI_Stalker* npc);
	void crew_animate(SCrewSeat& s, CAI_Stalker* npc, bool instant = false);
	void crew_die_exit_place(SCrewSeat& s, CAI_Stalker* npc, bool bones);
	void crew_apply_hidden(SCrewSeat& s, CAI_Stalker* npc, bool hide);
	void crew_seat_world(const SCrewSeat& s, Fmatrix& out);
	Fvector crew_default_exit(const SCrewSeat& s);
	Fvector crew_point_vel(const Fvector& world_point);
	void crew_belts_update();
	void crew_holds_update();
	SCrewHold* crew_hold_find(u16 npc_id);
	bool crew_dead_pose(CAI_Stalker* npc, const shared_str& anim, bool instant);
	void crew_release_all();
	void crew_kill_all(u16 who_id);
	u16 crew_killer_id(CObject* who);
	void crew_processing_check();

public:
DECLARE_SCRIPT_REGISTER_FUNCTION
};
