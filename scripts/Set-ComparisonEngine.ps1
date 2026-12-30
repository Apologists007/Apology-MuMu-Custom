[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('A','B')][string] $Variant,
    [Parameter(Mandatory)][string] $LabClient,
    [Parameter(Mandatory)][switch] $IsolatedWindows
)

$ErrorActionPreference = 'Stop'
if (!$IsolatedWindows) { throw 'Use a separate Windows installation or an isolated VM' }
$root = (Resolve-Path -LiteralPath $LabClient).Path.TrimEnd('\')
$protected = @("$env:ProgramData\Apology\Client", "$env:ProgramData\XANTARES\Client", "$env:LOCALAPPDATA\Apology\Client")
if ($protected | Where-Object { $root -eq $_ -or $root.StartsWith($_.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) }) {
    throw 'The live or default client path is protected. Use a custom lab path.'
}
$dir = Get-Item -LiteralPath $root
while ($dir) {
    if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Reparse points are not supported' }
    $dir = $dir.Parent
}
if (Get-Process -Name Bluestacks,HD-Player,MuMuNxHeadless,ApologyLauncher,ApologyUpdater -ErrorAction SilentlyContinue) {
    throw 'Close Apology and Android before changing the lab variant'
}
$meta = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'comparison.json') | ConvertFrom-Json
$installed = (Get-Content -Raw -LiteralPath (Join-Path $root '.apology-setup\installed')).Trim()
if ($meta.version -cne '102.0.7' -or $installed -cne '102.0.7') { throw 'A dedicated 102.0.7 installation is required' }
foreach ($name in 'Apology.release','Apology.components') {
    if ((Get-FileHash -LiteralPath (Join-Path $root $name)).Hash -ne $meta.baseline.$name) { throw "Wrong baseline: $name" }
}

$factory = 'AF4035E9D0C6F398A868DDE6D3A24E768A1395991943204B59AAD7DFE54842C1'
$working = '85E020594419168CE9E9E453C834B7301E4C8B8DF9E9EAAA2A713CCF64DD3B80'
$selected = if ($Variant -eq 'A') { $factory } else { $working }
$assets = if ($Variant -eq 'A') { 'A-Factory' } else { 'B-Working' }
$names = 'Bluestacks.exe','HD-Player.exe'
$transaction = Join-Path $root '.apology-engine-comparison'
$commitMarker = Join-Path $transaction 'committed'
function Finish-Transaction([bool] $Keep) {
    $folder = Get-Item -LiteralPath $transaction
    if ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Invalid transaction directory' }
    foreach ($name in $names) {
        $next = Join-Path $transaction "$name.next"
        if (Test-Path -LiteralPath $next -PathType Leaf) { Remove-Item -LiteralPath $next }
        $backup = Join-Path $transaction "$name.previous"
        if (!(Test-Path -LiteralPath $backup -PathType Leaf)) { continue }
        if ((Get-FileHash -LiteralPath $backup).Hash -notin $factory,$working) { throw 'Invalid rollback copy' }
        if ($Keep) { Remove-Item -LiteralPath $backup }
        else { [IO.File]::Replace($backup, (Join-Path $root $name), [NullString]::Value) }
    }
    if (Test-Path -LiteralPath $commitMarker -PathType Leaf) { Remove-Item -LiteralPath $commitMarker }
    [IO.Directory]::Delete($transaction)
}
$guard = [Threading.Mutex]::new($false,'Local\Apology.EngineComparison')
$acquired = $false
try {
    try { $acquired = $guard.WaitOne(0) } catch [Threading.AbandonedMutexException] { $acquired = $true }
    if (!$acquired) { throw 'Another lab engine transaction is active' }
    foreach ($name in $names) {
        if ((Get-FileHash -LiteralPath (Join-Path $PSScriptRoot "$assets\$name")).Hash -ne $selected) { throw "Variant payload mismatch: $name" }
        $current = Get-Item -LiteralPath (Join-Path $root $name)
        if (($current.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            (Get-FileHash -LiteralPath $current.FullName).Hash -notin $factory,$working) { throw "Unknown lab engine: $name" }
    }
    if (Test-Path -LiteralPath $transaction) { Finish-Transaction (Test-Path -LiteralPath $commitMarker -PathType Leaf) }
    New-Item -ItemType Directory -Path $transaction | Out-Null
    $committed = $false
    try {
        foreach ($name in $names) {
            Copy-Item -LiteralPath (Join-Path $PSScriptRoot "$assets\$name") -Destination (Join-Path $transaction "$name.next")
        }
        foreach ($name in $names) {
            $next = Join-Path $transaction "$name.next"
            if ((Get-FileHash -LiteralPath $next).Hash -ne $selected) { throw 'Staged engine changed' }
            [IO.File]::Replace($next, (Join-Path $root $name), (Join-Path $transaction "$name.previous"))
        }
        foreach ($name in $names) {
            if ((Get-FileHash -LiteralPath (Join-Path $root $name)).Hash -ne $selected) { throw 'Installed variant failed verification' }
        }
        [IO.File]::WriteAllText($commitMarker, '1')
        $committed = $true
    } finally { Finish-Transaction $committed }
} finally {
    if ($acquired) { $guard.ReleaseMutex() }
    $guard.Dispose()
}
Write-Output "Variant $Variant verified. Both host entry points have SHA-256 $selected."
