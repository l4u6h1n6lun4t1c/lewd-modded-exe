// xrCDB.cpp : Defines the entry point for the DLL application.
//

#include "stdafx.h"
#pragma hdrstop

#include "xrCDB.h"
#include "lewd_embree.h"
#include "profiler.h"

#ifdef USE_ARENA_ALLOCATOR
static const u32	s_arena_size = (128+16)*1024*1024;
static char			s_fake_array[s_arena_size];
//doug_lea_allocator	g_collision_allocator( s_fake_array, s_arena_size, "collision" );
#endif // #ifdef USE_ARENA_ALLOCATOR

namespace Opcode
{
#	include "OPC_TreeBuilders.h"
} // namespace Opcode

using namespace CDB;
using namespace Opcode;

//BOOL APIENTRY DllMain( HANDLE hModule, 
BOOL DllMainIgnore1(HANDLE hModule,
                    u32 ul_reason_for_call,
                    LPVOID lpReserved
)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		break;
	}
	return TRUE;
}

// Model building
MODEL::MODEL()
#ifdef PROFILE_CRITICAL_SECTIONS
	:cs(MUTEX_PROFILE_ID(MODEL))
#endif // PROFILE_CRITICAL_SECTIONS
{
	tree = 0;
	lewd_embree = 0;
	tris = 0;
	tris_count = 0;
	verts = 0;
	verts_count = 0;
	status = S_INIT;
}

MODEL::~MODEL()
{
	syncronize(); // maybe model still in building
	lewd_embree_detach(this); // LEWD EMBREE: release the scene before the verts/tris it was built from
	status = S_INIT;
	CDELETE(tree);
	CFREE(tris);
	tris_count = 0;
	CFREE(verts);
	verts_count = 0;
}

struct BTHREAD_params
{
	MODEL* M;
	Fvector* V;
	int Vcnt;
	TRI* T;
	int Tcnt;
	build_callback* BC;
	void* BCP;
};

void MODEL::build_thread(void* params)
{
	PROF_EVENT(PROF_CAT(Physics));

	_initialize_cpu_thread();
	FPU::m64r();
	BTHREAD_params P = *((BTHREAD_params*)params);
	P.M->cs.Enter();
	P.M->build_internal(P.V, P.Vcnt, P.T, P.Tcnt, P.BC, P.BCP);
	P.M->status = S_READY;
	P.M->cs.Leave();
	//Msg						("* xrCDB: cform build completed, memory usage: %d K",P.M->memory()/1024);
}

void MODEL::build(Fvector* V, int Vcnt, TRI* T, int Tcnt, build_callback* bc, void* bcp)
{
	R_ASSERT(S_INIT == status);
	R_ASSERT((Vcnt>=4)&&(Tcnt>=2));

	_initialize_cpu_thread();
#ifdef _EDITOR
	build_internal				(V,Vcnt,T,Tcnt,bc,bcp);
#else
	if (!strstr(Core.Params, "-mt_cdb"))
	{
		build_internal(V, Vcnt, T, Tcnt, bc, bcp);
		status = S_READY;
	}
	else
	{
		BTHREAD_params P = {this, V, Vcnt, T, Tcnt, bc, bcp};
		thread_spawn(build_thread, "CDB-construction", 0, &P);
		while (S_INIT == status)
		{
			if (status != S_INIT)
				break;
			Sleep(5);
		}
	}
#endif
}

