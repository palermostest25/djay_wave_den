#include "host/wifi.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QSettings>

#ifdef Q_OS_WIN
#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <shellapi.h>
#include <wlanapi.h>

#include <algorithm>
#include <string>
#endif

Q_LOGGING_CATEGORY(lcWifi, "wave.wifi")

namespace wave::host::wifi {

using wave::wifi::Network;
using wave::wifi::Status;

#ifdef Q_OS_WIN
namespace {

QString errorText(DWORD code) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                   reinterpret_cast<wchar_t *>(&text), 0, nullptr);
    QString s = text ? QString::fromWCharArray(text).trimmed() : QStringLiteral("error %1").arg(code);
    if (text) LocalFree(text);
    return s;
}

QString reasonText(DWORD reason) {
    wchar_t text[512] = {};
    if (WlanReasonCodeToString(reason, 512, text, nullptr) == ERROR_SUCCESS && text[0]) return QString::fromWCharArray(text).trimmed();
    return QStringLiteral("reason %1").arg(reason);
}

QString ssidOf(const DOT11_SSID &s) {
    return QString::fromUtf8(reinterpret_cast<const char *>(s.ucSSID), int(std::min<ULONG>(s.uSSIDLength, DOT11_SSID_MAX_LENGTH)));
}

// What Windows says while Wave waits: a scan finished, a connection made or refused.
struct Waiting {
    HANDLE scanned = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE joined = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::wstring profile;
    volatile LONG ok = 0;
    volatile DWORD reason = 0;
    ~Waiting() { CloseHandle(scanned); CloseHandle(joined); }
};

void WINAPI heard(PWLAN_NOTIFICATION_DATA data, PVOID context) {
    auto *w = static_cast<Waiting *>(context);
    if (!data || !w || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM) return;
    switch (data->NotificationCode) {
    case wlan_notification_acm_scan_complete:
    case wlan_notification_acm_scan_fail: SetEvent(w->scanned); break;
    case wlan_notification_acm_connection_complete:
    case wlan_notification_acm_connection_attempt_fail: {
        auto *c = static_cast<PWLAN_CONNECTION_NOTIFICATION_DATA>(data->pData);
        if (!c || w->profile != c->strProfileName) break;
        w->reason = c->wlanReasonCode;
        w->ok = (data->NotificationCode == wlan_notification_acm_connection_complete && c->wlanReasonCode == WLAN_REASON_CODE_SUCCESS) ? 1 : 0;
        SetEvent(w->joined);
        break;
    }
    default: break;
    }
}

// One open handle and the first Wi-Fi adapter, for the time of one call. What Windows tells it lives here too, and
// outlives the handle: closing the handle waits for a notification still being delivered.
struct Wlan {
    Waiting waiting;
    HANDLE handle = nullptr;
    GUID adapter{};
    QString name, problem;
    WLAN_INTERFACE_STATE state = wlan_interface_state_not_ready;
    Wlan() {
        DWORD version = 0;
        const DWORD r = WlanOpenHandle(2, nullptr, &version, &handle);
        if (r != ERROR_SUCCESS) {
            handle = nullptr;
            problem = r == ERROR_SERVICE_NOT_ACTIVE ? QStringLiteral("Windows' Wi-Fi service (WLAN AutoConfig) isn't running.")
                                                    : QStringLiteral("Windows' Wi-Fi didn't answer: %1").arg(errorText(r));
            return;
        }
        PWLAN_INTERFACE_INFO_LIST list = nullptr;
        if (WlanEnumInterfaces(handle, nullptr, &list) != ERROR_SUCCESS || !list || list->dwNumberOfItems == 0) {
            problem = QStringLiteral("No Wi-Fi on this computer (or it is switched off).");
        } else {
            // The connected one if there are several (a USB stick beside the built-in one), else the first.
            DWORD pick = 0;
            for (DWORD i = 0; i < list->dwNumberOfItems; ++i)
                if (list->InterfaceInfo[i].isState == wlan_interface_state_connected) { pick = i; break; }
            adapter = list->InterfaceInfo[pick].InterfaceGuid;
            name = QString::fromWCharArray(list->InterfaceInfo[pick].strInterfaceDescription);
            state = list->InterfaceInfo[pick].isState;
        }
        if (list) WlanFreeMemory(list);
    }
    ~Wlan() {
        if (handle) WlanCloseHandle(handle, nullptr);
    }
    bool ok() const { return handle && problem.isEmpty(); }
    // The radio switched off (airplane mode, a switch, Windows' Wi-Fi button).
    bool radioOff() {
        DWORD size = 0;
        PWLAN_RADIO_STATE radio = nullptr;
        if (WlanQueryInterface(handle, &adapter, wlan_intf_opcode_radio_state, nullptr, &size, reinterpret_cast<PVOID *>(&radio), nullptr) != ERROR_SUCCESS || !radio)
            return false;
        bool off = radio->dwNumberOfPhys > 0;
        for (DWORD i = 0; i < radio->dwNumberOfPhys; ++i)
            if (radio->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on && radio->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on)
                off = false;
        WlanFreeMemory(radio);
        return off;
    }
    // Listening to Windows (into ``waiting``) until stopListening; false if it can't.
    bool listen() {
        return WlanRegisterNotification(handle, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, heard, &waiting, nullptr, nullptr) == ERROR_SUCCESS;
    }
    void stopListening() { WlanRegisterNotification(handle, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr); }
};

