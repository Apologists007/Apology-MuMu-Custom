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
$env:QT_QPA_PLATFORM = if ($TestName -eq 'crosshair-layer-smoke') { 'windows' } else { 'offscreen' }
$env:QT_PLUGIN_PATH = Join-Path $env:APOLOGY_QT_ROOT 'plugins'
if ($TestName -eq 'input-response-smoke' -and !$env:APOLOGY_TEST_RENDERER) {
    . "$root\scripts\ClientRoot.ps1"
    $env:APOLOGY_TEST_RENDERER = Join-Path (Get-ApologyClientRoot) 'HD-Player.exe'
}
Push-Location $out
try {
    $inputs = @($test)
    if ($TestName -eq 'training-launch-smoke') {
        & moc.exe $test -o (Join-Path $out 'training-launch-smoke.moc')
        if ($LASTEXITCODE) { throw "moc failed: $TestName" }
        $inputs += (Join-Path $out 'qrc_apology.cpp')
    }
    if ($TestName -in @('sounds-smoke','gothic-ui-smoke','wallpaper-smoke')) { $inputs += (Join-Path $out "qrc_apology.cpp") }
    if ($TestName -eq 'resolution-smoke') {
        & moc.exe "$root/src/density.h" -o (Join-Path $out 'density.moc')
        if ($LASTEXITCODE) { throw "moc failed: $TestName" }
    }
    & cl.exe /nologo /utf-8 /EHsc /std:c++17 /Zc:__cplusplus /permissive- /MD /O2 /DUNICODE /D_UNICODE "/Fe:$TestName.exe" $inputs Qt6Widgets.lib Qt6Gui.lib Qt6Core.lib user32.lib advapi32.lib pdh.lib dxgi.lib shell32.lib ole32.lib /link /INCREMENTAL:NO
    if ($LASTEXITCODE) { throw "Test compilation failed: $TestName" }
    $testArgs = @()
    if ($TestName -eq 'license-ui-smoke') {
        $testArgs = @((Join-Path $out 'ApologyPlugin.dll'), 'unlicensed')
    }
    if ($TestName -eq 'sounds-core-smoke') {
        $testArgs = @(Get-ChildItem -LiteralPath "$root\soundpacks" -Filter '*.wav' -Recurse -File |
            ForEach-Object { $_.FullName })
    }
    & ".\$TestName.exe" @testArgs
    if ($LASTEXITCODE) { throw "Test failed: $TestName ($LASTEXITCODE)" }
} finally {
    Pop-Location
}
