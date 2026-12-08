// Portal.h: interface for the CPortal class.
//
//////////////////////////////////////////////////////////////////////

#if !defined(_PORTAL_H_)
#define _PORTAL_H_
#pragma once

#include "r__dsgraph_types.h"
class CPortal;
class CSector;
// Connector
class CPortal : public IRender_Portal
{
private:
	svector<Fvector, 8> poly;
	CSector *pFace, *pBack;
public:
	Fplane P;
	Fsphere S;
	Fbox BB;

	void Setup(Fvector* V, int vcnt, CSector* face, CSector* back);

	svector<Fvector, 8>& getPoly() { return poly; }
	CSector* Back() { return pBack; }
	CSector* Front() { return pFace; }
	CSector* getSector(CSector* pFrom) { return pFrom == pFace ? pBack : pFace; }

	CSector* getSectorFacing(const Fvector& V)
	{
		if (P.classify(V) > 0) return pFace;
		else return pBack;
	}

	CSector* getSectorBack(const Fvector& V)
	{
		if (P.classify(V) > 0) return pBack;
		else return pFace;
	}

	float distance(const Fvector& V) { return _abs(P.classify(V)); }
	
};

class dxRender_Visual;
class CDSGraphManager;
// Main 'Sector' class
class CSector : public IRender_Sector
{
protected:
	dxRender_Visual* m_root; // whole geometry of that sector
	xr_vector<CPortal*> m_portals;
public:
	// Main interface
	dxRender_Visual* root() { return m_root; }
	void traverse(CFrustum&& F, CDSGraphManager& DM);
	void load(IReader& fs);

	CSector() { m_root = NULL; }
	virtual ~CSector();
};

// LEWD: indoor sectors of houses that were destroyed (walls / roof hidden by level.lewd_static_hide). They are drawn
// as a part of the outdoor sector: portals no longer limit the view from inside or into them. A traversal that starts
// in an open sector starts in the outdoor sector, and every open sector is seen wherever the outdoor sector is seen.
struct SLewdOpenSectors
{
	CSector* outdoor = nullptr;
	xr_vector<CSector*> open;
	bool is_open(const CSector* S) const
	{
		for (const CSector* O : open) if (O == S) return true;
		return false;
	}
	void open_sector(CSector* S, CSector* outdoor_sector)
	{
		if (!S || !outdoor_sector || S == outdoor_sector || is_open(S)) return;
		outdoor = outdoor_sector;
		open.push_back(S);
	}
	void forget(const CSector* S)      // the sector is destroyed (level unload)
	{
		if (S == outdoor) { outdoor = nullptr; open.clear(); return; }
		for (u32 i = 0; i < open.size(); i++)
			if (open[i] == S) { open.erase(open.begin() + i); return; }
	}
	u32 close_all()                    // every sector is indoor again; returns how many were open
	{
		u32 n = (u32)open.size();
		open.clear(); // outdoor stays: objects without a sector use it until the level is unloaded
		return n;
	}
	bool inner_portal(CPortal* P) const // joins two sectors that are both drawn as outdoor now
	{
		if (!outdoor) return false;
		const CSector* A = P->Front();
		const CSector* B = P->Back();
		return (A == outdoor || is_open(A)) && (B == outdoor || is_open(B));
	}
	CSector* redirect(CSector* S) const { return (outdoor && S && is_open(S)) ? outdoor : S; }
};
extern SLewdOpenSectors g_lewd_open_sectors;

#endif // !defined(AFX_PORTAL_H__1FC2D371_4A19_49EA_BD1E_2D0F8DEBBF15__INCLUDED_)
