#pragma once

// refs
struct FSlideWindowItem;

#include "FBasicVisual.h"

// LEWD B10: "shader/texture list" of every level shader id (filled by the R4 loader; level visuals carry only the id)
extern xr_vector<shared_str> g_lewd_level_shader_names;

class FTreeVisual : public dxRender_Visual, public IRender_Mesh
{
private:
	struct _5color
	{
		Fvector rgb; // - all static lighting
		float hemi; // - hemisphere
		float sun; // - sun
	};

protected:
	_5color c_scale;
	_5color c_bias;
	Fmatrix xform;
	bool lewd_leaf;     // LEWD B10: leaf / bush material (skipped inside a burnt circle -> bare trunk)
	// LEWD B10: leaves of a tree / bush standing in a burnt circle are gone, trunk and branches stay
	IC bool lewd_burnt() const { return lewd_gone || (lewd_leaf && !g_burn_circles.empty() && burn_circles_hit(xform.c.x, xform.c.z)); }
public:
	bool lewd_gone = false;    // LEWD: this level instance was destroyed (level.lewd_static_hide), never drawn again
	virtual void Render(float LOD); // LOD - Level Of Detail  [0.0f - min, 1.0f - max], Ignored
	virtual void Load(LPCSTR N, IReader* data, u32 dwFlags);
	virtual void Copy(dxRender_Visual* pFrom);
	virtual void Release();

	FTreeVisual(void);
	virtual ~FTreeVisual(void);
};

class FTreeVisual_ST : public FTreeVisual
{
	typedef FTreeVisual inherited;
public:
	FTreeVisual_ST(void);
	virtual ~FTreeVisual_ST(void);

	virtual void Render(float LOD); // LOD - Level Of Detail  [0.0f - min, 1.0f - max], Ignored
	virtual void Load(LPCSTR N, IReader* data, u32 dwFlags);
	virtual void Copy(dxRender_Visual* pFrom);
	virtual void Release();
private:
	FTreeVisual_ST(const FTreeVisual_ST& other);
	void operator=(const FTreeVisual_ST& other);
};

class FTreeVisual_PM : public FTreeVisual
{
	typedef FTreeVisual inherited;
private:
	FSlideWindowItem* pSWI;
	u32 last_lod;
public:
	FTreeVisual_PM(void);
	virtual ~FTreeVisual_PM(void);

	virtual void Render(float LOD); // LOD - Level Of Detail  [0.0f - min, 1.0f - max], Ignored
	virtual void Load(LPCSTR N, IReader* data, u32 dwFlags);
	virtual void Copy(dxRender_Visual* pFrom);
	virtual void Release();
private:
	FTreeVisual_PM(const FTreeVisual_PM& other);
	void operator=(const FTreeVisual_PM& other);
};

const int FTreeVisual_tile = 16;
const int FTreeVisual_quant = 32768 / FTreeVisual_tile;
