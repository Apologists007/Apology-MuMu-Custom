[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
. "$repo/scripts/BuildEnvironment.ps1"
Set-ApologyBuildEnvironment
& "$repo/licensing/build.ps1" -LibraryOnly

$out = Join-Path $repo 'build/launcher'
New-Item -ItemType Directory -Path $out -Force | Out-Null
& node.exe "$PSScriptRoot/manifest.mjs" header "$out/release_configuration.h"
if ($LASTEXITCODE) { throw 'Launcher release configuration failed' }

$deps = Join-Path $repo '.local/licensing-deps'
$sodium = Join-Path $repo 'build/licensing/deps/libsodium'
Push-Location $out
try {
    & rc.exe /nologo /fo launcher.res "$PSScriptRoot/launcher.rc"
    if ($LASTEXITCODE) { throw 'Launcher resource compilation failed' }
    $flags = @('/nologo', '/utf-8', '/EHsc', '/std:c++17', '/permissive-', '/W4', '/O2',
        '/MT', '/guard:cf', '/DSODIUM_STATIC', "/I$out", "/external:I$deps", '/external:W0',
        "/I$sodium/include", "$PSScriptRoot/launcher.cpp", 'launcher.res', '/Fe:ApologyLauncher.exe',
        '/link', '/SUBSYSTEM:WINDOWS', '/INCREMENTAL:NO', '/guard:cf', '/CETCOMPAT', '/MANIFESTUAC:level=asInvoker',
        "$sodium/x64/Release/v143/static/libsodium.lib", 'bcrypt.lib', 'advapi32.lib', 'shell32.lib',
        'ole32.lib', 'user32.lib')
    & cl.exe @flags
    if ($LASTEXITCODE) { throw 'ApologyLauncher build failed' }
} finally {
    Pop-Location
}
