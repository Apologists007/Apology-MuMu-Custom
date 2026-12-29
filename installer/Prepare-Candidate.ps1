[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ProductionLicenseConfig,
    [Parameter(Mandatory)][string]$DeliveryPublicConfig,
    [Parameter(Mandatory)][string]$PrivateKey,
    [Parameter(Mandatory)][string]$Obfuscator,
    [Parameter(Mandatory)][string]$FactoryInventory,
    [Parameter(Mandatory)][string]$FactoryClientArchive,
    [Parameter(Mandatory)][string]$EngineSetup,
    [Parameter(Mandatory)][string]$Output,
    [string]$Version = '102.0.3',
    [Parameter(Mandatory)][long]$SourceDateEpoch,
    [switch]$UseExistingBuild
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$key = (Resolve-Path -LiteralPath $PrivateKey).Path
$factory = (Resolve-Path -LiteralPath $FactoryInventory).Path
$factoryClient = (Resolve-Path -LiteralPath $FactoryClientArchive).Path
$engine = (Resolve-Path -LiteralPath $EngineSetup).Path
$public = (Resolve-Path -LiteralPath $DeliveryPublicConfig).Path
$outputRoot = [IO.Path]::GetFullPath($Output)
foreach ($location in $root, $outputRoot) {
    if ($key.StartsWith($location.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The private key must stay outside sources and artifacts'
    }
}
if (Test-Path -LiteralPath $outputRoot) {throw 'Use a new output directory'}
if ($Version -notmatch '^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$') {throw 'Invalid release version'}
if ((Get-FileHash -LiteralPath $engine).Hash -cne '9176374325A06CC1A9D08827A5A64E395D9632636ADEC447BEC0EED3CBB8C876') {
    throw 'This version of the factory installer has not been approved'
}

if (!$UseExistingBuild) {
    & "$root/build.ps1" -ProductionLicenseConfig $ProductionLicenseConfig -Obfuscator $Obfuscator
    & "$root/reshade-6.9.1-apology/build-apology.ps1" -FrameGeneration -ProductionLicenseConfig $ProductionLicenseConfig -Obfuscator $Obfuscator
}
& "$PSScriptRoot/build.ps1" -ProductionLicenseConfig $ProductionLicenseConfig -DeliveryPublicConfig $public -Obfuscator $Obfuscator
if ((Get-Content -LiteralPath $public -Raw | ConvertFrom-Json).test) {throw 'Use the dedicated commercial signing root'}

$oldPin = $env:APOLOGY_NETWORK_RELEASE_PUBLIC
$env:APOLOGY_NETWORK_RELEASE_PUBLIC = "$root/build/installer/release-pin.hex"
try {
    & "$root/release/build.ps1" -Obfuscator $Obfuscator
    $stage = Join-Path $outputRoot 'stage'
    New-Item -ItemType Directory -Path $stage | Out-Null
    $files = [ordered]@{
        'generic/ApologyPlugin.dll' = "$root/build/ApologyPlugin.dll"
        'generic/ApologyCapture.exe' = "$root/build/capture/ApologyCapture.exe"
        'ApologyVulkan/ReShade64.dll' = "$root/reshade-6.9.1-apology/.build/ReShade64.dll"
        'ApologyVulkan/ReShade64.json' = "$root/reshade-6.9.1-apology/setup/ReShade64.json"
        'ApologyLauncher.exe' = "$root/build/launcher/ApologyLauncher.exe"
    }
    foreach ($path in $files.Keys) {
        $target = Join-Path $stage $path
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        Copy-Item -LiteralPath $files[$path] -Destination $target
    }
    & node.exe "$root/release/manifest.mjs" sign-network $Version $key $stage $factory
    if ($LASTEXITCODE) {throw 'Inner launcher manifest signing failed'}
    Copy-Item -LiteralPath $engine -Destination "$stage/EngineSetup.exe"
    Copy-Item -LiteralPath $factoryClient -Destination "$stage/FactoryClient.zip"
    Copy-Item -LiteralPath $factory -Destination "$stage/FactorySHA256SUMS.txt"
    $names = @($files.Keys) + @('Apology.release','EngineSetup.exe','FactoryClient.zip','FactorySHA256SUMS.txt')
    $instant = [DateTimeOffset]::FromUnixTimeSeconds($SourceDateEpoch).UtcDateTime
    foreach ($name in $names) { (Get-Item -LiteralPath (Join-Path $stage $name)).LastWriteTimeUtc = $instant }
    $zip = Join-Path $outputRoot "Apology-$Version.zip"
    & tar.exe --format zip --options zip:compression=store -cf $zip -C $stage @names
    if ($LASTEXITCODE) {throw 'Release ZIP creation failed'}
    $manifest = Join-Path $outputRoot 'manifest.jws'
    & node.exe "$PSScriptRoot/package.mjs" sign $Version $zip $manifest $public $key $SourceDateEpoch
    if ($LASTEXITCODE) {throw 'Archive signing failed'}
    Copy-Item -LiteralPath "$root/build/installer/ApologySetup.exe" -Destination $outputRoot
    Get-FileHash -LiteralPath $zip,$manifest,"$outputRoot/ApologySetup.exe" -Algorithm SHA256
} finally { $env:APOLOGY_NETWORK_RELEASE_PUBLIC = $oldPin }
