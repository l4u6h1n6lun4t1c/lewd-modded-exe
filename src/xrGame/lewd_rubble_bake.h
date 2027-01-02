#pragma once

// LEWD rubble bake (lewd_rubble_bake.cpp): resting pieces merged into a few rigid meshes per ground cell

class CGameObject;

struct SLewdBakeEvent
{
	u32 group;   // the bake call's handle
	u32 batch;   // the batch that came apart (0 when a cell could not be merged at all)
	u32 pieces;  // pieces drawn on their own again
	u32 reason;  // 1 moved, 2 destroyed, 3 unbaked, 4 invalid, 5 failed, 6 rebake (queued again), 7 aborted
	LPCSTR reason_name;
};

struct SLewdBakeStats
{
	u32 batches = 0, pieces = 0, meshes = 0, tris = 0;
	u32 pending_cells = 0, pending_pieces = 0;
	u32 watching = 0; // dissolved pieces waiting to be still for lewd_rubble_bake_rebake_s
	u32 baked_total = 0, dissolved_total = 0, failed_total = 0, rebaked_total = 0, aborted_total = 0;
	float build_ms_max = 0.f; // longest single cell build (summed over its frames)
	float frame_ms_max = 0.f; // most build time spent in one frame
};

u32 lewd_rubble_bake(const xr_vector<u16>& ids, float cell);
u32 lewd_rubble_unbake(u32 group);
u32 lewd_rubble_bake_state(u16 id);
void lewd_rubble_bake_take_events(xr_vector<SLewdBakeEvent>& out);
void lewd_rubble_bake_get_stats(SLewdBakeStats& s, bool reset);
void lewd_rubble_bake_update();
void lewd_rubble_bake_forget(CGameObject* O);
void lewd_rubble_bake_clear();
