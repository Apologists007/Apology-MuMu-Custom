[CmdletBinding(DefaultParameterSetName='Stock')]
param(
    [Parameter(ParameterSetName='Extras')][switch]$Extras,
    [Parameter(ParameterSetName='Motion')][switch]$Motion,
    [Parameter(ParameterSetName='Empty')][switch]$Empty
)

$ErrorActionPreference='Stop'
$source=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $source
. (Join-Path (Split-Path -Parent $source) 'scripts\BuildEnvironment.ps1')
Set-ApologyBuildEnvironment
$testRoot=Join-Path "$source\.build" ("smoke-"+[guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Path $testRoot | Out-Null
& cl.exe /nologo /std:c++17 /DIMGUI_DISABLE_OBSOLETE_FUNCTIONS /DIMGUI_DISABLE_FILE_FUNCTIONS /DIMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS /EHsc /MT /utf-8 /Iinclude /Ires /Ideps/imgui /Ideps/glad/target/include "/Fo:$testRoot\smoke.obj" "/Fe:$testRoot\smoke.exe" tools/apology-smoke.cpp user32.lib gdi32.lib opengl32.lib advapi32.lib
if($LASTEXITCODE){throw 'Smoke compilation failed'}
$testExe="$testRoot\smoke.exe"
if ($Extras) {
    # Exercise Apology renderer detection in an isolated directory.
    $renderer = Join-Path $testRoot 'Apology/Client'
    New-Item -ItemType Directory -Path $renderer | Out-Null
    Copy-Item -LiteralPath $testExe -Destination (Join-Path $renderer 'HD-Player.exe')
    $testExe=Join-Path $renderer 'HD-Player.exe'
}
foreach($api in 'opengl','vulkan'){
 if ($Motion -and $api -ne 'vulkan') { continue }
 $stage=Join-Path $testRoot $api
 New-Item -ItemType Directory -Path $stage | Out-Null
 Copy-Item -LiteralPath .build/ReShade64.dll -Destination $stage
 $env:RESHADE_BASE_PATH_OVERRIDE=$stage
 $env:VK_LAYER_PATH=$stage
 $env:VK_LOADER_LAYERS_DISABLE='~implicit~'
 @'
{"file_format_version":"1.0.0","layer":{"name":"VK_LAYER_apology_smoke","type":"GLOBAL","library_path":".\\ReShade64.dll","api_version":"1.3.268","implementation_version":"1","description":"Test ReShade layer"}}
'@ | Set-Content "$stage\apology-smoke.json" -Encoding ascii
 @'
[GENERAL]
PresetPath=.\Smoke.ini
EffectSearchPaths=.\
SkipLoadingDisabledEffects=1
PerformanceMode=1
[INPUT]
[OVERLAY]
ShowFPS=0
TutorialProgress=4
'@ | Set-Content "$stage\ReShade.ini" -Encoding ascii
 'Techniques=ApologySmoke@Smoke.fx' | Set-Content "$stage\Smoke.ini" -Encoding ascii
 'Techniques=ApologySmoke@Smoke.fx' | Set-Content "$stage\Imported.ini" -Encoding ascii
 'Techniques=IncomingEffect@MissingShader.fx' | Set-Content "$stage\NeedsPack.ini" -Encoding ascii
 if ($Empty) { 'Techniques=' | Set-Content "$stage\Smoke.ini" -Encoding ascii }
 $pixelShader = if ($Motion) {
@"
uniform uint frame < source = "framecount"; >;
float4 PS(float4 pos : SV_Position) : SV_Target
{
    uint x=uint(pos.x), y=uint(pos.y);
    float v=frac(float((x+frame)%37)/37.0 + float(y%23)/35.0);
    if (frame==213) v=frac(float((x+frame+151)%37)/37.0 + float((y+13)%23)/35.0);
    if (frame==223) v=0;
    if (abs(pos.x-180)<20) v=x>=180 ? 1 : 0;
    if (abs(pos.x-300)<20) v=x==300 ? .49+.04*(frame%2) : (x<300 ? .2 : .8);
    if (abs(pos.x-420)<20) v=x>=410+(y/3)%18 ? 1 : 0;
    if (abs(pos.x-962)<24) v=x<962+(frame%2) ? 1 : 0;
    if (abs(pos.y-702)<20) v=y<702+(frame%2) ? 1 : 0;
    return float4(v,v,v,1.0);
}
"@
 } else { 'float4 PS() : SV_Target { return float4(0.2, 0.4, 0.6, 1.0); }' }
 @"
float4 VS(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0.0, 1.0);
}
$pixelShader
technique ApologySmoke
{
    pass { VertexShader = VS; PixelShader = PS; }
}
"@ | Set-Content "$stage\Smoke.fx" -Encoding ascii
 $manifest="$stage\apology-smoke.json"
 $registration='HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers'
 $created=$false
 $registered=$false
 try {
   if($api -eq 'vulkan'){
     $env:DISABLE_VK_LAYER_reshade_1='1'
   }
   if($api -eq 'vulkan' -and !$Motion){
     if(!(Test-Path -LiteralPath $registration)){
       New-Item -Path $registration | Out-Null
       $created=$true
     }
     New-ItemProperty -LiteralPath $registration -Name $manifest -Value 0 -PropertyType DWord | Out-Null
     $registered=$true
   }
   $mode = if ($Motion) { 'motion' } elseif ($Empty) { 'empty' } elseif ($Extras) { '' } else { 'stock' }
   $test=Start-Process -WindowStyle Hidden -FilePath $testExe -ArgumentList ('"{0}" "{1}" {2}' -f "$stage\ReShade64.dll",$api,$mode) -PassThru -RedirectStandardOutput "$stage\stdout.log" -RedirectStandardError "$stage\stderr.log"
   $timeout = if ($Motion) { 65000 } else { 22000 }
   if(!$test.WaitForExit($timeout)){
     Stop-Process -Id $test.Id
     throw "$api smoke timed out. See $stage"
   }
   Get-Content "$stage\stdout.log","$stage\stderr.log"
   if($test.ExitCode){throw "$api smoke exited with $($test.ExitCode). See $stage"}
   if ($Empty -and (Select-String -LiteralPath "$stage\ReShade.log" -Pattern "compiled .*Smoke\.fx" -Quiet)) {
     throw "$api compiled an inactive shader with an empty preset"
   }
   if (!$Extras) { continue }
   foreach ($file in 'Imported.ini','NeedsPack.ini') {
     if ((Get-FileHash -LiteralPath "$stage\$file").Hash -ne (Get-FileHash -LiteralPath "$stage\Apology-Presets\$file").Hash) {
       throw "$api imported preset differs from the source. See $stage"
     }
   }
   if (!(Select-String -LiteralPath "$stage\ReShade.ini" -Pattern '^KeyOverlay=121,0,0,0$' -Quiet)) {
     throw "$api did not persist F10. See $stage"
   }
   $restarted=Start-Process -WindowStyle Hidden -FilePath $testExe -ArgumentList ('"{0}" "{1}" restart' -f "$stage\ReShade64.dll",$api) -PassThru -RedirectStandardOutput "$stage\restart.log" -RedirectStandardError "$stage\restart-error.log"
   if(!$restarted.WaitForExit(22000)){
     Stop-Process -Id $restarted.Id
     throw "$api restart smoke timed out. See $stage"
   }
   Get-Content "$stage\restart.log","$stage\restart-error.log"
   if($restarted.ExitCode){throw "$api restart smoke failed. See $stage"}
   $thumb=Join-Path $stage 'Smoke.ini.apology.png'
   if(!(Test-Path -LiteralPath $thumb)){throw "$api did not create the preset thumbnail. See $stage"}
   Add-Type -AssemblyName System.Drawing
   $image=[System.Drawing.Bitmap]::new($thumb)
   try {
     $pixel=$image.GetPixel([int]($image.Width/2),[int]($image.Height/2))
     if([Math]::Abs($pixel.R-51) -gt 4 -or [Math]::Abs($pixel.G-102) -gt 4 -or [Math]::Abs($pixel.B-153) -gt 4){
       throw "$api thumbnail is not the processed effect frame: $pixel"
     }
     "$api thumbnail: $($image.Width)x$($image.Height), processed RGB $($pixel.R)/$($pixel.G)/$($pixel.B)"
   } finally {$image.Dispose()}
 } finally {
   if($registered){Remove-ItemProperty -LiteralPath $registration -Name $manifest}
   if($created){
     $key=Get-Item -LiteralPath $registration
     if($key.ValueCount -eq 0 -and $key.SubKeyCount -eq 0){Remove-Item -LiteralPath $registration}
   }
 }
}
$testRoot
