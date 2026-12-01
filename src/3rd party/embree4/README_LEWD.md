# Intel Embree 4 (for LEWD EMBREE static raycasts)

Used by `src/xrCDB/lewd_embree.cpp` (cvar `lewd_embree_rq`). License: Apache 2.0 (`LICENSE.txt`), TBB and other
third-party notices in `third-party-programs*.txt`.

## Version

Embree **4.5.0**, official Windows x64 release from the RenderKit/embree GitHub releases page:
`https://github.com/RenderKit/embree/releases/download/v4.5.0/embree-4.5.0.x64.windows.zip`,
sha256 `06771c1463008e2fac2c9ae165902de302946f70b1b0fd21f91c55a4c88683f6`.

## What is in the repo (this folder)

| Path | From the release zip | Needed for |
| --- | --- | --- |
| `include/embree4/rtcore*.h` | `include/embree4/*.h` | compiling: `__has_include(<embree4/rtcore.h>)` switches `LEWD_EMBREE` to 1 |
| `LICENSE.txt`, `third-party-programs.txt`, `third-party-programs-TBB.txt` | `share/doc/Embree_superbuild/` | licence notices; ship them with the DLLs |

## What is NOT in the repo (binaries, 36 MB)

`bin/embree4.dll`, `bin/tbb12.dll`, `bin/tbbmalloc.dll` stay in the unpacked release at
`H:\ai_modding\engine\thirdparty\embree\4.5.0\bin`. Get them with

    python tools/fetch_embree.py            (downloads the zip above, checks the sha256, then unpacks)

No import library is needed: the engine loads `embree4.dll` itself (`LoadLibrary`), so the exe starts fine without
the DLLs (Embree is then just unavailable). `bin/`, `lib/`, `*.dll`, `*.lib` are git-ignored here.

## How the build uses it

- `xrCDB.vcxproj`: adds `3rd party\embree4\include` to the include path when `rtcore.h` exists. Without the headers
  `lewd_embree.cpp` compiles to a stub that always reports "unavailable" and every ray stays on the OPCODE path.
- `xrEngine.vcxproj`: target `LewdCopyEmbreeDlls` (after Build) copies the three DLLs from `$(LewdEmbreeBinDir)` into
  the exe's `$(OutDir)` when `embree4.dll` exists there. Default
  `$(SolutionDir)..\..\thirdparty\embree\4.5.0\bin\` (= the folder above for any checkout under `H:\ai_modding\engine`);
  override with `/p:LewdEmbreeBinDir=<folder>\`.
- The DLLs must use the plain C API names (official binaries do; a build with `EMBREE_API_NAMESPACE` will not load:
  the log then says which `rtc*` entry point is missing).

## Updating

Replace headers and DLLs from the SAME release together (struct layouts such as `RTCIntersectArguments` change
between 4.x minors and the code is compiled against the headers here), and update the version + sha256 in
`tools/fetch_embree.py` and the default `LewdEmbreeBinDir`.
