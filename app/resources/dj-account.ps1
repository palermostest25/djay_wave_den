<#
.SYNOPSIS
    Puts djay Wave on the DJ account that Rekordbox Wave's IoT installer made, or gives the account back to Rekordbox Wave.

.DESCRIPTION
    Run as administrator (djay Wave does: "djay Wave.exe" --dj-account). It travels inside djay Wave's exe.
      Setup   copies djay Wave into the account, and makes it what the account starts with (Shell Launcher), with
              Windows' desktop started behind it. Rekordbox Wave stays installed.
      Back    makes the account start what it started before (Rekordbox Wave). djay Wave stays installed.
      Status  only says how things are.
    Nothing else of Rekordbox Wave's appliance is changed, except that the sign-in screen is no longer hidden while
    djay Wave is the account's app, so that signing out always shows it (Back puts that as it was).
#>
param(
    [ValidateSet('Setup', 'Back', 'Status')][string]$Action = 'Status',
    [string]$User = 'DJ',
    [string]$WaveExe,
    [string]$StateKey = 'HKLM:\SOFTWARE\DjayWave\DjAccount',
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }
$Embedded = 'root\standardcimv2\embedded'
$LogonKey = 'HKLM:\SOFTWARE\Microsoft\Windows Embedded\EmbeddedLogon'

if (-not (Test-Path function:Test-Admin)) {
    function Test-Admin {
        return ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    }
}
function Say([string]$text) { Write-Host $text }
function Step([string]$what, [scriptblock]$do) {
    if ($DryRun) { Say "  would: $what"; return }
    Say "  $what"
    & $do
}
# Shell Launcher's answer: $null when this Windows has none, '' when the account has no shell of its own.
function Get-Shell([string]$sid) {
    if (-not (Get-CimClass -Namespace $Embedded -ClassName WESL_UserSetting -ErrorAction SilentlyContinue)) { return $null }
    try {
        $r = Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName GetCustomShell -Arguments @{ Sid = $sid } -ErrorAction Stop
        return [string]$r.Shell
    } catch { return '' }
}
function Set-Shell([string]$sid, [string]$shell) {
    Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetDefaultShell -Arguments @{ Shell = 'explorer.exe'; DefaultAction = [int]0 } | Out-Null
    try { Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName RemoveCustomShell -Arguments @{ Sid = $sid } -ErrorAction Stop | Out-Null } catch { }
    if ($shell) {
        # Exit code 0 (stepping aside for another copy, or replaced by an update): nothing. A crash: started again.
        Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetCustomShell -Arguments @{
            Sid = $sid; Shell = $shell; CustomReturnCodes = [int[]]@(0); CustomReturnCodesAction = [int[]]@(3); DefaultAction = [int]0 } | Out-Null
    }
    Invoke-CimMethod -Namespace $Embedded -ClassName WESL_UserSetting -MethodName SetEnabled -Arguments @{ Enabled = $true } | Out-Null
}
function Describe([object]$shell) {
    if ($null -eq $shell) { return "can't tell (Shell Launcher isn't on)" }
    if ($shell -eq '') { return "Windows' desktop" }
    if ($shell -like '*djay Wave.exe*') { return 'djay Wave' }
    if ($shell -like '*Rekordbox Wave.exe*') { return 'Rekordbox Wave' }
    return $shell
}
function Get-State([string]$name) {
    $item = Get-ItemProperty -Path $StateKey -Name $name -ErrorAction SilentlyContinue
    if ($item) { return $item.$name }
    return $null
}
function Set-State([string]$name, $value, [string]$type) {
    if (-not (Test-Path $StateKey)) { New-Item -Path $StateKey -Force | Out-Null }
    New-ItemProperty -Path $StateKey -Name $name -Value $value -PropertyType $type -Force | Out-Null
}
function New-Shortcut([string]$link, [string]$exe) {
    New-Item -ItemType Directory -Force -Path (Split-Path $link) | Out-Null
    $s = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
    $s.TargetPath = $exe
    $s.Arguments = '--appliance --desktop'
    $s.WorkingDirectory = Split-Path $exe
    $s.Description = 'djay Wave: the deck screen for djay Pro'
    $s.Save()
}

