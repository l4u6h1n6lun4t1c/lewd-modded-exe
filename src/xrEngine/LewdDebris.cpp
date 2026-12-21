#include "stdafx.h"
#include "LewdDebris.h"
#include "IGame_Level.h"
#include "GameMtlLib.h"
#include "../xrCDB/xr_area.h"

// LEWD debris burst - simulation side. See LewdDebris.h / LEWD_DEBRIS_NOTES.md.

ENGINE_API CLewdDebris g_lewd_debris;

ENGINE_API int ps_lewd_debris_max = 2000;
ENGINE_API int ps_lewd_debris_draw = 1;
ENGINE_API float ps_lewd_debris_draw_dist = 150.f;
ENGINE_API int ps_lewd_debris_ray_interval = 3;
ENGINE_API int ps_lewd_debris_ray_budget = 400;
ENGINE_API float ps_lewd_debris_life_min = 3.f;
ENGINE_API float ps_lewd_debris_life_max = 7.f;
ENGINE_API float ps_lewd_debris_fade = 0.8f;
ENGINE_API float ps_lewd_debris_hemi = 0.6f;
ENGINE_API float ps_lewd_debris_sun = 0.75f;
ENGINE_API int ps_lewd_debris_dbg = 0;
ENGINE_API int ps_lewd_debris_skip = 0; // t77 bisect bitmask, see LewdDebris.h

namespace
{
const float k_gravity = 9.81f;
const float k_substep = 1.f / 60.f; // simulation step, the frame dt is split into equal substeps <= this
const u32 k_max_substeps = 4;       // dt above 4/60 s (hitch) is clamped, chunks slow down instead of tunnelling
const u32 k_max_per_burst = 4000;

class CDebrisRandom
{
	u32 m_state;
public:
	CDebrisRandom() : m_state(0x2545F491u) {}
	void seed(u32 s) { m_state = s ? s : 0x2545F491u; }
	u32 next()
	{
		// xorshift32
		u32 x = m_state;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		m_state = x;
		return x;
	}
	float f01() { return float(next() >> 8) * (1.f / 16777216.f); }
	float f(float a, float b) { return a + (b - a) * f01(); }
	void dir(Fvector& d) // uniform on the unit sphere
	{
		const float z = f(-1.f, 1.f);
		const float a = f(0.f, PI_MUL_2);
		const float r = _sqrt(_max(0.f, 1.f - z * z));
		d.set(r * _cos(a), r * _sin(a), z);
	}
};
CDebrisRandom g_rnd;

IC void quat_mul(const float* a, const float* b, float* o) // o = a * b, (x, y, z, w)
{
	const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	o[0] = x; o[1] = y; o[2] = z; o[3] = w;
}

IC void quat_normalize(float* q)
{
	const float l2 = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
	if (l2 < 1e-12f) { q[0] = q[1] = q[2] = 0.f; q[3] = 1.f; return; }
	const float inv = 1.f / _sqrt(l2);
	q[0] *= inv; q[1] *= inv; q[2] *= inv; q[3] *= inv;
}

// rotation matrix columns (body x, y, z axes in world space) of a unit quaternion
IC void quat_axes(const float* q, Fvector& ax, Fvector& ay, Fvector& az)
{
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	ax.set(1.f - 2.f * (y * y + z * z), 2.f * (x * y + w * z), 2.f * (x * z - w * y));
	ay.set(2.f * (x * y - w * z), 1.f - 2.f * (x * x + z * z), 2.f * (y * z + w * x));
	az.set(2.f * (x * z + w * y), 2.f * (y * z - w * x), 1.f - 2.f * (x * x + y * y));
}

void set_material(SLewdDebrisMaterial& m, LPCSTR name, LPCSTR texture, LPCSTR shader, float tile, float ax, float ay,
                  float az, float restitution, float friction, float spin)
{
	xr_strcpy(m.name, name);
	xr_strcpy(m.texture, texture);
	xr_strcpy(m.shader, shader);
	m.tile = tile;
	m.aspect.set(ax, ay, az);
	m.restitution = restitution;
	m.friction = friction;
	m.density_spin = spin;
}
} // namespace

