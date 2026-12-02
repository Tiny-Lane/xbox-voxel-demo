#Requires -Version 7.0
param([ValidateSet('Both','pc','xbox')][string]$Target='Both',
      [string]$GdkRoot="${env:ProgramFiles(x86)}\Microsoft GDK\261000",
      [string]$MSBuild="$env:ProgramFiles\Microsoft Visual Studio\18\Insiders\MSBuild\Current\Bin\amd64\MSBuild.exe")
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$sdk=Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory | Where-Object {Test-Path (Join-Path $_.FullName 'x64/dxc.exe')} | Sort-Object Name -Descending | Select-Object -First 1
foreach($flavor in @('pc','xbox')) {
    if($Target -ne 'Both' -and $Target -ne $flavor){continue}
    $dir=Join-Path $root "build/shaders/$flavor"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $dxc=if($flavor -eq 'xbox'){Join-Path $GdkRoot 'xbox/bin/gen9/dxc.exe'}else{Join-Path $sdk.FullName 'x64/dxc.exe'}
    $shaders=@(
        @{Name='vs';Profile='vs_6_0';Entry='VS';File='scene.hlsl'},
        @{Name='ps';Profile='ps_6_0';Entry='PS';File='scene.hlsl'},
        @{Name='cs';Profile='cs_6_0';Entry='CS';File='scene.hlsl'},
        @{Name='pshdr';Profile='ps_6_0';Entry='PSHDR';File='scene.hlsl'},
        @{Name='vsresolve';Profile='vs_6_0';Entry='VSResolve';File='scene.hlsl'},
        @{Name='psresolve';Profile='ps_6_0';Entry='PSResolve';File='scene.hlsl'},
        @{Name='cscompact';Profile='cs_6_0';Entry='CSCompact';File='cluster_passes.hlsl'},
        @{Name='cswide';Profile='cs_6_0';Entry='CSWide';File='cluster_passes.hlsl'},
        @{Name='csatlas';Profile='cs_6_0';Entry='CSAtlas';File='cluster_passes.hlsl'}
    )
    foreach($s in $shaders){
        & $dxc -T $s.Profile -E $s.Entry -O3 -Fo (Join-Path $dir "$($s.Name).cso") -Fh (Join-Path $dir "$($s.Name).h") -Vn "g_$($s.Name)" (Join-Path $root $s.File)
        if($LASTEXITCODE){throw "Shader $flavor/$($s.Name) failed"}
    }
    $platform=if($flavor -eq 'xbox'){'Gaming.Xbox.Scarlett.x64'}else{'x64'}
    & $MSBuild (Join-Path $root 'Demo.vcxproj') /nologo /m /v:minimal /t:Build /p:Configuration=Release "/p:Platform=$platform" "/p:DemoFlavor=$flavor"
    if($LASTEXITCODE){throw "$flavor build failed"}
}
