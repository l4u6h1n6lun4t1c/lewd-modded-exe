// SkeletonX.cpp: implementation of the CSkeletonX class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#pragma warning(disable:4995)
#include <d3dx9.h>
#pragma warning(default:4995)

#include "../../xrEngine/fmesh.h"
#include "../../xrCPU_Pipe/xrCPU_Pipe.h"
#include "FSkinned.h"
#include "SkeletonX.h"

#include "../xrRenderDX10/dx10BufferUtils.h"

#include "../../xrEngine/EnnumerateVertices.h"
//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
static shared_str sbones_array;

#pragma pack(push,1)
float u_P(s16 v)
{
	return float(v) / (32767.f / 12.f);
}

s16 q_P(float v)
{
	int _v = clampr(iFloor(v * (32767.f / 12.f)), -32768, 32767);
	return s16(_v);
}

u8 q_N(float v)
{
	int _v = clampr(iFloor((v + 1.f) * 127.5f), 0, 255);
	return u8(_v);
}

s16 q_tc(float v)
{
	int _v = clampr(iFloor(v * (32767.f / 16.f)), -32768, 32767);
	return s16(_v);
}
#ifdef _DEBUG
float errN	(Fvector3 v, u8* qv)
{
	Fvector3	uv;	
	uv.set		(float(qv[0]),float(qv[1]),float(qv[2])).div(255.f).mul(2.f).sub(1.f);
	uv.normalize();
	return		v.dotproduct(uv);
}
#else
float errN(Fvector3 v, u8* qv) { return 0; }
#endif

