#include "StdAfx.h"
#include "PHDynamicData.h"
#include "Physics.h"
#include "tri-colliderknoopc/dTriList.h"
#include "PHContactBodyEffector.h"
#include "../xrEngine/gamemtllib.h"
//#include "gameobject.h"
//#include "PhysicsShellHolder.h"
#include "PHCollideValidator.h"
#ifdef DEBUG
#include "debug_output.h"
#endif
///////////////////////////////////////////////////////////////
#pragma warning(disable:4995)
#pragma warning(disable:4267)
#include "../3rd party/ode/ode/src/collision_kernel.h"
#include "../3rd party/ode/ode/src/joint.h"
#include "../3rd party/ode/ode/src/objects.h"
#pragma warning(default:4267)
#pragma warning(default:4995)

extern CPHWorld* ph_world;
///////////////////////////////////////////////////////////////////

#include "ExtendedGeom.h"
#include "iPhysicsShellHolder.h" // LEWD oneway_contacts: geom owner -> shell
#include "phworld.h"             // LEWD t72 steep grass: static verts
#include "../xrcdb/xr_area.h"
//union dInfBytes dInfinityValue = {{0,0,0x80,0x7f}};
//PhysicsStepTimeCallback		*physics_step_time_callback				= 0;

const float default_w_limit = 9.8174770f; //(M_PI/16.f/(fixed_step=0.02f));
const float default_l_limit = 150.f; //(3.f/fixed_step=0.02f);
const float default_l_scale = 1.01f;
const float default_w_scale = 1.01f;
const float default_k_l = 0.0002f; //square resistance !!
const float default_k_w = 0.05f;


extern const u16 max_joint_allowed_for_exeact_integration = 30;
// budget for islands that FORCE exact integration (script opt-in); ceiling keeps a force-flagged
// island merged into a large pile from stepping the O(n^3) solver
extern const u16 max_joint_allowed_for_forced_exact_integration = 96;

//base	params
const float base_fixed_step = 0.02f;
const float base_erp = 0.54545456f;
const float base_cfm = 1.1363636e-006f;
//base params
float fixed_step = 0.01f;
float world_cfm = CFM(SPRING_S(base_cfm,base_erp,base_fixed_step), DAMPING(base_cfm,base_erp));
float world_erp = ERP(SPRING_S(base_cfm,base_erp,base_fixed_step), DAMPING(base_cfm,base_erp));
float world_spring = 1.0f * SPRING(world_cfm, world_erp);
float world_damping = 1.0f * DAMPING(world_cfm, world_erp);


const float default_world_gravity = 2 * 9.81f;


/////////////////////////////////////////////////////

int phIterations = 18;
float phTimefactor = 1.f;
//float		phBreakCommonFactor										= 0.01f;
//float		phRigidBreakWeaponFactor								= 1.f;
Fbox phBoundaries = {1000.f, 1000.f, -1000.f, -1000.f};
//float		ph_tri_query_ex_aabb_rate								= 1.3f;
//int			ph_tri_clear_disable_count								= 10;
dWorldID phWorld;

/////////////////////////////////////
dJointGroupID ContactGroup;
CBlockAllocator<dJointFeedback, 128> ContactFeedBacks;
CBlockAllocator<CPHContactBodyEffector, 128> ContactEffectors;

///////////////////////////////////////////////////////////
class SApplyBodyEffectorPred
{
public:
	SApplyBodyEffectorPred()
	{
	}

	void operator ()(CPHContactBodyEffector* pointer) const
	{
		pointer->Apply();
	}
};

/////////////////////////////////////////////////////////////////////////////
IC void add_contact_body_effector(dBodyID body, const dContact& c, SGameMtl* material)
{
	CPHContactBodyEffector* effector = (CPHContactBodyEffector*)dBodyGetData(body);
	if (effector)
		effector->Merge(c, material);
	else
	{
		effector = ContactEffectors.add();
		effector->Init(body, c, material);
		dBodySetData(body, (void*)effector);
	}
}


// LEWD oneway_contacts -----------------------------------------------------------------------------------------
// A contact between a geom of a oneway_pusher shell (vehicle hull) and a geom of a oneway_pushed shell (house
// pieces) never acts on the pusher:
//  - free pushed body: one-body contact joint on the piece, driven at the hull's point velocity (see below);
//  - fixed pushed body (FixBody: huge mass = a wall) or no body: no joint at all; the shell is queued and released
//    right after this physics step (lewd_oneway_process_releases, called from CPHWorld::Step), with at least the
//    hull's normal speed. Object callbacks (B2 car contact callback) have already run on the original contact.
static SLewdOnewayStats g_lewd_oneway_stats = {};

XRPHYSICS_API void lewd_oneway_stats_get(SLewdOnewayStats& out) { out = g_lewd_oneway_stats; }
static u32 g_lewd_hull_release_blocked = 0; // LEWD hull release mass (below)
XRPHYSICS_API void lewd_oneway_stats_reset()
{
	ZeroMemory(&g_lewd_oneway_stats, sizeof(g_lewd_oneway_stats));
	g_lewd_hull_release_blocked = 0;
}

