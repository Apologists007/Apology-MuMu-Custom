[CmdletBinding()]
param([switch]$LibraryOnly, [switch]$DynamicCrt, [string]$Obfuscator, [string]$ProductionLicenseConfig)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. (Join-Path $repo 'scripts/BuildEnvironment.ps1')
Set-ApologyBuildEnvironment

$deps = Join-Path $repo '.local/licensing-deps'
$out = Join-Path $repo $(if (!$LibraryOnly) { 'build/licensing-test' } elseif ($DynamicCrt) { 'build/licensing-md' } else { 'build/licensing' })
New-Item -ItemType Directory -Path $deps, $out -Force | Out-Null

function Restore-Dependency($Url, $Name, $Sha256) {
    $file = Join-Path $deps $Name
    if (!(Test-Path -LiteralPath $file)) {
        $part = "$file.download"
        & curl.exe --fail --silent --show-error --location $Url --output $part
        if ($LASTEXITCODE) { throw "Download failed for $Name" }
        if ((Get-FileHash -LiteralPath $part).Hash -ne $Sha256) { throw "Unexpected checksum for $Name" }
        Move-Item -LiteralPath $part -Destination $file -Force
    }
    if ((Get-FileHash -LiteralPath $file).Hash -ne $Sha256) { throw "Unexpected checksum for $file" }
    return $file
}

$null = Restore-Dependency 'https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp' 'json.hpp' 'AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63'
$sodiumZip = Restore-Dependency 'https://download.libsodium.org/libsodium/releases/libsodium-1.0.23-msvc.zip' 'sodium.zip' '99500269599821142EC2391EE5B455C3B2A376B22A8230A5BA7E0DA5443E5669'
# Use a separate extraction directory for each CRT, so independent builds can run concurrently.
$extract = Join-Path $out 'deps'
New-Item -ItemType Directory -Path $extract -Force | Out-Null
& tar.exe -xf $sodiumZip -C $extract 'libsodium/include' 'libsodium/x64/Release/v143/static/libsodium.lib' 'libsodium/x64/Release/v143/static/libsodium.pdb'
if ($LASTEXITCODE) { throw 'libsodium extraction failed' }
$sodium = Join-Path $extract 'libsodium'
$sodiumLib = Join-Path $sodium 'x64/Release/v143/static/libsodium.lib'
Copy-Item -LiteralPath (Join-Path (Split-Path -Parent $sodiumLib) 'libsodium.pdb') -Destination $out

$include = Join-Path $PSScriptRoot 'include'
$source = Join-Path $PSScriptRoot 'src'
$crt = if ($DynamicCrt) { '/MD' } else { '/MT' }
$flags = @('/nologo', '/utf-8', '/EHsc', '/std:c++17', '/permissive-', '/W4', '/O2', '/Gy', '/Z7', $crt,
           '/DSODIUM_STATIC', "/I$include", "/external:I$deps", "/external:W0", "/I$sodium/include")
if ($LibraryOnly) { $flags += '/DNDEBUG' } else { $flags += '/DAPOLOGY_LICENSE_TEST_BUILD' }
$windowsLicenseFlags = @()
if ($ProductionLicenseConfig) {
    $publicConfig = (Resolve-Path -LiteralPath $ProductionLicenseConfig).Path
    & node.exe "$PSScriptRoot/write-production-header.mjs" $publicConfig "$out/apology_production_license.hpp"
    if ($LASTEXITCODE) { throw 'Production licensing configuration is invalid' }
    $windowsLicenseFlags = @('/DAPOLOGY_PRODUCTION_LICENSE', "/I$out")
}
$objects = @('client.obj', 'protocol.obj', 'windows.obj')
$library = if ($LibraryOnly) { 'apology-licensing.lib' } else { 'apology-licensing-test.lib' }
Push-Location $out
try {
    $compiler = if ($Obfuscator) { $Obfuscator } else { 'cl.exe' }
    $obfuscation = if ($Obfuscator) { Get-ApologyObfuscationFlags }
    & $compiler @flags @obfuscation /c "$source/client.cpp" "$source/protocol.cpp"
    if ($LASTEXITCODE) { throw 'Licensing protocol and client compilation failed' }
    & cl.exe @flags @windowsLicenseFlags /c "$source/windows.cpp"
    if ($LASTEXITCODE) { throw 'Licensing Windows integration compilation failed' }
    & lib.exe /nologo "/OUT:$library" @objects $sodiumLib
    if ($LASTEXITCODE) { throw 'Licensing library creation failed' }
    if (!$LibraryOnly) {
        $crtLink = if ($DynamicCrt) { '/NODEFAULTLIB:LIBCMT' } else { '/DEFAULTLIB:LIBCMT' }
        & cl.exe @flags "$PSScriptRoot/tests/stand.cpp" /Fe:apology-license-stand.exe /link /INCREMENTAL:NO $crtLink $library bcrypt.lib ncrypt.lib crypt32.lib shell32.lib ole32.lib advapi32.lib winhttp.lib
        if ($LASTEXITCODE) { throw 'Licensing stand build failed' }
    }
} finally {
    Pop-Location
}

Write-Host "Licensing build output at $out"
