# The bridge probe: djay installed on a GitHub Windows runner and started with a test track, then a test bridge loaded
# inside it (bridge\djay_probe.dll) that lists what djay's Objective-C runtime knows: its classes, their methods, ivars
# and properties. Everything lands in .\out (pushed to the probe-bridge-results branch).
param([string]$Dll = "$PSScriptRoot\bridge\djay_probe2.dll", [string]$Injector = "$PSScriptRoot\bridge\inject.exe", [string]$Client = "")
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
function Djay { Get-Process djayApp -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1 }

# 1. djay, test tracks, preferences past its first run
$w = & winget install --id 9P9RB7ZF49XK --source msstore --accept-package-agreements --accept-source-agreements --silent 2>&1
$appx = Get-AppxPackage *djay* -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $appx) { Note 'djay did not install'; $w | Select-Object -Last 5 | ForEach-Object { Note "winget: $_" }; exit 0 }
Note "djay $($appx.Version)"
& python "$PSScriptRoot\make_tracks.py" "$env:USERPROFILE\Music" 2>&1 | ForEach-Object { Note "tracks: $_" }
$prefsDir = Join-Path $env:LOCALAPPDATA "Packages\$($appx.PackageFamilyName)\LocalCache\Local\Algoriddim\djay\Preferences"
& python "$PSScriptRoot\set_prefs.py" --seed (Join-Path $prefsDir 'com.algoriddim.djay-windows.plist') 2>&1 | ForEach-Object { Note "seed: $_" }

# 2. djay started with a track
$aumid = "$($appx.PackageFamilyName)!App"
$track = Join-Path $env:USERPROFILE 'Music\Wave Probe 124.wav'
Note ([Input]::Launch($aumid, "`"$track`""))
for ($i = 0; $i -lt 40 -and -not (Djay); $i++) { Start-Sleep 2 }
Start-Sleep 15
$p = Djay
if (-not $p) { Note 'djay has no window'; Shot 'no-window'; exit 0 }
[Input]::ShowWindow($p.MainWindowHandle, 3) | Out-Null
Start-Sleep 3
Shot 'started'

# 3. The bridge: its folder and the output folder readable (and writable) by an app package, then loaded inside djay
$folder = 'C:\djw'
New-Item -ItemType Directory -Force "$folder\out" | Out-Null
Copy-Item $Dll "$folder\djay_probe2.dll"
Copy-Item (Join-Path $env:USERPROFILE 'Music\Wave Probe 128.wav') "$folder\track128.wav"
[Environment]::SetEnvironmentVariable('DJW_OUT', "$folder\out", 'Machine')
[Environment]::SetEnvironmentVariable('DJW_TRACK', "$folder\track128.wav", 'Machine')
& icacls $folder /grant '*S-1-15-2-1:(OI)(CI)(F)' /T | Out-Null
& icacls $folder /grant 'Everyone:(OI)(CI)(F)' /T | Out-Null
# the bridge reads these from djay's own environment: djay is restarted with them set
Get-Process djayApp -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep 3
$env:DJW_OUT = "$folder\out"; $env:DJW_TRACK = "$folder\track128.wav"
Note ([Input]::Launch($aumid, "`"$track`""))
for ($i = 0; $i -lt 40 -and -not (Djay); $i++) { Start-Sleep 2 }
Start-Sleep 15
$p = Djay
[Input]::ShowWindow($p.MainWindowHandle, 3) | Out-Null
Start-Sleep 3
$r = & $Injector $p.Id "$folder\djay_probe2.dll" 2>&1
$r | ForEach-Object { Note "inject: $_" }
function ReadLog([string]$path) {
    try {
        $fs = [System.IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
        $sr = New-Object System.IO.StreamReader($fs)
        $t = $sr.ReadToEnd(); $sr.Close(); $fs.Close(); return $t
    } catch { return '' }
}
if ($Client) {
    # the real bridge: wait until it is ready, then drive it through its pipes
    for ($i = 0; $i -lt 60 -and -not ((ReadLog "$folder\out\bridge-log.txt") -match 'bridge ready'); $i++) { Start-Sleep 2 }
    Start-Sleep 3
    Shot 'bridge-ready'
    $job = Start-Job { param($c, $t) & $c $t 2>&1 } -ArgumentList $Client, "$folder\track128.wav"
    Wait-Job $job -Timeout 120 | Out-Null
    Receive-Job $job | Set-Content (Join-Path $out 'client.txt')
    Stop-Job $job -ErrorAction SilentlyContinue
    if (Test-Path "$PWD\native\djay_bridge\grab_test.exe") { & "$PWD\native\djay_bridge\grab_test.exe" (Join-Path $out 'grab') 2>&1 | Set-Content (Join-Path $out 'grab.txt') }
    Shot 'client-done'
    ReadLog "$folder\out\bridge-log.txt" | Set-Content (Join-Path $out 'bridge-log.txt')
    Note ("djay still running: {0}" -f [bool](Get-Process djayApp -ErrorAction SilentlyContinue))
    exit 0
}
$shot = $false
for ($i = 0; $i -lt 90; $i++) {
    $log = "$folder\out\bridge-log.txt"
    $text = ReadLog $log
    if (-not $shot -and $text -match 'PLAYING-NOW') { Shot 'playing-deck2'; $shot = $true }
    if ($text -match '(?m)^done') { Start-Sleep 3; break }
    Start-Sleep 2
}
Note ("djay still running: {0}" -f [bool](Get-Process djayApp -ErrorAction SilentlyContinue))
Shot 'after-bridge'
ReadLog "$folder\out\bridge-log.txt" | Set-Content (Join-Path $out 'bridge-log.txt')
Shot 'end-state'
Copy-Item "$folder\out\*" $out -ErrorAction SilentlyContinue
Get-ChildItem $out | ForEach-Object { Note ("out: {0} {1}" -f $_.Name, $_.Length) }
Note 'probe finished'
