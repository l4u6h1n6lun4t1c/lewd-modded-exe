#pragma once
// LEWD debris burst: a lightweight visual debris system (no ODE). Hundreds of small chunks burst out of an
// impact point, fly with gravity + air drag, bounce on the static level (CDB rays, amortised), settle, sleep
// and shrink away after a few seconds. Simulation lives here (main thread, IGame_Level::OnFrame); the R4
// renderer reads the chunk array and draws all chunks of a material through the dynamic vertex/index
// streams with the stock deferred model shader (r4_lewd_debris.cpp). Lua: lewd_debris.burst/count/clear
// (xrGame level_script.cpp). See LEWD_DEBRIS_NOTES.md in the repo root.

// one chunk. Pos/vel in world space, m.
struct SLewdDebrisChunk
{
	Fvector pos;
	Fvector vel;
	Fvector avel;       // angular velocity, rad/s (world axis)
	float q[4];         // orientation quaternion x, y, z, w
	Fvector prev_pos;   // pose drawn in the previous frame (motion vectors: TAA, motion blur)
	float prev_q[4];
	Fvector plane_n;    // last known support plane (from the down ray)
	float plane_d;      // plane: dot(plane_n, p) + plane_d = 0
	float size;         // chunk edge length, m (before the material aspect)
	float age;          // s
	float life;         // s, randomised per chunk; shrinks out over the last fade seconds
	u32 seed;           // per chunk random: mesh variant, uv offset
	u8 material;        // index into CLewdDebris::materials
	u8 flags;           // ECF_*
	u8 quiet;           // substeps in a row with slow ground contact (sleep counter)
	u8 pad;

	enum
	{
		ECF_PLANE = 1 << 0,    // plane_n/plane_d valid
		ECF_SLEEP = 1 << 1,    // resting, no more integration or rays
		ECF_CONTACT = 1 << 2,  // touched the support plane in the last substep
	};

	// current render scale factor 0..1 (shrink over the last fade seconds)
	IC float fade(float fade_time) const
	{
		const float left = life - age;
		if (left >= fade_time || fade_time <= 0.f) return 1.f;
		return left <= 0.f ? 0.f : left / fade_time;
	}
};

struct SLewdDebrisMaterial
{
	// plain char arrays, not shared_str: g_lewd_debris is a global and outlives the string container at exit
	string64 name;        // "brick", "concrete", ...
	string_path texture;  // e.g. briks\briks_br1
	string64 shader;      // e.g. models\model
	float tile;           // metres of world size per texture repeat
	Fvector aspect;       // chunk shape scale x/y/z (wood = long splinters, glass = flat shards)
	float restitution;    // bounce 0..1
	float friction;       // tangential velocity loss per contact 0..1
	float density_spin;   // spin multiplier
};

class ENGINE_API CLewdDebris
{
public:
	enum { MAX_MATERIALS = 16 };

	CLewdDebris();

	// queue a burst (thread-safe; spawned at the next Update). material = name from [lewd_debris] or the
	// built-in brick / concrete / wood / metal / glass. Returns the number of chunks queued (0 = rejected).
	u32 Burst(const Fvector& pos, const Fvector& dir, float speed, u32 count, LPCSTR material, float spread_deg,
	          float size_min, float size_max);
	// main thread, once per frame (IGame_Level::OnFrame), dt = Device.fTimeDelta
	void Update(float dt);
	// drop everything (level unload / Lua). Thread-safe, takes effect at once.
	void Clear();
	u32 Count();

	// renderer side (main thread, during Render; never concurrent with Update)
	const xr_vector<SLewdDebrisChunk>& chunks() const { return m_chunks; }
	u32 material_count();
	const SLewdDebrisMaterial& material(u32 i);
	u32 settings_version() const { return m_settings_version; }
	enum { MAX_SIZE_CM = 150 }; // chunk edge cap, cm: Burst clamps size_min/size_max to 0.005 .. 1.5 m
	s32 material_id(LPCSTR name); // -1 = unknown

private:
	struct SBurst
	{
		Fvector pos, dir;
		float speed, spread, size_min, size_max;
		u32 count;
		u8 material;
	};

	void load_settings();
	void spawn(const SBurst& b);
	void make_room(u32 need);
	bool ray_static(const Fvector& start, const Fvector& dir, float range, float& dist, Fvector& normal);
	void step(SLewdDebrisChunk& c, float h, const SLewdDebrisMaterial& m);

	xr_vector<SLewdDebrisChunk> m_chunks;
	xr_vector<SBurst> m_pending;
	xr_vector<u32> m_tmp;
	SRWLOCK m_lock;   // guards m_pending (no xrCriticalSection: it allocates in its constructor, this is a global)
	SLewdDebrisMaterial m_materials[MAX_MATERIALS]; // fixed array: nothing heap-owned survives Clear()
	u32 m_material_count;
	bool m_settings_loaded;
	u32 m_settings_version;
	u32 m_frame;
	u32 m_seed;
};

extern ENGINE_API CLewdDebris g_lewd_debris;

// console knobs (xr_ioc_cmd.cpp)
extern ENGINE_API int ps_lewd_debris_max;          // lewd_debris_max, chunk budget (default 2000)
extern ENGINE_API int ps_lewd_debris_draw;         // lewd_debris_draw, 0 = simulate but do not draw
extern ENGINE_API float ps_lewd_debris_draw_dist;  // lewd_debris_draw_dist, m
extern ENGINE_API int ps_lewd_debris_ray_interval; // lewd_debris_ray_interval, frames between down rays per chunk
extern ENGINE_API int ps_lewd_debris_ray_budget;   // lewd_debris_ray_budget, max CDB rays per frame
extern ENGINE_API float ps_lewd_debris_life_min;   // lewd_debris_life_min, s
extern ENGINE_API float ps_lewd_debris_life_max;   // lewd_debris_life_max, s
extern ENGINE_API float ps_lewd_debris_fade;       // lewd_debris_fade, s of shrink at the end of life
extern ENGINE_API float ps_lewd_debris_hemi;       // lewd_debris_hemi, ambient (hemi) term for the chunks
extern ENGINE_API float ps_lewd_debris_sun;
// lewd_debris_skip (t77 bisect of the dark ground rectangle after a burst, R4): 1 no draw call, 2 keep the object
// lighting terms (no o_hemi/o_sun override), 4 no m_wvp_prev / prev world, 8 no bus_object.apply(nullptr),
// 16 stencil off for the chunks, 32 old end state (no full state restore: CULL_CCW + identity world), 64 no apply_lmaterial
extern ENGINE_API int ps_lewd_debris_skip;
extern ENGINE_API int ps_lewd_debris_dbg;         // lewd_debris_dbg, 1 = log every draw batch (R4)        // lewd_debris_sun, sun term for the chunks
