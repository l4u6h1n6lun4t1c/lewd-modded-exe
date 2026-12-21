#include "stdafx.h"
#include "../../xrEngine/LewdDebris.h"

// LEWD debris burst - R4 drawing (simulation: xrEngine/LewdDebris.cpp).
//
// Approach: chunk-local geometry through the shared dynamic vertex/index streams (RCache.Vertex /
// RCache.Index), one draw call per material per batch of up to 72 chunks, drawn inside the deferred
// G-buffer pass right after the detail objects. The shader is the stock deferred model shader
// ("models\\model" + the class texture) compiled for one bone per vertex (SKIN_1, 36-byte vertex vertHW_1W /
// dwDecl_01W in FSkinned.cpp), with identity world matrix: every chunk is one "bone". sbones_array holds the
// chunk poses of this frame, sbones_array_prev those of the last one, exactly as CSkeletonX feeds its models, so
// the motion vectors follow each chunk. (World-space vertices with SKIN_0 only carried the camera motion: TAA
// blended fast chunks with the background for the first frames of a burst, they looked see-through.)
// So the chunks write normal G-buffer data and get sun, hemi, point/spot lights, SSAO and fog like any dynamic
// object, without new shaders or assets.
//
// Why not instancing: the only instanced path (detail objects) uses its own detail shaders (no bump, wave
// constants, its own vertex format); hooking it would need new .vs files in every shader pack. 2000 chunks =
// ~28 draws, 6 constant rows per chunk and ~1.7 MB of vertices per frame.

