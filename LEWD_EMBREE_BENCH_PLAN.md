# LEWD EMBREE bench plan (branch feat/embree-raycast)

Goal: prove that `lewd_embree_rq 1` gives the SAME static ray results as the OPCODE collider and measure what it
saves. Nothing here is run yet; the branch is code only.

## What is switched

- Only the level static model (`CObjectSpace::Static`). Dynamic objects, sector/portal models, sound models keep
  the OPCODE path.
- `OPT_ONLYNEAREST` (RayPick, RayQuery static steps, ground probes) -> `rtcIntersect1`.
- `OPT_ONLYFIRST` (RayTest visibility) -> `rtcOccluded1` (any hit, as before; which tri is free).
- All-hits mode -> OPCODE (fallback, counted in `fallbacks`).
- Scene = one native Embree triangle geometry on the CDB model's shared buffers (primID = CDB tri id), ROBUST,
  build quality MEDIUM.
- An argument filter runs `CDB::ray_tri_exact` (the OPCODE path's own test, incl. OPT_CULL) on every candidate.
  The nearest hit is re-tested exactly (range/u/v bit-identical), then a second short query over
  `[t - eps, t + eps]` (eps = 1e-4 * t + 1e-4) collects every exact-passing tri and keeps the smallest range with the
  old strict-< rule. If Embree's hit fails the exact test, that ray goes to OPCODE (`exact_rejects`).
- Remaining expected difference: exact ties (two tris at the same range, e.g. a ray through a shared edge) may pick
  a different id because traversal order differs, and a tri that the old test accepts but Embree's watertight test
  never reports (edge-on hits). `lewd_embree_ab` reports ties separately; anything else shows as a mismatch.

## Prerequisites

1. Build Release (headers are in the repo). The DLLs come from `H:\ai_modding\engine\thirdparty\embree\4.5.0\bin`
   (`python tools/fetch_embree.py` if missing); check the post-build message and that `embree4.dll`, `tbb12.dll`,
   `tbbmalloc.dll` are next to the exe.
2. In the log after loading a level with `lewd_embree_rq 1`:
   `* LEWD EMBREE: embree4.dll loaded` and
   `* LEWD EMBREE: static BVH built: N tris, V verts, X ms, Embree memory Y MB (Z B/tri), bounds [...]`.
   Note N, X, Y for each level (build time + memory, see risks).

## A. Random static rays (console)

`lewd_embree_ab N [seed]` builds the scene if needed, fires N rays (start uniform in the level AABB, every 4th ray
straight down from the top, ranges 0.5-5 / 5-100 / 100-1000 m, flags cycling NEAREST|CULL, NEAREST, FIRST) through
both paths. Each path is timed in its own pass over the same rays.

Runs (each on the salt flat test level and on one big vanilla level, e.g. Zaton or Jupiter):

| Run | Command | Expect |
| --- | --- | --- |
| A1 | `lewd_embree_ab 100000 1` | `mismatches nearest 0 (exact ties 0..few)`, `first hit/no-hit 0`, `hits old == hits new` |
| A2 | `lewd_embree_ab 100000 2` | same |
| A3 | `lewd_embree_ab 1000000 3` | same; ms per 10k for both paths (main number for the speed-up) |

Any nearest mismatch that is not a tie: the first 8 are logged with ray origin/dir; replay them with
`lewd_embree_ab_ray` (below) and inspect. Expected sources: a tri that the OPCODE box pruning missed (old bug) or
Embree box rounding (should be covered by ROBUST + padded bounds).

Record: ms per 10k rays old vs Embree, per level.

## B. AW ram ray set (Lua)

The AW vehicle ram / ground rays are the real workload. In the bench script, log each ray the AW code fires
(start, dir, range, flags) for 60 s of driving into walls/props on the salt flat village, then replay them:

```lua
local mism = 0
for _, r in ipairs(rays) do
  local t = lewd_embree_ab_ray(r.p, r.d, r.range, r.flags) -- flags: 1 cull, 2 first, 4 nearest
  if t.handled and not t.match then
    mism = mism + 1
    printf("ram ray %d: old %d %.6f new %d %.6f", _, t.old_id, t.old_range, t.new_id, t.new_range)
  end
end
```

Expect `mism == 0`. Rays with `handled == false` are all-hits queries (fallback) and are fine.

## C. Live frame time (salt flat village)

Same spawn, same camera path (`.xrdemo` or the bench's fixed route), 3 runs each, alternating:

1. `lewd_embree_rq 0`, `lewd_embree_stats_reset()`, run 60 s, record p50 / p95 frame ms and `lewd_embree_stats()`.
2. `lewd_embree_rq 1`, reset, run 60 s, record the same.

With the cvar at 0 the engine does no timing at all (zero overhead), so `lewd_embree_stats()` only fills in run 2:
`rays_embree` / `ms_embree` (answered by Embree) and `rays_old` / `fallbacks` / `exact_rejects` (went to OPCODE).
Ray counts per second times the A3 old-vs-new ms per 10k gives the per-frame ray budget saved; p50 frame shows
whether it matters at all. Also run once with a
squad fight (many AI visibility RayTests) since that is where static rays pile up.

Pass criteria: A and B zero non-tie mismatches; C no p95 regression; Embree ms per 10k clearly below OPCODE (if not,
keep the cvar off and park the branch).

## Follow-ups if the numbers are good

- Drop the near-tie window pass if A/B shows it never changes a result (it is a second, short traversal per
  nearest ray).
- `RTC_BUILD_QUALITY_HIGH` vs MEDIUM (build time vs ray speed).
- Packet queries (rtcIntersect4/8) for batched AI visibility checks.
