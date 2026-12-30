@echo off
setlocal
set "APOLOGY_INPUT_DIAGNOSTICS=%~f0"
set "APOLOGY_INPUT_MODE=%~1"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$source=[IO.File]::ReadAllText($env:APOLOGY_INPUT_DIAGNOSTICS); $marker='#'+' APOLOGY_INPUT_POWERSHELL'; & ([scriptblock]::Create($source.Substring($source.IndexOf($marker)+$marker.Length)))"
set "APOLOGY_INPUT_EXIT=%ERRORLEVEL%"
if /i not "%APOLOGY_INPUT_MODE%"=="--inventory" pause
exit /b %APOLOGY_INPUT_EXIT%
# APOLOGY_INPUT_POWERSHELL
$ErrorActionPreference = 'Stop'
$inventoryOnly = $env:APOLOGY_INPUT_MODE -eq '--inventory'
$managed = $env:APOLOGY_INPUT_MODE -in '--managed','--support'
$support = $env:APOLOGY_INPUT_MODE -eq '--support'
$report = [ordered]@{ schema = 'apology-input/2'; phases = @() }

function Read-Json([string] $Path, [int] $Limit = 1MB) {
    $file = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($file -and !$file.PSIsContainer -and $file.Length -le $Limit) {
        try { Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json } catch {}
    }
}

function Read-Version([string] $Path) {
    $file = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if (!$file -or $file.Length -gt 1MB) { return }
    try {
        if ($file.Name -eq 'Apology.release') {
            # The release signature is exactly 64 bytes, followed by the JSON.
            $bytes = [IO.File]::ReadAllBytes($Path)
            $json = [Text.Encoding]::UTF8.GetString($bytes, 64, $bytes.Length - 64) | ConvertFrom-Json
            $version = $json.version
        } else {
            $version = (Get-Content -LiteralPath $Path -Raw).Trim()
        }
        if ($version -cmatch '^\d{1,8}\.\d{1,8}(?:\.\d{1,8})?(?:-local)?$') { $version }
    } catch {}
}

