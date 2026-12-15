# djay Pro on a GitHub Windows runner: install it from the Microsoft Store, get it past its first-run screens, find
# its settings (OSC), play a test track and record what it sends. Everything lands in .\out (pushed to the
# workflow run's artifact): notes, screenshots of each step, the UI Automation tree of each screen, OSC packets, the
# files djay wrote, and every string in its install that mentions OSC.

$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$out = Join-Path $PWD 'out'
New-Item -ItemType Directory -Force $out | Out-Null
function Note([string]$text) { Write-Host $text; Add-Content (Join-Path $out 'notes.txt') $text }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing, UIAutomationClient, UIAutomationTypes
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Input {
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] static extern void mouse_event(uint f, uint x, uint y, uint d, IntPtr e);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [ComImport, Guid("2e941141-7f97-4756-ba1d-9decde894a3d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IApplicationActivationManager {
        [PreserveSig] int ActivateApplication([MarshalAs(UnmanagedType.LPWStr)] string app, [MarshalAs(UnmanagedType.LPWStr)] string args, int options, out uint pid);
        [PreserveSig] int ActivateForFile([MarshalAs(UnmanagedType.LPWStr)] string app, IntPtr items, [MarshalAs(UnmanagedType.LPWStr)] string verb, out uint pid);
    }
    [ComImport, Guid("45BA127D-10A8-46EA-8AB7-56EA9078943C")] class ActivationManager { }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode)] static extern int SHCreateItemFromParsingName(string path, IntPtr bc, ref Guid riid, out IntPtr item);
    [DllImport("shell32.dll")] static extern int SHCreateShellItemArrayFromShellItem(IntPtr item, ref Guid riid, out IntPtr array);
    // A file opened in a Store app, as Explorer's "Open with" does
    public static string OpenWith(string app, string path) {
        Guid itemId = new Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe"), arrayId = new Guid("b63ea76d-1f85-456f-a19c-48159efa858b");
        IntPtr item, array; uint pid;
        int hr = SHCreateItemFromParsingName(path, IntPtr.Zero, ref itemId, out item);
        if (hr != 0) return "item " + hr.ToString("x");
        hr = SHCreateShellItemArrayFromShellItem(item, ref arrayId, out array);
        if (hr != 0) return "array " + hr.ToString("x");
        var m = (IApplicationActivationManager)new ActivationManager();
        hr = m.ActivateForFile(app, array, "open", out pid);
        return "activate " + hr.ToString("x") + " pid " + pid;
    }
    public static string Launch(string app, string args) {
        uint pid;
        var m = (IApplicationActivationManager)new ActivationManager();
        int hr = m.ActivateApplication(app, args, 0, out pid);
        return "launch " + hr.ToString("x") + " pid " + pid;
    }
    public static void Click(int x, int y) {
        SetCursorPos(x, y); System.Threading.Thread.Sleep(80);
        mouse_event(2, 0, 0, 0, IntPtr.Zero); System.Threading.Thread.Sleep(60); mouse_event(4, 0, 0, 0, IntPtr.Zero);
    }
}
'@
$UIA = [System.Windows.Automation.AutomationElement]
$Tree = [System.Windows.Automation.TreeScope]
$True_ = [System.Windows.Automation.Condition]::TrueCondition