static D3DVERTEXELEMENT9 dwDecl_01W [] = // 36bytes
{
	{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, // P : 2 : -12..+12
	{0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0}, // N, w=index(RC, 0..1) : 1 : -1..+1
	{0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0}, // T : 1 : -1..+1
	{0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0}, // B : 1 : -1..+1
	{0, 28, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, // tc : 1 : -16..+16
	D3DDECL_END()
};

struct vertHW_1W
{
	float _P [4];
	u32 _N_I;
	u32 _T;
	u32 _B;
	float _tc [2];

	void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index)
	{
		N.normalize_safe();
		T.normalize_safe();
		B.normalize_safe();
		_P[0] = P.x;
		_P[1] = P.y;
		_P[2] = P.z;
		_P[3] = 1.f;
		_N_I = color_rgba(q_N(N.x), q_N(N.y), q_N(N.z), u8(index));
		_T = color_rgba(q_N(T.x), q_N(T.y), q_N(T.z), 0);
		_B = color_rgba(q_N(B.x), q_N(B.y), q_N(B.z), 0);
		_tc[0] = tc.x;
		_tc[1] = tc.y;
	}

	u16 get_bone() const
	{
		return (u16)color_get_A(_N_I) / 3;
	}

	void get_pos_bones(Fvector& p, CKinematics* Parent) const
	{
		const Fmatrix& xform = Parent->LL_GetBoneInstance(get_bone()).mRenderTransform;
		get_pos(p);
		xform.transform_tiny(p);
	}

	void get_pos(Fvector& p) const
	{
		p.x = _P[0];
		p.y = _P[1];
		p.z = _P[2];
	}
};

static D3DVERTEXELEMENT9 dwDecl_2W [] = // 44bytes
{
	{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, // p : 2 : -12..+12
	{0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
	// n.xyz, w=weight : 1 : -1..+1, w=0..1
	{0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0}, // T : 1 : -1..+1
	{0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0}, // B : 1 : -1..+1
	{0, 28, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
	// : xy(tc), zw(indices): 2	: -16..+16, zw[0..32767]
	D3DDECL_END()
};

struct vertHW_2W
{
	float _P [4];
	u32 _N_w;
	u32 _T;
	u32 _B;
	float _tc_i [4];

	void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, float w)
	{
		N.normalize_safe();
		T.normalize_safe();
		B.normalize_safe();
		_P[0] = P.x;
		_P[1] = P.y;
		_P[2] = P.z;
		_P[3] = 1.f;
		_N_w = color_rgba(q_N(N.x), q_N(N.y), q_N(N.z), u8(clampr(iFloor(w * 255.f + .5f), 0, 255)));
		_T = color_rgba(q_N(T.x), q_N(T.y), q_N(T.z), 0);
		_B = color_rgba(q_N(B.x), q_N(B.y), q_N(B.z), 0);
		_tc_i[0] = tc.x;
		_tc_i[1] = tc.y;
		_tc_i[2] = s16(index0);
		_tc_i[3] = s16(index1);
	}

	float get_weight() const
	{
		return float(color_get_A(_N_w)) / 255.f;
	}

	u16 get_bone(u16 w) const
	{
		return (u16)_tc_i[w + 2] / 3;
	}

	void get_pos(Fvector& p) const
	{
		p.x = _P[0];
		p.y = _P[1];
		p.z = _P[2];
	}

	void get_pos_bones(Fvector& p, CKinematics* Parent) const
	{
		Fvector P0, P1;
		Fmatrix& xform0 = Parent->LL_GetBoneInstance(get_bone(0)).mRenderTransform;
		Fmatrix& xform1 = Parent->LL_GetBoneInstance(get_bone(1)).mRenderTransform;
		get_pos(P0);
		xform0.transform_tiny(P0);
		get_pos(P1);
		xform1.transform_tiny(P1);
		p.lerp(P0, P1, get_weight());
	}
};

static D3DVERTEXELEMENT9 dwDecl_3W [] = // 44bytes
{
	{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, // : p					: 2	: -12..+12
	{0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
	// : n.xyz, w = weight0	: 1	:  -1..+1, w=0..1
	{0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
	// : T.xyz, w = weight1	: 1	:  -1..+1, w=0..1
	{0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
	// : B.xyz,	w = index2	: 1	:  -1..+1, w=0..255
	{0, 28, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
	// : xy(tc), zw(indices): 2	: -16..+16, zw[0..32767]
	D3DDECL_END()
};

struct vertHW_3W
{
	float _P [4];
	u32 _N_w;
	u32 _T_w;
	u32 _B_i;
	float _tc_i [4];

	void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, int index2,
	         float w0, float w1)
	{
		N.normalize_safe();
		T.normalize_safe();
		B.normalize_safe();
		_P[0] = P.x;
		_P[1] = P.y;
		_P[2] = P.z;
		_P[3] = 1.f;
		_N_w = color_rgba(q_N(N.x), q_N(N.y), q_N(N.z), u8(clampr(iFloor(w0 * 255.f + .5f), 0, 255)));
		_T_w = color_rgba(q_N(T.x), q_N(T.y), q_N(T.z), u8(clampr(iFloor(w1 * 255.f + .5f), 0, 255)));
		_B_i = color_rgba(q_N(B.x), q_N(B.y), q_N(B.z), u8(index2));
		_tc_i[0] = tc.x;
		_tc_i[1] = tc.y;
		_tc_i[2] = s16(index0);
		_tc_i[3] = s16(index1);
	}

	float get_weight0() const
	{
		return float(color_get_A(_N_w)) / 255.f;
	}

	float get_weight1() const
	{
		return float(color_get_A(_T_w)) / 255.f;
	}

	u16 get_bone(u16 w) const
	{
		switch (w)
		{
		case 0:
		case 1:
			return (u16)_tc_i[w + 2] / 3;
		case 2:
			return (u16)color_get_A(_B_i) / 3;
		}
		R_ASSERT(0);
		return 0;
	}

	void get_pos(Fvector& p) const
	{
		p.x = _P[0];
		p.y = _P[1];
		p.z = _P[2];
	}

	void get_pos_bones(Fvector& p, CKinematics* Parent) const
	{
		Fvector P0, P1, P2;
		Fmatrix& xform0 = Parent->LL_GetBoneInstance(get_bone(0)).mRenderTransform;
		Fmatrix& xform1 = Parent->LL_GetBoneInstance(get_bone(1)).mRenderTransform;
		Fmatrix& xform2 = Parent->LL_GetBoneInstance(get_bone(2)).mRenderTransform;
		get_pos(P0);
		xform0.transform_tiny(P0);
		get_pos(P1);
		xform1.transform_tiny(P1);
		get_pos(P2);
		xform2.transform_tiny(P2);
		float w0 = get_weight0();
		float w1 = get_weight1();
		P0.mul(w0);
		P1.mul(w1);
		P2.mul(1 - w0 - w1);
		p = P0;
		p.add(P1);
		p.add(P2);
	}
};

static D3DVERTEXELEMENT9 dwDecl_4W [] = // 40bytes
{
	{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0}, // : p					: 2	: -12..+12
	{0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
	// : n.xyz, w = weight0	: 1	:  -1..+1, w=0..1
	{0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
	// : T.xyz, w = weight1	: 1	:  -1..+1, w=0..1
	{0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
	// : B.xyz,	w = weight2	: 1	:  -1..+1, w=0..1
	{0, 28, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0}, // : xy(tc)				: 2	: -16..+16
	{0, 36, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1}, // : indices			: 1	:  0..255
	D3DDECL_END()
};

struct vertHW_4W
{
	float _P [4];
	u32 _N_w;
	u32 _T_w;
	u32 _B_w;
	float _tc [2];
	u32 _i;

	void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, int index2,
	         int index3, float w0, float w1, float w2)
	{
		N.normalize_safe();
		T.normalize_safe();
		B.normalize_safe();
		_P[0] = P.x;
		_P[1] = P.y;
		_P[2] = P.z;
		_P[3] = 1;
		_N_w = color_rgba(q_N(N.x), q_N(N.y), q_N(N.z), u8(clampr(iFloor(w0 * 255.f + .5f), 0, 255)));
		_T_w = color_rgba(q_N(T.x), q_N(T.y), q_N(T.z), u8(clampr(iFloor(w1 * 255.f + .5f), 0, 255)));
		_B_w = color_rgba(q_N(B.x), q_N(B.y), q_N(B.z), u8(clampr(iFloor(w2 * 255.f + .5f), 0, 255)));
		_tc[0] = tc.x;
		_tc[1] = tc.y;
		_i = color_rgba(u8(index0), u8(index1), u8(index2), u8(index3));
	}

	float get_weight0() const
	{
		return float(color_get_A(_N_w)) / 255.f;
	}

	float get_weight1() const
	{
		return float(color_get_A(_T_w)) / 255.f;
	}

	float get_weight2() const
	{
		return float(color_get_A(_B_w)) / 255.f;
	}

	u16 get_bone(u16 w) const
	{
		switch (w)
		{
		case 0:
			return (u16)color_get_R(_i) / 3;
		case 1:
			return (u16)color_get_G(_i) / 3;
		case 2:
			return (u16)color_get_B(_i) / 3;
		case 3:
			return (u16)color_get_A(_i) / 3;
		}
		R_ASSERT(0);
		return 0;
	}

	void get_pos(Fvector& p) const
	{
		p.x = _P[0];
		p.y = _P[1];
		p.z = _P[2];
	}

	void get_pos_bones(Fvector& p, CKinematics* Parent) const
	{
		Fvector P[4];
		for (u16 i = 0; i < 4; ++i)
		{
			Fmatrix& xform = Parent->LL_GetBoneInstance(get_bone(i)).mRenderTransform;
			get_pos(P[i]);
			xform.transform_tiny(P[i]);
		}

		float w[3];
		w[0] = get_weight0();
		w[1] = get_weight1();
		w[2] = get_weight2();

		for (int j = 0; j < 3; ++j)
			P[j].mul(w[j]);
		P[3].mul(1 - w[0] - w[1] - w[2]);

		p = P[0];
		for (int k = 1; k < 4; ++k)
			p.add(P[k]);
	}
};

#pragma pack(pop)

//////////////////////////////////////////////////////////////////////
// Body Part
//////////////////////////////////////////////////////////////////////
void CSkeletonX_PM::Copy(dxRender_Visual* V)
{
	inherited1::Copy(V);
	CSkeletonX_PM* X = (CSkeletonX_PM*)(V);
	_Copy((CSkeletonX*)X);
}

void CSkeletonX_ST::Copy(dxRender_Visual* P)
{
	inherited1::Copy(P);
	CSkeletonX_ST* X = (CSkeletonX_ST*)P;
	_Copy((CSkeletonX*)X);
}

//////////////////////////////////////////////////////////////////////
void CSkeletonX_PM::Render(float LOD)
{
	int lod_id = inherited1::last_lod;
	if (LOD >= 0.f)
	{
		clamp(LOD, 0.f, 1.f);
		lod_id = iFloor((1.f - LOD) * float(nSWI.count - 1) + 0.5f);
		inherited1::last_lod = lod_id;
	}
	VERIFY(lod_id>=0 && lod_id<int(nSWI.count));
	FSlideWindow& SW = nSWI.sw[lod_id];
	_Render(rm_geom, SW.num_verts, SW.offset, SW.num_tris);
}

void CSkeletonX_ST::Render(float LOD)
{
	_Render(rm_geom, vCount, 0, dwPrimitives);
}

//////////////////////////////////////////////////////////////////////
void CSkeletonX_PM::Release()
{
	inherited1::Release();
}

void CSkeletonX_ST::Release()
{
	inherited1::Release();
}

//////////////////////////////////////////////////////////////////////
void CSkeletonX_PM::Load(const char* N, IReader* data, u32 dwFlags)
{
	_Load(N, data, vCount);
	void* _verts_ = data->pointer();
	inherited1::Load(N, data, dwFlags | VLOAD_NOVERTICES);
	Engine.External.SetSkinningMode();
#if defined(USE_DX10) || defined(USE_DX11)
	_DuplicateIndices(N, data);
#endif	//	USE_DX10
	vBase = 0;
	_Load_hw(*this, _verts_);
}

void CSkeletonX_ST::Load(const char* N, IReader* data, u32 dwFlags)
{
	_Load(N, data, vCount);
	void* _verts_ = data->pointer();
	inherited1::Load(N, data, dwFlags | VLOAD_NOVERTICES);
	Engine.External.SetSkinningMode();
#if defined(USE_DX10) || defined(USE_DX11)
	_DuplicateIndices(N, data);
#endif	//	USE_DX10
	vBase = 0;
	_Load_hw(*this, _verts_);
}

#if defined(USE_DX10) || defined(USE_DX11)

void CSkeletonX_ext::_Load_hw(Fvisual& V, void* _verts_)
{
	// Create HW VB in case this is possible
//	BOOL	bSoft				= HW.Caps.geometry.bSoftware;
	//	u32		dwUsage				= /*D3DUSAGE_WRITEONLY |*/ (bSoft?D3DUSAGE_SOFTWAREPROCESSING:0);	// VB may be read by wallmarks code
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
		//Msg					("skinning: software");
		V.rm_geom.create(vertRenderFVF, RCache.Vertex.Buffer(), V.p_rm_Indices);
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B:
		{
			{
				//	Back up vertex data since we can't read vertex buffer in DX10
				u32 size = V.vCount * sizeof(vertBoned1W);
				u32 crc = crc32(_verts_, size);
				Vertices1W.create(crc, V.vCount, (vertBoned1W*)_verts_);
			}

			u32 vStride = D3DXGetDeclVertexSize(dwDecl_01W, 0);
			VERIFY(vStride==sizeof(vertHW_1W));
			//			BYTE*	bytes		= 0;
			VERIFY(NULL==V.p_rm_Vertices);

			//R_CHK				(HW.pDevice->CreateVertexBuffer(V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
//R_CHK				(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
//vertHW_1W*		dst	= (vertHW_1W*)bytes;
//vertBoned1W*	src = (vertBoned1W*)_verts_;
//for (u32 it=0; it<V.vCount; it++)	{
//Fvector2	uv; uv.set(src->u,src->v);
//dst->set	(src->P,src->N,src->T,src->B,uv,src->matrix*3);
//dst++; src++;
//}
//V.p_rm_Vertices->Unlock	();

			//	TODO: DX10: Check for memory fragmentation
			vertHW_1W* dstOriginal = xr_alloc<vertHW_1W>(V.vCount);
			vertHW_1W* dst = dstOriginal;
			vertBoned1W* src = (vertBoned1W*)_verts_;
			for (u32 it = 0; it < V.vCount; it++)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, src->matrix * 3);
				dst++;
				src++;
			}
			//R_CHK				(HW.pDevice->CreateVertexBuffer(V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
			R_CHK(dx10BufferUtils::CreateVertexBuffer (&V.p_rm_Vertices, dstOriginal, V.vCount*vStride));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			xr_free(dstOriginal);

			V.rm_geom.create(dwDecl_01W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_2B:
		{
			{
				//	Back up vertex data since we can't read vertex buffer in DX10
				u32 size = V.vCount * sizeof(vertBoned2W);
				u32 crc = crc32(_verts_, size);
				Vertices2W.create(crc, V.vCount, (vertBoned2W*)_verts_);
			}

			u32 vStride = D3DXGetDeclVertexSize(dwDecl_2W, 0);
			VERIFY(vStride==sizeof(vertHW_2W));
			//			BYTE* bytes			= 0;
			VERIFY(NULL==V.p_rm_Vertices);

			//R_CHK				(HW.pDevice->CreateVertexBuffer(V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
//R_CHK				(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
//vertHW_2W* dst		= (vertHW_2W*)bytes;
//vertBoned2W* src	= (vertBoned2W*)_verts_;

//for (u32 it=0; it<V.vCount; ++it)	
//{
//	Fvector2	uv; uv.set(src->u,src->v);
//	dst->set	(src->P,src->N,src->T,src->B,uv,int(src->matrix0)*3,int(src->matrix1)*3,src->w);
//	dst++;		src++;
//}
//V.p_rm_Vertices->Unlock	();

			//	TODO: DX10: Check for memory fragmentation
			vertHW_2W* dstOriginal = xr_alloc<vertHW_2W>(V.vCount);
			vertHW_2W* dst = dstOriginal;
			vertBoned2W* src = (vertBoned2W*)_verts_;
			for (u32 it = 0; it < V.vCount; it++)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->matrix0) * 3, int(src->matrix1) * 3, src->w);
				dst++;
				src++;
			}
			R_CHK(dx10BufferUtils::CreateVertexBuffer (&V.p_rm_Vertices, dstOriginal, V.vCount*vStride));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			xr_free(dstOriginal);

			V.rm_geom.create(dwDecl_2W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_3B:
		{
			{
				//	Back up vertex data since we can't read vertex buffer in DX10
				u32 size = V.vCount * sizeof(vertBoned3W);
				u32 crc = crc32(_verts_, size);
				Vertices3W.create(crc, V.vCount, (vertBoned3W*)_verts_);
			}

			u32 vStride = D3DXGetDeclVertexSize(dwDecl_3W, 0);
			VERIFY(vStride==sizeof(vertHW_3W));
			//			BYTE*	bytes			= 0;
			VERIFY(NULL==V.p_rm_Vertices);

			//R_CHK					(HW.pDevice->CreateVertexBuffer(V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
//R_CHK					(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
//vertHW_3W* dst			= (vertHW_3W*)bytes;
//vertBoned3W* src		= (vertBoned3W*)_verts_;

//for (u32 it=0; it<V.vCount; ++it)	
//{
//	Fvector2	uv; uv.set(src->u,src->v);
//	dst->set	(src->P,src->N,src->T,src->B,uv,int(src->m[0])*3,int(src->m[1])*3,int(src->m[2])*3,src->w[0],src->w[1]);
//	dst++;		
//	src++;
//}
//V.p_rm_Vertices->Unlock	();

			//	TODO: DX10: Check for memory fragmentation
			vertHW_3W* dstOriginal = xr_alloc<vertHW_3W>(V.vCount);
			vertHW_3W* dst = dstOriginal;
			vertBoned3W* src = (vertBoned3W*)_verts_;
			for (u32 it = 0; it < V.vCount; it++)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3,
				         src->w[0], src->w[1]);
				dst++;
				src++;
			}
			R_CHK(dx10BufferUtils::CreateVertexBuffer (&V.p_rm_Vertices, dstOriginal, V.vCount*vStride));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			xr_free(dstOriginal);

			V.rm_geom.create(dwDecl_3W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_4B:
		{
			{
				//	Back up vertex data since we can't read vertex buffer in DX10
				u32 size = V.vCount * sizeof(vertBoned4W);
				u32 crc = crc32(_verts_, size);
				Vertices4W.create(crc, V.vCount, (vertBoned4W*)_verts_);
			}

			u32 vStride = D3DXGetDeclVertexSize(dwDecl_4W, 0);
			VERIFY(vStride==sizeof(vertHW_4W));
			//			BYTE*	bytes			= 0;
			VERIFY(NULL==V.p_rm_Vertices);

			//R_CHK					(HW.pDevice->CreateVertexBuffer(V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
//R_CHK					(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
//vertHW_4W* dst			= (vertHW_4W*)bytes;
//vertBoned4W* src		= (vertBoned4W*)_verts_;

//for (u32 it=0; it<V.vCount; ++it)
//{
//	Fvector2	uv; uv.set(src->u,src->v);
//	dst->set	(src->P,src->N,src->T,src->B,uv,int(src->m[0])*3,int(src->m[1])*3,int(src->m[2])*3,int(src->m[3])*3,src->w[0],src->w[1],src->w[2]);
//	dst++;		
//	src++;
//}
//V.p_rm_Vertices->Unlock	();

			//	TODO: DX10: Check for memory fragmentation
			vertHW_4W* dstOriginal = xr_alloc<vertHW_4W>(V.vCount);
			vertHW_4W* dst = dstOriginal;
			vertBoned4W* src = (vertBoned4W*)_verts_;
			for (u32 it = 0; it < V.vCount; it++)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3,
				         int(src->m[3]) * 3, src->w[0], src->w[1], src->w[2]);
				dst++;
				src++;
			}
			R_CHK(dx10BufferUtils::CreateVertexBuffer (&V.p_rm_Vertices, dstOriginal, V.vCount*vStride));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			xr_free(dstOriginal);

			V.rm_geom.create(dwDecl_4W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	}
}

#else	//	USE_DX10

void CSkeletonX_ext::_Load_hw(Fvisual& V, void* _verts_)
{
	// Create HW VB in case this is possible
	BOOL bSoft = HW.Caps.geometry.bSoftware;
	u32 dwUsage = /*D3DUSAGE_WRITEONLY |*/ (bSoft ? D3DUSAGE_SOFTWAREPROCESSING : 0);
	// VB may be read by wallmarks code
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
		//Msg					("skinning: software");
		V.rm_geom.create(vertRenderFVF, RCache.Vertex.Buffer(), V.p_rm_Indices);
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B:
		{
			u32 vStride = D3DXGetDeclVertexSize(dwDecl_01W, 0);
			VERIFY(vStride==sizeof(vertHW_1W));
			BYTE* bytes = 0;
			VERIFY(NULL==V.p_rm_Vertices);
			R_CHK(HW.pDevice->CreateVertexBuffer (V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			R_CHK(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
			vertHW_1W* dst = (vertHW_1W*)bytes;
			vertBoned1W* src = (vertBoned1W*)_verts_;
			for (u32 it = 0; it < V.vCount; it++)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, src->matrix * 3);
				dst++;
				src++;
			}
			V.p_rm_Vertices->Unlock();
			V.rm_geom.create(dwDecl_01W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_2B:
		{
			u32 vStride = D3DXGetDeclVertexSize(dwDecl_2W, 0);
			VERIFY(vStride==sizeof(vertHW_2W));
			BYTE* bytes = 0;
			VERIFY(NULL==V.p_rm_Vertices);
			R_CHK(HW.pDevice->CreateVertexBuffer (V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			R_CHK(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
			vertHW_2W* dst = (vertHW_2W*)bytes;
			vertBoned2W* src = (vertBoned2W*)_verts_;

			for (u32 it = 0; it < V.vCount; ++it)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->matrix0) * 3, int(src->matrix1) * 3, src->w);
				dst++;
				src++;
			}
			V.p_rm_Vertices->Unlock();
			V.rm_geom.create(dwDecl_2W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_3B:
		{
			u32 vStride = D3DXGetDeclVertexSize(dwDecl_3W, 0);
			VERIFY(vStride==sizeof(vertHW_3W));
			BYTE* bytes = 0;
			VERIFY(NULL==V.p_rm_Vertices);
			R_CHK(HW.pDevice->CreateVertexBuffer (V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			R_CHK(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
			vertHW_3W* dst = (vertHW_3W*)bytes;
			vertBoned3W* src = (vertBoned3W*)_verts_;

			for (u32 it = 0; it < V.vCount; ++it)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3,
				         src->w[0], src->w[1]);
				dst++;
				src++;
			}
			V.p_rm_Vertices->Unlock();
			V.rm_geom.create(dwDecl_3W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	case RM_SKINNING_4B:
		{
			u32 vStride = D3DXGetDeclVertexSize(dwDecl_4W, 0);
			VERIFY(vStride==sizeof(vertHW_4W));
			BYTE* bytes = 0;
			VERIFY(NULL==V.p_rm_Vertices);
			R_CHK(HW.pDevice->CreateVertexBuffer (V.vCount*vStride,dwUsage,0,D3DPOOL_MANAGED,&V.p_rm_Vertices,0));
			HW.stats_manager.increment_stats_vb(V.p_rm_Vertices);
			R_CHK(V.p_rm_Vertices->Lock(0,0,(void**)&bytes,0));
			vertHW_4W* dst = (vertHW_4W*)bytes;
			vertBoned4W* src = (vertBoned4W*)_verts_;

			for (u32 it = 0; it < V.vCount; ++it)
			{
				Fvector2 uv;
				uv.set(src->u, src->v);
				dst->set(src->P, src->N, src->T, src->B, uv, int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3,
				         int(src->m[3]) * 3, src->w[0], src->w[1], src->w[2]);
				dst++;
				src++;
			}
			V.p_rm_Vertices->Unlock();
			V.rm_geom.create(dwDecl_4W, V.p_rm_Vertices, V.p_rm_Indices);
		}
		break;
	}
}
#endif	//	USE_DX10

//-----------------------------------------------------------------------------------------------------
// Wallmarks
//-----------------------------------------------------------------------------------------------------
#include "cl_intersect.h"

#ifdef	DEBUG

template	< typename vertex_type >
static void verify_vertex( const vertex_type& v, const Fvisual* V, const CKinematics *Parent, u32 iBase, u32 iCount, const u16 *indices, u32 vertex_idx, u32 idx )
{
	VERIFY(Parent);
#ifndef _EDITOR
	for( u8 i =0; i<vertex_type::bones_count; ++i )
		if( v.get_bone_id(i) >= Parent->LL_BoneCount() )
		{
			Msg( "v.get_bone_id(i): %d, Parent->LL_BoneCount() %d ", v.get_bone_id(i), Parent->LL_BoneCount() );
			Msg( "&v: %p, &V: %p, indices: %p", &v, V, indices );
			Msg( " iBase: %d, iCount: %d, V->iBase %d, V->iCount %d, V->vBase: %d,  V->vCount  %d, vertex_idx: %d, idx: %d", iBase, iCount, V->iBase, V->iCount, V->vBase, V->vCount, vertex_idx, idx  );
			Msg( " v.P: %s , v.N: %s, v.T: %s, v.B: %s", get_string( v.P ).c_str(),get_string(  v.N ).c_str(),get_string(  v.T ).c_str(),get_string(  v.B  ).c_str());
			Msg( "Parent->dbg_name: %s ", Parent->dbg_name.c_str() );
			xrLogger::FlushLog();
			FATAL( "v.get_bone_id(i) >= Parent->LL_BoneCount()" );
		}
#endif
}
#endif

void CSkeletonX_ext::_CollectBoneFaces(Fvisual* V, u32 iBase, u32 iCount)
{
	u16* indices = 0;

#if defined(USE_DX10) || defined(USE_DX11)
	indices = *m_Indices;
#else	//	USE_DX10
	R_CHK(V->p_rm_Indices->Lock(0,V->dwPrimitives*3,(void**)&indices,D3DLOCK_READONLY));
#endif	//	USE_DX10

	indices += iBase;

#if !defined(USE_DX10) && !defined(USE_DX11)	//	Don't use hardware buffers in DX10 since we can't read them
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
#endif	//	USE_DX10
		{
			if (*Vertices1W)
			{
				vertBoned1W* vertices = *Vertices1W;
				for (u32 idx = 0; idx < iCount; idx++)
				{
					vertBoned1W& v = vertices[V->vBase + indices[idx]];
#ifdef		DEBUG
					verify_vertex( v,  V, Parent, iBase, iCount, indices, V->vBase+indices[idx], idx );
#endif
					CBoneData& BD = Parent->LL_GetData((u16)v.matrix);
					BD.AppendFace(ChildIDX, (u16)(idx / 3));
				}
			}
			else if (*Vertices2W)
			{
				vertBoned2W* vertices = *Vertices2W;
				for (u32 idx = 0; idx < iCount; ++idx)
				{
					vertBoned2W& v = vertices[V->vBase + indices[idx]];
#ifdef		DEBUG
					verify_vertex( v,  V, Parent, iBase, iCount, indices, V->vBase+indices[idx], idx );
#endif
					CBoneData& BD0 = Parent->LL_GetData((u16)v.matrix0);
					BD0.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD1 = Parent->LL_GetData((u16)v.matrix1);
					BD1.AppendFace(ChildIDX, (u16)(idx / 3));
				}
			}
			else if (*Vertices3W)
			{
				vertBoned3W* vertices = *Vertices3W;
				for (u32 idx = 0; idx < iCount; ++idx)
				{
					vertBoned3W& v = vertices[V->vBase + indices[idx]];
#ifdef		DEBUG
					verify_vertex( v,  V, Parent, iBase, iCount, indices, V->vBase+indices[idx], idx );
#endif
					CBoneData& BD0 = Parent->LL_GetData((u16)v.m[0]);
					BD0.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD1 = Parent->LL_GetData((u16)v.m[1]);
					BD1.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD2 = Parent->LL_GetData((u16)v.m[2]);
					BD2.AppendFace(ChildIDX, (u16)(idx / 3));
				}
			}
			else if (*Vertices4W)
			{
				vertBoned4W* vertices = *Vertices4W;
				for (u32 idx = 0; idx < iCount; ++idx)
				{
					vertBoned4W& v = vertices[V->vBase + indices[idx]];
#ifdef		DEBUG
					verify_vertex( v,  V, Parent, iBase, iCount, indices, V->vBase+indices[idx], idx );
#endif
					CBoneData& BD0 = Parent->LL_GetData((u16)v.m[0]);
					BD0.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD1 = Parent->LL_GetData((u16)v.m[1]);
					BD1.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD2 = Parent->LL_GetData((u16)v.m[2]);
					BD2.AppendFace(ChildIDX, (u16)(idx / 3));
					CBoneData& BD3 = Parent->LL_GetData((u16)v.m[3]);
					BD3.AppendFace(ChildIDX, (u16)(idx / 3));
				}
			}
			else
				R_ASSERT2(0, "not implemented yet");
		}

#if !defined(USE_DX10) && !defined(USE_DX11)	//	Don't use hardware buffers in DX10 since we can't read them
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B:
		{
			vertHW_1W* vertices = 0;
			R_CHK(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
			for (u32 idx = 0; idx < iCount; idx++)
			{
				vertHW_1W& v = vertices[indices[idx]];
				CBoneData& BD = Parent->LL_GetData(v.get_bone());
				BD.AppendFace(ChildIDX, (u16)(idx / 3));
			}
			V->p_rm_Vertices->Unlock();
		}
		break;
	case RM_SKINNING_2B:
		{
			vertHW_2W* vertices = 0;
			R_CHK(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));

			for (u32 idx = 0; idx < iCount; idx++)
			{
				vertHW_2W& v = vertices[indices[idx]];
				CBoneData& BD0 = Parent->LL_GetData(v.get_bone(0));
				BD0.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD1 = Parent->LL_GetData(v.get_bone(1));
				BD1.AppendFace(ChildIDX, (u16)(idx / 3));
			}
			R_CHK(V->p_rm_Vertices->Unlock());
		}
		break;
	case RM_SKINNING_3B:
		{
			vertHW_3W* vertices = 0;
			R_CHK(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));

			for (u32 idx = 0; idx < iCount; idx++)
			{
				vertHW_3W& v = vertices[indices[idx]];
				CBoneData& BD0 = Parent->LL_GetData(v.get_bone(0));
				BD0.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD1 = Parent->LL_GetData(v.get_bone(1));
				BD1.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD2 = Parent->LL_GetData(v.get_bone(2));
				BD2.AppendFace(ChildIDX, (u16)(idx / 3));
			}
			R_CHK(V->p_rm_Vertices->Unlock());
		}
		break;
	case RM_SKINNING_4B:
		{
			vertHW_4W* vertices = 0;
			R_CHK(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));

			for (u32 idx = 0; idx < iCount; idx++)
			{
				vertHW_4W& v = vertices[indices[idx]];
				CBoneData& BD0 = Parent->LL_GetData(v.get_bone(0));
				BD0.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD1 = Parent->LL_GetData(v.get_bone(1));
				BD1.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD2 = Parent->LL_GetData(v.get_bone(2));
				BD2.AppendFace(ChildIDX, (u16)(idx / 3));
				CBoneData& BD3 = Parent->LL_GetData(v.get_bone(3));
				BD3.AppendFace(ChildIDX, (u16)(idx / 3));
			}
			R_CHK(V->p_rm_Vertices->Unlock());
		}
		break;
	}
	R_CHK(V->p_rm_Indices->Unlock());
#endif	//USE_DX10	//	Don't use hardware buffers in DX10 since we can't read them
}

void CSkeletonX_ST::AfterLoad(CKinematics* parent, u16 child_idx)
{
	inherited2::AfterLoad(parent, child_idx);
	inherited2::_CollectBoneFaces(this, iBase, iCount);
}

void CSkeletonX_PM::AfterLoad(CKinematics* parent, u16 child_idx)
{
	inherited2::AfterLoad(parent, child_idx);
	FSlideWindow& SW = nSWI.sw[0]; // max LOD
	inherited2::_CollectBoneFaces(this, iBase + SW.offset, SW.num_tris * 3);
}

template <typename T>
IC void get_pos_bones(const T& v, Fvector& p, CKinematics* Parent)
{
	v.get_pos_bones(p, Parent);
}

BOOL CSkeletonX_ext::_PickBoneHW1W(IKinematics::pick_result& r, float dist, const Fvector& S, const Fvector& D,
                                   Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	return pick_bone<vertHW_1W>(Parent, r, dist, S, D, V, indices, faces);
}

BOOL CSkeletonX_ext::_PickBoneHW2W(IKinematics::pick_result& r, float dist, const Fvector& S, const Fvector& D,
                                   Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	return pick_bone<vertHW_2W>(Parent, r, dist, S, D, V, indices, faces);
}

BOOL CSkeletonX_ext::_PickBoneHW3W(IKinematics::pick_result& r, float dist, const Fvector& S, const Fvector& D,
                                   Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	return pick_bone<vertHW_3W>(Parent, r, dist, S, D, V, indices, faces);
}

BOOL CSkeletonX_ext::_PickBoneHW4W(IKinematics::pick_result& r, float dist, const Fvector& S, const Fvector& D,
                                   Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	return pick_bone<vertHW_4W>(Parent, r, dist, S, D, V, indices, faces);
}

/*
BOOL CSkeletonX_ext::_PickBoneHW1W		(Fvector& normal, float& dist, const Fvector& S, const Fvector& D, Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_1W* vertices;
	CHK_DX				(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
	bool intersect		= FALSE;
	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++){
			vertHW_1W& vert			= vertices[indices[idx+k]];
			vert.get_pos_bones(p[k],Parent);
		}
		float u,v,range	= flt_max;
		if (CDB::TestRayTri(S,D,p,u,v,range,true)&&(range<dist)){
			normal.mknormal(p[0],p[1],p[2]);
			dist		= range;
			intersect	= TRUE;
		}
	}
	CHK_DX				(V->p_rm_Vertices->Unlock());
	return intersect;
}
BOOL CSkeletonX_ext::_PickBoneHW2W		(Fvector& normal, float& dist, const Fvector& S, const Fvector& D, Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_2W*			vertices;
	CHK_DX				(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
	bool intersect		= FALSE;

	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++)
		{
			vertHW_2W& vert			= vertices[indices[idx+k]];
			vert.get_pos_bones(p[k],Parent);
		}
		float u,v,range	= flt_max;
		if (CDB::TestRayTri(S,D,p,u,v,range,true)&&(range<dist)){
			normal.mknormal(p[0],p[1],p[2]);
			dist		= range;
			intersect	= TRUE;
		}
	}
	CHK_DX				(V->p_rm_Vertices->Unlock());
	return intersect;
}

BOOL CSkeletonX_ext::_PickBoneHW3W(Fvector& normal, float& dist, const Fvector& S, const Fvector& D, Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_3W*			vertices;
	CHK_DX				(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
	bool intersect		= FALSE;

	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++){
			vertHW_3W& vert			= vertices[indices[idx+k]];
			vert.get_pos_bones		(p[k],Parent);
		}

		float u,v,range	= flt_max;
		if (CDB::TestRayTri(S,D,p,u,v,range,true)&&(range<dist)){
			normal.mknormal(p[0],p[1],p[2]);
			dist		= range;
			intersect	= TRUE;
		}
	}
	CHK_DX				(V->p_rm_Vertices->Unlock());
	return				intersect;
}

BOOL CSkeletonX_ext::_PickBoneHW4W(Fvector& normal, float& dist, const Fvector& S, const Fvector& D, Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_4W*			vertices;
	CHK_DX				(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
	bool intersect		= FALSE;

	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++)
		{
			vertHW_4W& vert			= vertices[indices[idx+k]];
			vert.get_pos_bones		(p[k],Parent);
		}

		float u,v,range	= flt_max;
		if (CDB::TestRayTri(S,D,p,u,v,range,true)&&(range<dist))
		{
			normal.mknormal(p[0],p[1],p[2]);
			dist		= range;
			intersect	= TRUE;
		}
	}
	CHK_DX				(V->p_rm_Vertices->Unlock());
	return				intersect;
}
*/

BOOL CSkeletonX_ext::_PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                               Fvisual* V, u16 bone_id, u32 iBase, u32 iCount)
{
	VERIFY(Parent && (ChildIDX!=u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	BOOL result = FALSE;
	u16* indices = 0;
#if defined(USE_DX10) || defined(USE_DX11)
	indices = *m_Indices;
#else	//	USE_DX10
	CHK_DX(V->p_rm_Indices->Lock(0,V->dwPrimitives*3,(void**)&indices,D3DLOCK_READONLY));
	// fill vertices
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
#endif	//	USE_DX10

		if (*Vertices1W)
			result = _PickBoneSoft1W(r, dist, start, dir, indices + iBase, *faces);
		else if (*Vertices2W)
			result = _PickBoneSoft2W(r, dist, start, dir, indices + iBase, *faces);
		else if (*Vertices3W)
			result = _PickBoneSoft3W(r, dist, start, dir, indices + iBase, *faces);
		else
		{
			VERIFY(!!(*Vertices4W));
			result = _PickBoneSoft4W(r, dist, start, dir, indices + iBase, *faces);
		}

#if !defined(USE_DX10) && !defined(USE_DX11)
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B: result = _PickBoneHW1W(r, dist, start, dir, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_2B: result = _PickBoneHW2W(r, dist, start, dir, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_3B: result = _PickBoneHW3W(r, dist, start, dir, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_4B: result = _PickBoneHW4W(r, dist, start, dir, V, indices + iBase, *faces);
		break;
	default: NODEFAULT;
	}
	CHK_DX(V->p_rm_Indices->Unlock());
#endif	USE_DX10

	return result;
}

BOOL CSkeletonX_ST::PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                             u16 bone_id)
{
	return inherited2::_PickBone(r, dist, start, dir, this, bone_id, iBase, iCount);
}

BOOL CSkeletonX_PM::PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                             u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	return inherited2::_PickBone(r, dist, start, dir, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}


void CSkeletonX_ST::EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id)
{
	inherited2::_EnumBoneVertices(C, this, bone_id, iBase, iCount);
}

void CSkeletonX_PM::EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	inherited2::_EnumBoneVertices(C, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}

#if defined(USE_DX10) || defined(USE_DX11)

void CSkeletonX_ext::_FillVerticesHW1W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	R_ASSERT2(false, "Should use _FillVerticesSoft1W on R3!");
}

void CSkeletonX_ext::_FillVerticesHW2W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	R_ASSERT2(false, "Should use _FillVerticesSoft2W on R3!");
}

void CSkeletonX_ext::_FillVerticesHW3W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	R_ASSERT2(false, "Should use _FillVerticesSoft3W on R3!");
}

void CSkeletonX_ext::_FillVerticesHW4W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	R_ASSERT2(false, "Should use _FillVerticesSoft4W on R3!");
}

#else	//	USE_DX10

void CSkeletonX_ext::_FillVerticesHW1W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_1W* vertices;
	CHK_DX(V->p_rm_Vertices->Lock(V->vBase, V->vCount, (void**)&vertices, D3DLOCK_READONLY));
	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); it++)
	{
		Fvector p[3];
		u32 idx = (*it) * 3;
		CSkeletonWallmark::WMFace F;
		for (u32 k = 0; k < 3; k++)
		{
			vertHW_1W& vert = vertices[indices[idx + k]];
			F.bone_id[k][0] = vert.get_bone();
			F.bone_id[k][1] = F.bone_id[k][0];
			F.bone_id[k][2] = F.bone_id[k][0];
			F.bone_id[k][3] = F.bone_id[k][0];
			F.weight[k][0] = 0.f;
			F.weight[k][1] = 0.f;
			F.weight[k][2] = 0.f;

			const Fmatrix& xform = Parent->LL_GetBoneInstance(F.bone_id[k][0]).mRenderTransform;
			vert.get_pos(F.vert[k]);
			xform.transform_tiny(p[k], F.vert[k]);
		}
		Fvector test_normal;
		test_normal.mknormal(p[0], p[1], p[2]);
		float cosa = test_normal.dotproduct(normal);
		if (cosa < EPS)
			continue;
		if (CDB::TestSphereTri(wm.ContactPoint(), size, p))
		{
			Fvector UV;
			for (u32 k = 0; k < 3; k++)
			{
				Fvector2& uv = F.uv[k];
				view.transform_tiny(UV, p[k]);
				uv.x = (1 + UV.x) * .5f;
				uv.y = (1 - UV.y) * .5f;
			}
			wm.m_Faces.push_back(F);
		}
	}
	CHK_DX(V->p_rm_Vertices->Unlock());
}

void CSkeletonX_ext::_FillVerticesHW2W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_2W* vertices;
	CHK_DX(V->p_rm_Vertices->Lock(V->vBase, V->vCount, (void**)&vertices, D3DLOCK_READONLY));

	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); ++it)
	{
		Fvector p[3];
		u32 idx = (*it) * 3;
		CSkeletonWallmark::WMFace F;

		for (u32 k = 0; k < 3; k++)
		{
			Fvector P0, P1;

			vertHW_2W& vert = vertices[indices[idx + k]];
			F.bone_id[k][0] = vert.get_bone(0);
			F.bone_id[k][1] = vert.get_bone(1);
			F.bone_id[k][2] = F.bone_id[k][1];
			F.bone_id[k][3] = F.bone_id[k][1];
			F.weight[k][0] = vert.get_weight();
			F.weight[k][1] = 0.f;
			F.weight[k][2] = 0.f;

			Fmatrix& xform0 = Parent->LL_GetBoneInstance(F.bone_id[k][0]).mRenderTransform;
			Fmatrix& xform1 = Parent->LL_GetBoneInstance(F.bone_id[k][1]).mRenderTransform;
			vert.get_pos(F.vert[k]);
			xform0.transform_tiny(P0, F.vert[k]);
			xform1.transform_tiny(P1, F.vert[k]);
			p[k].lerp(P0, P1, F.weight[k][0]);
		}
		Fvector test_normal;
		test_normal.mknormal(p[0], p[1], p[2]);
		float cosa = test_normal.dotproduct(normal);
		if (cosa < EPS) continue;

		if (CDB::TestSphereTri(wm.ContactPoint(), size, p))
		{
			Fvector UV;
			for (u32 k = 0; k < 3; k++)
			{
				Fvector2& uv = F.uv[k];
				view.transform_tiny(UV, p[k]);
				uv.x = (1 + UV.x) * .5f;
				uv.y = (1 - UV.y) * .5f;
			}
			wm.m_Faces.push_back(F);
		}
	}
	CHK_DX(V->p_rm_Vertices->Unlock());
}

void CSkeletonX_ext::_FillVerticesHW3W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_3W* vertices;
	CHK_DX(V->p_rm_Vertices->Lock(V->vBase, V->vCount, (void**)&vertices, D3DLOCK_READONLY));

	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); ++it)
	{
		Fvector p[3];
		u32 idx = (*it) * 3;
		CSkeletonWallmark::WMFace F;

		for (u32 k = 0; k < 3; k++)
		{
			vertHW_3W& vert = vertices[indices[idx + k]];
			F.bone_id[k][0] = vert.get_bone(0);
			F.bone_id[k][1] = vert.get_bone(1);
			F.bone_id[k][2] = vert.get_bone(2);
			F.bone_id[k][3] = F.bone_id[k][2];
			F.weight[k][0] = vert.get_weight0();
			F.weight[k][1] = vert.get_weight1();
			F.weight[k][2] = 0.f;
			vert.get_pos(F.vert[k]);
			vert.get_pos_bones(p[k], Parent);
		}
		Fvector test_normal;
		test_normal.mknormal(p[0], p[1], p[2]);
		float cosa = test_normal.dotproduct(normal);
		if (cosa < EPS)
			continue;

		if (CDB::TestSphereTri(wm.ContactPoint(), size, p))
		{
			Fvector UV;
			for (u32 k = 0; k < 3; k++)
			{
				Fvector2& uv = F.uv[k];
				view.transform_tiny(UV, p[k]);
				uv.x = (1 + UV.x) * .5f;
				uv.y = (1 - UV.y) * .5f;
			}
			wm.m_Faces.push_back(F);
		}
	}
	CHK_DX(V->p_rm_Vertices->Unlock());
}

