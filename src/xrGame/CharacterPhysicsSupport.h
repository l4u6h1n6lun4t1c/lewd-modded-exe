#ifndef CHARACTER_PHYSICS_SUPPORT
#define CHARACTER_PHYSICS_SUPPORT

#include "alife_space.h"
#include "PHSkeleton.h"
#include "Entity_Alive.h"
#include "PHSoundPlayer.h"
#include "Phdestroyable.h"
#include "character_hit_animations.h"
#include "death_anims.h"
#include "character_shell_control.h"
#include "animation_utils.h"
class CPhysicsShell;
class CPHMovementControl;
class CIKLimbsController;
class interactive_motion;
class interactive_animation;
class physics_shell_animated;
class CODEGeom;
class CPhysicsElement;
class activating_character_delay;

class CCharacterPhysicsSupport :
	public CPHSkeleton,
	public CPHDestroyable
{
public:
	enum EType
	{
		etActor,
		etStalker,
		etBitting
	};

	enum EState
	{
		esDead,
		esAlive,
		esRemoved
	};

private:
	EType m_eType;
	EState m_eState;
	Flags8 m_flags;

	enum Fags
	{
		fl_death_anim_on =1 << 0,
		fl_skeleton_in_shell =1 << 1,
		fl_specific_bonce_demager =1 << 2,
		fl_block_hit =1 << 3,
		fl_use_hit_anims =1 << 4,
		fl_dead_hold =1 << 5, // LEWD vehicle crew: dead, held in a seat pose by a car, no ragdoll yet
		fl_dead_hold_release =1 << 6 // ... the ragdoll is made at the next in_UpdateCL
	};

	struct animation_movement_state
	{
		bool active;
		bool character_exist;

		void init()
		{
			active = false;
			character_exist = false;
		}

		animation_movement_state() { init(); }
	} anim_mov_state;

	CEntityAlive& m_EntityAlife;
	Fmatrix& mXFORM;
	CPhysicsShell*& m_pPhysicsShell;
	CPhysicsShell* m_physics_skeleton;
	CPHMovementControl* m_PhysicMovementControl;
	CPHSoundPlayer m_ph_sound_player;
	CIKLimbsController* m_ik_controller;
	ICollisionHitCallback* m_collision_hit_callback;
	character_hit_animation_controller m_hit_animations;
	death_anims m_death_anims;
	float m_BonceDamageFactor;
	interactive_motion* m_interactive_motion;
	character_shell_control m_character_shell_control;
	interactive_animation* m_interactive_animation;
	physics_shell_animated* m_physics_shell_animated;
	activating_character_delay* m_collision_activating_delay;
	xr_vector<CODEGeom*> m_weapon_geoms;
	xr_vector<anim_bone_fix*> m_weapon_bone_fixes;
	CPhysicsElement* m_weapon_attach_bone;
	CPhysicsShellHolder* m_active_item_obj;
	SHit m_sv_hit;
	u32 m_hit_valide_time;
	u32 m_physics_shell_animated_time_destroy;
	u32 m_dead_hold_time; // LEWD vehicle crew: last time the car placed the held body
	u32 m_dead_hold_updates; // ... and in_UpdateCL calls since then
	u32 m_dead_hold_grace; // ms without a car before the ragdoll is made anyway
public:
	EType Type()
	{
		return m_eType;
	}

private:
	EState STate()
	{
		return m_eState;
	}

	void SetState(EState astate)
	{
		m_eState = astate;
	}

	IC bool isDead()
	{
		return m_eState == esDead;
	}

	IC bool isAlive()
	{
		return !m_pPhysicsShell;
	}

protected:
	virtual void SpawnInitPhysics(CSE_Abstract* D);
	virtual CPhysicsShellHolder* PPhysicsShellHolder() { return m_EntityAlife.PhysicsShellHolder(); }

	virtual bool CanRemoveObject();
public:
	IC CPHMovementControl* movement() { return m_PhysicMovementControl; }
	IC const CPHMovementControl* movement() const { return m_PhysicMovementControl; }
	IC CPHSoundPlayer* ph_sound_player() { return &m_ph_sound_player; }
	IC CIKLimbsController* ik_controller() { return m_ik_controller; }
	CPhysicsShell* physics_shell() { return m_pPhysicsShell; }
	bool interactive_motion();
	bool can_drop_active_weapon();
	void SetRemoved();
	bool IsRemoved() { return m_eState == esRemoved; }
	bool IsSpecificDamager() { return !!m_flags.test(fl_specific_bonce_demager); }
	float BonceDamageFactor() { return m_BonceDamageFactor; }
	void set_movement_position(const Fvector& pos);
	void ForceTransform(const Fmatrix& m);
	void set_use_hit_anims(bool v) { m_flags.set(fl_use_hit_anims, (BOOL)v); }
	bool is_hit_anim_playing() const { return m_hit_animations.is_hit_anim_playing(); }
	//////////////////base hierarchi methods///////////////////////////////////////////////////
	void CreateCharacterSafe();
	void CreateCharacter();
	bool CollisionCorrectObjPos();

	void in_UpdateCL();
	void in_shedule_Update(u32 DT);
	void in_NetSpawn(CSE_Abstract* e);
	void in_NetDestroy();
	bool drop_broken_death_motion(LPCSTR where); // LEWD
	void destroy_imotion();
	void in_NetRelcase(CObject* O);
	void in_Init();
	void in_Load(LPCSTR section);
	void in_Hit(SHit& H, bool is_killing = false);
	void in_NetSave(NET_Packet& P);
	void in_ChangeVisual();
	void end_death_motion_for_new_shell(); // LEWD
	void RecreateSkeleton();
	void in_Die(bool hit = true);
	// LEWD vehicle crew (CarCrew.cpp): a dead stalker without a ragdoll. The car places and poses him every frame
	// (dead_hold_keep); hits do not move him. dead_hold_release: the normal ragdoll is made from the current pose at the
	// next in_UpdateCL. No car for a while = released too. Saved as CSE_PHSkeleton::flCrewHold.
	bool dead_hold_begin();
	void dead_hold_keep();
	void dead_hold_release();
	bool dead_held() const { return !!m_flags.test(fl_dead_hold); }
	void on_create_anim_mov_ctrl();
	void on_destroy_anim_mov_ctrl();
	void PHGetLinearVell(Fvector& velocity);
	ICollisionHitCallback* get_collision_hit_callback();
	void set_collision_hit_callback(ICollisionHitCallback* cc);
	void run_interactive(CBlend* B);
	void update_interactive_anims();
	IC physics_shell_animated* animation_collision() { return m_physics_shell_animated; }
	IC const physics_shell_animated* animation_collision() const { return m_physics_shell_animated; }
	void create_animation_collision();
	void destroy_animation_collision();
	u16 PHGetSyncItemsNumber();
	CPHSynchronize* PHGetSyncItem(u16 item);
private:
	void update_animation_collision();
public:
	//		void							on_active_weapon_shell_activate();
	bool has_shell_collision_place(const CPhysicsShellHolder* obj) const;
	virtual void on_child_shell_activate(CPhysicsShellHolder* obj);
	/////////////////////////////////////////////////////////////////
	CCharacterPhysicsSupport& operator =(CCharacterPhysicsSupport& /**asup/**/)
	{
		R_ASSERT2(false, "Can not assign it");
	}

	// LEWD vehicle crew (crew_detach_to_die): the next kill builds a free ragdoll from the current pose, no hit death
	// motion (imotion_position plays a death_anims clip chosen by the hit, so every man shot from one side got the same
	// pose change in his first dead frame, awdiag3). The fatal impulse is still applied.
	bool lewd_no_death_motion = false;
	CCharacterPhysicsSupport(EType atype, CEntityAlive* aentity);
	virtual ~CCharacterPhysicsSupport();
private:
	void dead_hold_update();
	void dead_hold_server_flag(bool v);
	void CreateSkeleton(CPhysicsShell* & pShell);

	void ActivateShell(CObject* who);
	void CreateShell(CObject* who, Fvector& dp, Fvector& velocity);
	void AddActiveWeaponCollision();
	void AddAllAttachmentsCollision();
	void RemoveAllAttachmentsCollision();
	void RemoveActiveWeaponCollision();
	void bone_chain_disable(u16 bone, u16 r_bone, IKinematics& K);
	void bone_fix_clear();
	void drop_weapon_collision_for_new_shell();
	void EndActivateFreeShell(CObject* who, const Fvector& inital_entity_position, const Fvector& dp,
	                          const Fvector& velocity);
	void KillHit(SHit& H);
	static void DeathAnimCallback(CBlend* B);
	void CreateIKController();
	void DestroyIKController();
	bool CollisionCorrectObjPos(const Fvector& start_from, bool character_create = false);

	void FlyTo(const Fvector& disp);
	IC void UpdateDeathAnims();
	IC bool DoCharacterShellCollide();
	void UpdateCollisionActivatingDellay();
	void SpawnCharacterCreate();
};
#endif  //CHARACTER_PHYSICS_SUPPORT
