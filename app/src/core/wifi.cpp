#include "core/wifi.h"

#include <algorithm>
#include <map>

namespace wave::wifi {

namespace {
// DOT11_AUTH_ALGORITHM (windot11.h), by number: the newer ones are missing from older Windows SDKs.
enum Auth { kOpen = 1, kSharedKey = 2, kWpa = 3, kWpaPsk = 4, kWpaNone = 5, kRsna = 6, kRsnaPsk = 7, kWpa3 = 8, kWpa3Sae = 9,
            kOwe = 10, kWpa3Ent = 11 };
// DOT11_CIPHER_ALGORITHM
enum Cipher { kNone = 0, kWep40 = 1, kTkip = 2, kCcmp = 4, kWep104 = 5, kWep = 0x101 };

bool hex(const QString &s) {
    return std::all_of(s.begin(), s.end(), [](QChar c) { return c.isDigit() || (c.toLower() >= 'a' && c.toLower() <= 'f'); });
}
}  // namespace

int bars(int signal) {
    if (signal <= 0) return 0;
    if (signal < 30) return 1;
    if (signal < 55) return 2;
    if (signal < 80) return 3;
    return 4;
}

QString securityName(Security s) {
    switch (s) {
    case Security::Open: return QStringLiteral("Open");
    case Security::Wep: return QStringLiteral("WEP");
    case Security::WpaPersonal: return QStringLiteral("WPA");
    case Security::Wpa2Personal: return QStringLiteral("WPA2");
    case Security::Wpa3Personal: return QStringLiteral("WPA3");
    case Security::Enterprise: return QStringLiteral("User name and password");
    case Security::Other: return QStringLiteral("Other");
    }
    return {};
}

bool needsPassword(const Network &n) {
    return !n.saved && (n.security == Security::Wep || n.security == Security::WpaPersonal || n.security == Security::Wpa2Personal ||
                        n.security == Security::Wpa3Personal);
}

bool joinable(const Network &n) {
    // A saved profile Windows made itself (an 802.1X sign-in done in Windows' own settings) still joins.
    return n.saved || (n.security != Security::Enterprise && n.security != Security::Other);
}

QString passwordProblem(Security s, const QString &p) {
    switch (s) {
    case Security::Open: return {};
    case Security::Wep:
        if (((p.size() == 10 || p.size() == 26) && hex(p)) || p.size() == 5 || p.size() == 13) return {};
        return QStringLiteral("A WEP key is 5 or 13 characters (or 10 or 26 hex digits).");
    case Security::WpaPersonal:
    case Security::Wpa2Personal:
    case Security::Wpa3Personal:
        if (p.size() == 64 && hex(p)) return {};
        if (p.size() < 8) return QStringLiteral("The password is at least 8 characters.");
        if (p.size() > 63) return QStringLiteral("The password is at most 63 characters.");
        return {};
    default: return QStringLiteral("Wave can't join this network: join it once in Windows' settings.");
    }
}

Security fromWindows(int auth, int cipher, bool securityEnabled) {
    switch (auth) {
    case kOpen: return securityEnabled || cipher == kWep40 || cipher == kWep104 || cipher == kWep ? Security::Wep : Security::Open;
    case kSharedKey: return Security::Wep;
    case kWpaPsk: return Security::WpaPersonal;
    case kRsnaPsk: return Security::Wpa2Personal;
    case kWpa3Sae: return Security::Wpa3Personal;
    case kWpa: case kRsna: case kWpa3: case kWpa3Ent: return Security::Enterprise;
    case kOwe: case kWpaNone: default: return Security::Other;
    }
}

bool aesFromWindows(int cipher) { return cipher != kTkip; }

QString xmlEscape(const QString &t) { return t.toHtmlEscaped().replace(QLatin1Char('\''), QStringLiteral("&apos;")); }

QString profileXml(const Network &n, const QString &password) {
    QString auth, encryption, keyType;
    switch (n.security) {
    case Security::Open: auth = "open"; encryption = "none"; break;
    case Security::Wep: auth = "open"; encryption = "WEP"; keyType = "networkKey"; break;
    case Security::WpaPersonal: auth = "WPAPSK"; encryption = n.aes ? "AES" : "TKIP"; keyType = "passPhrase"; break;
    case Security::Wpa2Personal: auth = "WPA2PSK"; encryption = n.aes ? "AES" : "TKIP"; keyType = "passPhrase"; break;
    case Security::Wpa3Personal: auth = "WPA3SAE"; encryption = "AES"; keyType = "passPhrase"; break;
    default: return {};
    }
    // 64 hex digits are the key itself, not a pass phrase.
    if (keyType == QLatin1String("passPhrase") && password.size() == 64 && hex(password)) keyType = "networkKey";
    const QByteArray raw = n.ssid.toUtf8();
    QString x = QStringLiteral(
                    "<?xml version=\"1.0\"?>\n"
                    "<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">\n"
                    "  <name>%1</name>\n"
                    "  <SSIDConfig><SSID><hex>%2</hex><name>%1</name></SSID><nonBroadcast>false</nonBroadcast></SSIDConfig>\n"
                    "  <connectionType>ESS</connectionType>\n"
                    "  <connectionMode>auto</connectionMode>\n"
                    "  <MSM><security>\n"
                    "    <authEncryption><authentication>%3</authentication><encryption>%4</encryption><useOneX>false</useOneX></authEncryption>\n")
                    .arg(xmlEscape(n.ssid), QString::fromLatin1(raw.toHex().toUpper()), auth, encryption);
    if (!keyType.isEmpty())
        x += QStringLiteral("    <sharedKey><keyType>%1</keyType><protected>false</protected><keyMaterial>%2</keyMaterial></sharedKey>\n")
                 .arg(keyType, xmlEscape(password));
    x += QStringLiteral("  </security></MSM>\n</WLANProfile>\n");
    return x;
}

std::vector<Network> tidy(std::vector<Network> in) {
    std::vector<Network> out;
    std::map<std::pair<QString, int>, size_t> seen;
    for (Network &n : in) {
        if (n.ssid.trimmed().isEmpty()) continue;   // hidden networks: their name has to be typed, which Wave doesn't offer
        const auto key = std::make_pair(n.ssid, int(n.security));
        const auto it = seen.find(key);
        if (it == seen.end()) { seen[key] = out.size(); out.push_back(std::move(n)); continue; }
        Network &have = out[it->second];
        have.signal = std::max(have.signal, n.signal);
        have.connected = have.connected || n.connected;
        if (n.saved && (!have.saved || n.connected)) { have.saved = true; have.profile = n.profile; }
    }
    std::stable_sort(out.begin(), out.end(), [](const Network &a, const Network &b) {
        if (a.connected != b.connected) return a.connected;
        if (bars(a.signal) != bars(b.signal)) return bars(a.signal) > bars(b.signal);
        if (a.saved != b.saved) return a.saved;
        return a.ssid.compare(b.ssid, Qt::CaseInsensitive) < 0;
    });
    return out;
}

DemoBackend::DemoBackend() {
    networks_ = {{QStringLiteral("Booth"), 92, Security::Wpa2Personal, true, true, true, QStringLiteral("Booth")},
                 {QStringLiteral("Club Guest"), 64, Security::Open, true, false, false, {}},
                 {QStringLiteral("Office 5G"), 41, Security::Wpa3Personal, true, false, false, {}}};
}

Status DemoBackend::status(bool) {
    std::lock_guard<std::mutex> hold(lock_);
    Status s;
    s.available = true;
    s.adapter = QStringLiteral("Wi-Fi");
    s.networks = tidy(networks_);
    if (locationOff) {
        s.needsLocation = true;
        std::vector<Network> saved;
        for (Network n : s.networks)
            if (n.saved) { if (!n.connected) n.signal = 0; saved.push_back(n); }
        s.networks = saved;
    }
    for (const Network &n : s.networks)
        if (n.connected) { s.connected = n.ssid; s.online = true; s.signal = n.signal; }
    return s;
}

QString DemoBackend::join(const Network &network, const QString &password) {
    std::lock_guard<std::mutex> hold(lock_);
    if (password.startsWith(QLatin1String("wrong"))) return QStringLiteral("The password is wrong.");
    for (Network &n : networks_) {
        n.connected = n.ssid == network.ssid;
        if (n.connected) { n.saved = true; n.profile = n.ssid; }
    }
    return {};
}

QString DemoBackend::leave() {
    std::lock_guard<std::mutex> hold(lock_);
    for (Network &n : networks_) n.connected = false;
    return {};
}

QString DemoBackend::forget(const Network &network) {
    std::lock_guard<std::mutex> hold(lock_);
    for (Network &n : networks_)
        if (n.ssid == network.ssid) { n.saved = false; n.connected = false; n.profile.clear(); }
    return {};
}

QString DemoBackend::allowLocation() {
    std::lock_guard<std::mutex> hold(lock_);
    locationOff = false;
    return {};
}

}  // namespace wave::wifi