// Windows 11's location switches, which decide whether an app may see the Wi-Fi networks around.
const char *kConsent = "\\Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\location";

// Wave's own entry in Windows' list of desktop apps that asked for location: its path, with # for each \.
QString appConsentKey() {
    QString path = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    path.replace(QLatin1Char('\\'), QLatin1Char('#'));
    return QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\location\\NonPackaged\\") + path;
}

QVariant regValue(const QString &key, const QString &name) {
    const QSettings k(key, QSettings::NativeFormat);
    return k.value(name);
}

// What keeps location off, in words, for the WI-FI page and the log; empty when nothing does. Each one is a switch an
// earlier set-up, a privacy tool or a device manager can leave: Windows' Settings then says "managed by your
// organisation" or "disabled by your administrator".
QStringList locationBlockers() {
    QStringList why;
    const QString hklm = QStringLiteral("HKEY_LOCAL_MACHINE\\");
    auto dword = [](const QString &key, const QString &name) { const QVariant v = regValue(key, name); return v.isValid() ? v.toInt() : -1; };
    const QString policies = hklm + QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\LocationAndSensors");
    if (dword(policies, QStringLiteral("DisableLocation")) == 1) why << QStringLiteral("a policy switches location off");
    if (dword(policies, QStringLiteral("DisableWindowsLocationProvider")) == 1) why << QStringLiteral("a policy switches Windows' location provider off");
    if (dword(policies, QStringLiteral("DisableSensors")) == 1) why << QStringLiteral("a policy switches the sensors off");
    if (dword(hklm + QStringLiteral("SOFTWARE\\Policies\\Microsoft\\Windows\\AppPrivacy"), QStringLiteral("LetAppsAccessLocation")) == 2)
        why << QStringLiteral("a policy denies apps location");
    if (dword(QStringLiteral("HKEY_CURRENT_USER\\SOFTWARE\\Policies\\Microsoft\\Windows\\LocationAndSensors"), QStringLiteral("DisableLocation")) == 1)
        why << QStringLiteral("a policy for this account switches location off");
    if (dword(hklm + QStringLiteral("SOFTWARE\\Microsoft\\PolicyManager\\current\\device\\System"), QStringLiteral("AllowLocation")) == 0)
        why << QStringLiteral("a device manager (work or school) forces location off");
    if (dword(hklm + QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Sensor\\Overrides\\{BFA794E4-F964-4FDB-90F6-51056BFE4B44}"),
              QStringLiteral("SensorPermissionState")) == 0)
        why << QStringLiteral("the location sensor is switched off (a privacy tweak)");
    if (dword(hklm + QStringLiteral("SYSTEM\\CurrentControlSet\\Services\\lfsvc\\Service\\Configuration"), QStringLiteral("Status")) == 0)
        why << QStringLiteral("the location service is turned off");
    if (dword(hklm + QStringLiteral("SYSTEM\\CurrentControlSet\\Services\\lfsvc"), QStringLiteral("Start")) == 4)
        why << QStringLiteral("the location service is disabled");
    if (regValue(hklm + QLatin1String(kConsent + 1), QStringLiteral("Value")).toString() == QLatin1String("Deny"))
        why << QStringLiteral("location services are off for this device");
    if (regValue(hklm + QLatin1String(kConsent + 1), QStringLiteral("NonPackaged/Value")).toString() == QLatin1String("Deny"))
        why << QStringLiteral("desktop apps are denied location for this device");
    return why;
}
bool locationLocked() { return !locationBlockers().isEmpty(); }

