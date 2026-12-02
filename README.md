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
pwsh -NoProfile -File ../boxpcxs-runner/run.ps1 -Manifest ../xbox-voxel-demo-runner/runner-manifest.json -Translate -Transcoder ../vicebox/tools/shader_cache_transcoder/target/release/pc_compat_shader_transcoder.exe -Mode standard
```

## Game Workloads

| Mode | Resources and work |
|---|---|
| `standard` | Ordinary buffers and textures; one indirect draw |
| `uma-buffer` | CPU-backed XMem geometry buffer |
| `uma-tex-linear` / `uma-tex-tiled` | XG-sized UMA mip texture and UMA color RT |
| `uma-linear` / `uma-tiled` | UMA buffer and linear / 64KB_S mip texture |
| `descriptor-churn` | CPU staging descriptors copied into static, streaming, and 3-frame ring shader-visible tables; 64 chunk draws plus 6/24/40-slot mixed CBV+SRV+UAV cluster passes, NULL descriptors, 8-frame streaming resource retirement, ping-pong temporal history, 6-frame split-page ownership handoffs, and per-frame GPU->CPU feedback carry |
| `uma-descriptor-churn` | Descriptor churn and cluster/ownership/lifecycle workload with UMA buffers and tiled UMA textures |
| `async-compute` | Compute queue writes mip and indirect arguments; graphics waits on its fence |
| `uma-async-compute` | Cross-queue workload plus UMA buffer and tiled texture |
| `indirect-batch` / `uma-indirect-batch` | 32-128 GPU-generated indirect dispatches per frame, produced and executed in interleaved groups with exact argument and execution-marker readback |
| `hdr-alias` / `uma-hdr-alias` | `R16G16B16A16_FLOAT` MRT rendering, tone-map resolve, and `R32_TYPELESS` mip alias writes sampled through `R32_FLOAT` |
| `heavy-stress` / `uma-heavy-stress` | Async compute, indirect batches, HDR alias passes, 320 descriptor tables, and 4-8 parallel command-list recorders with UMA-backed dynamic data |

The 2,026-block world uses software BVH traversal and reflections, CBV-driven directional lighting (`b1`/`b2`), BC1 GPU material sampling, and BCPack decoding of six SDK-generated formats. Dynamic geometry material values, 1,024 vertical rays, 1,024 reflected rays, mip texels, per-dispatch descriptor+CBV tags, indirect dispatch arguments/markers, typed alias + HDR MRT values, mixed-table cluster hashes, split-page ownership state, and streaming lifecycle counters are validated against exact CPU references (`cluster_oracle.h`). Descriptor, indirect producer/execute, worker, and cluster markers use zero-initialized per-frame journals read back once at completion; final alias values are frame-dependent.

## Title Interface

- `workload.h` & `stress_passes.h` define game-side workload selection and stress passes.
- `cluster_data.h`, `cluster_resources.h`, `cluster_oracle.h`, `cluster_workload.h`, and `cluster_passes.hlsl` implement the multi-table descriptor, UMA lifecycle, ping-pong temporal, and CPU/GPU ownership passes plus post-loop exact CPU oracle replay.
- `performance_abi.h` defines the V1 structured result (`result.json`): selected workload, 10 GPU checks (`ray_errors`, `reflection_errors`, `dynamic_errors`, `pattern_errors`, `descriptor_errors`, `indirect_errors`, `alias_errors`, `cluster_errors`, `ownership_errors`, `lifecycle_errors`), operation counts, P50/P95/P99 frame timing, isolated `feedback_readback_avg_ms`, direct-queue hardware timestamp `gpu_exec_avg_ms` (via `D3D12_QUERY_HEAP_TYPE_TIMESTAMP`), and final image hash. Frame/submit totals stop at fence completion so per-frame feedback readback capture is measured separately, while CPU oracle replay runs post-loop without weakening GPU checks. Full per-frame timing logs are emitted after the measured loop.
- Set `XBOX_VOXEL_DEMO_D3D_DEBUG=1` on native Windows (`pc` build) to enable the D3D12 Debug Layer and fail on any API error/corruption.
- `hook_client.h` defines the optional game-side cooperative hook ABI (no-op when `PC_COMPAT_TITLE_HOOKS_DLL` is unset; implemented externally by `xbox-voxel-demo-runner`).

## Companion Repositories

- [Tiny-Lane/boxpcxs](https://github.com/Tiny-Lane/boxpcxs) -- generic C++20 Xbox Series X|S (Scarlett / GDKX) to Windows x64 runtime compatibility layer
- [Tiny-Lane/boxpcxs-runner](https://github.com/Tiny-Lane/boxpcxs-runner) -- target-agnostic runner, diagnostic collector, offline PSO precompiler, and automated test framework
- [Tiny-Lane/xbox-voxel-demo-runner](https://github.com/Tiny-Lane/xbox-voxel-demo-runner) -- declarative `runner-manifest.json` and cooperative `BoxPcXsTitleHooksV1` adapter for this demo
- [Tiny-Lane/vicebox](https://github.com/Tiny-Lane/vicebox) -- Americas (`game_scarlett_master.exe` v1.0.2.1) runtime hooks (`BoxPcXsTitleHooksV1`), WPF launcher GUI, and isolated GPL-3.0 offline `PCSHPK01` shader transcoder