struct SLewdOnewayRelease
{
	CPHObject* obj; // the pushed shell (only CPHShell can be flagged oneway_pushed)
	dBodyID body; // the touched fixed body (compared only, never dereferenced unless still an element's body)
	Fvector n; // hull -> piece
	float vn; // hull point speed along n (largest of this step's contacts with that body)
};
static xr_vector<SLewdOnewayRelease> g_lewd_oneway_releases;

static void lewd_oneway_queue_release(CPHObject* obj, dBodyID body, const Fvector& n, float vn)
{
	for (SLewdOnewayRelease& r : g_lewd_oneway_releases)
	{
		if (r.obj == obj && r.body == body)
		{
			if (vn > r.vn)
			{
				r.vn = vn;
				r.n.set(n);
			}
			return;
		}
	}
	SLewdOnewayRelease r;
	r.obj = obj;
	r.body = body;
	r.n.set(n);
	r.vn = vn;
	g_lewd_oneway_releases.push_back(r);
}

// physics thread, end of CPHWorld::Step (after the islands stepped and the contact group was emptied)
void lewd_oneway_process_releases()
{
	if (g_lewd_oneway_releases.empty())
		return;
	for (const SLewdOnewayRelease& r : g_lewd_oneway_releases)
	{
		if (r.obj->lewd_release_fixed_push(r.body, r.n, r.vn) > 0)
			++g_lewd_oneway_stats.fixed_releases;
	}
	g_lewd_oneway_releases.clear();
}

// a shell going away (CPHShell::Deactivate / destructor) must not stay queued
void lewd_oneway_forget(CPHObject* obj)
{
	for (u32 i = 0; i < g_lewd_oneway_releases.size();)
	{
		if (g_lewd_oneway_releases[i].obj == obj)
			g_lewd_oneway_releases.erase(g_lewd_oneway_releases.begin() + i);
		else
			++i;
	}
}

struct SLewdOnewayPair
{
	dBodyID pusher_body; // may be 0 (then the hull counts as not moving)
	dBodyID pushed_body; // may be 0 (bodyless pushed geom: skipped, nothing to release)
	CPHObject* pushed_obj;
	CPHObject* pusher_obj;
	bool pushed_is_g1;
};

// LEWD hull release mass (AW 2026-12-31): a FIXED pushed piece is released only by a pusher hull of at least this
// total shell mass (kg). A lighter hull meets it as a normal wall (plain two-body contact, the hull is stopped), so
// light vehicles neither tear walls loose nor drive through them. Free (loose) pieces stay one-way for every hull.
// Console lewd_hull_release_min_mass, 0 = every hull releases (old behaviour). A hull whose mass is unknown (0) counts
// as heavy. Each pusher's mass is logged once with the verdict.
XRPHYSICS_API float g_lewd_hull_release_min_mass = 20000.f;
XRPHYSICS_API u32 lewd_hull_release_blocked() { return g_lewd_hull_release_blocked; }
static xr_vector<CPHObject*> g_lewd_hull_mass_logged;
static IC bool lewd_hull_releases(CPHObject* pusher)
{
	if (g_lewd_hull_release_min_mass <= 0.f || !pusher)
		return true;
	const float m = pusher->lewd_total_mass();
	const bool heavy = !(m > 0.f) || m >= g_lewd_hull_release_min_mass;
	if (std::find(g_lewd_hull_mass_logged.begin(), g_lewd_hull_mass_logged.end(), pusher) == g_lewd_hull_mass_logged.end())
	{
		if (g_lewd_hull_mass_logged.size() > 256)
			g_lewd_hull_mass_logged.clear();
		g_lewd_hull_mass_logged.push_back(pusher);
		Msg("[LEWD oneway] pusher hull mass %.0f kg: %s fixed pieces (limit %.0f kg)", m,
			heavy ? "releases" : "stopped by", g_lewd_hull_release_min_mass);
	}
	return heavy;
}

int g_lewd_oneway_site = 0;

// LEWD t72 hull_pass_mtls (owner 2026-12-02, AW t71 clip: the tank stuck at the first bush): a oneway_pusher shell
// (heavy vehicle hull) gets no contact with static level triangles whose game material is in this list (bushes /
// foliage collision). Default materials\bush + materials\bush_sux (by name); Lua lewd_set_hull_pass_materials replaces the list;
// console lewd_hull_ignore_mtl 0/1. Trunks (tree_trunk) and terrain (grass, earth) are refused: the terrain of
// Army Warehouses is materials\grass, a hull ignoring it would fall through the ground.
XRPHYSICS_API int g_lewd_hull_pass_mtl = 1;
static xr_vector<u16> g_lewd_hull_pass_idx;
static u32 g_lewd_hull_pass_skips = 0;
static bool g_lewd_hull_pass_init = false;
XRPHYSICS_API u32 lewd_hull_pass_set(LPCSTR list)
{
	g_lewd_hull_pass_init = true;
	g_lewd_hull_pass_idx.clear();
	if (!list || !*list)
		return 0;
	string4096 buf;
	xr_strcpy(buf, list);
	for (char* tok = strtok(buf, ",; "); tok; tok = strtok(0, ",; "))
	{
		if (strstr(tok, "tree_trunk") || !xr_strcmp(tok, "materials\\grass") || !xr_strcmp(tok, "materials\\earth"))
		{
			Msg("! lewd_set_hull_pass_materials: [%s] refused (trunks / terrain must stay solid)", tok);
			continue;
		}
		GameMtlIt it = GMLibrary().GetMaterialIt(tok);
		if (it == GMLibrary().LastMaterial())
		{
			Msg("! lewd_set_hull_pass_materials: unknown material [%s]", tok);
			continue;
		}
		g_lewd_hull_pass_idx.push_back((u16)(it - GMLibrary().FirstMaterial()));
	}
	return g_lewd_hull_pass_idx.size();
}
XRPHYSICS_API u32 lewd_hull_pass_skips() { return g_lewd_hull_pass_skips; }

