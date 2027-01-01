#include "pch_script.h"
#include "lewd_rubble_bake.h"
#include "GameObject.h"
#include "PhysicsShellHolder.h"
#include "../xrPhysics/PhysicsShell.h"
#include "Level.h"
#include "../xrEngine/IRenderable.h"
#include "../Include/xrRender/Kinematics.h"
#include "../Include/xrRender/KinematicsAnimated.h"

// LEWD rubble bake.
//
// Lying house pieces cost their draw calls (diag 2027-01-01: 2,000 pieces = +11 ms, of which ~5 ms main pass once
// their shadows follow the shadow mode). A script hands over the ids of pieces that have come to rest; the engine
// merges their current pose into a few rigid meshes per cell of the ground (one draw per material) and stops drawing
// the pieces themselves. The pieces stay what they were: physics, collision, bullet hits and their bullet marks are
// untouched, only their own draw is left out. A piece that moves again, is destroyed or leaves the level dissolves
// its batch at once (the other pieces of that cell are drawn again); the script reads that from
// level.lewd_rubble_bake_poll() and may bake the cell again once it has settled.
//
// Threading: everything here runs in CLevel::OnFrame (seqFrame, main thread) where neither the renderer nor the
// game thread runs, so the batch goes into the spatial tree and its pieces go out of the frame in the same step.

extern float g_lewd_shadow_near_dist; // GameObject.cpp, console lewd_shadow_near_dist

float g_lewd_bake_budget_ms = 1.f;  // console lewd_rubble_bake_budget_ms: build time per frame (at least one cell)
float g_lewd_bake_move_eps = 0.02f; // console lewd_rubble_bake_move_eps: a piece farther than this from its baked place
int g_lewd_bake_draw = 1;           // console lewd_rubble_bake_draw: 0 = batches hidden, pieces drawn (A/B check)

namespace
{
enum EReason
{
	eKept = 0,
	eMoved = 1,      // a piece moved or turned
	eDestroyed = 2,  // a piece was destroyed / went offline
	eUnbaked = 3,    // level.lewd_rubble_unbake
	eInvalid = 4,    // a piece got a parent or another model
	eFailed = 5,     // the renderer could not merge (no DX11 renderer / no CPU copy of the meshes)
};

LPCSTR reason_name(u32 r)
{
	switch (r)
	{
	case eMoved: return "moved";
	case eDestroyed: return "destroyed";
	case eUnbaked: return "unbaked";
	case eInvalid: return "invalid";
	case eFailed: return "failed";
	default: return "kept";
	}
}

class CLewdBakeBatch : public IRenderable
{
public:
	u8 shadow_mode = 0; // as CGameObject::m_lewd_shadow_mode, the lowest of its pieces

