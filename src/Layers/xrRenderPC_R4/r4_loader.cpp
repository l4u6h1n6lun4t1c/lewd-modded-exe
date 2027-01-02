#include "stdafx.h"
#include "r4.h"
#include "../xrRender/ResourceManager.h"
#include "../xrRender/fbasicvisual.h"
#include "../xrRender/FTreeVisual.h"     // LEWD B10 level shader names
#include "../xrRender/FLOD.h"            // LEWD lewd_hide_visuals
#include "../../xrEngine/fmesh.h"
#include "../../xrEngine/xrLevel.h"
#include "../../xrEngine/x_ray.h"
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrCore/stream_reader.h"

#include "../xrRender/dxRenderDeviceRender.h"

#include "../xrRenderDX10/dx10BufferUtils.h"
#include "../xrRenderDX10/3DFluid/dx103DFluidVolume.h"

#include "../xrRender/FHierrarhyVisual.h"

#pragma warning(push)
#pragma warning(disable:4995)
#include <malloc.h>
#pragma warning(pop)

void CRender::level_Load(IReader* fs)
{
	R_ASSERT(0!=g_pGameLevel);
	R_ASSERT(!b_loaded);

	// Begin
	pApp->LoadBegin();
	dxRenderDeviceRender::Instance().Resources->DeferredLoad(TRUE);
	IReader* chunk;

	// Shaders
	//	g_pGamePersistent->LoadTitle		("st_loading_shaders");
	g_pGamePersistent->LoadTitle();
	{
		chunk = fs->open_chunk(fsL_SHADERS);
		R_ASSERT2(chunk, "Level doesn't builded correctly.");
		u32 count = chunk->r_u32();
		Shaders.resize(count);
		g_lewd_level_shader_names.clear(); g_lewd_level_shader_names.resize(count);     // LEWD B10
		for (u32 i = 0; i < count; i++) // skip first shader as "reserved" one
		{
			string512 n_sh, n_tlist;
			LPCSTR n = LPCSTR(chunk->pointer());
			chunk->skip_stringZ();
			if (0 == n[0]) continue;
			g_lewd_level_shader_names[i] = n;
			xr_strcpy(n_sh, n);
			LPSTR delim = strchr(n_sh, '/');
			*delim = 0;
			xr_strcpy(n_tlist, delim + 1);
			Shaders[i] = dxRenderDeviceRender::Instance().Resources->Create(n_sh, n_tlist);
		}
		chunk->close();
	}

	// Components
	Wallmarks = xr_new<CWallmarksEngine>();
	Details = xr_new<CDetailManager>();

	if (!g_dedicated_server)
	{
		// VB,IB,SWI
		//		g_pGamePersistent->LoadTitle("st_loading_geometry");
		g_pGamePersistent->LoadTitle();
		{
			CStreamReader* geom = FS.rs_open("$level$", "level.geom");
			R_ASSERT2(geom, "level.geom");
			LoadBuffers(geom,FALSE);
			LoadSWIs(geom);
			FS.r_close(geom);
		}

		//...and alternate/fast geometry
		{
			CStreamReader* geom = FS.rs_open("$level$", "level.geomx");
			R_ASSERT2(geom, "level.geomX");
			LoadBuffers(geom,TRUE);
			FS.r_close(geom);
		}

		// Visuals
		//		g_pGamePersistent->LoadTitle("st_loading_spatial_db");
		g_pGamePersistent->LoadTitle();
		chunk = fs->open_chunk(fsL_VISUALS);
		LoadVisuals(chunk);
		chunk->close();

		// Details
		//		g_pGamePersistent->LoadTitle("st_loading_details");
		g_pGamePersistent->LoadTitle();
		Details->Load();

		// Create Water Shader & Terrain height data
        if (RImplementation.o.ssfx_water)
            Target->s_ssfx_water.create("ssfx_water");

        if (RImplementation.o.ssfx_terrain)
        {
            UpdateSSFXTerrain_Textures = true;
            Target->s_ssfx_terrain.create(Target->b_ssfx_terrain, "ssfx_terrain_build");
        }
	}

	// Sectors
	//	g_pGamePersistent->LoadTitle("st_loading_sectors_portals");
	g_pGamePersistent->LoadTitle();
	LoadSectors(fs);

	// 3D Fluid
	Load3DFluid();

	// HOM
	HOM.Load();

	// Lights
	// pApp->LoadTitle			("Loading lights...");
	LoadLights(fs);

	// End
	pApp->LoadEnd();

	// signal loaded
	b_loaded = TRUE;
}