// LEWD t72 steep grass (LL 2026-12-02: GAMMA has no hedge material; Army Warehouses hedges share materials\grass with
// the terrain): a oneway pusher hull passes a materials\grass triangle only when it is steep (|normal.y| < 0.3), short
// (vertical extent < 2.5 m: no cliffs) and the hull geom's lowest point is above the triangle's lowest vertex. Ground
// under the hull (normal.y >= 0.7) never qualifies. Console lewd_hull_pass_steep_grass (A/B), counted in the skips.
XRPHYSICS_API int g_lewd_hull_pass_steep_grass = 1;
static u16 g_lewd_grass_idx = GAMEMTL_NONE_IDX;
static bool g_lewd_grass_init = false;
void lewd_tri_meta(dSurfaceParameters* s, const CDB::TRI* T)
{
	s->mu2 = 0.f;
	if (!g_lewd_hull_pass_steep_grass || !g_lewd_hull_pass_mtl || !T)
		return;
	if (!g_lewd_grass_init)
	{
		g_lewd_grass_init = true;
		GameMtlIt it = GMLibrary().GetMaterialIt("materials\\grass");
		if (it != GMLibrary().LastMaterial())
			g_lewd_grass_idx = (u16)(it - GMLibrary().FirstMaterial());
	}
	if (g_lewd_grass_idx == GAMEMTL_NONE_IDX || T->material != g_lewd_grass_idx)
		return;
	const Fvector* V = inl_ph_world().ObjectSpace().GetStaticVerts();
	if (!V)
		return;
	const Fvector& a = V[T->verts[0]];
	const Fvector& b = V[T->verts[1]];
	const Fvector& c = V[T->verts[2]];
	Fvector e1, e2, n;
	e1.sub(b, a);
	e2.sub(c, a);
	n.crossproduct(e1, e2);
	const float len = n.magnitude();
	if (len < EPS_S)
		return;
	const float ny = _abs(n.y / len);
	const float lo = _min(a.y, _min(b.y, c.y));
	const float hi = _max(a.y, _max(b.y, c.y));
	if (ny < 0.3f && hi - lo < 2.5f)
	{
		s->mu2 = 1.f;
		s->slip1 = lo;
	}
}
static IC CPHObject* lewd_oneway_flag_object(dxGeomUserData* ud); // defined below (t75 build: used before its definition)
static IC bool lewd_hull_pass_steep(dxGeomUserData* ud, dGeomID g, const dSurfaceParameters& s)
{
	if (!g_lewd_hull_pass_steep_grass || !g_lewd_hull_pass_mtl || s.mu2 != 1.f)
		return false;
	CPHObject* o = lewd_oneway_flag_object(ud);
	if (!o || !o->lewd_oneway_pusher)
		return false;
	dReal aabb[6];
	dGeomGetAABB(g, aabb);
	if (!(aabb[2] > s.slip1)) // the hull geom's lowest point must be above the triangle's lowest vertex
		return false;
	++g_lewd_hull_pass_skips;
	return true;
}

// geom -> owner shell -> the CPHObject carrying the LEWD flags. usr_data->ph_object is NULL for the geoms of
// ordinary shells (only CPHShell::AddTracedGeom sets it), so the owner object's shell comes first; ph_object is
// the fallback. Wheels are elements of the car shell, so they resolve to the hull shell too.
static IC CPHObject* lewd_oneway_flag_object(dxGeomUserData* ud)
{
	if (!ud)
		return 0;
	if (ud->ph_ref_object)
	{
		CPhysicsShell* sh = ud->ph_ref_object->ObjectPPhysicsShell();
		if (sh)
			return sh->lewd_ph_object();
	}
	return ud->ph_object;
}

// static triangle of material tri_mtl vs the geom of ud: true = no contact (ud's shell is a oneway pusher, material listed)
static IC bool lewd_hull_pass(dxGeomUserData* ud, u16 tri_mtl)
{
	if (!g_lewd_hull_pass_mtl)
		return false;
	if (!g_lewd_hull_pass_init) // default list, resolved by name at the first contact (materials loaded by then)
		lewd_hull_pass_set("materials\\bush,materials\\bush_sux");
	if (g_lewd_hull_pass_idx.empty())
		return false;
	if (std::find(g_lewd_hull_pass_idx.begin(), g_lewd_hull_pass_idx.end(), tri_mtl) == g_lewd_hull_pass_idx.end())
		return false;
	CPHObject* o = lewd_oneway_flag_object(ud);
	if (!o || !o->lewd_oneway_pusher)
		return false;
	++g_lewd_hull_pass_skips;
	return true;
}

