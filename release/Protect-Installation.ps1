[CmdletBinding(DefaultParameterSetName = 'Protect')]
param(
    [string]$Base = $env:ProgramData,
    [Parameter(Mandatory, ParameterSetName = 'Restore')][switch]$Restore,
    [Parameter(Mandatory, ParameterSetName = 'Restore')][ValidatePattern('^acl-[0-9a-f]{32}$')][string]$Snapshot
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/ReleaseAcl.ps1"
Assert-ApologyAdministrator
$basePath = [IO.Path]::GetFullPath($Base)
$client = Join-Path $basePath 'Apology/Client'
$reshade = Join-Path $basePath 'ReShade'
$state = Join-Path $basePath 'Apology/ReleaseState'
$gate = Join-Path $client 'Apology.update.lock'
$policy = Get-Content -LiteralPath "$PSScriptRoot/files.json" -Raw | ConvertFrom-Json -AsHashtable
$directories = @(Get-ApologyReleaseDirectories $policy $client $reshade)
$paths = [ordered]@{}
foreach ($directory in $directories) { $paths[$directory.Key] = $directory.Value }
foreach ($root in 'client', 'reshade') {
    $directory = if ($root -eq 'client') { $client } else { $reshade }
    foreach ($file in $policy[$root]) { $paths[(Join-Path $directory $file)] = 'File' }
}
$paths[(Join-Path $client 'Apology.release')] = 'File'
$paths[$gate] = 'File'

foreach ($directory in $directories) { Assert-PlainApologyPath $directory.Key }
if (!(Test-Path -LiteralPath $state)) {
    [IO.FileSystemAclExtensions]::Create([IO.DirectoryInfo]::new($state), (New-ApologyAcl Private))
}
Assert-ApologyAcl $state Private
Assert-ApologyClientStopped $client

if ($Restore) {
    if (Test-Path -LiteralPath (Join-Path $client 'Apology.release')) {
        throw 'Roll back the first signed installation before restoring its previous ACLs.'
    }
    $snapshotDir = Join-Path $state $Snapshot
    Assert-PlainApologyPath $snapshotDir
    $records = Get-Content -LiteralPath (Join-Path $snapshotDir 'acl.json') -Raw | ConvertFrom-Json
    foreach ($record in $records) {
        if (!$paths.Contains($record.Path)) { throw "Unexpected ACL snapshot path: $($record.Path)" }
        Assert-PlainApologyPath $record.Path
    }
    if ($gate -notin @($records.Path) -and (Test-Path -LiteralPath $gate)) {
        Assert-ApologyAcl $gate File
        [IO.File]::Delete($gate)
    }
    foreach ($record in $records) {
        $acl = Get-Acl -LiteralPath $record.Path
        $acl.SetSecurityDescriptorSddlForm($record.Sddl, [Security.AccessControl.AccessControlSections]'Access, Owner')
        Set-Acl -LiteralPath $record.Path -AclObject $acl
    }
    return
}

if (Test-Path -LiteralPath $gate) { throw 'Installation ACLs are already configured.' }
$records = foreach ($path in $paths.Keys) {
    if (Test-Path -LiteralPath $path) {
        Assert-PlainApologyPath $path
        [pscustomobject]@{ Path = $path; Sddl = (Get-Acl -LiteralPath $path).Sddl }
    } elseif ((Split-Path -Leaf $path) -notin @('ApologyLauncher.exe', 'Apology.release', 'Apology.update.lock')) {
        throw "Required installation file is missing: $path"
    }
}
$snapshotDir = Join-Path $state ('acl-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $snapshotDir | Out-Null
ConvertTo-Json -InputObject @($records) | Set-Content -LiteralPath (Join-Path $snapshotDir 'acl.json')
Write-Output "ACL rollback snapshot: $snapshotDir"

foreach ($entry in $paths.GetEnumerator()) {
    if (Test-Path -LiteralPath $entry.Key) {
        Set-ApologyAcl $entry.Key $entry.Value
        Assert-ApologyAcl $entry.Key $entry.Value
    }
}
if (!(Test-Path -LiteralPath $gate)) {
    $temporary = Join-Path $snapshotDir 'new-gate'
    [IO.File]::WriteAllBytes($temporary, [byte[]]@())
    Set-ApologyAcl $temporary File
    [IO.File]::Move($temporary, $gate)
}
Assert-ApologyAcl $gate File
