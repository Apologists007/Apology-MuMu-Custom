[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $Candidate,
    [Parameter(Mandatory)][string] $Output,
    [string] $WorkingClient = 'C:\ProgramData\Apology\Client'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Candidate).Path
$working = (Resolve-Path -LiteralPath $WorkingClient).Path
$output = [IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $output) { throw 'Output already exists' }
foreach ($protected in $root,$working) {
    if ($output.StartsWith($protected.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Choose a separate output directory' }
}
$factoryHash = 'AF4035E9D0C6F398A868DDE6D3A24E768A1395991943204B59AAD7DFE54842C1'
$workingHash = '85E020594419168CE9E9E453C834B7301E4C8B8DF9E9EAAA2A713CCF64DD3B80'
$payload = Join-Path $root 'Apology-102.0.7.zip'
$manifest = Join-Path $root 'manifest.jws'
$body = (Get-Content -LiteralPath $manifest -Raw).Trim().Split('.')[1].Replace('-','+').Replace('_','/')
$body = $body.PadRight([int]([Math]::Ceiling($body.Length / 4) * 4), '=')
$release = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($body)) | ConvertFrom-Json
$actual = [Convert]::ToBase64String([byte[]]([regex]::Matches((Get-FileHash -LiteralPath $payload).Hash,'..') |
    ForEach-Object { [Convert]::ToByte($_.Value,16) })).TrimEnd('=').Replace('+','-').Replace('/','_')
if ($release.version -cne '102.0.7' -or $release.sha256 -cne $actual -or $release.bytes -ne (Get-Item -LiteralPath $payload).Length) {
    throw 'Full release does not match its manifest'
}
$a = Join-Path $output 'A-Factory'
$b = Join-Path $output 'B-Working'
New-Item -ItemType Directory -Path $output | Out-Null
New-Item -ItemType Directory -Path $a,$b | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$inner = Join-Path $output 'FactoryClient.zip'
$outer = [IO.Compression.ZipFile]::OpenRead($payload)
try {
    [IO.Compression.ZipFileExtensions]::ExtractToFile($outer.GetEntry('FactoryClient.zip'), $inner)
    $baseline = [ordered]@{}
    foreach ($name in 'Apology.release','Apology.components') {
        $stream = $outer.GetEntry($name).Open()
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $baseline[$name] = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
        finally { $stream.Dispose(); $sha.Dispose() }
    }
} finally { $outer.Dispose() }
$archive = [IO.Compression.ZipFile]::OpenRead($inner)
try {
    foreach ($name in 'Bluestacks.exe','HD-Player.exe') {
        $destination = Join-Path $a $name
        [IO.Compression.ZipFileExtensions]::ExtractToFile($archive.GetEntry($name), $destination)
        if ((Get-FileHash -LiteralPath $destination).Hash -ne $factoryHash) { throw 'Unexpected factory host' }
        Copy-Item -LiteralPath (Join-Path $working $name) -Destination $b
        if ((Get-FileHash -LiteralPath (Join-Path $b $name)).Hash -ne $workingHash) { throw 'Unexpected working host' }
    }
} finally { $archive.Dispose(); Remove-Item -LiteralPath $inner }
Add-Type -TypeDefinition @'
public static class EngineComparison {
    public static int Count(byte[] factory, byte[] working) {
        if (factory.Length != working.Length) return -1;
        int changes = 0;
        for (int i = 0; i < factory.Length; ++i) if (factory[i] != working[i]) ++changes;
        return changes;
    }
}
'@
$changes = [EngineComparison]::Count([IO.File]::ReadAllBytes((Join-Path $a 'Bluestacks.exe')),
    [IO.File]::ReadAllBytes((Join-Path $b 'Bluestacks.exe')))
if ($changes -ne 7) { throw "Expected seven different bytes, found $changes" }
@{version='102.0.7';changed_bytes=$changes;variants=@{A=$factoryHash;B=$workingHash};baseline=$baseline} |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output 'comparison.json') -Encoding UTF8
Copy-Item -LiteralPath $payload,$manifest,(Join-Path $root 'ApologySetup.exe') -Destination $output
Copy-Item -LiteralPath "$PSScriptRoot\Set-ComparisonEngine.ps1","$PSScriptRoot\Engine-Comparison.md","$PSScriptRoot\Apology-Input-Diagnostics.cmd" -Destination $output
Write-Output $output
