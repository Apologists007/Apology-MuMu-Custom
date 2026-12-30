[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ProductionLicenseConfig,
    [Parameter(Mandatory)][string]$DeliveryPublicConfig,
    [string]$PrivateKey,
    [Parameter(Mandatory)][string]$Obfuscator,
    [Parameter(Mandatory)][string]$FactoryInventory,
    [Parameter(Mandatory)][string]$FactoryClientArchive,
    [Parameter(Mandatory)][string]$EngineSetup,
    [Parameter(Mandatory)][string]$Output,
    [string]$Version = '102.0.7',
    [string]$DefaultsDirectory,
    [Parameter(Mandatory)][long]$SourceDateEpoch,
    [string]$OtaBaseStage,
    [string]$ModulesDirectory,
    [switch]$UseExistingBuild,
    [switch]$PrepareOnly
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$PrepareOnly -and !$PrivateKey) { throw 'A production signing key is required. Use -PrepareOnly to assemble unsigned inputs.' }
$key = if ($PrivateKey) { (Resolve-Path -LiteralPath $PrivateKey).Path }
$factory = (Resolve-Path -LiteralPath $FactoryInventory).Path
$factoryClient = (Resolve-Path -LiteralPath $FactoryClientArchive).Path
$engine = (Resolve-Path -LiteralPath $EngineSetup).Path
$public = (Resolve-Path -LiteralPath $DeliveryPublicConfig).Path
$outputRoot = [IO.Path]::GetFullPath($Output)
foreach ($location in $root, $outputRoot) {
    if ($key -and $key.StartsWith($location.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The private key must stay outside sources and artifacts'
    }
}
if (Test-Path -LiteralPath $outputRoot) {throw 'Use a new output directory'}
if ($Version -notmatch '^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$') {throw 'Invalid release version'}
if ((Get-FileHash -LiteralPath $engine).Hash -cne '9176374325A06CC1A9D08827A5A64E395D9632636ADEC447BEC0EED3CBB8C876') {
    throw 'This version of the factory installer has not been approved'
}

$defaults = if ($DefaultsDirectory) { (Resolve-Path -LiteralPath $DefaultsDirectory).Path }
if ([version]$Version -ge [version]'102.0.5' -and !$defaults) {
    throw 'Apology 102.0.5 and later require factory defaults'
}
$defaultsInventory = if ($defaults) { Join-Path $defaults 'ApologyDefaults.inventory.json' }
$defaultsArchive = if ($defaults) { Join-Path $defaults 'ApologyDefaults.zip' }
$components = [version]$Version -ge [version]'102.0.6'
if ($defaults -and (!(Test-Path -LiteralPath $defaultsInventory -PathType Leaf) -or
                    !(Test-Path -LiteralPath $defaultsArchive -PathType Leaf))) { throw 'Incomplete factory defaults' }
if (!$UseExistingBuild) {
    & "$root/build.ps1" -ProductionLicenseConfig $ProductionLicenseConfig -Obfuscator $Obfuscator -DefaultsInventory $defaultsInventory
    & "$root/reshade-6.9.1-apology/build-apology.ps1" -FrameGeneration -ProductionLicenseConfig $ProductionLicenseConfig -Obfuscator $Obfuscator
}
& "$PSScriptRoot/build.ps1" -ProductionLicenseConfig $ProductionLicenseConfig -DeliveryPublicConfig $public -Obfuscator $Obfuscator
if ((Get-Content -LiteralPath $public -Raw | ConvertFrom-Json).test) {throw 'Use the dedicated commercial signing root'}

$oldPin = $env:APOLOGY_NETWORK_RELEASE_PUBLIC
$env:APOLOGY_NETWORK_RELEASE_PUBLIC = "$root/build/installer/release-pin.hex"
try {
    $launcher = "$root/build/launcher/ApologyLauncher.exe"
    $updater = "$root/build/installer/ApologySetup.exe"
    $bootstrap = $updater
    if ($OtaBaseStage) {
        $baseStage = (Resolve-Path -LiteralPath $OtaBaseStage).Path
        & node.exe "$root/release/manifest.mjs" verify-network-stage $baseStage
        if ($LASTEXITCODE) { throw 'The OTA base stage did not pass signature and integrity verification' }
        if ($components) {
            $bootstrap = "$baseStage/ApologyBootstrap.exe"
            if (!(Test-Path -LiteralPath $bootstrap -PathType Leaf)) { throw 'Use the full master to start the components OTA epoch' }
        } else {
            $launcher = "$baseStage/ApologyLauncher.exe"
            $updater = "$baseStage/ApologyUpdater.exe"
        }
    }
    if ($components -or !$OtaBaseStage) {
        & "$root/release/build.ps1" -Obfuscator $Obfuscator
    }
    $stage = Join-Path $outputRoot 'stage'
    New-Item -ItemType Directory -Path $stage | Out-Null
    $files = [ordered]@{
        'generic/ApologyPlugin.dll' = "$root/build/ApologyPlugin.dll"
        'generic/ApologyCapture.exe' = "$root/build/capture/ApologyCapture.exe"
        'ApologyVulkan/ReShade64.dll' = "$root/reshade-6.9.1-apology/.build/ReShade64.dll"
        'ApologyVulkan/ReShade64.json' = "$root/reshade-6.9.1-apology/setup/ReShade64.json"
        'ApologyLauncher.exe' = $launcher
        'ApologyUpdater.exe' = $updater
    }
    foreach ($path in $files.Keys) {
        $target = Join-Path $stage $path
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        Copy-Item -LiteralPath $files[$path] -Destination $target
    }
    if (!$PrepareOnly) {
        & node.exe "$root/release/manifest.mjs" sign-network $Version $key $stage $factory
        if ($LASTEXITCODE) {throw 'Inner launcher manifest signing failed'}
    }
    if ($components) {
        $files['ApologyBootstrap.exe'] = $bootstrap
        Copy-Item -LiteralPath $bootstrap -Destination "$stage/ApologyBootstrap.exe"
    }
    Copy-Item -LiteralPath $engine -Destination "$stage/EngineSetup.exe"
    Copy-Item -LiteralPath $factoryClient -Destination "$stage/FactoryClient.zip"
    Copy-Item -LiteralPath $factory -Destination "$stage/FactorySHA256SUMS.txt"
    if ($defaults) {
        $digest = (Get-FileHash -LiteralPath $defaultsInventory).Hash.ToLowerInvariant()
        $plugin = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes("$stage/generic/ApologyPlugin.dll"))
        if (!$plugin.Contains($digest)) { throw 'Plugin was not built against this defaults inventory' }
        Copy-Item -LiteralPath $defaultsInventory,$defaultsArchive -Destination $stage
    }
    if ($components) {
        Expand-Archive -LiteralPath $defaultsArchive -DestinationPath "$stage/ApologyDefaults"
        Copy-Item -LiteralPath $defaultsInventory -Destination "$stage/ApologyDefaults/inventory.json"
        $pawnio = "$stage/ApologyDefaults/hardware-monitor/PawnIO_setup.exe"
        if (!(Test-Path -LiteralPath $pawnio -PathType Leaf) -or
            (Get-FileHash -LiteralPath $pawnio).Hash -cne '1F519A22E47187F70A1379A48CA604981C4FCF694F4E65B734AAA74A9FBA3032') {
            throw 'Factory defaults must contain the approved PawnIO 2.2.0 installer'
        }
        if (!(Test-Path -LiteralPath "$stage/ApologyDefaults/android/training-version.txt" -PathType Leaf)) {
            throw 'The Training APK must include version metadata generated by prepare-defaults.py'
        }
        if ($ModulesDirectory) {
            Copy-Item -LiteralPath (Resolve-Path -LiteralPath $ModulesDirectory).Path -Destination "$stage/ApologyModules" -Recurse
        }
        $diagnostics = Join-Path $stage 'ApologyModules/Diagnostics'
        New-Item -ItemType Directory -Force -Path $diagnostics | Out-Null
        $probe = 'Apology-Input-Diagnostics.cmd'
        if (Test-Path -LiteralPath (Join-Path $diagnostics $probe)) { throw 'Diagnostics probe must come from the release source tree' }
        Copy-Item -LiteralPath "$root/scripts/$probe" -Destination $diagnostics
        if (!$PrepareOnly) {
            & node.exe "$PSScriptRoot/components.mjs" catalog $stage $Version $public $key
            if ($LASTEXITCODE) { throw 'Component catalog signing failed' }
            & node.exe "$PSScriptRoot/components.mjs" archive $stage "$stage/ApologyModules.zip" $public $key
            if ($LASTEXITCODE) { throw 'Module payload preparation failed' }
        }
    }
    Copy-Item -LiteralPath "$root/build/installer/ApologySetup.exe" -Destination $outputRoot
    if ($PrepareOnly) {
        Write-Output "Unsigned release inputs prepared at $outputRoot"
        return
    }
    $names = @($files.Keys) + @('Apology.release','EngineSetup.exe','FactoryClient.zip','FactorySHA256SUMS.txt')
    if ($defaults) { $names += @('ApologyDefaults.inventory.json','ApologyDefaults.zip') }
    if ($components) {
        $names += 'Apology.components'
        if (Test-Path -LiteralPath "$stage/ApologyModules.zip" -PathType Leaf) { $names += 'ApologyModules.zip' }
    }
    $instant = [DateTimeOffset]::FromUnixTimeSeconds($SourceDateEpoch).UtcDateTime
    foreach ($name in $names) { (Get-Item -LiteralPath (Join-Path $stage $name)).LastWriteTimeUtc = $instant }
    $zip = Join-Path $outputRoot "Apology-$Version.zip"
    & tar.exe --format zip --options zip:compression=store -cf $zip -C $stage @names
    if ($LASTEXITCODE) {throw 'Release ZIP creation failed'}
    $manifest = Join-Path $outputRoot 'manifest.jws'
    & node.exe "$PSScriptRoot/package.mjs" sign $Version $zip $manifest $public $key $SourceDateEpoch
    if ($LASTEXITCODE) {throw 'Archive signing failed'}
    Get-FileHash -LiteralPath $zip,$manifest,"$outputRoot/ApologySetup.exe" -Algorithm SHA256
} finally { $env:APOLOGY_NETWORK_RELEASE_PUBLIC = $oldPin }
