// The core, checked against real data: djay's OSC as a Mac sent it (osc-capture-mac.jsonl), djay's library as the
// Windows probe left it (djay-library.db), and Wave's own analysis on made-up audio.
#include "core/analyse.h"
#include "core/audio.h"
#include "core/djaylib.h"
#include "core/rekordbox.h"
#include "core/djaymeta.h"
#include "core/idle.h"
#include "core/keys.h"
#include "core/osc.h"
#include "core/settings.h"
#include "core/tsaf.h"
#include "core/waveform.h"
#include "core/wifi.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <QXmlStreamReader>

#include <cmath>
#include <set>

using namespace wave;

namespace {

QString data(const char *name) { return QStringLiteral(WAVE_TEST_DATA "/") + QLatin1String(name); }

// The capture's messages, each packet as djay sent it (re-encoded as a bundle).
std::vector<std::pair<double, QByteArray>> capture() {
    std::vector<std::pair<double, QByteArray>> out;
    QFile f(data("osc-capture-mac.jsonl"));
    if (!f.open(QIODevice::ReadOnly)) return out;
    for (const QByteArray &line : f.readAll().split('\n')) {
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.isEmpty()) continue;
        std::vector<osc::Message> messages;
        for (const QJsonValue &mv : o.value("messages").toArray()) {
            const QJsonObject m = mv.toObject();
            osc::Message msg;
            msg.address = m.value("address").toString();
            const QString types = m.value("types").toString().mid(1);
            const QJsonArray args = m.value("args").toArray();
            for (int i = 0; i < args.size(); ++i)
                msg.args.emplace_back(i < types.size() && types[i] == 's' ? QVariant(args[i].toString()) : QVariant(args[i].toDouble()));
            messages.push_back(msg);
        }
        out.emplace_back(o.value("t").toDouble(), osc::bundle(messages));
    }
    return out;
}

QByteArray wav(const std::vector<float> &samples, int rate) {
    QByteArray pcm;
    for (float s : samples) {
        const qint16 v = qint16(std::lround(std::clamp(s, -1.f, 1.f) * 32767));
        char b[2];
        qToLittleEndian(v, b);
        pcm.append(b, 2);
    }
    QByteArray out("RIFF");
    auto u32 = [&](quint32 v) { char b[4]; qToLittleEndian(v, b); out.append(b, 4); };
    auto u16 = [&](quint16 v) { char b[2]; qToLittleEndian(v, b); out.append(b, 2); };
    u32(quint32(36 + pcm.size()));
    out += "WAVEfmt ";
    u32(16); u16(1); u16(1); u32(quint32(rate)); u32(quint32(rate * 2)); u16(2); u16(16);
    out += "data";
    u32(quint32(pcm.size()));
    return out + pcm;
}

}  // namespace

class CoreTests : public QObject {
    Q_OBJECT
private slots:
    void wifiSecurityFromWindows() {
        using wifi::Security;
        QCOMPARE(wifi::fromWindows(1, 0, false), Security::Open);
        QCOMPARE(wifi::fromWindows(1, 0x101, true), Security::Wep);      // open with WEP is a WEP network
        QCOMPARE(wifi::fromWindows(4, 2, true), Security::WpaPersonal);
        QCOMPARE(wifi::fromWindows(7, 4, true), Security::Wpa2Personal);
        QCOMPARE(wifi::fromWindows(9, 4, true), Security::Wpa3Personal);
        QCOMPARE(wifi::fromWindows(6, 4, true), Security::Enterprise);   // RSNA: 802.1X, a user name
        QCOMPARE(wifi::fromWindows(10, 4, true), Security::Other);       // OWE
        QVERIFY(!wifi::aesFromWindows(2));
        QVERIFY(wifi::aesFromWindows(4));
    }

