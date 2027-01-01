[CmdletBinding()]
param([Parameter(Mandatory)][string]$Renderer, [string]$Client)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
. "$root\scripts\BuildEnvironment.ps1"
. "$root\scripts\ClientRoot.ps1"
Set-ApologyBuildEnvironment -Qt
if (!$Client) { $Client=Get-ApologyClientRoot }

# Never launch the installed copy or use it as the working directory.
$out=Join-Path $root ("build\native-settings-"+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path "$out\generic","$out\platforms" -Force | Out-Null
Copy-Item "$Client\Bluestacks.exe","$Client\HD-Player.exe","$Client\libsodium.dll","$Client\Qt6*.dll" $out
Copy-Item -LiteralPath $Renderer -Destination "$out\libRenderer.dll"
Copy-Item "$env:APOLOGY_QT_ROOT\plugins\platforms\qoffscreen.dll" "$out\platforms"
Push-Location $out
try {
    foreach ($exe in 'Bluestacks.exe','HD-Player.exe') {
        if ((Get-FileHash $exe).Hash -ne '88e9aee0fcf33469e4785a7d17e2a58f2aa37e14fc8bebf121e4eb047408b3ef') {
            throw "Unsupported test client $exe"
        }
    }
    if ((Get-FileHash 'libRenderer.dll').Hash -ne '50d47f45c6d1c675f23501b3e0052f6054348595e937aabb7db65ea39ddbcce8') {
        throw 'Unsupported audio renderer'
    }
    $source="$PSScriptRoot\native-settings.cpp"
    & moc.exe "-I$env:APOLOGY_QT_ROOT\include\QtGui" "-I$env:APOLOGY_QT_ROOT\include\QtCore" $source -o native-settings.moc
    if ($LASTEXITCODE) { throw 'moc failed' }
    & cl.exe /nologo /DQT_NO_DEBUG /DNDEBUG /EHsc /MD /std:c++17 /utf-8 /Zc:__cplusplus /permissive- "/I$out" /LD $source /Fe:generic\probe.dll Qt6Core.lib Qt6Widgets.lib Qt6Gui.lib advapi32.lib user32.lib
    if ($LASTEXITCODE) { throw 'Probe build failed' }

    foreach ($phase in 'edit','reopen','preset','timings') {
        # Force a cold recovery from the Apology profile, with no native preference cache.
        if ($phase -in 'reopen','preset') {
            Set-Content -LiteralPath "$out\testdata\XANTARES\NativeCppPreferences.ini" -Value '[audio]'
        }
        $exe=if ($phase -eq 'timings') {'HD-Player.exe'} else {'Bluestacks.exe'}
        $start=[Diagnostics.ProcessStartInfo]::new("$out\$exe",'-plugin eqtest')
        $start.WorkingDirectory=$out
        $start.UseShellExecute=$false
        $start.CreateNoWindow=$true
        $start.WindowStyle='Hidden'
        $start.Environment['APOLOGY_TEST_HOST']=$out.Replace('\','/')
        $start.Environment['APOLOGY_TEST_PHASE']=$phase
        $start.Environment['QT_QPA_PLATFORM']='offscreen'
        $start.Environment['QT_PLUGIN_PATH']=$out
        $start.Environment['QT_QPA_GENERIC_PLUGINS']='eqtest'
        $start.Environment['APPDATA']="$out\data"
        $start.Environment['LOCALAPPDATA']="$out\local"
        $process=[Diagnostics.Process]::Start($start)
        if (!$process.WaitForExit(10000)) { $process.Kill(); throw "Timeout in $phase" }
        Get-Content probe.log
        if ($process.ExitCode) { throw "Failed $phase ($($process.ExitCode))" }
    }
} finally {
    Pop-Location
}