void CSkeletonX_ext::_FillVerticesHW4W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                       Fvisual* V, u16* indices, CBoneData::FacesVec& faces)
{
	vertHW_4W* vertices;
	CHK_DX(V->p_rm_Vertices->Lock(V->vBase, V->vCount, (void**)&vertices, D3DLOCK_READONLY));

	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); ++it)
	{
		Fvector p[3];
		u32 idx = (*it) * 3;
		CSkeletonWallmark::WMFace F;

		for (u32 k = 0; k < 3; k++)
		{
			vertHW_4W& vert = vertices[indices[idx + k]];
			F.bone_id[k][0] = vert.get_bone(0);
			F.bone_id[k][1] = vert.get_bone(1);
			F.bone_id[k][2] = vert.get_bone(2);
			F.bone_id[k][3] = vert.get_bone(3);
			F.weight[k][0] = vert.get_weight0();
			F.weight[k][1] = vert.get_weight1();
			F.weight[k][2] = vert.get_weight2();
			vert.get_pos(F.vert[k]);
			vert.get_pos_bones(p[k], Parent);
		}
		Fvector test_normal;
		test_normal.mknormal(p[0], p[1], p[2]);
		float cosa = test_normal.dotproduct(normal);
		if (cosa < EPS)
			continue;

		if (CDB::TestSphereTri(wm.ContactPoint(), size, p))
		{
			Fvector UV;
			for (u32 k = 0; k < 3; k++)
			{
				Fvector2& uv = F.uv[k];
				view.transform_tiny(UV, p[k]);
				uv.x = (1 + UV.x) * .5f;
				uv.y = (1 - UV.y) * .5f;
			}
			wm.m_Faces.push_back(F);
		}
	}
	CHK_DX(V->p_rm_Vertices->Unlock());
}
#endif	//	USE_DX10