CLewdDebris::CLewdDebris()
	: m_material_count(0), m_settings_loaded(false), m_settings_version(0), m_frame(0), m_seed(0x9E3779B9u)
{
	InitializeSRWLock(&m_lock);
}

// Built-in classes, then [lewd_debris] in system.ltx (optional, e.g. from a mod_system_*.ltx):
//   shader       = models\model                         ; default shader of every class
//   mat_<name>   = texture, tile_m, aspect_x, aspect_y, aspect_z, restitution, friction[, spin]
// A mat_ line with a built-in name overrides it; any other name adds a class (16 at most).
void CLewdDebris::load_settings()
{
	if (m_settings_loaded)
		return;
	m_settings_loaded = true;
	++m_settings_version;

	string64 shader = "models\\model";
	LPCSTR sect = "lewd_debris";
	const bool have = pSettings && pSettings->section_exist(sect);
	if (have && pSettings->line_exist(sect, "shader"))
		xr_strcpy(shader, pSettings->r_string(sect, "shader"));

	m_material_count = 5;
	set_material(m_materials[0], "brick", "briks\\briks_br1", shader, 1.2f, 1.f, 0.55f, 0.75f, 0.25f, 0.6f, 1.f);
	set_material(m_materials[1], "concrete", "crete\\crete_beton_1", shader, 2.f, 1.f, 0.8f, 0.9f, 0.2f, 0.65f, 0.9f);
	set_material(m_materials[2], "wood", "wood\\wood_board_01", shader, 1.f, 2.6f, 0.35f, 0.5f, 0.35f, 0.5f, 1.3f);
	set_material(m_materials[3], "metal", "mtl\\mtl_angar_a", shader, 1.5f, 1.f, 0.18f, 0.8f, 0.3f, 0.4f, 1.2f);
	set_material(m_materials[4], "glass", "glas\\glas_gr01", shader, 0.8f, 1.f, 0.08f, 0.8f, 0.3f, 0.3f, 1.5f);

	if (!have)
		return;

	const u32 lines = pSettings->line_count(sect);
	for (u32 i = 0; i < lines; ++i)
	{
		LPCSTR N = nullptr, V = nullptr;
		if (!pSettings->r_line(sect, i, &N, &V) || !N || !V)
			continue;
		if (0 != strncmp(N, "mat_", 4) || !N[4])
			continue;
		LPCSTR name = N + 4;
		if (_GetItemCount(V) < 7)
		{
			Msg("! [lewd_debris] %s: need texture, tile, ax, ay, az, restitution, friction[, spin]", N);
			continue;
		}
		string_path tex;
		string64 tmp;
		_GetItem(V, 0, tex);
		float vals[7] = { 1.f, 1.f, 1.f, 1.f, 0.25f, 0.5f, 1.f };
		const int n = _min(_GetItemCount(V), 8);
		for (int k = 1; k < n; ++k)
			vals[k - 1] = (float)atof(_GetItem(V, k, tmp));

		u32 slot = m_material_count;
		for (u32 m = 0; m < m_material_count; ++m)
			if (0 == xr_strcmp(m_materials[m].name, name)) { slot = m; break; }
		if (slot >= MAX_MATERIALS)
		{
			Msg("! [lewd_debris] more than %d materials, %s ignored", MAX_MATERIALS, N);
			continue;
		}
		set_material(m_materials[slot], name, tex, shader, _max(0.05f, vals[0]), _max(0.02f, vals[1]),
		             _max(0.02f, vals[2]), _max(0.02f, vals[3]), clampr(vals[4], 0.f, 0.95f), clampr(vals[5], 0.f, 1.f),
		             _max(0.f, vals[6]));
		if (slot == m_material_count)
			++m_material_count;
	}
}

