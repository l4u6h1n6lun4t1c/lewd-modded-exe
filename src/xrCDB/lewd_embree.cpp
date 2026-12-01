// LEWD EMBREE: static-level raycasts through Intel Embree 4.5 (Apache 2.0). See lewd_embree.h for the overview
// and src/3rd party/embree4/README_LEWD.md for the files a build needs.
//
// Scene: ONE native triangle geometry (RTC_GEOMETRY_TYPE_TRIANGLE) on the CDB model's own buffers, shared, not
// copied: vertex buffer = MODEL verts (FLOAT3, stride 12; build_internal pads one extra vertex because Embree
// reads the last vertex with a 16-byte load), index buffer = MODEL tris (UINT3, stride 16 = sizeof(TRI), the
// 4th dword is the material/dummy word and is skipped by the stride). primID == CDB tri id.
// Flags ROBUST | FILTER_FUNCTION_IN_ARGUMENTS, build quality MEDIUM.
//
// Exactness: an argument filter (RTCIntersectArguments / RTCOccludedArguments .filter) runs CDB::ray_tri_exact
// - the OPCODE path's own tri test, with OPT_CULL - on every candidate Embree reports, and rejects whatever the
// old test rejects (back faces under OPT_CULL, det ~ 0, range <= 0 or > the caller's range). So the cull rule
// is the old winding rule by construction (det = edge1 . (dir x edge2) < EPS), not Embree's normal convention.
//
// Query mapping (CDB ray_mode flags):
//   OPT_ONLYFIRST (with or without NEAREST) -> rtcOccluded1; the first candidate that passes the exact test ends
//                                              the ray ("any hit", what the OPCODE path promises: which tri is free)
//   OPT_ONLYNEAREST -> rtcIntersect1, then
//                      1. ray_tri_exact re-run on Embree's tri -> range/u/v bit-identical to the old path
//                         (if the exact test rejects it: fallback to OPCODE for this ray, counted)
//                      2. near-tie pass: a second rtcIntersect1 over [t - eps, t + eps] (eps = 1e-4 * t + 1e-4)
//                         whose filter collects every exact-passing tri and rejects all, so Embree does not cut
//                         the window short; the smallest exact range wins with the old strict-< rule
//                         (Embree's own t and the exact range differ by a few ulps, so a tri the old path would
//                         rank first can sit just behind Embree's hit)
//   neither (all hits)                      -> OPCODE (result order is traversal order there and some callers
//                                              read r_begin() without sorting)
// Invalid rays (NaN, range <= 0), no scene -> OPCODE. cvar 0 -> OPCODE with no timing, no atomics at all.
#include "stdafx.h"
#pragma hdrstop

#include <intrin.h>
#include <math.h>

#include "xrCDB.h"
#include "xrCDB_ray_tri.h"
#include "lewd_embree.h"

#if defined(__has_include)
#	if __has_include(<embree4/rtcore.h>)
#		define LEWD_EMBREE 1
#	endif
#endif
#ifndef LEWD_EMBREE
#	define LEWD_EMBREE 0
#endif

#if LEWD_EMBREE
#	include <embree4/rtcore.h>
#	ifdef RTC_NAMESPACE_USE
RTC_NAMESPACE_USE
#	endif
#endif

namespace CDB
{
	// ------------------------------------------------------------------------------------------------------
	// Shared state (hangs off MODEL::lewd_embree; allocated with xr_new so any module may free it)
	// ------------------------------------------------------------------------------------------------------
	typedef void (*lewd_pfn_release)(void*);

	struct lewd_embree_state
	{
		volatile LONG64 rays_old; // cvar 1 only: rays that went to OPCODE (fallbacks)
		volatile LONG64 clk_old;
		volatile LONG64 rays_new;
		volatile LONG64 clk_new;
		volatile LONG64 fallbacks;
		volatile LONG64 exact_rejects; // Embree's nearest hit failed ray_tri_exact -> OPCODE for that ray
		volatile LONG64 mem_bytes;

		void* volatile scene; // RTCScene, published after commit
		void* device; // RTCDevice
		// Entry points captured when the scene was built, so every module's copy of xrCDB can query and
		// release with the same DLL functions (each module has its own static function table otherwise).
		void* pfn_intersect1;
		void* pfn_occluded1;
		void* pfn_release_scene;
		void* pfn_release_device;

