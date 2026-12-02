#Requires -Version 7.0
# Thin compatibility wrapper delegating all execution, telemetry, validation, and reporting
# to the standalone ../boxpcxs-test framework using ./test-manifest.json.
param(
    [ValidateSet('Performance', 'Release', 'Diagnostic', 'Debug')][string]$Profile = 'Diagnostic',
    [switch]$Build,
    [switch]$Translate,
    [switch]$SkipHost,
    [switch]$SkipPc,
    [ValidateSet('standard', 'uma-buffer', 'uma-tex-linear', 'uma-tex-tiled', 'uma-linear', 'uma-tiled')][string]$Mode = 'uma-tiled',
    [ValidateSet('none', 'default-device', 'standard-list', 'committed-rt')][string]$ApiProbe = 'none',
    [switch]$UmaInitialCommon,
    [switch]$NoReflection,
    [switch]$StreamingHook,
    [switch]$DisplayProbe,
    [switch]$Present,
    [switch]$Trace,
    [switch]$DebugLayer,
    [switch]$NoMemoryAudit,
    [ValidateSet('XSS', 'XSX', 'Auto')][string]$ConsoleProfile = 'XSS',
    [ValidateRange(50, 5000)][int]$SampleMs = 250,
    [ValidateRange(0, 4096)][int]$CaptureEvery = 0,
    [ValidateRange(1, 600)][int]$TimeoutSeconds = 90,
    [ValidateRange(8, 4096)][int]$Frames = 60,
    [ValidateRange(1, 1000)][int]$Dispatches = 4,
    [ValidateRange(1, 20)][int]$Repeat = 1,
    [string]$Baseline,
    [string]$RuntimeBin,
    [string]$D3D12Dll,
    [string]$Transcoder,
    [string]$OutRoot,
    [string]$TestFrameworkRoot = (Join-Path $PSScriptRoot '../boxpcxs-test')
)
$ErrorActionPreference = 'Stop'
$runner = Join-Path $TestFrameworkRoot 'run.ps1'
if (!(Test-Path -LiteralPath $runner)) {
    throw "Standalone boxpcxs-test runner not found at '$runner'"
}
$forward = @{
    Manifest       = (Join-Path $PSScriptRoot 'test-manifest.json')
    Profile        = $Profile
    Mode           = $Mode
    ApiProbe       = $ApiProbe
    ConsoleProfile = $ConsoleProfile
    SampleMs       = $SampleMs
    CaptureEvery   = $CaptureEvery
    TimeoutSeconds = $TimeoutSeconds
    Frames         = $Frames
    Dispatches     = $Dispatches
    Repeat         = $Repeat
}
foreach ($sw in @('Build', 'Translate', 'SkipHost', 'SkipPc', 'UmaInitialCommon', 'NoReflection', 'StreamingHook', 'DisplayProbe', 'Present', 'Trace', 'DebugLayer', 'NoMemoryAudit')) {
    if ($PSBoundParameters.ContainsKey($sw) -and $PSBoundParameters[$sw]) {
        $forward[$sw] = $true
    }
}
foreach ($opt in @('Baseline', 'RuntimeBin', 'D3D12Dll', 'Transcoder', 'OutRoot')) {
    if ($PSBoundParameters.ContainsKey($opt) -and $PSBoundParameters[$opt]) {
        $forward[$opt] = $PSBoundParameters[$opt]
    }
}
& $runner @forward
exit $LASTEXITCODE
