#Requires -Version 7.0
param([switch]$Build,[switch]$Translate,[switch]$SkipHost,
      [ValidateSet('standard','uma-buffer','uma-linear','uma-tiled')][string]$Mode='uma-tiled',
      [ValidateSet('none','default-device','standard-list','committed-rt')][string]$ApiProbe='none',
      [switch]$UmaInitialCommon,
      [switch]$NoReflection,
      [switch]$StreamingHook,
      [switch]$DisplayProbe,
      [switch]$Trace,
      [switch]$DebugLayer,
      [switch]$NoMemoryAudit,
      [ValidateSet('XSS','XSX','Auto')][string]$ConsoleProfile='XSS',
      [ValidateRange(50,5000)][int]$SampleMs=250,
      [ValidateRange(0,4096)][int]$CaptureEvery=0,
      [ValidateRange(1,600)][int]$TimeoutSeconds=90,
      [ValidateRange(8,4096)][int]$Frames=60,
      [ValidateRange(1,1000)][int]$Dispatches=4,
      [string]$RuntimeBin=(Join-Path $PSScriptRoot '../boxpcxs/bin'),
      [string]$D3D12Dll,
      [string]$Transcoder=(Join-Path $PSScriptRoot '../vicebox/tools/shader_cache_transcoder/target/release/pc_compat_shader_transcoder.exe'))