		int tris;
		float build_ms;
		bool build_tried;
		char last_error[128];
	};

	static u64 lewd_clk_to_ms_div()
	{
		return CPU::clk_per_milisec ? CPU::clk_per_milisec : 1;
	}

#if LEWD_EMBREE
	// ------------------------------------------------------------------------------------------------------
	// Run-time loaded embree4.dll (per module copy; only used to BUILD - queries use the state's pointers)
	// ------------------------------------------------------------------------------------------------------
	struct lewd_embree_api
	{
		bool tried;
		bool ok;
		HMODULE dll;
		decltype(&rtcNewDevice) NewDevice;
		decltype(&rtcReleaseDevice) ReleaseDevice;
		decltype(&rtcSetDeviceErrorFunction) SetDeviceErrorFunction;
		decltype(&rtcSetDeviceMemoryMonitorFunction) SetDeviceMemoryMonitorFunction;
		decltype(&rtcNewScene) NewScene;
		decltype(&rtcReleaseScene) ReleaseScene;
		decltype(&rtcSetSceneFlags) SetSceneFlags;
		decltype(&rtcSetSceneBuildQuality) SetSceneBuildQuality;
		decltype(&rtcAttachGeometry) AttachGeometry;
		decltype(&rtcCommitScene) CommitScene;
		decltype(&rtcGetSceneBounds) GetSceneBounds;
		decltype(&rtcNewGeometry) NewGeometry;
		decltype(&rtcReleaseGeometry) ReleaseGeometry;
		decltype(&rtcSetSharedGeometryBuffer) SetSharedGeometryBuffer;
		decltype(&rtcSetGeometryEnableFilterFunctionFromArguments) SetGeometryEnableFilterFunctionFromArguments;
		decltype(&rtcCommitGeometry) CommitGeometry;
		decltype(&rtcIntersect1) Intersect1;
		decltype(&rtcOccluded1) Occluded1;
	};

	static lewd_embree_api g_api = {};

	template <typename T>
	static bool lewd_get(HMODULE dll, T& out, const char* name)
	{
		out = (T)GetProcAddress(dll, name);
		if (!out)
			Msg("! LEWD EMBREE: embree4.dll has no '%s' (namespaced build?)", name);
		return out != nullptr;
	}

	static bool lewd_api_load()
	{
		if (g_api.tried)
			return g_api.ok;
		g_api.tried = true;
		g_api.dll = LoadLibraryA("embree4.dll");
		if (!g_api.dll)
		{
			Msg("! LEWD EMBREE: embree4.dll not found next to the exe (error %u) - static rays stay on OPCODE",
			    GetLastError());
			return false;
		}
		HMODULE d = g_api.dll;
		bool ok = true;
		ok &= lewd_get(d, g_api.NewDevice, "rtcNewDevice");
		ok &= lewd_get(d, g_api.ReleaseDevice, "rtcReleaseDevice");
		ok &= lewd_get(d, g_api.SetDeviceErrorFunction, "rtcSetDeviceErrorFunction");
		ok &= lewd_get(d, g_api.SetDeviceMemoryMonitorFunction, "rtcSetDeviceMemoryMonitorFunction");
		ok &= lewd_get(d, g_api.NewScene, "rtcNewScene");
		ok &= lewd_get(d, g_api.ReleaseScene, "rtcReleaseScene");
		ok &= lewd_get(d, g_api.SetSceneFlags, "rtcSetSceneFlags");
		ok &= lewd_get(d, g_api.SetSceneBuildQuality, "rtcSetSceneBuildQuality");
		ok &= lewd_get(d, g_api.AttachGeometry, "rtcAttachGeometry");
		ok &= lewd_get(d, g_api.CommitScene, "rtcCommitScene");
		ok &= lewd_get(d, g_api.GetSceneBounds, "rtcGetSceneBounds");
		ok &= lewd_get(d, g_api.NewGeometry, "rtcNewGeometry");
		ok &= lewd_get(d, g_api.ReleaseGeometry, "rtcReleaseGeometry");
		ok &= lewd_get(d, g_api.SetSharedGeometryBuffer, "rtcSetSharedGeometryBuffer");
		ok &= lewd_get(d, g_api.SetGeometryEnableFilterFunctionFromArguments,
		               "rtcSetGeometryEnableFilterFunctionFromArguments");
		ok &= lewd_get(d, g_api.CommitGeometry, "rtcCommitGeometry");
		ok &= lewd_get(d, g_api.Intersect1, "rtcIntersect1");
		ok &= lewd_get(d, g_api.Occluded1, "rtcOccluded1");
		g_api.ok = ok;
		if (ok)
			Msg("* LEWD EMBREE: embree4.dll loaded");
		return ok;
	}