u32 CLewdDebris::material_count()
{
	load_settings();
	return m_material_count;
}

const SLewdDebrisMaterial& CLewdDebris::material(u32 i)
{
	load_settings();
	return m_materials[i < m_material_count ? i : 0];
}

s32 CLewdDebris::material_id(LPCSTR name)
{
	load_settings();
	if (!name || !*name)
		return -1;
	for (u32 m = 0; m < m_material_count; ++m)
		if (0 == stricmp(m_materials[m].name, name))
			return (s32)m;
	return -1;
}

u32 CLewdDebris::Burst(const Fvector& pos, const Fvector& dir, float speed, u32 count, LPCSTR material,
                       float spread_deg, float size_min, float size_max)
{
	if (!count || !_valid(pos) || !_valid(dir) || !_valid(speed) || !_valid(spread_deg) || !_valid(size_min) ||
		!_valid(size_max))
		return 0;

	SBurst b;
	b.pos.set(pos);
	b.dir.set(dir);
	if (b.dir.square_magnitude() < 1e-8f) b.dir.set(0.f, 1.f, 0.f);
	else b.dir.normalize();
	b.speed = clampr(speed, 0.f, 200.f);
	b.count = _min(count, _min(k_max_per_burst, (u32)_max(ps_lewd_debris_max, 1)));
	b.spread = deg2rad(clampr(spread_deg, 0.f, 360.f));
	// sizes are metres; above 1.5 m is a caller bug (cm passed as m, arguments shifted) and would lie on the
	// ground as big flat plates (metal/glass aspect), so clamp and say so
	const float size_cap = float(MAX_SIZE_CM) * 0.01f;
	if (size_min > size_cap || size_max > size_cap)
		Msg("! lewd_debris.burst: size_min %.3f / size_max %.3f m above %.2f m, clamped (material [%s], count %u)",
		    size_min, size_max, size_cap, material ? material : "", count);
	b.size_min = clampr(_min(size_min, size_max), 0.005f, size_cap);
	b.size_max = clampr(_max(size_min, size_max), 0.005f, size_cap);

	AcquireSRWLockExclusive(&m_lock);
	s32 mat = material_id(material);
	if (mat < 0)
	{
		Msg("! lewd_debris.burst: unknown material [%s], using [%s]", material ? material : "", m_materials[0].name);
		mat = 0;
	}
	b.material = (u8)mat;
	m_pending.push_back(b);
	ReleaseSRWLockExclusive(&m_lock);
	return b.count;
}

void CLewdDebris::Clear()
{
	AcquireSRWLockExclusive(&m_lock);
	xr_vector<SBurst>().swap(m_pending);
	ReleaseSRWLockExclusive(&m_lock);
	// free the memory too: this runs on level unload and the global outlives the allocator at exit
	xr_vector<SLewdDebrisChunk>().swap(m_chunks);
	xr_vector<u32>().swap(m_tmp);
}

u32 CLewdDebris::Count()
{
	AcquireSRWLockExclusive(&m_lock);
	u32 n = m_chunks.size();
	for (const SBurst& b : m_pending)
		n += b.count;
	ReleaseSRWLockExclusive(&m_lock);
	return n;
}

