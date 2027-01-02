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
// its batch at once (the other pieces of that cell are drawn again). Once all of them have been still for
// lewd_rubble_bake_rebake_s the engine bakes them again by itself. level.lewd_rubble_bake_poll() reports both.
//
// A cell is built over as many frames as it needs: a few pieces per frame within lewd_rubble_bake_budget_ms, its
// materials collecting across the frames, then the swap in one step.
//
// Threading: everything here runs in CLevel::OnFrame (seqFrame, main thread) where neither the renderer nor the
// game thread runs, so the batch goes into the spatial tree and its pieces go out of the frame in the same step.

extern float g_lewd_shadow_near_dist; // GameObject.cpp, console lewd_shadow_near_dist

float g_lewd_bake_budget_ms = 1.f;  // console lewd_rubble_bake_budget_ms: bake time per frame (at least one piece)
float g_lewd_bake_move_eps = 0.02f; // console lewd_rubble_bake_move_eps: a piece farther than this from its baked place
int g_lewd_bake_draw = 1;           // console lewd_rubble_bake_draw: 0 = batches hidden, pieces drawn (A/B check)
float g_lewd_bake_rebake_s = 5.f;   // console lewd_rubble_bake_rebake_s: still this long -> baked again (0 = never)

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
	eRebake = 6,     // dissolved pieces were still long enough and are queued again
	eAborted = 7,    // a piece moved or went away while its cell was being built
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
	case eRebake: return "rebake";
	case eAborted: return "aborted";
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
	Fvector c, k, j; // XFORM when it went into the mesh
};

struct SBatch
{
	u32 serial;
	u32 group;
	float cell;
	CLewdBakeBatch* r;
	xr_vector<SMember> m;
	u32 reason;
	u32 meshes, tris;
};

struct SCell
{
	u32 group;
	float cell;
	xr_vector<u16> ids;
	// while it is being built
	void* state = nullptr;
	u32 next = 0;
	Fvector origin = {0.f, 0.f, 0.f};
	xr_vector<SMember> added;
	float ms = 0.f;
	u32 frames = 0;
};

// dissolved pieces waiting to be still again
struct SWatch
{
	u32 group;
	float cell;
	xr_vector<u16> ids;
	xr_vector<Fvector> pos;
	u32 still_since;
	u32 next_check;
};

struct SEvent
{
	u32 group, batch, pieces, reason;
};

struct SGroupStat
{
	u32 cells_left = 0, batches = 0, pieces = 0, meshes = 0, tris = 0, frames = 0;
	float ms_total = 0.f, cell_ms_max = 0.f;
};

xr_vector<SBatch*> s_batches;
xr_deque<SCell> s_pending;
xr_vector<SWatch> s_watch;
xr_vector<SEvent> s_events;
xr_map<u32, SGroupStat> s_group_stats;
u32 s_next_group = 1;
u32 s_next_serial = 1;
u32 s_baked_total = 0, s_dissolved_total = 0, s_failed_total = 0, s_rebaked_total = 0, s_aborted_total = 0;
float s_build_ms_max = 0.f, s_frame_ms_max = 0.f;

CGameObject* find_object(u16 id)
{
	return smart_cast<CGameObject*>(Level().Objects.net_Find(id));
}

bool shell_moving(CGameObject* O)
{
	if (CPhysicsShellHolder* H = smart_cast<CPhysicsShellHolder*>(O))
	{
		CPhysicsShell* S = H->PPhysicsShell();
		return S && S->isActive() && S->isEnabled();
	}
	return false;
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
	return !shell_moving(O);
}

bool moved_from(const SMember& M, const Fmatrix& X)
{
	const float e = g_lewd_bake_move_eps;
	if (X.c.distance_to_sqr(M.c) > e * e)
		return true;
	// ~0.5 degrees
	return X.k.dotproduct(M.k) < 0.99996f || X.j.dotproduct(M.j) < 0.99996f;
}

void watch_add(u32 group, float cell, const xr_vector<u16>& ids)
{
	if (g_lewd_bake_rebake_s <= 0.f || ids.empty())
		return;
	SWatch W;
	W.group = group;
	W.cell = cell;
	for (u16 id : ids)
		if (CGameObject* O = find_object(id))
			if (!O->m_lewd_bake_state && !O->getDestroy())
			{
				W.ids.push_back(id);
				W.pos.push_back(O->XFORM().c);
			}
	if (W.ids.empty())
		return;
	W.still_since = Device.dwTimeGlobal;
	W.next_check = Device.dwTimeGlobal + 500;
	s_watch.push_back(std::move(W));
}

