# LEWD debris burst (engine feature `debris_burst`)

Visual-only debris: when a tank rams a brick house or a shell hits it, hundreds of small chunks burst out
of the impact point, bounce on the level, settle and shrink away after 3-6 s. No ODE, no game objects,
no net/save state. Meant to sit under dust/spark particles that hide the mesh swap of the breaking house.

## Files

| file | what |
|---|---|
| `src/xrEngine/LewdDebris.h/.cpp` | `CLewdDebris g_lewd_debris`: burst queue, simulation, budget, `[lewd_debris]` settings, cvars |
| `src/xrEngine/IGame_Level.cpp` | `OnFrame` -> `g_lewd_debris.Update(Device.fTimeDelta)` after `Objects.Update`; `~IGame_Level` -> `Clear()` before `Render->level_Unload()` |
| `src/xrEngine/xr_ioc_cmd.cpp` | console: `lewd_debris_*` knobs, `lewd_debris_clear`, `lewd_debris_test [n]` |
| `src/Layers/xrRenderPC_R4/r4_lewd_debris.cpp` | `lewd_debris_render()` (G-buffer pass), `lewd_debris_render_release()` |
| `src/Layers/xrRenderPC_R4/r4_R_render.cpp` | call after `Details->Render()` in both the split and non-split scene paths |
| `src/Layers/xrRenderPC_R4/r4_loader.cpp`, `r4.cpp` | release shaders/geom on `level_Unload` and `destroy` |
| `src/xrGame/level_script.cpp` | Lua module `lewd_debris`, feature flag `debris_burst` |

Only the R4 (DX11) renderer draws chunks. On R1-R3 the simulation runs but nothing is drawn.

## Simulation (main thread)

Per chunk (116 bytes): pos, vel, angular velocity, orientation quaternion, pose of the last frame, support plane, size, age, life,
seed (mesh variant + uv offset), material, flags (plane / sleep / contact), sleep counter.

Each frame (`IGame_Level::OnFrame`, dt = `Device.fTimeDelta`, 0 while paused):
1. queued bursts are spawned (Lua `burst` only queues, under an SRW lock: safe from any thread).
2. dt is clamped to 4/60 s and split into equal substeps <= 1/60 s (1 substep at 60 fps, 2 at 30 fps).
3. per awake chunk:
   - **down ray** (static CDB via `ObjectSpace.RayPick(rqtStatic)`, passable materials such as bushes
     skipped by re-casting) from just above the chunk: gives a support plane (point + triangle normal).
     Chunks with a plane re-cast every `lewd_debris_ray_interval` frames (staggered by index); chunks without
     one (new, or flew over an edge) cast every frame from a separate allowance, so they never fall through.
   - **forward ray** for fast chunks (moving more than half their radius this frame): wall hit = place at
     the hit, reflect with restitution, friction loss, a floor hit also becomes the support plane.
   - substeps: gravity, linear + quadratic air drag (smaller = more drag), quaternion spin integration with
     air spin damping, plane contact with the exact support extent of the oriented box (so chunks rest on
     their faces, not on their centre), bounce (restitution only above 0.6 m/s impact, no micro-bounce),
     Coulomb-like tangential loss, rolling resistance, spin damping, impact tumble (roll axis n x v), and a
     kinematic "settle" that turns the box axis nearest to the normal onto it (resting chunks lie flat).
   - sleep after ~1/3 s of slow contact (|v| < 0.25 m/s): no more rays or integration.
4. chunks die at end of life (shrink to 0 over the last `lewd_debris_fade` s), below the level box, or NaN.
5. budget: a burst that does not fit under `lewd_debris_max` kills sleeping chunks first, then the oldest
   by age/life (one `nth_element` pass).

Spawn: direction uniform on a spherical cap (half angle = spread/2) around `dir`; speed * U(0.35, 1); spawn
point scattered in a sphere of 1.5 * size_max around `pos`, the scatter direction also adds a radial
velocity of speed * U(0.05, 0.25) (the crater throws everywhere a little); sizes biased small (u^3: mostly
small bits, a few big blocks, as in the reference stills); random
orientation; spin 4-22 rad/s scaled by material and inverse size.