namespace
{
#pragma pack(push, 1)
struct SDebrisVert // == vertHW_1W (FSkinned.cpp), 36 bytes
{
	float P[4];
	u32 N;
	u32 T;
	u32 B;
	float tc[2];
};
#pragma pack(pop)

D3DVERTEXELEMENT9 s_decl[] = // == dwDecl_01W (FSkinned.cpp)
{
	{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
	{0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
	{0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
	{0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
	{0, 28, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
	D3DDECL_END()
};

IC u8 pack_n(float v) // == q_N (FSkinned.cpp)
{
	int i = iFloor((v + 1.f) * 127.5f);
	return u8(clampr(i, 0, 255));
}

IC u32 pack_dir(const Fvector& v)
{
	return color_rgba(pack_n(v.x), pack_n(v.y), pack_n(v.z), 0);
}

// chunk mesh templates: jittered boxes and wedges in a unit cube, 6 faces x 4 vertices, flat shaded
// BATCH: the stock skin.h has sbones_array[256 - 22] = 78 bones of 3 rows, and the row index is a byte (max 85 bones)
enum { VARIANTS = 8, TV = 24, TI = 36, BATCH = 72 };
struct STemplateVert
{
	Fvector p, n, t, b;
	float u, v;
};
struct STemplate
{
	STemplateVert v[TV];
	u16 i[TI];
};
STemplate s_templates[VARIANTS];
bool s_templates_built = false;

void build_templates()
{
	if (s_templates_built)
		return;
	s_templates_built = true;

	// corner c: bit0 = +x, bit1 = +y, bit2 = +z
	static const int faces[6][4] = {
		{1, 3, 7, 5}, {0, 4, 6, 2}, // +x, -x
		{2, 6, 7, 3}, {0, 1, 5, 4}, // +y, -y
		{4, 5, 7, 6}, {0, 2, 3, 1}, // +z, -z
	};
	u32 seed = 0x1234567u;
	auto rnd = [&seed]() {
		seed = seed * 1664525u + 1013904223u;
		return float((seed >> 8) & 0xffff) / 65535.f; // 0..1
	};

	for (int k = 0; k < VARIANTS; ++k)
	{
		Fvector c[8];
		const float jit = (k < 3) ? 0.12f : 0.2f;
		for (int i = 0; i < 8; ++i)
		{
			c[i].set((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f);
			c[i].x += (rnd() * 2.f - 1.f) * jit;
			c[i].y += (rnd() * 2.f - 1.f) * jit;
			c[i].z += (rnd() * 2.f - 1.f) * jit;
		}
		if (k >= 6)
		{
			// wedge: the top edge at +z drops almost to the bottom
			c[6].y = -0.35f + rnd() * 0.1f;
			c[7].y = -0.35f + rnd() * 0.1f;
		}
		// keep the template centred so the support extent in the sim stays roughly right
		Fvector ctr = {0.f, 0.f, 0.f};
		for (int i = 0; i < 8; ++i) ctr.add(c[i]);
		ctr.div(8.f);
		for (int i = 0; i < 8; ++i) c[i].sub(ctr);

		STemplate& T = s_templates[k];
		for (int f = 0; f < 6; ++f)
		{
			const Fvector& a = c[faces[f][0]];
			const Fvector& b = c[faces[f][1]];
			const Fvector& cc = c[faces[f][2]];
			const Fvector& d = c[faces[f][3]];
			Fvector d1, d2, n, fc;
			d1.sub(cc, a);
			d2.sub(d, b);
			n.crossproduct(d1, d2);
			fc.add(a, b).add(cc).add(d).div(4.f);
			if (n.square_magnitude() < 1e-10f) n.set(fc);
			n.normalize_safe();
			if (n.dotproduct(fc) < 0.f) n.invert(); // outward (convex, centred)

			Fvector t, bb;
			t.sub(b, a);
			t.mad(n, -t.dotproduct(n)).normalize_safe();
			bb.crossproduct(n, t);
			if (bb.dotproduct(Fvector().sub(d, a)) < 0.f) bb.invert();

			static const float uv[4][2] = {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
			for (int j = 0; j < 4; ++j)
			{
				STemplateVert& v = T.v[f * 4 + j];
				v.p = c[faces[f][j]];
				v.n = n;
				v.t = t;
				v.b = bb;
				v.u = uv[j][0];
				v.v = uv[j][1];
			}
			const u16 base = u16(f * 4);
			u16* I = T.i + f * 6;
			I[0] = base; I[1] = u16(base + 1); I[2] = u16(base + 2);
			I[3] = base; I[4] = u16(base + 2); I[5] = u16(base + 3);
		}
	}
}

// per-material shaders, rebuilt when the settings change, released on level unload / device destroy
ref_shader s_shaders[CLewdDebris::MAX_MATERIALS];
u32 s_shaders_version = 0;
ref_geom s_geom;
ID3DVertexBuffer* s_geom_vb = nullptr;
ID3DIndexBuffer* s_geom_ib = nullptr;
xr_vector<u32> s_visible;

void ensure_shaders()
{
	const u32 ver = g_lewd_debris.settings_version();
	const u32 n = g_lewd_debris.material_count();
	if (ver == s_shaders_version)
		return;
	s_shaders_version = ver;

	// stock deferred model shader, compiled for one bone per vertex (see header comment)
	const s32 prev_skinning = RImplementation.m_skinning;
	const bool prev_hud = RImplementation.hud_loading;
	RImplementation.shader_option_skinning(1);
	RImplementation.hud_loading = false;
	for (u32 m = 0; m < CLewdDebris::MAX_MATERIALS; ++m)
	{
		s_shaders[m].destroy();
		if (m < n)
		{
			const SLewdDebrisMaterial& M = g_lewd_debris.material(m);
			s_shaders[m].create(M.shader, M.texture);
		}
	}
	RImplementation.shader_option_skinning(prev_skinning);
	RImplementation.hud_loading = prev_hud;
}

void ensure_geom()
{
	ID3DVertexBuffer* vb = RCache.Vertex.Buffer();
	ID3DIndexBuffer* ib = RCache.Index.Buffer();
	if (s_geom._get() && vb == s_geom_vb && ib == s_geom_ib)
		return;
	s_geom.create(s_decl, vb, ib); // the dynamic streams are re-created on device reset
	s_geom_vb = vb;
	s_geom_ib = ib;
}

IC void quat_axes(const float* q, Fvector& ax, Fvector& ay, Fvector& az) // == LewdDebris.cpp
{
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	ax.set(1.f - 2.f * (y * y + z * z), 2.f * (x * y + w * z), 2.f * (x * z - w * y));
	ay.set(2.f * (x * y - w * z), 1.f - 2.f * (x * x + z * z), 2.f * (y * z + w * x));
	az.set(2.f * (x * z + w * y), 2.f * (y * z - w * x), 1.f - 2.f * (x * x + y * y));
}

// a chunk the draw may use: finite, sane size and a unit-ish quaternion
bool chunk_drawable(const SLewdDebrisChunk& c)
{
	if (!_valid(c.pos) || !_valid(c.size) || c.size <= 0.f || c.size > float(CLewdDebris::MAX_SIZE_CM) * 0.01f)
		return false;
	const float qq = c.q[0] * c.q[0] + c.q[1] * c.q[1] + c.q[2] * c.q[2] + c.q[3] * c.q[3];
	return _valid(qq) && qq > 0.5f && qq < 1.5f;
}

// one chunk pose as three constant rows (rotation + translation), the layout CSkeletonX::_Render writes
void set_pose(R_constant* C, u32 bone, const Fvector& pos, const float* q)
{
	Fvector ax, ay, az;
	quat_axes(q, ax, ay, az);
	const u32 id = bone * 3;
	RCache.set_ca(C, id + 0, ax.x, ay.x, az.x, pos.x);
	RCache.set_ca(C, id + 1, ax.y, ay.y, az.y, pos.y);
	RCache.set_ca(C, id + 2, ax.z, ay.z, az.z, pos.z);
}

// all 24 vertices collapsed onto one point (the chunk origin): zero-area triangles, nothing rasterised,
// the batch layout (24 verts / 36 indices per slot) stays intact
void emit_degenerate(SDebrisVert* V, u16* I, u16 vbase, u32 bone)
{
	for (int j = 0; j < TV; ++j)
	{
		SDebrisVert& o = V[j];
		o.P[0] = o.P[1] = o.P[2] = 0.f;
		o.P[3] = 1.f;
		o.T = o.B = color_rgba(128, 255, 128, 0);
		o.N = color_rgba(128, 255, 128, bone * 3);
		o.tc[0] = o.tc[1] = 0.f;
	}
	for (int k = 0; k < TI; ++k)
		I[k] = vbase;
}

// write one chunk: 24 vertices in chunk space (scaled, not rotated), 36 indices (local to the batch).
// Returns false (and writes a degenerate slot) when any vertex comes out non-finite or farther from the chunk centre than the chunk can reach.
bool emit_chunk(const SLewdDebrisChunk& c, const SLewdDebrisMaterial& M, float fade, SDebrisVert* V, u16* I,
                u16 vbase, u32 bone, Fbox* bb)
{
	if (!chunk_drawable(c) || !_valid(fade))
	{
		emit_degenerate(V, I, vbase, bone);
		return false;
	}
	const STemplate& T = s_templates[c.seed % VARIANTS];
	// template corners are within ~0.75 of the unit cube centre; any vertex beyond this is a bug
	const float reach = c.size * _max(M.aspect.x, _max(M.aspect.y, M.aspect.z)) * 1.5f + 0.01f;
	const float reach2 = reach * reach;
	if (bb) bb->modify(c.pos);

	const float s = c.size * fade;
	const Fvector S = {M.aspect.x * s, M.aspect.y * s, M.aspect.z * s};
	const Fvector Si = {1.f / _max(S.x, 1e-6f), 1.f / _max(S.y, 1e-6f), 1.f / _max(S.z, 1e-6f)};

	// texture window: chunk-sized piece of the class texture at a random place
	const float uvs = c.size / _max(M.tile, 0.05f);
	const float u0 = float((c.seed >> 8) & 1023) / 1024.f;
	const float v0 = float((c.seed >> 18) & 1023) / 1024.f;

	for (int j = 0; j < TV; ++j)
	{
		const STemplateVert& tv = T.v[j];
		Fvector p, n, t, b;

		p.set(tv.p.x * S.x, tv.p.y * S.y, tv.p.z * S.z);
		if (!_valid(p) || p.square_magnitude() > reach2)
		{
			emit_degenerate(V, I, vbase, bone);
			return false;
		}

		n.set(tv.n.x * Si.x, tv.n.y * Si.y, tv.n.z * Si.z); // normal: inverse-transpose of the scale
		n.normalize_safe();
		t.set(tv.t.x * S.x, tv.t.y * S.y, tv.t.z * S.z);
		t.normalize_safe();
		b.set(tv.b.x * S.x, tv.b.y * S.y, tv.b.z * S.z);
		b.normalize_safe();

		SDebrisVert& o = V[j];
		o.P[0] = p.x;
		o.P[1] = p.y;
		o.P[2] = p.z;
		o.P[3] = 1.f;
		o.N = pack_dir(n) | color_rgba(0, 0, 0, bone * 3); // alpha = first row of the chunk's bone
		o.T = pack_dir(t);
		o.B = pack_dir(b);
		o.tc[0] = u0 + tv.u * uvs;
		o.tc[1] = v0 + tv.v * uvs;
	}
	for (int k = 0; k < TI; ++k)
		I[k] = u16(vbase + T.i[k]);
	return true;
}

// once-per-second bench log while chunks are alive
u32 s_log_time = 0;
u32 s_stat_drawn = 0, s_stat_batches = 0, s_stat_rejected = 0, s_stat_frames = 0;

void debris_log(u32 alive)
{
	if (!alive)
	{
		s_stat_drawn = s_stat_batches = s_stat_rejected = s_stat_frames = 0;
		return;
	}
	if (Device.dwTimeGlobal < s_log_time)
		return;
	s_log_time = Device.dwTimeGlobal + 1000;
	float max_size = 0.f;
	for (const SLewdDebrisChunk& c : g_lewd_debris.chunks())
		if (_valid(c.size) && c.size > max_size) max_size = c.size;
	const u32 f = _max(s_stat_frames, 1u);
	Msg("LEWD DEBRIS alive %u, drawn %u, batches %u, rejected %u (per frame, avg of %u), max size %.2f m",
	    alive, s_stat_drawn / f, s_stat_batches / f, s_stat_rejected / f, s_stat_frames, max_size);
	s_stat_drawn = s_stat_batches = s_stat_rejected = s_stat_frames = 0;
}
} // namespace

// main view, deferred G-buffer pass (r4_R_render.cpp, after the detail objects). Never in a shadow /
// smap pass: the call sits only in the PHASE_NORMAL scene path and is guarded here as well.
void lewd_debris_render()
{
	if (!g_pGameLevel || RImplementation.phase != CRender::PHASE_NORMAL)
		return;
	const xr_vector<SLewdDebrisChunk>& chunks = g_lewd_debris.chunks();
	const u32 alive = chunks.size();
	debris_log(alive);
	if (!alive || !ps_lewd_debris_draw)
		return;
	++s_stat_frames;

	PIX_EVENT(LEWD_DEBRIS);
	build_templates();
	ensure_shaders();
	ensure_geom();

	const u32 n_mat = g_lewd_debris.material_count();
	const float fade_time = ps_lewd_debris_fade;
	const float dist2 = ps_lewd_debris_draw_dist * ps_lewd_debris_draw_dist;
	const Fvector& cam = Device.vCameraPosition;
	const u32 stride = sizeof(SDebrisVert);
	VERIFY(stride == s_geom.stride());

	// Renderer state this draw changes and must hand back unchanged. Static geometry drawn after us (the
	// terrain pass r_dsgraph_render_landscape(1) with the terrain prepass on, LODs, ...) calls only
	// apply_lmaterial(), which reads o_hemi / o_sun / o_hemi_cube left over from the last apply_object().
	// Leaving our flat debris values there re-lit whole terrain leaves after every burst: large flat
	// grey triangles/quads on the ground with sharp edges (bench t70, gone with lewd_debris_draw 0).
	struct SSaved
	{
		float hemi, sun, cube[CROS_impl::NUM_FACES];
		bool hot_own;
		Fmatrix w_prev;
	} saved;
	// t77 (bench t74g: a straight-edged dark rectangle over ground, grass and trees for the 3-7 s chunk life,
	// gone with lewd_debris_draw 0 or no burst): hand back the WHOLE pipeline state cache (raster / depth-stencil /
	// blend objects + descriptions, stencil ref, sample mask, scissor override) and the world matrix the frame had
	// before the draw, not a fixed CULL_CCW + identity. lewd_debris_skip bits bisect the rest (LewdDebris.h).
	const int skip = ps_lewd_debris_skip;
	const dx10StateManager saved_sm = StateManager;
	const Fmatrix saved_w = RCache.xforms.m_w;
	saved.hemi = RImplementation.o_hemi;
	saved.sun = RImplementation.o_sun;
	CopyMemory(saved.cube, RImplementation.o_hemi_cube, sizeof(saved.cube));
	saved.hot_own = RImplementation.o_hotness_own;
	saved.w_prev = RCache.xforms.m_w_prev;
	const bool dbg = ps_lewd_debris_dbg != 0;

	// flat lighting terms (as apply_object would set them from an object's light track)
	if (!(skip & 2))
	{
		RImplementation.o_hemi = ps_lewd_debris_hemi;
		RImplementation.o_sun = ps_lewd_debris_sun;
		RImplementation.o_hotness_own = false;
		for (int f = 0; f < CROS_impl::NUM_FACES; ++f)
			RImplementation.o_hemi_cube[f] = ps_lewd_debris_hemi;
	}
	if (!(skip & 8))
		RCache.bus_object.apply(nullptr);

	for (u32 m = 0; m < n_mat; ++m)
	{
		Shader* sh = s_shaders[m]._get();
		if (!sh)
			continue;
		ShaderElement* E = sh->E[SE_R2_NORMAL_HQ]._get();
		if (!E)
			E = sh->E[SE_R2_NORMAL_LQ]._get();
		if (!E || E->passes.empty())
			continue;
		const SLewdDebrisMaterial& M = g_lewd_debris.material(m);
		const float rmul = 0.5f * _max(M.aspect.x, _max(M.aspect.y, M.aspect.z)) * 1.8f;

		// visible chunks of this material
		s_visible.clear();
		for (u32 i = 0; i < chunks.size(); ++i)
		{
			const SLewdDebrisChunk& c = chunks[i];
			if (c.material != m)
				continue;
			if (!chunk_drawable(c)) // NaN / huge / broken quaternion: never reaches the vertex buffer
			{
				++s_stat_rejected;
				continue;
			}
			if (c.pos.distance_to_sqr(cam) > dist2)
				continue;
			Fvector ctr = c.pos;
			if (!RImplementation.ViewBase.testSphere_dirty(ctr, c.size * rmul))
				continue;
			const float fd = c.fade(fade_time);
			if (!_valid(fd) || fd <= 0.01f)
				continue;
			s_visible.push_back(i);
		}
		if (s_visible.empty())
			continue;

		for (u32 first = 0; first < s_visible.size(); first += BATCH)
		{
			const u32 nb = _min((u32)BATCH, (u32)s_visible.size() - first);
			// every batch locks its own range: v_off / i_off are this lock's start (the ring may have wrapped);
			// indices are local to the batch (0 .. nb*24-1) and the draw passes v_off as base vertex, never both
			const u32 n_verts = nb * TV;
			const u32 n_idx = nb * TI;
			u32 v_off = 0, i_off = 0;
			Fbox bb;
			bb.invalidate();
			SDebrisVert* V = (SDebrisVert*)RCache.Vertex.Lock(n_verts, stride, v_off);
			u16* I = RCache.Index.Lock(n_idx, i_off);
			// all nb slots are written (a rejected chunk writes a zero-area slot), so the draw never reads tail data
			for (u32 k = 0; k < nb; ++k)
			{
				const SLewdDebrisChunk& c = chunks[s_visible[first + k]];
				if (emit_chunk(c, M, c.fade(fade_time), V + k * TV, I + k * TI, u16(k * TV), k, dbg ? &bb : nullptr))
					++s_stat_drawn;
				else
					++s_stat_rejected;
			}
			if (dbg)
			{
				// tracked while writing (mapped dynamic buffers are write-only); the largest local index is the
				// last slot's last vertex
				const u32 imax = n_verts - 1;
				Msg("LEWD DEBRIS dbg frame %u mat %u batch %u: chunks %u, verts %u, indices %u (max idx %u), vOffset %u, "
				    "iOffset %u, min (%.2f %.2f %.2f) max (%.2f %.2f %.2f)",
				    Device.dwFrame, m, first / BATCH, nb, n_verts, n_idx, imax, v_off, i_off, bb.min.x, bb.min.y,
				    bb.min.z, bb.max.x, bb.max.y, bb.max.z);
			}
			RCache.Index.Unlock(n_idx);
			RCache.Vertex.Unlock(n_verts, stride);

			for (u32 pass = 0; pass < E->passes.size(); ++pass)
			{
				RCache.set_Element(E, pass);
				RCache.set_Geometry(s_geom);
				RCache.set_xform_world(Fidentity); // the bones are world poses
				R_constant* bones = RCache.get_c("sbones_array");
				if (!bones)
				{
					static bool told = false;
					if (!told) Msg("! LEWD DEBRIS: shader %s has no sbones_array, chunks not drawn", M.shader);
					told = true;
					continue;
				}
				const bool motion = RImplementation.o.ssfx_motionvectors && !(skip & 4);
				R_constant* bones_prev = motion ? RCache.get_c("sbones_array_prev") : nullptr;
				for (u32 k = 0; k < nb; ++k)
				{
					const SLewdDebrisChunk& c = chunks[s_visible[first + k]];
					set_pose(bones, k, c.pos, c.q);
					if (bones_prev)
						set_pose(bones_prev, k, c.prev_pos, c.prev_q);
				}
				if (skip & 16)
					RCache.set_Stencil(FALSE);
				if (motion)
				{
					RCache.set_xform_world_prev(Fidentity);
					Fmatrix wvp_prev;
					wvp_prev.mul(RCache.xforms.m_p_prev, RCache.xforms.m_v_prev);
					RCache.set_c("m_wvp_prev", wvp_prev); // as CSkeletonX does for its models
				}
				RCache.set_CullMode(CULL_NONE); // after set_Element: the pass restores its rasterizer state
				if (!(skip & 64))
					RImplementation.apply_lmaterial();
				if (!(skip & 1))
					RCache.Render(D3DPT_TRIANGLELIST, v_off, 0, n_verts, i_off, n_idx / 3);
			}
			RCache.stat.r.s_dynamic.add(nb * TV);
			++s_stat_batches;
		}
	}
	if (skip & 32)
	{
		RCache.set_CullMode(CULL_CCW); // t76 end state
		RCache.set_xform_world(Fidentity);
	}
	else
	{
		StateManager = saved_sm; // t77: the frame's own pipeline state again
		StateManager.ForceApplyAll();
		RCache.set_xform_world(saved_w);
	}

	// hand the lighting terms back (see SSaved above), so the next draw that only calls
	// apply_lmaterial() sees exactly what it would have seen without the debris
	RImplementation.o_hemi = saved.hemi;
	RImplementation.o_sun = saved.sun;
	CopyMemory(RImplementation.o_hemi_cube, saved.cube, sizeof(saved.cube));
	RImplementation.o_hotness_own = saved.hot_own;
	if (RImplementation.o.ssfx_motionvectors && !(skip & 4))
		RCache.set_xform_world_prev(saved.w_prev);
}

// level unload / device destroy: drop the shaders and the geometry (the renderer goes before the global)
void lewd_debris_render_release()
{
	for (u32 m = 0; m < CLewdDebris::MAX_MATERIALS; ++m)
		s_shaders[m].destroy();
	s_shaders_version = 0;
	s_geom.destroy();
	s_geom_vb = nullptr;
	s_geom_ib = nullptr;
	xr_vector<u32>().swap(s_visible);
}
