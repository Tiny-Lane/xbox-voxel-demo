#Requires -Version 7.0
param([switch]$Build,[switch]$Translate,[switch]$SkipHost,
      [ValidateSet('standard','uma-buffer','uma-linear','uma-tiled')][string]$Mode='uma-tiled',
      [ValidateSet('none','default-device','standard-list','committed-rt')][string]$ApiProbe='none',
      [switch]$UmaInitialCommon,
      [string]$RuntimeBin=(Join-Path $PSScriptRoot '../boxpcxs/bin'),
      [string]$Transcoder=(Join-Path $PSScriptRoot '../vicebox/tools/shader_cache_transcoder/target/release/pc_compat_shader_transcoder.exe'))
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
if($Build){ & (Join-Path $root 'build.ps1') }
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
foreach($d in @($run,$cache,$hostDir,(Join-Path $run 'pc'),(Join-Path $run 'xbox-cold'),(Join-Path $run 'xbox-warm'))){New-Item -ItemType Directory -Force $d | Out-Null}
foreach($name in @('boxpcxs-host.exe','d3d12_xs.dll','xmem.dll','xg_xs.dll','xgameruntime.dll')){
    Copy-Item (Join-Path $RuntimeBin $name) $hostDir
}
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
$env:PC_COMPAT_TRACE='0'
$env:PC_COMPAT_TITLE_HOOKS_DLL=$hook
$env:XBOX_VOXEL_DEMO_MODE=$Mode
$env:XBOX_VOXEL_DEMO_API_PROBE=$ApiProbe
$env:XBOX_VOXEL_DEMO_UMA_COMMON=if($UmaInitialCommon){'1'}else{'0'}
Set-Content -Encoding ascii (Join-Path $run 'scenario.txt') "mode=$Mode api_probe=$ApiProbe uma_initial_common=$UmaInitialCommon"
function Invoke-Probe([string]$name,[string]$exe,[string[]]$arguments,[string]$wd) {
    $env:PC_COMPAT_TELEMETRY_FILE=Join-Path $wd 'telemetry.txt'
    $env:XBOX_VOXEL_DEMO_HOOK_LOG=Join-Path $wd 'hook.txt'
    $out=Join-Path $wd "$name.stdout.txt";$err=Join-Path $wd "$name.stderr.txt"
    $guestFrame=Join-Path $hostDir 'frame.bmp'
    if($name -in @('cold','warm')){Remove-Item $guestFrame -ErrorAction SilentlyContinue}
    $p=Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $wd -RedirectStandardOutput $out -RedirectStandardError $err -PassThru -NoNewWindow
    if(!$p.WaitForExit(90000)){ $p.Kill($true); $p.WaitForExit(); Write-Host "$name TIMEOUT";return 124 }
    $p.Refresh()
    if($name -in @('cold','warm') -and (Test-Path $guestFrame)){Copy-Item $guestFrame (Join-Path $wd 'frame.bmp')}
    Write-Host "$name exit=$($p.ExitCode)"
    Get-Content $out | Select-Object -First 2 | Write-Host
    Get-Content $out | Select-String '^RESULT|^HOST_' | Write-Host
    Get-Content $err | Select-Object -First 12 | Write-Host
    if($name -in @('cold','warm')){
        if(Test-Path $env:XBOX_VOXEL_DEMO_HOOK_LOG){Get-Content $env:XBOX_VOXEL_DEMO_HOOK_LOG | Write-Host}
        elseif($p.ExitCode -eq 0){Write-Host 'Missing XMem hook callback';return 1}
    }
    return $p.ExitCode
}
Write-Host "RESULT_DIR=$run"
$pcExit=Invoke-Probe pc $pc @('60','4') (Join-Path $run 'pc')
if($SkipHost){exit $pcExit}
$guestArgs=@('play-exe', ('"'+$guest+'"'))
$cold=Invoke-Probe cold $hostExe $guestArgs (Join-Path $run 'xbox-cold')
$warm=Invoke-Probe prewarm $hostExe @('warm',('"'+$pack+'"'),('"'+$manifest+'"')) $run
if(Test-Path "$manifest.result"){Get-Content "$manifest.result" | Write-Host}
$gfxManifest=Join-Path $run 'graphics.txt'
$gfxTargets=@(Get-ChildItem (Join-Path $cache 'warm_graphics_v1') -Filter '*.gpr' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty BaseName | Sort-Object -Unique)
$gfx=125
if($gfxTargets.Count){
    Set-Content -Encoding ascii $gfxManifest $gfxTargets
    $gfx=Invoke-Probe gfx-prewarm $hostExe @('warm-gfx',('"'+$pack+'"'),('"'+$gfxManifest+'"')) $run
    if(Test-Path "$gfxManifest.result"){Get-Content "$gfxManifest.result" | Write-Host}
}else{Write-Host 'Graphics prewarm unavailable: no observed replay records'}
$hot=Invoke-Probe warm $hostExe $guestArgs (Join-Path $run 'xbox-warm')
Get-FileHash -Algorithm SHA256 -Path @($hostExe,(Join-Path $hostDir 'd3d12_xs.dll'),(Join-Path $hostDir 'xmem.dll'),(Join-Path $hostDir 'xg_xs.dll'),(Join-Path $hostDir 'xgameruntime.dll'),$hook,$guest,$pc,$pack) | Format-List | Out-File (Join-Path $run 'binary-hashes.txt')
Write-Host "BENCHMARK pc=$pcExit xbox_cold=$cold compute_prewarm=$warm graphics_prewarm=$gfx xbox_warm=$hot"
$comparisonExit=0
if(@('pc','xbox-cold','xbox-warm') | Where-Object {!(Test-Path (Join-Path $run "$_/frame.bmp"))}){$comparisonExit=1}else{
    & python (Join-Path $root 'compare.py') $run
    $comparisonExit=$LASTEXITCODE
}
if($pcExit -or $cold -or $warm -or $gfx -or $hot -or $comparisonExit){exit 1}
exit 0