// The joined network, asked of the adapter itself ("" when none, or when Windows won't say).
QString joinedNow(HANDLE handle, const GUID &adapter, int *signal) {
    DWORD size = 0;
    PWLAN_CONNECTION_ATTRIBUTES c = nullptr;
    if (WlanQueryInterface(handle, &adapter, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<PVOID *>(&c), nullptr) != ERROR_SUCCESS || !c)
        return {};
    QString ssid;
    if (c->isState == wlan_interface_state_connected) {
        ssid = ssidOf(c->wlanAssociationAttributes.dot11Ssid);
        *signal = int(c->wlanAssociationAttributes.wlanSignalQuality);
    }
    WlanFreeMemory(c);
    return ssid;
}

// The networks Windows has saved (it names them even without location): each joins without its password.
std::vector<Network> savedNetworks(HANDLE handle, const GUID &adapter) {
    std::vector<Network> out;
    PWLAN_PROFILE_INFO_LIST list = nullptr;
    if (WlanGetProfileList(handle, &adapter, nullptr, &list) != ERROR_SUCCESS || !list) return out;
    for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
        Network n;
        n.profile = QString::fromWCharArray(list->ProfileInfo[i].strProfileName);
        n.ssid = n.profile;
        n.saved = true;
        n.security = wave::wifi::Security::Wpa2Personal;   // not known without the list; a saved one needs no password
        out.push_back(n);
    }
    WlanFreeMemory(list);
    return out;
}

// Everything that can switch location off for the whole computer, cleared as an administrator (PowerShell, elevated):
// the policies (and the local Group Policy file that would put them back), a device manager's copy, the per-account
// policy of the DJ account (@SID@), the machine's own switches and the location service. Exit 0 when done.
const char *kFixLocation = R"PS(
$ErrorActionPreference = 'SilentlyContinue'
$logDir = Join-Path $env:ProgramData 'DjayWave'
if (-not (Test-Path $logDir)) { New-Item -ItemType Directory -Force $logDir | Out-Null }
$log = Join-Path $logDir 'location-fix.log'
Set-Content $log ("location fix " + (Get-Date -Format s) + " as " + [Environment]::UserName)
function Log($t) { Add-Content $log $t }
function S($p, $n, $v, $t) {
    if (-not (Test-Path $p)) { New-Item -Path $p -Force | Out-Null }
    try { New-ItemProperty -Path $p -Name $n -Value $v -PropertyType $t -Force -ErrorAction Stop | Out-Null; Log "set $p $n = $v" }
    catch { Log "could not set $p $n : $($_.Exception.Message)" }
}
$names = 'DisableLocation', 'DisableLocationScripting', 'DisableWindowsLocationProvider', 'DisableSensors', 'LetAppsAccessLocation', 'LetAppsAccessLocation_ForceDenyTheseApps'
foreach ($root in 'HKLM:', 'Registry::HKEY_USERS\@SID@') {
    foreach ($k in 'SOFTWARE\Policies\Microsoft\Windows\LocationAndSensors', 'SOFTWARE\Policies\Microsoft\Windows\AppPrivacy') {
        foreach ($n in $names) {
            if ($null -ne (Get-ItemProperty -Path "$root\$k" -Name $n)) { Remove-ItemProperty -Path "$root\$k" -Name $n; Log "removed $root\$k $n" }
        }
    }
}
# the local Group Policy file: without this, Windows writes the policy back at its next refresh
foreach ($pol in "$env:windir\System32\GroupPolicy\Machine\Registry.pol", "$env:windir\System32\GroupPolicyUsers\@SID@\User\Registry.pol") {
    if (-not (Test-Path $pol)) { continue }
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
    } catch { }
}
# a device manager's copy of the same settings: back to "the user decides"
$m = 'HKLM:\SOFTWARE\Microsoft\PolicyManager'
if ((Get-ItemProperty "$m\default\System\AllowLocation").value -eq 0) { S "$m\default\System\AllowLocation" 'value' 1 'DWord' }
if ((Get-ItemProperty "$m\default\Privacy\LetAppsAccessLocation").value -eq 2) { S "$m\default\Privacy\LetAppsAccessLocation" 'value' 0 'DWord' }
if ((Get-ItemProperty "$m\current\device\System").AllowLocation -eq 0) { Remove-ItemProperty "$m\current\device\System" -Name AllowLocation }
if ((Get-ItemProperty "$m\current\device\Privacy").LetAppsAccessLocation -eq 2) { Remove-ItemProperty "$m\current\device\Privacy" -Name LetAppsAccessLocation }
$c = 'SOFTWARE\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\location'
foreach ($root in 'HKLM:', 'Registry::HKEY_USERS\@SID@') {
    S "$root\$c" 'Value' 'Allow' 'String'
    S "$root\$c\NonPackaged" 'Value' 'Allow' 'String'
}
S "Registry::HKEY_USERS\@SID@\$c\NonPackaged\@APP@" 'Value' 'Allow' 'String'
# the location sensor itself (what privacy tools switch off), and the location service
S 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Sensor\Overrides\{BFA794E4-F964-4FDB-90F6-51056BFE4B44}' 'SensorPermissionState' 1 'DWord'
S 'HKLM:\SYSTEM\CurrentControlSet\Services\lfsvc\Service\Configuration' 'Status' 1 'DWord'
if ((Get-Service lfsvc).StartType -eq 'Disabled') { Set-Service lfsvc -StartupType Manual; Log 'location service: manual' }
Start-Service lfsvc
Log ("location service: " + (Get-Service lfsvc).Status)
exit 0
)PS";

