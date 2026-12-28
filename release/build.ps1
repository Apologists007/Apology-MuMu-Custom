[CmdletBinding()]
param([string]$Obfuscator)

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
    $flags = @('/nologo', '/utf-8', '/EHsc', '/std:c++17', '/permissive-', '/W4', '/O2', '/Gy', '/Z7',
        '/MT', '/DNDEBUG', '/guard:cf', '/DSODIUM_STATIC', "/I$repo/licensing/include", "/I$out",
        "/external:I$deps", '/external:W0', "/I$sodium/include")
    if ($env:APOLOGY_NETWORK_RELEASE_PUBLIC) { $flags += '/DAPOLOGY_NETWORK_RELEASE' }
    $compiler = if ($Obfuscator) { $Obfuscator } else { 'cl.exe' }
    $obfuscation = if ($Obfuscator) { Get-ApologyObfuscationFlags }
    & $compiler @flags @obfuscation /c "$PSScriptRoot/launcher.cpp"
    if ($LASTEXITCODE) { throw 'ApologyLauncher compilation failed' }
    $linkFlags = @('/nologo', 'launcher.obj', 'launcher.res', '/OUT:ApologyLauncher.exe',
        '/SUBSYSTEM:WINDOWS', '/INCREMENTAL:NO', '/guard:cf', '/CETCOMPAT', '/MANIFEST:EMBED',
        '/OPT:REF,ICF', '/DEBUG:FULL', '/PDB:ApologyLauncher.pdb', '/PDBALTPATH:%_PDB%',
        "$sodium/x64/Release/v143/static/libsodium.lib", 'bcrypt.lib', 'advapi32.lib', 'shell32.lib',
        'ole32.lib', 'user32.lib')
    & link.exe @linkFlags
    if ($LASTEXITCODE) { throw 'ApologyLauncher build failed' }
    & mt.exe -nologo '-inputresource:ApologyLauncher.exe;#1' '-out:launcher.manifest'
    if ($LASTEXITCODE) { throw 'ApologyLauncher Windows application manifest is invalid' }
    $manifest = [xml](Get-Content -LiteralPath 'launcher.manifest' -Raw)
    $execution = $manifest.SelectSingleNode("//*[local-name()='requestedExecutionLevel']")
    if ($execution.level -cne 'asInvoker' -or $execution.uiAccess -cne 'false') {
        throw 'ApologyLauncher Windows manifest requires asInvoker and uiAccess=false'
    }
} finally {
    Pop-Location
}
