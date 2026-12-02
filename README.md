# Xbox Voxel Demo

Original deterministic voxel game workload for Windows x64 and Xbox Scarlett (GDKX). The title owns its world, shaders, resources, rendering, CPU reference calculations, and small performance/result interface. Process orchestration, telemetry collection, image comparisons, regression baselines and reports belong to the separate BoxPCXS test framework.

## Build and run

Requires Visual Studio v145, Windows SDK 10.0.28000.0, GDKX 261000, PowerShell 7 and Python 3. From this directory:

```powershell
pwsh -File build.ps1
python materials.py build/materials
pwsh -File ../boxpcxs-test/run.ps1 -Manifest ./test-manifest.json -Translate -Mode standard
```

The last command is the external test runner. It uses the sibling BoxPCXS runtime and PCSH transcoder unless overridden. No local benchmark wrapper or duplicate runner is needed. For standalone Windows rendering, run the built PC executable with the generated `materials` directory in its working directory. The Xbox executable uses the actual GDKX APIs; tests here run under BoxPCXS, not physical console hardware.

## Game workloads

| Mode | Resources and work |
|---|---|
| standard | Ordinary buffers and textures; one indirect draw |
| uma-buffer | CPU-backed XMem geometry buffer |
| uma-tex-linear / uma-tex-tiled | XG-sized UMA mip texture and UMA color RT |
| uma-linear / uma-tiled | UMA buffer and linear / 64KB_S mip texture |
| descriptor-churn | CPU staging descriptors copied into distinct shader-visible tables; 64 chunk draws per frame |
| uma-descriptor-churn | Descriptor churn plus UMA buffer and tiled texture |
| async-compute | Compute queue writes mip and indirect arguments; graphics waits on its fence |
| uma-async-compute | Cross-queue workload plus UMA buffer and tiled texture |

The 2,026-block world uses software BVH traversal and reflections, directional lighting, BC1 GPU material sampling and BCPack decoding of six SDK-generated formats. Dynamic geometry material values, 1,024 vertical rays, 1,024 reflected rays, mip texels and last-frame per-dispatch descriptor tags are independently validated. Descriptor churn changes the tag SRV each frame, uses distinct tables per dispatch, and draws exactly the same world as the single-draw path. Async modes exercise ordered compute-to-graphics handoffs, not concurrent-frame GPU overlap.

Optional flags through the external runner: `-Present` (foreground PresentX / DXGI), `-StreamingHook` (UMA buffer CPU/GPU alias mapping), `-DisplayProbe`, `-UmaInitialCommon`, `-NoReflection`, `-ApiProbe default-device|standard-list|committed-rt`. Use `-Frames` and `-Dispatches` to control the workload; for example:

```powershell
pwsh -File ../boxpcxs-test/run.ps1 -Manifest ./test-manifest.json -Mode uma-descriptor-churn -Frames 1200 -Dispatches 32 -Profile Performance
pwsh -File ../boxpcxs-test/run.ps1 -Manifest ./test-manifest.json -Mode uma-async-compute -Frames 120 -Dispatches 32 -Profile Performance
```

## Title interface

- `test-manifest.json` describes build inputs, external dependencies, selectable workloads and required evidence.
- `workload.h` validates the game-side mode. `performance_abi.h` defines the V1 structured result (`result.json`): selected workload, GPU checks, operation counts, frame timing and final image hash. It is an additive JSON wire contract, not a new BoxPCXS export. Nonzero errors, missing result output or incomplete presentation/handoffs fail the title.
- The title emits actual PID, frame timings and requested GPU screenshots, without reading external process counters. Screenshot and final readback frames are excluded from timing statistics.
- `title_hooks.cpp` implements the existing public title hooks for XMem, CPU ISA callback, FFX resolution state, streaming globals and display allocation. It records only lifecycle evidence; it does not parse private runtime audit rings, collect compatibility-layer telemetry or generate reports. Raw runtime audit CSV collection is now an external-framework responsibility.

Native account initialization uses XUser without logging account identifiers or credentials. Software BVH is not hardware DXR; the GDKX RayQuery compiler limitation remains deferred. FFX registration is not actual FSR dispatch. This is a deterministic game workload, not a full interactive voxel game.

Historical measurements are archived outside this repository in the test framework (`docs/VOXEL_DEMO_HISTORY.md`) and BoxPCXS development audit. SDK files, runtime binaries, generated shader/asset data and results are not checked in.