Materials are hit/collide only with the **static level** CDB. Dynamic objects (the breaking house pieces,
vehicles, NPCs) are not collided: chunks fly through them. That is by design (cheap, no object queries).

## Rendering (R4)

Chosen: **chunk-local geometry, one bone per chunk (SKIN_1), in the shared dynamic VB/IB (`RCache.Vertex` / `RCache.Index`), drawn
with the stock deferred model shader** inside the G-buffer pass, right after the detail objects.

- shader: `models\model` + the class texture, compiled with `m_skinning = 1`, i.e. the exact vertex layout
  of every rigid single-bone model (36-byte `vertHW_1W`, `dwDecl_01W` in FSkinned.cpp). World matrix =
  identity. So chunks write normal G-buffer data and get sun + shadows *received*, hemi, point/spot lights,
  SSAO, fog, bump maps - no new shaders, works with any shader pack that renders vanilla physics props.
- hemi/sun terms: there is no light track for chunks, so `o_hemi`, `o_sun` and the hemi cube are set from
  `lewd_debris_hemi` / `lewd_debris_sun` (defaults 0.6 / 0.75) before `apply_lmaterial()`. Never black.
- meshes: 8 procedural variants built once (6 jittered boxes, 2 wedges; 6 flat-shaded faces, 24 verts,
  36 indices). Material class aspect stretches them (wood = splinters 2.6 x 0.35 x 0.5, glass = shards
  1 x 0.08 x 0.8, metal = plates, brick/concrete = lumps). UVs = a chunk-sized window of the texture at a
  per-chunk random offset (`tile` = metres per texture repeat).
- culling: draw distance (`lewd_debris_draw_dist`, 150 m) + frustum sphere test per chunk.
- batches: per material, up to 72 chunks per draw (one bone per chunk, the stock `sbones_array` holds 78).
- cull mode NONE while drawing (winding of the procedural meshes does not matter), restored to CCW after.
- motion vectors (SSS `ssfx_motionvectors`): each chunk's pose of the last frame goes into `sbones_array_prev`,
  as CSkeletonX does (before 2026-12-21 only the camera motion was in them: fast chunks looked see-through with TAA);
  world prev = identity, `m_wvp_prev` = P_prev * V_prev.

Why not instancing: the only instanced path in this renderer is the detail-object one (grass), which uses
its own detail shaders and constant arrays (no bump, wind wave, own vertex format). Reusing it would need
new `.vs` files in every shader pack (Anomaly vanilla, SSS, GAMMA, PBR builds). Pre-transforming 2000 x 24
vertices costs less than the shader-compatibility risk. Particles (`CParticlesObject`) are sprite-only.

Not done: chunks do not **cast** shadows (no smap pass hook; sun/spot shadow passes would need the
`SE_R2_SHADOW` element and the same draw in `r2_R_sun.cpp` / `r2_R_lights.cpp`). Small chunks under dust
hide this well; add later if needed.

## Cost estimates (not measured - no build in this session)

| item | estimate |
|---|---|
| integrate 1000 awake chunks, 60 fps (1 substep) | ~0.05-0.1 ms |
| 1000 awake chunks at 30 fps (2 substeps) | ~0.1-0.2 ms |
| CDB rays (static OPCODE ray + ObjectSpace lock, ~1-4 us each) | budget 400 periodic/forward + plane-less: first 0.3-0.5 s of a 1000 burst ~0.5-1.5 ms/frame, then ~333 down rays per 1000 awake / interval 3 = ~0.3-1 ms; 0 once asleep |
| sleeping chunks | age + life check only, ~0 |
| vertex build, 1000 visible chunks (24 verts each, 3 normalizes per vertex) | ~0.2-0.4 ms CPU |
| upload, 1000 visible chunks | 864 KB VB + 72 KB IB |
| draw calls | materials-in-view x ceil(visible / 72): 2000 brick chunks = 28 |
| GPU | 12 tris per chunk, 24 K tris per 2000 chunks: negligible in the G-buffer pass |

The first burst of a material compiles/loads its shader + texture (one hitch, like a first model load).
Warm up at level start with a 1-chunk burst far below the map if that hitch shows.

## Knobs

Console (saved in user.ltx):

