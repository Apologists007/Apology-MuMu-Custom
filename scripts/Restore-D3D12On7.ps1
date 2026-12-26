[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$destination = Join-Path $PSScriptRoot '..\reshade-6.9.1-apology\deps\d3d12on7'
$header = Join-Path $destination 'include\D3D12Downlevel.h'
if (Test-Path -LiteralPath $header -PathType Leaf) { return }

$url = 'https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.d3d12on7/1.1.0/microsoft.direct3d.d3d12on7.1.1.0.nupkg'
$expectedHash = 'C0C4D597537ECC1C777FA3B5523E5CCDE0B9984B88FB9F37B2385E1D687BF536'
$package = Join-Path ([IO.Path]::GetTempPath()) ("apology-d3d12on7-$([guid]::NewGuid().ToString('N')).zip")
try {
    Invoke-WebRequest -Uri $url -OutFile $package
    if ((Get-FileHash -LiteralPath $package).Hash -ne $expectedHash) {
        throw 'Direct3D12On7 package SHA-256 mismatch.'
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    try {
        New-Item -ItemType Directory -Path (Split-Path -Parent $header) -Force | Out-Null
        [IO.Compression.ZipFileExtensions]::ExtractToFile(
            $zip.GetEntry('LICENSE.txt'), (Join-Path $destination 'LICENSE.txt'), $true)
        [IO.Compression.ZipFileExtensions]::ExtractToFile(
            $zip.GetEntry('include/D3D12Downlevel.h'), $header, $true)
    } finally {
        $zip.Dispose()
    }
} finally {
    if (Test-Path -LiteralPath $package) { Remove-Item -LiteralPath $package }
}
