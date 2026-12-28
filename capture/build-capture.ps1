[CmdletBinding()]
param([switch]$WorkerOnly, [string]$Obfuscator, [string]$ProductionLicenseConfig)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (!$WorkerOnly) {
    & "$root\build.ps1" -Obfuscator $Obfuscator -ProductionLicenseConfig $ProductionLicenseConfig
    Copy-Item -LiteralPath "$root\build\ApologyPlugin.dll" -Destination "$root\build\capture"
    return
}
& "$root\licensing\build.ps1" -LibraryOnly -Obfuscator $Obfuscator -ProductionLicenseConfig $ProductionLicenseConfig
. "$root\scripts\BuildEnvironment.ps1"
Set-ApologyBuildEnvironment
$out = "$root\build\capture"
New-Item -ItemType Directory -Force -Path "$out\shaders" | Out-Null
Push-Location $out
try {
    & cl.exe /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS "$PSScriptRoot\shader-build.c"
    if ($LASTEXITCODE) { throw 'Shader compiler build failed' }
    foreach ($shader in 'ResizePassH','ResizePassV','ResizeLinearPassH','ResizeLinearPassV','ConvertSinglePass','ConvertPass1','ConvertPass2') {
        & ".\shader-build.exe" "$PSScriptRoot\wcap\wcap_shaders.hlsl" $shader "shaders\$shader.h" ('{0}ShaderBytes' -f $shader)
        if ($LASTEXITCODE) { throw "Shader compilation failed: $shader" }
    }
    $compiler = if ($Obfuscator) { $Obfuscator } else { 'cl.exe' }
    $obfuscation = if ($Obfuscator) { Get-ApologyObfuscationFlags }
    & $compiler /nologo /utf-8 /std:c++17 /EHsc /MT /O2 /Gy /Z7 /DNDEBUG @obfuscation "/I$root/licensing/include" /c "$PSScriptRoot\license.cpp"
    if ($LASTEXITCODE) { throw 'Capture license check compilation failed' }
    & rc.exe /nologo /d APOLOGY_CAPTURE /fo ApologyCapture.res "$root\src\apology_version.rc"
    if ($LASTEXITCODE) { throw 'Apology Capture version resource compilation failed' }
    & cl.exe /nologo /utf-8 /std:c11 /experimental:c11atomics /MT /O2 /Gy /Gw /Z7 /W3 /DNDEBUG "/I$out" "$PSScriptRoot\worker.c" license.obj ApologyCapture.res "$root/build/licensing/apology-licensing.lib" bcrypt.lib ncrypt.lib crypt32.lib shell32.lib ole32.lib advapi32.lib winhttp.lib /Fe:ApologyCapture.exe /link /INCREMENTAL:NO /OPT:REF,ICF /DEBUG:FULL /PDB:ApologyCapture.pdb '/PDBALTPATH:%_PDB%' /SUBSYSTEM:CONSOLE /MANIFEST:EMBED "/MANIFESTINPUT:$PSScriptRoot\wcap\wcap.manifest"
    if ($LASTEXITCODE) { throw 'Capture worker compilation failed' }

} finally {
    Pop-Location
}
