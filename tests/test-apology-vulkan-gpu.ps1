param([Parameter(Mandatory)][string]$VulkanLoader)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'reshade-6.9.1-apology'
$loader = (Resolve-Path -LiteralPath $VulkanLoader).Path
. (Join-Path $root 'scripts\BuildEnvironment.ps1')
Set-ApologyBuildEnvironment

$test = Join-Path $source ('.build/gpu-test-' + [guid]::NewGuid().ToString('N'))
$client = Join-Path $test 'Apology/Client'
New-Item -ItemType Directory $client | Out-Null
$player = Join-Path $client 'HD-Player.exe'
& cl.exe /nologo /std:c++17 /EHsc /MT "/I$source/deps/glad/target/include" "/Fo$test/" "/Fe$player" "$PSScriptRoot/apology-vulkan-gpu.cpp" advapi32.lib
if ($LASTEXITCODE) { throw 'GPU test compilation failed' }
Copy-Item -LiteralPath "$source/.build/ReShade64.dll" -Destination $client
$manifest = '{"file_format_version":"1.0.0","layer":{"name":"VK_LAYER_apology_gpu_test","type":"GLOBAL","library_path":".\\ReShade64.dll","api_version":"1.3.268","implementation_version":"1","description":"Apology GPU selection test"}}'
Set-Content -LiteralPath "$client/test-layer.json" -Value $manifest -Encoding ascii

function Invoke-GpuTest([bool]$ForceNvidia, [string]$Driver) {
    $selection = [int]$ForceNvidia
    Set-Content -LiteralPath "$client/ReShade.ini" -Value @('[APOLOGY]', "ForceNvidiaVulkan=$selection") -Encoding ascii
    $start = [Diagnostics.ProcessStartInfo]::new($player)
    $start.ArgumentList.Add($loader)
    $start.UseShellExecute = $false
    $start.RedirectStandardOutput = $true
    $start.Environment['VK_LAYER_PATH'] = $client
    $start.Environment['VK_LOADER_LAYERS_DISABLE'] = '~implicit~'
    $start.Environment['DISABLE_VK_LAYER_reshade_1'] = '1'
    $start.Environment['RESHADE_BASE_PATH_OVERRIDE'] = $client
    foreach ($name in @('VK_DRIVER_FILES', 'VK_ICD_FILENAMES', 'VK_ADD_DRIVER_FILES', 'VK_LOADER_DRIVERS_SELECT', 'VK_LOADER_DRIVERS_DISABLE')) {
        $null = $start.Environment.Remove($name)
    }
    if ($Driver) { $start.Environment['VK_LOADER_DRIVERS_SELECT'] = $Driver }
    $process = [Diagnostics.Process]::Start($start)
    try {
        $output = $process.StandardOutput.ReadToEndAsync()
        if (!$process.WaitForExit(15000)) {
            $process.Kill()
            throw "GPU test timed out. See $client/ReShade.log"
        }
        if ($process.ExitCode) { throw "GPU test (force=$ForceNvidia; driver=$Driver) exited with $($process.ExitCode). $($output.GetAwaiter().GetResult()) See $client/ReShade.log" }
        return $output.GetAwaiter().GetResult()
    } finally { $process.Dispose() }
}

$auto = Invoke-GpuTest $false ''
if ($auto -notmatch '(?mi)^device 10de ' -or $auto -notmatch '(?mi)^device 8086 ') {
    throw "This test requires a Vulkan system with Intel and discrete NVIDIA. Observed: $auto"
}
$forced = Invoke-GpuTest $true ''
if ($forced -notmatch '(?mi)^device 10de ' -or $forced -notmatch '(?mi)^group 10de ' -or
    $forced -notmatch 'NVIDIA logical device created' -or $forced -match '(?mi)^(device|group) (?!10de )') {
    throw "NVIDIA selection did not filter both device and group enumeration. Observed: $forced"
}
$fallback = Invoke-GpuTest $true 'igvk64.json'
if ($fallback -notmatch '(?mi)^device 8086 ' -or $fallback -notmatch '(?mi)^group 8086 ' -or $fallback -match '(?mi)^(device|group) (?!8086 )') {
    throw "NVIDIA selection did not fall back to Intel. Observed: $fallback"
}
Write-Output "Automatic GPU selection:`n$auto"
Write-Output "NVIDIA selected:`n$forced"
Write-Output "NVIDIA unavailable:`n$fallback"
