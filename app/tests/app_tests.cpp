// The app: the window and its controls on demo decks, the session on djay's real OSC, the browser on djay's real
// library (the Windows probe's), the controller's maps and what the DJ teaches Wave, and the updater's choice.
#include "app/diagnostics.h"
#include "app/gig.h"
#include "app/session.h"
#include "app/updater.h"
#include "core/clock.h"
#include "core/osc.h"
#include "host/midi.h"
#include "ui/artwork.h"
#include "ui/browser.h"
#include "ui/canvas.h"
#include "ui/mainwindow.h"
#include "ui/widgets.h"
#include "ui/wifi_page.h"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QAbstractButton>
#include <QLocalSocket>
#include <QScopeGuard>

#include <sqlite3.h>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QBuffer>
#include <QtEndian>
#include <QTest>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>

using namespace wave;

namespace {
const char *kFlx10 = "@file,1,DDJ-FLX10,,,,,,,,,,,,\n"
                     "#name,function,type,input,deck1,deck2,deck3,deck4,output,deck1,deck2,deck3,deck4,option,comment\n"
                                          "Browse,Browse,Rotary,B640,,,,,,,,,,,Browse(Track/Folder Select)\n"
                     "BrowsePress,BrowsePress,Button,9641,,,,,,,,,,,\"Load, or open a folder\"\n"
                     "Back,Back,Button,9665,,,,,,,,,,,Back\n"
                     "View,View,Button,9666,,,,,,,,,,,View\n"
                     "LoadDeck1,Load,Button,9046,0,1,2,3,,,,,,,Load\n"
                     "SamplerVolume,SamplerVolume,Knob,B602,,,,,,,,,,,Sampler volume\n"
                     "Zoom,Browse+Shift,Rotary,B664,,,,,,,,,,,Scaling Waveform for all deck\n"
                     "GetLoopActive,LoopState,Indicator,,,,,,,9F04,9F05,9F06,9F07,RO;Priority=100,\n";
// The browser rows of Rekordbox 7.2.19's own DDJ-FLX10.midi.csv, as it ships.
const char *kFlx10Real = "@file,1,DDJ-FLX10\n"
    "#name,function,type,input,deck1,deck2,deck3,deck4,output,deck1,deck2,deck3,deck4,option,comment\n"
    "Browse,Browse,Rotary,B640,,,,,,,,,,,Browse(Track/Folder Select)\n"
    "Zoom,Browse+Shift,Rotary,B664,,,,,,,,,,,Scaling Waveform for all deck\n"
    "ForwardAndLoad,Browse+Press,Button,,9646,9647,9648,9649,,,,,,,Load to Deck / Instant Double (double click)\n"
    "Back,Back,Button,9665,,,,,,,,,,,Library Back (Folder Close)\n"
    "Area,Back+Shift,Button,9666,,,,,,,,,,,Area (Change panel type from among several types)\n"
    "SwitchActiveWindow,BrowseView,Button,967A,,,,,,,,,,,BROWSE VIEW\n"
    "AddToTagList,BrowseView+LongPress,Button,9667,,,,,,,,,,,Tag Track\n"
    "RelatedTracks,BrowseView+Shift,Button,9668,,,,,,,,,,,Related Track\n"
    "SamplerVolume,SamplerVolume,KnobSliderHiRes,B603,,,,,,,,,,,Sampler Volume\n"
    "LoadedIndicator,LoadedIndicator,Indicator,,,,,,,9F00,9F01,9F02,9F03,RO;Priority=100,Trigger for Load illumination\n";

QString data(const char *name) { return QStringLiteral(WAVE_TEST_DATA "/") + QLatin1String(name); }

osc::Message message(const QString &address, const QVariant &value) {
    osc::Message m;
    m.address = address;
    m.args = {value};
    return m;
}
}  // namespace

