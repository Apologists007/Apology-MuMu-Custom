[CmdletBinding(SupportsShouldProcess, DefaultParameterSetName='Install')]
param(
    [Parameter(Mandatory, ParameterSetName='Install')]
    [ValidateSet('Plugin','Capture','ReShade')][string[]]$Component,
    [Parameter(Mandatory, ParameterSetName='Restore')][string]$Restore,
    [Parameter(ParameterSetName='Install')][string]$ClientRoot,
    [Parameter(ParameterSetName='Install')][string]$ReShadeRoot = (Join-Path $env:ProgramData 'ReShade')
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\ClientRoot.ps1"
if ($PSCmdlet.ParameterSetName -eq 'Install' -and !$ClientRoot) {
    $ClientRoot = Get-ApologyClientRoot
}
function Get-HashIfPresent([string]$Path) {
    if (Test-Path -LiteralPath $Path -PathType Leaf) {
        (Get-FileHash -LiteralPath $Path).Hash
    }
}
function Copy-VerifiedFile([string]$From, [string]$To, [string]$Sha256) {
    $staged = "$To.stage-$([guid]::NewGuid().ToString('N'))"
    $displaced = "$staged.previous"
    try {
        Copy-Item -LiteralPath $From -Destination $staged
        if ((Get-HashIfPresent $staged) -ne $Sha256) { throw "Hash mismatch: $From" }
        if (Test-Path -LiteralPath $To) {
            [IO.File]::Replace($staged, $To, $displaced)
        } else {
            [IO.File]::Move($staged, $To)
        }
    } finally {
        foreach ($file in $staged,$displaced) {
            if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file }
        }
    }
}

if ($PSCmdlet.ParameterSetName -eq 'Restore') {
    $manifestPath = (Resolve-Path -LiteralPath $Restore).Path
    $snapshot = Split-Path -Parent $manifestPath
    $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
    $ClientRoot = $manifest.ClientRoot
    $ReShadeRoot = $manifest.ReShadeRoot
    $Component = @($manifest.Files.Component)
}
$paths = @{
    Plugin  = @("$root\build\ApologyPlugin.dll", (Join-Path $ClientRoot 'generic\ApologyPlugin.dll'))
    Capture = @("$root\build\capture\ApologyCapture.exe", (Join-Path $ClientRoot 'generic\ApologyCapture.exe'))
    ReShade = @("$root\reshade-6.9.1-apology\.build\ReShade64.dll", (Join-Path $ReShadeRoot 'ReShade64.dll'))
}
if (Test-Path -LiteralPath (Join-Path $ClientRoot 'Apology.update.lock')) {
    throw 'This installation uses signed releases. Use release/Deploy-Release.ps1 or restore the pre-launcher installation first.'
}
$files = foreach ($name in ($Component | Select-Object -Unique)) {
    if (!$paths.ContainsKey($name)) { throw "Unknown deployment component: $name" }
    $source, $target = $paths[$name]
    if ($PSCmdlet.ParameterSetName -eq 'Restore' -and $name -eq 'Plugin') {
        $legacy = [IO.Path]::GetFullPath((Join-Path $ClientRoot 'generic\xanresolutions.dll'))
        if (($manifest.Files | Where-Object Component -eq 'Plugin' | Select-Object -First 1).Target -eq $legacy) {
            $target = $legacy
        }
    }
    $target = [IO.Path]::GetFullPath($target)
    if (!(Test-Path -LiteralPath (Split-Path -Parent $target) -PathType Container)) {
        throw "Install parent directory is missing: $target"
    }
    $before = Get-HashIfPresent $target
    if ($PSCmdlet.ParameterSetName -eq 'Restore') {
        $record = $manifest.Files | Where-Object Component -eq $name | Select-Object -First 1
        if ($record.Target -ne $target) { throw "Unexpected snapshot target for $name" }
        if ($record.PreviousHash -and (Get-HashIfPresent (Join-Path $snapshot "$name.previous")) -ne $record.PreviousHash) {
            throw "Invalid backup for $name"
        }
        if ($before -eq $record.PreviousHash) { continue }
        if ($before -ne $record.InstalledHash) { throw "Target changed since deployment: $target" }
        $record
    } else {
        $newHash = Get-HashIfPresent $source
        if (!$newHash) { throw "Build output not found: $source" }
        if ($newHash -eq $before) { continue }
        [pscustomobject]@{ Component=$name; Source=$source; Target=$target; PreviousHash=$before; InstalledHash=$newHash }
    }
}

if (!$files) { Write-Output 'All selected files are already in place.'; return }
if (!$PSCmdlet.ShouldProcess(($files.Target -join ', '), $PSCmdlet.ParameterSetName)) { return }
# A migrated client can be opened through its junction or its canonical path.
$clientRoots = @(Get-ApologyClientPaths $ClientRoot)
$running = Get-Process Bluestacks,HD-Player,ApologyCapture -ErrorAction SilentlyContinue |
    Where-Object {
        if ($_.Path) {
            $parent = Split-Path -Parent $_.Path
            if ($_.ProcessName -eq 'ApologyCapture') { $parent = Split-Path -Parent $parent }
            $parent -in $clientRoots
        }
    }
if ($running) { throw 'Close the selected Apology client and finish recording before replacing its files.' }

if ($PSCmdlet.ParameterSetName -eq 'Restore') {
    foreach ($file in $files) {
        if ($file.PreviousHash) {
            Copy-VerifiedFile (Join-Path $snapshot "$($file.Component).previous") $file.Target $file.PreviousHash
        } else {
            Remove-Item -LiteralPath $file.Target
        }
    }
    Write-Output "Restored from $manifestPath"
    return
}

$snapshot = Join-Path $root ('.local\deployment\' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Path $snapshot | Out-Null
foreach ($file in $files) {
    if ($file.PreviousHash) {
        $copy = Join-Path $snapshot "$($file.Component).previous"
        Copy-Item -LiteralPath $file.Target -Destination $copy
        if ((Get-HashIfPresent $copy) -ne $file.PreviousHash) { throw "Backup mismatch: $copy" }
    }
}
$manifestPath = Join-Path $snapshot 'manifest.json'
[pscustomobject]@{ ClientRoot=$ClientRoot; ReShadeRoot=$ReShadeRoot; Files=@($files) } |
    ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $manifestPath -Encoding utf8
Write-Output "Rollback manifest: $manifestPath"
foreach ($file in $files) {
    if ((Get-HashIfPresent $file.Target) -ne $file.PreviousHash) { throw "Target changed: $($file.Target)" }
    Copy-VerifiedFile $file.Source $file.Target $file.InstalledHash
}