void CRender::level_Unload()
{
	if (0 == g_pGameLevel) return;
	if (!b_loaded) return;

	GMBase.clear();
	GMRainWet.clear();
	for (sun::cascade& cascade : m_sun_cascades)
		cascade.GMCascade.clear();
	g_lewd_level_shader_names.clear(); g_lewd_level_shader_names.shrink_to_fit();   // LEWD B10: shared_str before exit

	u32 I;

	// HOM
	HOM.Unload();

	//*** Details
	Details->Unload();

	//*** LEWD debris burst shaders (r4_lewd_debris.cpp)
	{
		extern void lewd_debris_render_release();
		lewd_debris_render_release();
	}

	//*** Sectors
	// 1.
	xr_delete(rmPortals);
	pLastSector = 0;
	pOutdoorSector = 0;
	vLastCameraPos.set(0, 0, 0);
	// 2.
	for (I = 0; I < Sectors.size(); I++) xr_delete(Sectors[I]);
	Sectors.clear();
	// 3.
	for (I = 0; I < Portals.size(); I++) xr_delete(Portals[I]);
	Portals.clear();

	//*** Lights
	// Glows.Unload			();
	Lights.Unload();

	//*** Visuals
	for (I = 0; I < Visuals.size(); I++)
	{
		Visuals[I]->Release();
		xr_delete(Visuals[I]);
	}
	Visuals.clear();

	//*** SWI
	for (I = 0; I < SWIs.size(); I++)xr_free(SWIs[I].sw);
	SWIs.clear();

	//*** VB/IB
	for (I = 0; I < nVB.size(); I++) _RELEASE(nVB[I]);
	for (I = 0; I < xVB.size(); I++) _RELEASE(xVB[I]);
	nVB.clear();
	xVB.clear();
	for (I = 0; I < nIB.size(); I++) _RELEASE(nIB[I]);
	for (I = 0; I < xIB.size(); I++) _RELEASE(xIB[I]);
	nIB.clear();
	xIB.clear();
	nDC.clear();
	xDC.clear();

	//*** Components
	xr_delete(Details);
	xr_delete(Wallmarks);

	//*** Shaders
	Shaders.clear_and_free();
	dxRenderDeviceRender::Instance().Resources->ReleasePinnedShaders();

	const bool clearResources = psDeviceFlags2.test(rsClearAllResources);
	if (psDeviceFlags2.test(rsClearModels) || clearResources)
	{
		Models->ClearPool(true);
		Visuals.clear_and_free();
		if (clearResources)
		{
			dxRenderDeviceRender::Instance().Resources->UnloadAllTexturesOnLevelUnload();
			dxRenderDeviceRender::Instance().ResourcesDestroyNecessaryTextures();
			dxRenderDeviceRender::Instance().Resources->Evict();
		}
		dxRenderDeviceRender::Instance().Resources->Dump(false);
		//static int unload_counter = 0;
		//Msg("The Level Unloaded.======================== %d", ++unload_counter);
	}

	b_loaded = FALSE;
}

