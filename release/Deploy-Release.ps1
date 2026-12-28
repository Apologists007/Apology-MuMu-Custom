[CmdletBinding(DefaultParameterSetName = 'Deploy')]
param(
    [Parameter(Mandatory, ParameterSetName = 'Deploy')][string]$Package,
    [Parameter(Mandatory, ParameterSetName = 'Restore')][ValidatePattern('^release-[0-9a-f]{32}$')][string]$Restore,
    [string]$Base = $env:ProgramData
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/ReleaseAcl.ps1"
Assert-ApologyAdministrator
$basePath = [IO.Path]::GetFullPath($Base)
$roots = @{ client = Join-Path $basePath 'Apology/Client'; reshade = Join-Path $basePath 'ReShade' }
$state = Join-Path $basePath 'Apology/ReleaseState'
$gate = Join-Path $roots.client 'Apology.update.lock'
$manifestName = 'client/Apology.release'
$manifest = Join-Path $roots.client 'Apology.release'
$policy = Get-Content -LiteralPath "$PSScriptRoot/files.json" -Raw | ConvertFrom-Json -AsHashtable
$inventory = foreach ($scope in $policy.Keys) { foreach ($path in $policy[$scope]) { "$scope/$path" } }
$managed = @('client/ApologyLauncher.exe', 'client/generic/ApologyPlugin.dll',
    'client/generic/ApologyCapture.exe', 'reshade/ReShade64.dll')
$managed += @($inventory | Where-Object { $_ -match '^client/hardware-monitor/[^/]+$' })
$managed += $manifestName
$bootstrapFiles = @('client/ApologyLauncher.exe', $manifestName)

function Get-Target([string]$Name) {
    $scope, $path = $Name -split '/', 2
    Join-Path $roots[$scope] $path
}

function Get-ReleaseHash([string]$Path) {
    if (Test-Path -LiteralPath $Path) {
        Assert-PlainApologyPath $Path
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    }
}

function Confirm-Release([string]$Client, [string]$ReShade) {
    & node.exe "$PSScriptRoot/manifest.mjs" verify $Client $ReShade
    if ($LASTEXITCODE) { throw 'Signed release verification failed.' }
}

function Confirm-ReleasePackage([string]$Path) {
    & node.exe "$PSScriptRoot/manifest.mjs" verify-package $Path
    if ($LASTEXITCODE) { throw 'Signed package verification failed.' }
}

function Publish-ReleaseFile([string]$Source, [string]$Target, [string]$Hash) {
    $temporary = Join-Path $state ('publish-' + [guid]::NewGuid().ToString('N'))
    try {
        [IO.File]::Copy($Source, $temporary)
        if ((Get-ReleaseHash $temporary) -ne $Hash) { throw "Staged data changed: $Source" }
        $stream = [IO.File]::Open($temporary, 'Open', 'ReadWrite', 'None')
        try { $stream.Flush($true) } finally { $stream.Dispose() }
        Set-ApologyAcl $temporary File
        [IO.File]::Move($temporary, $Target, $true)
        Assert-ApologyAcl $Target File
    } finally {
        if (Test-Path -LiteralPath $temporary) { [IO.File]::Delete($temporary) }
    }
}

function Restore-ReleaseFiles($Records, [string]$Snapshot) {
    foreach ($record in $Records) {
        if ($record.Name -cnotin $managed) { throw "Invalid rollback entry: $($record.Name)" }
        $current = Get-ReleaseHash (Get-Target $record.Name)
        if ($current -ne $record.Previous -and $current -ne $record.Next) {
            throw "Target changed outside this deployment: $($record.Name)"
        }
        if ($record.Previous -and (Get-ReleaseHash (Join-Path $Snapshot "previous/$($record.Name)")) -ne $record.Previous) {
            throw "Backup hash mismatch: $($record.Name)"
        }
    }
    # Restore the manifest last, including its removal when rolling back the initial installation.
    foreach ($record in ($Records | Sort-Object { $_.Name -eq $manifestName })) {
        $target = Get-Target $record.Name
        if ((Get-ReleaseHash $target) -eq $record.Previous) { continue }
        if ($record.Previous) {
            Publish-ReleaseFile (Join-Path $Snapshot "previous/$($record.Name)") $target $record.Previous
        } else {
            [IO.File]::Delete($target)
        }
    }
    if (Test-Path -LiteralPath $manifest) { Confirm-Release $roots.client $roots.reshade }
}

Assert-ApologyAcl $state Private
Assert-ApologyAcl $gate File
$lock = [IO.File]::Open($gate, 'Open', 'ReadWrite', 'None')
try {
    Assert-ApologyClientStopped $roots.client
    foreach ($entry in (Get-ApologyReleaseDirectories $policy $roots.client $roots.reshade)) {
        Assert-ApologyAcl $entry.Key $entry.Value
    }
    foreach ($name in $inventory + $manifestName) {
        $target = Get-Target $name
        if ($name -cin $bootstrapFiles -and !(Test-Path -LiteralPath $target)) { continue }
        Assert-ApologyAcl $target File
    }

    if ($Restore) {
        $snapshot = Join-Path $state $Restore
        Assert-PlainApologyPath $snapshot
        $records = Get-Content -LiteralPath (Join-Path $snapshot 'transaction.json') -Raw | ConvertFrom-Json
        Restore-ReleaseFiles $records $snapshot
        Write-Output "Restored $snapshot"
        return
    }

    if ((Test-Path -LiteralPath $manifest) -or (Test-Path -LiteralPath (Get-Target 'client/ApologyLauncher.exe'))) {
        Confirm-Release $roots.client $roots.reshade
    }
    $packagePath = [IO.Path]::GetFullPath($Package)
    Confirm-ReleasePackage $packagePath
    $snapshot = Join-Path $state ('release-' + [guid]::NewGuid().ToString('N'))
    $staged = Join-Path $snapshot 'staged'
    foreach ($name in $inventory + $manifestName) {
        $source = Join-Path $packagePath $name
        $destination = Join-Path $staged $name
        New-Item -ItemType Directory -Path (Split-Path -Parent $destination) -Force | Out-Null
        [IO.File]::Copy($source, $destination)
    }
    # Untrusted package contents are copied into the administrator-only state and verified again.
    Confirm-ReleasePackage $staged
    foreach ($name in $inventory) {
        if ($name -cnotin $managed -and (Get-ReleaseHash (Get-Target $name)) -ne (Get-ReleaseHash (Join-Path $staged $name))) {
            throw "Installed prerequisite differs from the signed baseline: $name"
        }
    }
    $records = @(
        foreach ($name in $managed) {
            $target = Get-Target $name
            $previous = Get-ReleaseHash $target
            $next = Get-ReleaseHash (Join-Path $staged $name)
            if ($previous -eq $next) { continue }
            if ($previous) {
                $copy = Join-Path $snapshot "previous/$name"
                New-Item -ItemType Directory -Path (Split-Path -Parent $copy) -Force | Out-Null
                [IO.File]::Copy($target, $copy)
                if ((Get-ReleaseHash $copy) -ne $previous) { throw "Backup verification failed: $name" }
                $backupStream = [IO.File]::Open($copy, 'Open', 'ReadWrite', 'None')
                try { $backupStream.Flush($true) } finally { $backupStream.Dispose() }
            }
            [pscustomobject]@{ Name = $name; Previous = $previous; Next = $next }
        }
    )
    if (!$records.Count) { return }
    $journal = Join-Path $snapshot 'transaction.json'
    ConvertTo-Json -InputObject $records | Set-Content -LiteralPath $journal
    $journalStream = [IO.File]::Open($journal, 'Open', 'ReadWrite', 'None')
    try { $journalStream.Flush($true) } finally { $journalStream.Dispose() }
    Write-Output "Release rollback snapshot: $snapshot"
    try {
        foreach ($record in $records) {
            $target = Get-Target $record.Name
            if ((Get-ReleaseHash $target) -ne $record.Previous) { throw "Target changed: $target" }
            Publish-ReleaseFile (Join-Path $staged $record.Name) $target $record.Next
        }
        Confirm-Release $roots.client $roots.reshade
    } catch {
        $failure = $_
        try {
            Restore-ReleaseFiles $records $snapshot
        } catch {
            throw "Deployment failed: $failure. Rollback needs attention: $_. Snapshot: $snapshot"
        }
        throw $failure
    }
} finally {
    $lock.Dispose()
}