void MODEL::build_internal(Fvector* V, int Vcnt, TRI* T, int Tcnt, build_callback* bc, void* bcp)
{
	PROF_EVENT(PROF_CAT(Physics));

	// verts
	verts_count = Vcnt;
	// LEWD EMBREE: one spare vertex at the end. The Embree scene shares this buffer (lewd_embree.cpp) and Embree
	// reads the last vertex with a 16-byte load, so the buffer must stay readable 4 bytes past verts_count.
	verts = CALLOC(Fvector, verts_count + 1);
	CopyMemory(verts, V, verts_count*sizeof(Fvector));
	verts[verts_count].set(0.f, 0.f, 0.f);

	// tris
	tris_count = Tcnt;
	tris = CALLOC(TRI, tris_count);
	CopyMemory(tris, T, tris_count*sizeof(TRI));

	// callback
	if (bc) bc(verts, Vcnt, tris, Tcnt, bcp);

	// Release data pointers
	status = S_BUILD;

	// Allocate temporary "OPCODE" tris + convert tris to 'pointer' form
	u32* temp_tris = CALLOC(u32, tris_count*3);
	if (0 == temp_tris)
	{
		CFREE(verts);
		CFREE(tris);
		return;
	}
	u32* temp_ptr = temp_tris;
	for (int i = 0; i < tris_count; i++)
	{
		*temp_ptr++ = tris[i].verts[0];
		*temp_ptr++ = tris[i].verts[1];
		*temp_ptr++ = tris[i].verts[2];
	}

	// Build a non quantized no-leaf tree
	OPCODECREATE OPCC;
	OPCC.NbTris = tris_count;
	OPCC.NbVerts = verts_count;
	OPCC.Tris = (unsigned*)temp_tris;
	OPCC.Verts = (Point*)verts;
	OPCC.Rules = SPLIT_COMPLETE | SPLIT_SPLATTERPOINTS | SPLIT_GEOMCENTER;
	OPCC.NoLeaf = true;
	OPCC.Quantized = false;
	// if (Memory.debug_mode) OPCC.KeepOriginal = true;

	tree = CNEW(OPCODE_Model)();
	if (!tree->Build(OPCC))
	{
		CFREE(verts);
		CFREE(tris);
		CFREE(temp_tris);
		return;
	};

	// Free temporary tris
	CFREE(temp_tris);
	return;
}

u32 MODEL::memory()
{
	if (S_BUILD == status)
	{
		Msg("! xrCDB: model still isn't ready");
		return 0;
	}
	u32 V = verts_count * sizeof(Fvector);
	u32 T = tris_count * sizeof(TRI);
	return tree->GetUsedBytes() + V + T + sizeof(*this) + sizeof(*tree);
}

// This is the constructor of a class that has been exported.
// see xrCDB.h for the class definition
COLLIDER::COLLIDER()
{
	ray_mode = 0;
	box_mode = 0;
	frustum_mode = 0;
}

COLLIDER::~COLLIDER()
{
	r_free();
}

RESULT& COLLIDER::r_add()
{
	rd.push_back(RESULT());
	return rd.back();
}

void COLLIDER::r_free()
{
	rd.clear_and_free();
}


// LEWD destructible level geometry (see xrCDB.h)
namespace CDB
{
	const TRI* lewd_hidden_base[2] = {0, 0};
	u32 lewd_hidden_count[2] = {0, 0};
	u8* lewd_hidden_bits[2] = {0, 0};

	bool lewd_hide_tri(const TRI* base, u32 count, u32 id)
	{
		if (!base || id >= count) return false;
		int s = -1;
		for (int i = 0; i < 2; i++) if (lewd_hidden_base[i] == base) { s = i; break; }
		if (s < 0)
		{
			for (int i = 0; i < 2; i++) if (!lewd_hidden_base[i]) { s = i; break; }
			if (s < 0) return false;
			lewd_hidden_bits[s] = xr_alloc<u8>(count);
			ZeroMemory(lewd_hidden_bits[s], count);
			lewd_hidden_count[s] = count;
			lewd_hidden_base[s] = base;
		}
		lewd_hidden_bits[s][id] = 1;
		return true;
	}

	bool lewd_unhide_tri(const TRI* base, u32 count, u32 id)
	{
		if (!base || id >= count) return false;
		for (int i = 0; i < 2; i++)
			if (lewd_hidden_base[i] == base && lewd_hidden_bits[i] && id < lewd_hidden_count[i])
			{
				lewd_hidden_bits[i][id] = 0;
				return true;
			}
		return false;
	}

	void lewd_hidden_reset()
	{
		for (int i = 0; i < 2; i++)
		{
			if (lewd_hidden_bits[i]) xr_free(lewd_hidden_bits[i]);
			lewd_hidden_bits[i] = 0; lewd_hidden_base[i] = 0; lewd_hidden_count[i] = 0;
		}
	}
}