void CRender::LoadBuffers(CStreamReader* base_fs, BOOL _alternative)
{
	R_ASSERT2(base_fs, "Could not load geometry. File not found.");
	dxRenderDeviceRender::Instance().Resources->Evict();
	//	u32	dwUsage					= D3DUSAGE_WRITEONLY;

	xr_vector<VertexDeclarator>& _DC = _alternative ? xDC : nDC;
	xr_vector<ID3DVertexBuffer*>& _VB = _alternative ? xVB : nVB;
	xr_vector<ID3DIndexBuffer*>& _IB = _alternative ? xIB : nIB;

	// Vertex buffers
	{
		// Use DX9-style declarators
		CStreamReader* fs = base_fs->open_chunk(fsL_VB);
		R_ASSERT2(fs, "Could not load geometry. File 'level.geom?' corrupted.");
		u32 count = fs->r_u32();
		_DC.resize(count);
		_VB.resize(count);
		u32 bufferSize = (MAXD3DDECLLENGTH + 1) * sizeof(D3DVERTEXELEMENT9);
		D3DVERTEXELEMENT9* dcl = (D3DVERTEXELEMENT9*)_alloca(bufferSize);
		for (u32 i = 0; i < count; i++)
		{
			// decl
			//			D3DVERTEXELEMENT9*	dcl		= (D3DVERTEXELEMENT9*) fs().pointer();
			fs->r(dcl, bufferSize);
			fs->advance(-(int)bufferSize);

			u32 dcl_len = D3DXGetDeclLength(dcl) + 1;
			_DC[i].resize(dcl_len);
			fs->r(_DC[i].begin(), dcl_len * sizeof(D3DVERTEXELEMENT9));

			// count, size
			u32 vCount = fs->r_u32();
			u32 vSize = D3DXGetDeclVertexSize(dcl, 0);
			Msg("* [Loading VB] %d verts, %d Kb", vCount, (vCount * vSize) / 1024);

			// Create and fill
			//BYTE*	pData		= 0;
			//R_CHK				(HW.pDevice->CreateVertexBuffer(vCount*vSize,dwUsage,0,D3DPOOL_MANAGED,&_VB[i],0));
			//R_CHK				(_VB[i]->Lock(0,0,(void**)&pData,0));
			//			CopyMemory			(pData,fs().pointer(),vCount*vSize);
			//fs->r				(pData,vCount*vSize);
			//_VB[i]->Unlock		();
			//	TODO: DX10: Check fragmentation.
			//	Check if buffer is less then 2048 kb
			BYTE* pData = xr_alloc<BYTE>(vCount * vSize);
			fs->r(pData, vCount * vSize);
			dx10BufferUtils::CreateVertexBuffer(&_VB[i], pData, vCount * vSize);
			xr_free(pData);

			//			fs->advance			(vCount*vSize);
		}
		fs->close();
	}

	// Index buffers
	{
		CStreamReader* fs = base_fs->open_chunk(fsL_IB);
		u32 count = fs->r_u32();
		_IB.resize(count);
		for (u32 i = 0; i < count; i++)
		{
			u32 iCount = fs->r_u32();
			Msg("* [Loading IB] %d indices, %d Kb", iCount, (iCount * 2) / 1024);

			// Create and fill
			//BYTE*	pData		= 0;
			//R_CHK				(HW.pDevice->CreateIndexBuffer(iCount*2,dwUsage,D3DFMT_INDEX16,D3DPOOL_MANAGED,&_IB[i],0));
			//R_CHK				(_IB[i]->Lock(0,0,(void**)&pData,0));
			//			CopyMemory			(pData,fs().pointer(),iCount*2);
			//fs->r				(pData,iCount*2);
			//_IB[i]->Unlock		();

			//	TODO: DX10: Check fragmentation.
			//	Check if buffer is less then 2048 kb
			BYTE* pData = xr_alloc<BYTE>(iCount * 2);
			fs->r(pData, iCount * 2);
			dx10BufferUtils::CreateIndexBuffer(&_IB[i], pData, iCount * 2);
			xr_free(pData);

			//			fs().advance		(iCount*2);
		}
		fs->close();
	}
}

void CRender::LoadVisuals(IReader* fs)
{
	IReader* chunk = 0;
	u32 index = 0;
	dxRender_Visual* V = 0;
	ogf_header H;

	while ((chunk = fs->open_chunk(index)) != 0)
	{
		chunk->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
		V = Models->Instance_Create(H.type);
		V->Load(0, chunk, 0);
		Visuals.push_back(V);

		chunk->close();
		index++;
	}
}

void CRender::LoadLights(IReader* fs)
{
	// lights
	Lights.Load(fs);
	Lights.LoadHemi();
}

struct b_portal
{
	u16 sector_front;
	u16 sector_back;
	svector<Fvector, 6> vertices;
};