// This account's SID ("S-1-5-21-…"), for its own policies and switches in the administrator's PowerShell.
QString accountSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::string buffer(size, '\0');
    QString sid;
    if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &text)) {
            sid = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

class Windows : public wave::wifi::Backend {
public:
    QString allowLocation() override {
        // What the Settings app's own switches write for this account: location for apps, and for desktop apps.
        QSettings user(QStringLiteral("HKEY_CURRENT_USER") + QLatin1String(kConsent), QSettings::NativeFormat);
        user.setValue(QStringLiteral("Value"), QStringLiteral("Allow"));
        user.setValue(QStringLiteral("NonPackaged/Value"), QStringLiteral("Allow"));
        user.sync();
        // Wave's own entry: Windows 11 asks each desktop app once, and a "No" there outlasts the switches above.
        const std::wstring app = appConsentKey().toStdWString();
        static const wchar_t allow[] = L"Allow";
        RegSetKeyValueW(HKEY_CURRENT_USER, app.c_str(), L"Value", REG_SZ, allow, sizeof allow);
        qCInfo(lcWifi) << "Location allowed for this account:" << (user.status() == QSettings::NoError);
        if (user.status() != QSettings::NoError) return QStringLiteral("Windows didn't let Wave change the location setting.");
        if (locationLocked()) {
            // Works if Wave is running elevated; silently refused for a standard account.
            QSettings machine(QStringLiteral("HKEY_LOCAL_MACHINE") + QLatin1String(kConsent), QSettings::NativeFormat);
            machine.setValue(QStringLiteral("Value"), QStringLiteral("Allow"));
            machine.setValue(QStringLiteral("NonPackaged/Value"), QStringLiteral("Allow"));
            machine.sync();
        }
        if (const QStringList why = locationBlockers(); !why.isEmpty())
            return QStringLiteral("Still off: %1.").arg(why.join(QStringLiteral("; ")));
        return {};
    }

    QString fixLocation() override {
        const QString sid = accountSid();
        QString script = QString::fromLatin1(kFixLocation);
        script.replace(QStringLiteral("@SID@"), sid.isEmpty() ? QStringLiteral(".DEFAULT") : sid);
        QString app = appConsentKey();
        script.replace(QStringLiteral("@APP@"), app.replace(QLatin1Char('\''), QStringLiteral("''")));
        qCInfo(lcWifi) << "Fixing location; blocked by:" << locationBlockers();
        // -EncodedCommand: the script as UTF-16, in Base64, so no quoting can break it.
        const QByteArray utf16(reinterpret_cast<const char *>(script.utf16()), script.size() * 2);
        const std::wstring args = (QStringLiteral("-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -EncodedCommand ") +
                                   QString::fromLatin1(utf16.toBase64())).toStdWString();
        SHELLEXECUTEINFOW run{};
        run.cbSize = sizeof run;
        run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        run.lpVerb = L"runas";   // Windows' administrator prompt
        run.lpFile = L"powershell.exe";
        run.lpParameters = args.c_str();
        run.nShow = SW_HIDE;
        // ShellExecuteEx wants COM on its thread (this is a worker's).
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        const bool started = ShellExecuteExW(&run);
        const DWORD e = started ? 0 : GetLastError();
        if (com) CoUninitialize();
        if (!started) {
            qCWarning(lcWifi) << "Fixing location: the administrator prompt failed" << e;
            if (e == ERROR_CANCELLED)
                return QStringLiteral("Not fixed: Windows needs an administrator's password (the account you set the box up with).");
            return QStringLiteral("Windows didn't start the fix (error %1).").arg(e);
        }
        DWORD code = 1;
        if (run.hProcess) {
            WaitForSingleObject(run.hProcess, 120000);
            GetExitCodeProcess(run.hProcess, &code);
            CloseHandle(run.hProcess);
        }
        // what the administrator's PowerShell did, into Wave's log
        QFile log(QDir(QString::fromLocal8Bit(qgetenv("ProgramData"))).filePath(QStringLiteral("DjayWave/location-fix.log")));
        if (log.open(QIODevice::ReadOnly)) qCInfo(lcWifi).noquote() << "Fixing location, the administrator's side:\n" << log.readAll();
        qCInfo(lcWifi) << "Fixing location: done, exit" << code << "; still blocked by:" << locationBlockers();
        return allowLocation();
    }

    Status status(bool scan) override {
        Status s;
        Wlan w;
        if (!w.ok()) { s.why = w.problem; return s; }
        s.available = true;
        s.adapter = w.name;
        if (w.radioOff()) { s.why = QStringLiteral("Wi-Fi is switched off (airplane mode, or the Wi-Fi button in Windows)."); return s; }
        if (scan) {
            const bool listening = w.listen();
            if (WlanScan(w.handle, &w.adapter, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
                WaitForSingleObject(w.waiting.scanned, listening ? 5000 : 3000);   // Windows says when; at most a few seconds
            if (listening) w.stopListening();
        }
        PWLAN_AVAILABLE_NETWORK_LIST list = nullptr;
        const DWORD r = WlanGetAvailableNetworkList(w.handle, &w.adapter, 0, nullptr, &list);
        if (r == ERROR_ACCESS_DENIED) {
            // Windows 11 24H2 on: the networks around (and often the joined SSID too) are location. Keep the saved
            // profiles Windows still names, and remember from WlanEnumInterfaces whether the adapter is connected.
            s.needsLocation = true;
            s.locationBlocked = locationBlockers().join(QStringLiteral("; "));
            s.locationLocked = !s.locationBlocked.isEmpty();
            s.online = (w.state == wlan_interface_state_connected);
            s.why = QStringLiteral("Windows shows the networks around only when Wave may use location.");
            s.networks = savedNetworks(w.handle, w.adapter);
            s.connected = joinedNow(w.handle, w.adapter, &s.signal);
            if (!s.connected.isEmpty()) s.online = true;
            for (Network &n : s.networks)
                if (n.ssid == s.connected) { n.connected = true; n.signal = s.signal; }
            s.networks = wave::wifi::tidy(std::move(s.networks));
            return s;
        }
        if (r != ERROR_SUCCESS || !list) { s.why = QStringLiteral("Windows didn't list the networks: %1").arg(errorText(r)); return s; }
        std::vector<Network> found;
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
            const WLAN_AVAILABLE_NETWORK &a = list->Network[i];
            if (a.dot11BssType != dot11_BSS_type_infrastructure) continue;
            Network n;
            n.ssid = ssidOf(a.dot11Ssid);
            n.signal = int(a.wlanSignalQuality);
            n.security = wave::wifi::fromWindows(int(a.dot11DefaultAuthAlgorithm), int(a.dot11DefaultCipherAlgorithm), a.bSecurityEnabled != FALSE);
            n.aes = wave::wifi::aesFromWindows(int(a.dot11DefaultCipherAlgorithm));
            n.connected = (a.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
            n.saved = (a.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0;
            if (n.saved) n.profile = QString::fromWCharArray(a.strProfileName);
            found.push_back(n);
        }
        WlanFreeMemory(list);
        s.networks = wave::wifi::tidy(std::move(found));
        s.online = (w.state == wlan_interface_state_connected);
        for (const Network &n : s.networks)
            if (n.connected) { s.connected = n.ssid; s.online = true; s.signal = n.signal; }
        return s;
    }

    QString join(const Network &network, const QString &password) override {
        Wlan w;
        if (!w.ok()) return w.problem;
        std::wstring profile = network.profile.toStdWString();
        bool made = false;
        if (profile.empty() || !password.isEmpty()) {
            const QString xml = wave::wifi::profileXml(network, password);
            if (xml.isEmpty()) return QStringLiteral("Wave can't join this kind of network: join it once in Windows' settings.");
            const std::wstring text = xml.toStdWString();
            DWORD reason = 0;
            // For every account (as Windows' own Wi-Fi menu does); a standard account may only be allowed its own.
            DWORD r = WlanSetProfile(w.handle, &w.adapter, 0, text.c_str(), nullptr, TRUE, nullptr, &reason);
            if (r == ERROR_ACCESS_DENIED) r = WlanSetProfile(w.handle, &w.adapter, WLAN_PROFILE_USER, text.c_str(), nullptr, TRUE, nullptr, &reason);
            if (r != ERROR_SUCCESS)
                return QStringLiteral("Windows didn't take the network's settings: %1").arg(r == ERROR_BAD_PROFILE && reason ? reasonText(reason) : errorText(r));
            profile = network.ssid.toStdWString();
            made = true;
        }
        w.waiting.profile = profile;
        const bool listening = w.listen();
        WLAN_CONNECTION_PARAMETERS p{};
        p.wlanConnectionMode = wlan_connection_mode_profile;
        p.strProfile = profile.c_str();
        p.dot11BssType = dot11_BSS_type_infrastructure;
        DWORD r = WlanConnect(w.handle, &w.adapter, &p, nullptr);
        QString why;
        if (r != ERROR_SUCCESS) why = QStringLiteral("Windows wouldn't join: %1").arg(errorText(r));
        else if (!listening) {
            // Without Windows' word, the connection itself is the answer.
            Sleep(8000);
            if (status(false).connected != network.ssid) why = QStringLiteral("It didn't join in time.");
        } else if (WaitForSingleObject(w.waiting.joined, 30000) != WAIT_OBJECT_0) why = QStringLiteral("It didn't join in time.");
        else if (!w.waiting.ok) why = reasonText(w.waiting.reason);
        if (listening) w.stopListening();
        if (!why.isEmpty() && made) WlanDeleteProfile(w.handle, &w.adapter, profile.c_str(), nullptr);   // a wrong password isn't kept
        qCInfo(lcWifi) << "Join" << network.ssid << (why.isEmpty() ? QStringLiteral("done") : why);
        return why;
    }

    QString leave() override {
        Wlan w;
        if (!w.ok()) return w.problem;
        const DWORD r = WlanDisconnect(w.handle, &w.adapter, nullptr);
        qCInfo(lcWifi) << "Disconnect" << r;
        return r == ERROR_SUCCESS ? QString() : errorText(r);
    }

    QString forget(const Network &network) override {
        Wlan w;
        if (!w.ok()) return w.problem;
        if (network.profile.isEmpty()) return {};
        const std::wstring profile = network.profile.toStdWString();
        const DWORD r = WlanDeleteProfile(w.handle, &w.adapter, profile.c_str(), nullptr);
        qCInfo(lcWifi) << "Forget" << network.ssid << r;
        if (r == ERROR_ACCESS_DENIED) return QStringLiteral("Only an administrator can forget this network (it was saved for every account).");
        return r == ERROR_SUCCESS || r == ERROR_NOT_FOUND ? QString() : errorText(r);
    }
};

}  // namespace

std::shared_ptr<wave::wifi::Backend> system() { return std::make_shared<Windows>(); }
#else
std::shared_ptr<wave::wifi::Backend> system() { return nullptr; }
#endif

}  // namespace wave::host::wifi