$ErrorActionPreference='Stop'
if($StreamingHook -and $Mode -eq 'standard'){throw '-StreamingHook requires UMA mode'}
$root=$PSScriptRoot
. (Join-Path $root 'runner/monitor.ps1')
if($Build){ & (Join-Path $root 'build.ps1') }
& python (Join-Path $root 'materials.py') (Join-Path $root 'build/materials')
if($LASTEXITCODE){throw 'Material generation failed'}
$packDir=Join-Path $root 'build/pcsh'
if($Translate) {
    $inputs=@('vs','ps','cs') | ForEach-Object {Join-Path $root "build/shaders/xbox/$_.cso"}
    & $Transcoder --out $packDir --pack-name voxel.pcshp --validate --max-wave 32 --jobs 3 @inputs
    if($LASTEXITCODE){throw 'Translation failed'}
}
$pack=Join-Path $packDir 'voxel.pcshp'
if(!(Test-Path $pack)){throw 'Missing PCSH pack; use -Translate'}
$run=Join-Path $root ('results/'+(Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
$cache=Join-Path $run 'cache'
$hostDir=Join-Path $run 'host'
foreach($d in @($run,$cache,$hostDir,(Join-Path $run 'pc'),(Join-Path $run 'xbox-cold'),(Join-Path $run 'xbox-warm'),(Join-Path $run 'prewarm'),(Join-Path $run 'gfx-prewarm'))){New-Item -ItemType Directory -Force $d | Out-Null}
foreach($name in @('boxpcxs-host.exe','d3d12_xs.dll','xmem.dll','xg_xs.dll','xgameruntime.dll','XCRDAPI.dll','amd_fidelityfx_loader_xbox.dll','amd_fidelityfx_upscaler_xbox.dll','amd_fidelityfx_dx12.dll')){
    Copy-Item (Join-Path $RuntimeBin $name) $hostDir
}
if($D3D12Dll){Copy-Item $D3D12Dll (Join-Path $hostDir 'd3d12_xs.dll') -Force}
foreach($d in @($hostDir,(Join-Path $run 'pc'))){Copy-Item (Join-Path $root 'build/materials') $d -Recurse}
$env:PC_COMPAT_XCRDAPI_BCPACK_CACHE='0'
$env:PC_COMPAT_XCRDAPI_BCPACK_DECODE='1'
$env:PC_COMPAT_XCRDAPI_BCPACK_NEUTRAL_OK='0'
$guest=Join-Path $hostDir 'xbox-voxel-demo.exe'
Copy-Item (Join-Path $root 'build/xbox/xbox-voxel-demo.exe') $guest
$pc=Join-Path $root 'build/pc/xbox-voxel-demo.exe'
$hook=Join-Path $hostDir 'xbox_voxel_demo_hooks.dll'
Copy-Item (Join-Path $root 'build/hooks/xbox_voxel_demo_hooks.dll') $hook
$hostExe=Join-Path $hostDir 'boxpcxs-host.exe'
$hash=(Get-FileHash (Join-Path $root 'build/shaders/xbox/cs.cso') -Algorithm SHA256).Hash.ToLowerInvariant()
$manifest=Join-Path $run 'compute.txt'
Set-Content -Encoding ascii $manifest $hash
$env:PC_COMPAT_D3D12_TRANSLATED_SHADER_PACK=$pack
$env:PC_COMPAT_D3D12_PSO_CACHE_DIR=$cache
$env:PC_COMPAT_D3D12_HOST_PREWARM_PSOLIB='1'
$env:PC_COMPAT_D3D12_PHASE_PROFILE='1'
$env:PC_COMPAT_D3D12_SHADER_AUDIT='1'
$env:PC_COMPAT_TRACE=if($Trace){'1'}else{'0'}
$env:PC_COMPAT_D3D12_DEBUG=if($DebugLayer){'1'}else{'0'}
$env:PC_COMPAT_CONSOLE_PROFILE=$ConsoleProfile
$env:PC_COMPAT_UPSCALER_MODE='Off'
$env:PC_COMPAT_FSR_XBOX_HOOK_GAME='0'
$env:PC_COMPAT_XMEM_AUDIT=if($NoMemoryAudit){'0'}else{'1'}
$env:XBOX_VOXEL_DEMO_STREAMING=if($StreamingHook){'1'}else{'0'}
$env:XBOX_VOXEL_DEMO_DISPLAY=if($DisplayProbe){'1'}else{'0'}
$env:PC_COMPAT_TITLE_HOOKS_DLL=$hook
$env:XBOX_VOXEL_DEMO_MODE=$Mode
$env:XBOX_VOXEL_DEMO_REFLECTIONS=if($NoReflection){'0'}else{'1'}
$env:XBOX_VOXEL_DEMO_CAPTURE_EVERY=[string]$CaptureEvery
$env:XBOX_VOXEL_DEMO_FRAMES=[string]$Frames
$env:XBOX_VOXEL_DEMO_DISPATCHES=[string]$Dispatches
$env:XBOX_VOXEL_DEMO_API_PROBE=$ApiProbe
$env:XBOX_VOXEL_DEMO_UMA_COMMON=if($UmaInitialCommon){'1'}else{'0'}
Set-Content -Encoding ascii (Join-Path $run 'scenario.txt') "mode=$Mode api_probe=$ApiProbe uma_initial_common=$UmaInitialCommon frames=$Frames dispatches=$Dispatches reflection_disabled=$NoReflection console=$ConsoleProfile streaming=$StreamingHook display_probe=$DisplayProbe trace=$Trace debug=$DebugLayer sample_ms=$SampleMs capture_every=$CaptureEvery memory_audit_disabled=$NoMemoryAudit"
function Invoke-Probe([string]$name,[string]$exe,[string[]]$arguments,[string]$wd) {
    $env:PC_COMPAT_TELEMETRY_FILE=Join-Path $wd 'telemetry.txt'
    $env:XBOX_VOXEL_DEMO_HOOK_LOG=Join-Path $wd 'hook.txt'
    $out=Join-Path $wd "$name.stdout.txt";$err=Join-Path $wd "$name.stderr.txt"
    if($name -in @('cold','warm')){Get-ChildItem -LiteralPath $hostDir -Filter 'frame*.bmp' -File | Remove-Item -Force}
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $wd -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
    $code=Wait-RecordedProcess -Process $p -Directory $wd -Stdout $out -Name $name -IntervalMs $SampleMs -TimeoutSeconds $TimeoutSeconds
    if($name -in @('cold','warm')){Get-ChildItem -LiteralPath $hostDir -Filter 'frame*.bmp' -File | Copy-Item -Destination $wd}
    Write-Host "$name exit=$code"
    Get-Content $out | Select-Object -First 2 | Write-Host
    Get-Content $out | Select-String '^RESULT|^HOST_' | Write-Host
    Get-Content $err | Select-Object -First 12 | Write-Host
    if($name -in @('cold','warm')){
        $hookText=if(Test-Path $env:XBOX_VOXEL_DEMO_HOOK_LOG){Get-Content $env:XBOX_VOXEL_DEMO_HOOK_LOG -Raw}else{''}
        if($hookText){Write-Host $hookText}
        if($code -eq 0 -and ($hookText -notmatch 'CPU_ISA callback=1' -or $hookText -notmatch 'XBOX_VOXEL_DEMO_HOOK_OK' -or $hookText -notmatch 'FFX_CONTROL valid=1' -or $hookText -notmatch 'TITLE_END')){
            Write-Host 'Required hook lifecycle evidence missing';$code=1
        }
        if($code -eq 0 -and $DisplayProbe -and $hookText -notmatch 'DISPLAY_RESERVE .*hr=00000000'){Write-Host 'Display hook not exercised';$code=1}
        if($code -eq 0 -and $StreamingHook -and $hookText -notmatch 'STREAM_PUBLISH'){Write-Host 'Streaming globals not published';$code=1}
    }
    if($code -eq 0 -and $name -in @('pc','cold','warm')){
        $validation=Get-Content -LiteralPath $out -Raw
        if($validation -notmatch '(?m)^BVH_CHECK ray_errors=0 reflection_errors=0 dynamic_errors=0 total=1024\b' -or
           $validation -notmatch '(?m)^PATTERN_CHECK errors=0\b' -or
           $validation -notmatch "(?m)^RESULT frames=$Frames\b" -or
           !(Test-Path (Join-Path $wd 'frame.bmp'))){
            Write-Host 'Required final GPU validation evidence missing or failed';$code=1
        }
    }
    Set-Content -Encoding ascii (Join-Path $wd 'verdict.txt') $code
    return $code
}
Write-Host "RESULT_DIR=$run"
$pcExit=Invoke-Probe pc $pc @([string]$Frames,[string]$Dispatches) (Join-Path $run 'pc')
if($SkipHost){& python (Join-Path $root 'runner/report.py') $run;exit $pcExit}
$guestArgs=@('play-exe', ('"'+$guest+'"'))
$cold=Invoke-Probe cold $hostExe $guestArgs (Join-Path $run 'xbox-cold')
$warm=Invoke-Probe prewarm $hostExe @('warm',('"'+$pack+'"'),('"'+$manifest+'"')) (Join-Path $run 'prewarm')
if(Test-Path "$manifest.result"){Get-Content "$manifest.result" | Write-Host}
$gfxManifest=Join-Path $run 'graphics.txt'
$gfxTargets=@(Get-ChildItem (Join-Path $cache 'warm_graphics_v1') -Filter '*.gpr' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty BaseName | Sort-Object -Unique)
$gfx=125
if($gfxTargets.Count){
    Set-Content -Encoding ascii $gfxManifest $gfxTargets
    $gfx=Invoke-Probe gfx-prewarm $hostExe @('warm-gfx',('"'+$pack+'"'),('"'+$gfxManifest+'"')) (Join-Path $run 'gfx-prewarm')
    if(Test-Path "$gfxManifest.result"){Get-Content "$gfxManifest.result" | Write-Host}
}else{Write-Host 'Graphics prewarm unavailable: no observed replay records'}
$hot=Invoke-Probe warm $hostExe $guestArgs (Join-Path $run 'xbox-warm')
Get-FileHash -Algorithm SHA256 -Path @($hostExe,(Join-Path $hostDir 'd3d12_xs.dll'),(Join-Path $hostDir 'xmem.dll'),(Join-Path $hostDir 'xg_xs.dll'),(Join-Path $hostDir 'xgameruntime.dll'),(Join-Path $hostDir 'XCRDAPI.dll'),(Join-Path $hostDir 'amd_fidelityfx_loader_xbox.dll'),(Join-Path $hostDir 'amd_fidelityfx_upscaler_xbox.dll'),(Join-Path $hostDir 'amd_fidelityfx_dx12.dll'),$hook,$guest,$pc,$pack) | Format-List | Out-File (Join-Path $run 'binary-hashes.txt')
Write-Host "BENCHMARK pc=$pcExit xbox_cold=$cold compute_prewarm=$warm graphics_prewarm=$gfx xbox_warm=$hot"
$comparisonExit=0
if(@('pc','xbox-cold','xbox-warm') | Where-Object {!(Test-Path (Join-Path $run "$_/frame.bmp"))}){$comparisonExit=1}else{
    & python (Join-Path $root 'compare.py') $run
    $comparisonExit=$LASTEXITCODE
}
& python (Join-Path $root 'runner/report.py') $run
$reportExit=$LASTEXITCODE
if($pcExit -or $cold -or $warm -or $gfx -or $hot -or $comparisonExit -or $reportExit){exit 1}
exit 0