static void lewd_oneway_count_site()
{
	static bool s_logged[3] = {false, false, false};
	static const char* s_names[3] = {"CollideIntoGroup (other caller)", "CollideIntoGroup via CPHObject::CollideDynamics",
	                                 "CollideIntoGroup via CPHObject::Collide ray motions"};
	const int site = (g_lewd_oneway_site == 1 || g_lewd_oneway_site == 2) ? g_lewd_oneway_site : 0;
	if (site == 1) ++g_lewd_oneway_stats.site_dynamic;
	else if (site == 2) ++g_lewd_oneway_stats.site_raymotion;
	else ++g_lewd_oneway_stats.site_other;
	if (!s_logged[site])
	{
		s_logged[site] = true;
		Msg("LEWD oneway: first pusher/pushed contact via %s", s_names[site]);
	}
}

// the ONE one-way decision for an object-object contact (every shell-vs-shell contact joint is made in
// CollideIntoGroup; the other dJointCreateContact sites are characters, camera, activation and static geometry)
static IC bool lewd_oneway_pair(dxGeomUserData* ud1, dxGeomUserData* ud2, dGeomID g1, dGeomID g2, SLewdOnewayPair& p)
{
	CPHObject* o1 = lewd_oneway_flag_object(ud1);
	CPHObject* o2 = lewd_oneway_flag_object(ud2);
	if (!o1 || !o2 || o1 == o2)
		return false;
	if (o1->lewd_oneway_pusher && o2->lewd_oneway_pushed)
	{
		p.pusher_body = dGeomGetBody(g1);
		p.pushed_body = dGeomGetBody(g2);
		p.pushed_obj = o2;
		p.pusher_obj = o1;
		p.pushed_is_g1 = false;
	}
	else if (o2->lewd_oneway_pusher && o1->lewd_oneway_pushed)
	{
		p.pusher_body = dGeomGetBody(g2);
		p.pushed_body = dGeomGetBody(g1);
		p.pushed_obj = o1;
		p.pusher_obj = o2;
		p.pushed_is_g1 = true;
	}
	else
		return false;
	lewd_oneway_count_site();
	return true;
}

// ODE pushes body1 along +normal, so n (hull -> piece) is the contact normal when the piece is g1, else negated.
// v = the hull's velocity at the contact point (0 without a hull body).
static void lewd_oneway_hull_motion(const dContact& c, const SLewdOnewayPair& p, dVector3 n, dVector3 v)
{
	const dReal s = p.pushed_is_g1 ? dReal(1) : dReal(-1);
	n[0] = s * c.geom.normal[0];
	n[1] = s * c.geom.normal[1];
	n[2] = s * c.geom.normal[2];
	n[3] = 0;
	if (p.pusher_body)
		dBodyGetPointVel(p.pusher_body, c.geom.pos[0], c.geom.pos[1], c.geom.pos[2], v);
	else
		v[0] = v[1] = v[2] = 0;
	v[3] = 0;
}

// Turns c into a one-body contact for the free pushed body: the piece becomes g1 and the normal points from the
// hull into the piece. The hull's point velocity is the surface motion: normal part -> motionN (the piece must
// separate at least at the hull's approach speed, plus the usual depth correction), tangential part ->
// fdir1/motion1 (motion2 = 0), so friction drags the piece along with the hull surface.
static void lewd_oneway_contact(dContact& c, const SLewdOnewayPair& p)
{
	dVector3 n, v;
	lewd_oneway_hull_motion(c, p, n, v);
	dContactGeom& cg = c.geom;
	cg.normal[0] = n[0];
	cg.normal[1] = n[1];
	cg.normal[2] = n[2];
	if (!p.pushed_is_g1)
	{
		const dGeomID t = cg.g1;
		cg.g1 = cg.g2;
		cg.g2 = t;
	}
	const dReal vn = dDOT(v, n);
	dVector3 vt;
	vt[0] = v[0] - vn * n[0];
	vt[1] = v[1] - vn * n[1];
	vt[2] = v[2] - vn * n[2];
	vt[3] = 0;
	const dReal vt_len = dSqrt(dDOT(vt, vt));
	if (vt_len > 1e-3f)
	{
		c.fdir1[0] = vt[0] / vt_len;
		c.fdir1[1] = vt[1] / vt_len;
		c.fdir1[2] = vt[2] / vt_len;
		c.surface.motion1 = vt_len;
	}
	else
	{
		dVector3 t2;
		dPlaneSpace(n, c.fdir1, t2);
		c.surface.motion1 = 0;
	}
	c.fdir1[3] = 0;
	c.surface.motion2 = 0;
	c.surface.motionN = (_valid(vn) ? vn : 0);
	if (!_valid(c.surface.motion1)) c.surface.motion1 = 0;
	// bounce would measure the piece's approach against a static world, which is wrong for a moving hull
	c.surface.mode &= ~dContactBounce;
	c.surface.mode |= dContactFDir1 | dContactMotion1 | dContactMotion2 | dContactMotionN;
}

