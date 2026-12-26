[CmdletBinding()]
param([switch]$WorkerOnly)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if (!$WorkerOnly) { & "$root\build.ps1" }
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
    & cl.exe /nologo /utf-8 /std:c11 /experimental:c11atomics /MT /O2 /W3 /DNDEBUG "/I$out" "$PSScriptRoot\worker.c" /Fe:ApologyCapture.exe /link /INCREMENTAL:NO /SUBSYSTEM:CONSOLE /MANIFEST:EMBED "/MANIFESTINPUT:$PSScriptRoot\wcap\wcap.manifest"
    if ($LASTEXITCODE) { throw 'Capture worker compilation failed' }

    if (!$WorkerOnly) {
        Copy-Item -LiteralPath "$root\build\xanresolutions.dll" -Destination $out
    }
} finally {
    Pop-Location
}