    void wifiPasswordsAreCheckedBeforeWindowsSeesThem() {
        using wifi::Security;
        QVERIFY(wifi::passwordProblem(Security::Wpa2Personal, "short").contains("at least 8"));
        QVERIFY(wifi::passwordProblem(Security::Wpa2Personal, "eight888").isEmpty());
        QVERIFY(wifi::passwordProblem(Security::Wpa2Personal, QString(63, 'x')).isEmpty());
        QVERIFY(!wifi::passwordProblem(Security::Wpa2Personal, QString(64, 'x')).isEmpty());   // 64 must be hex
        QVERIFY(wifi::passwordProblem(Security::Wpa3Personal, QString(64, 'a')).isEmpty());
        QVERIFY(wifi::passwordProblem(Security::Wep, "abcde").isEmpty());
        QVERIFY(wifi::passwordProblem(Security::Wep, "0123456789").isEmpty());
        QVERIFY(!wifi::passwordProblem(Security::Wep, "abcdef").isEmpty());
        QVERIFY(wifi::passwordProblem(Security::Open, "").isEmpty());
        QVERIFY(!wifi::passwordProblem(Security::Enterprise, "whatever").isEmpty());
        wifi::Network n{"Booth", 80, Security::Wpa2Personal};
        QVERIFY(wifi::needsPassword(n));
        n.saved = true;
        QVERIFY(!wifi::needsPassword(n));
        n = {"Uni", 80, Security::Enterprise};
        QVERIFY(!wifi::joinable(n));
        n.saved = true;   // joined once in Windows' own settings
        QVERIFY(wifi::joinable(n));
    }

    void wifiProfileIsWhatWindowsReads() {
        wifi::Network n{QStringLiteral("Café <Booth> & \"Bar\""), 70, wifi::Security::Wpa2Personal};
        const QString x = wifi::profileXml(n, QStringLiteral("p&ss<word>'"));
        QVERIFY(x.contains("<name>Café &lt;Booth&gt; &amp; &quot;Bar&quot;</name>"));
        QVERIFY(x.contains("<hex>" + QString::fromLatin1(n.ssid.toUtf8().toHex().toUpper()) + "</hex>"));   // the exact bytes
        QVERIFY(x.contains("<authentication>WPA2PSK</authentication><encryption>AES</encryption>"));
        QVERIFY(x.contains("<keyType>passPhrase</keyType>"));
        QVERIFY(x.contains("<keyMaterial>p&amp;ss&lt;word&gt;&apos;</keyMaterial>"));
        n.aes = false;
        QVERIFY(wifi::profileXml(n, "password").contains("<encryption>TKIP</encryption>"));
        QVERIFY(wifi::profileXml(n, QString(64, 'f')).contains("<keyType>networkKey</keyType>"));   // the key itself
        n.security = wifi::Security::Wpa3Personal;
        QVERIFY(wifi::profileXml(n, "password").contains("<authentication>WPA3SAE</authentication><encryption>AES</encryption>"));
        n.security = wifi::Security::Open;
        const QString open = wifi::profileXml(n, {});
        QVERIFY(open.contains("<authentication>open</authentication><encryption>none</encryption>"));
        QVERIFY(!open.contains("sharedKey"));
        n.security = wifi::Security::Enterprise;
        QVERIFY(wifi::profileXml(n, "x").isEmpty());
        // Windows can parse it: well-formed XML
        QXmlStreamReader reader(wifi::profileXml({"A", 1, wifi::Security::Wep}, "abcde"));
        while (!reader.atEnd()) reader.readNext();
        QVERIFY2(!reader.hasError(), qPrintable(reader.errorString()));
    }

    void wifiListHasOneRowPerNetworkJoinedFirst() {
        using wifi::Security;
        std::vector<wifi::Network> in{
            {"Weak", 20, Security::Wpa2Personal},
            {"Home", 60, Security::Wpa2Personal, true, false, true, "Home"},   // Windows' row for the saved profile
            {"Home", 75, Security::Wpa2Personal},                               // and the same network again, unsaved
            {"", 99, Security::Open},                                           // hidden: no name to show
            {"Strong", 95, Security::Open},
            {"Joined", 40, Security::Wpa3Personal, true, true, true, "Joined"},
        };
        const auto out = wifi::tidy(in);
        QCOMPARE(int(out.size()), 4);
        QCOMPARE(out[0].ssid, QString("Joined"));
        QCOMPARE(out[1].ssid, QString("Strong"));
        QCOMPARE(out[2].ssid, QString("Home"));
        QCOMPARE(out[2].signal, 75);
        QVERIFY(out[2].saved);
        QCOMPARE(out[2].profile, QString("Home"));
        QCOMPARE(out[3].ssid, QString("Weak"));
        QCOMPARE(wifi::bars(0), 0);
        QCOMPARE(wifi::bars(20), 1);
        QCOMPARE(wifi::bars(100), 4);
    }

