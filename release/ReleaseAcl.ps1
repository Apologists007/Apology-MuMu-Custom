function Assert-ApologyAdministrator {
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if (!$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run from an elevated PowerShell 7 session.'
    }
}

function Assert-PlainApologyPath([string]$Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Reparse point: $Path" }
    $parent = Split-Path -Parent $item.FullName
    if ($parent -and $parent -ne $item.FullName) { Assert-PlainApologyPath $parent }
}

# Client root permits creating and replacing player data, but grants no DELETE_CHILD.
# Explicitly protected children cannot be overwritten, deleted or renamed by Users.
$script:releaseAcl = @{
    Private = 'O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)'
    Directory = 'O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1200a9;;;BU)(A;OICI;0x1200a9;;;AC)'
    Client = 'O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200af;;;BU)(A;OICIIO;0x1301bf;;;BU)'
    File = 'O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU)(A;;0x1200a9;;;AC)'
}

function New-ApologyAcl([string]$Kind) {
    $acl = if ($Kind -eq 'File') {
        [Security.AccessControl.FileSecurity]::new()
    } else {
        [Security.AccessControl.DirectorySecurity]::new()
    }
    $acl.SetSecurityDescriptorSddlForm($script:releaseAcl[$Kind])
    $acl
}

function Set-ApologyAcl([string]$Path, [string]$Kind) {
    Assert-PlainApologyPath $Path
    Set-Acl -LiteralPath $Path -AclObject (New-ApologyAcl $Kind)
}

function Assert-ApologyAcl([string]$Path, [string]$Kind) {
    Assert-PlainApologyPath $Path
    $sections = [Security.AccessControl.AccessControlSections]'Access, Owner'
    $actual = (Get-Acl -LiteralPath $Path).GetSecurityDescriptorSddlForm($sections)
    $expected = (New-ApologyAcl $Kind).GetSecurityDescriptorSddlForm($sections)
    if (($actual -creplace 'D:PAI', 'D:P') -cne $expected) {
        throw "Unexpected ACL for $Path. Inspect the installation before continuing."
    }
}

function Get-ApologyReleaseDirectories($Policy, [string]$Client, [string]$ReShade) {
    $map = [ordered]@{}
    $map[(Split-Path -Parent $Client)] = 'Directory'
    $map[$Client] = 'Client'
    foreach ($file in $Policy.client) {
        $directory = Split-Path -Parent (Join-Path $Client $file)
        while ($directory -ne $Client) {
            $map[$directory] = 'Directory'
            $directory = Split-Path -Parent $directory
        }
    }
    $map[$ReShade] = 'Directory'
    $map.GetEnumerator() | Sort-Object { $_.Key.Length }
}

function Assert-ApologyClientStopped([string]$Client) {
    . "$PSScriptRoot/../scripts/ClientRoot.ps1"
    $paths = @(Get-ApologyClientPaths $Client)
    $running = Get-Process Bluestacks,HD-Player,ApologyCapture,ApologyLauncher,dotnet -ErrorAction SilentlyContinue
    foreach ($process in $running) {
        if (!$process.Path -and $process.Name -ne 'dotnet') {
            throw "Cannot confirm that $($process.Name) belongs to another installation."
        }
        foreach ($path in $paths) {
            if ($process.Path -and $process.Path.StartsWith(($path + '\'), [StringComparison]::OrdinalIgnoreCase)) {
                throw 'Close the selected Apology client, guest, sensors and recording before changing the release.'
            }
        }
    }
}
