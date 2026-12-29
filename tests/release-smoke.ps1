[CmdletBinding()]
param([string]$ClientRoot = "$env:ProgramData/Apology/Client")

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$policy = Get-Content -LiteralPath "$repo/release/files.json" -Raw | ConvertFrom-Json
$fixture = Join-Path $repo ('.local/release-smoke-' + [guid]::NewGuid().ToString('N'))
foreach ($path in @($policy.client) + @('Apology.release', 'Apology.update.lock')) {
    $target = Join-Path $fixture $path
    New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
    [IO.File]::Copy((Join-Path $ClientRoot $path), $target)
}

function Confirm-LaunchCheck([string]$Case, [int]$Expected, [string]$Diagnostic) {
    $log = Join-Path $fixture "$Case.err"
    $options = @{
        ArgumentList = '--verify-only'; Wait = $true; PassThru = $true; RedirectStandardError = $log
    }
    $process = Start-Process (Join-Path $fixture 'ApologyLauncher.exe') @options
    if ($process.ExitCode -ne $Expected -or ($Diagnostic -and
        (Get-Content -LiteralPath $log -Raw -Encoding utf8) -notmatch $Diagnostic)) {
        throw "$Case failed. Exit code $($process.ExitCode), diagnostic $log"
    }
    Write-Output "Passed: $Case"
}

Confirm-LaunchCheck 'intact' 0
$manifest = Join-Path $fixture 'Apology.release'
$original = [IO.File]::ReadAllBytes($manifest)
$bad = $original.Clone()
$bad[0] = $bad[0] -bxor 1
[IO.File]::WriteAllBytes($manifest, $bad)
Confirm-LaunchCheck 'modified-signature' 1 'Подпись'
[IO.File]::WriteAllBytes($manifest, $original)

[IO.File]::Move($manifest, "$manifest.saved")
Confirm-LaunchCheck 'missing-manifest' 1 'Apology.release'
[IO.File]::Move("$manifest.saved", $manifest)

$worker = Join-Path $fixture 'generic/ApologyCapture.exe'
$original = [IO.File]::ReadAllBytes($worker)
$bad = $original.Clone()
$bad[-1] = $bad[-1] -bxor 1
[IO.File]::WriteAllBytes($worker, $bad)
Confirm-LaunchCheck 'modified-component-same-size' 1 'SHA-256'
[IO.File]::WriteAllBytes($worker, $original[0..1023])
Confirm-LaunchCheck 'truncated-component' 1 'Размер'
[IO.File]::Delete($worker)
Confirm-LaunchCheck 'missing-component' 1 'ApologyCapture.exe'
[IO.File]::WriteAllBytes($worker, $original)

$lock = [IO.File]::Open((Join-Path $fixture 'Apology.update.lock'), 'Open', 'ReadWrite', 'None')
try {
    Confirm-LaunchCheck 'update-in-progress' 1 'Apology.update.lock'
} finally {
    $lock.Dispose()
}
Confirm-LaunchCheck 'restored' 0
