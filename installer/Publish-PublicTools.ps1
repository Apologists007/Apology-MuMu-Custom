[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Setup,
    [Parameter(Mandatory)][string]$Uninstaller,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$wrangler = Join-Path $repo 'server/apology-license/node_modules/wrangler/bin/wrangler.js'
$config = Join-Path $PSScriptRoot 'public-downloads/wrangler.jsonc'
$assets = Join-Path $repo 'build/public-downloads'
$items = [ordered]@{
    'ApologySetup.exe' = Get-Item -LiteralPath $Setup
    'ApologyUninstaller.exe' = Get-Item -LiteralPath $Uninstaller
}
foreach ($item in $items.Values) {
    if ($item.PSIsContainer -or !$item.Length -or $item.Length -gt 25MB -or
        $item.Extension -ine '.exe' -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular Windows executable under 25 MiB: $($item.Name)"
    }
}
New-Item -ItemType Directory -Force -Path $assets | Out-Null
$expected = @($items.Keys) + '_headers'
if (Get-ChildItem -LiteralPath $assets -Force | Where-Object Name -cnotin $expected) {
    throw 'Public tools staging contains an unexpected item'
}
foreach ($name in $items.Keys) {
    $destination = Join-Path $assets $name
    if ($items[$name].FullName -ine $destination) {
        Copy-Item -LiteralPath $items[$name].FullName -Destination $destination -Force
    }
}
@'
/ApologySetup.exe
  Content-Disposition: attachment; filename="ApologySetup.exe"
  Content-Type: application/octet-stream
  X-Content-Type-Options: nosniff

/ApologyUninstaller.exe
  Content-Disposition: attachment; filename="ApologyUninstaller.exe"
  Content-Type: application/octet-stream
  X-Content-Type-Options: nosniff
'@ | Set-Content -LiteralPath (Join-Path $assets '_headers') -Encoding ascii
Push-Location (Join-Path $repo 'server/apology-license')
try {
    $arguments = @('deploy','--config',$config)
    if ($DryRun) { $arguments += '--dry-run' }
    & node.exe $wrangler @arguments
    if ($LASTEXITCODE) { throw 'Cloudflare public tools deployment failed' }
} finally { Pop-Location }
