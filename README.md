# Xbox Voxel Demo

An independent, deterministic voxel graphics and Xbox Scarlett compatibility test title. Builds native Windows x64 and GDKX Scarlett executables from the same original C++ and HLSL. No external game assets are required.

## Requirements

- Visual Studio (v145), Windows SDK 10.0.28000.0, GDKX 261000 installed locally.
- PowerShell 7, Python 3.
- A built BoxPCXS checkout ([Tiny-Lane/boxpcxs](https://github.com/Tiny-Lane/boxpcxs)) and a compatible PCSH shader transcoder. Defaults expect sibling `boxpcxs` and `vicebox` checkouts; override `-RuntimeBin`, `-Transcoder`, or `build.ps1 -BoxPcXsRoot` as needed.
- SDK and third-party runtime binaries are **not** distributed by this repository.

## Run

```powershell
pwsh -NoProfile -File benchmark.ps1 -Build -Translate -Mode standard
pwsh -NoProfile -File benchmark.ps1 -Mode uma-buffer
pwsh -NoProfile -File benchmark.ps1 -Mode uma-linear
pwsh -NoProfile -File benchmark.ps1 -Mode uma-tiled
```

The default mode is `uma-tiled`, a correctness regression case. Older runtime builds failed UMA texture and dynamic buffer checks; the 2026-12-02 12:24 build after BoxPCXS `d6f5b37` passed both, including long workloads. Use `standard` as the baseline; see RESULTS.md for the tested DLL hash. Each invocation creates an isolated results directory and PSO cache. Xbox mode runs through BoxPCXS on Windows, not on physical console hardware.

| Mode | Block geometry | Compute-written mip texture |
|---|---|---|
| standard | Standard upload buffer | Standard committed texture |
| uma-buffer | XMem allocation + CreatePlacedResourceX | Standard committed texture |
| uma-linear | XMem allocation + CreatePlacedResourceX | XG-sized UMA texture, Scarlett LINEAR layout |
| uma-tiled | XMem allocation + CreatePlacedResourceX | XG-sized UMA texture, Scarlett 64KB_S layout |

The Xbox executable initializes XGameRuntime, silently adds a default local XUser, checks sign-in state, ID and gamertag, and closes the user. Under the compatibility runtime this is its virtual test profile; no credentials, online sign-in UI, account ID or gamertag are logged. On a real console the API uses the platform's default user. XMem alloc/query/free, XG layout and actual CPU-backed UMA buffer/texture operations are exercised. The native diagnostic hook DLL implements the public `BoxPcXsGetTitleHooksV1` ABI in the same repository as the game. CPU ISA capability, XMem initialization, FidelityFX registration and fixed-size resolution query, streaming page globals, and title display allocation are supported. No title-specific addresses or executable patches are used. The portable demo has no AMD-only patch sites; no CPU patch or FSR dispatch is claimed. The optional display allocation probe uses the SDK's CreateCommittedResourceX API. The optional streaming mode reserves a 64 MiB CPU/GPU alias region with two real mapped pages and publishes the page table; the tested runtime did not call the streaming query callback.

The fixed scene renders 2,026 blocks with direction lighting, simple AO and fog, BC1 compressed albedo, stackless software BVH reflections (4,051 nodes), a 32×32 compute-generated texture at mip 1, and GPU-generated indirect arguments. Each run checks 1,024 vertical rays and 1,024 reflected rays against an independent CPU brute-force reference; it also checks 1,024 material values after per-frame CPU updates. Six real SDK BCPack streams (BC1/3/4/5/6H/7) are generated locally, decoded by Xbox DirectStorage with the cache and neutral substitution disabled, and compared byte-for-byte with SDK decoder output. BC1 is uploaded to a native GPU texture and sampled by the pixel shader. Other formats are decoder tests only. Memory probes compare allocation sizes around 4 KiB, 64 KiB and 2 MiB boundaries, XMem accounting and physical-page alias writes. Readback validates every computed texel and exports a final 960×540 BMP. PCSH translation uses the Xbox compiler's original VS/PS/CS blobs and DXIL validation; observed graphics replay records plus compute shader SHA-256 form prewarm manifests. Host cold and warm runs are compared with native Windows. Cold means a new application cache directory, not a cleared driver cache.

## Extended workload

```powershell
pwsh -File benchmark.ps1 -Mode standard -Frames 2200 -Dispatches 32 -D3D12Dll ../boxpcxs/d3d12_xs/build_ninja/d3d12_xs.dll
pwsh -File benchmark.ps1 -Mode uma-buffer -Frames 1000 -Dispatches 32
pwsh -File benchmark.ps1 -Mode standard -NoReflection
```

`-D3D12Dll` copies a specified built DLL into the isolated run directory without changing the deployed runtime. `-NoReflection` disables rendered reflections but leaves the independent ray validation intact. Longer offscreen runs allow the compatibility layer's periodic telemetry flush (every 1,024 closes) to occur. `dxr.hlsl` is only a compiler reproducer: GDKX 261000 fails on `AllocateRayQuery` even with `-noprecompile`; hardware DXR integration is deferred and is not built by default. Software BVH does not claim to implement Xbox's proprietary hardware BVH.

## Hook integration and playtest recording

All game, hook and recording code is in this repository: `main.cpp` / `scene.hlsl`, `hook_client.h` / `title_hooks.cpp` / `Hooks.vcxproj`, `benchmark.ps1` and `runner/`. No separate vicebox launcher is required. The PCSH transcoder and runtime remain externally supplied dependencies.

```powershell
pwsh -File benchmark.ps1 -Mode standard -Frames 2200 -Dispatches 32 -CaptureEvery 550 -ConsoleProfile XSS
pwsh -File benchmark.ps1 -Mode standard -DisplayProbe
pwsh -File benchmark.ps1 -Mode uma-buffer -StreamingHook
```

Use `-ConsoleProfile XSS|XSX|Auto`, `-Trace`, `-DebugLayer`, `-SampleMs 250`, `-TimeoutSeconds 90`, and `-NoMemoryAudit` as needed. Upscaling remains Off to keep image comparisons controlled. `-CaptureEvery` saves matching intermediate GPU frames; screenshot frames are excluded from timing statistics. Real child title PID is emitted by the game and sampled, not the launcher PID. Periodic telemetry snapshots retain the complete source text; the report checks PID consistency. Missing records are not assumed to be zero.

Each results directory also contains:

- Per-stage stdout/stderr, exit status, timeout state and process-memory JSONL (working set/private/virtual bytes, CPU time).
- Timestamped runtime telemetry timeline including FFX and diagnostic text files when produced; raw snapshots and parsed counters.
- Hook lifecycle events (QPC timestamps), XMem page audit and DirectStorage request CSV from the actual runtime rings at orderly title shutdown. Hard crashes may prevent the final dump.
- Per-frame CSV, intermediate and final BMPs, matching checkpoint/final image comparisons, PSO prewarm outputs and binary hashes.
- `report.json` and `report.md`, generated even for an ordinary nonzero guest exit. Run `python runner/report.py <result-dir>` to regenerate offline.

## Regression probes

```powershell
pwsh -NoProfile -File benchmark.ps1 -Mode standard -ApiProbe default-device
pwsh -NoProfile -File benchmark.ps1 -Mode standard -ApiProbe standard-list
pwsh -NoProfile -File benchmark.ps1 -Mode standard -ApiProbe committed-rt
pwsh -NoProfile -File benchmark.ps1 -Mode uma-tiled -UmaInitialCommon
```

The first three probes deliberately remove a documented workaround. A nonzero result is expected on affected compatibility builds. The last probe creates the UMA texture in COMMON and explicitly transitions mip 1 to UAV before the first dispatch.

Outputs: `results/<timestamp>/` holds scenario, binary hashes, stdout/stderr, hook marker, BMPs, image comparison, PSO library and replay/prewarm results. Failures preserve available artifacts. The benchmark returns nonzero on compute data failures, host failures, prewarm failures or missing image artifacts. Pixel differences are reported, not silently treated as exact correctness. See [RESULTS.md](RESULTS.md).

## Scope

This is an offscreen, fence-synchronized test title, not a complete interactive game or Xbox deployment package. It does not yet implement full FFX/FSR, online Xbox Live, save services, input, audio, PresentX, physical page remapping, large descriptor pressure, streaming or ray tracing. The hook covers the public title ABI callbacks but does not implement GTA-specific patches, actual FSR, live resource resizing or full PresentX. No proprietary SDK headers, generated shaders, runtime DLLs, user data, or original game code are tracked.