// Free slots for `need` new chunks under ps_lewd_debris_max: sleeping chunks go first, then the oldest
// (by age / life). One nth_element pass, O(n).
void CLewdDebris::make_room(u32 need)
{
	const u32 cap = (u32)_max(ps_lewd_debris_max, 0);
	const u32 have = m_chunks.size();
	if (have + need <= cap)
		return;
	const u32 excess = have + need - cap;
	if (excess >= have)
	{
		m_chunks.clear();
		return;
	}

	m_tmp.resize(have);
	for (u32 i = 0; i < have; ++i)
		m_tmp[i] = i;
	auto key = [this](u32 i) {
		const SLewdDebrisChunk& c = m_chunks[i];
		return ((c.flags & SLewdDebrisChunk::ECF_SLEEP) ? 2.f : 0.f) + c.age / _max(c.life, 0.01f);
	};
	std::nth_element(m_tmp.begin(), m_tmp.begin() + excess, m_tmp.end(),
	                 [&key](u32 a, u32 b) { return key(a) > key(b); });
	for (u32 k = 0; k < excess; ++k)
		m_chunks[m_tmp[k]].life = -1.f; // dead marker

	u32 w = 0;
	for (u32 i = 0; i < have; ++i)
		if (m_chunks[i].life >= 0.f)
		{
			if (w != i) m_chunks[w] = m_chunks[i];
			++w;
		}
	m_chunks.resize(w);
}

void CLewdDebris::spawn(const SBurst& b)
{
	if (b.material >= m_material_count)
		return;
	const SLewdDebrisMaterial& mat = m_materials[b.material];
	const u32 cap = (u32)_max(ps_lewd_debris_max, 0);
	const u32 count = _min(b.count, cap);
	if (!count)
		return;
	make_room(count);

	// basis around the burst direction
	Fvector fwd = b.dir, side, up;
	Fvector::generate_orthonormal_basis_normalized(fwd, up, side);

	const float half = _min(b.spread * 0.5f, PI);
	const float cos_half = _cos(half);
	const float life_min = _max(0.2f, _min(ps_lewd_debris_life_min, ps_lewd_debris_life_max));
	const float life_max = _max(life_min, ps_lewd_debris_life_max);
	const float scatter = b.size_max * 1.5f + 0.05f;

	m_chunks.reserve(m_chunks.size() + count);
	for (u32 k = 0; k < count; ++k)
	{
		SLewdDebrisChunk c;
		ZeroMemory(&c, sizeof(c));

		// direction uniform on the spherical cap around fwd
		const float ct = 1.f - g_rnd.f01() * (1.f - cos_half);
		const float st = _sqrt(_max(0.f, 1.f - ct * ct));
		const float ph = g_rnd.f(0.f, PI_MUL_2);
		Fvector d;
		d.set(fwd).mul(ct).mad(side, st * _cos(ph)).mad(up, st * _sin(ph));

		// spawn spread around the point; the offset also pushes radially (debris leaves the whole crater)
		Fvector off;
		g_rnd.dir(off);
		c.pos.mad(b.pos, off, scatter * g_rnd.f01());

		const float spd = b.speed * g_rnd.f(0.35f, 1.f);
		c.vel.set(d).mul(spd).mad(off, b.speed * g_rnd.f(0.05f, 0.25f));

		// small chunks dominate, a few big slabs (reference stills: a dense cloud of fist-sized bits with
		// the odd 0.3+ m block, so the distribution is u^3 over a wide min..max range)
		const float u = g_rnd.f01();
		c.size = b.size_min + (b.size_max - b.size_min) * u * u * u;

		c.q[0] = g_rnd.f(-1.f, 1.f);
		c.q[1] = g_rnd.f(-1.f, 1.f);
		c.q[2] = g_rnd.f(-1.f, 1.f);
		c.q[3] = g_rnd.f(-1.f, 1.f);
		quat_normalize(c.q);

		Fvector ax;
		g_rnd.dir(ax);
		const float spin = g_rnd.f(4.f, 22.f) * mat.density_spin * clampr(0.1f / c.size, 0.3f, 2.5f);
		c.avel.set(ax).mul(spin);

		c.life = g_rnd.f(life_min, life_max);
		c.seed = g_rnd.next();
		c.material = b.material;
		m_chunks.push_back(c);
	}
}

