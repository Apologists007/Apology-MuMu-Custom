[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$PrivateKey,
    [Parameter(Mandatory)][string]$Output,
    [string]$ClientRoot = "$env:ProgramData/Apology/Client",
    [string]$ReShadeRoot = "$env:ProgramData/ReShade",
    [switch]$HardwareMonitor
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$key = (Get-Item -LiteralPath $PrivateKey).FullName
$roots = @{ client = [IO.Path]::GetFullPath($ClientRoot); reshade = [IO.Path]::GetFullPath($ReShadeRoot) }
$outputPath = [IO.Path]::GetFullPath($Output)
foreach ($root in @($repo, $outputPath) + @($roots.Values)) {
    if ($key.StartsWith(($root.TrimEnd('\') + '\'), [StringComparison]::OrdinalIgnoreCase)) {
        throw "The release key must be outside the repository, installation and package: $root"
    }
}
if (Test-Path -LiteralPath $outputPath) { throw "Use a new package directory: $outputPath" }

$policy = Get-Content -LiteralPath "$PSScriptRoot/files.json" -Raw | ConvertFrom-Json -AsHashtable
$build = @{
    'client/ApologyLauncher.exe' = "$repo/build/launcher/ApologyLauncher.exe"
    'client/generic/ApologyPlugin.dll' = "$repo/build/ApologyPlugin.dll"
    'client/generic/ApologyCapture.exe' = "$repo/build/capture/ApologyCapture.exe"
    'reshade/ReShade64.dll' = "$repo/reshade-6.9.1-apology/.build/ReShade64.dll"
}
foreach ($scope in $policy.Keys) {
    foreach ($path in $policy[$scope]) {
        $source = $build["$scope/$path"]
        if ($HardwareMonitor -and $path -match '^hardware-monitor/[^/]+$') {
            $source = Join-Path "$repo/build" $path
        }
        if (!$source) { $source = Join-Path $roots[$scope] $path }
        $target = Join-Path $outputPath "$scope/$path"
        New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
        Copy-Item -LiteralPath $source -Destination $target
    }
}

& node.exe "$PSScriptRoot/manifest.mjs" sign $Version $key "$outputPath/client" "$outputPath/reshade"
if ($LASTEXITCODE) { throw 'Release signing failed' }
& node.exe "$PSScriptRoot/manifest.mjs" verify "$outputPath/client" "$outputPath/reshade"
if ($LASTEXITCODE) { throw 'Signed package verification failed' }