IC static int CollideIntoGroup(dGeomID o1, dGeomID o2, dJointGroupID jointGroup, CPHIsland* world,
                               const int& MAX_CONTACTS)
{
	const int RS = 800 + 10;
	const int N = RS;

	static dContact contacts[RS];
	int collided_contacts = 0;
	// get the contacts up to a maximum of N contacts
	int n;

	VERIFY(o1);
	VERIFY(o2);
	VERIFY(&contacts[0].geom);
	n = dCollide(o1, o2, N, &contacts[0].geom, sizeof(dContact));

	if (n > N - 1)
		n = N - 1;
	int i;


	for (i = 0; i < n; ++i)
	{
		dContact& c = contacts[i];
		dContactGeom& cgeom = c.geom;
		dSurfaceParameters& surface = c.surface;
		dGeomID g1 = cgeom.g1;
		dGeomID g2 = cgeom.g2;
		bool pushing_neg = false;
		bool do_collide = true;
		dxGeomUserData* usr_data_1 = NULL;
		dxGeomUserData* usr_data_2 = NULL;
		u16 material_idx_1 = 0;
		u16 material_idx_2 = 0;

		surface.mu = 1.f; // 5000.f;
		surface.soft_erp = 1.f; //ERP(world_spring,world_damping);
		surface.soft_cfm = 1.f; //CFM(world_spring,world_damping);
		surface.bounce = 0.01f; //0.1f;
		surface.bounce_vel = 1.5f; //0.005f;
		usr_data_1 = retrieveGeomUserData(g1);
		usr_data_2 = retrieveGeomUserData(g2);
		///////////////////////////////////////////////////////////////////////////////////////////////////
		if (usr_data_2) material_idx_2 = usr_data_2->material;
		if (usr_data_1) material_idx_1 = usr_data_1->material;
		bool is_tri_1 = dTriListClass == dGeomGetClass(g1);
		bool is_tri_2 = dTriListClass == dGeomGetClass(g2);
		if (!is_tri_2 && !is_tri_1) surface.mode = 0;
		if (is_tri_1) material_idx_1 = (u16)surface.mode;
		if (is_tri_2) material_idx_2 = (u16)surface.mode;
		SGameMtl* material_1 = GMLibrary().GetMaterialByIdx(material_idx_1);
		SGameMtl* material_2 = GMLibrary().GetMaterialByIdx(material_idx_2);
		////////////////params can be changed in callbacks//////////////////////////////////////////////////////////////////////////
		surface.mode = dContactApprox1 | dContactSoftERP | dContactSoftCFM;
		float spring = material_2->fPHSpring * material_1->fPHSpring * world_spring;
		float damping = material_2->fPHDamping * material_1->fPHDamping * world_damping;
		surface.soft_erp = ERP(spring, damping);
		surface.soft_cfm = CFM(spring, damping);
		surface.mu = material_2->fPHFriction * material_1->fPHFriction;
		/////////////////////////////////////////////////////////////////////////////////////////////////


		Flags32& flags_1 = material_1->Flags;
		Flags32& flags_2 = material_2->Flags;

		if (is_tri_1)
		{
#pragma warning(push)
#pragma warning(disable:4245)
			if (material_1->Flags.test(SGameMtl::flSlowDown) && !(!usr_data_2 || usr_data_2->pushing_neg || usr_data_2->
				pushing_b_neg))
#pragma warning(pop)
			{
				dBodyID body = dGeomGetBody(g2);
				R_ASSERT2(body, "static - static collision !!!");
				if (material_1->Flags.test(SGameMtl::flLiquid))
				{
					add_contact_body_effector(body, c, material_1);
				}
				else
				{
					if (!usr_data_2 || !usr_data_2->ph_object || !usr_data_2->ph_object->IsRayMotion())
					{
						add_contact_body_effector(body, c, material_1);
					}
				}
			}
			if (material_1->Flags.test(SGameMtl::flPassable))
				do_collide = false;
			else if (lewd_hull_pass(usr_data_2, material_idx_1) || lewd_hull_pass_steep(usr_data_2, g2, surface))
				do_collide = false;
			//	if(material_2->Flags.is(SGameMtl::flClimable)) 
			//		do_collide=false;
		}
		if (is_tri_2)
		{
#pragma warning(push)
#pragma warning(disable:4245)
			if (material_2->Flags.test(SGameMtl::flSlowDown) && !(!usr_data_1 || usr_data_1->pushing_neg || usr_data_1->
				pushing_b_neg))
#pragma warning(pop)
			{
				dBodyID body = dGeomGetBody(g1);
				R_ASSERT2(body, "static - static collision !!!");
				if (material_2->Flags.test(SGameMtl::flLiquid))
				{
					add_contact_body_effector(body, c, material_2);
				}
				else
				{
					if (!usr_data_1 || !usr_data_1->ph_object || !usr_data_1->ph_object->IsRayMotion())
					{
						add_contact_body_effector(body, c, material_2);
					}
				}
			}
			if (material_2->Flags.test(SGameMtl::flPassable))
				do_collide = false;
			else if (lewd_hull_pass(usr_data_1, material_idx_2) || lewd_hull_pass_steep(usr_data_1, g1, surface))
				do_collide = false;
		}

		if (flags_1.test(SGameMtl::flBounceable) && flags_2.test(SGameMtl::flBounceable))
		{
			surface.mode |= dContactBounce;
			surface.bounce_vel = _max(material_1->fPHBounceStartVelocity, material_2->fPHBounceStartVelocity);
			surface.bounce = _min(material_1->fPHBouncing, material_2->fPHBouncing);
		}
		/////////////////////////////////////////////////////////////////////////////////////////////////
		if (usr_data_2 && usr_data_2->object_callbacks)
		{
			usr_data_2->object_callbacks->Call(do_collide, false, c, material_1, material_2);
		}

		if (usr_data_1 && usr_data_1->object_callbacks)
		{
			usr_data_1->object_callbacks->Call(do_collide, true, c, material_1, material_2);
		}

		if (usr_data_2)
		{
			usr_data_2->pushing_b_neg = usr_data_2->pushing_b_neg && !GMLibrary()
			                                                          .GetMaterialByIdx(usr_data_2->b_neg_tri->material)
			                                                          ->Flags.test(SGameMtl::flPassable);
			usr_data_2->pushing_neg = usr_data_2->pushing_neg && !GMLibrary()
			                                                      .GetMaterialByIdx(usr_data_2->neg_tri->material)->
			                                                      Flags.test(SGameMtl::flPassable);
			pushing_neg = usr_data_2->pushing_b_neg || usr_data_2->pushing_neg;
			if (usr_data_2->ph_object)
			{
				usr_data_2->ph_object->InitContact(&c, do_collide, material_idx_1, material_idx_2);
			}
		}
		///////////////////////////////////////////////////////////////////////////////////////
		if (usr_data_1)
		{
			usr_data_1->pushing_b_neg = usr_data_1->pushing_b_neg && !GMLibrary()
			                                                          .GetMaterialByIdx(usr_data_1->b_neg_tri->material)
			                                                          ->Flags.test(SGameMtl::flPassable);
			usr_data_1->pushing_neg = usr_data_1->pushing_neg && !GMLibrary()
			                                                      .GetMaterialByIdx(usr_data_1->neg_tri->material)->
			                                                      Flags.test(SGameMtl::flPassable);
			pushing_neg = usr_data_1->pushing_b_neg || usr_data_1->pushing_neg;
			if (usr_data_1->ph_object)
			{
				usr_data_1->ph_object->InitContact(&c, do_collide, material_idx_1, material_idx_2);
			}
		}


		if (pushing_neg)
			surface.mu = flt_max;
		if (do_collide && collided_contacts < MAX_CONTACTS)
		{
			// LEWD oneway_contacts: pusher (hull) x pushed (piece) never gets a joint that acts on the hull
			SLewdOnewayPair lewd_ow;
			bool lewd_is_ow = lewd_oneway_pair(usr_data_1, usr_data_2, g1, g2, lewd_ow);
			// light hull x fixed (or bodyless) piece: a normal contact (the wall stops the hull), not one-way.
			// Bodyless counts too: the one-way path skips it with no joint and has nothing to release, so a light
			// hull drove through it (AW 2026-12-31_1546, BTR-82A 17.6 m through standing walls).
			if (lewd_is_ow && (!lewd_ow.pushed_body || lewd_ow.pushed_obj->lewd_body_fixed(lewd_ow.pushed_body)) &&
				!lewd_hull_releases(lewd_ow.pusher_obj))
			{
				lewd_is_ow = false;
				if (0 == g_lewd_hull_release_blocked++)
					Msg("[LEWD oneway] light hull met a fixed piece (%s): normal contact, the wall holds",
						lewd_ow.pushed_body ? "fixed body" : "no body");
			}
			if (lewd_is_ow)
			{
				++g_lewd_oneway_stats.skipped_hull_reactions;
				if (!lewd_ow.pushed_body || lewd_ow.pushed_obj->lewd_body_fixed(lewd_ow.pushed_body))
				{
					// fixed (or bodyless) piece: no joint; release it right after this step
					++g_lewd_oneway_stats.fixed_skipped;
					if (lewd_ow.pushed_body)
					{
						dVector3 n, v;
						lewd_oneway_hull_motion(c, lewd_ow, n, v);
						const float vn = float(dDOT(v, n));
						Fvector fn;
						fn.set(float(n[0]), float(n[1]), float(n[2]));
						lewd_oneway_queue_release(lewd_ow.pushed_obj, lewd_ow.pushed_body, fn, _valid(vn) ? vn : 0.f);
					}
					continue;
				}
				lewd_oneway_contact(c, lewd_ow); // before the joint copies c
				++g_lewd_oneway_stats.oneway_contacts;
			}
			++collided_contacts;
#ifdef DEBUG
			if( debug_output().ph_dbg_draw_mask().test(phDbgDrawContacts) )
				debug_output().DBG_DrawContact(c);
#endif
			dJointID contact_joint = dJointCreateContact(0, jointGroup, &c);
			world->ConnectJoint(contact_joint);
			if (lewd_is_ow)
				dJointAttach(contact_joint, lewd_ow.pushed_body, 0); // the hull side gets no force
			else
				dJointAttach(contact_joint, dGeomGetBody(g1), dGeomGetBody(g2));
		}
	}
	return collided_contacts;
}