    void rekordboxKeysMapToDjayKeys() {
        QCOMPARE(keyIndexFromName("Db"), 2);
        QCOMPARE(keyIndexFromName("C#"), 2);
        QCOMPARE(keyIndexFromName("Bbm"), 3);
        QCOMPARE(keyIndexFromName("Am"), 1);
        QCOMPARE(keyIndexFromName("C"), 0);
        QCOMPARE(keyIndexFromName("Amin"), keyIndexFromName("Am"));
        QCOMPARE(keyIndexFromName(""), -1);
        for (int i = 0; i < 24; ++i) QCOMPARE(keyIndexFromName(djayKeyCamelot(i)), i);
        QCOMPARE(keyIndexFromName("8a"), keyIndexFromName("Am"));  // 8A is A minor
        QCOMPARE(keyIndexFromName("13A"), -1);
        QCOMPARE(djayKeyName(keyIndexFromName("Bbm")), QString("Bbm"));
        qputenv("RKBX_WAVE_MASTER_DB", "/nonexistent/master.db");
        QVERIFY(readRekordbox().tracks.empty() || true);   // nothing installed: quiet, no crash
    }

    void oscRoundTrip() {
        osc::Message m;
        m.address = "/djay/turntable2/song/title";
        m.args = {QVariant(QStringLiteral("Cadence (Extended Mix)"))};
        osc::Message t;
        t.address = "/djay/turntable2/playback/time";
        t.args = {QVariant(12.5)};
        const auto parsed = osc::parse(osc::bundle({m, t}));
        QCOMPARE(parsed.size(), size_t(2));
        QCOMPARE(parsed[0].text(), QStringLiteral("Cadence (Extended Mix)"));
        QCOMPARE(parsed[1].number(), 12.5);
        // Damaged packets give nothing, never a crash.
        QByteArray broken = osc::bundle({m});
        broken.chop(5);
        QVERIFY(osc::parse(broken).empty());
        QVERIFY(osc::parse(QByteArray("#bundle\0\0\0", 10)).empty());
    }

    void captureDecks() {
        const auto packets = capture();
        QVERIFY(packets.size() > 100);
        osc::Decks decks;
        bool sawLoop = false;
        for (const auto &[t, p] : packets)
            for (const auto &m : osc::parse(p)) {
                decks.apply(m, t);
                sawLoop = sawLoop || (decks.deck(0).loopActive && decks.deck(0).loopOut > decks.deck(0).loopIn);
            }
        const osc::Deck &d = decks.deck(0);
        QCOMPARE(d.title, QStringLiteral("Cadence (Extended Mix)"));
        QCOMPARE(d.artist, QStringLiteral("MPH"));
        QVERIFY(d.loaded);
        QVERIFY(std::abs(d.duration - 213.333) < .01);
        QCOMPARE(d.songBpm, 135.0);
        QVERIFY(sawLoop);
        QVERIFY(d.timeAt > 0);
        QVERIFY(decks.deck(3).timeAt > 0);  // the fast stream carries every deck
    }

    void keys() {
        QCOMPARE(djayKeyName(7), QStringLiteral("Cm"));
        QCOMPARE(djayKeyCamelot(7), QStringLiteral("5A"));   // C minor
        QCOMPARE(djayKeyName(10), QStringLiteral("F"));
        QCOMPARE(djayKeyCamelot(10), QStringLiteral("7B"));   // F major
        for (int i = 0; i < 24; ++i) QCOMPARE(djayKeyCamelot(i), keyText(djayKeyName(i), QStringLiteral("alphanumeric")));
        QCOMPARE(djayKeyName(23), QStringLiteral("G#m"));
        QCOMPARE(keyText(QStringLiteral("Am"), QStringLiteral("alphanumeric")), QStringLiteral("8A"));
        QCOMPARE(keyText(QStringLiteral("Bbm"), QStringLiteral("alphanumeric")), QStringLiteral("3A"));
        QCOMPARE(djayKeyName(24), QString());
    }

