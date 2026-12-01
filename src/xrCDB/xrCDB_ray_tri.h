#pragma once
// LEWD: the CDB ray/triangle test (Moller-Trumbore), moved out of ray_collider::_tri so the OPCODE path and the
// Embree path (lewd_embree.cpp) run the exact same arithmetic. Body unchanged from the original _tri.

namespace CDB
{
	template <bool bCull>
	ICF bool ray_tri_exact(const Fvector& ray_pos, const Fvector& ray_dir, const Fvector& p0, const Fvector& p1,
	                       const Fvector& p2, float& u, float& v, float& range)
	{
		Fvector edge1, edge2, tvec, pvec, qvec;
		float det, inv_det;

		// find vectors for two edges sharing vert0
		edge1.sub(p1, p0);
		edge2.sub(p2, p0);
		// begin calculating determinant - also used to calculate U parameter
		// if determinant is near zero, ray lies in plane of triangle
		pvec.crossproduct(ray_dir, edge2);
		det = edge1.dotproduct(pvec);
		if (bCull)
		{
			if (det < EPS) return false;
			tvec.sub(ray_pos, p0); // calculate distance from vert0 to ray origin
			u = tvec.dotproduct(pvec); // calculate U parameter and test bounds
			if (u < 0.f || u > det) return false;
			qvec.crossproduct(tvec, edge1); // prepare to test V parameter
			v = ray_dir.dotproduct(qvec); // calculate V parameter and test bounds
			if (v < 0.f || u + v > det) return false;
			range = edge2.dotproduct(qvec); // calculate t, scale parameters, ray intersects triangle
			inv_det = 1.0f / det;
			range *= inv_det;
			u *= inv_det;
			v *= inv_det;
		}
		else
		{
			if (det > -EPS && det < EPS) return false;
			inv_det = 1.0f / det;
			tvec.sub(ray_pos, p0); // calculate distance from vert0 to ray origin
			u = tvec.dotproduct(pvec) * inv_det; // calculate U parameter and test bounds
			if (u < 0.0f || u > 1.0f) return false;
			qvec.crossproduct(tvec, edge1); // prepare to test V parameter
			v = ray_dir.dotproduct(qvec) * inv_det; // calculate V parameter and test bounds
			if (v < 0.0f || u + v > 1.0f) return false;
			range = edge2.dotproduct(qvec) * inv_det; // calculate t, ray intersects triangle
		}
		return true;
	}
}