void CSkeletonX_ext::_FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                   Fvisual* V, u16 bone_id, u32 iBase, u32 iCount)
{
	VERIFY(Parent && (ChildIDX != u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	u16* indices = 0;
#if    defined(USE_DX10) || defined(USE_DX11)
	indices = *m_Indices;
#else    //    USE_DX10
	CHK_DX(V->p_rm_Indices->Lock(0, V->dwPrimitives * 3, (void**)&indices, D3DLOCK_READONLY));
	// fill vertices
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
#endif    //    USE_DX10
		if (*Vertices1W) _FillVerticesSoft1W(view, wm, normal, size, indices + iBase, *faces);
		else if (*Vertices2W) _FillVerticesSoft2W(view, wm, normal, size, indices + iBase, *faces);
		else if (*Vertices3W) _FillVerticesSoft3W(view, wm, normal, size, indices + iBase, *faces);
		else
		{
			VERIFY(!!(*Vertices4W));
			_FillVerticesSoft4W(view, wm, normal, size, indices + iBase, *faces);
		}
#if !defined(USE_DX10) && !defined(USE_DX11)
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B: _FillVerticesHW1W(view, wm, normal, size, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_2B: _FillVerticesHW2W(view, wm, normal, size, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_3B: _FillVerticesHW3W(view, wm, normal, size, V, indices + iBase, *faces);
		break;
	case RM_SKINNING_4B: _FillVerticesHW4W(view, wm, normal, size, V, indices + iBase, *faces);
		break;
	}
	CHK_DX(V->p_rm_Indices->Unlock());
#endif    //    USE_DX10
}


void CSkeletonX_ST::FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                 u16 bone_id)
{
	inherited2::_FillVertices(view, wm, normal, size, this, bone_id, iBase, iCount);
}

void CSkeletonX_PM::FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                 u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	inherited2::_FillVertices(view, wm, normal, size, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}


/*
template < typename _Pred >
IC void EnumFaces( _Pred &pred, CBoneData::FacesVec& faces)
{
	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++)
		pred(*it)
}
void CSkeletonX_ext::TEnumBoneVertices	( Vertices1W &verteses, u16 bone_id, u16* indices, CBoneData::FacesVec& faces, SEnumVerticesCallback &C ) const
{
		for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++){
			vertBoned1W& vert		= Vertices1W[indices[idx+k]];
		}}
							
}
void CSkeletonX_ext::TEnumBoneVertices	( Vertices2W &verteses, u16 bone_id, u16* indices, CBoneData::FacesVec& faces, SEnumVerticesCallback &C ) const
{
		for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		for (u32 k=0; k<3; k++){
			Fvector		P0,P1;
			vertBoned2W& vert		= Vertices2W[indices[idx+k]];
		}}
							
}
void CSkeletonX_ext::TEnumBoneVertices	( vertHW_1W &verteses, u16 bone_id, u16* indices, CBoneData::FacesVec& faces, SEnumVerticesCallback &C ) const
{
		for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		CSkeletonWallmark::WMFace F;
		for (u32 k=0; k<3; k++){
			vertHW_1W& vert			= vertices[indices[idx+k]];	
							
}
void CSkeletonX_ext::TEnumBoneVertices	( vertHW_2W &verteses, u16 bone_id, u16* indices, CBoneData::FacesVec& faces, SEnumVerticesCallback &C ) const
{
	for (CBoneData::FacesVecIt it=faces.begin(); it!=faces.end(); it++){
		Fvector			p[3];
		u32 idx			= (*it)*3;
		CSkeletonWallmark::WMFace F;
		for (u32 k=0; k<3; k++){
			Fvector		P0,P1;
			vertHW_2W& vert			= vertices[indices[idx+k]];
			
		}}
							
}
*/


template <typename vertex_buffer_type>
IC void TEnumBoneVertices(vertex_buffer_type vertices, u16* indices, CBoneData::FacesVec& faces,
                          SEnumVerticesCallback& C)
{
	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); it++)
	{
		u32 idx = (*it) * 3;
		for (u32 k = 0; k < 3; k++)
		{
			Fvector P;
			vertices[indices[idx + k]].get_pos(P);
			C(P);
		}
	}
}

