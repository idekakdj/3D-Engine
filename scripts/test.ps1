<#
.SYNOPSIS
  Configure and build everything (tests included) for a preset, run ctest and print a short summary.

.DESCRIPTION
  The full ctest output goes to <build tree>/Testing/test.ps1.log; only failures and the totals
  are printed. When the validation layer has been provisioned (scripts/provision_validation.ps1)
  the tests find it, as with scripts/run.ps1. Exit code 0 = all tests passed.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts/test.ps1
  powershell -ExecutionPolicy Bypass -File scripts/test.ps1 -Preset msvc-x64-release
  ./scripts/test.ps1 -Golden       # also register the golden-image cases (stays on in the CMake cache)
  ./scripts/test.ps1 -NoGpu        # leave out tests labelled 'gpu'
  ./scripts/test.ps1 -SkipBuild    # only run the tests of an existing build
#>
[CmdletBinding()]
param(
    [string]$Preset = "msvc-x64-debug",
    [switch]$Golden,
    [switch]$NoGpu,
    [switch]$SkipBuild,
    [int]$Jobs = 0,       # build jobs; 0 = the preset's default
    [int]$TestJobs = 4    # tests run in parallel
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "common.ps1")

$aetherRoot = Get-AetherRoot
$buildDir = "$aetherRoot/build/$Preset"

if (-not $SkipBuild) {
    $cmakeArgs = @()
    if ($Golden) { $cmakeArgs += "-DAE_GOLDEN_TESTS=ON" }
    # In-process: build.ps1 throws on failure.
    & (Join-Path $PSScriptRoot "build.ps1") -Preset $Preset -Jobs $Jobs -CMakeArgs $cmakeArgs
}
if (-not (Test-Path (Join-Path $buildDir "CTestTestfile.cmake"))) { throw "No tests in $buildDir (build first)." }

$vvlRoot = "$aetherRoot/tools/vvl"
if (Test-Path $vvlRoot) {
    $manifest = Get-ChildItem $vvlRoot -Recurse -Filter "VkLayer_khronos_validation.json" -ErrorAction SilentlyContinue |
                Select-Object -First 1
    if ($manifest) {
        $env:VK_LAYER_PATH = $manifest.DirectoryName
        $env:AE_VALIDATION = "1"
    }
}

$ctestArgs = @("--test-dir", $buildDir, "-j", "$TestJobs", "--output-on-failure", "--no-tests=error")
if ($NoGpu) { $ctestArgs += @("-LE", "gpu") }

$logDir = Join-Path $buildDir "Testing"
New-Item -ItemType Directory -Force $logDir | Out-Null
$log = Join-Path $logDir "test.ps1.log"

Write-Host "[test] Running ctest ($Preset) ..." -ForegroundColor Cyan
$ctestExe = Get-VsCMakeTool "ctest.exe"
$ErrorActionPreference = "Continue"   # native stderr must not become a terminating error
$output = @(& $ctestExe @ctestArgs 2>&1 | ForEach-Object { "$_" })
$code = $LASTEXITCODE
$ErrorActionPreference = "Stop"
$output | Set-Content -Path $log -Encoding UTF8

# Summary: everything from ctest's "NN% tests passed" line (totals, label times, failed tests).
$summary = -1
for ($i = 0; $i -lt $output.Count; $i++) {
    if ($output[$i] -match '% tests passed') { $summary = $i; break }
}
Write-Host ""
if ($summary -ge 0) {
    $output | Select-Object -Skip $summary | ForEach-Object { Write-Host $_ }
} else {
    $output | Select-Object -Last 20 | ForEach-Object { Write-Host $_ }
}
$skipped = @($output | Where-Object { $_ -match '\*\*\*Skipped' }).Count
if ($skipped -gt 0) { Write-Host "[test] Skipped: $skipped" -ForegroundColor Yellow }
Write-Host "[test] Full log: $log"
if ($code -ne 0) {
    Write-Host "[test] FAILED" -ForegroundColor Red
} else {
    Write-Host "[test] OK" -ForegroundColor Green
}
exit $code