	virtual void renderable_Render(IDSGraphManager* DM)
	{
		if (!g_lewd_bake_draw || !renderable.visual)
			return;
		if (shadow_mode && DM->i_mask[IDSGraphManager::fl_shmap])
		{
			if (shadow_mode == 1)
				return;
			const Fsphere& S = SpatialComponent->spatial.sphere;
			const float d = g_lewd_shadow_near_dist + S.R;
			if (Device.vCameraPosition.distance_to_sqr(S.P) > d * d)
				return;
		}
		DM->add_Dynamic(renderable.visual, &renderable.xform);
	}
	virtual BOOL renderable_ShadowGenerate() { return TRUE; }
	virtual BOOL renderable_ShadowReceive() { return TRUE; }
};

struct SMember
{
	CGameObject* obj;
	u16 id;
	Fvector c, k, j; // XFORM at bake time
};

struct SBatch
{
	u32 serial;
	u32 group;
	CLewdBakeBatch* r;
	xr_vector<SMember> m;
	u32 reason;
	u32 meshes, tris;
};

struct SCell
{
	u32 group;
	xr_vector<u16> ids;
};

struct SEvent
{
	u32 group, batch, pieces, reason;
};

struct SGroupStat
{
	u32 cells_left = 0, batches = 0, pieces = 0, meshes = 0, tris = 0;
	float ms_total = 0.f, ms_max = 0.f;
};

xr_vector<SBatch*> s_batches;
xr_deque<SCell> s_pending;
xr_vector<SEvent> s_events;
xr_map<u32, SGroupStat> s_group_stats;
u32 s_next_group = 1;
u32 s_next_serial = 1;
u32 s_baked_total = 0, s_dissolved_total = 0, s_failed_total = 0;
float s_build_ms_max = 0.f, s_frame_ms_max = 0.f;

CGameObject* find_object(u16 id)
{
	return smart_cast<CGameObject*>(Level().Objects.net_Find(id));
}

// a piece the bake may take: on the level, no parent, a skinned model that plays no animation, not moving
bool bakeable(CGameObject* O)
{
	if (!O || O->getDestroy() || O->H_Parent() || !O->Visual())
		return false;
	IKinematics* K = O->Visual()->dcast_PKinematics();
	if (!K)
		return false;
	if (IKinematicsAnimated* A = O->Visual()->dcast_PKinematicsAnimated())
		for (u32 part = 0; part < 4; ++part) // MAX_PARTS
			if (A->LL_PartBlendsCount(part))
				return false;
	if (CPhysicsShellHolder* H = smart_cast<CPhysicsShellHolder*>(O))
	{
		CPhysicsShell* S = H->PPhysicsShell();
		if (S && S->isActive() && S->isEnabled())
			return false;
	}
	return true;
}

void dissolve(SBatch* B, u32 reason)
{
	u32 pieces = 0;
	for (SMember& M : B->m)
		if (M.obj)
		{
			M.obj->m_lewd_bake_state = 0; // the piece draws itself again from this frame on
			++pieces;
		}
	if (B->r)
	{
		B->r->spatial_unregister();
		xr_delete(B->r); // model_Delete of the merged meshes: no frame is being drawn here
	}
	s_events.push_back({B->group, B->serial, pieces, reason});
	++s_dissolved_total;
	Msg("[LEWD bake] batch %u (group %u) dissolved (%s): %u pieces drawn again", B->serial, B->group,
	    reason_name(reason), pieces);
	xr_delete(B);
}

void group_cell_done(u32 group)
{
	auto it = s_group_stats.find(group);
	if (it == s_group_stats.end())
		return;
	SGroupStat& G = it->second;
	if (G.cells_left)
		--G.cells_left;
	if (G.cells_left)
		return;
	Msg("[LEWD bake] group %u done: %u batches, %u pieces, %u meshes (draws), %u tris; build %.1f ms in all, longest "
	    "%.2f ms", group, G.batches, G.pieces, G.meshes, G.tris, G.ms_total, G.ms_max);
	s_group_stats.erase(it);
}

// one cell: merge its pieces, put the batch in the frame, take the pieces out
void build_cell(SCell& C)
{
	CTimer T;
	T.Start();

	xr_vector<CGameObject*> objs;
	objs.reserve(C.ids.size());
	for (u16 id : C.ids)
	{
		CGameObject* O = find_object(id);
		if (!O || O->m_lewd_bake_state != 1)
			continue;
		O->m_lewd_bake_state = 0;
		if (bakeable(O))
			objs.push_back(O);
	}
	if (objs.empty())
	{
		group_cell_done(C.group);
		return;
	}

	Fvector origin = {0.f, 0.f, 0.f};
	for (CGameObject* O : objs)
		origin.add(O->XFORM().c);
	origin.div(float(objs.size()));

	xr_vector<IRenderVisual*> vis;
	xr_vector<Fmatrix> xf;
	vis.reserve(objs.size());
	xf.reserve(objs.size());
	for (CGameObject* O : objs)
	{
		IKinematics* K = O->Visual()->dcast_PKinematics();
		K->CalculateBones_Invalidate();
		K->CalculateBones(TRUE); // a piece that was never in view has no pose yet
		vis.push_back(O->Visual());
		xf.push_back(O->XFORM());
	}

	u32 info[4] = {0, 0, 0, 0};
	IRenderVisual* V = ::Render->lewd_bake_visuals(&vis.front(), &xf.front(), vis.size(), origin, info);
	if (!V)
	{
		++s_failed_total;
		s_events.push_back({C.group, 0, u32(objs.size()), u32(eFailed)});
		Msg("! [LEWD bake] group %u: %u pieces not merged (renderer: %u submeshes, %u without a CPU copy)", C.group,
		    u32(objs.size()), info[0], info[1]);
		group_cell_done(C.group);
		return;
	}

	SBatch* B = xr_new<SBatch>();
	B->serial = s_next_serial++;
	B->group = C.group;
	B->reason = eKept;
	B->meshes = info[2];
	B->tris = info[3];
	B->r = xr_new<CLewdBakeBatch>();
	CLewdBakeBatch* R = B->r;
	R->renderable.visual = V;
	R->renderable.xform.translate(origin);
	const vis_data& vd = V->getVisData();
	Fvector center;
	R->renderable.xform.transform_tiny(center, vd.sphere.P);
	R->SpatialComponent->spatial.sphere.set(center, vd.sphere.R);

	// the batch starts with the light of the piece nearest its centre (pieces keep theirs while hidden)
	CGameObject* nearest = nullptr;
	float best = flt_max;
	u8 smode = 2;
	for (CGameObject* O : objs)
	{
		const float d = O->XFORM().c.distance_to_sqr(center);
		if (d < best)
		{
			best = d;
			nearest = O;
		}
		smode = _min(smode, O->m_lewd_shadow_mode);
	}
	R->shadow_mode = smode;
	if (nearest && nearest->renderable_ROS() && R->renderable_ROS())
		R->renderable_ROS()->lewd_copy_light(nearest->renderable_ROS(), center);

	R->spatial_register();

	B->m.reserve(objs.size());
	for (CGameObject* O : objs)
	{
		const Fmatrix& X = O->XFORM();
		B->m.push_back({O, O->ID(), X.c, X.k, X.j});
		O->m_lewd_bake_state = 2;
	}
	s_batches.push_back(B);
	s_baked_total += objs.size();

	const float ms = T.GetElapsed_sec() * 1000.f;
	s_build_ms_max = _max(s_build_ms_max, ms);
	auto it = s_group_stats.find(C.group);
	if (it != s_group_stats.end())
	{
		SGroupStat& G = it->second;
		++G.batches;
		G.pieces += objs.size();
		G.meshes += B->meshes;
		G.tris += B->tris;
		G.ms_total += ms;
		G.ms_max = _max(G.ms_max, ms);
	}
	if (info[1])
		Msg("! [LEWD bake] batch %u: %u of %u submeshes had no CPU copy and are missing from it", B->serial, info[1],
		    info[0]);
	group_cell_done(C.group);
}

// a baked piece that moved, turned, left or changed
u32 member_check(SMember& M)
{
	if (!M.obj)
		return eDestroyed;
	CGameObject* O = find_object(M.id);
	if (O != M.obj || O->getDestroy())
		return eDestroyed;
	if (O->H_Parent() || !O->Visual() || !O->Visual()->dcast_PKinematics())
		return eInvalid;
	const Fmatrix& X = O->XFORM();
	const float e = g_lewd_bake_move_eps;
	if (X.c.distance_to_sqr(M.c) > e * e)
		return eMoved;
	// ~0.5 degrees
	if (X.k.dotproduct(M.k) < 0.99996f || X.j.dotproduct(M.j) < 0.99996f)
		return eMoved;
	return eKept;
}
} // namespace