void CRender::LoadSectors(IReader* fs)
{
	// allocate memory for portals
	u32 size = fs->find_chunk(fsL_PORTALS);
	R_ASSERT(0==size%sizeof(b_portal));
	u32 count = size / sizeof(b_portal);
	Portals.resize(count);
	for (u32 c = 0; c < count; c++)
		Portals[c] = xr_new<CPortal>();

	// load sectors
	IReader* S = fs->open_chunk(fsL_SECTORS);
	for (u32 i = 0; ; i++)
	{
		IReader* P = S->open_chunk(i);
		if (0 == P) break;

		CSector* __S = xr_new<CSector>();
		__S->load(*P);
		Sectors.push_back(__S);

		P->close();
	}
	S->close();

	// load portals
	if (count)
	{
		CDB::Collector CL;
		fs->find_chunk(fsL_PORTALS);
		for (u32 i = 0; i < count; i++)
		{
			b_portal P;
			fs->r(&P, sizeof(P));
			CPortal* __P = (CPortal*)Portals[i];
			__P->Setup(P.vertices.begin(), P.vertices.size(),
			           (CSector*)getSector(P.sector_front),
			           (CSector*)getSector(P.sector_back));
			for (u32 j = 2; j < P.vertices.size(); j++)
				CL.add_face_packed_D(
					P.vertices[0], P.vertices[j - 1], P.vertices[j],
					u32(i)
				);
		}
		if (CL.getTS() < 2)
		{
			Fvector v1, v2, v3;
			v1.set(-20000.f, -20000.f, -20000.f);
			v2.set(-20001.f, -20001.f, -20001.f);
			v3.set(-20002.f, -20002.f, -20002.f);
			CL.add_face_packed_D(v1, v2, v3, 0);
		}

		// build portal model
		rmPortals = xr_new<CDB::MODEL>();
		rmPortals->build(CL.getV(), int(CL.getVS()), CL.getT(), int(CL.getTS()));
	}
	else
	{
		rmPortals = 0;
	}

	// debug
	//	for (int d=0; d<Sectors.size(); d++)
	//		Sectors[d]->DebugDump	();

	pLastSector = 0;

	// Search for default sector - assume "default" or "outdoor" sector is the largest one
	//. hack: need to know real outdoor sector
	CSector* largest_sector = 0;
	float largest_sector_vol = 0;
	for (u32 s = 0; s < Sectors.size(); s++)
	{
		CSector* S = (CSector*)Sectors[s];
		dxRender_Visual* V = S->root();
		float vol = V->vis.box.getvolume();
		if (vol > largest_sector_vol)
		{
			largest_sector_vol = vol;
			largest_sector = S;
		}
	}
	pOutdoorSector = largest_sector;
}

void CRender::LoadSWIs(CStreamReader* base_fs)
{
	// allocate memory for portals
	if (base_fs->find_chunk(fsL_SWIS))
	{
		CStreamReader* fs = base_fs->open_chunk(fsL_SWIS);
		u32 item_count = fs->r_u32();

		xr_vector<FSlideWindowItem>::iterator it = SWIs.begin();
		xr_vector<FSlideWindowItem>::iterator it_e = SWIs.end();

		for (; it != it_e; ++it)
			xr_free((*it).sw);

		SWIs.clear_not_free();

		SWIs.resize(item_count);
		for (u32 c = 0; c < item_count; c++)
		{
			FSlideWindowItem& swi = SWIs[c];
			swi.reserved[0] = fs->r_u32();
			swi.reserved[1] = fs->r_u32();
			swi.reserved[2] = fs->r_u32();
			swi.reserved[3] = fs->r_u32();
			swi.count = fs->r_u32();
			VERIFY(NULL==swi.sw);
			swi.sw = xr_alloc<FSlideWindow>(swi.count);
			fs->r(swi.sw, sizeof(FSlideWindow) * swi.count);
		}
		fs->close();
	}
}

void CRender::Load3DFluid()
{
	if (!RImplementation.o.volumetricfog)
		return;

	string_path fn_game;
	if (FS.exist(fn_game, "$level$", "level.fog_vol"))
	{
		IReader* F = FS.r_open(fn_game);
		u16 version = F->r_u16();

		if (version == 3)
		{
			u32 cnt = F->r_u32();
			for (u32 i = 0; i < cnt; ++i)
			{
				dx103DFluidVolume* pVolume = xr_new<dx103DFluidVolume>();
				pVolume->Load("", F, 0);

				//	Attach to sector's static geometry
				CSector* pSector = (CSector*)detectSector(pVolume->getVisData().sphere.P);
				//	3DFluid volume must be in render sector
				VERIFY(pSector);

				dxRender_Visual* pRoot = pSector->root();
				//	Sector must have root
				VERIFY(pRoot);
				VERIFY(pRoot->getType() == MT_HIERRARHY);

				((FHierrarhyVisual*)pRoot)->children.push_back(pVolume);
			}
		}

		FS.r_close(F);
	}
}