try {
    if (-not $DryRun -and -not (Test-Admin)) { throw 'This needs administrator rights.' }

    $edition = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').EditionID
    $account = Get-LocalUser -Name $User -ErrorAction SilentlyContinue
    if (-not $account) { throw "There is no account named '$User' on this PC. Type the name Rekordbox Wave's installer used (usually DJ)." }
    $sid = $account.SID.Value
    $profileItem = Get-CimInstance Win32_UserProfile | Where-Object { $_.SID -eq $sid }
    if (-not $profileItem) { throw "'$User' has never signed in on this PC. Sign in to it once, then run this again." }
    $profilePath = $profileItem.LocalPath
    $target = Join-Path $profilePath 'AppData\Local\Programs\djay Wave\djay Wave.exe'
    $rekordboxWave = Join-Path $profilePath 'AppData\Local\Programs\Rekordbox Wave\Rekordbox Wave.exe'
    $shell = Get-Shell $sid
    $djay = $null
    try { $djay = Get-AppxPackage -AllUsers -Name '59BEBC1A.djay' | Select-Object -First 1 } catch { $djay = 'unknown' }

    Say "Account:             $User ($profilePath)"
    Say "Windows:             $edition"
    Say "Starts at sign-in:   $(Describe $shell)"
    Say "djay Wave there:     $(if (Test-Path $target) { 'yes' } else { 'no' })"
    Say "Rekordbox Wave:      $(if (Test-Path $rekordboxWave) { 'yes' } else { 'no' })"
    Say "djay on this PC:     $(if ($djay -eq 'unknown') { "can't tell" } elseif ($djay) { 'yes, ' + $djay.Version } else { 'NO' })"
    Say ''
    if ($Action -eq 'Status') { exit 0 }

    if ($null -eq $shell) {
        $why = "Shell Launcher isn't on. It needs Windows IoT Enterprise (or Enterprise / Education) with Rekordbox Wave's appliance set up."
        if ($DryRun) { Say "WARNING: $why" } else { throw $why }
    }

    if ($Action -eq 'Setup') {
        if (-not $WaveExe -or -not (Test-Path $WaveExe)) { throw "There is no djay Wave to copy ($WaveExe)." }
        Say "Setting djay Wave up for $User"
        Step "copy djay Wave to $target" {
            New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
            if ((Resolve-Path $WaveExe).Path -ne $target) {
                $old = Join-Path (Split-Path $target) 'djay Wave.old.exe'
                if (Test-Path $old) { Remove-Item $old -Force -ErrorAction SilentlyContinue }
                if (Test-Path $target) { Move-Item $target $old -Force }   # a running exe can be renamed
                Copy-Item $WaveExe $target -Force
                Unblock-File $target                                       # no "downloaded file" warning at sign-in
            }
        }
        Step "add its shortcuts to $User's Start menu and desktop" {
            New-Shortcut (Join-Path $profilePath 'AppData\Roaming\Microsoft\Windows\Start Menu\Programs\djay Wave.lnk') $target
            New-Shortcut (Join-Path $profilePath 'Desktop\djay Wave.lnk') $target
        }
        Step "remember what $User started with" {
            if ($shell -and $shell -notlike '*djay Wave.exe*') { Set-State 'PreviousShell' $shell 'String' }
            if ($null -eq (Get-State 'PreviousHideLogon')) {
                $hide = Get-ItemProperty -Path $LogonKey -Name 'HideAutoLogonUI' -ErrorAction SilentlyContinue
                if ($hide) { Set-State 'PreviousHideLogon' ([int]$hide.HideAutoLogonUI) 'DWord' }
            }
        }
        Step "start djay Wave when $User signs in" { Set-Shell $sid "`"$target`" --appliance --desktop" }
        Step 'keep the sign-in screen visible, so signing out can switch account' {
            if (Test-Path $LogonKey) { Set-ItemProperty -Path $LogonKey -Name 'HideAutoLogonUI' -Value 0 }
        }
        Say ''
        if ($djay -ne 'unknown' -and -not $djay) {
            Say "djay isn't installed on this PC yet: install it from the Microsoft Store (on any account), or from $User's set-up guide."
        } else {
            Say "djay is added to $User's account by djay Wave's set-up guide, the first time it starts there."
        }
        $winlogon = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon' -ErrorAction SilentlyContinue
        if ($winlogon.AutoAdminLogon -ne '1' -or $winlogon.DefaultUserName -ne $User) {
            Say "Note: this PC does not sign in to $User by itself: pick $User at the sign-in screen."
        }
        Say ''
        if ($DryRun) { Say 'Dry run: nothing was changed.' }
        else { Say "Done. Restart the PC: $User starts with djay Wave. 'BACK TO REKORDBOX WAVE' undoes it." }
    }
    else {
        $previous = Get-State 'PreviousShell'
        if (-not $previous -and (Test-Path $rekordboxWave)) { $previous = "`"$rekordboxWave`" --appliance" }
        Say "Giving $User back to $(Describe ([string]$previous))"
        Step "start $(Describe ([string]$previous)) when $User signs in" { Set-Shell $sid ([string]$previous) }
        Step 'put the sign-in screen setting back' {
            $hide = Get-State 'PreviousHideLogon'
            if ($null -ne $hide -and (Test-Path $LogonKey)) { Set-ItemProperty -Path $LogonKey -Name 'HideAutoLogonUI' -Value $hide }
        }
        Say ''
        if ($DryRun) { Say 'Dry run: nothing was changed.' }
        else { Say "Done. Restart the PC (or sign out and in again as $User). djay Wave stays installed there." }
    }
    exit 0
}
catch {
    Say ''
    Say "STOPPED: $($_.Exception.Message)"
    exit 1
}