// CLevel::OnFrame
void lewd_rubble_bake_update()
{
	// 1. batches whose pieces moved, went away or changed come apart
	for (u32 i = 0; i < s_batches.size();)
	{
		SBatch* B = s_batches[i];
		u32 reason = B->reason;
		for (u32 k = 0; k < B->m.size() && reason == eKept; ++k)
			reason = member_check(B->m[k]);
		if (reason != eKept)
		{
			s_batches[i] = s_batches.back();
			s_batches.pop_back();
			dissolve(B, reason);
		}
		else
			++i;
	}

	// 2. waiting cells, within the frame budget (always at least one, so a bake finishes)
	if (s_pending.empty())
		return;
	CTimer T;
	T.Start();
	const float budget = g_lewd_bake_budget_ms;
	u32 built = 0;
	while (!s_pending.empty() && (0 == built || T.GetElapsed_sec() * 1000.f < budget))
	{
		SCell C = std::move(s_pending.front());
		s_pending.pop_front();
		build_cell(C);
		++built;
	}
	s_frame_ms_max = _max(s_frame_ms_max, T.GetElapsed_sec() * 1000.f);
}

// CGameObject::net_Destroy: the batch holding this piece comes apart in the next update
void lewd_rubble_bake_forget(CGameObject* O)
{
	for (SBatch* B : s_batches)
		for (SMember& M : B->m)
			if (M.obj == O)
			{
				M.obj = nullptr;
				B->reason = eDestroyed;
			}
	O->m_lewd_bake_state = 0;
}

