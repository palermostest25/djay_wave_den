<#
.SYNOPSIS
    Turns this Windows computer into a djay Wave box: it switches on, signs in to the DJ account by itself and starts
    straight into djay Wave, with djay behind it. Also cleans up earlier attempts, and undoes itself.

.DESCRIPTION
    Run it from an administrator account that is NOT the DJ account, in an administrator PowerShell:

        irm https://github.com/palermostest25/djay_wave_den/releases/latest/download/Make-DjayWaveBox.ps1 | iex

    or, with the file:  powershell -ExecutionPolicy Bypass -File .\Make-DjayWaveBox.ps1

    First it says how the computer is set up now (every part a djay Wave box needs, and anything left over from
    earlier attempts: other shells, kiosk settings, startup entries, tasks). Then, after you type YES:

      1. Clears what earlier attempts left behind: Assigned Access (kiosk), replaced shells, Wave or Rekordbox Wave
         startup entries and tasks, djay Wave's old "DJ account" switch. Rekordbox, Rekordbox Wave, djay and your
         music are not removed.
      2. The DJ account: created if missing (a standard account), its password set.
      3. djay Wave for the DJ account: the latest release from GitHub (checked against GitHub's checksum), where it
         updates itself without an administrator.
      4. djay Wave as what the DJ account starts: Windows IoT Enterprise / Enterprise / Education use Shell Launcher
         (Wave instead of the taskbar, started again if it ever crashes, Windows' desktop behind it on demand);
         Home and Pro start Wave at sign-in over the normal desktop.
      5. Automatic sign-in to the DJ account (the password kept as Windows' encrypted secret, as Autologon does).
      6. The Windows key blocked, no Windows logo or sign-in animation (Enterprise editions; switches below).
      7. Lid and power button: sleep; no password on waking; no notifications or "finish setting up" screens over
         Wave; Windows Update only when an administrator chooses; touch keyboard and Wi-Fi services on.

    Safe to run again at any time: every run puts every part right. If Windows has to restart to turn its
    features on, the script finishes by itself at the next start (as SYSTEM), then restarts into Wave.
    Log: C:\ProgramData\DjayWave\box.log

.PARAMETER User
    The DJ account's name. Default DJ.

.PARAMETER Password
    The DJ account's password (asked for when not given). Automatic sign-in needs it.

.PARAMETER Check
    Only say how things are; change nothing.

.PARAMETER Undo
    Give the DJ account Windows' normal desktop again and put back every Windows setting this changed. The accounts,
    djay, djay Wave and your music stay.

.PARAMETER WaveExe
    A djay Wave exe to use instead of downloading the latest release (the portable djay-Wave-Windows-x64.exe).

.PARAMETER KeepWindowsKeys
    Leave the Windows key and its shortcuts working.

.PARAMETER KeepBootScreen
    Leave Windows' logo and spinner at boot.

.PARAMETER NoFastStartup
    Leave fast startup off: for a computer that also starts another system (Linux, Bliss OS, another Windows).

.PARAMETER NoAutoSignIn
    Don't sign in to the DJ account by itself.

.PARAMETER Yes
    Don't ask before changing things.

.PARAMETER DryRun
    Say what would be done; change nothing.

.PARAMETER AtBoot
    Used by the script itself: the run at startup that finishes after a restart.
#>
[CmdletBinding()]
param(
    [string]$User = 'DJ',
    [object]$Password,
    [switch]$Check,
    [switch]$Undo,
    [string]$WaveExe,
    [switch]$KeepWindowsKeys,
    [switch]$KeepBootScreen,
    [switch]$NoFastStartup,
    [switch]$NoAutoSignIn,
    [switch]$Yes,
    [switch]$DryRun,
    [switch]$AtBoot
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest is many times slower drawing its progress bar
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }

$Repo = 'palermostest25/djay_wave_den'
$ScriptUrl = "https://github.com/$Repo/releases/latest/download/Make-DjayWaveBox.ps1"
$Asset = 'djay-Wave-Windows-x64.exe'
$DjayFamily = '59BEBC1A.djay_e3tqh12mt5rj6'
$DjayStoreId = '9P9RB7ZF49XK'   # djay Pro in the Microsoft Store
$Work = Join-Path ([Environment]::GetFolderPath('CommonApplicationData')) 'DjayWave'
$TaskName = 'djay Wave box'
$StateKey = 'HKLM:\SOFTWARE\DjayWave\Box'
$Embedded = 'root\standardcimv2\embedded'
$Winlogon = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
$LogonKey = 'HKLM:\SOFTWARE\Microsoft\Windows Embedded\EmbeddedLogon'
$WakeKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Power\PowerSettings\0e796bdb-100d-47d6-a2d5-f7d2daa51f51'
$UpdateKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU'
$script:RestartNeeded = $false
$script:Problems = New-Object System.Collections.Generic.List[string]
$script:Notes = New-Object System.Collections.Generic.List[string]

# ---- small helpers ------------------------------------------------------------------------------------------------
function Say([string]$text = '') { Write-Host $text }
function Head([string]$text) { Write-Host ''; Write-Host $text -ForegroundColor Cyan }
function Good([string]$what, [string]$value) { Write-Host ('  {0,-34} ' -f $what) -NoNewline; Write-Host $value -ForegroundColor Green }
function Bad([string]$what, [string]$value) { Write-Host ('  {0,-34} ' -f $what) -NoNewline; Write-Host $value -ForegroundColor Yellow }
function Info([string]$what, [string]$value) { Write-Host ('  {0,-34} {1}' -f $what, $value) }
function Problem([string]$text) { $script:Problems.Add($text) }
function Note([string]$text) { $script:Notes.Add($text) }

# One change: said, done (unless a dry run), and a failure said without stopping the rest.
function Step([string]$what, [scriptblock]$do) {
    if ($DryRun) { Write-Host "  would: $what" -ForegroundColor DarkGray; return }
    Write-Host "  $what"
    try { & $do | Out-Null }
    catch {
        Write-Host "    did not work: $($_.Exception.Message)" -ForegroundColor Yellow
        Problem "$what - $($_.Exception.Message)"
    }
}
# A step whose failure stops the run.
function Must([string]$what, [scriptblock]$do) {
    if ($DryRun) { Write-Host "  would: $what" -ForegroundColor DarkGray; return }
    Write-Host "  $what"
    & $do | Out-Null
}
# A program run with its error output caught: Windows PowerShell 5.1 turns any line a program writes to stderr into a
# stopping error while $ErrorActionPreference is Stop, even when that output is redirected. Its exit code is in
# $LASTEXITCODE afterwards.
function Native([scriptblock]$run) {
    $before = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $run 2>&1 | ForEach-Object { "$_" } }
    finally { $ErrorActionPreference = $before }
}
function Set-Value([string]$path, [string]$name, $value, [string]$type = 'DWord') {
    if (-not (Test-Path $path)) { New-Item -Path $path -Force | Out-Null }
    New-ItemProperty -Path $path -Name $name -Value $value -PropertyType $type -Force | Out-Null
}
function Get-Value([string]$path, [string]$name) {
    $item = Get-ItemProperty -Path $path -Name $name -ErrorAction SilentlyContinue
    if ($item) { return $item.$name }
    return $null
}
function Remove-Value([string]$path, [string]$name) {
    if (Test-Path $path) { Remove-ItemProperty -Path $path -Name $name -ErrorAction SilentlyContinue }
}
function Is-Admin {
    return ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}
function Embedded-Ready([string]$class) {
    return [bool](Get-CimClass -Namespace $Embedded -ClassName $class -ErrorAction SilentlyContinue)
}
function Feature-State([string]$name) {
    try {
        $f = Get-WindowsOptionalFeature -Online -FeatureName $name -ErrorAction Stop
        if ($f) { return [string]$f.State }
    } catch { }
    return 'missing'
}
function Enable-Feature([string]$name) {
    $state = Feature-State $name
    if ($state -eq 'missing') { throw "This Windows has no $name." }
    if ($state -ne 'Enabled') {
        $result = Enable-WindowsOptionalFeature -Online -FeatureName $name -All -NoRestart -WarningAction SilentlyContinue
        if ($result.RestartNeeded) { $script:RestartNeeded = $true }
    }
}
function Plain([object]$secret) {
    if ($null -eq $secret) { return $null }
    if ($secret -is [Security.SecureString]) {
        $b = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secret)
        try { return [Runtime.InteropServices.Marshal]::PtrToStringBSTR($b) } finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($b) }
    }
    return [string]$secret
}
# The DJ account's own registry (HKEY_CURRENT_USER when it is signed in), loaded for the time of $do when it isn't.
function With-UserHive([string]$sid, [string]$profilePath, [scriptblock]$do) {
    $loaded = Test-Path "Registry::HKEY_USERS\$sid"
    $hive = if ($loaded) { "Registry::HKEY_USERS\$sid" } else { 'Registry::HKEY_USERS\DjayWaveBox' }
    if (-not $loaded) {
        $file = Join-Path $profilePath 'NTUSER.DAT'
        if (-not (Test-Path $file)) { throw "the account's registry ($file) isn't there" }
        Native { & reg.exe load 'HKU\DjayWaveBox' $file } | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "the account's registry couldn't be opened (is it signed in somewhere?)" }
    }
    try { & $do $hive }
    finally {
        if (-not $loaded) { [gc]::Collect(); Start-Sleep -Milliseconds 400; Native { & reg.exe unload 'HKU\DjayWaveBox' } | Out-Null }
    }
}
function Shell-Of([string]$sid) {
    if (-not (Embedded-Ready 'WESL_UserSetting')) { return $null }
    try {
        $r = Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName GetCustomShell -Arguments @{ Sid = $sid } -ErrorAction Stop
        return [string]$r.Shell
    } catch { return '' }
}
function Describe-Shell([string]$shell) {
    if ($null -eq $shell -or $shell -eq '') { return "Windows' desktop" }
    if ($shell -like '*djay Wave.exe*') { return "djay Wave ($shell)" }
    if ($shell -like '*Rekordbox Wave.exe*') { return "Rekordbox Wave ($shell)" }
    return $shell
}
function Wave-Version([string]$exe) {
    if (-not (Test-Path $exe)) { return $null }
    $v = (Get-Item $exe).VersionInfo.ProductVersion
    if (-not $v) { $v = (Get-Item $exe).VersionInfo.FileVersion }
    if (-not $v) { $v = '?' }
    return $v
}
function Pending-Restart {
    return (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Component Based Servicing\RebootPending') -or
           (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\WindowsUpdate\Auto Update\RebootRequired')
}
# Windows 11 (24H2 on) lists the Wi-Fi networks around only to apps allowed to use location: Wave's WI-FI needs it.
$LocationConsent = 'SOFTWARE\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\location'
$LocationSensor = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Sensor\Overrides\{BFA794E4-F964-4FDB-90F6-51056BFE4B44}'
function Location-Blocked {
    $why = @()
    if ((Get-Value "HKLM:\$LocationConsent" 'Value') -eq 'Deny') { $why += 'location is off for the computer' }
    if ((Get-Value "HKLM:\$LocationConsent\NonPackaged" 'Value') -eq 'Deny') { $why += 'desktop apps are denied location' }
    if ((Get-Value 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors' 'DisableLocation') -eq 1) { $why += 'a policy switches location off' }
    if ((Get-Value 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\AppPrivacy' 'LetAppsAccessLocation') -eq 2) { $why += 'a policy denies apps location' }
    # what a device manager (Intune, a work or school account) or an earlier tweak leaves behind: Windows' own settings page
    # then says "disabled by your administrator"
    if ((Get-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\System\AllowLocation' 'value') -eq 0) { $why += 'a device policy forces location off' }
    if ((Get-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\Privacy\LetAppsAccessLocation' 'value') -eq 2) { $why += 'a device policy denies apps location' }
    if ((Get-Value 'HKLM:\SYSTEM\CurrentControlSet\Services\lfsvc\Service\Configuration' 'Status') -eq 0) { $why += 'the location service is turned off' }
    if ((Get-Value $LocationSensor 'SensorPermissionState') -eq 0) { $why += 'the location sensor is switched off (a privacy tweak)' }
    if ((Get-Value 'HKCU:\SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors' 'DisableLocation') -eq 1) { $why += 'a policy for this account switches location off' }
    $lfsvc = Get-Service -Name lfsvc -ErrorAction SilentlyContinue
    if ($lfsvc -and $lfsvc.StartType -eq 'Disabled') { $why += 'the location service is switched off' }
    return $why -join ', '
}
# A policy in the local Group Policy file comes back at Windows' next policy refresh even after its registry value is
# removed: the location ones are taken out of the file too (a copy is kept beside it).
function Remove-LocationPolicies([string]$pol) {
    if (-not (Test-Path $pol)) { return }
    try {
        $b = [IO.File]::ReadAllBytes($pol)
        $out = New-Object IO.MemoryStream
        $out.Write($b, 0, 8)
        $i = 8; $dropped = 0
        while ($i -lt $b.Length) {
            $start = $i; $i += 2
            $j = $i; while ([BitConverter]::ToUInt16($b, $j) -ne 0) { $j += 2 }
            $key = [Text.Encoding]::Unicode.GetString($b, $i, $j - $i); $i = $j + 4
            $j = $i; while ([BitConverter]::ToUInt16($b, $j) -ne 0) { $j += 2 }
            $name = [Text.Encoding]::Unicode.GetString($b, $i, $j - $i); $i = $j + 4
            $i += 6
            $size = [BitConverter]::ToUInt32($b, $i); $i += 6 + $size + 2
            if ($key -match 'LocationAndSensors|AppPrivacy' -and $name -match 'DisableLocation|DisableWindowsLocationProvider|LetAppsAccessLocation') { $dropped++ }
            else { $out.Write($b, $start, $i - $start) }
        }
        if ($dropped -and $i -eq $b.Length) {
            Copy-Item $pol "$pol.djaywave-backup" -Force
            [IO.File]::WriteAllBytes($pol, $out.ToArray())
        }
    } catch { Note "The local Group Policy file ($pol) couldn't be read: if location turns off again, run this script again." }
}
function Leftover([string]$text) { return $text -match 'djay Wave|Rekordbox Wave|djay_wave|rkbx_wave|WaveAppliance' }

# Windows' encrypted store for the automatic sign-in password (LsaStorePrivateData "DefaultPassword"), as Microsoft's
# Autologon keeps it: not readable in the registry.
if (-not ('DjayWaveLsa' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class DjayWaveLsa {
    [StructLayout(LayoutKind.Sequential)] struct LsaString { public UInt16 Length; public UInt16 MaximumLength; public IntPtr Buffer; }
    [StructLayout(LayoutKind.Sequential)] struct LsaAttributes { public int Length; public IntPtr RootDirectory; public IntPtr ObjectName; public uint Attributes; public IntPtr SecurityDescriptor; public IntPtr SecurityQualityOfService; }
    [DllImport("advapi32.dll")] static extern uint LsaOpenPolicy(IntPtr system, ref LsaAttributes attributes, uint access, out IntPtr policy);
    [DllImport("advapi32.dll")] static extern uint LsaStorePrivateData(IntPtr policy, ref LsaString key, IntPtr data);
    [DllImport("advapi32.dll")] static extern uint LsaClose(IntPtr policy);
    [DllImport("advapi32.dll")] static extern int LsaNtStatusToWinError(uint status);
    [DllImport("advapi32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool LogonUser(string user, string domain, string password, int type, int provider, out IntPtr token);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    static LsaString Make(string s) {
        LsaString u = new LsaString();
        u.Buffer = Marshal.StringToHGlobalUni(s);
        u.Length = (UInt16)(s.Length * 2);
        u.MaximumLength = (UInt16)(s.Length * 2 + 2);
        return u;
    }
    // value null: the secret is removed.
    public static int Store(string key, string value) {
        LsaAttributes attributes = new LsaAttributes();
        attributes.Length = Marshal.SizeOf(typeof(LsaAttributes));
        IntPtr policy;
        uint status = LsaOpenPolicy(IntPtr.Zero, ref attributes, 0x00F0FFF, out policy);
        if (status != 0) return LsaNtStatusToWinError(status);
        LsaString k = Make(key);
        IntPtr d = IntPtr.Zero;
        LsaString data = new LsaString();
        if (value != null) { data = Make(value); d = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(LsaString))); Marshal.StructureToPtr(data, d, false); }
        status = LsaStorePrivateData(policy, ref k, d);
        Marshal.FreeHGlobal(k.Buffer);
        if (d != IntPtr.Zero) { Marshal.FreeHGlobal(data.Buffer); Marshal.FreeHGlobal(d); }
        LsaClose(policy);
        return status == 0 ? 0 : LsaNtStatusToWinError(status);
    }
    // 0 when user and password sign in; else Windows' error (1326 wrong password, 1327 blank-password rule...).
    public static int TryLogon(string user, string password) {
        IntPtr token;
        if (LogonUser(user, ".", password, 2, 0, out token)) { CloseHandle(token); return 0; }
        return Marshal.GetLastWin32Error();
    }
}
'@
}

# ---- how things are -----------------------------------------------------------------------------------------------
function Get-Facts {
    $f = @{}
    $cv = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
    $f.Edition = [string]$cv.EditionID
    $f.Product = [string]$cv.ProductName
    $f.Build = [string]$cv.CurrentBuild
    $f.Enterprise = $f.Edition -match 'IoTEnterprise|Enterprise|Education'
    $f.Me = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    $f.Account = Get-LocalUser -Name $User -ErrorAction SilentlyContinue
    $f.Sid = if ($f.Account) { $f.Account.SID.Value } else { $null }
    $f.Profile = $null
    if ($f.Sid) {
        $p = Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq $f.Sid } | Select-Object -First 1
        if ($p) { $f.Profile = $p.LocalPath }
    }
    $f.IsAdmin = $false
    if ($f.Sid) {
        try { $f.IsAdmin = [bool](Get-LocalGroupMember -SID 'S-1-5-32-544' -ErrorAction Stop | Where-Object { $_.SID.Value -eq $f.Sid }) } catch { }
    }
    $f.Target = if ($f.Profile) { Join-Path $f.Profile 'AppData\Local\Programs\djay Wave\djay Wave.exe' } else { $null }
    $f.Shell = if ($f.Sid) { Shell-Of $f.Sid } else { $null }
    $f.ShellLauncher = Embedded-Ready 'WESL_UserSetting'
    $f.Djay = $null
    try { $f.Djay = Get-AppxPackage -AllUsers -Name '59BEBC1A.djay' -ErrorAction Stop | Sort-Object Version -Descending | Select-Object -First 1 } catch { $f.Djay = 'unknown' }
    $f.DjayForUser = $false
    if ($f.Djay -and $f.Djay -ne 'unknown' -and $f.Sid) {
        $f.DjayForUser = [bool]($f.Djay.PackageUserInformation | Where-Object { $_.UserSecurityId.Sid -eq $f.Sid -and $_.InstallState -eq 'Installed' })
    }
    $f.Winlogon = Get-ItemProperty $Winlogon -ErrorAction SilentlyContinue
    $f.Assigned = $null
    try { $f.Assigned = Get-AssignedAccess -ErrorAction Stop } catch { }
    $f.Tasks = @()
    try {
        $f.Tasks = @(Get-ScheduledTask -ErrorAction Stop | Where-Object {
            $_.TaskName -ne $TaskName -and ((Leftover $_.TaskName) -or (@($_.Actions | ForEach-Object { "$($_.Execute) $($_.Arguments)" }) -join ' ') -match 'djay Wave\.exe|Rekordbox Wave\.exe|WaveAppliance')
        })
    } catch { }
    $f.Ifeo = Get-Value 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\explorer.exe' 'Debugger'
    $f.MachineRun = @()
    foreach ($key in 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Run') {
        $item = Get-ItemProperty $key -ErrorAction SilentlyContinue
        if ($item) { foreach ($p in $item.PSObject.Properties) { if ($p.Name -notlike 'PS*' -and (Leftover "$($p.Name) $($p.Value)")) { $f.MachineRun += [pscustomobject]@{ Key = $key; Name = $p.Name; Value = $p.Value } } } }
    }
    $f.CommonStartup = @(Get-ChildItem (Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Startup') -Filter *.lnk -ErrorAction SilentlyContinue | Where-Object { Leftover $_.Name })
    $f.UserShell = $null; $f.UserPolicyShell = $null; $f.UserRun = @(); $f.UserStartup = @()
    if ($f.Profile) {
        $f.UserStartup = @(Get-ChildItem (Join-Path $f.Profile 'AppData\Roaming\Microsoft\Windows\Start Menu\Programs\Startup') -Filter *.lnk -ErrorAction SilentlyContinue | Where-Object { Leftover $_.Name })
        try {
            With-UserHive $f.Sid $f.Profile {
                param($hive)
                $f.UserShell = Get-Value "$hive\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" 'Shell'
                $f.UserPolicyShell = Get-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Policies\System" 'Shell'
                $item = Get-ItemProperty "$hive\Software\Microsoft\Windows\CurrentVersion\Run" -ErrorAction SilentlyContinue
                if ($item) { foreach ($p in $item.PSObject.Properties) { if ($p.Name -notlike 'PS*' -and (Leftover "$($p.Name) $($p.Value)")) { $f.UserRun += [pscustomobject]@{ Name = $p.Name; Value = $p.Value } } } }
            }
        } catch { $f.HiveError = $_.Exception.Message }
    }
    $f.OldSwitch = Test-Path 'HKLM:\SOFTWARE\DjayWave\DjAccount'
    $f.Wlan = Get-Service -Name WlanSvc -ErrorAction SilentlyContinue
    $f.Location = Location-Blocked
    $f.Pending = Pending-Restart
    return $f
}

function Show-Facts($f) {
    Head 'This computer'
    Info 'Windows' "$($f.Product) ($($f.Edition)), build $($f.Build)"
    if ($f.Enterprise) { Good 'Kind of box' 'full (Shell Launcher: Wave instead of the taskbar)' }
    else { Bad 'Kind of box' "simple: $($f.Edition) has no Shell Launcher, so Wave starts over the normal desktop" }
    Info 'Signed in as' $f.Me
    if ($f.Pending) { Bad 'Windows Update' 'waiting for a restart' } else { Good 'Windows Update' 'no restart waiting' }
    if ($f.Wlan) { if ($f.Wlan.Status -eq 'Running') { Good 'Wi-Fi service' 'running' } else { Bad 'Wi-Fi service' "$($f.Wlan.Status) (Wave's WI-FI needs it)" } }
    else { Info 'Wi-Fi service' 'none (no Wi-Fi on this computer?)' }
    if ($f.Location) { Bad 'Location (for the Wi-Fi list)' "$($f.Location): it will be allowed" } else { Good 'Location (for the Wi-Fi list)' 'not blocked' }

    Head "The DJ account ($User)"
    if (-not $f.Account) { Bad 'Account' 'not there yet: it will be made' }
    else {
        if ($f.Account.Enabled) { Good 'Account' 'there' } else { Bad 'Account' 'there, but switched off' }
        if ($f.IsAdmin) { Bad 'Kind' 'administrator (a box should use a standard account)' } else { Good 'Kind' 'standard' }
        if ($f.Profile) { Good 'Signed in before' $f.Profile } else { Bad 'Signed in before' 'never (its folder will be made)' }
    }
    $auto = $f.Winlogon.AutoAdminLogon -eq '1' -and $f.Winlogon.DefaultUserName -eq $User
    if ($auto) { Good 'Signs in by itself' 'yes' } else { Bad 'Signs in by itself' $(if ($f.Winlogon.AutoAdminLogon -eq '1') { "no: as '$($f.Winlogon.DefaultUserName)'" } else { 'no' }) }
    if ($f.Winlogon.DefaultPassword) { Bad 'Password in the registry' 'yes, readable (it will be moved to Windows'' secret store)' }

    Head 'djay and djay Wave'
    if ($f.Djay -eq 'unknown') { Info 'djay Pro' "can't tell" }
    elseif ($f.Djay) {
        Good 'djay Pro' "installed, $($f.Djay.Version)"
        if ($f.DjayForUser) { Good "djay for $User" 'added' } else { Info "djay for $User" "not yet: Wave's set-up guide adds it on the first start" }
    }
    else { Bad 'djay Pro' 'NOT INSTALLED: install it from the Microsoft Store' }
    if ($f.Target -and (Test-Path $f.Target)) { Good "djay Wave for $User" "$(Wave-Version $f.Target) in $($f.Target)" }
    else { Bad "djay Wave for $User" 'not there yet' }
    foreach ($other in @((Join-Path $env:ProgramFiles 'djay Wave\djay Wave.exe'), (Join-Path $env:LOCALAPPDATA 'Programs\djay Wave\djay Wave.exe'))) {
        if ((Test-Path $other) -and $other -ne $f.Target) { Info 'Another djay Wave' "$(Wave-Version $other) in $other" }
    }

    Head 'What the DJ account starts'
    if ($f.ShellLauncher) {
        $d = Describe-Shell $f.Shell
        if ($f.Shell -like '*djay Wave.exe*--appliance*') { Good 'Shell Launcher' $d } else { Bad 'Shell Launcher' $d }
    } elseif ($f.Enterprise) { Bad 'Shell Launcher' "off (it will be turned on: $(Feature-State 'Client-EmbeddedShellLauncher'))" }
    else { Info 'Shell Launcher' "not in $($f.Edition)" }
    $machineShell = [string]$f.Winlogon.Shell
    if ($machineShell -and $machineShell -ne 'explorer.exe') { Bad 'Shell for everyone' "$machineShell (leftover: back to explorer.exe)" }
    if ($f.UserShell) { Bad "$User's own shell" "$($f.UserShell) (leftover)" }
    if ($f.UserPolicyShell) { Bad "$User's shell policy" "$($f.UserPolicyShell) (leftover)" }
    if ($f.Ifeo) { Bad 'Explorer redirected' "$($f.Ifeo) (leftover)" }
    if ($f.Assigned) { Bad 'Assigned Access (kiosk)' "on for $($f.Assigned.UserName) $($f.Assigned.AppName) (leftover)" }
    foreach ($r in $f.UserRun) { Info "$User starts at sign-in" "$($r.Name): $($r.Value)" }
    foreach ($r in $f.MachineRun) { Bad 'Everyone starts at sign-in' "$($r.Name): $($r.Value) (leftover)" }
    foreach ($s in @($f.UserStartup) + @($f.CommonStartup)) { Bad 'Startup folder' "$($s.FullName) (leftover)" }
    foreach ($t in $f.Tasks) { Bad 'Scheduled task' "$($t.TaskPath)$($t.TaskName) (leftover)" }
    if ($f.OldSwitch) { Info 'Old DJ account switch' 'there (from SET UP DJAY WAVE): replaced by this' }
    if ($f.HiveError) { Bad "$User's registry" "not read: $($f.HiveError)" }

    Head 'Lockdown'
    $fk = (Feature-State 'Client-KeyboardFilter') -eq 'Enabled'
    if ($fk) { Good 'Keyboard Filter' 'on' } else { Info 'Keyboard Filter' (Feature-State 'Client-KeyboardFilter') }
    if ((Get-Value $LogonKey 'HideFirstLogonAnimation') -eq 1) { Good 'First sign-in animation' 'hidden' } else { Info 'First sign-in animation' 'shown' }
    if ((Get-Value $WakeKey 'ACSettingIndex') -eq 0) { Good 'Password on waking' 'no' } else { Info 'Password on waking' 'yes' }
    if ((Get-Value $UpdateKey 'AUOptions') -eq 2) { Good 'Windows Update' 'only when chosen' } else { Info 'Windows Update' "Windows' default (installs and restarts by itself)" }
}

# ---- the parts ----------------------------------------------------------------------------------------------------
function Clear-Leftovers($f) {
    Head '1. What earlier attempts left behind'
    $any = $false
    if ($f.Assigned) {
        $any = $true
        Step 'Assigned Access (kiosk) off' { Clear-AssignedAccess }
    }
    $machineShell = [string]$f.Winlogon.Shell
    if ($machineShell -and $machineShell -ne 'explorer.exe') {
        $any = $true
        Step "the shell for everyone back to explorer.exe (was $machineShell)" { Set-ItemProperty -Path $Winlogon -Name Shell -Value 'explorer.exe' }
    }
    if ($f.Ifeo) {
        $any = $true
        Step "Explorer no longer redirected to $($f.Ifeo)" { Remove-Value 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\explorer.exe' 'Debugger' }
    }
    foreach ($r in $f.MachineRun) {
        $any = $true
        Step "no '$($r.Name)' at everyone's sign-in" { Remove-Value $r.Key $r.Name }
    }
    foreach ($s in @($f.UserStartup) + @($f.CommonStartup)) {
        $any = $true
        Step "startup shortcut removed: $($s.FullName)" { Remove-Item -LiteralPath $s.FullName -Force }
    }
    foreach ($t in $f.Tasks) {
        $any = $true
        Step "scheduled task removed: $($t.TaskPath)$($t.TaskName)" { Unregister-ScheduledTask -TaskName $t.TaskName -TaskPath $t.TaskPath -Confirm:$false }
    }
    if ($f.Profile -and ($f.UserShell -or $f.UserPolicyShell -or $f.UserRun.Count)) {
        $any = $true
        Step "$User's own shell and Wave startup entries removed" {
            With-UserHive $f.Sid $f.Profile {
                param($hive)
                Remove-Value "$hive\Software\Microsoft\Windows NT\CurrentVersion\Winlogon" 'Shell'
                Remove-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Policies\System" 'Shell'
                foreach ($r in $f.UserRun) { Remove-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Run" $r.Name }
            }
        }
    }
    if ($f.OldSwitch) {
        $any = $true
        Step "djay Wave's old DJ account switch forgotten" { Remove-Item 'HKLM:\SOFTWARE\DjayWave\DjAccount' -Recurse -Force }
    }
    if ($f.Winlogon.DefaultPassword) {
        $any = $true
        Step 'the readable sign-in password removed from the registry' { Remove-Value $Winlogon 'DefaultPassword' }
    }
    if (-not $any) { Say '  nothing found' }
}

function Set-Account($f, [string]$secret) {
    Head "2. The DJ account ($User)"
    $secure = ConvertTo-SecureString $secret -AsPlainText -Force
    if ($f.Account) {
        Must "its password set" { Set-LocalUser -Name $User -Password $secure -PasswordNeverExpires $true }
        if (-not $f.Account.Enabled) { Must 'switched on' { Enable-LocalUser -Name $User } }
    } else {
        Must "made: a standard account named $User" {
            New-LocalUser -Name $User -Password $secure -PasswordNeverExpires -AccountNeverExpires -FullName $User -Description 'djay Wave box' | Out-Null
        }
    }
    Step 'a member of Users' { try { Add-LocalGroupMember -SID 'S-1-5-32-545' -Member $User -ErrorAction Stop } catch { if ($_.Exception.Message -notmatch 'already') { throw } } }
    if ($f.IsAdmin) {
        Step "no longer an administrator (a box runs as a standard account; you keep $($f.Me))" { Remove-LocalGroupMember -SID 'S-1-5-32-544' -Member $User }
    }
    if ($DryRun) { return }
    $logon = [DjayWaveLsa]::TryLogon($User, $secret)
    if ($logon -ne 0) { throw "Windows won't sign $User in with that password (error $logon)." }
    # Its folder, made by signing it in once in the background (as Windows does at a first sign-in).
    if (-not (Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq (Get-LocalUser -Name $User).SID.Value })) {
        Must "its folder made (signed in once in the background)" {
            $seclogon = Get-Service seclogon -ErrorAction SilentlyContinue
            if ($seclogon -and $seclogon.StartType -eq 'Disabled') { Set-Service seclogon -StartupType Manual }
            if ($seclogon -and $seclogon.Status -ne 'Running') { Start-Service seclogon }
            $credential = New-Object System.Management.Automation.PSCredential(".\$User", $secure)
            $p = Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList '/c', 'exit' -Credential $credential -LoadUserProfile -WorkingDirectory $env:SystemRoot -WindowStyle Hidden -PassThru
            $p.WaitForExit(60000) | Out-Null
            if (-not (Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq (Get-LocalUser -Name $User).SID.Value })) {
                throw "$User's folder wasn't made: sign in as $User once, sign out, then run this again."
            }
        }
    }
}

# The latest release's portable exe, checked against the SHA-256 GitHub keeps for it.
function Get-Wave {
    if ($WaveExe) {
        if (-not (Test-Path $WaveExe)) { throw "No djay Wave at $WaveExe" }
        return (Resolve-Path $WaveExe).Path
    }
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $headers = @{ 'User-Agent' = 'djay-wave-box' }
    if ($env:GITHUB_TOKEN) { $headers.Authorization = "Bearer $env:GITHUB_TOKEN" }
    New-Item -ItemType Directory -Force -Path $Work | Out-Null
    $file = Join-Path $Work $Asset
    # The release's details (with GitHub's checksum of each file). GitHub limits how often a computer may ask without
    # signing in; then the file comes straight from the release's download link, unchecked.
    $release = $null
    try { $release = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers }
    catch { Say "    GitHub's release details weren't available ($($_.Exception.Message)): downloading directly" }
    $url = "https://github.com/$Repo/releases/latest/download/$Asset"
    $want = ''
    if ($release) {
        $item = $release.assets | Where-Object { $_.name -eq $Asset } | Select-Object -First 1
        if (-not $item) { throw "The latest release ($($release.tag_name)) has no $Asset." }
        $url = $item.browser_download_url
        $want = [string]$item.digest
        Say "    downloading djay Wave $($release.tag_name)"
    } else { Say '    downloading the latest djay Wave' }
    Invoke-WebRequest -Uri $url -OutFile $file -UseBasicParsing -Headers @{ 'User-Agent' = 'djay-wave-box' }
    $have = (Get-FileHash -Path $file -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($want -match '^sha256:([0-9a-f]{64})$') {
        if ($Matches[1] -ne $have) { Remove-Item $file -Force; throw "The download doesn't match GitHub's checksum: not used." }
        Say '    checked against GitHub''s checksum'
    } else { Say "    (not checked against GitHub's checksum; SHA-256 $have)" }
    if ((Get-Item $file).Length -lt 5MB) { throw "The download is too small to be djay Wave ($((Get-Item $file).Length) bytes)." }
    return $file
}

function Set-Wave($f) {
    Head "3. djay Wave for $User"
    if ($DryRun) { Say '  would: download the latest djay Wave and put it in the account''s Programs folder'; return $f.Target }
    $profilePath = (Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq $f.Sid }).LocalPath
    $target = Join-Path $profilePath 'AppData\Local\Programs\djay Wave\djay Wave.exe'
    $source = Get-Wave
    Must "copied to $target" {
        New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
        if ($source -ne $target) {
            $old = Join-Path (Split-Path $target) 'djay Wave.old.exe'
            if (Test-Path $old) { Remove-Item $old -Force -ErrorAction SilentlyContinue }
            if (Test-Path $target) { Move-Item $target $old -Force }   # a running exe can be renamed, not replaced
            Copy-Item $source $target -Force
        }
        Unblock-File $target
        # Its own folder: Wave updates itself there as the DJ, without an administrator.
        & icacls.exe (Split-Path $target) /grant "*$($f.Sid):(OI)(CI)M" /T /Q | Out-Null
        Say "    version $(Wave-Version $target)"
    }
    Step "shortcuts in $User's Start menu and on its desktop" {
        $shell = New-Object -ComObject WScript.Shell
        foreach ($link in @((Join-Path $profilePath 'AppData\Roaming\Microsoft\Windows\Start Menu\Programs\djay Wave.lnk'), (Join-Path $profilePath 'Desktop\djay Wave.lnk'))) {
            New-Item -ItemType Directory -Force -Path (Split-Path $link) | Out-Null
            $s = $shell.CreateShortcut($link)
            $s.TargetPath = $target
            $s.Arguments = '--appliance --desktop'
            $s.WorkingDirectory = Split-Path $target
            $s.Description = 'djay Wave: the deck screen for djay Pro'
            $s.Save()
        }
    }
    return $target
}

function Set-Start($f, [string]$target) {
    Head '4. djay Wave as what the DJ account starts'
    $command = "`"$target`" --appliance --desktop"
    if ($f.Enterprise) {
        Step 'Shell Launcher on' { Enable-Feature 'Client-EmbeddedShellLauncher' }
        Step "$User starts djay Wave instead of the taskbar (again if it ever crashes)" {
            if (-not (Embedded-Ready 'WESL_UserSetting')) { $script:RestartNeeded = $true; Say '    ready after a restart: finished then'; return }
            Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetDefaultShell -Arguments @{ Shell = 'explorer.exe'; DefaultAction = [int]0 } | Out-Null
            try { Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName RemoveCustomShell -Arguments @{ Sid = $f.Sid } -ErrorAction Stop | Out-Null } catch { }
            # Exit code 0 (Wave stepping aside for another copy, replaced by an update, QUIT TO DESKTOP): nothing.
            # Anything else (a crash): Wave again.
            Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetCustomShell -Arguments @{
                Sid = $f.Sid; Shell = $command; CustomReturnCodes = [int[]]@(0); CustomReturnCodesAction = [int[]]@(3); DefaultAction = [int]0 } | Out-Null
            Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetEnabled -Arguments @{ Enabled = $true } | Out-Null
        }
        Step "no djay Wave at $User's sign-in as well (Shell Launcher starts it)" {
            With-UserHive $f.Sid $f.Profile { param($hive) Remove-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Run" 'djay Wave' }
        }
    } else {
        Step "$User starts djay Wave at sign-in, filling the screen over the desktop" {
            With-UserHive $f.Sid $f.Profile { param($hive) Set-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Run" 'djay Wave' $command 'String' }
        }
        Note "This is $($f.Edition): without Shell Launcher, Windows' taskbar is behind Wave and Wave isn't started again by itself after a crash (open it from the desktop)."
    }
}

function Set-AutoSignIn([string]$secret) {
    Head '5. Signing in by itself'
    if ($NoAutoSignIn) {
        Step 'automatic sign-in off (-NoAutoSignIn)' { Set-ItemProperty -Path $Winlogon -Name AutoAdminLogon -Value '0' }
        return
    }
    Must "$User signs in by itself when the computer starts" {
        $stored = [DjayWaveLsa]::Store('DefaultPassword', $secret)
        if ($stored -ne 0) { throw "Windows wouldn't keep the password (error $stored)." }
        Set-ItemProperty -Path $Winlogon -Name AutoAdminLogon -Value '1'
        Set-ItemProperty -Path $Winlogon -Name DefaultUserName -Value $User
        Set-ItemProperty -Path $Winlogon -Name DefaultDomainName -Value $env:COMPUTERNAME
        Remove-Value $Winlogon 'DefaultPassword'
        Remove-Value $Winlogon 'AutoLogonCount'
        Remove-Value $Winlogon 'ForceAutoLogon'
        # Windows Hello's "only Windows Hello sign-in" hides automatic sign-in.
        Set-Value 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\PasswordLess\Device' 'DevicePasswordLessBuildVersion' 0
    }
}

function Set-Lockdown($f) {
    Head '6. The Windows key, the logo and the sign-in screen'
    if (-not $f.Enterprise) { Say "  not in $($f.Edition) (Windows IoT Enterprise / Enterprise / Education only)" }
    else {
        if ($KeepWindowsKeys) { Say '  Windows key: left working (-KeepWindowsKeys)' }
        else {
            Step 'Keyboard Filter on' { Enable-Feature 'Client-KeyboardFilter' }
            Step 'the Windows key, Win+ shortcuts and Ctrl+Esc blocked (administrators aren''t)' {
                if (-not (Embedded-Ready 'WEKF_PredefinedKey')) { $script:RestartNeeded = $true; Say '    ready after a restart: finished then'; return }
                Get-CimInstance -Namespace $Embedded -ClassName WEKF_PredefinedKey |
                    Where-Object { ($_.Id -match '^(Win|Windows|LWin|RWin)' -or $_.Id -eq 'Ctrl+Esc') -and -not $_.Enabled } |
                    ForEach-Object { Set-CimInstance -InputObject $_ -Property @{ Enabled = $true } }
                $s = Get-CimInstance -Namespace $Embedded -ClassName WEKF_Settings | Where-Object { $_.Name -eq 'DisableKeyboardFilterForAdministrators' }
                if ($s) { Set-CimInstance -InputObject $s -Property @{ Value = 'true' } }
            }
        }
        if ($KeepBootScreen) { Say '  boot logo: left (-KeepBootScreen)' }
        else {
            Step 'unbranded boot and custom sign-in on' { Enable-Feature 'Client-EmbeddedBootExp'; Enable-Feature 'Client-EmbeddedLogon' }
            Step 'no Windows logo or spinner at boot' {
                & bcdedit.exe /set '{globalsettings}' bootuxdisabled on | Out-Null
                & bcdedit.exe /set '{current}' quietboot yes | Out-Null
            }
        }
    }
    Step 'no first sign-in animation' {
        Set-Value $LogonKey 'HideFirstLogonAnimation' 1
        Set-Value $Winlogon 'EnableFirstLogonAnimation' 0
        # Kept visible: with it hidden, SIGN OUT in Wave could leave a black screen instead of Windows' sign-in.
        Set-Value $LogonKey 'HideAutoLogonUI' 0
    }
    $loaders = @(Native { & bcdedit.exe /enum osloader } | Select-String -Pattern '^identifier').Count
    if ($loaders -gt 1) {
        Step 'Windows'' boot menu: "djay Wave" first, chosen after 3 seconds' {
            & bcdedit.exe /set '{current}' description 'djay Wave' | Out-Null
            & bcdedit.exe /default '{current}' | Out-Null
            & bcdedit.exe /timeout 3 | Out-Null
        }
    }
}

function Set-Comfort($f) {
    Head '7. Power, notifications, updates, keyboard and Wi-Fi'
    Step 'lid and power button: sleep' {
        foreach ($setting in 'LIDACTION', 'PBUTTONACTION') {
            & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_BUTTONS $setting 1 | Out-Null
            & powercfg.exe /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS $setting 1 | Out-Null
        }
        & powercfg.exe /setactive SCHEME_CURRENT | Out-Null
    }
    Step 'no password on waking (straight back into Wave)' {
        & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_NONE CONSOLELOCK 0 | Out-Null
        & powercfg.exe /setdcvalueindex SCHEME_CURRENT SUB_NONE CONSOLELOCK 0 | Out-Null
        & powercfg.exe /setactive SCHEME_CURRENT | Out-Null
        Set-Value $WakeKey 'ACSettingIndex' 0
        Set-Value $WakeKey 'DCSettingIndex' 0
    }
    if ($NoFastStartup) { Step 'fast startup off (another system starts from this computer)' { Set-Value 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power' 'HiberbootEnabled' 0 } }
    else {
        Step 'fast startup on' {
            Native { & powercfg.exe /hibernate on } | Out-Null
            if ($LASTEXITCODE -ne 0) { Say '    (this computer can''t hibernate, so it has no fast startup)'; return }
            Set-Value 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power' 'HiberbootEnabled' 1
        }
    }
    Step "nothing pops up over Wave for $User (notifications, tips, `"finish setting up`")" {
        With-UserHive $f.Sid $f.Profile {
            param($hive)
            Set-Value "$hive\Software\Microsoft\Windows\CurrentVersion\PushNotifications" 'ToastEnabled' 0
            Set-Value "$hive\Software\Policies\Microsoft\Windows\CurrentVersion\PushNotifications" 'NoToastApplicationNotification' 1
            Set-Value "$hive\Software\Policies\Microsoft\Windows\Explorer" 'DisableNotificationCenter' 1
            $cdm = "$hive\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager"
            foreach ($name in 'SubscribedContent-310093Enabled', 'SubscribedContent-338389Enabled', 'SubscribedContent-338388Enabled', 'SoftLandingEnabled', 'SystemPaneSuggestionsEnabled') { Set-Value $cdm $name 0 }
            Set-Value "$hive\Software\Microsoft\Windows\CurrentVersion\UserProfileEngagement" 'ScoobeSystemSettingEnabled' 0
        }
    }
    Step 'Windows Update only when an administrator chooses (no restarts by itself)' {
        Set-Value $UpdateKey 'NoAutoUpdate' 0
        Set-Value $UpdateKey 'AUOptions' 2
        Set-Value $UpdateKey 'NoAutoRebootWithLoggedOnUsers' 1
    }
    Step 'touch keyboard services not switched off' {
        # Windows 11 protects its text input service (even from administrators) and starts it itself: only one that
        # was switched off is put back.
        foreach ($name in 'TabletInputService', 'TextInputManagementService') {
            $s = Get-Service -Name $name -ErrorAction SilentlyContinue
            if (-not $s) { continue }
            if ($s.StartType -eq 'Disabled') {
                try { Set-Service -Name $name -StartupType Manual -ErrorAction Stop }
                catch { Note "Windows' $($s.DisplayName) is switched off and can't be switched on from here: Wave's touch keyboard still works." }
            }
        }
    }
    if ($f.Wlan) {
        Step 'Wi-Fi service starts with Windows (Wave''s WI-FI uses it)' {
            Set-Service -Name WlanSvc -StartupType Automatic
            if ((Get-Service WlanSvc).Status -ne 'Running') { Start-Service WlanSvc }
        }
        Step "location allowed, so Windows lists the Wi-Fi networks around to Wave (nothing is tracked)" {
            Set-Value "HKLM:\$LocationConsent" 'Value' 'Allow' 'String'
            Set-Value "HKLM:\$LocationConsent\NonPackaged" 'Value' 'Allow' 'String'
            Remove-Value 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors' 'DisableLocation'
            Remove-Value 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\AppPrivacy' 'LetAppsAccessLocation'
            foreach ($name in 'DisableLocationScripting', 'DisableWindowsLocationProvider') {
                Remove-Value 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors' $name
            }
            Remove-LocationPolicies "$env:windir\System32\GroupPolicy\Machine\Registry.pol"
            Remove-LocationPolicies "$env:windir\System32\GroupPolicyUsers\$($f.Sid)\User\Registry.pol"
            if ((Get-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\current\device\System' 'AllowLocation') -eq 0) {
                Remove-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\current\device\System' 'AllowLocation'
            }
            # a device manager's copy of the same settings: back to "the user decides"
            if ((Get-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\System\AllowLocation' 'value') -eq 0) {
                Set-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\System\AllowLocation' 'value' 1 'DWord'
            }
            if ((Get-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\Privacy\LetAppsAccessLocation' 'value') -eq 2) {
                Set-Value 'HKLM:\SOFTWARE\Microsoft\PolicyManager\default\Privacy\LetAppsAccessLocation' 'value' 0 'DWord'
            }
            try { Set-Value $LocationSensor 'SensorPermissionState' 1 'DWord' } catch { Note "Windows kept the location sensor's switch as it was." }
            try { Set-Value 'HKLM:\SYSTEM\CurrentControlSet\Services\lfsvc\Service\Configuration' 'Status' 1 'DWord' } catch { Note "Windows kept the location service's own switch as it was." }
            $lfsvc = Get-Service -Name lfsvc -ErrorAction SilentlyContinue
            if ($lfsvc -and $lfsvc.StartType -eq 'Disabled') { Set-Service -Name lfsvc -StartupType Manual }
            With-UserHive $f.Sid $f.Profile {
                param($hive)
                Remove-Value "$hive\SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors" 'DisableLocation'
                Remove-Value "$hive\SOFTWARE\Policies\Microsoft\Windows\AppPrivacy" 'LetAppsAccessLocation'
                Set-Value "$hive\$LocationConsent" 'Value' 'Allow' 'String'
                Set-Value "$hive\$LocationConsent\NonPackaged" 'Value' 'Allow' 'String'
            }
        }
    }
}

# The rest after a restart, as SYSTEM, then one last restart into Wave.
function Set-Finish([string]$target) {
    $flags = @()
    if ($KeepWindowsKeys) { $flags += '-KeepWindowsKeys' }
    if ($KeepBootScreen) { $flags += '-KeepBootScreen' }
    if ($NoFastStartup) { $flags += '-NoFastStartup' }
    if ($NoAutoSignIn) { $flags += '-NoAutoSignIn' }
    $copy = Join-Path $Work 'Make-DjayWaveBox.ps1'
    Must 'finishing by itself at the next start' {
        New-Item -ItemType Directory -Force -Path $Work | Out-Null
        if ($PSCommandPath -and (Test-Path $PSCommandPath)) {
            if ((Resolve-Path $PSCommandPath).Path -ne $copy) { Copy-Item $PSCommandPath $copy -Force }
        } else {
            Invoke-WebRequest -Uri $ScriptUrl -OutFile $copy -UseBasicParsing -Headers @{ 'User-Agent' = 'djay-wave-box' }
        }
        $arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$copy`" -AtBoot -Yes -User `"$User`" -WaveExe `"$target`" $($flags -join ' ')"
        $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $arguments
        $trigger = New-ScheduledTaskTrigger -AtStartup
        $principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
        Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Principal $principal -Force | Out-Null
    }
}

function Undo-Box($f) {
    Head "Undo: $User gets Windows' normal desktop again"
    if ($f.Sid -and (Embedded-Ready 'WESL_UserSetting')) {
        Step "Shell Launcher: Windows' desktop for $User" {
            try { Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName RemoveCustomShell -Arguments @{ Sid = $f.Sid } -ErrorAction Stop | Out-Null } catch { }
            $left = @(Get-CimInstance -Namespace $Embedded -ClassName WESL_UserSetting -ErrorAction SilentlyContinue | Where-Object { $_.Sid })
            if ($left.Count -eq 0) { Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetEnabled -Arguments @{ Enabled = $false } | Out-Null }
        }
    }
    if ($f.Profile) {
        Step "no djay Wave at $User's sign-in, notifications back" {
            With-UserHive $f.Sid $f.Profile {
                param($hive)
                Remove-Value "$hive\Software\Microsoft\Windows\CurrentVersion\Run" 'djay Wave'
                Remove-Value "$hive\Software\Microsoft\Windows\CurrentVersion\PushNotifications" 'ToastEnabled'
                Remove-Value "$hive\Software\Policies\Microsoft\Windows\CurrentVersion\PushNotifications" 'NoToastApplicationNotification'
                Remove-Value "$hive\Software\Policies\Microsoft\Windows\Explorer" 'DisableNotificationCenter'
            }
        }
    }
    if (Embedded-Ready 'WEKF_PredefinedKey') {
        Step 'the Windows key works again' {
            Get-CimInstance -Namespace $Embedded -ClassName WEKF_PredefinedKey |
                Where-Object { ($_.Id -match '^(Win|Windows|LWin|RWin)' -or $_.Id -eq 'Ctrl+Esc') -and $_.Enabled } |
                ForEach-Object { Set-CimInstance -InputObject $_ -Property @{ Enabled = $false } }
        }
    }
    Step "Windows' logo at boot again" {
        & bcdedit.exe /set '{globalsettings}' bootuxdisabled off | Out-Null
        Native { & bcdedit.exe /deletevalue '{current}' quietboot } | Out-Null
    }
    Step 'the sign-in animation again' {
        Remove-Value $LogonKey 'HideFirstLogonAnimation'
        Remove-Value $LogonKey 'HideAutoLogonUI'
        Remove-Value $Winlogon 'EnableFirstLogonAnimation'
    }
    Step 'automatic sign-in off' {
        Set-ItemProperty -Path $Winlogon -Name AutoAdminLogon -Value '0'
        Remove-Value $Winlogon 'DefaultPassword'
        [DjayWaveLsa]::Store('DefaultPassword', $null) | Out-Null
    }
    Step 'a password on waking again' {
        Remove-Item $WakeKey -ErrorAction SilentlyContinue
        & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_NONE CONSOLELOCK 1 | Out-Null
        & powercfg.exe /setdcvalueindex SCHEME_CURRENT SUB_NONE CONSOLELOCK 1 | Out-Null
        & powercfg.exe /setactive SCHEME_CURRENT | Out-Null
    }
    Step "Windows Update as Windows' default" { foreach ($name in 'NoAutoUpdate', 'AUOptions', 'NoAutoRebootWithLoggedOnUsers') { Remove-Value $UpdateKey $name } }
    Step 'the startup task removed' { Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue }
    Step 'the box''s record removed' { Remove-Item $StateKey -Recurse -Force -ErrorAction SilentlyContinue }
}

# djay Pro from the Microsoft Store with winget (as a GitHub Windows machine does in this project's probe). Installed
# for this account; Wave's set-up guide adds it to the DJ account on its first start.
function Install-Djay {
    $winget = Get-Command winget.exe -ErrorAction SilentlyContinue
    if (-not $winget) { Say '  winget isn''t here (App Installer from the Microsoft Store has it)'; return $false }
    Say '  installing djay Pro from the Microsoft Store (a few minutes)'
    Native { & $winget.Source install --id $DjayStoreId --source msstore --accept-package-agreements --accept-source-agreements --silent } |
        Where-Object { $_ -match '\w{3}' -and $_ -notmatch '\d+%|^\s*[-\\|/]\s*$' } | ForEach-Object { Say "    $_" }
    $djay = Get-AppxPackage -AllUsers -Name '59BEBC1A.djay' -ErrorAction SilentlyContinue
    if ($djay) { Say "  djay Pro $(@($djay)[0].Version) installed"; return $true }
    return $false
}

function Ask-Password {
    if ($null -ne $Password) { return Plain $Password }
    if ($AtBoot) { return $null }
    for ($i = 0; $i -lt 3; $i++) {
        $a = Plain (Read-Host "Password for $User (it signs in with this; it can't be empty)" -AsSecureString)
        if (-not $a) { Say 'It can''t be empty.'; continue }
        $b = Plain (Read-Host 'The same password again' -AsSecureString)
        if ($a -ceq $b) { return $a }
        Say 'Those weren''t the same. Again.'
    }
    throw 'No password given.'
}

# ---- the run ------------------------------------------------------------------------------------------------------
function Main {
    if ($env:OS -ne 'Windows_NT') { throw 'This is for Windows.' }
    if (-not (Is-Admin)) { throw 'Run it in an administrator PowerShell (right-click Start > Terminal (Admin)).' }
    if (-not [Environment]::Is64BitOperatingSystem) { throw 'djay Wave needs 64-bit Windows.' }
    New-Item -ItemType Directory -Force -Path $Work | Out-Null
    try { Start-Transcript -Path (Join-Path $Work 'box.log') -Append | Out-Null } catch { }

    Say ''
    Say 'djay Wave box' -ForegroundColor White
    if ($DryRun) { Say '(dry run: nothing is changed)' }
    $f = Get-Facts
    if (-not $AtBoot) { Show-Facts $f }
    if ($Check) { Say ''; Say 'Only checked: nothing was changed.'; return 0 }

    $me = [Security.Principal.WindowsIdentity]::GetCurrent()
    if ($f.Sid -and $me.User.Value -eq $f.Sid) { throw "You're signed in as $User. Sign in as another administrator and run this from there." }

    if ($Undo) {
        if (-not $f.Account) { throw "There is no account named '$User'." }
        if (-not $Yes -and -not $DryRun) {
            Say ''
            if ((Read-Host "Give $User Windows' normal desktop back and undo the box settings? Type YES") -ne 'YES') { Say 'Nothing changed.'; return 1 }
        }
        Undo-Box $f
        Say ''
        if ($DryRun) { Say 'Dry run: nothing was changed.' }
        else { Say "Done. Restart: Windows asks who signs in, and $User gets Windows' desktop. djay, djay Wave and the accounts stay." -ForegroundColor Green }
        return 0
    }

    if ($AtBoot) {
        # After a restart: the parts that waited for Windows' features, then into Wave.
        $boots = [int](Get-Value $StateKey 'Boots')
        Set-Start $f $WaveExe
        Set-Lockdown $f
        if ($script:RestartNeeded -and $boots -lt 3) {
            Set-Value $StateKey 'Boots' ($boots + 1)
            Say 'Restarting again to finish turning Windows'' features on.'
        } else {
            Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
            Remove-Value $StateKey 'Boots'
            Set-Value $StateKey 'Finished' (Get-Date -Format s) 'String'
            Say 'Box finished: restarting into djay Wave.'
        }
        Restart-Computer -Force
        return 0
    }

    if (-not $f.Enterprise) {
        Say ''
        Say "Note: this is Windows $($f.Edition). It works, as a simpler box: Wave starts over the desktop at sign-in." -ForegroundColor Yellow
        Say 'For the full box (no taskbar, no Windows key, Wave restarted after a crash) use Windows 11 IoT Enterprise.' -ForegroundColor Yellow
    }
    if ($f.Pending -and $f.Enterprise -and -not $f.ShellLauncher) {
        Say ''
        Say 'Windows Update is waiting for a restart. Windows can''t turn its features on until then:' -ForegroundColor Yellow
        Say 'restart, then run this again.' -ForegroundColor Yellow
        if (-not $DryRun) { return 1 }
    }
    if (-not $Yes -and -not $DryRun) {
        Say ''
        Say "This makes this computer a djay Wave box: it signs in to '$User' by itself and starts djay Wave."
        Say 'It clears earlier attempts (listed above in yellow). Rekordbox, Rekordbox Wave, djay and your music stay.'
        if ($f.Djay -ne 'unknown' -and -not $f.Djay) { Say 'djay Pro isn''t installed: it is installed from the Microsoft Store first.' }
        if ((Read-Host 'Go ahead? Type YES') -ne 'YES') { Say 'Nothing changed.'; return 1 }
    }
    $secret = if ($DryRun) { 'dry-run' } else { Ask-Password }
    if ($f.Djay -ne 'unknown' -and -not $f.Djay -and -not $DryRun) {
        Head 'djay Pro'
        if (Install-Djay) { $f = Get-Facts }
        else {
            Say 'djay Pro isn''t installed. The Microsoft Store opens on it: install it (any account), then run this again.' -ForegroundColor Yellow
            Start-Process "ms-windows-store://pdp/?PFN=$DjayFamily" -ErrorAction SilentlyContinue
            return 1
        }
    }

    Clear-Leftovers $f
    Set-Account $f $secret
    $f = Get-Facts   # the account and its folder are there now
    $target = Set-Wave $f
    Set-Start $f $target
    Set-AutoSignIn $secret
    Set-Lockdown $f
    Set-Comfort $f
    if ($script:RestartNeeded -and -not $DryRun) { Set-Finish $target }
    if (-not $DryRun) { Set-Value $StateKey 'Made' (Get-Date -Format s) 'String'; Set-Value $StateKey 'User' $User 'String' }

    Say ''
    if ($script:Problems.Count) {
        Say 'Some parts did not work:' -ForegroundColor Yellow
        foreach ($p in $script:Problems) { Say "  - $p" -ForegroundColor Yellow }
        Say 'Put them right and run this again (it only changes what still needs it).' -ForegroundColor Yellow
    }
    foreach ($n in $script:Notes) { Say "Note: $n" }
    if ($DryRun) { Say 'Dry run: nothing was changed.'; return 0 }
    if ($script:RestartNeeded) {
        Say 'Done. Restart now: Windows finishes turning its features on (it may restart once or twice by itself),' -ForegroundColor Green
        Say "then signs in to $User and starts djay Wave." -ForegroundColor Green
    } else {
        Say "Done. Restart: the computer signs in to $User and starts djay Wave." -ForegroundColor Green
    }
    Say "The first time, Wave's set-up guide adds djay to $User and walks through djay's sign-ins."
    Say "To leave the box: Wave's X > QUIT TO DESKTOP, or Ctrl+Alt+Del > Switch user to an administrator."
    Say "To undo: run this again with -Undo. Log: $(Join-Path $Work 'box.log')"
    if (-not $Yes) {
        if ((Read-Host 'Restart now? Type YES') -eq 'YES') { Restart-Computer -Force }
    }
    return [int]($script:Problems.Count -gt 0)
}

$code = 1
try { $code = [int](@(Main)[-1]) }
catch {
    Write-Host ''
    Write-Host "STOPPED: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host "Nothing after this point was changed. Log: $(Join-Path $Work 'box.log')" -ForegroundColor Red
    $code = 1
}
finally { try { Stop-Transcript | Out-Null } catch { } }
# Run as a file: its exit code. Pasted through "irm | iex": exiting would close the PowerShell window.
if ($PSCommandPath) { exit $code }