	// ------------------------------------------------------------------------------------------------------
	// Callbacks
	// ------------------------------------------------------------------------------------------------------
	enum lewd_q_mode
	{
		LEWD_Q_NEAREST = 0, // accept exact-passing candidates, Embree keeps the closest by its own t
		LEWD_Q_WINDOW = 1, // collect the exact-nearest in [tnear, tfar], reject everything (no early cut)
		LEWD_Q_FIRST = 2, // first exact-passing candidate ends the ray
	};

	// Per-ray context. RTCRayQueryContext MUST stay the first member: Embree hands the same pointer back.
	struct lewd_rq_ctx
	{
		RTCRayQueryContext base;
		const Fvector* verts;
		const TRI* tris;
		Fvector pos;
		Fvector dir;
		float range; // the caller's range: same "r > rRange" rejection as the OPCODE path
		int cull;
		int mode; // lewd_q_mode
		int hit; // CDB tri id, -1 = none
		float r, u, v;
	};

	static void lewd_embree_error(void* user, RTCError code, const char* str)
	{
		lewd_embree_state* s = (lewd_embree_state*)user;
		if (s)
			xr_sprintf(s->last_error, "embree error %d: %s", int(code), str ? str : "?");
		Msg("! LEWD EMBREE: error %d: %s", int(code), str ? str : "?");
	}

	static bool lewd_embree_memory(void* user, ssize_t bytes, bool /*post*/)
	{
		lewd_embree_state* s = (lewd_embree_state*)user;
		if (s)
			InterlockedAdd64(&s->mem_bytes, (LONG64)bytes);
		return true;
	}

	// The OPCODE path's acceptance for one tri: ray_tri_exact (with OPT_CULL) + ray_collider::_prim's range test
	IC bool lewd_tri(const Fvector& pos, const Fvector& dir, float range, int cull, const Fvector* V, const TRI& T,
	                 float& u, float& v, float& r)
	{
		if (CDB::lewd_hidden(&T))
			return false; // LEWD static hide: a hidden level tri is skipped exactly like xrCDB_ray's _prim (LL t71)
		const Fvector& p0 = V[T.verts[0]];
		const Fvector& p1 = V[T.verts[1]];
		const Fvector& p2 = V[T.verts[2]];
		const bool ok = cull
			                ? ray_tri_exact<true>(pos, dir, p0, p1, p2, u, v, r)
			                : ray_tri_exact<false>(pos, dir, p0, p1, p2, u, v, r);
		if (!ok)
			return false;
		if (r <= 0 || r > range)
			return false;
		return true;
	}

	// Argument filter for rtcIntersect1 / rtcOccluded1 (N is 1: the hit is an RTCHit, the ray an RTCRay)
	static void lewd_embree_filter(const RTCFilterFunctionNArguments* a)
	{
		if (!a->valid[0])
			return;
		lewd_rq_ctx* c = (lewd_rq_ctx*)a->context;
		const RTCHit* h = (const RTCHit*)a->hit;
		const unsigned prim = h->primID;
		float u, v, r;
		if (!lewd_tri(c->pos, c->dir, c->range, c->cull, c->verts, c->tris[prim], u, v, r))
		{
			a->valid[0] = 0; // the old path would never have taken this tri (back face under OPT_CULL, etc.)
			return;
		}
		switch (c->mode)
		{
		case LEWD_Q_WINDOW:
			if (c->hit < 0 || r < c->r) // old tie rule: strict <, first one found keeps an equal range
			{
				c->hit = (int)prim;
				c->r = r;
				c->u = u;
				c->v = v;
			}
			a->valid[0] = 0; // keep Embree from shrinking tfar: every tri in the window gets presented
			return;
		case LEWD_Q_FIRST:
		case LEWD_Q_NEAREST:
		default:
			c->hit = (int)prim; // accepted (for NEAREST Embree may still replace it by a closer one)
			c->r = r;
			c->u = u;
			c->v = v;
			return;
		}
	}
#endif // LEWD_EMBREE