void CSkeletonX_ext::_EnumBoneVertices(SEnumVerticesCallback& C, Fvisual* V, u16 bone_id, u32 iBase, u32 iCount) const
{
	VERIFY(Parent && (ChildIDX!=u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	u16* indices = 0;
	//.	R_CHK				(V->pIndices->Lock(iBase,iCount,		(void**)&indices,	D3DLOCK_READONLY));

#if defined(USE_DX10) || defined(USE_DX11)
	VERIFY(*m_Indices);
	indices = *m_Indices;
#else	USE_DX10
	CHK_DX(V->p_rm_Indices->Lock(0,V->dwPrimitives*3,(void**)&indices,D3DLOCK_READONLY));
	// fill vertices
	void* vertices = 0;
	if (RenderMode != RM_SKINNING_SOFT)
		CHK_DX(V->p_rm_Vertices->Lock(V->vBase,V->vCount,(void**)&vertices,D3DLOCK_READONLY));
	switch (RenderMode)
	{
	case RM_SKINNING_SOFT:
#endif	//	USE_DX10
		if (*Vertices1W)
			TEnumBoneVertices(Vertices1W, indices + iBase, *faces, C);
		else if (*Vertices2W)
			TEnumBoneVertices(Vertices2W, indices + iBase, *faces, C);
		else if (*Vertices3W)
			TEnumBoneVertices(Vertices3W, indices + iBase, *faces, C);
		else
		{
			VERIFY(!!(*Vertices4W));
			TEnumBoneVertices(Vertices4W, indices + iBase, *faces, C);
		}
#if !defined(USE_DX10) && !defined(USE_DX11)
		break;
	case RM_SINGLE:
	case RM_SKINNING_1B: TEnumBoneVertices((vertHW_1W*)vertices, indices + iBase, *faces, C);
		break;
	case RM_SKINNING_2B: TEnumBoneVertices((vertHW_2W*)vertices, indices + iBase, *faces, C);
		break;
	case RM_SKINNING_3B: TEnumBoneVertices((vertHW_3W*)vertices, indices + iBase, *faces, C);
		break;
	case RM_SKINNING_4B: TEnumBoneVertices((vertHW_4W*)vertices, indices + iBase, *faces, C);
		break;
	default: NODEFAULT;
	}
	if (RenderMode != RM_SKINNING_SOFT)
		CHK_DX(V->p_rm_Vertices->Unlock());
	CHK_DX(V->p_rm_Indices->Unlock());
#endif	//	USE_DX10
}

//////////////////////////////////////////////////////////////////////
// LEWD rubble bake: resting skinned models merged into rigid meshes, one draw per material. The merged mesh uses the
// same 36-byte vertex as every single-bone model (vertHW_1W / dwDecl_01W) with bone index 0 and the stock shader of
// the pieces compiled for SKIN_0, so it writes the same G-buffer data and takes the same lights as the pieces did.
//////////////////////////////////////////////////////////////////////
#if defined(USE_DX10) || defined(USE_DX11)

bool CSkeletonX_ST::lewd_bake_range(u32& v_count, const u16*& idx, u32& i_count)
{
	if (!*m_Indices)
		return false;
	v_count = vCount;
	idx = *m_Indices;
	i_count = dwPrimitives * 3;
	return i_count <= m_Indices.size();
}

bool CSkeletonX_PM::lewd_bake_range(u32& v_count, const u16*& idx, u32& i_count)
{
	if (!*m_Indices || !nSWI.sw || !nSWI.count)
		return false;
	const FSlideWindow& SW = nSWI.sw[0]; // full detail
	v_count = SW.num_verts;
	idx = *m_Indices + SW.offset;
	i_count = u32(SW.num_tris) * 3;
	return SW.offset + i_count <= m_Indices.size();
}

namespace
{
IC void lewd_bake_vert(vertHW_1W& o, const Fvector& p, const Fvector& n, const Fvector& t, const Fvector& b, float u, float v)
{
	Fvector P = p;
	Fvector2 uv;
	uv.set(u, v);
	o.set(P, n, t, b, uv, 0);
}
}

bool CSkeletonX::lewd_bake_append(const Fmatrix& xf, const Fvector& origin, xr_vector<vertHW_1W>& V, xr_vector<u16>& I)
{
	u32 vc = 0, ic = 0;
	const u16* idx = nullptr;
	if (!Parent || !lewd_bake_range(vc, idx, ic) || !idx || !vc || !ic)
		return false;
	if (V.size() + vc > 65535)
		return false;

	// bone matrices in world space (vertex = xf * mRenderTransform[bone] * P)
	const u16 nb = Parent->LL_BoneCount();
	static thread_local xr_vector<Fmatrix> W;
	W.resize(nb);
	for (u16 b = 0; b < nb; ++b)
		W[b].mul_43(xf, Parent->LL_GetTransform_R(b));

	const u32 v0 = V.size();
	const u32 i0 = I.size();
	V.resize(v0 + vc);
	bool ok = true;

	if (*Vertices1W && Vertices1W.size() >= vc)
	{
		for (u32 k = 0; k < vc && ok; ++k)
		{
			const vertBoned1W& s = Vertices1W[k];
			if (s.matrix >= nb) { ok = false; break; }
			const Fmatrix& M = W[s.matrix];
			Fvector p, n, t, b;
			M.transform_tiny(p, s.P);
			M.transform_dir(n, s.N);
			M.transform_dir(t, s.T);
			M.transform_dir(b, s.B);
			p.sub(origin);
			lewd_bake_vert(V[v0 + k], p, n, t, b, s.u, s.v);
		}
	}
	else if (*Vertices2W && Vertices2W.size() >= vc)
	{
		for (u32 k = 0; k < vc && ok; ++k)
		{
			const vertBoned2W& s = Vertices2W[k];
			if (s.matrix0 >= nb || s.matrix1 >= nb) { ok = false; break; }
			const Fmatrix& M0 = W[s.matrix0];
			const Fmatrix& M1 = W[s.matrix1];
			Fvector p0, p1, n0, n1, t0, t1, b0, b1, p, n, t, b;
			M0.transform_tiny(p0, s.P); M1.transform_tiny(p1, s.P);
			M0.transform_dir(n0, s.N); M1.transform_dir(n1, s.N);
			M0.transform_dir(t0, s.T); M1.transform_dir(t1, s.T);
			M0.transform_dir(b0, s.B); M1.transform_dir(b1, s.B);
			p.lerp(p0, p1, s.w); n.lerp(n0, n1, s.w); t.lerp(t0, t1, s.w); b.lerp(b0, b1, s.w);
			p.sub(origin);
			lewd_bake_vert(V[v0 + k], p, n, t, b, s.u, s.v);
		}
	}
	else if (*Vertices3W && Vertices3W.size() >= vc)
	{
		for (u32 k = 0; k < vc && ok; ++k)
		{
			const vertBoned3W& s = Vertices3W[k];
			const float w[3] = {s.w[0], s.w[1], 1.f - s.w[0] - s.w[1]};
			Fvector p = {0, 0, 0}, n = {0, 0, 0}, t = {0, 0, 0}, b = {0, 0, 0}, tmp;
			for (int j = 0; j < 3 && ok; ++j)
			{
				if (s.m[j] >= nb) { ok = false; break; }
				const Fmatrix& M = W[s.m[j]];
				M.transform_tiny(tmp, s.P); p.mad(tmp, w[j]);
				M.transform_dir(tmp, s.N); n.mad(tmp, w[j]);
				M.transform_dir(tmp, s.T); t.mad(tmp, w[j]);
				M.transform_dir(tmp, s.B); b.mad(tmp, w[j]);
			}
			if (!ok) break;
			p.sub(origin);
			lewd_bake_vert(V[v0 + k], p, n, t, b, s.u, s.v);
		}
	}
	else if (*Vertices4W && Vertices4W.size() >= vc)
	{
		for (u32 k = 0; k < vc && ok; ++k)
		{
			const vertBoned4W& s = Vertices4W[k];
			const float w[4] = {s.w[0], s.w[1], s.w[2], 1.f - s.w[0] - s.w[1] - s.w[2]};
			Fvector p = {0, 0, 0}, n = {0, 0, 0}, t = {0, 0, 0}, b = {0, 0, 0}, tmp;
			for (int j = 0; j < 4 && ok; ++j)
			{
				if (s.m[j] >= nb) { ok = false; break; }
				const Fmatrix& M = W[s.m[j]];
				M.transform_tiny(tmp, s.P); p.mad(tmp, w[j]);
				M.transform_dir(tmp, s.N); n.mad(tmp, w[j]);
				M.transform_dir(tmp, s.T); t.mad(tmp, w[j]);
				M.transform_dir(tmp, s.B); b.mad(tmp, w[j]);
			}
			if (!ok) break;
			p.sub(origin);
			lewd_bake_vert(V[v0 + k], p, n, t, b, s.u, s.v);
		}
	}
	else
		ok = false;

	if (ok)
	{
		I.resize(i0 + ic);
		for (u32 k = 0; k < ic; ++k)
		{
			if (idx[k] >= vc) { ok = false; break; }
			I[i0 + k] = u16(v0 + idx[k]);
		}
	}
	if (!ok)
	{
		V.resize(v0);
		I.resize(i0);
	}
	return ok;
}

namespace
{
// one merged mesh: static, drawn with the world matrix of its batch (set by the render graph)
class FLewdBaked : public Fvisual
{
public:
	virtual void Render(float LOD)
	{
#ifdef USE_DX11
		if (RImplementation.o.ssfx_motionvectors)
		{
			// the mesh does not move: last frame's position is this world matrix under last frame's camera
			Fmatrix wv, wvp;
			wv.mul_43(RCache.xforms.m_v_prev, RCache.xforms.m_w);
			wvp.mul(RCache.xforms.m_p_prev, wv);
			RCache.set_c("m_wvp_prev", wvp);
		}
#endif
		RCache.set_Geometry(rm_geom);
		RCache.Render(D3DPT_TRIANGLELIST, 0, 0, vCount, 0, dwPrimitives);
		RCache.stat.r.s_dynamic.add(vCount);
	}
};

struct SLewdBakeGroup
{
	shared_str shader;
	shared_str texture;
	bool no_shadow = false;
	dxRender_Visual* source = nullptr; // a piece submesh with this material (its shader when it is SKIN_0 too)
	xr_vector<vertHW_1W> V;
	xr_vector<u16> I;
};

FLewdBaked* lewd_bake_mesh(SLewdBakeGroup& g)
{
	if (g.V.empty() || g.I.empty())
		return nullptr;
	FLewdBaked* B = xr_new<FLewdBaked>();
	B->dbg_name = "lewd_rubble_bake";
	B->hud = B->hud_def = false;
	B->skinning = 0;
	B->dbg_shader = B->dbg_shader_def = g.shader;
	B->dbg_texture = B->dbg_texture_def = g.texture;
	if (g.source && g.source->skinning == 0 && g.source->shader._get())
		B->shader = g.source->shader;
	else
	{
		const int prev_skinning = Engine.External.GetSkinningMode();
		B->SetShaderTexture(*g.shader, *g.texture); // compiles the stock shader for SKIN_0
		Engine.External.SetSkinningMode(prev_skinning);
	}
	B->flags.set(IRenderVisualFlags::eNoShadow, g.no_shadow);

	B->vBase = 0;
	B->vCount = g.V.size();
	B->iBase = 0;
	B->iCount = g.I.size();
	B->dwPrimitives = B->iCount / 3;
	R_CHK(dx10BufferUtils::CreateVertexBuffer(&B->p_rm_Vertices, &g.V.front(), B->vCount * sizeof(vertHW_1W)));
	HW.stats_manager.increment_stats_vb(B->p_rm_Vertices);
	R_CHK(dx10BufferUtils::CreateIndexBuffer(&B->p_rm_Indices, &g.I.front(), B->iCount * sizeof(u16)));
	HW.stats_manager.increment_stats_ib(B->p_rm_Indices);
	B->rm_geom.create(dwDecl_01W, B->p_rm_Vertices, B->p_rm_Indices);

	Fbox bb;
	bb.invalidate();
	for (const vertHW_1W& v : g.V)
		bb.modify(Fvector().set(v._P[0], v._P[1], v._P[2]));
	B->vis.box.set(bb);
	bb.getsphere(B->vis.sphere.P, B->vis.sphere.R);
	return B;
}
} // namespace

// A bake is built over several frames: lewd_bake_begin, lewd_bake_add for a few pieces per frame, lewd_bake_end.
// The materials of a cell collect across the calls, so spreading the work does not make more draws.
struct SLewdBakeState
{
	xr_vector<SLewdBakeGroup> groups;
	FHierrarhyVisual* H = nullptr;
	u32 st[4] = {0, 0, 0, 0};
	Fvector origin = {0.f, 0.f, 0.f};

	void flush(SLewdBakeGroup& g)
	{
		if (FLewdBaked* B = lewd_bake_mesh(g))
		{
			if (!H)
			{
				H = xr_new<FHierrarhyVisual>();
				H->Type = MT_HIERRARHY;
				H->dbg_name = "lewd_rubble_bake";
				H->vis.box.invalidate();
			}
			H->children.push_back(B);
			H->vis.box.merge(B->vis.box);
			++st[2];
			st[3] += B->dwPrimitives;
		}
		g.V.clear();
		g.I.clear();
	}

	void add(IRenderVisual* visual, const Fmatrix& xform)
	{
		dxRender_Visual* V = (dxRender_Visual*)visual;
		if (!V || (V->Type != MT_SKELETON_RIGID && V->Type != MT_SKELETON_ANIM))
			return;
		CKinematics* K = (CKinematics*)V;
		xrCriticalSectionGuard guard(&K->UCalc_Mutex);
		for (u32 c = 0; c < K->children.size(); ++c)
		{
			dxRender_Visual* C = (dxRender_Visual*)K->children[c];
			CSkeletonX* X = dynamic_cast<CSkeletonX*>(C);
			++st[0];
			if (!C || !X || !C->shader._get())
			{
				++st[1];
				continue;
			}
			const bool no_shadow = !!C->flags.test(IRenderVisualFlags::eNoShadow);
			SLewdBakeGroup* g = nullptr;
			for (SLewdBakeGroup& it : groups)
				if (it.shader == C->dbg_shader && it.texture == C->dbg_texture && it.no_shadow == no_shadow)
				{
					g = &it;
					break;
				}
			if (!g)
			{
				groups.emplace_back();
				g = &groups.back();
				g->shader = C->dbg_shader;
				g->texture = C->dbg_texture;
				g->no_shadow = no_shadow;
				g->source = C;
				g->V.reserve(4096);
				g->I.reserve(8192);
			}
			u32 vc = 0, ic = 0;
			const u16* idx = nullptr;
			if (!X->lewd_bake_range(vc, idx, ic) || vc > 65535)
			{
				++st[1];
				continue;
			}
			if (g->V.size() + vc > 65535)
				flush(*g); // this material's mesh is full: start the next one
			if (!X->lewd_bake_append(xform, origin, g->V, g->I))
				++st[1];
		}
	}

	// uploads up to n of the meshes collected so far; returns how many still wait
	u32 flush_some(u32 n)
	{
		u32 left = 0;
		for (SLewdBakeGroup& g : groups)
		{
			if (g.V.empty() || g.I.empty())
				continue;
			if (n)
			{
				flush(g);
				--n;
			}
			else
				++left;
		}
		return left;
	}

	dxRender_Visual* end(u32* info)
	{
		for (SLewdBakeGroup& g : groups)
			flush(g);
		groups.clear();
		if (H)
			H->vis.box.getsphere(H->vis.sphere.P, H->vis.sphere.R);
		if (info)
			CopyMemory(info, st, sizeof(st));
		dxRender_Visual* r = H;
		H = nullptr;
		return r;
	}

	~SLewdBakeState()
	{
		if (H)
		{
			IRenderVisual* v = H;
			::Render->model_Delete(v);
		}
	}
};

void* lewd_bake_begin(const Fvector& origin)
{
	SLewdBakeState* S = xr_new<SLewdBakeState>();
	S->origin = origin;
	return S;
}

void lewd_bake_add(void* state, IRenderVisual* const* visuals, const Fmatrix* xforms, u32 n)
{
	SLewdBakeState* S = (SLewdBakeState*)state;
	if (!S)
		return;
	for (u32 i = 0; i < n; ++i)
		S->add(visuals[i], xforms[i]);
}

u32 lewd_bake_flush(void* state, u32 max_meshes)
{
	SLewdBakeState* S = (SLewdBakeState*)state;
	return S ? S->flush_some(max_meshes) : 0;
}

// finishes (or with 'abort' drops) the bake and frees the state
dxRender_Visual* lewd_bake_end(void* state, u32* info, bool abort)
{
	SLewdBakeState* S = (SLewdBakeState*)state;
	if (!S)
		return nullptr;
	dxRender_Visual* r = abort ? nullptr : S->end(info);
	xr_delete(S); // an aborted bake's meshes go with the state
	return r;
}

#else // DX9: index and vertex buffers are not kept on the CPU the same way

void* lewd_bake_begin(const Fvector&) { return nullptr; }
void lewd_bake_add(void*, IRenderVisual* const*, const Fmatrix*, u32) {}
u32 lewd_bake_flush(void*, u32) { return 0; }
dxRender_Visual* lewd_bake_end(void*, u32* info, bool)
{
	if (info)
		info[0] = info[1] = info[2] = info[3] = 0;
	return nullptr;
}

#endif
