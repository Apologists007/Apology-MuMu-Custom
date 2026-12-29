[CmdletBinding()]
param([ValidateRange(1,64)][int]$Jobs = 8, [switch]$FrameGeneration, [string]$Obfuscator, [string]$ProductionLicenseConfig)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$root\scripts\BuildEnvironment.ps1"
Set-ApologyBuildEnvironment
$null = Get-Command cmake.exe, ninja.exe
& "$root\scripts\Restore-D3D12On7.ps1"
& "$root\licensing\build.ps1" -LibraryOnly -Obfuscator $Obfuscator -ProductionLicenseConfig $ProductionLicenseConfig
$licensingLib = Join-Path $root 'build/licensing/apology-licensing.lib'
$build = Join-Path $PSScriptRoot '.build'
New-Item -ItemType Directory -Path $build -Force | Out-Null
$previousVsLanguage = $env:VSLANG
Push-Location $build
try {
    # Match Ninja's MSVC include tracking even on localized Windows installs.
    $env:VSLANG = '1033'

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
    $frameGenerationLib = ''
    if ($FrameGeneration) {
        $cargo = (Get-Command cargo.exe -ErrorAction Stop).Source
        $crate = Join-Path $PSScriptRoot 'source\vulkan\ghostframe\Cargo.toml'
        $cargoOutput = Join-Path $build 'ghostframe'
        $originalEncodedFlags = $env:CARGO_ENCODED_RUSTFLAGS
        try {
            $cargoHome = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
            $flags = if ($null -ne $originalEncodedFlags) { $originalEncodedFlags -split [char]31 } else { $env:RUSTFLAGS -split '\s+' }
            $flags = @($flags | Where-Object { $_ }) + @('-C', 'target-feature=+crt-static',
                "--remap-path-prefix=$([IO.Path]::GetFullPath($cargoHome))=/cargo", "--remap-path-prefix=$root=/apology")
            $env:CARGO_ENCODED_RUSTFLAGS = $flags -join [char]31
            & $cargo build --locked --release --manifest-path $crate --target-dir $cargoOutput
            if ($LASTEXITCODE) { throw 'Ghostframe build failed' }
        } finally {
            $env:CARGO_ENCODED_RUSTFLAGS = $originalEncodedFlags
        }
        $frameGenerationLib = Join-Path $cargoOutput 'release\apology_ghostframe.lib'
    }
    & cmake.exe -S $PSScriptRoot -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRESHADE_ADDON=1 "-DAPOLOGY_FRAME_GENERATION_LIB=$frameGenerationLib" "-DAPOLOGY_LICENSING_LIB=$licensingLib"
    if ($LASTEXITCODE) { throw 'ReShade configuration failed' }
    & cmake.exe --build $build --parallel $Jobs
    if ($LASTEXITCODE) { throw 'ReShade build failed' }
} finally {
    $env:VSLANG = $previousVsLanguage
    Pop-Location
}