// LEWD destructible level geometry: static level triangles of a broken building part become degenerate (indices
// 0,0,0 -> zero area, not rasterized) in the shared level index buffer. Index buffers are D3D11_USAGE_DEFAULT
// (dx10BufferUtils::CreateBuffer), so UpdateSubresource can patch a byte range in place.
u32 CRender::lewd_hide_static_tris(u32 alt, u32 ib, const u32* offsets, const u32* counts, u32 n)
{
	xr_vector<ID3DIndexBuffer*>& _IB = alt ? xIB : nIB;
	if (ib >= _IB.size() || !_IB[ib] || !offsets || !counts) return 0;
	// zero indices for the longest run (no static container: a static xr_vector freed at exit corrupted the heap)
	u32 most = 0;
	for (u32 i = 0; i < n; i++) most = _max(most, counts[i] * 3);
	if (!most) return 0;
	u16* zeros = xr_alloc<u16>(most);
	ZeroMemory(zeros, most * sizeof(u16));
	u32 hidden = 0;
	for (u32 i = 0; i < n; i++)
	{
		u32 idx = counts[i] * 3;
		if (!idx) continue;
		D3D11_BOX b;
		b.left = offsets[i] * 2; b.right = (offsets[i] + idx) * 2;
		b.top = 0; b.bottom = 1; b.front = 0; b.back = 1;
		HW.pContext->UpdateSubresource(_IB[ib], 0, &b, zeros, 0, 0);
		hidden += counts[i];
	}
	xr_free(zeros);
	return hidden;
}

u32 CRender::lewd_hide_occluders(const Fobb& box)
{
	return HOM.lewd_hide_box(box);
}

// LEWD: without its roof a house with its own (indoor) sector made the engine put a camera above it into that sector:
// the ray down finds the floor, so only what is seen through the house's doors and windows was drawn (no trees, no ground).
u32 CRender::lewd_open_sectors(const Fobb& box)
{
	CSector* outdoor = 0;
	float best = 0;
	for (u32 s = 0; s < Sectors.size(); s++)
	{
		CSector* S = (CSector*)Sectors[s];
		if (!S->root()) continue;
		float vol = S->root()->vis.box.getvolume();
		if (vol > best) { best = vol; outdoor = S; }
	}
	if (!outdoor) return 0;
	g_lewd_open_sectors.outdoor = outdoor; // also without an indoor sector: for objects that have no sector
	// world AABB of the OBB (rotate.i/j/k = box axes)
	const Fmatrix33& R = box.m_rotate;
	const Fvector& h = box.m_halfsize;
	Fvector e;
	e.set(_abs(R.i.x) * h.x + _abs(R.j.x) * h.y + _abs(R.k.x) * h.z,
	      _abs(R.i.y) * h.x + _abs(R.j.y) * h.y + _abs(R.k.y) * h.z,
	      _abs(R.i.z) * h.x + _abs(R.j.z) * h.y + _abs(R.k.z) * h.z);
	Fbox B;
	B.min.sub(box.m_translate, e);
	B.max.add(box.m_translate, e);
	for (u32 s = 0; s < Sectors.size(); s++)
	{
		CSector* S = (CSector*)Sectors[s];
		if (S == outdoor || !S->root()) continue;
		if (S->root()->vis.box.intersect(B)) g_lewd_open_sectors.open_sector(S, outdoor);
	}
	return (u32)g_lewd_open_sectors.open.size();
}

u32 CRender::lewd_close_sectors()
{
	u32 n = g_lewd_open_sectors.close_all();
	if (n) vLastCameraPos.set(flt_max, flt_max, flt_max);    // a still camera must find its sector again
	return n;
}

// LEWD: trees and MU objects (wrecks) are instances that share one mesh range in level.geom, so hiding their index
// range would hide every copy. Instead the instance visual gets a flag its Render() checks. A LOD visual whose
// children are all gone stops drawing its far billboard too.
u32 CRender::lewd_hide_visuals(const u32* ids, u32 n)
{
	u32 hidden = 0;
	for (u32 i = 0; i < n; i++)
	{
		if (ids[i] >= Visuals.size() || !Visuals[ids[i]]) continue;
		dxRender_Visual* V = Visuals[ids[i]];
		if (V->Type != MT_TREE_ST && V->Type != MT_TREE_PM) continue;
		FTreeVisual* T = (FTreeVisual*)V;
		if (!T->lewd_gone) { T->lewd_gone = true; hidden++; }
	}
	if (!hidden) return 0;
	for (dxRender_Visual* V : Visuals)
	{
		if (!V || V->Type != MT_LOD) continue;
		FLOD* L = (FLOD*)V;
		if (L->lewd_gone || L->children.empty()) continue;
		bool all = true;
		for (auto C0 : L->children)
		{
			dxRender_Visual* C = (dxRender_Visual*)C0;
			if (!C || (C->Type != MT_TREE_ST && C->Type != MT_TREE_PM) || !((FTreeVisual*)C)->lewd_gone) { all = false; break; }
		}
		if (all) L->lewd_gone = true;
	}
	return hidden;
}