class AppTests : public QObject {
    Q_OBJECT

private slots:
    void wifiPageJoinsANetwork() {
        auto backend = std::make_shared<wifi::DemoBackend>();
        WifiPage page(backend);
        page.setStyleSheet(styleSheet(1.0));
        page.resize(1280, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QTRY_COMPARE_WITH_TIMEOUT(page.list()->count(), 3, 5000);
        QCOMPARE(page.list()->item(0)->data(Qt::UserRole).toString(), QString("Booth"));   // the joined one first
        QCOMPARE(page.status().connected, QString("Booth"));
        // a secured network: its password asked for, and checked before Windows sees it
        page.select("Office 5G");
        QVERIFY(page.password()->isVisible());
        QVERIFY(page.keyboardShown());
        page.password()->setText("short");
        page.join();
        QVERIFY(page.message()->text().contains("at least 8"));
        if (const QByteArray keys = qgetenv("WAVE_TEST_SHOT_WIFI_KEYS"); !keys.isEmpty()) page.grab().save(QString::fromLocal8Bit(keys));
        page.password()->setText("long enough");
        page.join();
        QTRY_VERIFY_WITH_TIMEOUT(!page.busy(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(page.status().connected, QString("Office 5G"), 5000);
        QVERIFY(page.message()->text().contains("Connected to Office 5G"));
        QVERIFY(page.password()->text().isEmpty());
        const QByteArray shot = qgetenv("WAVE_TEST_SHOT_WIFI");
        page.select("Club Guest");
        if (!shot.isEmpty()) page.grab().save(QString::fromLocal8Bit(shot));
        // an open network joins with no password
        QVERIFY(!page.password()->isVisible());
        page.join();
        QTRY_COMPARE_WITH_TIMEOUT(page.status().connected, QString("Club Guest"), 5000);
        // forgetting a saved one
        page.select("Office 5G");
        page.forget();
        QTRY_VERIFY_WITH_TIMEOUT(!page.busy(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(page.message()->text().contains("forgotten"), 5000);
    }

    void wifiPageSaysAWrongPassword() {
        auto backend = std::make_shared<wifi::DemoBackend>();
        WifiPage page(backend);
        page.show();
        QTRY_COMPARE_WITH_TIMEOUT(page.list()->count(), 3, 5000);
        page.select("Office 5G");
        page.password()->setText("wrongpassword");
        page.join();
        QTRY_VERIFY_WITH_TIMEOUT(!page.busy(), 5000);
        QVERIFY2(page.message()->text().contains("Not connected: The password is wrong"), qPrintable(page.message()->text()));
        QCOMPARE(page.password()->text(), QString("wrongpassword"));   // kept, to correct
        QCOMPARE(page.status().connected, QString("Booth"));
    }

    void wifiPageAsksForLocation() {
        // Windows 11 lists the networks around only to apps allowed location: the saved ones stay, with the way to allow it.
        auto backend = std::make_shared<wifi::DemoBackend>();
        backend->locationOff = true;
        WifiPage page(backend);
        page.setStyleSheet(styleSheet(1.0));
        page.resize(1280, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QTRY_VERIFY_WITH_TIMEOUT(page.status().needsLocation, 5000);
        auto *bar = page.findChild<QWidget *>("locationBar");
        QVERIFY(bar);
        QTRY_VERIFY_WITH_TIMEOUT(bar->isVisible(), 5000);
        QCOMPARE(page.list()->count(), 1);   // only the saved one, Booth
        QCOMPARE(page.status().connected, QString("Booth"));
        QSignalSpy settings(&page, &WifiPage::windowsSettingsRequested);
        for (auto *b : page.findChildren<QPushButton *>()) if (b->text() == "LOCATION SETTINGS") b->click();
        QCOMPARE(settings.count(), 1);
        QCOMPARE(settings.at(0).at(0).toString(), QString("ms-settings:privacy-location"));
        if (const QByteArray shot = qgetenv("WAVE_TEST_SHOT_WIFI_LOCATION"); !shot.isEmpty()) page.grab().save(QString::fromLocal8Bit(shot));
        page.allowLocation();
        QTRY_COMPARE_WITH_TIMEOUT(page.list()->count(), 3, 5000);
        QVERIFY(!bar->isVisible());
    }

    void stepAwayAndBackToWave() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(!window.steppedAway());
        window.stepAway("Windows' desktop");
        QVERIFY(window.steppedAway());
        QPushButton *back = nullptr;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (w->objectName() == "backToWave") back = qobject_cast<QPushButton *>(w);
        QVERIFY(back);
        QVERIFY(back->text().contains("BACK TO WAVE"));
        back->click();
        QVERIFY(!window.steppedAway());
        QTRY_VERIFY_WITH_TIMEOUT(!window.isMinimized(), 5000);
    }

    void wifiFromTheToolbarAndEscape() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);   // the demo has pretend Wi-Fi
        MainWindow window(&session);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.wifiPage());
        window.showPage("wifi");
        auto *pages = window.findChild<QStackedWidget *>();
        QVERIFY(pages);
        QCOMPARE(pages->currentWidget(), static_cast<QWidget *>(window.wifiPage()));
        QTRY_COMPARE_WITH_TIMEOUT(window.wifiPage()->list()->count(), 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            for (auto *b : window.findChildren<QPushButton *>())
                if (b->accessibleName().startsWith("Wi-Fi, connected to Booth")) return b->isVisible();
            return false;
        }(), 5000);
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(pages->currentWidget() != static_cast<QWidget *>(window.wifiPage()));
    }

    void initTestCase() {
        qputenv("DJAY_WAVE_CONFIG_DIR", QDir::tempPath().toUtf8() + "/djay-wave-app-tests");
        qputenv("DJAY_WAVE_LIBRARY", data("djay-library.db").toUtf8());
        qputenv("DJAY_WAVE_NO_STICKS", "1");
        qputenv("DJAY_WAVE_NO_DJAY", "1");  // a djay running on this PC stays out of the tests
        qputenv("RKBX_WAVE_MASTER_DB", data("no-rekordbox-here.db").toUtf8());
    }

    void oscBesideTheBridgeAddsOnlyWhatTheBridgeLacks() {
        osc::Decks decks;
        std::vector<osc::Message> in;
        for (const char *address : {"/djay/turntable2/playback/time", "/djay/turntable2/playback/playing", "/djay/turntable2/loop/active",
                                    "/djay/turntable2/song/title", "/djay/turntable2/playback/segment", "/djay/turntable2/playback/beat",
                                    "/djay/mixer/turntable2/meter"}) {
            osc::Message m;
            m.address = QString::fromLatin1(address);
            m.args.push_back(12.5);
            in.push_back(m);
        }
        const auto out = Session::besideBridge(in, decks);
        QCOMPARE(int(out.size()), 3);
        QCOMPARE(out[0].address, QStringLiteral("/djay/turntable2/playback/segment"));
        QCOMPARE(decks.deck(1).gridTime, 12.5);
    }

    void coversAreReadFromTheFiles() {
        QImage sleeve(300, 300, QImage::Format_RGB32);
        sleeve.fill(Qt::red);
        QByteArray jpeg;
        QBuffer out(&jpeg);
        QVERIFY(out.open(QIODevice::WriteOnly) && sleeve.save(&out, "JPG"));
        const auto be = [](quint32 v) { QByteArray b(4, 0); qToBigEndian(v, b.data()); return b; };
        const auto safe = [](quint32 v) { QByteArray b; for (int s : {21, 14, 7, 0}) b += char((v >> s) & 0x7f); return b; };
        // An ID3v2.3 tag as MP3s carry it: a title, then the picture.
        const QByteArray apic = QByteArray("\0image/jpeg\0\x03\0", 14) + jpeg;
        const QByteArray frames = "TIT2" + be(2) + QByteArray("\0\0\0a", 4) + "APIC" + be(quint32(apic.size())) + QByteArray(2, 0) + apic;
        const QByteArray tag = QByteArray("ID3\x03\0\0", 6) + safe(quint32(frames.size())) + frames;
        QTemporaryDir dir;
        const auto write = [&](const QString &name, const QByteArray &bytes) {
            QFile f(dir.filePath(name));
            if (f.open(QIODevice::WriteOnly)) f.write(bytes);
            return f.fileName();
        };
        const QImage mp3 = Artwork::read(write("a.mp3", tag + QByteArray(64, 0)));
        QVERIFY(!mp3.isNull() && mp3.width() == 192 && qRed(mp3.pixel(90, 90)) > 200);
        // The same tag in an AIFF's chunk.
        const QByteArray chunks = "AIFF" + QByteArray("SSND") + be(4) + QByteArray(4, 0) + "ID3 " + be(quint32(tag.size())) + tag;
        QVERIFY(!Artwork::read(write("a.aif", "FORM" + be(quint32(chunks.size())) + chunks)).isNull());
        QVERIFY(Artwork::read(write("b.mp3", QByteArray(64, 0))).isNull());
    }

    void theBridgeStateBecomesDecks() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), false);
        QJsonObject deck{{"n", 2}, {"loaded", true}, {"playing", true}, {"time", 12.5}, {"dur", 180.0}, {"bpm", 124.0}, {"rate", 1.0},
                         {"sync", 1}, {"loop", false}, {"name", "Wave Probe 124"}, {"artist", ""}, {"path", "C:\\x\\Wave Probe 124.wav"}};
        session.bridgeState(QJsonArray{deck});
        const auto &o = session.osc().deck(1);
        QVERIFY(o.loaded);
        QCOMPARE(o.title, QString("Wave Probe 124"));
        QCOMPARE(o.duration, 180.0);
        QCOMPARE(o.songBpm, 124.0);
        QVERIFY(o.playing);
        QCOMPARE(o.time, 12.5);
        QCOMPARE(session.bridgePath(1), QString("C:\\x\\Wave Probe 124.wav"));
        QVERIFY(session.connected());
        // LOOP IN with no OUT yet, as djay has it; gone when djay has no in point any more
        deck["loopIn"] = 2.5;
        session.bridgeState(QJsonArray{deck});
        QCOMPARE(session.deck(1).timeline.pendingIn.value_or(-1), 2.5);
        deck["loopIn"] = -1.0;
        session.bridgeState(QJsonArray{deck});
        QVERIFY(!session.deck(1).timeline.pendingIn);
        // emptied deck
        deck["loaded"] = false;
        deck["dur"] = 0.0;
        session.bridgeState(QJsonArray{deck});
        QVERIFY(!session.osc().deck(1).loaded);
    }

    void aStreamSaysLoadingUntilDjayHasAnalysedItAndTheLampsFollowDjay() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), false);
        // djay names a new track before it has any of it
        QJsonObject deck{{"n", 1}, {"loaded", true}, {"loading", true}, {"playing", false}, {"time", 0.0}, {"dur", 0.0}, {"bpm", 0.0}, {"rate", 1.0},
                         {"sync", 0}, {"master", false}, {"keySync", false}, {"loop", false}, {"name", "Ibele"}, {"artist", "DJ Jaivane"}, {"path", ""}};
        session.bridgeState(QJsonArray{deck});
        QVERIFY(session.flags(0).loading);
        QCOMPARE(session.flags(0).title, QString("Ibele"));
        QVERIFY(session.flags(0).known && !session.flags(0).sync && !session.flags(0).master && !session.flags(0).keySync);
        // it is in, playing, but djay hasn't analysed it
        deck["loading"] = false; deck["dur"] = 8.0; deck["playing"] = true; deck["time"] = 1.0;
        deck["sync"] = 1; deck["master"] = true; deck["keySync"] = true;
        session.bridgeState(QJsonArray{deck});
        QVERIFY(session.flags(0).loading);
        QVERIFY(session.flags(0).sync && session.flags(0).master && session.flags(0).keySync);
        MainWindow window(&session);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(400);
        const QByteArray shot = qgetenv("WAVE_TEST_SHOT_LOADING");
        if (!shot.isEmpty()) window.grab().save(QString::fromLocal8Bit(shot));
        // djay's waveform of it ends the loading
        QByteArray colours, peak, rms;
        for (int i = 0; i < 80; ++i) colours.append(QByteArray("\xff\xff", 2));
        for (int i = 0; i < 160; ++i) { peak.append(char(200)); rms.append(char(100)); }
        const QJsonObject wave{{"n", 1}, {"name", "Ibele"}, {"path", ""}, {"dur", 8.0}, {"rate", 10.0}, {"levelRate", 20.0},
                               {"colors", QString::fromLatin1(colours.toBase64())}, {"peak", QString::fromLatin1(peak.toBase64())},
                               {"rms", QString::fromLatin1(rms.toBase64())}, {"beats", QJsonArray{0.0, 0.5}}, {"bars", QJsonArray{1, 2}}};
        session.bridgeWave(wave);
        QVERIFY(!session.flags(0).loading);
        // the next stream is awaited afresh, but not for ever
        deck["name"] = "Another";
        session.bridgeState(QJsonArray{deck});
        QVERIFY(session.flags(0).loading);
        session.streamWait = 0;
        session.bridgeState(QJsonArray{deck});
        QVERIFY(!session.flags(0).loading);
        // a file Wave can read itself is only loading while djay fetches it
        session.streamWait = 90;
        deck["name"] = "A file"; deck["path"] = "C:/x/file.wav";
        session.bridgeState(QJsonArray{deck});
        QVERIFY(!session.flags(0).loading);
    }

    void djaysStructureAndTempoAndKeyChangesAreKept() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), false);
        QJsonObject deck{{"n", 1}, {"loaded", true}, {"playing", true}, {"time", 100.0}, {"dur", 213.33}, {"bpm", 135.0}, {"rate", 1.0},
                         {"sync", 0}, {"loop", false}, {"name", "Cadence (Extended Mix)"}, {"artist", "MPH"}, {"path", ""}};
        session.streamWait = 0;   // no waveform comes here: drawn, not loading
        session.bridgeState(QJsonArray{deck});
        QJsonObject analysis = QJsonDocument::fromJson(
            R"({"n":1,"hasSeg":true,"seg":[[0,0.5,13,0,"Trim"],[0.5,60,0,0.4,"Intro"],[60,100,6,0.8,"Buildup"],[100,150,7,0.95,"Drop"],[150,213.3,9,0.3,"Outro"]],
                "vocal":[[70,80,0,0,""]],"kick":[],"bpm":[[0,135],[120,140]],"keyc":[[0,7],[150,8]]})").object();
        session.bridgeAnalysis(analysis);
        const SongStructure &st = session.structure(0);
        QVERIFY(st.known);
        QCOMPARE(int(st.sections.size()), 5);
        QCOMPARE(st.sections[3].name, QString("Drop"));
        QCOMPARE(st.tempo.size(), size_t(2));
        QCOMPARE(st.tempo[1].second, 140.0);
        QCOMPARE(st.key[1].second, 8);
        // a new song on the deck starts its structure over
        deck["name"] = "Another";
        session.bridgeState(QJsonArray{deck});
        QVERIFY(!session.structure(0).known);
        // drawn: a screenshot for looking at when WAVE_TEST_SHOT is set
        deck["name"] = "Cadence (Extended Mix)";
        session.bridgeState(QJsonArray{deck});
        session.bridgeAnalysis(analysis);
        MainWindow window(&session);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (int i = 0; i < 40; ++i) {  // the waveform is found on a worker
            deck["time"] = 100.0 + i * .1;
            session.bridgeState(QJsonArray{deck});
            QTest::qWait(100);
        }
        const QByteArray shot = qgetenv("WAVE_TEST_SHOT");
        if (!shot.isEmpty()) window.grab().save(QString::fromLocal8Bit(shot));
    }

    void djaysOwnWaveformIsDrawnForItsSong() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), false);
        QJsonObject deck{{"n", 1}, {"loaded", true}, {"playing", false}, {"time", 2.0}, {"dur", 8.0}, {"bpm", 120.0}, {"rate", 1.0},
                         {"sync", 0}, {"loop", false}, {"name", "Own"}, {"artist", ""}, {"path", "C:/x/own.wav"}};
        session.bridgeState(QJsonArray{deck});
        // 8 s: 80 colour columns (a dull one, then white ones), 160 level columns, a beat every half second
        QByteArray colours, peak, rms;
        for (int i = 0; i < 80; ++i) colours.append(i < 40 ? QByteArray("\x28\x42", 2) : QByteArray("\xff\xff", 2));
        for (int i = 0; i < 160; ++i) { peak.append(char(i % 2 ? 255 : 51)); rms.append(char(102)); }
        QJsonArray beats, bars;
        for (int i = 0; i < 16; ++i) { beats.append(i * .5); bars.append(i % 4 + 1); }
        const QJsonObject wave{{"n", 1}, {"name", "Own"}, {"path", "C:/x/own.wav"}, {"dur", 8.0}, {"rate", 10.0}, {"levelRate", 20.0},
                               {"colors", QString::fromLatin1(colours.toBase64())}, {"peak", QString::fromLatin1(peak.toBase64())},
                               {"rms", QString::fromLatin1(rms.toBase64())}, {"beats", beats}, {"bars", bars}};
        session.bridgeWave(wave);
        QTRY_VERIFY(session.deck(0).analysis != nullptr);
        const auto drawn = [&] { return session.deck(0).analysis; };
        QCOMPARE(drawn()->columns(), 80);
        QCOMPARE(drawn()->duration, 8.0);
        QCOMPARE(drawn()->low[3], 1.0f);                    // the louder of its two level columns
        QVERIFY(std::abs(drawn()->core[3] - std::pow(.4f, 1.5f)) < 1e-4f);
        QCOMPARE(int(drawn()->grid.size()), 16);
        QCOMPARE(drawn()->grid[5].number, 2);
        QCOMPARE(drawn()->originalBpm, 120.0);
        // by section: the Drop's colour where djay's is dull, near white where it is bright
        session.bridgeAnalysis(QJsonObject{{"n", 1}, {"hasSeg", true}, {"seg", QJsonArray{QJsonValue(QJsonArray{0.0, 8.0, 3, .5, "Drop"})}}});
        QCOMPARE(drawn()->colours[3], sectionColour("Drop").darker(118).rgb());
        QVERIFY(qRed(drawn()->colours[60]) > 200 && qGreen(drawn()->colours[60]) > 200);
        // by frequency: djay's own colour
        session.settings.setView("waveform_colours", "rgb");
        session.refreshWaveforms();
        QCOMPARE(qRed(drawn()->colours[3]), 66);
        // Wave's own asked for: djay's is not drawn
        session.settings.setView("waveform_source", "wave");
        session.refreshWaveforms();
        QVERIFY(!drawn() || drawn()->columns() != 80);
        // bars are counted from their section's start
        const std::vector<SongSection> sections{{0, 4, 0, "Intro"}, {4, 8, 0, "Drop"}};
        session.settings.setView("waveform_source", "djay");
        session.refreshWaveforms();
        QCOMPARE(sectionBar(drawn()->grid, 4, sections), 2);
        QCOMPARE(sectionBar(drawn()->grid, 12, sections), 2);
        // another song on the deck doesn't get this one's waveform
        deck["name"] = "Next";
        deck["path"] = "C:/x/next.wav";
        session.bridgeState(QJsonArray{deck});
        QTest::qWait(900);
        QVERIFY(!drawn() || drawn()->columns() != 80);
    }

    // The whole-track overviews are kept between frames. A deck left alone while others change must not have its
    // picture thrown away as it is drawn: that crashed Wave in the middle of a set.
    void aDeckLeftAloneSurvivesManyChangesOnAnother() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), false);
        QByteArray colours, peak;
        for (int i = 0; i < 80; ++i) colours.append(QByteArray("\xff\xff", 2));
        for (int i = 0; i < 160; ++i) peak.append(char(i % 2 ? 255 : 51));
        QJsonArray decks;
        for (int n = 1; n <= 2; ++n)
            decks.append(QJsonObject{{"n", n}, {"loaded", true}, {"playing", false}, {"time", 2.0}, {"dur", 8.0}, {"bpm", 120.0},
                                     {"rate", 1.0}, {"sync", 0}, {"loop", false}, {"name", "Own"}, {"artist", ""}, {"path", "C:/x/own.wav"}});
        session.bridgeState(decks);
        for (int n = 1; n <= 2; ++n)
            session.bridgeWave(QJsonObject{{"n", n}, {"name", "Own"}, {"path", "C:/x/own.wav"}, {"dur", 8.0}, {"rate", 10.0},
                                           {"levelRate", 20.0}, {"colors", QString::fromLatin1(colours.toBase64())},
                                           {"peak", QString::fromLatin1(peak.toBase64())}, {"rms", QString::fromLatin1(peak.toBase64())}});
        QTRY_VERIFY(session.deck(0).analysis && session.deck(1).analysis);
        Canvas canvas(&session);
        canvas.resize(1200, 800);
        const uint64_t untouched = session.deck(0).generation;
        for (int i = 0; i < 40; ++i) {   // deck 2 changes over and over, deck 1 not at all
            session.bridgeAnalysis(QJsonObject{{"n", 2}, {"hasSeg", true}, {"seg", QJsonArray{QJsonValue(QJsonArray{0.0, 8.0, 3, .5, "Drop"})}}});
            QVERIFY(!canvas.grab().isNull());
        }
        QCOMPARE(session.deck(0).generation, untouched);
    }

    void anUpdateKeepsApplianceMode() {
        // Wave as the computer's only screen restarts after an update as it started: --appliance again.
        QVERIFY(relaunchArguments().isEmpty());
        setAppliance(true);
        QCOMPARE(relaunchArguments(), QStringList{QStringLiteral("--appliance")});
        setAppliance(false);
        QVERIFY(!appliance());
    }
    void diagnosticsFitAndHideNames() {
        // Names blanked, the newest lines kept, the page's address short enough for GitHub, the clipboard copy longer.
        QString log;
        for (int i = 0; i < 3000; ++i)
            log += QStringLiteral("2026-11-21 10:00:%1 INFO wave.window: line %2 C:\\Users\\DJ Name\\Music on LAPTOP-7\n").arg(i % 60).arg(i);
        const QString clean = diagnostics::redact(log, {QStringLiteral("LAPTOP-7"), QStringLiteral("DJ Name")}, QStringLiteral("C:/Users/DJ Name"));
        QVERIFY(!clean.contains(QLatin1String("DJ Name")) && !clean.contains(QLatin1String("LAPTOP-7")));
        const auto r = diagnostics::build(clean, QStringLiteral("**Wave diagnostics** · djay Wave 9.9.9\ndjay 6.0"), QStringLiteral("{}"));
        QCOMPARE(r.title, QStringLiteral("Wave diagnostics · djay Wave 9.9.9"));
        QVERIFY(r.body.contains(QLatin1String("line 2999")));  // the newest line
        QVERIFY(!r.body.contains(QLatin1String("line 10 ")));   // the oldest don't fit
        QVERIFY(r.full.size() <= 60000 && r.full.size() > r.body.size() && r.full.contains(QLatin1String("Settings")));
        const QUrl url = diagnostics::issueUrl(QStringLiteral("https://github.com/o/r"), r);
        QVERIFY(url.isValid());
        QVERIFY2(url.toEncoded().size() < 7500, qPrintable(QString::number(url.toEncoded().size())));
        QVERIFY(QUrl::fromPercentEncoding(url.toEncoded()).contains(QLatin1String("line 2999")));
    }
    void theMostSpecificMapIsChosenAndTheStreamDecoded() {
        std::vector<std::pair<QString, midi::Table>> maps = {{"DDJ-FLX10", {}}, {"DDJ-FLX1", {}}, {"XDJ", {}}};
        QCOMPARE(midi::findMap("DDJ-FLX10 MIDI 1", maps)->first, QStringLiteral("DDJ-FLX10"));
        QCOMPARE(midi::findMap("Pioneer DJ DDJ-FLX1", maps)->first, QStringLiteral("DDJ-FLX1"));
        QVERIFY(!midi::findMap("Launchpad", maps));
        const auto m = midi::messages(QByteArray::fromHex("f0010203f7" "b6407e" "4101" "fe" "96417f"));
        QCOMPARE(int(m.size()), 3);  // sysex skipped, running status kept, realtime ignored
        QCOMPARE(m[0][0], 0xB6);
        QCOMPARE(m[1][1], 0x41);  // running status: B6 41 ...
    }

    void buildingTheWindowOpensNoOtherWindows() {
        // A widget made visible before it has a parent opens as a window of its own: on Windows, Wave's startup flashed
        // one per Settings row.
        struct Watch : QObject {
            QStringList seen;
            bool eventFilter(QObject *o, QEvent *e) override {
                if (e->type() == QEvent::Show)
                    if (auto *w = qobject_cast<QWidget *>(o); w && w->isWindow() && !qobject_cast<QMainWindow *>(w))
                        seen << QString::fromLatin1(w->metaObject()->className()) + ' ' + w->objectName();
                return false;
            }
        } watch;
        qApp->installEventFilter(&watch);
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        qApp->removeEventFilter(&watch);
        QVERIFY2(watch.seen.isEmpty(), qPrintable(watch.seen.join(", ")));
    }

    void theDeckScreenDrawsOnlyWhileSomethingMoves() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(session.animating());  // the demo decks play
        QImage shot = window.grab().toImage();
        QVERIFY(!shot.isNull());
        // A waveform is drawn in the first lane: its colours, not just black.
        int coloured = 0;
        for (int x = 100; x < shot.width() - 20; x += 7)
            for (int y = shot.height() / 10; y < shot.height() * 3 / 10; y += 2)  // anywhere in the top lane
                if (const QRgb c = shot.pixel(x, y); qRed(c) > 150 && qBlue(c) < 100) { ++coloured; break; }
        QVERIFY2(coloured > 20, qPrintable(QString::number(coloured)));
    }

    void controlsKeepTheirSettings() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        window.setView("keyboard", "windows");
        window.setView("tap_to_open", "single");
        window.setCount(2);
        window.zoomBy(2);
        Settings again;
        window.persist();
        QVERIFY(again.load(dir.filePath("settings.json")));
        QCOMPARE(again.text("keyboard"), QStringLiteral("windows"));
        QCOMPARE(again.text("tap_to_open"), QStringLiteral("single"));
        QCOMPARE(again.deckCount(), 2);
        QCOMPARE(again.number("zoom_beats"), 64.0);
        window.zoomBy(1000);
        QCOMPARE(session.zoomBeats(), 512.0);  // 4 to 512 beats across a lane
    }

    void theSamplerKnobZoomsAroundTheSetting() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        session.settings.setView("zoom_beats", 32);
        QCOMPARE(session.knobZoom(64, false), 32.0);  // the middle: the zoom set in Settings
        QCOMPARE(session.knobZoom(127, false), 4.0);  // clockwise: in, to a bar
        QCOMPARE(session.knobZoom(0, false), 128.0);  // and out, to 32 bars
        QCOMPARE(session.knobZoom(127, true), 128.0);  // reversed
        session.endKnobZoom();
        QCOMPARE(session.zoomBeats(), 32.0);
    }

    void segmentedChoicesPickTheNearestNumber() {
        Segmented s({{"A", .8}, {"B", 1.0}, {"C", 1.25}}, 1.1);
        QCOMPARE(s.value().toDouble(), 1.0);
        QSignalSpy spy(&s, &Segmented::changed);
        s.setValue(1.25, true);
        QCOMPARE(spy.count(), 1);
        Segmented t({{"Wave", "wave"}, {"Windows", "windows"}}, "windows");
        QCOMPARE(t.value().toString(), QStringLiteral("windows"));
    }

    void djaysMapsAndLearnedControlsReachWave() {
        const auto [name, table] = midi::loadMap(QString::fromLatin1(kFlx10), "DDJ-FLX10.midi.csv");
        QCOMPARE(name, QStringLiteral("DDJ-FLX10"));
        QCOMPARE(int(table.at({0xB6, 0x40}).kind), int(midi::Kind::Browse));
        QCOMPARE(int(table.at({0x96, 0x65}).kind), int(midi::Kind::Back));
        midi::Listener listener;
        listener.addDevice(1, "DDJ-FLX10", table);
        // A knob taught by the DJ, on a controller Rekordbox has no map for.
        listener.setLearned(QJsonArray{midi::learnedEntry(midi::Kind::Browse, 0xB0, 0x10, -1), midi::learnedEntry(midi::Kind::Load, 0x90, 0x20, -1)});
        QSignalSpy spy(&listener, &midi::Listener::controller);
        listener.receive(2, QByteArray::fromHex("b0107f" "90207f" "902000"));
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy[0][1].toInt(), -1);
        QCOMPARE(spy[1][0].value<midi::Kind>(), midi::Kind::Load);
        // While learning, everything is heard and nothing acts.
        QSignalSpy heard(&listener, &midi::Listener::heard);
        listener.setLearning(true);
        listener.receive(1, QByteArray::fromHex("b64001"));
        QCOMPARE(heard.count(), 1);
        QCOMPARE(spy.count(), 2);
    }

    void eachDecksLoadButtonNamesItsDeck() {
        // Rekordbox's own DDJ-FLX10 rows, sent to the virtual controller as a real one sends them.
        QTemporaryDir dir;
        QFile map(dir.filePath("DDJ-FLX10.midi.csv"));
        QVERIFY(map.open(QIODevice::WriteOnly));
        map.write(kFlx10Real);
        map.close();
        midi::Listener listener;
        QVERIFY(listener.listenVirtual(map.fileName()));
        QSignalSpy spy(&listener, &midi::Listener::controller);
        QLocalSocket socket;
        socket.connectToServer(QStringLiteral("djay_wave_virtual_midi"));
        QVERIFY(socket.waitForConnected(2000));
        socket.write(QByteArray::fromHex("96467f" "964600" "96477f" "96487f" "96497f"));
        socket.flush();
        QTRY_COMPARE(spy.count(), 4);
        for (int deck = 0; deck < 4; ++deck) QCOMPARE(spy[deck][2].toInt(), deck);
        // A LOAD taught for one deck keeps that deck.
        listener.setLearned(QJsonArray{midi::learnedEntry(midi::Kind::Load, 0x90, 0x21, 3)});
        listener.receive(7, QByteArray::fromHex("90217f"));
        QCOMPARE(spy.count(), 5);
        QCOMPARE(spy[4][0].value<midi::Kind>(), midi::Kind::Load);
        QCOMPARE(spy[4][2].toInt(), 3);
    }

    void theControllerReadByDjayDrivesTheBrowser() {
        // The bridge's events, as djay gave them for a DDJ-FLX10: its own actions, and the raw presses beside them.
        midi::Listener listener;
        QSignalSpy spy(&listener, &midi::Listener::controller);
        auto feed = [&](const char *json) { listener.fromDjay(QJsonDocument::fromJson(json).array()); };
        auto took = [&](midi::Kind kind, int value, int deck) {
            if (spy.isEmpty()) return false;
            const auto got = spy.takeFirst();
            return got[0].value<midi::Kind>() == kind && got[1].toInt() == value && got[2].toInt() == deck;
        };
        feed(R"([{"a":"libraryRotary","v":-1,"s":182,"d":64},{"a":"libraryRotary","v":3,"s":182,"d":64}])");
        QVERIFY(took(midi::Kind::Browse, 1, -1));    // clockwise: down the list
        QVERIFY(took(midi::Kind::Browse, -3, -1));
        feed(R"([{"a":"load3","v":127,"s":150,"d":72},{"a":"load3","v":0,"s":150,"d":72}])");
        QVERIFY(took(midi::Kind::Load, 0, 2));
        QVERIFY(spy.isEmpty());
        feed(R"([{"a":"toggleLibraryVisible","v":127,"s":150,"d":122}])");
        QVERIFY(took(midi::Kind::View, 0, -1));
        // The FLX10's knob push: djay has nothing on it, so it is read from the message.
        feed(R"([{"dev":"DDJ-FLX10","m":"96417f"}])");
        QVERIFY(took(midi::Kind::Press, 0, -1));
        // Its BACK: djay calls it "toggle library source", which other controllers have on the push. Read once, as BACK.
        feed(R"([{"dev":"DDJ-FLX10","m":"96657f"},{"a":"toggleLibrarySource","v":127,"s":150,"d":101}])");
        QVERIFY(took(midi::Kind::Back, 0, -1));
        QVERIFY(spy.isEmpty());
        // Another maker's controller: djay's actions alone.
        feed(R"([{"dev":"MC7000","m":"90067f"},{"a":"toggleLibrarySource","v":127,"s":144,"d":6}])");
        QVERIFY(took(midi::Kind::Press, 0, -1));
        QVERIFY(spy.isEmpty());
        // Teaching: the press is reported and nothing acts; then it does what it was taught.
        QSignalSpy heard(&listener, &midi::Listener::heard);
        listener.setLearning(true);
        QVERIFY(listener.wantsEveryMessage());
        feed(R"([{"dev":"MC7000","m":"90067f"},{"a":"toggleLibrarySource","v":127,"s":144,"d":6}])");
        QCOMPARE(heard.count(), 1);
        QVERIFY(spy.isEmpty());
        listener.setLearning(false);
        listener.setLearned(QJsonArray{midi::learnedEntry(midi::Kind::Back, 0x90, 0x06, -1)});
        feed(R"([{"dev":"MC7000","m":"90067f"},{"a":"toggleLibrarySource","v":127,"s":144,"d":6}])");
        QVERIFY(took(midi::Kind::Back, 0, -1));
        QVERIFY(spy.isEmpty());
        QVERIFY(!listener.wantsEveryMessage());
        listener.setLearned(QJsonArray{midi::learnedEntry(midi::Kind::Browse, 0xB0, 0x10, -1)});
        QVERIFY(listener.wantsEveryMessage());
    }

    void aStickPluggedInLaterIsRead() {
        QTemporaryDir stick;
        qputenv("DJAY_WAVE_STICK_ROOT", stick.path().toUtf8());
        BrowserPage browser;
        QSignalSpy read(&browser, &BrowserPage::tracksRead);
        QTRY_COMPARE_WITH_TIMEOUT(read.count(), 1, 5000);
        QTest::qWait(2000);
        QCOMPARE(read.count(), 1);   // nothing changed: not read again
        QVERIFY(QDir(stick.path()).mkpath("PIONEER/rekordbox"));
        QFile db(stick.filePath("PIONEER/rekordbox/exportLibrary.db"));
        QVERIFY(db.open(QIODevice::WriteOnly));
        db.close();
        QTRY_COMPARE_WITH_TIMEOUT(read.count(), 2, 5000);   // plugged in
        QVERIFY(db.remove());
        QTRY_COMPARE_WITH_TIMEOUT(read.count(), 3, 5000);   // pulled
        qunsetenv("DJAY_WAVE_STICK_ROOT");
        browser.shutdown();
    }

    void theBrowserClosesOnceItsTrackIsOnADeck() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        auto *browser = window.findChild<BrowserPage *>();
        QVERIFY(browser);
        window.showPage(QStringLiteral("browser"));
        auto *pages = qobject_cast<QStackedWidget *>(browser->parentWidget());
        QVERIFY(pages && pages->currentWidget() == browser);
        emit session.loaded(1);
        QVERIFY(pages->currentWidget() != browser);
        emit session.loaded(1);   // already closed: stays closed
        QVERIFY(pages->currentWidget() != browser);
    }