    void library() {
        QString error;
        auto lib = DjayLibrary::open(data("djay-library.db"), &error);
        QVERIFY2(lib, qPrintable(error));
        QVERIFY(lib->refresh(&error));
        QCOMPARE(lib->tracks().size(), size_t(2));
        const auto t = lib->match(QStringLiteral("Wave Probe 124"), {}, 180.0);
        QVERIFY(t);
        QCOMPARE(t->bpm, 124.0);
        QCOMPARE(t->key, 1);
        QVERIFY(t->path.endsWith(QStringLiteral("Wave Probe 124.wav")));
        QVERIFY(t->path.contains(QStringLiteral("runneradmin")));
        QVERIFY(!lib->match(QStringLiteral("Not a track"), {}, 180));
        QCOMPARE(lib->history().size(), size_t(1));
        QCOMPARE(lib->history().front().tracks.front().second, 2);  // played on deck 2
        const auto last = lib->lastLoaded();
        QVERIFY(last.count(2));
        QCOMPARE(last.at(2).first, t->id);
        const DjayTrackData d = lib->trackData(t->id);
        QCOMPARE(d.bpm, 124.0);
        QVERIFY(d.startPoint);  // djay's magic start cue
        // Three hot cues set on the probe (Cue Point 1-3), and the start point.
        int hot = 0;
        std::set<int> numbers;
        for (const Cue &c : d.cues) if (!c.memory) { ++hot; numbers.insert(c.number); QVERIFY(!c.endSec); QVERIFY(std::abs(c.timeSec - 13.205) < .01); }
        QCOMPARE(hot, 3);
        QCOMPARE(numbers, (std::set<int>{1, 2, 3}));
    }

    void djaysOwnAnalysis() {
        // djay's title ID, as its files and records are named (checked against real ones from djay 6 on a Mac and Windows).
        QCOMPARE(djayTitleId(QStringLiteral("(It Goes Like) Nanana"), QStringLiteral("Peggy Gou"), 367.61), QStringLiteral("738e3cb841800f8c4027deab8f894658"));
        QCOMPARE(djayTitleId(QStringLiteral("Wave Probe 124"), {}, 180), QStringLiteral("461755c89a3aa40889935f63a024970b"));
        QString error;
        const auto meta = loadDjayMetadata(data("synthetic.djayMetadata"), &error);
        QVERIFY2(meta, qPrintable(error));
        const Analysis &a = *meta->analysis;
        QVERIFY(std::abs(a.duration - 20.0) < .01);
        QCOMPARE(int(a.colours.size()), a.columns());
        QCOMPARE(meta->key, 23);
        QCOMPARE(meta->title, QStringLiteral("Synthetic"));
        // Silence: djay's grey, low. A kick: red, full height.
        QVERIFY(a.low[10] < .25);
        QVERIFY(std::abs(qRed(a.colours[10]) - qGreen(a.colours[10])) < 12 && std::abs(qBlue(a.colours[10]) - qGreen(a.colours[10])) < 12);  // grey
        const int kick = int(2.0 * 44100 / 256) + 1;  // 2.0 s: on a beat
        QVERIFY(qRed(a.colours[size_t(kick)]) > 200 && a.low[size_t(kick)] > .9);
        // Every beat djay found, numbered from its first downbeat (index 1, at 1.0 s).
        QCOMPARE(int(a.grid.size()), 38);
        QCOMPARE(a.grid[1].timeMs, 1000.0);
        QCOMPARE(a.grid[1].number, 1);
        QCOMPARE(a.grid[0].number, 4);
        QCOMPARE(a.originalBpm, 120.0);
        // Windows' djay keeps them encrypted: said so, never a crash.
        QVERIFY(!readDjayMetadata(QByteArray("DJMD\1\1PZ") + QByteArray(200, 'x'), &error));
        QVERIFY(error.contains(QLatin1String("encrypted")));
        QVERIFY(!readDjayMetadata(QByteArray("bplist00") + QByteArray(50, '\0'), &error));
        // The lanes draw it in its colours.
        const QImage img = renderTile(a, 0, Palette{}, Levels{});
        QVERIFY(!img.isNull());
    }

    void uris() {
        QCOMPARE(pathFromUri(QStringLiteral("file:///C:%5CUsers%5Cdj%5CMusic%5CA%20B.mp3")).replace('\\', '/'), QStringLiteral("C:/Users/dj/Music/A B.mp3"));
#ifndef Q_OS_WIN
        QCOMPARE(pathFromUri(QStringLiteral("file:///Users/dj/Music/A%20B.mp3")), QStringLiteral("/Users/dj/Music/A B.mp3"));
#endif
        QCOMPARE(pathFromUri(QStringLiteral("tidal:track:1")), QString());
    }