function Fingerprint([string] $Root, [string[]] $Files) {
    $result = [ordered]@{}
    foreach ($name in $Files) {
        if (!$Root) { $result[$name] = 'unavailable'; continue }
        $path = Join-Path $Root $name
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { $result[$name] = 'missing'; continue }
        try { $result[$name] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
        catch { $result[$name] = 'unreadable' }
    }
    $result
}

function Read-Settings([string] $Path, [string[]] $Names) {
    $result = [ordered]@{}
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($Path)
    if (!$key) { return $result }
    try {
        foreach ($name in $Names) {
            $value = $key.GetValue($name)
            if ($value -is [ValueType] -or ($value -is [string] -and
                $value -match '^(?:true|false|auto|default|on|off|[-+]?\d{1,6}(?:\.\d{1,6})?)$')) {
                $result[$name] = $value
            }
        }
    } finally { $key.Dispose() }
    $result
}

function Read-Profiles {
    $profiles = [ordered]@{}
    foreach ($pair in @(@('standoff2','com.axlebolt.standoff2'), @('training','com.apology.training'),
                         @('play_store','com.android.vending'))) {
        $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey('SOFTWARE\XANTARES\ControlProfiles\' + $pair[1])
        $hash = $null
        if ($key) {
            try {
                $bytes = $key.GetValue('JsonUtf8')
                if ($bytes -is [byte[]] -and $bytes.Length -le 1MB) {
                    $sha = [Security.Cryptography.SHA256]::Create()
                    try { $hash = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '') }
                    finally { $sha.Dispose() }
                }
            } finally { $key.Dispose() }
        }
        $profiles[$pair[0]] = @{
            present = $null -ne $key
            mapping_sha256 = $hash
            sensitivity = Read-Settings ('SOFTWARE\XANTARES\PenResponse\' + $pair[1]) @('Sensitivity','RatioX','RatioY')
        }
    }
    $profiles
}

function Read-RenderSettings([string] $Root) {
    $result = [ordered]@{}
    $ini = Get-Item -LiteralPath (Join-Path $Root 'ReShade.ini') -ErrorAction SilentlyContinue
    if (!$ini -or $ini.Length -gt 1MB) { return $result }
    $section = ''
    foreach ($line in Get-Content -LiteralPath $ini.FullName) {
        if ($line -match '^\s*\[([a-zA-Z0-9_]+)\]\s*$') { $section = $Matches[1]; continue }
        if ($section -eq 'INPUT' -and $line -match '^\s*InputProcessing\s*=\s*([012])\s*$') {
            $result.input_processing = [int]$Matches[1]
        }
    }
    $result
}

function Read-HostModules {
    $clients = @(Get-Process -Name 'Bluestacks','HD-Player','Xantares','ApologyClient','MuMuPlayer' -ErrorAction SilentlyContinue)
    $result = [ordered]@{ clients = $clients.Count; modules = @(); unreadable = 0 }
    $modules = @(
        foreach ($process in $clients) {
            try {
                $loaded = @($process.Modules)
                if (!$loaded.Count) { $result.unreadable++ }
                $loaded | Where-Object { $_.ModuleName -in 'ApologyPlugin.dll','Qt6Gui.dll','qwindows.dll',
                    'qtuiotouchplugin.dll','ReShade64.dll','GameInput.dll','GameInputRedist.dll','VaddressDevice.dll' } |
                    Select-Object -ExpandProperty ModuleName
            } catch { $result.unreadable++ }
        }
    )
    $result.modules = @($modules | Sort-Object -Unique)
    $result
}

function Read-VM([string] $EngineRoot) {
    if (!$EngineRoot) { return }
    $vmRoot = Join-Path $EngineRoot 'vms'
    foreach ($machine in Get-ChildItem -LiteralPath $vmRoot -Directory -ErrorAction SilentlyContinue) {
        $path = Join-Path $machine.FullName ($machine.Name + '.nemu')
        $file = Get-Item -LiteralPath $path -ErrorAction SilentlyContinue
        if (!$file -or $file.Length -gt 1MB) { continue }
        $xml = New-Object Xml.XmlDocument
        $xml.XmlResolver = $null
        try { $xml.Load($path) } catch { continue }
        $hid = $xml.SelectSingleNode("//*[local-name()='HID']")
        $pointing = if ($hid) { $hid.GetAttribute('Pointing') }
        if ($pointing -notmatch '^(?:PS2Mouse|USBMouse|USBTablet|USBMultiTouch|USBMultiTouchScreenPlusPad|None)$') { $pointing = 'other_or_default' }
        $vaddress = $xml.SelectSingleNode("//*[local-name()='ExtraDataItem' and @name='VBoxInternal/PDM/Devices/VAddressDevice/Path']")
        $management = @(
            foreach ($rule in $xml.SelectNodes("//*[local-name()='Forwarding' and @name='XANTARES_MANAGEMENT_ADB']")) {
                if ($rule.GetAttribute('hostip') -eq '127.0.0.1' -and $rule.GetAttribute('guestport') -eq '5555' -and
                    $rule.GetAttribute('hostport') -match '^\d{1,5}$') {
                    $port = [int]$rule.GetAttribute('hostport')
                    if ($port -ge 1 -and $port -le 65535) { $port }
                }
            }
        )
        [pscustomobject]@{ pointing = $pointing; vaddress = $null -ne $vaddress; ports = $management; folder = $machine.FullName }
    }
}

function Log-Signals([string] $Path) {
    if (!$Path -or !(Test-Path -LiteralPath $Path -PathType Leaf)) { return @{ status = 'missing' } }
    $patterns = [ordered]@{
        mouse_integration = 'mouse integration protocol'
        input_agent = 'XantaresInputAgent|input agent'
        game_input = 'GameInput|RawInput'
        virtual_input = 'VAddressDevice|USBTablet|virtual touchscreen|multitouch'
        input_errors = '(?:error|fail|denied|cannot|not found).{0,80}(?:mouse|touch|input|VAddressDevice)|(?:mouse|touch|input|VAddressDevice).{0,80}(?:error|fail|denied|cannot|not found)'
        graphics_errors = '(?:vulkan|renderer|swapchain).{0,80}(?:error|fail|denied|cannot)'
        frame_generation = 'frame generation|APOLOGY_FG'
    }
    $result = [ordered]@{ status = 'ok' }
    try {
        $lines = @(Get-Content -LiteralPath $Path -TotalCount 1200)
        if ($lines.Count -eq 1200) {
            $lines += @(Get-Content -LiteralPath $Path -Tail 2500)
            $lines = @($lines | Select-Object -Unique)
        }
    }
    catch { return @{ status = 'unreadable' } }
    foreach ($name in $patterns.Keys) { $result[$name] = @($lines -match $patterns[$name]).Count }
    $result
}

function Start-Adb([string[]] $Arguments, [switch] $InputStream) {
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $script:adb
    $start.Arguments = $Arguments -join ' '
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($name in 'ADB_SERVER_SOCKET','ANDROID_ADB_SERVER_ADDRESS','ANDROID_ADB_SERVER_PORT','ANDROID_SERIAL') {
        $start.EnvironmentVariables.Remove($name)
    }
    $process = [Diagnostics.Process]::Start($start)
    $stdout = if ($InputStream) { [ApologyInputProbe]::ReadInput($process.StandardOutput) }
        else { $process.StandardOutput.ReadToEndAsync() }
    @{ process = $process; stdout = $stdout; stderr = $process.StandardError.ReadToEndAsync() }
}

function Finish-Adb($Job, [int] $Milliseconds, [switch] $Stream) {
    try {
        $running = !$Job.process.WaitForExit($Milliseconds)
        if ($running) { $Job.process.Kill(); $Job.process.WaitForExit() }
        $code = if ($running -and $Stream) { 0 } elseif ($running) { -1 } else { $Job.process.ExitCode }
        @{ code = $code; stdout = $Job.stdout.GetAwaiter().GetResult(); stderr = $Job.stderr.GetAwaiter().GetResult() }
    } finally { $Job.process.Dispose() }
}

function Guest([string[]] $Command, [int] $Timeout = 4000) {
    Finish-Adb (Start-Adb (@('-s', $script:serial, 'shell') + $Command)) $Timeout
}

function Detect-AndroidApp([string] $Line) {
    switch -regex ($Line) {
        '\bcom\.apology\.training\b' { 'training'; return }
        '\bcom\.android\.vending\b' { 'play_store'; return }
        '\bcom\.android\.settings\b' { 'settings'; return }
        '\bcom\.android\.systemui\b' { 'system_ui'; return }
        '\bcom\.axlebolt\.standoff2\b' { 'standoff2'; return }
    }
    if ($Line -match '\b(?:[a-z][\w]*\.){2,}[a-z]\w*\b') { return 'other' }
    'unknown'
}

function Read-Dispatcher($InputResult) {
    if ($InputResult.code -ne 0 -or $InputResult.stdout -match 'Permission Denial|SecurityException') {
        return @{ state = 'unavailable' }
    }
    $dump = $InputResult.stdout
    $result = [ordered]@{ state = 'unknown'; focus = 'unknown'; targets = @() }
    $focus = [regex]::Match($dump, '(?m)^([ \t]*)FocusedWindows?:([^\r\n]*)(?:\r?\n([ \t]+[^\r\n]*))?')
    if ($focus.Success) {
        $result.focus = Detect-AndroidApp $focus.Groups[2].Value
        if ($result.focus -eq 'unknown' -and $focus.Groups[3].Value -match '^\s*displayId=|^\s*\d+\s*:') {
            $result.focus = Detect-AndroidApp $focus.Groups[3].Value
        }
    }
    foreach ($flag in 'DispatchEnabled','DispatchFrozen') {
        if ($dump -match ('(?im)^\s*' + $flag + ':\s*(true|false|0|1)\b')) { $result[$flag] = $Matches[1] -in 'true','1' }
    }
    $section = [regex]::Match($dump, '(?im)^([ \t]*)TouchStates(?:ByDisplay)?:[ \t]*([^\r\n]*)')
    if (!$section.Success) { return $result }
    if ($section.Groups[2].Value -match '^<(?:no displays touched|none|empty)>') { $result.state = 'none'; return $result }
    if ($section.Groups[2].Value.Trim()) { return $result }
    $indent = $section.Groups[1].Length
    $targets = @(
        foreach ($line in ($dump.Substring($section.Index + $section.Length) -split '\r?\n')) {
            if (!$line.Trim()) { continue }
            if (($line.Length - $line.TrimStart().Length) -le $indent) { break }
            if ($line -notmatch 'name=|windowHandle=') { continue }
            if ($line -match '(?i)touchingPointers=\s*(?:[\[\{]\s*[\]\}]|<empty>|<none>)') {
                if ($result.state -eq 'unknown') { $result.state = 'hover_only' }
            } elseif ($line -match '(?i)touchingPointers=\s*[\[\{]\s*[^\s\]\}]|pointerIds=\s*[\[\{]\s*\d|pointerIds=0x0*[1-9a-f]|downTimeInTarget=\s*[1-9]\d*') {
                $result.state = 'touch'
                Detect-AndroidApp $line
            }
        }
    )
    $result.targets = @($targets | Sort-Object -Unique)
    $result
}

function Read-EventDevices($EventResult) {
    $devices = @{}
    $current = $null
    foreach ($line in ($EventResult.stdout -split '\r?\n')) {
        if ($line -match '^add device \d+: /dev/input/(event\d+)\s*$') {
            $current = $Matches[1]
            $devices[$current] = [ordered]@{ kind = 'other'; touch = $false; absolute = $false; left = $false; relative = $false }
        } elseif ($current) {
            if ($line -match '^\s*name:\s*"([^"]+)"') {
                $name = $Matches[1]
                $devices[$current].kind = switch -regex ($name) {
                    '^XANTARES Precise Touch$' { 'xantares_precise_touch'; break }
                    'MuMu|Nemu|Xantares|VirtualBox|VBox|virtio' { 'virtual'; break }
                    'tablet|touchscreen|touch screen' { 'touchscreen'; break }
                    'mouse' { 'mouse'; break }
                    default { 'other' }
                }
            }
            if ($line -match '\b(ABS_MT_TRACKING_ID|BTN_TOUCH)\b') { $devices[$current].touch = $true }
            if ($line -match '\bABS_(?:MT_POSITION_)?[XY]\b') { $devices[$current].absolute = $true }
            if ($line -match '\bBTN_LEFT\b') { $devices[$current].left = $true }
            if ($line -match '\bREL_[XY]\b') { $devices[$current].relative = $true }
        }
    }
    $devices
}

function Event-Access($EventResult) {
    if (($EventResult.stdout + $EventResult.stderr) -match 'Permission denied|Operation not permitted') { return 'permission_limited' }
    if ($EventResult.code -ne 0) { return 'unavailable' }
    'ok'
}

function Read-Events($EventResult, $Devices) {
    $counts = [ordered]@{}
    foreach ($line in ($EventResult.stdout -split '\r?\n')) {
        if ($line -notmatch '/dev/input/(event\d+):\s+EV_(?:KEY|ABS|REL)\s+(BTN_LEFT|BTN_TOUCH|ABS_MT_TRACKING_ID|ABS_(?:MT_POSITION_)?[XY]|REL_[XY])\s+(\S+)') { continue }
        $id, $event, $value = $Matches[1], $Matches[2], $Matches[3]
        if (!$counts.Contains($id)) {
            $counts[$id] = [ordered]@{ kind = if ($Devices.ContainsKey($id)) { $Devices[$id].kind } else { 'unknown' }
                left_down = 0; left_up = 0; touch_down = 0; touch_up = 0; tracking_start = 0; tracking_end = 0
                absolute_axes = 0; relative_axes = 0 }
        }
        $device = $counts[$id]
        switch -regex ($event) {
            '^BTN_' {
                $button = if ($event -eq 'BTN_LEFT') { 'left' } else { 'touch' }
                if ($value -match '^(DOWN|0+1)$') { $device[$button + '_down']++ }
                if ($value -match '^(UP|0+)$') { $device[$button + '_up']++ }
            }
            '^ABS_MT_TRACKING_ID$' {
                if ($value -match '^(?:f{8}|-1)$') { $device.tracking_end++ }
                else { $device.tracking_start++ }
            }
            '^ABS_(?!MT_TRACKING_ID)' { $device.absolute_axes++ }
            '^REL_' { $device.relative_axes++ }
        }
    }
    @{ status = Event-Access $EventResult; counts = $counts }
}

function Load-WindowsProbe {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;

public static class ApologyInputProbe {
    [StructLayout(LayoutKind.Sequential)]
    public struct Point { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)]
    public struct GuiThread {
        public int Size, Flags;
        public IntPtr Active, Focus, Capture, MenuOwner, MoveSize, Caret;
        public Rect CaretRect;
    }
    [DllImport("user32.dll")] public static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point point);
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point point);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr window, uint flags);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll")] public static extern bool GetGUIThreadInfo(uint thread, ref GuiThread info);
    [DllImport("user32.dll")] public static extern bool GetClipCursor(out Rect rect);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] public static extern bool ScreenToClient(IntPtr window, ref Point point);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    private delegate bool WindowVisitor(IntPtr window, IntPtr state);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr parent, WindowVisitor visit, IntPtr state);
    private static readonly Regex Input = new Regex(@"/dev/input/(event\d+):\s+(EV_(?:KEY|ABS|REL))\s+(BTN_LEFT|BTN_TOUCH|ABS_MT_TRACKING_ID|ABS_(?:MT_POSITION_)?[XY]|REL_[XY])\s+(\S+)");
    public static async Task<string> ReadInput(StreamReader source) {
        var result = new StringBuilder();
        string line;
        while ((line = await source.ReadLineAsync().ConfigureAwait(false)) != null) {
            if (result.Length >= 64000) continue;
            Match match = Input.Match(line);
            if (!match.Success) continue;
            string code = match.Groups[3].Value;
            string value = match.Groups[4].Value;
            if (code.StartsWith("BTN_") && !Regex.IsMatch(value, "^(DOWN|UP|0{1,8}|0{1,7}1)$", RegexOptions.IgnoreCase)) continue;
            if (code == "ABS_MT_TRACKING_ID") value = value == "-1" || value.Equals("ffffffff", StringComparison.OrdinalIgnoreCase) ? "-1" : "1";
            else if (!code.StartsWith("BTN_")) value = "axis";
            result.Append("/dev/input/").Append(match.Groups[1].Value).Append(": ").Append(match.Groups[2].Value)
                .Append(' ').Append(code).Append(' ').AppendLine(value);
        }
        return result.ToString();
    }
    public static bool? InsideCanvas(IntPtr parent, Point screen) {
        bool found = false, inside = false;
        EnumChildWindows(parent, delegate(IntPtr child, IntPtr ignored) {
            var name = new StringBuilder(128);
            GetClassName(child, name, name.Capacity);
            if (!name.ToString().Equals("EtherealCanvas", StringComparison.OrdinalIgnoreCase)) return true;
            Rect area;
            Point point = screen;
            if (!GetClientRect(child, out area) || !ScreenToClient(child, ref point)) return true;
            found = true;
            inside = point.X >= area.Left && point.X < area.Right && point.Y >= area.Top && point.Y < area.Bottom;
            return !inside;
        }, IntPtr.Zero);
        return found ? (bool?)inside : null;
    }
    public static bool Left() { return (GetAsyncKeyState(GetSystemMetrics(23) != 0 ? 2 : 1) & 0x8000) != 0; }
    public static GuiThread ThreadInfo(IntPtr window) {
        uint process;
        uint thread = GetWindowThreadProcessId(window, out process);
        GuiThread info = new GuiThread { Size = Marshal.SizeOf(typeof(GuiThread)) };
        if (thread != 0) GetGUIThreadInfo(thread, ref info);
        return info;
    }
}
'@
    try { [void][ApologyInputProbe]::SetProcessDpiAwarenessContext([IntPtr](-4)) } catch {}
}