	// ------------------------------------------------------------------------------------------------------
	// Lifetime
	// ------------------------------------------------------------------------------------------------------
	void lewd_embree_attach(MODEL* m)
	{
		if (!m || m->lewd_embree)
			return;
		lewd_embree_state* s = xr_new<lewd_embree_state>();
		ZeroMemory(s, sizeof(*s));
		m->lewd_embree = s;
		if (g_lewd_embree_rq)
			lewd_embree_build(m);
	}

	void lewd_embree_detach(MODEL* m)
	{
		if (!m || !m->lewd_embree)
			return;
		lewd_embree_state* s = m->lewd_embree;
		m->lewd_embree = nullptr;
		void* scene = InterlockedExchangePointer((PVOID volatile*)&s->scene, nullptr);
		if (scene && s->pfn_release_scene)
			((lewd_pfn_release)s->pfn_release_scene)(scene);
		if (s->device && s->pfn_release_device)
			((lewd_pfn_release)s->pfn_release_device)(s->device);
		s->device = nullptr;
		xr_delete(s);
	}

	bool lewd_embree_build(MODEL* m)
	{
		if (!m || !m->lewd_embree)
			return false;
		lewd_embree_state* s = m->lewd_embree;
		if (s->scene)
			return true;
		if (s->build_tried)
			return false; // failed once for this level: don't retry every console toggle
		s->build_tried = true;
#if LEWD_EMBREE
		if (!lewd_api_load())
		{
			xr_strcpy(s->last_error, "embree4.dll missing or incomplete");
			return false;
		}
		m->syncronize(); // -mt_cdb builds the CDB model on a thread
		const int ntris = m->get_tris_count();
		const int nverts = m->get_verts_count();
		if (ntris <= 0 || nverts <= 0)
		{
			xr_strcpy(s->last_error, "static model has no tris");
			return false;
		}

		const u64 t0 = __rdtsc();
		RTCDevice dev = g_api.NewDevice(nullptr);
		if (!dev)
		{
			xr_strcpy(s->last_error, "rtcNewDevice failed (CPU without SSE4.2?)");
			Msg("! LEWD EMBREE: rtcNewDevice failed");
			return false;
		}
		g_api.SetDeviceErrorFunction(dev, lewd_embree_error, s);
		g_api.SetDeviceMemoryMonitorFunction(dev, lewd_embree_memory, s);

		RTCScene scene = g_api.NewScene(dev);
		// ROBUST: conservative traversal, so flat (axis-aligned) tris are never skipped by box rounding.
		// FILTER_FUNCTION_IN_ARGUMENTS: our exact-test filter is passed per query (RTCIntersectArguments.filter).
		g_api.SetSceneFlags(scene, (RTCSceneFlags)(RTC_SCENE_FLAG_ROBUST | RTC_SCENE_FLAG_FILTER_FUNCTION_IN_ARGUMENTS));
		g_api.SetSceneBuildQuality(scene, RTC_BUILD_QUALITY_MEDIUM);

		// Shared buffers straight from the CDB model (no copy). The MODEL outlives the scene: ~MODEL detaches first.
		RTCGeometry geom = g_api.NewGeometry(dev, RTC_GEOMETRY_TYPE_TRIANGLE);
		g_api.SetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3, m->get_verts(), 0,
		                              sizeof(Fvector), (size_t)nverts);
		g_api.SetSharedGeometryBuffer(geom, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3, m->get_tris(), 0,
		                              sizeof(TRI), (size_t)ntris);
		g_api.SetGeometryEnableFilterFunctionFromArguments(geom, true);
		g_api.CommitGeometry(geom);
		g_api.AttachGeometry(scene, geom);
		g_api.ReleaseGeometry(geom); // the scene keeps its reference
		g_api.CommitScene(scene);

		if (s->last_error[0])
		{
			Msg("! LEWD EMBREE: scene build failed (%s) - staying on OPCODE", s->last_error);
			g_api.ReleaseScene(scene);
			g_api.ReleaseDevice(dev);
			return false;
		}

		RTCBounds b;
		g_api.GetSceneBounds(scene, &b);

