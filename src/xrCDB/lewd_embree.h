#pragma once
// LEWD EMBREE: static-level raycasts through Intel Embree 4 (Apache 2.0), behind the cvar lewd_embree_rq.
//
// Design (details in lewd_embree.cpp):
//  - Only the level static model (CObjectSpace::Static) gets a lewd_embree_state, from CObjectSpace::Create.
//  - The Embree scene is ONE native triangle geometry on the CDB model's shared vertex/index buffers, primID =
//    CDB tri id. An argument filter runs CDB::ray_tri_exact (the OPCODE path's own test, incl. OPT_CULL) on every
//    candidate; the nearest hit is re-tested exactly and near ties are resolved with the old strict-< rule, so
//    range/u/v come out bit-identical and material/dummy lookups by id stay the same.
//  - embree4.dll is loaded at run time (LoadLibrary), never linked: no .lib needed, and a missing DLL only means
//    "unavailable" (old path), the exe still starts. Without the headers (src/3rd party/embree4/include) the
//    whole thing compiles to a stub (LEWD_EMBREE 0) that always reports unavailable.
//  - xrCDB is a static lib linked into several modules, so the shared bits live where all of them see the
//    same memory: the state hangs off the MODEL, the cvar lives in xrCore (g_lewd_embree_rq).

#include "xrCDB.h"

// cvar lewd_embree_rq (0/1, default 0). In xrCore so every module's copy of xrCDB reads the same value.
XRCORE_API extern int g_lewd_embree_rq;

namespace CDB
{
	struct lewd_embree_info
	{
		bool compiled; // built with the Embree headers (LEWD_EMBREE 1)
		bool available; // embree4.dll loaded and all entry points found
		bool is_static; // the model passed in is the level static model
		bool scene_built; // Embree scene exists for it
		int tris; // triangles in the scene
		float build_ms; // last scene build time
		double embree_mb; // bytes Embree allocated for the scene (memory monitor), in MB
		// Counters run only while lewd_embree_rq is 1 (cvar 0 = old path with zero overhead, counters stay put)
		u64 rays_old; // static-model rays that went to OPCODE since the last reset (fallbacks)
		double ms_old;
		u64 rays_embree; // static-model rays answered by Embree since the last reset
		double ms_embree;
		u64 fallbacks; // rays that wanted Embree (cvar 1) but fell back (all-hits mode, invalid ray, exact reject)
		u64 exact_rejects; // ...of those: Embree's nearest tri failed CDB::ray_tri_exact (precision edge case)
		char last_error[128];
	};

	// Level load / unload (CObjectSpace::Create, MODEL::~MODEL)
	XRCDB_API void lewd_embree_attach(MODEL* m);
	XRCDB_API void lewd_embree_detach(MODEL* m);

	// Builds the scene for an attached model if it is not built yet. Main thread. Returns true when a scene exists.
	XRCDB_API bool lewd_embree_build(MODEL* m);

	XRCDB_API void lewd_embree_get_info(const MODEL* m, lewd_embree_info& out); // m may be NULL
	XRCDB_API void lewd_embree_reset_stats(MODEL* m);

	// Called by COLLIDER::ray_query for the static model: Embree when allowed, otherwise ray_query_opcode.
	XRCDB_API void lewd_embree_ray_query_static(COLLIDER& C, const MODEL* m, const Fvector& start,
	                                            const Fvector& dir, float range);

	// One ray through both paths (ray_options = flags). Embree path forced (ignores the cvar, needs a scene).
	struct lewd_embree_ab_ray
	{
		bool handled; // false: Embree did not take this ray (no scene / all-hits flags / invalid) -> no compare
		bool exact_reject; // Embree's nearest tri failed ray_tri_exact (live path would use OPCODE)
		bool match;
		int old_count, new_count;
		int old_id, new_id; // -1 = no hit
		float old_range, new_range;
	};

	XRCDB_API void lewd_embree_compare(const MODEL* m, const Fvector& start, const Fvector& dir, float range, u32 flags,
	                                   lewd_embree_ab_ray& out);

	struct lewd_embree_ab_report
	{
		int rays;
		int compared; // rays Embree handled
		int mismatch_nearest; // OPT_ONLYNEAREST(+CULL): id/range/u/v differ
		int tie_nearest; // ...of those, same range but a different tri (exact tie, traversal order)
		int mismatch_first; // OPT_ONLYFIRST: hit / no hit differs (which tri is allowed to differ)
		int hits_old, hits_new;
		int exact_rejects; // Embree nearest hit rejected by the exact test (OPCODE used, timed in the Embree pass)
		double ms_old, ms_new; // total time over all rays, each path timed in its own pass
	};

	// N deterministic random rays inside box, mixed flags (NEAREST|CULL, NEAREST, FIRST). Main thread.
	XRCDB_API bool lewd_embree_ab(MODEL* m, const Fbox& box, int n, u32 seed, lewd_embree_ab_report& out);
}