void NearCallback(CPHObject* obj1, CPHObject* obj2, dGeomID o1, dGeomID o2)
{
	PROF_EVENT("CollideDynamic", PROF_CAT(Physics));
	CPHIsland* island1 = obj1->DActiveIsland();
	CPHIsland* island2 = obj2->DActiveIsland();
	obj2->near_callback(obj1);
	int MAX_CONTACTS = -1;
	if (!island1->CanMerge(island2, MAX_CONTACTS)) return;
	if (CollideIntoGroup(o1, o2, ContactGroup, island1, MAX_CONTACTS) != 0)
	{
		obj1->MergeIsland(obj2);
		if (!obj2->is_active())obj2->EnableObject(obj1);
	}
}

void CollideStatic(dGeomID o2, CPHObject* obj2)
{
	PROF_EVENT("CollideStatic", PROF_CAT(Physics));
	CPHIsland* island2 = obj2->DActiveIsland();
	CollideIntoGroup(ph_world->GetMeshGeom(), o2, ContactGroup, island2, island2->MaxJoints());
}


//half square time

/*
void BodyCutForce(dBodyID body)
{
dReal linear_limit=l_limit;
//applyed force
const dReal* force=	dBodyGetForce(body);

//body mass
dMass m;
dBodyGetMass(body,&m);

//accceleration correspondent to the force
dVector3 a={force[0]/m.mass,force[1]/m.mass,force[2]/m.mass};

//current velocity
const dReal* start_vel=dBodyGetLinearVel(body);

//velocity adding during one step
dVector3 add_vel={a[0]*fixed_step,a[1]*fixed_step,a[2]*fixed_step};

//result velocity
dVector3 vel={start_vel[0]+add_vel[0],start_vel[1]+add_vel[1],start_vel[2]+add_vel[2]};

//result velocity magnitude
dReal speed=dSqrt(dDOT(vel,vel));

if(speed>linear_limit) //then we need to cut applied force
{
//solve the triangle - cutted velocity - current veocity - add velocity 
//to find cutted adding velocity

//add_vell magnitude
dReal add_speed=dSqrt(dDOT(add_vel,add_vel));

//current velocity magnitude
dReal start_speed=dSqrt(dDOT(start_vel,start_vel));

//cosinus of the angle between vel ang add_vell
dReal cosinus1=dFabs(dDOT(add_vel,start_vel)/start_speed/add_speed);

dReal cosinus1_2=cosinus1*cosinus1;
if(cosinus1_2>1.f)
cosinus1_2=1.f;
dReal cutted_add_speed;
if(cosinus1_2==1.f)
cutted_add_speed=linear_limit-start_speed;
else
{
//sinus 
dReal sinus1_2=1.f-cosinus1_2;


dReal sinus1=dSqrt(sinus1_2);


//sinus of the angle between cutted velocity and adding velociity (sinus theorem)
dReal sinus2=sinus1/linear_limit*start_speed;
dReal sinus2_2=sinus2*sinus2;
if(sinus2_2>1.f)sinus2_2=1.f;

dReal cosinus2_2=1.f-sinus2_2;
dReal cosinus2=dSqrt(cosinus2_2);

//sinus of 180-ang1-ang2
dReal sinus3=sinus1*cosinus2+cosinus1*sinus2;

//cutted adding velocity magnitude (sinus theorem)

cutted_add_speed=linear_limit/sinus1*sinus3;
}
//substitude force

dBodyAddForce(body,
cutted_add_speed/add_speed/fixed_step*m.mass*add_vel[0]-force[0],
cutted_add_speed/add_speed/fixed_step*m.mass*add_vel[1]-force[1],
cutted_add_speed/add_speed/fixed_step*m.mass*add_vel[2]-force[2]	  
);
}

}
*/
//limit for angular accel
void dBodyAngAccelFromTorqu(const dBodyID body, dReal* ang_accel, const dReal* torque)
{
	dMass m;
	dMatrix3 invI;
	dBodyGetMass(body, &m);
	dInvertPDMatrix(m.I, invI, 3);
	dMULTIPLY1_333(ang_accel, invI, torque);
}

