[CmdletBinding()]
param([ValidateRange(1,64)][int]$Jobs = 8)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$root\scripts\BuildEnvironment.ps1"
Set-ApologyBuildEnvironment
$null = Get-Command cmake.exe, ninja.exe
& "$root\scripts\Restore-D3D12On7.ps1"
$build = Join-Path $PSScriptRoot '.build'
New-Item -ItemType Directory -Path $build -Force | Out-Null
Push-Location $build
try {
    & cl.exe /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS "$root\capture\shader-build.c" /Fe:shader-build.exe
    if ($LASTEXITCODE) { throw 'Host shader compiler build failed' }
    $profiles = [ordered]@{
        copy_ps='ps_4_0'; fullscreen_vs='vs_4_0'
        imgui_ps_3_0='ps_3_0'; imgui_ps_4_0='ps_4_0'
        imgui_vs_3_0='vs_3_0'; imgui_vs_4_0='vs_4_0'; mipmap_cs_5_0='cs_5_0'
    }
    foreach ($shader in $profiles.Keys) {
        $input = Join-Path $PSScriptRoot "res\shaders\$shader.hlsl"
        & .\shader-build.exe --binary $input $profiles[$shader] (Join-Path $PSScriptRoot "res\shaders\$shader.cso")
        if ($LASTEXITCODE) { throw "Direct3D shader compilation failed: $shader" }
    }
    & cmake.exe -S $PSScriptRoot -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRESHADE_ADDON=1
    if ($LASTEXITCODE) { throw 'ReShade configuration failed' }
    & cmake.exe --build $build --parallel $Jobs
    if ($LASTEXITCODE) { throw 'ReShade build failed' }
} finally {
    Pop-Location
}
