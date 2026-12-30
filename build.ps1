[CmdletBinding()]
param([switch]$HardwareMonitor, [string]$Obfuscator, [string]$ProductionLicenseConfig, [string]$DefaultsInventory)

$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/capture/build-capture.ps1" -WorkerOnly -Obfuscator $Obfuscator -ProductionLicenseConfig $ProductionLicenseConfig
& "$PSScriptRoot/licensing/build.ps1" -LibraryOnly -DynamicCrt -Obfuscator $Obfuscator -ProductionLicenseConfig $ProductionLicenseConfig
. "$PSScriptRoot\scripts\BuildEnvironment.ps1"
Set-ApologyBuildEnvironment -Qt
$out = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$defaultsDigest = if ($DefaultsInventory) { (Get-FileHash -LiteralPath $DefaultsInventory).Hash.ToLowerInvariant() } else { '' }
@"
#pragma once
inline constexpr char apologyDefaultsSha256[] = "$defaultsDigest";
"@ | Set-Content -LiteralPath "$out/apology_defaults_digest.h" -Encoding ascii
$worker = Get-Item -LiteralPath "$out/capture/ApologyCapture.exe"
$workerHash = (Get-FileHash -LiteralPath $worker.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
@"
#pragma once
inline constexpr char apologyCaptureSha256[] = "$workerHash";
inline constexpr unsigned long long apologyCaptureBytes = $($worker.Length);
"@ | Set-Content -LiteralPath "$out/apology_capture_digest.h" -Encoding ascii
$env:INCLUDE = "$env:INCLUDE;$out"
$source = Join-Path $PSScriptRoot 'src'
$qt = $env:APOLOGY_QT_ROOT
Push-Location $out
try {
    foreach ($file in 'plugin.cpp','density.h') {
        $output = [IO.Path]::GetFileNameWithoutExtension($file) + '.moc'
        & "$qt\bin\moc.exe" "-I$qt\include" "-I$qt\include\QtCore" "-I$qt\include\QtGui" "$source\$file" -o $output
        if ($LASTEXITCODE) { throw "Qt moc failed for $file" }
    }
    & "$qt\bin\rcc.exe" "$source\apology.qrc" -o qrc_apology.cpp
    if ($LASTEXITCODE) { throw 'Qt resource compilation failed' }
    & rc.exe /nologo /fo ApologyPlugin.res "$source\apology_version.rc"
    if ($LASTEXITCODE) { throw 'Apology plug-in version resource compilation failed' }
    & cl.exe /nologo /utf-8 /EHsc /std:c++17 /Zc:__cplusplus /permissive- /MD /O2 /Gy /Gw /Z7 /LD /W3 /DQT_NO_DEBUG /DNDEBUG /DUNICODE /D_UNICODE "/I$PSScriptRoot/licensing/include" /Fe:ApologyPlugin.dll "$source\plugin.cpp" qrc_apology.cpp ApologyPlugin.res Qt6Widgets.lib Qt6Gui.lib Qt6Core.lib user32.lib pdh.lib dxgi.lib shell32.lib ole32.lib "$out/licensing-md/apology-licensing.lib" bcrypt.lib ncrypt.lib crypt32.lib advapi32.lib winhttp.lib /link /INCREMENTAL:NO /NODEFAULTLIB:LIBCMT /OPT:REF,ICF /DEBUG:FULL /PDB:ApologyPlugin.pdb '/PDBALTPATH:%_PDB%'
    if ($LASTEXITCODE) { throw 'Plugin compilation failed' }

    if ($HardwareMonitor) {
        $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
        $env:DOTNET_GENERATE_ASPNET_CERTIFICATE = 'false'
        if (!$env:DOTNET_CLI_HOME) { $env:DOTNET_CLI_HOME = Join-Path $PSScriptRoot '.local\dotnet' }
        $env:NUGET_PACKAGES = Join-Path $out 'nuget-monitor'
        & dotnet.exe publish "$source\hardware-monitor\ApologySensors.csproj" -c Release -r win-x64 --self-contained false -o "$out\hardware-monitor"
        if ($LASTEXITCODE) { throw 'Hardware monitor build failed' }
    }
} finally {
    Pop-Location
}