void FixBody(dBodyID body, float ext_param, float mass_param)
{
	dMass m;
	dMassSetSphere(&m, 1.f, ext_param);
	dMassAdjust(&m, mass_param);
	dBodySetMass(body, &m);
	dBodySetGravityMode(body, 0);
	dBodySetLinearVel(body, 0, 0, 0);
	dBodySetAngularVel(body, 0, 0, 0);
	dBodySetForce(body, 0, 0, 0);
	dBodySetTorque(body, 0, 0, 0);
}

void FixBody(dBodyID body)
{
	FixBody(body, fix_ext_param, fix_mass_param);
}


void BodyCutForce(dBodyID body, float l_limit, float w_limit)
{
	const dReal wa_limit = w_limit / fixed_step;
	const dReal* force = dBodyGetForce(body);
	dReal force_mag = dSqrt(dDOT(force,force));

	//body mass
	dMass m;
	dBodyGetMass(body, &m);

	dReal force_limit = l_limit / fixed_step * m.mass;

	if (force_mag > force_limit)
	{
		dBodySetForce(body,
		              force[0] / force_mag * force_limit,
		              force[1] / force_mag * force_limit,
		              force[2] / force_mag * force_limit
		);
	}


	const dReal* torque = dBodyGetTorque(body);
	dReal torque_mag = dSqrt(dDOT(torque,torque));

	if (torque_mag < 0.001f) return;

	dMatrix3 tmp, invI, I;

	// compute inertia tensor in global frame
	dMULTIPLY2_333(tmp, m.I, body->R);
	dMULTIPLY0_333(I, body->R, tmp);

	// compute inverse inertia tensor in global frame
	dMULTIPLY2_333(tmp, body->invI, body->R);
	dMULTIPLY0_333(invI, body->R, tmp);

	//angular accel
	dVector3 wa;
	dMULTIPLY0_331(wa, invI, torque);
	dReal wa_mag = dSqrt(dDOT(wa,wa));

	if (wa_mag > wa_limit)
	{
		//scale w 
		for (int i = 0; i < 3; ++i)wa[i] *= wa_limit / wa_mag;
		dVector3 new_torqu;

		dMULTIPLY0_331(new_torqu, I, wa);

		dBodySetTorque
		(
			body,
			new_torqu[0],
			new_torqu[1],
			new_torqu[2]
		);
	}
}