		s->device = dev;
		s->pfn_intersect1 = (void*)g_api.Intersect1;
		s->pfn_occluded1 = (void*)g_api.Occluded1;
		s->pfn_release_scene = (void*)g_api.ReleaseScene;
		s->pfn_release_device = (void*)g_api.ReleaseDevice;
		s->tris = ntris;
		s->build_ms = float(double(__rdtsc() - t0) / double(lewd_clk_to_ms_div()));
		MemoryBarrier();
		InterlockedExchangePointer((PVOID volatile*)&s->scene, (void*)scene); // publish last
		// mem_bytes = what Embree allocated (memory monitor): BVH + its internal data; the vertex/index buffers
		// are the CDB model's own and are not counted (they cost nothing extra).
		Msg("* LEWD EMBREE: static BVH built: %d tris, %d verts, %.1f ms, Embree memory %.1f MB (%.1f B/tri), "
		    "bounds [%.1f %.1f %.1f]-[%.1f %.1f %.1f]",
		    ntris, nverts, s->build_ms, double(s->mem_bytes) / (1024.0 * 1024.0),
		    double(s->mem_bytes) / double(ntris), b.lower_x, b.lower_y, b.lower_z, b.upper_x, b.upper_y, b.upper_z);
		return true;
#else
		xr_strcpy(s->last_error, "built without src/3rd party/embree4 headers");
		return false;
#endif
	}

	// ------------------------------------------------------------------------------------------------------
	// Query
	// ------------------------------------------------------------------------------------------------------
	enum
	{
		LEWD_RQ_NOT_HANDLED = 0, // caller runs OPCODE
		LEWD_RQ_HANDLED = 1, // C holds the result (or no hit)
		LEWD_RQ_EXACT_REJECT = 2, // Embree's nearest hit failed ray_tri_exact: caller runs OPCODE, counted
	};

#if LEWD_EMBREE
	static void lewd_fill_ray(RTCRay& ray, const Fvector& start, const Fvector& dir, float tnear, float tfar)
	{
		ray.org_x = start.x;
		ray.org_y = start.y;
		ray.org_z = start.z;
		ray.tnear = tnear;
		ray.dir_x = dir.x;
		ray.dir_y = dir.y;
		ray.dir_z = dir.z;
		ray.time = 0.f;
		ray.tfar = tfar;
		ray.mask = 0xFFFFFFFFu;
		ray.id = 0;
		ray.flags = 0;
	}

	// rtcIntersect1 with the exact filter; returns Embree's hit tri (-1 none) and its Embree t
	static int lewd_intersect(lewd_embree_state* s, RTCScene scene, lewd_rq_ctx& ctx, float tnear, float tfar, float& t_out)
	{
		RTCIntersectArguments args;
		rtcInitIntersectArguments(&args);
		args.flags = (RTCRayQueryFlags)(RTC_RAY_QUERY_FLAG_INCOHERENT | RTC_RAY_QUERY_FLAG_INVOKE_ARGUMENT_FILTER);
		args.context = &ctx.base;
		args.filter = lewd_embree_filter;
		RTCRayHit rh;
		lewd_fill_ray(rh.ray, ctx.pos, ctx.dir, tnear, tfar);
		rh.hit.geomID = RTC_INVALID_GEOMETRY_ID;
		rh.hit.primID = RTC_INVALID_GEOMETRY_ID;
		((decltype(&rtcIntersect1))s->pfn_intersect1)(scene, &rh, &args);
		t_out = rh.ray.tfar;
		return rh.hit.geomID == RTC_INVALID_GEOMETRY_ID ? -1 : (int)rh.hit.primID;
	}
