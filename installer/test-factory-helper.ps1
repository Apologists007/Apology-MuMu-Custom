[CmdletBinding()]
param([Parameter(Mandatory)][string]$SetupPath)

$ErrorActionPreference = 'Stop'
$setup = (Resolve-Path -LiteralPath $SetupPath).Path
$directory = Join-Path ([IO.Path]::GetTempPath()) ('apology-factory-helper-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $directory | Out-Null
$fixture = Join-Path $directory 'EngineSetup.exe'
try {
    foreach ($case in 'missing', 'unapproved') {
        if ($case -eq 'unapproved') {
            Set-Content -LiteralPath $fixture -Value 'This fixture must never be executed.' -Encoding ascii
        }
        $child = Start-Process -FilePath $setup -ArgumentList ('--install-factory-engine "' + $fixture + '" "' + $directory + '"') -WindowStyle Hidden -PassThru
        if (!$child.WaitForExit(15000)) {
            $child.Kill()
            throw "Factory helper did not exit for the $case file."
        }
        if ($child.ExitCode -ne 2101) {
            throw ("Factory helper returned 0x{0:X8} for the {1} file. Expected package verification code 2101." -f $child.ExitCode, $case)
        }
        Write-Output "Factory helper handled the $case file without crashing."
    }
} finally {
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture }
    Remove-Item -LiteralPath $directory
}