void dMassSub(dMass* a, const dMass* b)
{
	int i;
	VERIFY(a && b);
	dReal denom = dRecip(a->mass-b->mass);
	for (i = 0; i < 3; ++i) a->c[i] = (a->c[i] * a->mass - b->c[i] * b->mass) * denom;
	a->mass -= b->mass;
	for (i = 0; i < 12; ++i) a->I[i] -= b->I[i];
}


////Energy of non Elastic collision;
//body - static case
float E_NlS(dBodyID body, const dReal* norm, float norm_sign) //if body c.geom.g1 norm_sign + else -
{
	//norm*norm_sign - to body
	const dReal* vel = dBodyGetLinearVel(body);
	dReal prg = -dDOT(vel, norm) * norm_sign;
	prg = prg < 0.f ? prg = 0.f : prg;
	dMass mass;
	dBodyGetMass(body, &mass);
	return mass.mass * prg * prg / 2;
}

//body - body case
float E_NLD(dBodyID b1, dBodyID b2, const dReal* norm) // norm - from 2 to 1
{
	dMass m1, m2;
	dBodyGetMass(b1, &m1);
	dBodyGetMass(b2, &m2);
	const dReal* vel1 = dBodyGetLinearVel(b1);
	const dReal* vel2 = dBodyGetLinearVel(b2);

	dReal vel_pr1 = dDOT(vel1, norm);
	dReal vel_pr2 = dDOT(vel2, norm);

	if (vel_pr1 > vel_pr2) return 0.f; //exit if the bodies are departing

	dVector3 impuls1 = {vel1[0] * m1.mass, vel1[1] * m1.mass, vel1[2] * m1.mass};
	dVector3 impuls2 = {vel2[0] * m2.mass, vel2[1] * m2.mass, vel2[2] * m2.mass};

	dVector3 c_mas_impuls = {impuls1[0] + impuls2[0], impuls1[1] + impuls2[1], impuls1[2] + impuls2[2]};
	dReal cmass = m1.mass + m2.mass;
	dVector3 c_mass_vel = {c_mas_impuls[0] / cmass, c_mas_impuls[1] / cmass, c_mas_impuls[2] / cmass};

	dReal c_mass_vel_prg = dDOT(c_mass_vel, norm);

	dReal kin_energy_start = vel_pr1 * vel_pr1 * m1.mass / 2.f + vel_pr2 * vel_pr2 * m2.mass / 2.f;
	dReal kin_energy_end = c_mass_vel_prg * c_mass_vel_prg * cmass / 2.f;

	return (kin_energy_start - kin_energy_end);
}

float E_NL(dBodyID b1, dBodyID b2, const dReal* norm)
{
	VERIFY(b1||b2);
	if (b1)
	{
		if (b2)return E_NLD(b1, b2, norm);
		else return E_NlS(b1, norm, 1);
	}
	else return E_NlS(b2, norm, -1);
}

void ApplyGravityAccel(dBodyID body, const dReal* accel)
{
	dMass m;
	dBodyGetMass(body, &m);
	dBodyAddForce(body, accel[0] * m.mass, accel[1] * m.mass, accel[2] * m.mass);
}

const dReal* dJointGetPositionContact(dJointID joint)
{
	VERIFY2(dJointGetType(joint)==dJointTypeContact, "not a contact!");
	dxJointContact* c_joint = (dxJointContact*)joint;
	return c_joint->contact.geom.pos;
}
