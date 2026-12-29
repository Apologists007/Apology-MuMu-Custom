[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BackendDirectory,
    [ValidateSet('Database', 'WorkerSecrets', 'RootKey')][string]$Kind = 'Database',
    [string]$RecipientCertificate
)

$ErrorActionPreference = 'Stop'
$backend = (Resolve-Path -LiteralPath $BackendDirectory).Path
$production = Join-Path $backend '.deploy/prod'
$configPath = Join-Path $production 'public.json'
$config = Get-Content -LiteralPath $configPath -Raw | ConvertFrom-Json
$binding = $config.d1_databases
if ($config.name -ne 'apology-license-prod' -or $config.vars.AUD -ne 'apology.license.prod' -or
    $binding.Count -ne 1 -or $binding[0].binding -ne 'DB' -or $binding[0].database_name -ne 'apology-prod') {
    throw 'Expected the Apology production Worker and its production DB binding'
}

$backup = Join-Path $production 'backups'
$null = New-Item -Path $backup -ItemType Directory -Force
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
& icacls.exe $backup '/inheritance:r' '/grant:r' ("*" + $sid + ':(OI)(CI)F') | Out-Null
if ($LASTEXITCODE) { throw 'Could not restrict the backup directory' }

$stamp = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffffffZ')
$scratchSql = Join-Path $backup "$stamp.sql"
$scratchArchive = Join-Path $backup "$stamp.zip"
$format = if ($RecipientCertificate) { 'cms' } else { 'dpapi' }
$destination = Join-Path $backup "$stamp-$Kind.$format"
try {
    $source = switch ($Kind) {
        'Database' {
            $wrangler = Join-Path $backend 'node_modules/.bin/wrangler.cmd'
            Push-Location $backend
            try {
                & $wrangler d1 export DB --remote --config $configPath --output $scratchSql *> $null
                if ($LASTEXITCODE) { throw 'D1 export failed' }
            } finally {
                Pop-Location
            }
            & node.exe --disable-warning=ExperimentalWarning "$PSScriptRoot/verify-d1-backup.mjs" $scratchSql | Out-Host
            if ($LASTEXITCODE) { throw 'D1 export failed the restore check' }
            $scratchSql
        }
        'WorkerSecrets' {
            $files = 'public.json', 'admin.json', 'public-secrets.json', 'admin-secrets.json',
                'client-public.json', 'pin-keyset.sql' | ForEach-Object { Join-Path $production $_ }
            Compress-Archive -LiteralPath $files -DestinationPath $scratchArchive
            $scratchArchive
        }
        'RootKey' { Join-Path $production 'OFFLINE-ROOT-PRIVATE.pem' }
    }

    $plaintext = [IO.File]::ReadAllBytes($source)
    if ($RecipientCertificate) {
        $certificate = (Resolve-Path -LiteralPath $RecipientCertificate).Path
        Protect-CmsMessage -To $certificate -Content ([Convert]::ToBase64String($plaintext)) -OutFile $destination
    } else {
        $scope = [Security.Cryptography.DataProtectionScope]::CurrentUser
        $ciphertext = [Security.Cryptography.ProtectedData]::Protect($plaintext, $null, $scope)
        $recovered = [Security.Cryptography.ProtectedData]::Unprotect($ciphertext, $null, $scope)
        if ([Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($plaintext)) -ne
            [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($recovered))) {
            throw 'DPAPI backup failed the decryption check'
        }
        [IO.File]::WriteAllBytes($destination, $ciphertext)
    }

    Get-FileHash -LiteralPath $destination -Algorithm SHA256
} finally {
    foreach ($scratch in $scratchSql, $scratchArchive) {
        if (Test-Path -LiteralPath $scratch -PathType Leaf) {
            Remove-Item -LiteralPath $scratch
        }
    }
}