function Describe-Window([IntPtr] $Handle) {
    if ($Handle -eq [IntPtr]::Zero) { return 'none' }
    [uint32]$windowProcess = 0
    [void][ApologyInputProbe]::GetWindowThreadProcessId($Handle, [ref]$windowProcess)
    $processName = (Get-Process -Id $windowProcess -ErrorAction SilentlyContinue).ProcessName
    if (!$processName) { return 'unknown' }
    switch -regex ($processName) {
        '^(Bluestacks|HD-Player|Xantares|ApologyClient|MuMuPlayer)$' {
            $buffer = New-Object Text.StringBuilder 128
            [void][ApologyInputProbe]::GetClassName($Handle, $buffer, $buffer.Capacity)
            if ($buffer.ToString() -match '^Qt\d') { return 'emulator_qt' }
            return 'emulator'
        }
        '(Overlay|GameBar|RTSS|Discord|Overwolf|LosslessScaling)' { 'overlay'; return }
        '^(ApologyLauncher|ApologyUpdater|ApologyCapture|WindowsTerminal|OpenConsole|conhost|powershell)$' { 'launcher_or_console'; return }
        default { 'other' }
    }
}

function Sample-Host {
    $point = New-Object ApologyInputProbe+Point
    $cursor = [ApologyInputProbe]::GetCursorPos([ref]$point)
    $foreground = [ApologyInputProbe]::GetForegroundWindow()
    $hit = if ($cursor) { [ApologyInputProbe]::WindowFromPoint($point) } else { [IntPtr]::Zero }
    $fgLabel = Describe-Window $foreground
    $hitLabel = Describe-Window $hit
    $state = [ordered]@{
        left = [ApologyInputProbe]::Left()
        foreground = $fgLabel; hit = $hitLabel
        capture_foreground = Describe-Window ([ApologyInputProbe]::ThreadInfo($foreground).Capture)
        capture_hit = Describe-Window ([ApologyInputProbe]::ThreadInfo($hit).Capture)
    }
    $clip = New-Object ApologyInputProbe+Rect
    if ([ApologyInputProbe]::GetClipCursor([ref]$clip)) {
        $width = $clip.Right - $clip.Left
        $height = $clip.Bottom - $clip.Top
        $state.clip = if ($width -eq [ApologyInputProbe]::GetSystemMetrics(78) -and
            $height -eq [ApologyInputProbe]::GetSystemMetrics(79)) { 'desktop' } else { @($width, $height) }
    }
    if ($cursor -and $fgLabel -like 'emulator*') {
        $root = [ApologyInputProbe]::GetAncestor($foreground, 2)
        $state.hit_in_foreground_window = $hit -ne [IntPtr]::Zero -and [ApologyInputProbe]::GetAncestor($hit, 2) -eq $root
        $state.inside_canvas = [ApologyInputProbe]::InsideCanvas($root, $point)
        $rect = New-Object ApologyInputProbe+Rect
        if ([ApologyInputProbe]::GetClientRect($root, [ref]$rect) -and [ApologyInputProbe]::ScreenToClient($root, [ref]$point)) {
            $state.window_pixels = @($rect.Right, $rect.Bottom)
            $state.cursor_in_window = @($point.X, $point.Y)
            try { $state.window_dpi = [ApologyInputProbe]::GetDpiForWindow($root) } catch {}
        }
        [uint32]$windowProcess = 0
        [void][ApologyInputProbe]::GetWindowThreadProcessId($foreground, [ref]$windowProcess)
        $state.frame_generation = Read-FrameGeneration $windowProcess
    }
    $state
}