| cvar | default | |
|---|---|---|
| `lewd_debris_max` | 2000 | chunk budget (0..20000) |
| `lewd_debris_draw` | 1 | 0 = simulate, do not draw |
| `lewd_debris_draw_dist` | 150 | m |
| `lewd_debris_ray_interval` | 3 | frames between down rays per awake chunk |
| `lewd_debris_ray_budget` | 400 | periodic + forward rays per frame (plane-less chunks get 2x + 64 more) |
| `lewd_debris_life_min` / `_max` | 3 / 7 | s, per chunk random |
| `lewd_debris_fade` | 0.8 | s of shrink at the end of life |
| `lewd_debris_hemi` / `_sun` | 0.6 / 0.75 | lighting terms (raise hemi if chunks look dark indoors... or lower it there) |
| `lewd_debris_clear` | | drop all chunks |
| `lewd_debris_test [n]` | 300 | brick burst 6 m in front of the camera, towards the camera, spread 80, 0.03-0.35 m |

system.ltx section (optional, e.g. a `mod_system_*.ltx`; read once on the first burst):

```ini
[lewd_debris]
shader = models\model          ; shader of every class
; mat_<name> = texture, tile_m, aspect_x, aspect_y, aspect_z, restitution, friction[, spin]
mat_brick    = briks\briks_br1, 1.2, 1.0, 0.55, 0.75, 0.25, 0.6, 1.0
mat_plaster  = wall\wall_house_white_01, 1.5, 1.0, 0.25, 0.9, 0.2, 0.7
```

Built-in classes (all overridable by `mat_<name>`, up to 16 classes): `brick` (briks\briks_br1),
`concrete` (crete\crete_beton_1), `wood` (wood\wood_board_01), `metal` (mtl\mtl_angar_a),
`glass` (glas\glas_gr01, opaque - the deferred pass has no blending).

## Lua

```lua
local F = lewd_engine_features and lewd_engine_features() or {}
if F.debris_burst then
	-- full form: pos, dir, speed, count, material, spread_deg, size_min, size_max -> chunks queued
	lewd_debris.burst(pos, dir, speed, count, "brick", 60, 0.04, 0.25)
	-- short form: spread 75, sizes 0.03 .. 0.3
	lewd_debris.burst(pos, dir, speed, count, "concrete")
	lewd_debris.count()            -- live + queued
	lewd_debris.clear()
	lewd_debris.has_material("wood")
end
```

`dir` need not be normalized (zero = up). Bursts queue and spawn at the end of this frame's object update
(`IGame_Level::OnFrame`), so a burst asked for in a binder update / callback shows the same frame.

### AW / LL suggested calls

Tuned against the owner's reference stills (2026-12-01, 14 frames of a tank ramming / shelling blocky
brick and sandstone buildings):
- **ram**: a very dense, low, wide fan of chunks thrown forward and sideways along the ground and spread over
  10+ m, mostly small cube-like bits with a few big slabs (0.4-0.9 m), house-coloured (tan brick, light
  concrete), sparks + dust at the contact. -> more chunks, wider and flatter cone, faster, wider size range,
  plus a few large slow slabs as a second burst.
- **HE**: a tall column - chunks and long planks thrown 10-30 m up and far out (some land in the water),
  fireball and dust hide the core. -> high upward bias, 120-140 deg spread, plus a handful of big planks.

Ram contact (car contact callback / house break), `v` = closing speed m/s, `p` = contact point,
`n` = contact normal pointing out of the wall towards the tank, `fwd` = tank forward:

```lua
local k = math.min(1, math.max(0, (v - 2) / 10))        -- 2 m/s nothing .. 12 m/s full
local count = math.floor(150 + 250 * k)                -- 150 .. 400 (refs are much denser than 200)
-- mostly forward (the tank pushes through) and out of the wall, only a little up: a low wide fan
local dir = vector():set(fwd):add(vector():set(n):mul(0.7)):add(vector():set(0, 0.25, 0))
lewd_debris.burst(p, dir, 4 + v * 0.8, count, "brick", 70 + 20 * k, 0.03, 0.35)
-- a few big slabs, slower and higher (they tumble out of the hole)
lewd_debris.burst(p, vector():set(n):add(vector():set(0, 0.6, 0)), 2 + v * 0.3, math.floor(4 + 10 * k),
	"concrete", 60, 0.25, 0.5)   -- 0.4-0.9 drew metre-wide grey plates lying flat in the bench (2026-12-01)
-- plus dust + sparks particles at p (they hide the mesh swap; sparks are part of the look in every still)
```