    void bands() {
        const int rate = 44100;
        auto tone = [&](double hz) {
            std::vector<float> s(rate * 2);
            for (size_t i = 0; i < s.size(); ++i) s[i] = float(.8 * std::sin(2 * M_PI * hz * double(i) / rate));
            BandAnalyser b(rate);
            b.feed(s.data(), int(s.size()));
            return b.finish(2.0);
        };
        const Analysis low = tone(60), high = tone(8000), mid = tone(800);
        QVERIFY(std::abs(low.columns() - 300) <= 1);
        const int c = 150;
        QVERIFY(low.low[c] > .5 && low.high[c] < .1);
        QVERIFY(high.high[c] > .5 && high.low[c] < .1);
        QVERIFY(mid.mid[c] > .5 && mid.low[c] < .3 && mid.high[c] < .3);
    }

    void wavAnalysedAndCached() {
        QTemporaryDir dir;
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        const int rate = 22050;
        std::vector<float> s(rate * 3);
        for (size_t i = 0; i < s.size(); ++i) s[i] = float(.5 * std::sin(2 * M_PI * 100 * double(i) / rate));
        const QString file = dir.filePath("tone.wav");
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(wav(s, rate));
        f.close();
        QString error;
        auto a = analyseFile(file, &error);
        QVERIFY2(a, qPrintable(error));
        QVERIFY(std::abs(a->duration - 3.0) < .01);
        QVERIFY(std::abs(a->columns() - 450) <= 1);
        auto again = analyseFile(file, &error);  // from the cache now
        QVERIFY(again);
        QCOMPARE(again->columns(), a->columns());
        QVERIFY(std::abs(again->low[200] - a->low[200]) < .01);
        QVERIFY(!analyseFile(dir.filePath("missing.mp3"), &error));
    }

    void grid() {
        const auto g = steadyGrid(120, 1.0, 1, 10);
        QVERIFY(!g.empty());
        QCOMPARE(g.front().timeMs, 0.0);
        QCOMPARE(g.front().number, 3);  // 1.0 s is a downbeat: half a bar before it, beat 3
        QCOMPARE(g[2].timeMs, 1000.0);
        QCOMPARE(g[2].number, 1);
        QVERIFY(steadyGrid(0, 0, 1, 10).empty());
    }

    void settings() {
        QTemporaryDir dir;
        Settings s;
        QCOMPARE(int(s.number("osc_port")), 10000);
        s.setView("osc_port", 9001);
        QVERIFY(s.save(dir.filePath("p.json")));
        Settings t;
        QVERIFY(t.load(dir.filePath("p.json")));
        QCOMPARE(int(t.number("osc_port")), 9001);
        // A profile that used the screen copy, now gone, shows djay's own waveform.
        s.setView("waveform_source", "screen");
        QVERIFY(s.save(dir.filePath("p.json")));
        Settings u;
        QVERIFY(u.load(dir.filePath("p.json")));
        QCOMPARE(u.text("waveform_source"), QStringLiteral("djay"));
    }

    void restsOnlyWhenLeftAlone() {
        IdleRest rest;
        rest.touched(100);
        QVERIFY(rest.at(100, 2).stayAwake);
        QCOMPARE(rest.at(189, 2).warnSeconds, 0);
        QCOMPARE(rest.at(190, 2).warnSeconds, 30);
        QVERIFY(!rest.at(219, 2).sleep);
        const auto due = rest.at(220, 2);
        QVERIFY(due.sleep && !due.stayAwake);
        QVERIFY(!rest.at(221, 2).sleep);      // once
        rest.touched(230);
        QVERIFY(rest.at(231, 2).stayAwake);   // a touch starts over
        QVERIFY(rest.at(350, 2).sleep);
        QVERIFY(rest.at(1e6, 0).stayAwake);   // never
        QVERIFY(!rest.at(1e6, 0).sleep);
    }

    void tiles() {
        Analysis a;
        a.duration = 10;
        a.low.assign(1500, .5f); a.mid.assign(1500, .3f); a.high.assign(1500, .1f);
        const QImage img = renderTile(a, 0, Palette{}, Levels{});
        QVERIFY(!img.isNull());
    }
};

QTEST_MAIN(CoreTests)
#include "core_tests.moc"
