#Requires -Version 7.0
param([ValidateSet('Both','pc','xbox')][string]$Target='Both',
      [string]$GdkRoot="${env:ProgramFiles(x86)}\Microsoft GDK\261000",
      [string]$BoxPcXsRoot=(Join-Path $PSScriptRoot '../boxpcxs'),
      [string]$MSBuild="$env:ProgramFiles\Microsoft Visual Studio\18\Insiders\MSBuild\Current\Bin\amd64\MSBuild.exe")
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$sdk=Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory | Where-Object {Test-Path (Join-Path $_.FullName 'x64/dxc.exe')} | Sort-Object Name -Descending | Select-Object -First 1
foreach($flavor in @('pc','xbox')) {
    if($Target -ne 'Both' -and $Target -ne $flavor){continue}
    $dir=Join-Path $root "build/shaders/$flavor"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $dxc=if($flavor -eq 'xbox'){Join-Path $GdkRoot 'xbox/bin/gen9/dxc.exe'}else{Join-Path $sdk.FullName 'x64/dxc.exe'}
    foreach($stage in @('vs','ps','cs')){
        & $dxc -T "${stage}_6_0" -E $stage.ToUpperInvariant() -O3 -Fo (Join-Path $dir "$stage.cso") -Fh (Join-Path $dir "$stage.h") -Vn "g_$stage" (Join-Path $root 'scene.hlsl')
        if($LASTEXITCODE){throw "Shader $flavor/$stage failed"}
    }
    $platform=if($flavor -eq 'xbox'){'Gaming.Xbox.Scarlett.x64'}else{'x64'}
    & $MSBuild (Join-Path $root 'Demo.vcxproj') /nologo /m /v:minimal /t:Build /p:Configuration=Release "/p:Platform=$platform" "/p:DemoFlavor=$flavor"
    if($LASTEXITCODE){throw "$flavor build failed"}
}
if($Target -ne 'pc') {
    & $MSBuild (Join-Path $root 'Hooks.vcxproj') /nologo /m /v:minimal /t:Build /p:Configuration=Release /p:Platform=x64 "/p:BoxPcXsRoot=$BoxPcXsRoot"
    if($LASTEXITCODE){throw 'Hook build failed'}
}
