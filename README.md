# Xbox Voxel Demo

Pure deterministic voxel game workload for Windows x64 and Xbox Scarlett (GDKX). This repository contains only the game source code, shaders, asset generator, CPU reference validators, and structured `result.json` interface.

BoxPCXS compatibility title hooks, `runner-manifest.json`, shader caches, and test outputs live in [xbox-voxel-demo-runner](https://github.com/Tiny-Lane/xbox-voxel-demo-runner), executed by the generic [boxpcxs-runner](https://github.com/Tiny-Lane/boxpcxs-runner).

## Build & Run

Requires Visual Studio v145, Windows SDK 10.0.28000.0, GDKX 261000, PowerShell 7 and Python 3.

```powershell
# Build pure PC and Xbox Scarlett game binaries + shaders
pwsh -NoProfile -File build.ps1

# Standalone native Windows run
python materials.py build/materials
.\build\pc\xbox-voxel-demo.exe 60 4

# Run or benchmark under BoxPCXS via xbox-voxel-demo-runner + boxpcxs-runner
pwsh -NoProfile -File ../xbox-voxel-demo-runner/build_all.ps1
pwsh -NoProfile -File ../boxpcxs-runner/run.ps1 -Manifest ../xbox-voxel-demo-runner/runner-manifest.json -Translate -Mode standard
```

## Game Workloads

| Mode | Resources and work |
|---|---|
| `standard` | Ordinary buffers and textures; one indirect draw |
| `uma-buffer` | CPU-backed XMem geometry buffer |
| `uma-tex-linear` / `uma-tex-tiled` | XG-sized UMA mip texture and UMA color RT |
| `uma-linear` / `uma-tiled` | UMA buffer and linear / 64KB_S mip texture |
| `descriptor-churn` | CPU staging descriptors copied into distinct shader-visible tables; 64 chunk draws per frame |
| `uma-descriptor-churn` | Descriptor churn plus UMA buffer and tiled texture |
| `async-compute` | Compute queue writes mip and indirect arguments; graphics waits on its fence |
| `uma-async-compute` | Cross-queue workload plus UMA buffer and tiled texture |
| `indirect-batch` / `uma-indirect-batch` | 32-128 GPU-generated indirect dispatches per frame, produced and executed in interleaved groups with exact argument and execution-marker readback |
| `hdr-alias` / `uma-hdr-alias` | `R16G16B16A16_FLOAT` MRT rendering, tone-map resolve, and `R32_TYPELESS` mip alias writes sampled through `R32_FLOAT` |
| `heavy-stress` / `uma-heavy-stress` | Async compute, indirect batches, HDR alias passes, 320 descriptor tables, and 4-8 parallel command-list recorders with UMA-backed dynamic data |

The 2,026-block world uses software BVH traversal and reflections, directional lighting, BC1 GPU material sampling and BCPack decoding of six SDK-generated formats. Dynamic geometry material values, 1,024 vertical rays, 1,024 reflected rays, mip texels, per-dispatch descriptor tags, indirect dispatch arguments/markers, and typed alias + HDR MRT values are validated against exact CPU references.

## Title Interface

- `workload.h` & `stress_passes.h` define game-side workload selection and stress passes.
- `performance_abi.h` defines the V1 structured result (`result.json`): selected workload, GPU checks (`ray_errors`, `reflection_errors`, `dynamic_errors`, `pattern_errors`, `descriptor_errors`, `indirect_errors`, `alias_errors`), operation counts, frame timing, and final image hash.
- `hook_client.h` defines the optional game-side cooperative hook ABI (no-op when `PC_COMPAT_TITLE_HOOKS_DLL` is unset; implemented externally by `xbox-voxel-demo-runner`).
