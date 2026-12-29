[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ProductionLicenseConfig,
    [Parameter(Mandatory)][string]$DeliveryPublicConfig,
    [string]$Obfuscator,
    [switch]$OfflineTests,
    [switch]$Uninstaller
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$licensePublic = (Resolve-Path -LiteralPath $ProductionLicenseConfig).Path
$deliveryPublic = (Resolve-Path -LiteralPath $DeliveryPublicConfig).Path
. "$repo/scripts/BuildEnvironment.ps1"
Set-ApologyBuildEnvironment
& "$repo/licensing/build.ps1" -LibraryOnly -ProductionLicenseConfig $licensePublic -Obfuscator $Obfuscator
$sdk = Join-Path $repo 'build/licensing'
$sodium = Join-Path $sdk 'deps/libsodium/include'
$json = Join-Path $repo '.local/licensing-deps'
$miniz = Join-Path $repo 'reshade-6.9.1-apology/deps/fpng/src'
$name = if ($Uninstaller) { 'ApologyUninstall' } else { 'ApologySetup' }
if ($OfflineTests) { $name += 'Tests' }
$out = Join-Path $repo 'build/installer'
New-Item -ItemType Directory -Path $out -Force | Out-Null
& node.exe "$PSScriptRoot/config.mjs" $deliveryPublic "$out/setup_config.hpp" "$out/release-pin.hex"
if ($LASTEXITCODE) { throw 'Invalid Download Worker public configuration' }
$previous = $env:APOLOGY_NETWORK_RELEASE_PUBLIC
try {
    $env:APOLOGY_NETWORK_RELEASE_PUBLIC = "$out/release-pin.hex"
    & node.exe "$repo/release/manifest.mjs" header "$out/release_configuration.h"
    if ($LASTEXITCODE) { throw 'Invalid launch manifest configuration' }
} finally { $env:APOLOGY_NETWORK_RELEASE_PUBLIC = $previous }

Push-Location $out
try {
    $defines = if ($Uninstaller) { @("/d", "APOLOGY_UNINSTALLER") } else { @() }
    & rc.exe /nologo "/I$repo" "/I$PSScriptRoot" @defines /fo setup.res "$PSScriptRoot/setup.rc"
    if ($LASTEXITCODE) { throw 'Installer resources failed' }
    $flags = @('/nologo', '/std:c++17', '/utf-8', '/EHsc', '/permissive-', '/W4', '/MT', '/O2', '/Gy',
        '/DNDEBUG', '/DUNICODE', '/D_UNICODE', '/DSODIUM_STATIC', '/guard:cf', "/I$out", "/I$sdk",
        "/I$repo/licensing/include", "/I$repo/licensing/src", "/external:I$json", "/external:I$miniz",
        "/external:I$sodium", '/external:W0')
    if ($OfflineTests) { $flags += '/DAPOLOGY_SETUP_TESTS' }
    if ($Uninstaller) { $flags += '/DAPOLOGY_UNINSTALLER' }
    $sources = @('files.cpp','network.cpp','archive.cpp','engine-maintenance.cpp','install.cpp','window.cpp') | ForEach-Object { Join-Path $PSScriptRoot $_ }
    & cl.exe @flags @sources setup.res "/Fe:$name.exe" /link /SUBSYSTEM:WINDOWS /INCREMENTAL:NO /Brepro `
        /MANIFEST:NO /CETCOMPAT /guard:cf /OPT:REF,ICF "$sdk/apology-licensing.lib" `
        bcrypt.lib ncrypt.lib crypt32.lib shell32.lib ole32.lib oleaut32.lib advapi32.lib winhttp.lib user32.lib gdi32.lib gdiplus.lib `
        dwmapi.lib comctl32.lib shlwapi.lib setupapi.lib uuid.lib
    if ($LASTEXITCODE) { throw 'Installer build failed' }
    Get-FileHash -LiteralPath "$out/$name.exe" -Algorithm SHA256
} finally { Pop-Location }
