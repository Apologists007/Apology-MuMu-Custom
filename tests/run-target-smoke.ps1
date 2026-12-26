[CmdletBinding()]
param([Parameter(Mandatory)][string]$TestName)

$ErrorActionPreference = 'Stop'
if ($TestName -notmatch '^[a-z0-9-]+-smoke$') { throw 'Select a named test from tests/.' }
$root = Split-Path -Parent $PSScriptRoot
$test = Join-Path $PSScriptRoot "$TestName.cpp"
$out = Join-Path $root 'build'
if (!(Test-Path -LiteralPath $test)) { throw "Test does not exist: $test" }
. "$root\scripts\BuildEnvironment.ps1"
Set-ApologyBuildEnvironment -Qt
$env:INCLUDE = "$env:INCLUDE;$out"
$env:QT_QPA_PLATFORM = 'offscreen'
$env:QT_PLUGIN_PATH = Join-Path $env:APOLOGY_QT_ROOT 'plugins'
Push-Location $out
try {
    & cl.exe /nologo /utf-8 /EHsc /std:c++17 /Zc:__cplusplus /permissive- /MD /O2 /DUNICODE /D_UNICODE "/Fe:$TestName.exe" $test Qt6Widgets.lib Qt6Gui.lib Qt6Core.lib user32.lib advapi32.lib pdh.lib dxgi.lib shell32.lib ole32.lib /link /INCREMENTAL:NO
    if ($LASTEXITCODE) { throw "Test compilation failed: $TestName" }
    & ".\$TestName.exe"
    if ($LASTEXITCODE) { throw "Test failed: $TestName ($LASTEXITCODE)" }
} finally {
    Pop-Location
}