$shots = 0
function Shot([string]$name) {
    $script:shots++
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bmp.Save((Join-Path $out ('{0:d2}-{1}.png' -f $script:shots, $name)), [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
}
function Listing([string]$name) {
    $roots = @($env:LOCALAPPDATA, $env:APPDATA, "$env:USERPROFILE\Documents", "$env:USERPROFILE\Music", $env:ProgramData)
    Get-ChildItem $roots -Recurse -Depth 3 -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName | Sort-Object |
        Set-Content (Join-Path $out "files-$name.txt")
}
function Djay { Get-Process djayApp -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1 }
# What is on screen in djay now: every element that isn't off screen, with its rectangle.
function Visible {
    $p = Djay
    if (-not $p) { return @() }
    $root = $UIA::FromHandle($p.MainWindowHandle)
    $win = $root.Current.BoundingRectangle
    $list = @()
    foreach ($e in $root.FindAll($Tree::Descendants, $True_)) {
        try {
            $c = $e.Current
            if ($c.IsOffscreen) { continue }
            $r = $c.BoundingRectangle
            if ($r.IsEmpty -or $r.Width -lt 2 -or $r.Height -lt 2) { continue }
            $cx = $r.X + $r.Width / 2; $cy = $r.Y + $r.Height / 2
            if ($cx -lt $win.Left -or $cx -gt $win.Right -or $cy -lt $win.Top -or $cy -gt $win.Bottom) { continue }  # e.g. a swipe view's other pages
            $list += [pscustomobject]@{ Element = $e; Type = $c.ControlType.ProgrammaticName -replace 'ControlType\.', ''; Name = ($c.Name -replace '\s+', ' ');
                                        Id = ($c.AutomationId -replace '.*\.', ''); Enabled = $c.IsEnabled; X = [int]($r.X + $r.Width / 2); Y = [int]($r.Y + $r.Height / 2);
                                        Rect = '{0},{1} {2}x{3}' -f [int]$r.X, [int]$r.Y, [int]$r.Width, [int]$r.Height }
        } catch { }
    }
    return $list
}
function Dump([string]$name) {
    $v = Visible
    $v | ForEach-Object { '{0} | {1} | {2} | {3}{4}' -f $_.Type, $_.Name, $_.Id, $_.Rect, $(if ($_.Enabled) { '' } else { ' (disabled)' }) } |
        Set-Content (Join-Path $out "ui-$name.txt")
    Shot $name
    return $v
}
function Press($item, [string]$why) {
    Note ("press '{0}' ({1}) at {2},{3}: {4}" -f $item.Name, $item.Type, $item.X, $item.Y, $why)
    $p = Djay
    if ($p) { [Input]::SetForegroundWindow($p.MainWindowHandle) | Out-Null }
    $done = $false
    try {
        $pattern = $item.Element.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
        $pattern.Invoke(); $done = $true
    } catch { }
    if (-not $done) {
        try { $item.Element.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle(); $done = $true } catch { }
    }
    if (-not $done) { [Input]::Click($item.X, $item.Y) }
    Start-Sleep -Milliseconds 1500
}
function Keys([string]$keys, [string]$why) {
    Note "keys $keys : $why"
    $p = Djay
    if ($p) { [Input]::SetForegroundWindow($p.MainWindowHandle) | Out-Null }
    Start-Sleep -Milliseconds 300
    [System.Windows.Forms.SendKeys]::SendWait($keys)
    Start-Sleep -Milliseconds 1500
}

# 1. Install
& winget --version | ForEach-Object { Note "winget $_" }
Listing 'before'
$w = & winget install --id 9P9RB7ZF49XK --source msstore --accept-package-agreements --accept-source-agreements --silent 2>&1
$w | Where-Object { $_ -notmatch '^\s*[^\w\s]+\s+\d+%|^\s*$|^\s*[-\\|/]\s*$' } | ForEach-Object { Note "winget: $_" }
$appx = Get-AppxPackage *djay* -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $appx) { Note 'djay did not install'; exit 0 }
Note "appx: $($appx.Name) $($appx.Version) $($appx.InstallLocation)"
Copy-Item (Join-Path $appx.InstallLocation 'AppxManifest.xml') (Join-Path $out 'AppxManifest.xml') -ErrorAction SilentlyContinue
Get-ChildItem $appx.InstallLocation -Recurse -ErrorAction SilentlyContinue |
    ForEach-Object { '{0,12} {1}' -f $(if ($_.PSIsContainer) { '<dir>' } else { $_.Length }), $_.FullName.Substring($appx.InstallLocation.Length) } |
    Set-Content (Join-Path $out 'install-files.txt')

# 2. Everything in djay's install that mentions OSC (while djay runs, in the background)
& python -m pip install -q zstandard 2>&1 | Out-Null
$scan = Start-Process python -ArgumentList @("$PSScriptRoot\strings_scan.py", "`"$($appx.InstallLocation)`"", "`"$out`"") -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $out 'scan.txt') -RedirectStandardError (Join-Path $out 'scan-errors.txt')

# 3. Test tracks in Music: a 124 BPM click track and a 128 BPM one, 3 minutes each, tagged
& python "$PSScriptRoot\make_tracks.py" "$env:USERPROFILE\Music" 2>&1 | ForEach-Object { Note "tracks: $_" }

# Sound cards Windows has (djay needs one)
Get-CimInstance Win32_SoundDevice -ErrorAction SilentlyContinue | ForEach-Object { Note "sound device: $($_.Name) ($($_.Status))" }
Get-Service Audiosrv -ErrorAction SilentlyContinue | ForEach-Object { Note "Windows Audio: $($_.Status)" }

# djay's preferences written before its first start: first-run screens seen, OSC on to the listener (127.0.0.1:9000)
$prefsDir = Join-Path $env:LOCALAPPDATA "Packages\$($appx.PackageFamilyName)\LocalCache\Local\Algoriddim\djay\Preferences"
& python "$PSScriptRoot\set_prefs.py" --seed (Join-Path $prefsDir 'com.algoriddim.djay-windows.plist') 2>&1 | ForEach-Object { Note "seed: $_" }

# 4. Start djay with the OSC listener running (25 minutes: through every step below)
$listener = Start-Process python -ArgumentList @("$PSScriptRoot\osc_listen.py", (Join-Path $out 'osc.jsonl'), '1500') -PassThru -RedirectStandardOutput (Join-Path $out 'osc-listener.txt') -NoNewWindow
$aumid = "$($appx.PackageFamilyName)!App"
Start-Process "shell:AppsFolder\$aumid"
for ($i = 0; $i -lt 30 -and -not (Djay); $i++) { Start-Sleep 2 }
Start-Sleep 8
$p = Djay
if (-not $p) { Note 'djay has no window'; Shot 'no-window'; exit 0 }
[Input]::ShowWindow($p.MainWindowHandle, 3) | Out-Null   # maximised: more of its UI on screen
Start-Sleep 3

# 5. Through the first-run screens. A choice screen gets its answer (Other, Pro) once, then Continue; the
# subscription offer is closed with its icon button. Never anything that buys, signs in or picks a streaming service.
$answers = 'Other', 'Pro'
$prefer = 'Continue', 'Skip', 'Not Now', 'Not now', 'Maybe Later', 'Maybe later', 'Later', 'No Thanks', 'No thanks', 'Get Started',
          'Done', 'OK', 'Ok', 'Dismiss', 'Allow', 'Accept'
$never = 'Subscribe|Purchase|Restore|Buy|Sign ?in|Log ?in|Apple Music|Spotify|TIDAL|SoundCloud|Beatport|Minimize|Maximize|terms|privacy'
function Pressable($v) { $v | Where-Object { $_.Type -match 'Button|ListItem|RadioButton|CheckBox|Hyperlink|TabItem' -and $_.Enabled -and $_.Name -notmatch $never -and $_.Id -notmatch 'ChromeButton' } }
$pressed = @{}
for ($step = 1; $step -le 30; $step++) {
    $v = Dump ("start-{0:d2}" -f $step)
    $screen = ($v | Where-Object { $_.Type -eq 'Text' -and $_.Name.Length -gt 3 } | Select-Object -First 3 | ForEach-Object Name) -join ' / '
    $buttons = Pressable $v
    $pick = $null
    $options = $buttons | Where-Object { $_.Id -match 'OptionButton' }
    if ($options -and -not $pressed["$screen|answer"]) {
        $pick = $options | Where-Object { $answers -contains $_.Name } | Select-Object -First 1
        if ($pick) { $pressed["$screen|answer"] = 1 }
    }
    if (-not $pick) {
        foreach ($name in $prefer) {
            $pick = $buttons | Where-Object { $_.Name -eq $name -and $pressed["$screen|$name"] -lt 2 } | Select-Object -First 1
            if ($pick) { $pressed["$screen|$name"]++; break }
        }
    }
    if (-not $pick) {
        $pick = $buttons | Where-Object { $_.Name -eq '?' -and $pressed["$screen|?"] -lt 2 } | Select-Object -First 1
        if ($pick) { $pressed["$screen|?"]++ }
    }
    if (-not $pick) { Note "start: nothing left to press at step $step ($screen)"; break }
    Press $pick "first-run step $step on '$screen'"
    Start-Sleep 2
}

# 6. The main screen, then djay's settings: a button named like settings or preferences, else Ctrl+,
$main = Dump 'main'
Note ("main screen: {0} elements; buttons: {1}" -f $main.Count, (($main | Where-Object Type -match 'Button' | ForEach-Object Name | Sort-Object -Unique) -join ' | '))
$gear = $main | Where-Object { $_.Id -notmatch 'ChromeButton' -and ($_.Name -match 'settings|preferences|^setup$' -or $_.Id -match 'Settings|Preferences') } | Select-Object -First 1
if ($gear) { Press $gear 'settings' } else { Keys '^,' 'settings by shortcut' }
Start-Sleep 2
$s = Dump 'settings'
if (-not ($s | Where-Object { $_.Name -match 'OSC|Open Sound' })) {
    # Settings with tabs or sections: each tried in turn, looking for OSC (the ones not on the main screen first)
    $mainNames = $main | ForEach-Object Name
    $sections = Pressable $s | Where-Object { $_.Name -and $mainNames -notcontains $_.Name } | Select-Object -First 30
    $n = 0
    foreach ($sec in $sections) {
        $n++
        Press $sec "settings section"
        $here = Dump ("settings-{0:d2}" -f $n)
        if ($here | Where-Object { $_.Name -match 'OSC|Open Sound' }) { Note "OSC found under '$($sec.Name)'"; $s = $here; break }
    }
}
$osc = $s | Where-Object { $_.Name -match 'OSC|Open Sound' }
$osc | ForEach-Object { Note "OSC element: $($_.Type) '$($_.Name)' $($_.Id) $($_.Rect)" }
foreach ($o in $osc) {
    $switch = $s | Where-Object { $_.Type -match 'CheckBox|Button' -and $_.Id -notmatch 'ChromeButton' -and [Math]::Abs($_.Y - $o.Y) -lt 24 -and $_ -ne $o } | Select-Object -First 1
    if ($switch) { Press $switch "OSC switch beside '$($o.Name)'"; Dump 'osc-on' | Out-Null; break }
}
Visible | Where-Object { $_.Name -match 'port|address|OSC|Sending|PRO|Stopped|Start' } | ForEach-Object { Note "OSC setting: $($_.Type) '$($_.Name)' $($_.Id) $($_.Rect)" }
Keys '{ESC}' 'settings closed'

# 7. djay closed so its preferences are on disk: what they are, then OSC switched on in them (to 127.0.0.1:9000,
# where the listener is), and djay started again
$p = Djay
if ($p) { $p.CloseMainWindow() | Out-Null; if (-not $p.WaitForExit(20000)) { Note 'djay did not close; stopped'; Stop-Process -Id $p.Id -Force } }
Start-Sleep 3
$state = Join-Path $env:LOCALAPPDATA "Packages\$($appx.PackageFamilyName)"
Get-ChildItem $state -Recurse -ErrorAction SilentlyContinue | ForEach-Object { '{0,12} {1}' -f $(if ($_.PSIsContainer) { '<dir>' } else { $_.Length }), $_.FullName.Substring($state.Length) } |
    Set-Content (Join-Path $out 'package-state.txt')
& python "$PSScriptRoot\set_prefs.py" $state (Join-Path $out 'prefs') 2>&1 | ForEach-Object { Note "prefs: $_" }
Start-Process "shell:AppsFolder\$aumid"
for ($i = 0; $i -lt 30 -and -not (Djay); $i++) { Start-Sleep 2 }
Start-Sleep 10
$v = Dump 'restarted'
# Anything it asks first (the subscription offer again): closed
foreach ($b in Pressable $v | Where-Object { $_.Name -eq '?' -or $prefer -contains $_.Name } | Select-Object -First 2) { Press $b 'after restart' }

# 8. A test track opened in djay (as Explorer's Open with would, with djay closed first), else started with the file
# as its argument, else typed into the library's search; then played
$track = Join-Path $env:USERPROFILE 'Music\Wave Probe 124.wav'
$p = Djay
if ($p) { $p.CloseMainWindow() | Out-Null; if (-not $p.WaitForExit(20000)) { Stop-Process -Id $p.Id -Force } }
Start-Sleep 3
$r = [Input]::OpenWith($aumid, $track)
Note "open with djay: $r"
if ($r -notmatch 'activate 0 ') { Start-Sleep 3; $r = [Input]::Launch($aumid, "`"$track`""); Note "start djay with the file: $r" }
for ($i = 0; $i -lt 30 -and -not (Djay); $i++) { Start-Sleep 2 }
Start-Sleep 12
$v = Dump 'with-file'
foreach ($b in Pressable $v | Where-Object { $_.Name -eq '?' -or $prefer -contains $_.Name } | Select-Object -First 3) { Press $b 'after start with the file' }
$v = Dump 'track-opened'
$title = $v | Where-Object { $_.Name -match 'Wave Probe' }
$title | ForEach-Object { Note "on screen: $($_.Type) '$($_.Name)' $($_.Rect)" }
if (-not $title) {
    $search = $v | Where-Object { $_.Type -eq 'Edit' } | Select-Object -First 1
    if ($search) {
        [Input]::Click($search.X, $search.Y); Start-Sleep 1
        Keys 'Wave Probe' 'library search'; Start-Sleep 3
        $v = Dump 'search'
        $row = $v | Where-Object { $_.Name -match 'Wave Probe' -and $_.Type -ne 'Edit' } | Select-Object -First 1
        if ($row) { Note "row: $($row.Type) '$($row.Name)' $($row.Rect)"; [Input]::Click($row.X, $row.Y); Start-Sleep -Milliseconds 120; [Input]::Click($row.X, $row.Y); Start-Sleep 5; $v = Dump 'loaded' }
        else { Note 'test track not in the library' }
    }
}
$play = $v | Where-Object { $_.Name -match '^Play' -and $_.Type -match 'Button' } | Select-Object -First 1
if ($play) { Press $play 'play' } else { Keys ' ' 'play by space' }
for ($i = 1; $i -le 4; $i++) { Start-Sleep 10; Shot ("playing-{0:d2}" -f $i) }
Dump 'playing' | Out-Null
Get-NetUDPEndpoint -ErrorAction SilentlyContinue | Where-Object OwningProcess -eq (Djay).Id |
    ForEach-Object { Note "djay UDP: $($_.LocalAddress):$($_.LocalPort)" }
# Settings again, for OSC's status line ("Sending to ... at N messages/second", or why not)
Keys '^,' 'settings again'
Start-Sleep 2
Dump 'settings-after' | Out-Null
Visible | Where-Object { $_.Name -match 'OSC|Sending|Stopped|PRO|port|address' } | ForEach-Object { Note "OSC now: $($_.Type) '$($_.Name)'" }

# 8b. A second track handed to the running djay (as Wave's LOAD would): which deck takes it?
$v = Visible
foreach ($b in $v | Where-Object { $_.Type -match 'Button' -and $_.Name -eq '?' } | Select-Object -First 1) { Press $b 'close the offer' }
Dump 'before-second' | Out-Null
$second = Join-Path $env:USERPROFILE 'Music\Wave Probe 128.wav'
$r = [Input]::Launch($aumid, "`"$second`""); Note "second track to the running djay: $r"
Start-Sleep 12
$v = Dump 'second-loaded'
$v | Where-Object { $_.Name -match 'Wave Probe|^1(24|28)' } | ForEach-Object { Note "after second: $($_.Type) '$($_.Name)' $($_.Rect)" }
$third = Join-Path $env:USERPROFILE 'Music\Wave Probe 124.wav'
$r = [Input]::Launch($aumid, "`"$third`""); Note "third (124 again) to the running djay: $r"
Start-Sleep 12
$v = Dump 'third-loaded'
$v | Where-Object { $_.Name -match 'Wave Probe|^1(24|28)' } | ForEach-Object { Note "after third: $($_.Type) '$($_.Name)' $($_.Rect)" }

# 8b2. Hot cues set on the left deck while it plays (Cue Point 1-3, a few seconds apart), and its start point
$v = Visible
foreach ($b in $v | Where-Object { $_.Type -match 'Button' -and $_.Name -eq '?' } | Select-Object -First 1) { Press $b 'close the offer' }
$v = Visible
$play = $v | Where-Object { $_.Name -match '^Play' -and $_.Type -match 'Button' } | Sort-Object X | Select-Object -First 1
if ($play) { Press $play 'play the left deck' }
foreach ($n in 1..3) {
    Start-Sleep 4
    $cue = Visible | Where-Object { $_.Name -eq "Cue Point $n" } | Sort-Object X | Select-Object -First 1
    if ($cue) { Press $cue "hot cue $n" } else { Note "no Cue Point $n button" }
}
Start-Sleep 2
$loop = Visible | Where-Object { $_.Name -eq 'Loop' -and $_.Type -match 'Button' } | Sort-Object X | Select-Object -First 1
if ($loop) { Press $loop 'loop on the left deck' }
Start-Sleep 4
Dump 'cues-set' | Out-Null
$play = Visible | Where-Object { $_.Name -match '^Play' -and $_.Type -match 'Button' } | Sort-Object X | Select-Object -First 1
if ($play) { Press $play 'pause the left deck' }
Start-Sleep 3

# 8c. djay's library, closed first so its write-ahead log is folded in
$p = Djay
if ($p) { $p.CloseMainWindow() | Out-Null; if (-not $p.WaitForExit(20000)) { Stop-Process -Id $p.Id -Force } }
Start-Sleep 5
$lib = Join-Path $env:USERPROFILE 'Music\djay\djay Media Library'
New-Item -ItemType Directory -Force (Join-Path $out 'library') | Out-Null
Get-ChildItem $lib -ErrorAction SilentlyContinue | Where-Object { -not $_.PSIsContainer -and $_.Length -lt 8MB } |
    ForEach-Object { Copy-Item $_.FullName (Join-Path $out 'library') ; Note "library file: $($_.Name) $($_.Length)" }
# djay's per-track analysis (.djayMetadata: beat grid, waveform), wherever Windows' djay keeps it
New-Item -ItemType Directory -Force (Join-Path $out 'metadata') | Out-Null
foreach ($root in @($env:LOCALAPPDATA, $env:APPDATA, "$env:USERPROFILE\Music", "$env:USERPROFILE\Documents")) {
    Get-ChildItem $root -Recurse -Force -Filter '*.djayMetadata' -ErrorAction SilentlyContinue | Select-Object -First 6 |
        ForEach-Object { Note "metadata: $($_.FullName) $($_.Length)"; Copy-Item $_.FullName (Join-Path $out 'metadata') }
}
Get-ChildItem (Join-Path $env:LOCALAPPDATA "Packages\$($appx.PackageFamilyName)") -Recurse -Force -ErrorAction SilentlyContinue |
    Where-Object { -not $_.PSIsContainer -and $_.FullName -notmatch 'Sentry|remote_config' } |
    ForEach-Object { '{0,12} {1}' -f $_.Length, $_.FullName } | Set-Content (Join-Path $out 'package-state-after.txt')
Get-ChildItem (Split-Path $lib) -Recurse -Depth 2 -ErrorAction SilentlyContinue | ForEach-Object { Note "djay folder: $($_.FullName) $($_.Length)" }

# 9. What it wrote and what it sent
Stop-Process -Id $listener.Id -ErrorAction SilentlyContinue
Start-Sleep 2
$packets = @(Get-Content (Join-Path $out 'osc.jsonl') -ErrorAction SilentlyContinue)
Note ("OSC packets: {0}" -f $packets.Count)
$packets | Select-Object -First 40 | ForEach-Object { Note "osc: $_" }
Listing 'after'
$new = Compare-Object (Get-Content (Join-Path $out 'files-before.txt')) (Get-Content (Join-Path $out 'files-after.txt')) |
    Where-Object SideIndicator -eq '=>' | Select-Object -ExpandProperty InputObject
$new | Set-Content (Join-Path $out 'files-new.txt')
if (-not $scan.WaitForExit(900000)) { Note 'string scan still running after 15 min' }
Get-Content (Join-Path $out 'scan.txt') -ErrorAction SilentlyContinue | ForEach-Object { Note "scan: $_" }
Note 'probe finished'
