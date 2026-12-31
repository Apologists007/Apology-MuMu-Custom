[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Candidate,
    [Parameter(Mandatory)][string]$OtaDirectory,
    [Parameter(Mandatory)][string]$DeliveryPublicConfig,
    [Parameter(Mandatory)][string]$ReleasePublicPem,
    [Parameter(Mandatory)][guid]$PilotLicenseId
)

$ErrorActionPreference = 'Stop'
$public = Get-Content -LiteralPath $DeliveryPublicConfig -Raw | ConvertFrom-Json
$pem = (Resolve-Path -LiteralPath $ReleasePublicPem).Path
$delivery = Join-Path $PSScriptRoot '../server/apology-license/scripts/release-r2.mjs'
$roots = @((Get-Item -LiteralPath $Candidate)) + @(Get-ChildItem -LiteralPath $OtaDirectory -Directory)
$plan = foreach ($root in $roots) {
    $manifest = Get-Item -LiteralPath (Join-Path $root.FullName 'manifest.jws')
    $archives = @(Get-ChildItem -LiteralPath $root.FullName -Filter 'Apology-*.zip' -File)
    if ($archives.Count -ne 1) { throw "Expected exactly one Apology ZIP in $($root.FullName)" }
    [pscustomobject]@{ Manifest = $manifest.FullName; Archive = $archives[0].FullName }
}
foreach ($release in $plan) {
    & node.exe $delivery publish $release.Manifest $release.Archive $pem $public.kid $public.audience --pilot ($PilotLicenseId.ToString())
    if ($LASTEXITCODE) { throw "Pilot publication stopped at $($release.Archive)" }
}