function Read-FrameGeneration([uint32] $ProcessId) {
    # Read only the published v5 control block, without opening the process memory.
    $data = [ordered]@{ status = 'unavailable' }
    try {
        $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting(
            ('Local\ApologyFrameGeneration.v5.' + $ProcessId), [IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
        try {
            $view = $map.CreateViewAccessor(0, 16, [IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
            try {
                $modes = @('off','automatic','smooth','low_latency','unlimited')
                $states = @('waiting','inactive_window','overlay','unsupported_queue','unsupported_present','initialization_failed',
                    'waiting_image','active','native_at_refresh','deadline','queue_busy')
                $mode = $view.ReadInt32(0)
                $state = $view.ReadInt32(8)
                if ($mode -ge 0 -and $mode -lt $modes.Count -and $state -ge 0 -and $state -lt $states.Count) {
                    $data.status = $states[$state]
                    $data.mode = $modes[$mode]
                    $data.generated = $view.ReadUInt32(4)
                    $data.original = $view.ReadUInt32(12)
                }
            } finally { $view.Dispose() }
        } finally { $map.Dispose() }
    } catch {}
    $data
}

function Test-PhysicalPress([string] $App, $Devices) {
    $phase = [ordered]@{ requested_app = $App; status = 'waiting'; samples = @() }
    Write-Host 'Переключитесь в Apology через Alt+Tab. Отпустите ЛКМ.'
    Write-Host 'После высокого сигнала нажмите внутри Android и держите ЛКМ около 6 секунд. После низкого сигнала отпустите.'
    $wait = [Diagnostics.Stopwatch]::StartNew()
    $armed = $false
    $streams = @()
    $mapping = $null
    $trace = $null
    try {
        # Exclude the click that merely activates the Windows window.
        while ($wait.ElapsedMilliseconds -lt 20000) {
            $foreground = Describe-Window ([ApologyInputProbe]::GetForegroundWindow())
            if (![ApologyInputProbe]::Left() -and $foreground -like 'emulator*') { $armed = $true; break }
            Start-Sleep -Milliseconds 100
        }
        if (!$armed) { $phase.status = 'emulator_not_foreground_with_released_button'; return $phase }
        $before = Sample-Host
        if (!$before.left) {
            $phase.baseline = @{
                host = $before; dispatcher = Read-Dispatcher (Guest @('dumpsys','input') 1400)
                left_after = [ApologyInputProbe]::Left()
            }
        }
        if (!$phase.baseline -or $phase.baseline.left_after) { $phase.baseline_quality = 'no_clean_sample' }
        else { $phase.baseline_quality = 'released' }
        $targets = if ($App -eq 'training') { @('training') } else { @('play_store','settings') }
        if ($managed -and $phase.baseline.dispatcher.focus -notin $targets) {
            $phase.status = 'unexpected_guest_focus'
            Write-Host 'Замер пропущен. Откройте указанный экран Android и запустите диагностику снова.'
            return $phase
        }
        $selected = @($Devices.Keys | Where-Object {
            $_ -cmatch '^event\d{1,4}$' -and ($Devices[$_].left -or $Devices[$_].touch -or $Devices[$_].absolute)
        } | Sort-Object | Select-Object -First 8)
        foreach ($device in $selected) {
            $streams += Start-Adb @('-s', $script:serial, 'shell', 'getevent', '-lt', ('/dev/input/' + $device)) -InputStream
        }
        if ($phase.baseline.dispatcher.focus -in $targets -and
            $env:APOLOGY_DIAGNOSTIC_TRACE -cmatch '^Local\\Apology\.InputTrace\.[0-9a-f-]{36}$') {
            try {
                $mapping = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting($env:APOLOGY_DIAGNOSTIC_TRACE)
                $trace = $mapping.CreateViewAccessor(0, 12)
                $trace.Write(4, [int]0)
                $trace.Write(8, [int]0)
                $trace.Write(0, [int]1)
            } catch {}
        }
        Write-Host 'Сейчас нажмите внутри Android и держите ЛКМ.'
        try { [Console]::Beep(950, 140) } catch { [Media.SystemSounds]::Asterisk.Play() }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        while (![ApologyInputProbe]::Left() -and $timer.ElapsedMilliseconds -lt 25000) {
            Start-Sleep -Milliseconds 25
        }
        if (![ApologyInputProbe]::Left()) { $phase.status = 'no_press'; return $phase }
        $phase.status = 'captured'
        $hold = [Diagnostics.Stopwatch]::StartNew()
        foreach ($due in 0, 900, 2000, 3300) {
            while ($hold.ElapsedMilliseconds -lt $due) { Start-Sleep -Milliseconds 25 }
            $hostBefore = Sample-Host
            $elapsed = $hold.ElapsedMilliseconds
            $dispatcher = Read-Dispatcher (Guest @('dumpsys','input') 1400)
            if ($managed -and $dispatcher.focus -notin $targets) {
                $phase.status = 'guest_focus_changed'
                return $phase
            }
            $phase.samples += [ordered]@{ ms = $elapsed; host = $hostBefore; left_after = [ApologyInputProbe]::Left(); dispatcher = $dispatcher }
        }
        Write-Host 'Отпустите ЛКМ.'
        try { [Console]::Beep(440, 300) } catch { [Media.SystemSounds]::Exclamation.Play() }
        while ([ApologyInputProbe]::Left() -and $hold.ElapsedMilliseconds -lt 10500) { Start-Sleep -Milliseconds 30 }
        Start-Sleep -Milliseconds 160
        $after = Sample-Host
        $phase.after = @{ host = $after; dispatcher = Read-Dispatcher (Guest @('dumpsys','input') 1400) }
        if ($after.left) { $phase.status = 'release_not_observed' }
    } finally {
        if ($trace) {
            $trace.Write(0, [int]0)
            $phase.qt_down = $trace.ReadInt32(4)
            $phase.qt_up = $trace.ReadInt32(8)
            $trace.Dispose()
        }
        if ($mapping) { $mapping.Dispose() }
        if ($streams.Count) {
            $results = @($streams | ForEach-Object { Finish-Adb $_ 0 -Stream })
            $phase.evdev = Read-Events @{
                stdout = $results.stdout -join [Environment]::NewLine; stderr = $results.stderr -join [Environment]::NewLine
                code = if (@($results | Where-Object code -ne 0).Count) { 1 } else { 0 }
            } $Devices
        } else { $phase.evdev = @{ status = 'unavailable'; counts = @{} } }
    }
    $phase
}

function Local-Path([string] $Path) {
    if ($Path -match '^[A-Za-z]:\\' -and (Test-Path -LiteralPath $Path -PathType Container)) { $Path }
}

# Diagnostic entry point
try {
    $reg = Get-ItemProperty -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Apology.Network' -ErrorAction SilentlyContinue
    $client = if ($managed) { Local-Path $env:APOLOGY_INPUT_MANAGED_ROOT } else { Local-Path $reg.InstallLocation }
    if (!$client) {
        if ($managed) { throw 'Managed client directory unavailable' }
        $client = Join-Path $env:ProgramData 'Apology\Client'
    }
    $native = Read-Json (Join-Path $client 'Xantares.Native.json')
    $runtime = Local-Path $native.RuntimeRoot
    $hypervisor = Local-Path $native.HypervisorRoot
    $engine = Local-Path $native.EngineData
    $mapper = Local-Path $native.CfgRoot
    $logs = Local-Path $native.Logs
    $version = Read-Version (Join-Path $client '.apology-setup\installed')
    $releaseVersion = Read-Version (Join-Path $client 'Apology.release')
    $report.client_version = if ($version) { $version } else { $releaseVersion }
    $report.setup_version = $version
    $report.release_manifest_version = $releaseVersion
    $receipt = Read-Json (Join-Path $client '.apology-setup\readiness.json') 4096
    $report.installation = if (Test-Path -LiteralPath (Join-Path $client '.apology-setup\system-readiness-pending')) { 'warning' }
        elseif ($receipt.schema -eq 'apology-installation/1' -and $receipt.status -in 'ready','warning') { $receipt.status }
        else { 'missing' }
    $report.windows = [Environment]::OSVersion.Version.ToString()
    $runtimeConfig = if ($runtime) { Read-Json (Join-Path $runtime 'configs\install_config.json') }
    $report.engine_version = if ($runtimeConfig.product.version -match '^\d{1,5}(?:\.\d{1,5}){2,4}$') { $runtimeConfig.product.version }
    $report.renderer_version = if ($runtimeConfig.engines.mumu15.renderer.version -match '^\d{1,5}(?:\.\d{1,5}){2,4}$') { $runtimeConfig.engines.mumu15.renderer.version }
    $report.flags = @{
        native_config = $null -ne $native; input_mapper_dir = $null -ne $mapper
        factory_receipt = Test-Path -LiteralPath (Join-Path $client '.apology-setup\factory-client') -PathType Leaf
        stock_android_flag = Test-Path -LiteralPath (Join-Path $client 'stock-android.flag') -PathType Leaf
    }
    $report.files = @{
        client = Fingerprint $client @('Bluestacks.exe','HD-Player.exe','Qt6Core.dll','Qt6Gui.dll','platforms\qwindows.dll',
            'generic\qtuiotouchplugin.dll','generic\ApologyPlugin.dll','Assets\XantaresInputAgent','ReShade.ini',
            'ApologyDefaults\standoff-controls.json','ApologyDefaults\hardware-monitor\PawnIO_setup.exe')
        runtime = Fingerprint $runtime @('nx_main\adb.exe','nx_device\15.0\device\VaddressDevice.dll','nx_device\15.0\device\libRenderer.dll')
        hypervisor = Fingerprint $hypervisor @('MuMuNxHeadless.exe','VBoxDD.dll','VBoxVMM.dll','VAddressDevice.dll')
    }
    $pref = 'SOFTWARE\XANTARES\NativeCppPreferences'
    $report.settings = @{
        display = Read-Settings ($pref + '\display') @('autoScaling','dpi','width','height','stretch','fitMode','resolutionWidth','resolutionHeight')
        input_overlay = Read-Settings ($pref + '\inputOverlay') @('enabled')
        binds = Read-Settings ($pref + '\binds') @('UnlockMouseKey','AutoBhopEnabled','MarkIndicatorEnabled')
        framebuffer = Read-Settings 'SOFTWARE\XANTARES\NativeCpp\Guests\Android\FrameBuffer' @('Width','Height','Dpi','Fps','MaxFps','Stretch')
        profiles = Read-Profiles
        reshade = Read-RenderSettings $client
    }
    $report.host_modules = Read-HostModules
    $report.services = [ordered]@{}
    foreach ($name in 'GameInputRedistService','GameInputSvc','MuMuNxSup','PawnIO') {
        $service = Get-Service -Name $name -ErrorAction SilentlyContinue
        $report.services[$name] = if ($service) { $service.Status.ToString() } else { 'missing_or_unavailable' }
    }
    $machines = @(Read-VM $engine)
    $report.vm = @($machines | ForEach-Object { @{ pointing = $_.pointing; vaddress = $_.vaddress; management_rules = $_.ports.Count } })
    $report.logs = @{ reshade = Log-Signals (Join-Path $client 'ReShade.log') }
    if ($logs) {
        $report.logs.host = Log-Signals (Join-Path $logs 'XantaresCpp.log')
        $report.logs.engine = Log-Signals (Join-Path $logs 'XantaresEngine.log')
    }
    $withManagement = @($machines | Where-Object { $_.ports.Count -eq 1 })
    if ($withManagement.Count -eq 1) {
        $report.logs.hypervisor = Log-Signals (Join-Path $withManagement[0].folder 'Logs\VBox.log')
    }
    $report.guest = [ordered]@{ status = 'inventory_only' }
    if (!$inventoryOnly) {
        $report.guest.status = 'management_forward_missing_or_ambiguous'
        if ($withManagement.Count -eq 1 -and @($machines | Where-Object { $_.ports.Count -gt 1 }).Count -eq 0) {
            $report.guest.status = 'bundled_adb_missing'
            if ($runtime) { $script:adb = Join-Path $runtime 'nx_main\adb.exe' }
            if ($script:adb -and (Test-Path -LiteralPath $script:adb -PathType Leaf)) {
                $script:serial = '127.0.0.1:' + $withManagement[0].ports[0]
                $report.guest.status = 'adb_unavailable'
                [void](Finish-Adb (Start-Adb @('connect', $script:serial)) 4500)
                $state = Finish-Adb (Start-Adb @('-s', $script:serial, 'get-state')) 2500
                if (($state.stdout + $state.stderr) -match '\b(unauthorized|offline)\b') { $report.guest.status = $Matches[1] }
                if ($state.code -eq 0 -and $state.stdout.Trim() -ceq 'device') {
                    $report.guest.status = 'connected'
                    $deviceList = Guest @('getevent','-lp')
                    $devices = Read-EventDevices $deviceList
                    $report.guest.event_devices = $devices
                    $report.guest.event_access = Event-Access $deviceList
                    $processNames = (Guest @('ps','-A','-o','NAME')).stdout
                    $report.guest.precise_touch_agent = if ($processNames.Trim()) { $processNames -match '(?im)xantares-input-|XantaresInputAgent' }
                    $uinput = Guest @('ls','-ld','/dev/uinput')
                    $report.guest.uinput = if ($uinput.code -eq 0 -and $uinput.stdout -match '^c([rwxst-]{9})\s') { $Matches[1] }
                        elseif (($uinput.stdout + $uinput.stderr) -match 'No such file') { 'missing' }
                        else { 'unavailable' }
                    $reader = (Guest @('dumpsys','input')).stdout
                    $report.guest.input_reader = @{
                        touch_mappers = [regex]::Matches($reader,'(?im)^\s*(?:MultiTouch|SingleTouch|Touch) Input Mapper:').Count
                        cursor_mappers = [regex]::Matches($reader,'(?im)^\s*Cursor Input Mapper:').Count
                    }
                    foreach ($property in 'size','density') {
                        $value = (Guest @('wm', $property)).stdout
                        $report.guest[$property] = @([regex]::Matches($value, '(?im)^(?:Physical|Override) (?:size|density): \d+(?:x\d+)?\s*$') |
                            ForEach-Object { $_.Value.Trim() })
                    }
                    Load-WindowsProbe
                    Write-Host 'Откройте Training и нажмите Enter в этом окне. Окно эмулятора должно быть доступно для клика.'
                    [void](Read-Host)
                    $report.phases += Test-PhysicalPress 'training' $devices
                    Write-Host 'Для второй проверки откройте Google Play или настройки Android.'
                    $choice = Read-Host 'Нажмите Enter для записи второго нажатия или S для пропуска'
                    if ($choice -ine 'S') { $report.phases += Test-PhysicalPress 'play_store_or_settings' $devices }
                }
            }
        }
    }
} catch {
    $report.error = @{ type = $_.Exception.GetType().Name; line = $_.InvocationInfo.ScriptLineNumber }
}

$folder = Split-Path -Parent $env:APOLOGY_INPUT_DIAGNOSTICS
$name = 'Apology-Input-Report-v2-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.json'
$destination = if ($managed) { $env:APOLOGY_INPUT_MANAGED_REPORT } else { Join-Path $folder $name }
if ($support) {
    $remotePhases = @(foreach ($phase in $report.phases) {
        $held = @($phase.samples | Where-Object { $_.host.left -and $_.left_after })
        $guestAccess = $phase.evdev.status
        if ($guestAccess -notin 'ok','permission_limited') { $guestAccess = 'unavailable' }
        $down = 0
        if ($guestAccess -eq 'ok') {
            foreach ($counts in $phase.evdev.counts.Values) {
                $down += [Math]::Max([Math]::Max($counts.left_down, $counts.touch_down), $counts.tracking_start)
            }
        }
        $canvas = @($held.host | Where-Object { $null -ne $_.inside_canvas })
        $restrained = @($held.host | Where-Object { $_.hit -eq 'overlay' -or $_.frame_generation.status -eq 'overlay' })
        [ordered]@{ app = $phase.requested_app; held = $held.Count
            guest_down = if ($guestAccess -eq 'ok') { [Math]::Min(1024, $down) } else { $null }
            dispatch_touch = if (@($held | Where-Object {$_.dispatcher.state -in 'touch','none','hover_only'}).Count) {
                @($held | Where-Object {$_.dispatcher.state -eq 'touch'}).Count
            } else { $null }
            qt_down = if ($null -ne $phase.qt_down) { [Math]::Min(1024, $phase.qt_down) } else { $null }
            qt_up = if ($null -ne $phase.qt_up) { [Math]::Min(1024, $phase.qt_up) } else { $null }
            guest_access = $guestAccess
            viewport = if (@($canvas | Where-Object inside_canvas).Count) { 'inside' } elseif ($canvas.Count) { 'outside' } else { 'unknown' }
            overlay = if ($restrained.Count) { 'active' } elseif (@($held.host | Where-Object {
                $_.frame_generation.status -and $_.frame_generation.status -ne 'unavailable' }).Count) { 'clear' } else { 'unknown' }
        }
    })
    $remote = [ordered]@{ schema = 'apology-diagnostics/1'
        version = if ($report.client_version) { $report.client_version } else { 'unknown' }
        installation = if ($report.installation) { $report.installation } else { 'unknown' }
        guest = if ($report.guest.status -eq 'connected') { 'connected' } else { 'unavailable' }
        phases = $remotePhases
    }
    $remote | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $destination -Encoding UTF8
} else {
    $report | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath $destination -Encoding UTF8
}
Write-Host "Готово. Отчёт: $destination"
if ($report.error) { Write-Host 'Отчёт частичный. Код ошибки записан в поле error.'; exit 1 }