#ifdef Q_OS_WIN
    void theStreamingTilesAskForDjaysOwnService() {
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"), true);
        MainWindow window(&session);
        auto *browser = window.findChild<BrowserPage *>();
        QVERIFY(browser);
        window.showPage(QStringLiteral("browser"));
        QSignalSpy asked(browser, &BrowserPage::streamingRequested);
        int tiles = 0;
        for (QAbstractButton *b : browser->findChildren<QAbstractButton *>())
            if (b->accessibleName().startsWith(QStringLiteral("Open djay on "))) { ++tiles; b->click(); }
        QCOMPARE(tiles, 2);
        QCOMPARE(asked.count(), 2);
        QCOMPARE(asked.at(0).at(0).toString(), QStringLiteral("beatport"));
        QCOMPARE(asked.at(1).at(0).toString(), QStringLiteral("spotify"));
        // With no djay to ask, the browser stays and nothing comes in front.
        auto *pages = qobject_cast<QStackedWidget *>(browser->parentWidget());
        QVERIFY(pages && pages->currentWidget() == browser);
    }
#endif

    void onlyANewerChecksummedGitHubReleaseIsOffered() {
        QCOMPARE(versionNumbers("v1.0.10"), (QList<int>{1, 0, 10}));
        QVERIFY(versionNumbers("v1.0-beta").isEmpty());
        auto release = [](const QString &tag, const QString &url, const QString &digest, bool draft = false) {
            QJsonObject asset{{"name", "djay-Wave-Windows-x64.exe"}, {"browser_download_url", url}, {"digest", digest}, {"size", 1234}};
            return QJsonDocument(QJsonObject{{"tag_name", tag}, {"draft", draft}, {"assets", QJsonArray{asset}},
                                             {"html_url", "https://github.com/palermostest25/djay_wave_den/releases/tag/" + tag}}).toJson();
        };
        const QString good = "https://github.com/palermostest25/djay_wave_den/releases/download/v1.1.0/djay-Wave-Windows-x64.exe";
        const QString sha = "sha256:" + QString(64, 'a');
        const auto u = newerIn(release("v1.1.0", good, sha), "1.0.0", "djay-Wave-Windows-x64.exe");
        QVERIFY(u);
        QCOMPARE(u->version, QStringLiteral("1.1.0"));
        QVERIFY(!newerIn(release("v1.0.0", good, sha), "1.0.0", "djay-Wave-Windows-x64.exe"));
        QVERIFY(!newerIn(release("v1.1.0", good, sha, true), "1.0.0", "djay-Wave-Windows-x64.exe"));
        QVERIFY(!newerIn(release("v1.1.0", "https://example.com/x.exe", sha), "1.0.0", "djay-Wave-Windows-x64.exe"));
        QVERIFY(!newerIn(release("v1.1.0", good, "md5:abc"), "1.0.0", "djay-Wave-Windows-x64.exe"));
#ifdef Q_OS_WIN
        QCOMPARE(assetName(), QStringLiteral("djay-Wave-Windows-x64.exe"));
#endif
    }

    void djaysOscFillsTheDecks() {
        // The Mac capture, played into a session as it came: deck 1 has its song, its loop, its tempo.
        QTemporaryDir dir;
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        Session session(dir.filePath("settings.json"));
        QFile f(data("osc-capture-mac.jsonl"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        double first = -1;
        for (const QByteArray &line : f.readAll().split('\n')) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            if (o.isEmpty()) continue;
            std::vector<osc::Message> messages;
            for (const QJsonValue &mv : o.value("messages").toArray()) {
                const QJsonObject m = mv.toObject();
                const QString types = m.value("types").toString();
                const QJsonArray args = m.value("args").toArray();
                messages.push_back(message(m.value("address").toString(), types.contains('s') ? QVariant(args.isEmpty() ? QString() : args[0].toString())
                                                                                              : QVariant(args.isEmpty() ? 0.0 : args[0].toDouble())));
            }
            if (first < 0) first = o.value("t").toDouble();
            session.feed(osc::bundle(messages), now() - 5 + (o.value("t").toDouble() - first) / 1000);
        }
        QVERIFY(session.everHeard());
        QTRY_VERIFY_WITH_TIMEOUT(!session.deck(0).meta.title.isEmpty(), 3000);
        QCOMPARE(session.deck(0).meta.title, QStringLiteral("Cadence (Extended Mix)"));
        QCOMPARE(session.deck(0).originalBpm, 135.0);
        QVERIFY(session.deck(0).status);
        // Not in the probe's library: the deck says so and follows the sound as it plays.
        QTRY_VERIFY_WITH_TIMEOUT(session.deck(0).error.contains(QLatin1String("Not in djay's library")), 15000);
        QVERIFY(session.deck(0).live);
    }

    void aDeckFindsItsFileInDjaysLibrary() {
        // A song djay's library knows (the probe's track): Wave finds its file, its BPM, key and start point. The file
        // itself was on the probe's computer, so the deck says the waveform can't be made, naming the file.
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"));
        const double t = now();
        session.feed(osc::bundle({message("/djay/turntable2/song/loaded", 0.0)}), t);
        session.feed(osc::bundle({message("/djay/turntable2/song/title", QStringLiteral("Wave Probe 124")),
                                  message("/djay/turntable2/song/duration", 180.0), message("/djay/turntable2/song/bpm", 124.0),
                                  message("/djay/turntable2/song/loaded", 1.0)}), t);
        session.feed(osc::bundle({message("/djay/turntable2/playback/time", 4.0), message("/djay/turntable2/playback/bar", 3.0),
                                  message("/djay/turntable2/playback/beat", 1.0), message("/djay/turntable2/playback/phase", 0.0)}), t);
        QTRY_VERIFY_WITH_TIMEOUT(session.deck(1).error.contains(QLatin1String("isn't there")), 8000);
        QVERIFY(session.deck(1).error.contains(QLatin1String("Wave Probe 124.wav")));
        QCOMPARE(session.deck(1).meta.key, QStringLiteral("Am"));
        QVERIFY(!session.deck(1).cues.empty());
        QVERIFY(!session.deck(1).meta.id.isEmpty());
        // The grid from djay's bar and beat: bar 3 beat 1 at 4.0 s is a downbeat.
        const auto &grid = session.deck(1).grid;
        QVERIFY(!grid.empty());
        bool found = false;
        for (const Beat &b : grid) if (std::abs(b.timeMs - 4000) < 1 && b.number == 1) found = true;
        QVERIFY(found);
        // Emptied: nothing of it stays.
        session.feed(osc::bundle({message("/djay/turntable2/song/loaded", 0.0)}), now());
        QVERIFY(session.deck(1).meta.title.isEmpty());
    }

    void cuesChangedInDjayShowWithoutLoadingAgain() {
        // A copy of the probe's library, written to while the track is on a deck, as djay does when a cue is deleted.
        QTemporaryDir dir;
        const QString copy = dir.filePath("MediaLibrary.db");
        QVERIFY(QFile::copy(data("djay-library.db"), copy));
        QVERIFY(QFile::setPermissions(copy, QFile::ReadOwner | QFile::WriteOwner));
        qputenv("DJAY_WAVE_LIBRARY", copy.toUtf8());
        const auto restore = qScopeGuard([] { qputenv("DJAY_WAVE_LIBRARY", data("djay-library.db").toUtf8()); });
        Session session(dir.filePath("settings.json"));
        const double t = now();
        session.feed(osc::bundle({message("/djay/turntable2/song/loaded", 0.0)}), t);
        session.feed(osc::bundle({message("/djay/turntable2/song/title", QStringLiteral("Wave Probe 124")),
                                  message("/djay/turntable2/song/duration", 180.0), message("/djay/turntable2/song/bpm", 124.0),
                                  message("/djay/turntable2/song/loaded", 1.0)}), t);
        QTRY_VERIFY_WITH_TIMEOUT(session.deck(1).cues.size() > 1, 8000);
        sqlite3 *db = nullptr;
        QCOMPARE(sqlite3_open(copy.toUtf8().constData(), &db), SQLITE_OK);
        const int done = sqlite3_exec(db, "DELETE FROM database2 WHERE collection = 'mediaItemUserData'", nullptr, nullptr, nullptr);
        sqlite3_close(db);
        QCOMPARE(done, SQLITE_OK);
        auto hot = [&] {
            int n = 0;
            for (const Cue &c : session.deck(1).cues) n += !c.memory;
            return n;
        };
        QTRY_COMPARE_WITH_TIMEOUT(hot(), 0, 8000);
    }

    void hotCuesOnDjaysPadsShowAtOnce() {
        // What the bridge sends: a cue set on a pad, then taken off again. The library knows nothing of either yet.
        QTemporaryDir dir;
        Session session(dir.filePath("settings.json"));
        auto send = [&](const QJsonArray &cues) {
            QJsonObject deck{{"n", 1}, {"loaded", true}, {"name", "Wave Probe 124"}, {"dur", 180.0}, {"songBpm", 124.0},
                             {"bpm", 124.0}, {"rate", 1.0}, {"time", 4.0}, {"at", now()}, {"cues", cues}};
            session.bridgeState(QJsonArray{deck});
        };
        auto find = [&](int number) -> const Cue * {
            for (const Cue &c : session.deck(0).cues) if (!c.memory && c.number == number) return &c;
            return nullptr;
        };
        QJsonArray drop;  // appended, not braced: QJsonArray{QJsonArray{...}} would only copy the inner one
        drop.append(QJsonArray{3, 30.5, -1.0, "Drop"});
        send(drop);
        QVERIFY(find(3));
        QCOMPARE(find(3)->timeSec, 30.5);
        QCOMPARE(find(3)->comment, QStringLiteral("Drop"));
        QCOMPARE(find(3)->color, QColor(0xF27900));  // no colour sent: pad 3's usual one in djay
        QJsonArray green;
        green.append(QJsonArray{3, 30.5, -1.0, "Drop", 4});
        send(green);
        QCOMPARE(find(3)->color, QColor(0x22C715));

        // still the pad's once the library has been read
        QTRY_VERIFY_WITH_TIMEOUT(!session.deck(0).meta.id.isEmpty(), 8000);
        send(drop);
        QVERIFY(find(3));
        QVERIFY(!find(1));
        send(QJsonArray{});
        QVERIFY(!find(3));
    }

    void theBrowserListsDjaysLibrary() {
        BrowserPage browser;
        QTRY_COMPARE_WITH_TIMEOUT(browser.trackCount(), 2, 5000);
        auto *table = browser.findChild<QTableView *>();
        QVERIFY(table);
        QTRY_COMPARE(table->model()->rowCount(), 2);
        // A tap on a row picks it, as a finger or a mouse would.
        browser.resize(1000, 700);
        browser.show();
        QVERIFY(QTest::qWaitForWindowExposed(&browser));
        const QRect row = table->visualRect(table->model()->index(1, 1));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, row.center());
        QTRY_VERIFY_WITH_TIMEOUT(browser.selectedTrack().has_value(), 2000);
        QCOMPARE(browser.selectedTrack()->title, table->model()->index(1, 1).data().toString());
        QVERIFY(browser.step(-1) == 0);
        QVERIFY(browser.selectedTrack());
        QSignalSpy spy(&browser, &BrowserPage::loadRequested);
        browser.loadHighlighted();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0][0].value<DjayTrack>().title, browser.selectedTrack()->title);
        QCOMPARE(spy.takeFirst()[1].toInt(), -1);
        // Each deck's own button loads that deck; a playing deck's says why and loads nothing.
        browser.setDecks({}, {}, {2, 0, 1, 3}, {1});
        auto *two = browser.findChild<QAbstractButton *>(QStringLiteral("load2"));
        auto *three = browser.findChild<QAbstractButton *>(QStringLiteral("load3"));
        QVERIFY(two && three && three->x() < two->x());
        QTest::mouseClick(three, Qt::LeftButton);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0][1].toInt(), 2);
        QTest::mouseClick(two, Qt::LeftButton);
        browser.loadHighlighted(1);   // the controller's LOAD of a playing deck
        QCOMPARE(spy.count(), 1);
        browser.setDecks({}, {}, {0, 1}, {});
        QVERIFY(!three->isVisible() && two->isVisible());
        browser.setDecks({}, QStringLiteral("Demo decks don't load tracks"));
        browser.loadHighlighted();
        QCOMPARE(spy.count(), 1);
        browser.loadHighlighted(0);
        QCOMPARE(spy.count(), 1);
        // The USB tile is a list of sticks to choose from, whether or not one is plugged in; a push on an empty list opens nothing.
        for (auto *tile : browser.findChildren<QAbstractButton *>())
            if (tile->accessibleName() == QLatin1String("Browse by usb")) { tile->click(); break; }
        QVERIFY(browser.showsList());
        QVERIFY(!browser.enter());
        QCOMPARE(spy.count(), 1);
        browser.shutdown();
    }

    void timesAndLoopsReadAsOnTheDecks() {
        QCOMPARE(clockText(83.47), QStringLiteral("01:23.4"));
        QCOMPARE(clockText(83.47, false), QStringLiteral("01:23"));
        QCOMPARE(clockText(-3), QStringLiteral("00:00.0"));
        QCOMPARE(beatLabel(.25), QStringLiteral("1/4"));
        QCOMPARE(beatLabel(4.02), QStringLiteral("4"));
        QCOMPARE(beatLabel(3.5), QStringLiteral("3.5"));
    }
};

QTEST_MAIN(AppTests)
#include "app_tests.moc"