HE shell impact on a wall (`n` = surface normal at the hit):

```lua
local dir = vector():set(n):add(vector():set(0, 1.0, 0))     -- strong upward column
lewd_debris.burst(hit_pos, dir, 22, math.random(300, 500), "concrete", 130, 0.03, 0.5)
lewd_debris.burst(hit_pos, dir, 16, math.random(10, 20), "wood", 100, 0.2, 0.5)   -- planks (x2.6 long = 0.5-1.3 m)
-- wooden houses: make the main burst "wood" (splinters); windows: "glass" 40..80, spread 90, 0.02..0.12
```

Budget: one ram is up to ~410 chunks and one HE hit up to ~520, so `lewd_debris_max` 2000 holds about four
big events before the oldest/sleeping chunks are recycled. Raise it to 3000-4000 if a fight looks sparse.

Keep one burst per impact per material; several overlapping bursts in one frame are fine (queue), but every
burst beyond the budget kills old chunks first.

## Bench diagnostics

- While chunks are alive the R4 draw logs once per second:
  `LEWD DEBRIS alive N, drawn M, batches B, rejected R (per frame, avg of F), max size S m`.
  `rejected` = chunks skipped because of NaN / size above 1.5 m / broken quaternion / a vertex outside the
  chunk's reach (written as a zero-area slot, never as a stretched triangle). Should always be 0.
- `lewd_debris.burst` clamps sizes to 1.5 m and logs `! lewd_debris.burst: size_min ... clamped` when a
  caller passes more (cm instead of m, shifted arguments).
- Big pieces are big: a size is the edge length before the class aspect, so wood 1.2 = a 3.1 m plank,
  concrete 0.9 = a 0.9 x 0.7 x 0.8 m slab, metal 0.9 = a 0.9 m flat plate. Keep size_max <= 0.5 except
  for a handful of hero pieces.
- To check whether an artefact comes from debris at all: `lewd_debris_draw 0` (simulation keeps running,
  nothing drawn) or `lewd_debris_clear`.

## Risks / unverified (no build, no game run in this session)

- **Not compiled.** Code written against the tree's APIs (RCache streams, `ref_shader`, `apply_lmaterial`,
  `CObjectSpace::RayPick`, luabind `def`), but it has never been built.
- **Renderer state**: drawn between `Details->Render()` and `phase_scene_end()`; the shader pass sets its own
  states (stencil ref 0x01 like every deferred model). Cull mode is forced NONE after `set_Element` and
  reset to CCW at the end; world matrix reset to identity. If a shader pack's `models\model` HQ element uses
  tessellation, `RCache.Render` handles the patch topology as for any model.
- **SKIN_1 assumption**: the `deffer_model*` vertex shader variant must accept the `dwDecl_01W` layout.
  True for vanilla/SSS (models with several rigid bones use it). A shader pack that removed `SKIN_1` would show the stub.
- **Lighting**: constant hemi/sun per chunk, no light track. Indoor debris under a roof is as bright as
  outdoor (sun shadow maps still darken it if sun shadows reach there). Tune `lewd_debris_hemi`.
- **Normal/tangent convention**: packed exactly like `vertHW_1W::set`; T = du direction, B = dv direction per
  face. If bump looks inverted on chunks, swap T/B in `build_templates`.
- **Threads**: `burst/count/clear` and the queue are lock-protected; the chunk array is only touched by
  `Update` (main thread, seqFrame) and read by the renderer (main thread, Render) - never concurrently in
  this engine's frame loop. `Clear()` from Lua runs on the main thread (not during Render).
- **Performance**: CDB rays dominate; the budget caps them, a starved awake chunk just keeps its old plane
  for longer. Forward rays are per frame, not per substep, so at < 30 fps very fast small chunks can still
  slip through thin walls.
- **Collision is static only** (see above). Chunks fall through dynamic floors (e.g. a dynamic bridge).
- Defaults retuned after looking at the reference stills (see AW / LL section). The stills show sparks and a
  thick dust cloud in every frame; those are particle work for the caller, not part of this system.