#endif

	// Embree answer for the static model.
	static int lewd_embree_query(COLLIDER& C, const MODEL* m, const Fvector& start, const Fvector& dir, float range)
	{
#if LEWD_EMBREE
		lewd_embree_state* s = m->lewd_embree;
		if (!s)
			return LEWD_RQ_NOT_HANDLED;
		RTCScene scene = (RTCScene)s->scene;
		if (!scene)
			return LEWD_RQ_NOT_HANDLED;
		const u32 mode = C.ray_options_get();
		if (!(mode & (OPT_ONLYNEAREST | OPT_ONLYFIRST)))
			return LEWD_RQ_NOT_HANDLED; // all hits: OPCODE path
		if (!(range > 0.f) || !_valid(range) || !_valid(start) || !_valid(dir))
			return LEWD_RQ_NOT_HANDLED;

		C.r_clear();

		lewd_rq_ctx ctx;
		rtcInitRayQueryContext(&ctx.base);
		ctx.verts = m->get_verts();
		ctx.tris = m->get_tris();
		ctx.pos = start;
		ctx.dir = dir;
		ctx.range = range;
		ctx.cull = (mode & OPT_CULL) ? 1 : 0;
		ctx.hit = -1;
		ctx.r = ctx.u = ctx.v = 0.f;

		// Embree's own far limit is a bit longer: the exact range test is in the filter
		const float tfar = range + 1e-3f + range * 1e-5f;

		int hit = -1;
		float hr = 0.f, hu = 0.f, hv = 0.f;
		if (mode & OPT_ONLYFIRST)
		{
			ctx.mode = LEWD_Q_FIRST;
			RTCOccludedArguments args;
			rtcInitOccludedArguments(&args);
			args.flags = (RTCRayQueryFlags)(RTC_RAY_QUERY_FLAG_INCOHERENT | RTC_RAY_QUERY_FLAG_INVOKE_ARGUMENT_FILTER);
			args.context = &ctx.base;
			args.filter = lewd_embree_filter;
			RTCRay ray;
			lewd_fill_ray(ray, start, dir, 0.f, tfar);
			((decltype(&rtcOccluded1))s->pfn_occluded1)(scene, &ray, &args);
			if (ray.tfar < 0.f && ctx.hit >= 0) // occluded: tfar = -inf; values from the exact test in the filter
			{
				hit = ctx.hit;
				hr = ctx.r;
				hu = ctx.u;
				hv = ctx.v;
			}
		}
		else
		{
			// 1. nearest by Embree
			ctx.mode = LEWD_Q_NEAREST;
			float t_e = 0.f;
			const int prim = lewd_intersect(s, scene, ctx, 0.f, tfar, t_e);
			if (prim >= 0)
			{
				// 2. exact values for Embree's tri (bit-identical range/u/v)
				float r0, u0, v0;
				if (prim >= m->get_tris_count() ||
					!lewd_tri(start, dir, range, ctx.cull, ctx.verts, ctx.tris[prim], u0, v0, r0))
					return LEWD_RQ_EXACT_REJECT;
				hit = prim;
				hr = r0;
				hu = u0;
				hv = v0;

				// 3. near ties: every exact-passing tri around t_e, smallest exact range, strict <
				const float eps = 1e-4f * t_e + 1e-4f;
				ctx.mode = LEWD_Q_WINDOW;
				ctx.hit = -1;
				float t_w;
				lewd_intersect(s, scene, ctx, _max(0.f, t_e - eps), t_e + eps, t_w);
				if (ctx.hit >= 0 && ctx.hit != prim && ctx.r < r0)
				{
					hit = ctx.hit;
					hr = ctx.r;
					hu = ctx.u;
					hv = ctx.v;
				}
			}
		}

		if (hit >= 0)
		{
			// same fields, same sources as ray_collider::_prim
			const TRI& T = ctx.tris[hit];
			RESULT& R = C.r_add();
			R.id = hit;
			R.range = hr;
			R.u = hu;
			R.v = hv;
			R.verts[0] = ctx.verts[T.verts[0]];
			R.verts[1] = ctx.verts[T.verts[1]];
			R.verts[2] = ctx.verts[T.verts[2]];
			R.dummy = T.dummy;
		}
		return LEWD_RQ_HANDLED;
#else
		(void)C;
		(void)m;
		(void)start;
		(void)dir;
		(void)range;
		return LEWD_RQ_NOT_HANDLED;
#endif
	}

	void lewd_embree_ray_query_static(COLLIDER& C, const MODEL* m, const Fvector& start, const Fvector& dir, float range)
	{
		// cvar 0: exactly the old path, no timing, no atomics
		if (!g_lewd_embree_rq)
		{
			C.ray_query_opcode(m, start, dir, range);
			return;
		}
		lewd_embree_state* s = m->lewd_embree;
		const u64 t0 = __rdtsc();
		const int q = lewd_embree_query(C, m, start, dir, range);
		if (q == LEWD_RQ_HANDLED)
		{
			InterlockedIncrement64(&s->rays_new);
			InterlockedAdd64(&s->clk_new, (LONG64)(__rdtsc() - t0));
			return;
		}
		if (q == LEWD_RQ_EXACT_REJECT)
			InterlockedIncrement64(&s->exact_rejects);
		if (s->scene)
			InterlockedIncrement64(&s->fallbacks);
		C.ray_query_opcode(m, start, dir, range);
		InterlockedIncrement64(&s->rays_old);
		InterlockedAdd64(&s->clk_old, (LONG64)(__rdtsc() - t0));
	}

	// ------------------------------------------------------------------------------------------------------
	// Stats
	// ------------------------------------------------------------------------------------------------------
	void lewd_embree_get_info(const MODEL* m, lewd_embree_info& out)
	{
		ZeroMemory(&out, sizeof(out));
		out.compiled = LEWD_EMBREE != 0;
#if LEWD_EMBREE
		out.available = g_api.tried ? g_api.ok : false;
#endif
		const lewd_embree_state* s = m ? m->lewd_embree : nullptr;
		if (!s)
			return;
		out.is_static = true;
		out.scene_built = s->scene != nullptr;
#if LEWD_EMBREE
		if (out.scene_built)
			out.available = true; // built by another module's copy
#endif
		out.tris = s->tris;
		out.build_ms = s->build_ms;
		out.embree_mb = double(s->mem_bytes) / (1024.0 * 1024.0);
		const double div = double(lewd_clk_to_ms_div());
		out.rays_old = (u64)s->rays_old;
		out.ms_old = double(s->clk_old) / div;
		out.rays_embree = (u64)s->rays_new;
		out.ms_embree = double(s->clk_new) / div;
		out.fallbacks = (u64)s->fallbacks;
		out.exact_rejects = (u64)s->exact_rejects;
		xr_strcpy(out.last_error, s->last_error);
	}

	void lewd_embree_reset_stats(MODEL* m)
	{
		lewd_embree_state* s = m ? m->lewd_embree : nullptr;
		if (!s)
			return;
		InterlockedExchange64(&s->rays_old, 0);
		InterlockedExchange64(&s->clk_old, 0);
		InterlockedExchange64(&s->rays_new, 0);
		InterlockedExchange64(&s->clk_new, 0);
		InterlockedExchange64(&s->fallbacks, 0);
		InterlockedExchange64(&s->exact_rejects, 0);
	}

	// ------------------------------------------------------------------------------------------------------
	// A/B
	// ------------------------------------------------------------------------------------------------------
	struct lewd_ab_hit
	{
		int count;
		int id;
		float range, u, v;
	};

	static void lewd_ab_take(COLLIDER& C, lewd_ab_hit& h)
	{
		h.count = C.r_count();
		if (h.count)
		{
			const RESULT* R = C.r_begin();
			h.id = R->id;
			h.range = R->range;
			h.u = R->u;
			h.v = R->v;
		}
		else
		{
			h.id = -1;
			h.range = h.u = h.v = 0.f;
		}
	}

	// bit-exact compare for nearest, hit/no-hit for first
	static bool lewd_ab_same(u32 flags, const lewd_ab_hit& a, const lewd_ab_hit& b)
	{
		if (flags & OPT_ONLYFIRST)
			return (a.count != 0) == (b.count != 0);
		return a.count == b.count && a.id == b.id && a.range == b.range && a.u == b.u && a.v == b.v;
	}

	void lewd_embree_compare(const MODEL* m, const Fvector& start, const Fvector& dir, float range, u32 flags,
	                         lewd_embree_ab_ray& out)
	{
		ZeroMemory(&out, sizeof(out));
		out.old_id = out.new_id = -1;
		if (!m)
			return;
		COLLIDER C;
		C.ray_options(flags);
		lewd_ab_hit o, n;
		C.ray_query_opcode(m, start, dir, range);
		lewd_ab_take(C, o);
		out.old_count = o.count;
		out.old_id = o.id;
		out.old_range = o.range;
		const int q = lewd_embree_query(C, m, start, dir, range);
		out.exact_reject = q == LEWD_RQ_EXACT_REJECT;
		out.handled = q == LEWD_RQ_HANDLED;
		if (!out.handled)
			return;
		lewd_ab_take(C, n);
		out.new_count = n.count;
		out.new_id = n.id;
		out.new_range = n.range;
		out.match = lewd_ab_same(flags, o, n);
	}

	static u32 lewd_xorshift(u32& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	static float lewd_rand01(u32& s)
	{
		return float(lewd_xorshift(s) >> 8) * (1.f / 16777216.f);
	}

	bool lewd_embree_ab(MODEL* m, const Fbox& box, int n, u32 seed, lewd_embree_ab_report& out)
	{
		ZeroMemory(&out, sizeof(out));
		if (!m || n <= 0 || !lewd_embree_build(m))
			return false;

		struct ray_def
		{
			Fvector p, d;
			float range;
			u32 flags;
		};
		xr_vector<ray_def> rays;
		rays.resize(n);
		u32 rs = seed ? seed : 0x1234567u;
		for (int i = 0; i < n; ++i)
		{
			ray_def& r = rays[i];
			r.p.set(box.min.x + (box.max.x - box.min.x) * lewd_rand01(rs),
			        box.min.y + (box.max.y - box.min.y) * lewd_rand01(rs),
			        box.min.z + (box.max.z - box.min.z) * lewd_rand01(rs));
			if ((i & 3) == 3)
			{
				// ground probe like character_shell_control / AI: straight down from above
				r.p.y = box.max.y - 0.5f;
				r.d.set(0.f, -1.f, 0.f);
			}
			else
			{
				// uniform direction on the sphere
				const float z = 2.f * lewd_rand01(rs) - 1.f;
				const float a = PI_MUL_2 * lewd_rand01(rs);
				const float k = _sqrt(_max(0.f, 1.f - z * z));
				r.d.set(k * _cos(a), z, k * _sin(a));
				r.d.normalize_safe();
			}
			const float q = lewd_rand01(rs);
			r.range = q < 0.3f ? 0.5f + 4.5f * lewd_rand01(rs) : (q < 0.8f
				                                                     ? 5.f + 95.f * lewd_rand01(rs)
				                                                     : 100.f + 900.f * lewd_rand01(rs));
			const int f = i % 3;
			r.flags = f == 0 ? (OPT_ONLYNEAREST | OPT_CULL) : (f == 1 ? OPT_ONLYNEAREST : OPT_ONLYFIRST);
		}

		xr_vector<lewd_ab_hit> ho, hn;
		ho.resize(n);
		hn.resize(n);
		COLLIDER C;
		const double div = double(lewd_clk_to_ms_div());

		u64 t0 = __rdtsc();
		for (int i = 0; i < n; ++i)
		{
			C.ray_options(rays[i].flags);
			C.ray_query_opcode(m, rays[i].p, rays[i].d, rays[i].range);
			lewd_ab_take(C, ho[i]);
		}
		out.ms_old = double(__rdtsc() - t0) / div;

		xr_vector<char> handled;
		handled.resize(n);
		t0 = __rdtsc();
		for (int i = 0; i < n; ++i)
		{
			C.ray_options(rays[i].flags);
			const int q = lewd_embree_query(C, m, rays[i].p, rays[i].d, rays[i].range);
			if (q == LEWD_RQ_EXACT_REJECT)
			{
				// what the live path does: OPCODE for this ray (timed, counted, not compared)
				C.ray_query_opcode(m, rays[i].p, rays[i].d, rays[i].range);
				++out.exact_rejects;
			}
			handled[i] = q == LEWD_RQ_HANDLED ? 1 : 0;
			lewd_ab_take(C, hn[i]);
		}
		out.ms_new = double(__rdtsc() - t0) / div;

		out.rays = n;
		for (int i = 0; i < n; ++i)
		{
			if (ho[i].count)
				++out.hits_old;
			if (!handled[i])
				continue;
			++out.compared;
			if (hn[i].count)
				++out.hits_new;
			if (lewd_ab_same(rays[i].flags, ho[i], hn[i]))
				continue;
			if (rays[i].flags & OPT_ONLYFIRST)
			{
				++out.mismatch_first;
			}
			else
			{
				++out.mismatch_nearest;
				if (ho[i].count && hn[i].count && ho[i].range == hn[i].range)
					++out.tie_nearest;
				if (out.mismatch_nearest <= 8)
					Msg("~ LEWD EMBREE A/B #%d: old id %d r %.6f | new id %d r %.6f (p %.3f,%.3f,%.3f d %.4f,%.4f,%.4f)",
					    i, ho[i].id, ho[i].range, hn[i].id, hn[i].range, VPUSH(rays[i].p), VPUSH(rays[i].d));
			}
		}
		return true;
	}
}