void dissolve(SBatch* B, u32 reason)
{
	u32 pieces = 0;
	xr_vector<u16> back;
	for (SMember& M : B->m)
		if (M.obj)
		{
			M.obj->m_lewd_bake_state = 0; // the piece draws itself again from this frame on
			back.push_back(M.id);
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
	if (reason != eUnbaked)
		watch_add(B->group, B->cell, back);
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
	Msg("[LEWD bake] group %u done: %u batches, %u pieces, %u meshes (draws), %u tris; bake %.1f ms in all over %u "
	    "frames, longest cell %.2f ms", group, G.batches, G.pieces, G.meshes, G.tris, G.ms_total, G.frames,
	    G.cell_ms_max);
	s_group_stats.erase(it);
}

// pieces back to "drawn normally"; cell abandoned
void cell_drop(SCell& C, u32 reason)
{
	xr_vector<u16> back;
	for (u16 id : C.ids)
		if (CGameObject* O = find_object(id))
			if (O->m_lewd_bake_state == 1)
			{
				O->m_lewd_bake_state = 0;
				back.push_back(id);
			}
	if (C.state)
	{
		::Render->lewd_bake_end(C.state, nullptr, true);
		C.state = nullptr;
	}
	if (reason == eAborted)
	{
		++s_aborted_total;
		s_events.push_back({C.group, 0, u32(back.size()), reason});
		Msg("[LEWD bake] group %u: a cell of %u pieces was given up (a piece moved or went away while it was built)",
		    C.group, u32(back.size()));
		watch_add(C.group, C.cell, back);
	}
}

// start a cell: the pieces still waiting, the centre
bool cell_begin(SCell& C)
{
	xr_vector<u16> ok;
	Fvector origin = {0.f, 0.f, 0.f};
	for (u16 id : C.ids)
	{
		CGameObject* O = find_object(id);
		if (!O || O->m_lewd_bake_state != 1)
			continue;
		if (!bakeable(O))
		{
			O->m_lewd_bake_state = 0;
			continue;
		}
		ok.push_back(id);
		origin.add(O->XFORM().c);
	}
	C.ids.swap(ok);
	if (C.ids.empty())
		return false;
	origin.div(float(C.ids.size()));
	C.origin = origin;
	C.state = ::Render->lewd_bake_begin(origin);
	if (!C.state)
	{
		++s_failed_total;
		s_events.push_back({C.group, 0, u32(C.ids.size()), u32(eFailed)});
		Msg("! [LEWD bake] group %u: this renderer cannot merge (R4 / DX11 only)", C.group);
		for (u16 id : C.ids)
			if (CGameObject* O = find_object(id))
				O->m_lewd_bake_state = 0;
		return false;
	}
	C.added.reserve(C.ids.size());
	return true;
}

// one piece into the cell's meshes
void cell_add(SCell& C, u16 id)
{
	CGameObject* O = find_object(id);
	if (!O || O->m_lewd_bake_state != 1)
		return;
	if (!bakeable(O))
	{
		O->m_lewd_bake_state = 0;
		return;
	}
	IKinematics* K = O->Visual()->dcast_PKinematics();
	K->CalculateBones_Invalidate();
	K->CalculateBones(TRUE); // a piece that was never in view has no pose yet
	IRenderVisual* V = O->Visual();
	const Fmatrix X = O->XFORM();
	::Render->lewd_bake_add(C.state, &V, &X, 1);
	C.added.push_back({O, id, X.c, X.k, X.j});
}

// all pieces are in and uploaded: the swap, unless one of them moved or went away meanwhile (the caller then
// calls group_cell_done)
void cell_finish(SCell& C)
{
	for (const SMember& M : C.added)
	{
		if (!M.obj || find_object(M.id) != M.obj || M.obj->m_lewd_bake_state != 1 || M.obj->H_Parent() ||
		    moved_from(M, M.obj->XFORM()))
		{
			cell_drop(C, eAborted);
			return;
		}
	}
	if (C.added.empty())
	{
		cell_drop(C, eKept);
		return;
	}

	u32 info[4] = {0, 0, 0, 0};
	IRenderVisual* V = ::Render->lewd_bake_end(C.state, info, false);
	C.state = nullptr;
	if (!V)
	{
		++s_failed_total;
		s_events.push_back({C.group, 0, u32(C.added.size()), u32(eFailed)});
		Msg("! [LEWD bake] group %u: %u pieces not merged (renderer: %u submeshes, %u without a CPU copy)", C.group,
		    u32(C.added.size()), info[0], info[1]);
		cell_drop(C, eFailed);
		return;
	}

	SBatch* B = xr_new<SBatch>();
	B->serial = s_next_serial++;
	B->group = C.group;
	B->cell = C.cell;
	B->reason = eKept;
	B->meshes = info[2];
	B->tris = info[3];
	B->r = xr_new<CLewdBakeBatch>();
	CLewdBakeBatch* R = B->r;
	R->renderable.visual = V;
	R->renderable.xform.translate(C.origin);
	const vis_data& vd = V->getVisData();
	Fvector center;
	R->renderable.xform.transform_tiny(center, vd.sphere.P);
	R->SpatialComponent->spatial.sphere.set(center, vd.sphere.R);

	// the batch starts with the light of the piece nearest its centre (pieces keep theirs while hidden)
	CGameObject* nearest = nullptr;
	float best = flt_max;
	u8 smode = 2;
	for (const SMember& M : C.added)
	{
		const float d = M.obj->XFORM().c.distance_to_sqr(center);
		if (d < best)
		{
			best = d;
			nearest = M.obj;
		}
		smode = _min(smode, M.obj->m_lewd_shadow_mode);
	}
	R->shadow_mode = smode;
	if (nearest && nearest->renderable_ROS() && R->renderable_ROS())
		R->renderable_ROS()->lewd_copy_light(nearest->renderable_ROS(), center);

	R->spatial_register();

	B->m.swap(C.added);
	for (SMember& M : B->m)
		M.obj->m_lewd_bake_state = 2;
	s_batches.push_back(B);
	s_baked_total += B->m.size();

	s_build_ms_max = _max(s_build_ms_max, C.ms);
	auto it = s_group_stats.find(C.group);
	if (it != s_group_stats.end())
	{
		SGroupStat& G = it->second;
		++G.batches;
		G.pieces += B->m.size();
		G.meshes += B->meshes;
		G.tris += B->tris;
	}
	if (info[1])
		Msg("! [LEWD bake] batch %u: %u of %u submeshes had no CPU copy and are missing from it", B->serial, info[1],
		    info[0]);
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
	return moved_from(M, O->XFORM()) ? eMoved : eKept;
}

u32 queue_ids(u32 group, const xr_vector<u16>& ids, float cell, u32& skipped)
{
	xr_map<u64, xr_vector<u16>> cells;
	u32 accepted = 0;
	skipped = 0;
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
		return 0;
	s_group_stats[group].cells_left += cells.size();
	for (auto& it : cells)
	{
		SCell C;
		C.group = group;
		C.cell = cell;
		C.ids = std::move(it.second);
		s_pending.push_back(std::move(C));
	}
	return accepted;
}

// dissolved pieces: back into the queue once all of them have been still for lewd_rubble_bake_rebake_s
void watch_update()
{
	const u32 now = Device.dwTimeGlobal;
	for (u32 w = 0; w < s_watch.size();)
	{
		SWatch& W = s_watch[w];
		if (now < W.next_check)
		{
			++w;
			continue;
		}
		W.next_check = now + 500;
		for (u32 k = 0; k < W.ids.size();)
		{
			CGameObject* O = find_object(W.ids[k]);
			if (!O || O->getDestroy() || O->m_lewd_bake_state) // gone, or the script baked it again
			{
				W.ids[k] = W.ids.back();
				W.ids.pop_back();
				W.pos[k] = W.pos.back();
				W.pos.pop_back();
				continue;
			}
			const Fvector& p = O->XFORM().c;
			if (p.distance_to_sqr(W.pos[k]) > 0.01f * 0.01f || shell_moving(O))
				W.still_since = now;
			W.pos[k] = p;
			++k;
		}
		if (W.ids.empty())
		{
			s_watch[w] = std::move(s_watch.back());
			s_watch.pop_back();
			continue;
		}
		if (g_lewd_bake_rebake_s > 0.f && float(now - W.still_since) >= g_lewd_bake_rebake_s * 1000.f)
		{
			u32 skipped = 0;
			const u32 n = queue_ids(W.group, W.ids, W.cell, skipped);
			if (n)
			{
				++s_rebaked_total;
				s_events.push_back({W.group, 0, n, u32(eRebake)});
				Msg("[LEWD bake] group %u: %u pieces still for %.0f s, baked again", W.group, n, g_lewd_bake_rebake_s);
			}
			s_watch[w] = std::move(s_watch.back());
			s_watch.pop_back();
			continue;
		}
		++w;
	}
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

	// 2. dissolved pieces that are still again
	if (!s_watch.empty())
		watch_update();

	// 3. waiting cells, piece by piece within the frame budget (at least one piece a frame, so a bake finishes)
	if (s_pending.empty())
		return;
	CTimer T;
	T.Start();
	const float budget = g_lewd_bake_budget_ms;
	bool worked = false;
	SCell* last = nullptr;
	while (!s_pending.empty())
	{
		SCell& C = s_pending.front();
		const float t0 = T.GetElapsed_sec() * 1000.f;
		if (worked && t0 >= budget)
			break;
		if (&C != last)
		{
			++C.frames;
			last = &C;
		}
		if (!C.state && !C.next)
		{
			if (!cell_begin(C))
			{
				group_cell_done(C.group);
				s_pending.pop_front();
				last = nullptr;
				continue;
			}
		}
		while (C.next < C.ids.size())
		{
			if (worked && T.GetElapsed_sec() * 1000.f >= budget)
				break;
			cell_add(C, C.ids[C.next++]);
			worked = true;
		}
		// then the GPU uploads, one mesh at a time within the same budget (they were the 3-5 ms spike of run_bake2)
		bool uploads_left = false;
		if (C.next >= C.ids.size() && C.state)
			while (true)
			{
				if (worked && T.GetElapsed_sec() * 1000.f >= budget)
				{
					uploads_left = ::Render->lewd_bake_flush(C.state, 0) != 0;
					break;
				}
				const u32 left = ::Render->lewd_bake_flush(C.state, 1);
				worked = true;
				if (!left)
					break;
			}
		C.ms += T.GetElapsed_sec() * 1000.f - t0;
		if (C.next < C.ids.size() || uploads_left)
			break; // out of time: this cell goes on next frame
		const float t1 = T.GetElapsed_sec() * 1000.f;
		const u32 group = C.group;
		cell_finish(C);
		C.ms += T.GetElapsed_sec() * 1000.f - t1;
		auto it = s_group_stats.find(group);
		if (it != s_group_stats.end())
		{
			it->second.ms_total += C.ms;
			it->second.frames += C.frames;
			it->second.cell_ms_max = _max(it->second.cell_ms_max, C.ms);
		}
		group_cell_done(group); // after the stats, so the group's done line counts this cell
		s_build_ms_max = _max(s_build_ms_max, C.ms);
		s_pending.pop_front();
		last = nullptr;
		worked = true;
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
	for (SCell& C : s_pending)
		for (SMember& M : C.added)
			if (M.obj == O)
				M.obj = nullptr;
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
	for (SCell& C : s_pending)
		if (C.state)
			::Render->lewd_bake_end(C.state, nullptr, true);
	s_batches.clear();
	s_pending.clear();
	s_watch.clear();
	s_events.clear();
	s_group_stats.clear();
	s_baked_total = s_dissolved_total = s_failed_total = s_rebaked_total = s_aborted_total = 0;
	s_build_ms_max = s_frame_ms_max = 0.f;
}

u32 lewd_rubble_bake(const xr_vector<u16>& ids, float cell)
{
	if (!g_pGameLevel)
		return 0;
	if (!_valid(cell) || cell <= 0.f)
		cell = 8.f;
	clamp(cell, 1.f, 64.f);

	const u32 group = s_next_group;
	u32 skipped = 0;
	const u32 accepted = queue_ids(group, ids, cell, skipped);
	if (!accepted)
	{
		Msg("[LEWD bake] nothing to merge (%u ids skipped: moving, animated, parented, gone or already baked)", skipped);
		return 0;
	}
	++s_next_group;
	Msg("[LEWD bake] group %u: %u pieces in %u cells of %.1f m queued (%u ids skipped)", group, accepted,
	    s_group_stats[group].cells_left, cell, skipped);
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
			if (it->state)
				::Render->lewd_bake_end(it->state, nullptr, true);
			it = s_pending.erase(it);
		}
		else
			++it;
	}
	for (u32 w = 0; w < s_watch.size();)
	{
		if (group == 0 || s_watch[w].group == group)
		{
			s_watch[w] = std::move(s_watch.back());
			s_watch.pop_back();
		}
		else
			++w;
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
		s.pending_pieces += C.ids.size() - _min(C.next, u32(C.ids.size()));
	for (const SWatch& W : s_watch)
		s.watching += W.ids.size();
	s.baked_total = s_baked_total;
	s.dissolved_total = s_dissolved_total;
	s.failed_total = s_failed_total;
	s.rebaked_total = s_rebaked_total;
	s.aborted_total = s_aborted_total;
	s.build_ms_max = s_build_ms_max;
	s.frame_ms_max = s_frame_ms_max;
	if (reset)
		s_build_ms_max = s_frame_ms_max = 0.f;
}