// nearest static (level CDB) hit, passable materials (bushes, grass) are skipped by re-casting past them
bool CLewdDebris::ray_static(const Fvector& start, const Fvector& dir, float range, float& dist, Fvector& normal)
{
	CObjectSpace& space = g_pGameLevel->ObjectSpace;
	CDB::TRI* tris = space.GetStaticTris();
	Fvector* verts = space.GetStaticVerts();
	if (!tris || !verts)
		return false;

	Fvector s = start;
	float travelled = 0.f;
	for (int tries = 0; tries < 3; ++tries)
	{
		collide::rq_result R;
		R.O = nullptr;
		R.range = range - travelled;
		R.element = -1;
		if (R.range <= 0.f)
			return false;
		if (!space.RayPick(s, dir, R.range, collide::rqtStatic, R, nullptr) || R.O || R.element < 0)
			return false;

		const CDB::TRI& T = tris[R.element];
		SGameMtl* mtl = GMLib.GetMaterialByIdx((u16)T.material);
		if (mtl && mtl->Flags.test(SGameMtl::flPassable))
		{
			const float adv = R.range + 0.01f;
			s.mad(dir, adv);
			travelled += adv;
			continue;
		}

		Fvector e1, e2;
		e1.sub(verts[T.verts[1]], verts[T.verts[0]]);
		e2.sub(verts[T.verts[2]], verts[T.verts[0]]);
		normal.crossproduct(e1, e2);
		if (normal.square_magnitude() < 1e-12f)
			normal.set(0.f, 1.f, 0.f);
		else
			normal.normalize();
		if (normal.dotproduct(dir) > 0.f)
			normal.invert();
		dist = travelled + R.range;
		return true;
	}
	return false;
}

// one substep: gravity, drag, move, spin, support plane contact (bounce + friction + settle torque)
void CLewdDebris::step(SLewdDebrisChunk& c, float h, const SLewdDebrisMaterial& m)
{
	c.vel.y -= k_gravity * h;
	const float sp = c.vel.magnitude();
	const float drag = 0.08f + (0.004f / _max(c.size, 0.01f)) * sp; // linear + quadratic air drag
	c.vel.mul(1.f / (1.f + drag * h));
	c.pos.mad(c.vel, h);

	// orientation: q += 0.5 * (0, w) * q * h
	{
		const float wq[4] = { c.avel.x, c.avel.y, c.avel.z, 0.f };
		float dq[4];
		quat_mul(wq, c.q, dq);
		for (int i = 0; i < 4; ++i)
			c.q[i] += 0.5f * h * dq[i];
		quat_normalize(c.q);
	}
	c.avel.mul(1.f / (1.f + 0.3f * h));
	const float w2 = c.avel.square_magnitude();
	if (w2 > 60.f * 60.f) // impact tumble on tiny chunks: cap at 60 rad/s
		c.avel.mul(60.f / _sqrt(w2));

	c.flags &= u8(~SLewdDebrisChunk::ECF_CONTACT);
	if (!(c.flags & SLewdDebrisChunk::ECF_PLANE))
		return;

	// exact support extent of the (un-jittered) box along the plane normal
	Fvector ax, ay, az;
	quat_axes(c.q, ax, ay, az);
	const Fvector& n = c.plane_n;
	const float hs = 0.5f * c.size;
	const float dx = _abs(ax.dotproduct(n)), dy = _abs(ay.dotproduct(n)), dz = _abs(az.dotproduct(n));
	const float ext = hs * (dx * m.aspect.x + dy * m.aspect.y + dz * m.aspect.z);
	const float dist = n.dotproduct(c.pos) + c.plane_d - ext;
	if (dist >= 0.f)
		return;

	c.pos.mad(n, -dist);
	c.flags |= SLewdDebrisChunk::ECF_CONTACT;
	const float vn = c.vel.dotproduct(n);
	if (vn < 0.f)
	{
		// normal: bounce, small impacts just stop (no endless micro bouncing)
		const float bounce = (-vn > 0.6f) ? m.restitution : 0.f;
		c.vel.mad(n, -vn * (1.f + bounce));
		// tangential: Coulomb-like loss proportional to the impact, then a little rolling loss
		Fvector vt;
		vt.mad(c.vel, n, -c.vel.dotproduct(n));
		const float vtl = vt.magnitude();
		if (vtl > 1e-5f)
		{
			const float loss = _min(vtl, m.friction * (-vn) * 1.5f);
			c.vel.mad(vt, -loss / vtl);
		}
		// impact spin: tumble around the axis perpendicular to the slide
		Fvector roll;
		roll.crossproduct(n, vt);
		c.avel.lerp(c.avel, roll.mul(1.f / _max(ext, 0.01f)), 0.35f);
	}
	// resting contact: rolling resistance and strong spin damping
	Fvector vt;
	vt.mad(c.vel, n, -c.vel.dotproduct(n));
	c.vel.mad(vt, -_min(1.f, (1.f + 3.f * m.friction) * h));
	c.avel.mul(_max(0.f, 1.f - 6.f * h));

	// settle: turn the body axis closest to the normal onto it, so resting chunks lie on a face
	if (vt.square_magnitude() < 1.f)
	{
		const Fvector* best = &ax;
		float bd = ax.dotproduct(n);
		if (_abs(ay.dotproduct(n)) > _abs(bd)) { best = &ay; bd = ay.dotproduct(n); }
		if (_abs(az.dotproduct(n)) > _abs(bd)) { best = &az; bd = az.dotproduct(n); }
		Fvector a = *best;
		if (bd < 0.f) a.invert();
		Fvector t;
		t.crossproduct(a, n); // axis that turns a toward n, |t| = sin(angle)
		const float s = t.magnitude();
		if (s > 1e-4f)
		{
			// kinematic, no spring: turn a part of the remaining angle each substep (no oscillation)
			const float ang = _min(PI_DIV_2, (float)asin(_min(s, 1.f))) * _min(1.f, 8.f * h);
			t.mul(1.f / s);
			const float sh = _sin(0.5f * ang);
			const float dq[4] = { t.x * sh, t.y * sh, t.z * sh, _cos(0.5f * ang) };
			float nq[4];
			quat_mul(dq, c.q, nq);
			c.q[0] = nq[0]; c.q[1] = nq[1]; c.q[2] = nq[2]; c.q[3] = nq[3];
			quat_normalize(c.q);
		}
	}
}

