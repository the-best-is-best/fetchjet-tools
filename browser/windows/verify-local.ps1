param(
    [Parameter(Mandatory=$true)][string] $Sdk,
    [Parameter(Mandatory=$true)][string] $App,
    [string] $Build = (Join-Path $PSScriptRoot 'build-phase1/runtime-checks')
)
$ErrorActionPreference = "Stop"
$Sdk = (Resolve-Path -LiteralPath $Sdk).Path
cmake -S $PSScriptRoot -B $Build -G "Visual Studio 18 2026" -A x64 "-DFJ_WEBVIEW2_SDK=$Sdk" -DFJ_BUILD_CONTRACT_TESTS=ON
if ($LASTEXITCODE) { throw 'Configure failed' }
cmake --build $Build --config Release --parallel 2
if ($LASTEXITCODE) { throw 'Build failed' }
foreach ($name in 'ascii_test','contract_test','contract_v2_test','adapter_v2_test','harness_v2_test','surface_test') {
    & (Join-Path $Build "Release/$name.exe")
    if ($LASTEXITCODE) { throw "$name failed" }
}
python -B (Join-Path $PSScriptRoot 'inventory_test.py') $App
if ($LASTEXITCODE) { throw 'Inventory tests failed' }
