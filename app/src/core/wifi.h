// Wi-Fi from inside Wave: a djay Wave box has no taskbar, so Wave lists the networks around it and joins one. What
// can be decided without Windows lives here (what a network's security means, what its password must look like, the
// profile Windows is handed, the order the list is shown in); host/wifi talks to Windows' Native Wifi.
#pragma once

#include <QByteArray>
#include <QString>

#include <memory>
#include <mutex>
#include <vector>

namespace wave::wifi {

enum class Security { Open, Wep, WpaPersonal, Wpa2Personal, Wpa3Personal, Enterprise, Other };

struct Network {
    QString ssid;
    int signal = 0;                  // 0-100, as Windows reports it
    Security security = Security::Open;
    bool aes = true;                 // AES (CCMP) rather than TKIP, for a WPA network's profile
    bool connected = false;
    bool saved = false;              // Windows has a profile for it: it joins without the password again
    QString profile;                 // that profile's name
};

struct Status {
    bool available = false;          // a Wi-Fi adapter Windows can use
    QString adapter;                 // its name
    QString why;                     // when not available, or what went wrong, in words
    QString connected;               // the network joined now, "" when none (or Windows hid the name without location)
    bool online = false;             // true when the adapter is connected, even if Windows hid the network name
    int signal = 0;
    std::vector<Network> networks;   // the ones around, tidied
    // Windows 11 (24H2 on) lists the networks around only to apps allowed to use location: the list was refused.
    // ``networks`` then holds just the saved ones Windows still names.
    bool needsLocation = false;
    bool locationLocked = false;     // switched off for the whole computer (or by a policy): only an administrator can
    QString locationBlocked;         // what keeps it off, in words ("a policy switches location off; ...")
};

int bars(int signal);                               // 0-4, as the icon shows them
QString securityName(Security security);            // "WPA2", "Open"...
bool needsPassword(const Network &network);         // joining it the first time needs one
bool joinable(const Network &network);              // Wave can join it (not one with a user name, 802.1X)
QString passwordProblem(Security security, const QString &password);   // "" when Windows will take it
// Windows' Native Wifi security values (DOT11_AUTH_ALGORITHM, DOT11_CIPHER_ALGORITHM) as Wave's.
Security fromWindows(int authAlgorithm, int cipherAlgorithm, bool securityEnabled);
bool aesFromWindows(int cipherAlgorithm);
QString xmlEscape(const QString &text);
// The WLAN profile Windows is given to join ``network`` (named after it, joining by itself next time).
QString profileXml(const Network &network, const QString &password);
// One row per network (Windows lists a network once per profile, and once more without), no hidden ones; the one
// joined first, then the strongest.
std::vector<Network> tidy(std::vector<Network> networks);

// Who does the work: Windows (host/wifi), or a pretend one for the demo and the tests. Called off the GUI thread.
class Backend {
public:
    virtual ~Backend() = default;
    virtual Status status(bool scan) = 0;            // scan: look again first (takes a few seconds)
    virtual QString join(const Network &network, const QString &password) = 0;   // "" when joined, else why not
    virtual QString leave() = 0;
    virtual QString forget(const Network &network) = 0;
    // Location allowed for Wave as far as this account can allow it (no administrator); "" or why not.
    virtual QString allowLocation() { return {}; }
    // Location switched back on for the whole computer: every policy or switch that turned it off is cleared, after
    // Windows asks for an administrator (the DJ account is a standard one). Then allowLocation. "" or why not.
    virtual QString fixLocation() { return allowLocation(); }
};

// Three networks, one joined; a password starting "wrong" fails like a wrong password.
class DemoBackend : public Backend {
public:
    DemoBackend();
    Status status(bool scan) override;
    QString join(const Network &network, const QString &password) override;
    QString leave() override;
    QString forget(const Network &network) override;
    QString allowLocation() override;
    bool locationOff = false;        // as Windows 11 is with location off: no list until allowed

private:
    std::mutex lock_;
    std::vector<Network> networks_;
};

}  // namespace wave::wifi