void CLewdDebris::Update(float dt)
{
	++m_frame;

	// spawn queued bursts
	if (!m_pending.empty())
	{
		xr_vector<SBurst> todo;
		AcquireSRWLockExclusive(&m_lock);
		todo.swap(m_pending);
		ReleaseSRWLockExclusive(&m_lock);
		load_settings();
		if (g_pGameLevel)
			for (const SBurst& b : todo)
				spawn(b);
	}

	// the pose drawn last frame, for the motion vectors. Before the early out: a paused or sleeping chunk has no
	// motion. A new chunk starts from its spawn pose, so its first frame already has the right motion.
	for (SLewdDebrisChunk& c : m_chunks)
	{
		c.prev_pos.set(c.pos);
		CopyMemory(c.prev_q, c.q, sizeof(c.q));
	}

	if (m_chunks.empty() || !g_pGameLevel || !_valid(dt) || dt <= 0.f)
		return;

	const float dt_c = _min(dt, k_substep * k_max_substeps);
	const u32 n_sub = clampr((u32)iCeil(dt_c / k_substep - 0.01f), 1u, k_max_substeps);
	const float h = dt_c / float(n_sub);
	const u32 interval = (u32)clampr(ps_lewd_debris_ray_interval, 1, 30);
	s32 budget = _max(ps_lewd_debris_ray_budget, 0); // periodic down rays + forward rays
	s32 urgent = budget * 2 + 64;                    // down rays of chunks without a support plane
	const float floor_y = g_pGameLevel->ObjectSpace.GetBoundingVolume().min.y - 20.f;
	const Fvector down = { 0.f, -1.f, 0.f };

	for (u32 i = 0; i < m_chunks.size();)
	{
		SLewdDebrisChunk& c = m_chunks[i];
		c.age += dt;
		if (c.age >= c.life || c.pos.y < floor_y || !_valid(c.pos) || !_valid(c.vel) || !_valid(c.avel) ||
			!_valid(c.q[0] + c.q[1] + c.q[2] + c.q[3]) || !_valid(c.size))
		{
			c = m_chunks.back(); // swap-remove; order does not matter
			m_chunks.pop_back();
			continue;
		}
		if (c.flags & SLewdDebrisChunk::ECF_SLEEP)
		{
			++i;
			continue;
		}

		const SLewdDebrisMaterial& m = m_materials[c.material < m_material_count ? c.material : 0];
		const float r = 0.5f * c.size * _max(m.aspect.x, _max(m.aspect.y, m.aspect.z));

		// support plane: down ray every `interval` frames (staggered). Chunks without a plane (new, or over an
		// edge) ray every frame from their own, larger allowance, so a full budget never lets them fall
		// through the ground.
		const bool no_plane = !(c.flags & SLewdDebrisChunk::ECF_PLANE);
		if (no_plane ? (urgent > 0) : (budget > 0 && ((i + m_frame) % interval) == 0))
		{
			if (no_plane) --urgent;
			else --budget;
			const float lift = r + 0.05f;
			Fvector s;
			s.set(c.pos.x, c.pos.y + lift, c.pos.z);
			const float range = lift + 2.f + _abs(c.vel.y) * dt * float(interval) * 2.f;
			float d;
			Fvector nrm;
			if (ray_static(s, down, range, d, nrm))
			{
				Fvector p;
				p.mad(s, down, d);
				c.plane_n.set(nrm);
				c.plane_d = -nrm.dotproduct(p);
				c.flags |= SLewdDebrisChunk::ECF_PLANE;
			}
			else
				c.flags &= u8(~SLewdDebrisChunk::ECF_PLANE); // over an edge / nothing below: free fall
		}

		// fast chunks: forward ray against walls for the distance of this frame
		const float sp = c.vel.magnitude();
		if (budget > 0 && sp * dt > r * 0.5f && sp > 1e-3f)
		{
			--budget;
			Fvector vd;
			vd.set(c.vel).mul(1.f / sp);
			float d;
			Fvector nrm;
			if (ray_static(c.pos, vd, sp * dt + r, d, nrm))
			{
				c.pos.mad(vd, _max(0.f, d - r));
				const float vn = c.vel.dotproduct(nrm);
				if (vn < 0.f)
				{
					c.vel.mad(nrm, -vn * (1.f + m.restitution));
					c.vel.mul(1.f - 0.5f * m.friction);
					c.avel.mul(0.6f);
				}
				if (nrm.y > 0.6f) // landed on a floor: take it as the support plane
				{
					Fvector p;
					p.mad(c.pos, vd, r);
					c.plane_n.set(nrm);
					c.plane_d = -nrm.dotproduct(p);
					c.flags |= SLewdDebrisChunk::ECF_PLANE;
				}
			}
		}

		for (u32 s = 0; s < n_sub; ++s)
			step(c, h, m);

		// sleep after ~1/3 s of slow ground contact
		if ((c.flags & SLewdDebrisChunk::ECF_CONTACT) && c.vel.square_magnitude() < 0.06f &&
			c.avel.square_magnitude() < 4.f)
		{
			c.quiet = u8(_min(255u, u32(c.quiet) + n_sub));
			if (c.quiet >= 20)
			{
				c.flags |= SLewdDebrisChunk::ECF_SLEEP;
				c.vel.set(0.f, 0.f, 0.f);
				c.avel.set(0.f, 0.f, 0.f);
			}
		}
		else
			c.quiet = 0;
		++i;
	}
}