// CLevel::~CLevel: batches go with the level (pieces are destroyed with it, nothing to hand back)
void lewd_rubble_bake_clear()
{
	for (SBatch* B : s_batches)
	{
		if (B->r)
		{
			B->r->spatial_unregister();
			xr_delete(B->r);
		}
		xr_delete(B);
	}
	s_batches.clear();
	s_pending.clear();
	s_events.clear();
	s_group_stats.clear();
	s_baked_total = s_dissolved_total = s_failed_total = 0;
	s_build_ms_max = s_frame_ms_max = 0.f;
}

u32 lewd_rubble_bake(const xr_vector<u16>& ids, float cell)
{
	if (!g_pGameLevel)
		return 0;
	if (!_valid(cell) || cell <= 0.f)
		cell = 8.f;
	clamp(cell, 1.f, 64.f);

	xr_map<u64, xr_vector<u16>> cells;
	u32 accepted = 0, skipped = 0;
	for (u16 id : ids)
	{
		CGameObject* O = find_object(id);
		if (!O || O->m_lewd_bake_state || !bakeable(O))
		{
			++skipped;
			continue;
		}
		const Fvector& p = O->XFORM().c;
		const u64 ix = u64(u32(iFloor(p.x / cell) + 0x100000) & 0x1fffff);
		const u64 iy = u64(u32(iFloor(p.y / cell) + 0x100000) & 0x1fffff);
		const u64 iz = u64(u32(iFloor(p.z / cell) + 0x100000) & 0x1fffff);
		cells[(ix << 42) | (iy << 21) | iz].push_back(id);
		O->m_lewd_bake_state = 1;
		++accepted;
	}
	if (!accepted)
	{
		Msg("[LEWD bake] nothing to merge (%u ids skipped: moving, animated, parented, gone or already baked)", skipped);
		return 0;
	}
	const u32 group = s_next_group++;
	SGroupStat& G = s_group_stats[group];
	G.cells_left = cells.size();
	for (auto& it : cells)
		s_pending.push_back({group, std::move(it.second)});
	Msg("[LEWD bake] group %u: %u pieces in %u cells of %.1f m queued (%u ids skipped)", group, accepted,
	    u32(cells.size()), cell, skipped);
	return group;
}

u32 lewd_rubble_unbake(u32 group)
{
	u32 n = 0;
	for (u32 i = 0; i < s_batches.size();)
	{
		SBatch* B = s_batches[i];
		if (group == 0 || B->group == group)
		{
			s_batches[i] = s_batches.back();
			s_batches.pop_back();
			dissolve(B, eUnbaked);
			++n;
		}
		else
			++i;
	}
	for (auto it = s_pending.begin(); it != s_pending.end();)
	{
		if (group == 0 || it->group == group)
		{
			for (u16 id : it->ids)
				if (CGameObject* O = find_object(id))
					if (O->m_lewd_bake_state == 1)
						O->m_lewd_bake_state = 0;
			it = s_pending.erase(it);
		}
		else
			++it;
	}
	if (group == 0)
		s_group_stats.clear();
	else
		s_group_stats.erase(group);
	return n;
}

u32 lewd_rubble_bake_state(u16 id)
{
	CGameObject* O = find_object(id);
	return O ? O->m_lewd_bake_state : 0;
}

void lewd_rubble_bake_take_events(xr_vector<SLewdBakeEvent>& out)
{
	out.clear();
	for (const SEvent& e : s_events)
		out.push_back({e.group, e.batch, e.pieces, e.reason, reason_name(e.reason)});
	s_events.clear();
}

void lewd_rubble_bake_get_stats(SLewdBakeStats& s, bool reset)
{
	s = SLewdBakeStats();
	s.batches = s_batches.size();
	for (SBatch* B : s_batches)
	{
		s.pieces += B->m.size();
		s.meshes += B->meshes;
		s.tris += B->tris;
	}
	s.pending_cells = s_pending.size();
	for (const SCell& C : s_pending)
		s.pending_pieces += C.ids.size();
	s.baked_total = s_baked_total;
	s.dissolved_total = s_dissolved_total;
	s.failed_total = s_failed_total;
	s.build_ms_max = s_build_ms_max;
	s.frame_ms_max = s_frame_ms_max;
	if (reset)
		s_build_ms_max = s_frame_ms_max = 0.f;
}