// LEWD regrow: the original indices of the runs come back from the level file (no CPU copy is kept after load)
u32 CRender::lewd_unhide_static_tris(u32 alt, u32 ib, const u32* offsets, const u32* counts, u32 n)
{
	xr_vector<ID3DIndexBuffer*>& _IB = alt ? xIB : nIB;
	if (ib >= _IB.size() || !_IB[ib] || !offsets || !counts || !n) return 0;
	CStreamReader* geom = FS.rs_open("$level$", alt ? "level.geomx" : "level.geom");
	if (!geom) return 0;
	u32 restored = 0;
	CStreamReader* fs = geom->open_chunk(fsL_IB);
	if (fs)
	{
		u32 count = fs->r_u32();
		for (u32 i = 0; i < count && i < ib; i++)
		{
			u32 c = fs->r_u32();
			fs->advance((int)(c * 2));
		}
		u32 icount = fs->r_u32();
		u32 base = fs->tell();
		u32 most = 0;
		for (u32 i = 0; i < n; i++) most = _max(most, counts[i] * 3);
		u16* buf = most ? xr_alloc<u16>(most) : 0;
		for (u32 i = 0; buf && i < n; i++)
		{
			u32 idx = counts[i] * 3;
			if (!idx || offsets[i] + idx > icount) continue;
			fs->seek((int)(base + offsets[i] * 2));
			fs->r(buf, idx * 2);
			D3D11_BOX b;
			b.left = offsets[i] * 2; b.right = (offsets[i] + idx) * 2;
			b.top = 0; b.bottom = 1; b.front = 0; b.back = 1;
			HW.pContext->UpdateSubresource(_IB[ib], 0, &b, buf, 0, 0);
			restored += counts[i];
		}
		if (buf) xr_free(buf);
		fs->close();
	}
	FS.r_close(geom);
	return restored;
}

u32 CRender::lewd_unhide_occluders(const Fobb& box)
{
	return HOM.lewd_unhide_box(box);
}

u32 CRender::lewd_unhide_visuals(const u32* ids, u32 n)
{
	u32 back = 0;
	for (u32 i = 0; i < n; i++)
	{
		if (ids[i] >= Visuals.size() || !Visuals[ids[i]]) continue;
		dxRender_Visual* V = Visuals[ids[i]];
		if (V->Type != MT_TREE_ST && V->Type != MT_TREE_PM) continue;
		FTreeVisual* T = (FTreeVisual*)V;
		if (T->lewd_gone) { T->lewd_gone = false; back++; }
	}
	if (!back) return 0;
	for (dxRender_Visual* V : Visuals)          // a LOD with a child back draws again
	{
		if (!V || V->Type != MT_LOD) continue;
		FLOD* L = (FLOD*)V;
		if (!L->lewd_gone) continue;
		for (auto C0 : L->children)
		{
			dxRender_Visual* C = (dxRender_Visual*)C0;
			if (C && (C->Type == MT_TREE_ST || C->Type == MT_TREE_PM) && !((FTreeVisual*)C)->lewd_gone) { L->lewd_gone = false; break; }
		}
	}
	return back;
}

// LEWD rubble bake: merged rigid meshes of resting pieces (xrRender/FSkinned.cpp)
void* lewd_bake_begin(const Fvector& origin);
void lewd_bake_add(void* state, IRenderVisual* const* visuals, const Fmatrix* xforms, u32 n);
u32 lewd_bake_flush(void* state, u32 max_meshes);
dxRender_Visual* lewd_bake_end(void* state, u32* info, bool abort);

u32 CRender::lewd_bake_flush(void* state, u32 max_meshes) { return ::lewd_bake_flush(state, max_meshes); }

void* CRender::lewd_bake_begin(const Fvector& origin) { return ::lewd_bake_begin(origin); }

void CRender::lewd_bake_add(void* state, IRenderVisual* const* visuals, const Fmatrix* xforms, u32 n)
{
	::lewd_bake_add(state, visuals, xforms, n);
}

IRenderVisual* CRender::lewd_bake_end(void* state, u32* info, bool abort) { return ::lewd_bake_end(state, info, abort); }
