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

The default mode is `uma-tiled`, a correctness regression case (currently fails on the tested compatibility DLL). Use `standard` as the known passing baseline. The dynamic `uma-buffer` test now also reproduces stale GPU material values. Each invocation creates an isolated results directory and PSO cache. Xbox mode runs through BoxPCXS on Windows, not on physical console hardware.

| Mode | Block geometry | Compute-written mip texture |
|---|---|---|
| standard | Standard upload buffer | Standard committed texture |
| uma-buffer | XMem allocation + CreatePlacedResourceX | Standard committed texture |
| uma-linear | XMem allocation + CreatePlacedResourceX | XG-sized UMA texture, Scarlett LINEAR layout |
| uma-tiled | XMem allocation + CreatePlacedResourceX | XG-sized UMA texture, Scarlett 64KB_S layout |

The Xbox executable initializes XGameRuntime, silently adds a default local XUser, checks sign-in state, ID and gamertag, and closes the user. Under the compatibility runtime this is its virtual test profile; no credentials, online sign-in UI, account ID or gamertag are logged. On a real console the API uses the platform's default user. XMem alloc/query/free, XG layout and actual CPU-backed UMA buffer/texture operations are exercised. The independent native diagnostic hook DLL implements the public `BoxPcXsGetTitleHooksV1` ABI; its real XMem initialization callback writes a per-run marker. No title-specific addresses or executable patches are used.

The fixed scene renders 2,026 blocks with direction lighting, simple AO and fog, BC1 compressed albedo, stackless software BVH reflections (4,051 nodes), a 32×32 compute-generated texture at mip 1, and GPU-generated indirect arguments. Each run checks 1,024 vertical rays and 1,024 reflected rays against an independent CPU brute-force reference; it also checks 1,024 material values after per-frame CPU updates. Six real SDK BCPack streams (BC1/3/4/5/6H/7) are generated locally, decoded by Xbox DirectStorage with the cache and neutral substitution disabled, and compared byte-for-byte with SDK decoder output. BC1 is uploaded to a native GPU texture and sampled by the pixel shader. Other formats are decoder tests only. Memory probes compare allocation sizes around 4 KiB, 64 KiB and 2 MiB boundaries, XMem accounting and physical-page alias writes. Readback validates every computed texel and exports a final 960×540 BMP. PCSH translation uses the Xbox compiler's original VS/PS/CS blobs and DXIL validation; observed graphics replay records plus compute shader SHA-256 form prewarm manifests. Host cold and warm runs are compared with native Windows. Cold means a new application cache directory, not a cleared driver cache.

## Extended workload

```powershell
pwsh -File benchmark.ps1 -Mode standard -Frames 2200 -Dispatches 32 -D3D12Dll ../boxpcxs/d3d12_xs/build_ninja/d3d12_xs.dll
pwsh -File benchmark.ps1 -Mode uma-buffer -Frames 1000 -Dispatches 32
pwsh -File benchmark.ps1 -Mode standard -NoReflection
```

`-D3D12Dll` copies a specified built DLL into the isolated run directory without changing the deployed runtime. `-NoReflection` disables rendered reflections but leaves the independent ray validation intact. Longer offscreen runs allow the compatibility layer's periodic telemetry flush (every 1,024 closes) to occur. `dxr.hlsl` is only a compiler reproducer: GDKX 261000 fails on `AllocateRayQuery` even with `-noprecompile`; hardware DXR integration is deferred and is not built by default. Software BVH does not claim to implement Xbox's proprietary hardware BVH.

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

This is an offscreen, fence-synchronized test title, not a complete interactive game or Xbox deployment package. It does not yet implement full FFX/FSR, online Xbox Live, save services, input, audio, PresentX, physical page remapping, large descriptor pressure, streaming or ray tracing. The hook is diagnostic rather than an implementation of every title hook. No proprietary SDK headers, generated shaders, runtime DLLs, user data, or original game code are tracked.
