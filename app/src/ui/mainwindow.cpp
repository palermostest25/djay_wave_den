#include "ui/mainwindow.h"

#include "app/diagnostics.h"
#include "app/install.h"
#include "app/session.h"
#include "core/clock.h"
#include "core/keys.h"
#include "host/brightness.h"
#include "host/djay.h"
#include "host/power.h"
#include "host/wifi.h"
#include "ui/browser.h"
#include "ui/canvas.h"
#include "ui/settings_page.h"
#include "ui/setup_guide.h"
#include "ui/widgets.h"
#include "ui/wifi_page.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QFutureWatcher>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QSlider>
#include <QStackedWidget>
#include <QSysInfo>
#include <QtConcurrent>
#include <QTime>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <functional>
#include <map>
#include <memory>
#include <cmath>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

Q_LOGGING_CATEGORY(lcWindow, "wave.window")

namespace wave {
namespace {

constexpr const char *kRepo = "https://github.com/palermostest25/djay_wave_den";

// A keyboard, drawn: Wave's toolbar font has no keyboard symbol.
QIcon keyboardIcon() {
    QPixmap pix(120, 80);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor ink("#f1f3f5");
    p.setPen(QPen(ink, 6));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(5, 5, 110, 70), 12, 12);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 7; ++col) p.drawRoundedRect(QRectF(17 + col * 13, 18 + row * 15, 8, 8), 2, 2);
    p.drawRoundedRect(QRectF(32, 51, 56, 9), 3, 3);  // the space bar
    p.end();
    return QIcon(pix);
}

// A sun, drawn: Wave's toolbar font has none.
QIcon sunIcon() {
    QPixmap pix(80, 80);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor ink("#f1f3f5");
    p.setPen(QPen(ink, 6, Qt::SolidLine, Qt::RoundCap));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(40, 40), 13, 13);
    for (int k = 0; k < 8; ++k) {
        const double a = k * M_PI / 4;
        p.drawLine(QPointF(40 + 22 * std::cos(a), 40 + 22 * std::sin(a)), QPointF(40 + 31 * std::cos(a), 40 + 31 * std::sin(a)));
    }
    p.end();
    return QIcon(pix);
}

// The booth dimmer: a black veil over the whole window that touches pass straight through.
class Dimmer : public QWidget {
public:
    Dimmer(QWidget *parent, std::function<double()> level) : QWidget(parent), level_(std::move(level)) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        parent->installEventFilter(this);
        refresh();
    }
    void refresh() {
        // Hidden at full brightness, so it costs nothing while it isn't wanted.
        setGeometry(parentWidget()->rect());
        setVisible(level_() < .999);
        raise();
        update();
    }
protected:
    bool eventFilter(QObject *, QEvent *e) override {
        if (e->type() == QEvent::Resize || e->type() == QEvent::ChildAdded) { setGeometry(parentWidget()->rect()); raise(); }
        return false;
    }
    void paintEvent(QPaintEvent *) override {
        const double level = level_();
        if (level < .999) QPainter(this).fillRect(rect(), QColor(0, 0, 0, int(std::lround(255 * (1 - std::max(.2, level))))));
    }
private:
    std::function<double()> level_;
};




// A black screen over everything, until a finger or a key.
class BlackScreen : public QWidget {
public:
    BlackScreen(QWidget *owner, std::function<void()> touched)
        : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint), touched_(std::move(touched)) {
        setCursor(Qt::BlankCursor);
        setAccessibleName(QStringLiteral("Black screen: touch to wake"));
    }
protected:
    void paintEvent(QPaintEvent *) override { QPainter(this).fillRect(rect(), Qt::black); }
    void mouseReleaseEvent(QMouseEvent *) override { touched_(); }
    void keyPressEvent(QKeyEvent *) override { touched_(); }
private:
    std::function<void()> touched_;
};

}  // namespace

QString screenKey(const QScreen *screen) {
    const QString serial = screen->serialNumber().trimmed();
    // Windows names screens by port (\\.\DISPLAY2): only fall back to it with no make or model.
    const bool named = !screen->manufacturer().isEmpty() || !screen->model().isEmpty();
    return QStringList{screen->manufacturer(), screen->model(), serial.isEmpty() ? (named ? QString() : screen->name()) : serial}.join('|');
}

MainWindow::MainWindow(Session *session, QWidget *parent)
    : QMainWindow(parent), session_(session), touch_(session->settings, [session] { session->save(); }) {
    setWindowTitle(QStringLiteral("djay Wave %1").arg(version()));
    setKeyNotation(session_->settings.text("key_notation"));
    setMinimumSize(640, 400);
    resize(1280, 800);
    startedAt_ = now();
    connect(qApp, &QGuiApplication::commitDataRequest, this, [this] { powering_ = true; });
    if (appliance()) {
        session_->settings.setFillDisplay(true);
        session_->settings.setView("always_on_top", true);
    }
    setWindowFlag(Qt::WindowStaysOnTopHint, session_->settings.flag("always_on_top"));
    root_ = new QWidget;
    setCentralWidget(root_);
    auto *layout = new QVBoxLayout(root_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // The toolbar: deck layout, the browser, djay itself; what Wave needs from the DJ; the time.
    toolbar_ = new QFrame;
    toolbar_->setObjectName("toolbar");
    auto *top = new QHBoxLayout(toolbar_);
    top->setContentsMargins(12, 7, 12, 7);
    top->setSpacing(8);
    count_ = new Segmented({{QStringLiteral("2 DECKS"), 2}, {QStringLiteral("4 DECKS"), 4}}, session_->settings.deckCount());
    connect(count_, &Segmented::changed, this, [this](const QVariant &v) { setCount(v.toInt()); });
    top->addWidget(count_);
    browseButton_ = toolbarButton(QStringLiteral("BROWSE"), [this] { browse(); });
    browseButton_->setAccessibleName(QStringLiteral("Browse djay's library"));
    top->addWidget(browseButton_);
    djayButton_ = toolbarButton(QStringLiteral("DJAY"), [this] { showDjay(); });
    djayButton_->setToolTip(QStringLiteral("djay itself, in front of Wave. Tap Wave to come back."));
    if (session_->demo()) djayButton_->hide();
    top->addWidget(djayButton_);
    restartButton_ = toolbarButton(QStringLiteral("RESTART DJAY"), [this] { restartDjay(); });
    restartButton_->setAccessibleName(QStringLiteral("Restart djay"));
    restartButton_->setToolTip(QStringLiteral("Close djay and start it again. Wave stays."));
    if (session_->demo()) restartButton_->hide();
    top->addWidget(restartButton_);
    keyboardButton_ = toolbarButton(QString(), [this] { toggleKeyboard(); });
    keyboardButton_->setIcon(keyboardIcon());
    keyboardButton_->setIconSize(QSize(30, 20));
    keyboardButton_->setAccessibleName(QStringLiteral("Keyboard"));
    keyboardButton_->setToolTip(QStringLiteral("Windows' touch keyboard (or its On-Screen Keyboard)"));
    keyboardButton_->hide();
    top->addWidget(keyboardButton_);
    top->addStretch();
    installButton_ = toolbarButton(QStringLiteral("INSTALL"), [this] { installWave(); });
    installButton_->setObjectName("install");
    installButton_->setToolTip(QStringLiteral("Install djay Wave in Program Files, with Start menu and desktop shortcuts"));
    top->addWidget(installButton_);
    installButton_->setVisible(install::offered());
    updateButton_ = toolbarButton(QStringLiteral("UPDATE"), [this] { offerUpdate(); });
    updateButton_->setObjectName("connect");
    updateButton_->hide();
    top->addWidget(updateButton_);
    status_ = new QLabel;
    status_->setObjectName("connection");
    status_->setTextFormat(Qt::RichText);
    status_->setMaximumWidth(510);
    top->addWidget(status_);
    battery_ = new QLabel;
    battery_->setObjectName("battery");
    battery_->setTextFormat(Qt::RichText);
    battery_->hide();
    top->addWidget(battery_);
    clock_ = new QLabel(QTime::currentTime().toString("HH:mm"));
    clock_->setObjectName("clock");
    top->addWidget(clock_);
    // Wi-Fi: a box has no taskbar, so its signal and its networks are here. Shown once Windows says there is Wi-Fi.
    wifiButton_ = toolbarButton(QString(), [this] { toggleWifi(); });
    wifiButton_->setIcon(wifiIcon(0, true));
    wifiButton_->setIconSize(QSize(28, 28));
    wifiButton_->setAccessibleName(QStringLiteral("Wi-Fi"));
    wifiButton_->setToolTip(QStringLiteral("Wi-Fi: the networks around, and joining one"));
    wifiButton_->hide();
    top->addWidget(wifiButton_);
    brightnessButton_ = toolbarButton(QString(), [this] { openBrightness(); });
    brightnessButton_->setIcon(sunIcon());
    brightnessButton_->setIconSize(QSize(28, 28));
    brightnessButton_->setAccessibleName(QStringLiteral("Brightness"));
    brightnessButton_->setToolTip(QStringLiteral("Screen brightness"));
    top->addWidget(brightnessButton_);
    settingsButton_ = toolbarButton(QStringLiteral("SETTINGS"), [this] { toggleSettings(); });
    top->addWidget(settingsButton_);
    minimiseButton_ = toolbarButton(QString(QChar(0x2013)), [this] { showMinimized(); });
    minimiseButton_->setAccessibleName(QStringLiteral("Minimise Wave"));
    minimiseButton_->setToolTip(QStringLiteral("Minimise Wave"));
    top->addWidget(minimiseButton_);
    closeButton_ = toolbarButton(QString(QChar(0x2715)), [this] { appliance() ? showPowerMenu() : void(close()); });
    closeButton_->setAccessibleName(appliance() ? QStringLiteral("Sleep, restart, shut down or leave") : QStringLiteral("Close Wave"));
    closeButton_->setToolTip(appliance() ? QStringLiteral("Sleep, restart, shut down or leave") : QStringLiteral("Close Wave"));
    top->addWidget(closeButton_);
    for (QLabel *l : {status_, battery_}) {
        l->setMinimumWidth(1);
        l->setSizePolicy(QSizePolicy::Preferred, l->sizePolicy().verticalPolicy());
    }
    keyboardButton_->setMinimumWidth(keyboardButton_->sizeHint().height());
    brightnessButton_->setMinimumWidth(brightnessButton_->sizeHint().height() + 12);
    wifiButton_->setMinimumWidth(brightnessButton_->sizeHint().height() + 12);
    wifiButton_->setSizePolicy(QSizePolicy::Fixed, wifiButton_->sizePolicy().verticalPolicy());
    brightnessButton_->setSizePolicy(QSizePolicy::Fixed, brightnessButton_->sizePolicy().verticalPolicy());
    for (QWidget *w : std::initializer_list<QWidget *>{count_, browseButton_, djayButton_, keyboardButton_, installButton_, updateButton_, clock_, settingsButton_})
        w->setSizePolicy(QSizePolicy::Fixed, w->sizePolicy().verticalPolicy());
    for (QPushButton *b : {minimiseButton_, closeButton_}) {
        b->setMinimumWidth(b->sizeHint().height());
        b->hide();  // shown while full screen (changeEvent)
    }
    layout->addWidget(toolbar_);

    // What the DJ should know is a short chip in the toolbar; tapping it says it in full. Nothing covers the decks.
    chip_ = new QPushButton;
    chip_->setObjectName("chip");
    chip_->setFocusPolicy(Qt::NoFocus);
    chip_->hide();
    connect(chip_, &QPushButton::clicked, this, [this] { openChip(); });
    top->insertWidget(top->indexOf(status_), chip_);
    bannerTimer_.setSingleShot(true);
    connect(&bannerTimer_, &QTimer::timeout, this, [this] { hideBanner(); });

    pages_ = new QStackedWidget;
    canvas_ = new Canvas(session_);
    connect(canvas_, &Canvas::settingsRequested, this, &MainWindow::toggleSettings);
    connect(canvas_, &Canvas::playerRequested, this, &MainWindow::openPlayer);
    connect(canvas_, &Canvas::zoomBy, this, &MainWindow::zoomBy);
    pages_->addWidget(canvas_);
    browser_ = new BrowserPage;
    browser_->setOpenOn(session_->settings.text("tap_to_open"));
    browser_->setKeyboard(session_->settings.text("keyboard"));
    connect(browser_, &BrowserPage::loadRequested, this, [this](const DjayTrack &t, int deck) {
        if (session_->loadTrack(t, deck)) reclaimUntil_ = now() + 4;  // djay comes forward to load it: Wave takes the screen back
    });
    connect(session_, &Session::loadStatus, browser_, &BrowserPage::showLoadStatus);
    connect(session_, &Session::loaded, this, [this](int deck) {   // the track is on its deck: back to the waveforms
        qCInfo(lcWindow) << "Loaded on deck" << deck + 1 << (pages_->currentWidget() == browser_ ? ": closing the browser" : "");
        if (pages_->currentWidget() != browser_) return;
        browser_->hideKeyboard();
        toggleBrowser();
    });
    connect(browser_, &BrowserPage::tracksRead, session_, &Session::setKnownTracks);
    connect(session_, &Session::notice, this, [this](const QString &message) { showBanner(message, "warn", {}, {}, 8000, "notice"); });
    connect(browser_, &BrowserPage::streamingRequested, this, &MainWindow::openStreaming);
    connect(session_, &Session::trackLoaded, this, [this] {
        syncLoadTargets();
        if (!streaming_ || !djayShown_) return;
        qCInfo(lcWindow) << "A track is on its deck: back from djay";   // picked from a streaming service: the waveforms
        leaveDjay();
        reclaimUntil_ = now() + 4;
        comeBack();
        grabController();
    });
    pages_->addWidget(browser_);
    settings_ = new SettingsPage(this);
    pages_->addWidget(settings_);
    wifi_ = session_->demo() ? std::make_shared<wifi::DemoBackend>() : host::wifi::system();
    if (wifi_) {
        wifiPage_ = new WifiPage(wifi_);
        connect(wifiPage_, &WifiPage::closeRequested, this, &MainWindow::toggleWifi);
        connect(wifiPage_, &WifiPage::statusChanged, this, &MainWindow::showWifi);
        connect(wifiPage_, &WifiPage::windowsSettingsRequested, this,
                [this](const QString &uri) { stepAway(QStringLiteral("Windows' location settings"), uri); });
        // Windows' administrator prompt must not open behind an always-on-top Wave.
        connect(wifiPage_, &WifiPage::adminPrompt, this,
                [this](bool showing) { setOnTop(!showing && session_->settings.flag("always_on_top")); });
        pages_->addWidget(wifiPage_);
        QTimer::singleShot(1500, this, &MainWindow::pollWifi);
    }
    layout->addWidget(pages_, 1);
    dimmer_ = new Dimmer(root_, [this] { const double d = session_->settings.number("dim"); return d > 0 ? d : 1.0; });

    // Frames only while something moves: a deck playing, a preview gliding, a long title scrolling.
    frameTimer_.setTimerType(Qt::PreciseTimer);
    connect(&frameTimer_, &QTimer::timeout, this, &MainWindow::frame);
    connect(session_, &Session::changed, this, [this] {
        if (!frameTimer_.isActive()) { canvas_->update(); paceFrames(); }
    });
    connect(session_, &Session::analysisChanged, canvas_, qOverload<>(&QWidget::update));
    connect(session_, &Session::statusChanged, this, &MainWindow::updateStatus);
    watchTimer_.setInterval(250);
    connect(&watchTimer_, &QTimer::timeout, this, &MainWindow::watch);
    watchTimer_.start();
    connect(&fieldTimer_, &QTimer::timeout, this, &MainWindow::watchKeyboard);
    connect(&keepAway_, &QTimer::timeout, this, [this] {   // BACK TO WAVE stays above what Windows opens meanwhile
        if (!steppedAway()) { keepAway_.stop(); return; }
        awayButton_->raise();
#ifdef Q_OS_WIN
        SetWindowPos(reinterpret_cast<HWND>(awayButton_->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif
    });
    clockTimer_.setInterval(1000);
    connect(&clockTimer_, &QTimer::timeout, this, &MainWindow::readouts);
    clockTimer_.start();
    screenTimer_.setInterval(1500);
    connect(&screenTimer_, &QTimer::timeout, this, &MainWindow::ensureDisplay);
    screenTimer_.start();
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(600);
    connect(&saveTimer_, &QTimer::timeout, this, &MainWindow::persist);

    // Updates: when Wave starts and every six hours; installing waits for the DJ, never during playback.
    connect(&updater_, &Updater::checked, this, [this](std::optional<Update> u, const QString &error) {
        const bool asked = checkAsked_;
        checkAsked_ = false;
        if (!error.isEmpty()) {
            if (asked) QMessageBox::information(this, QStringLiteral("Check for updates"), QStringLiteral("GitHub could not be reached: %1").arg(error));
            return;
        }
        update_ = u;
        updateButton_->setVisible(u.has_value());
        if (u) {
            updateButton_->setText(QStringLiteral("UPDATE %1").arg(u->version));
            updateButton_->setToolTip(QStringLiteral("djay Wave %1 is on GitHub").arg(u->version));
        }
        if (asked)
            QMessageBox::information(this, QStringLiteral("Check for updates"),
                                     u ? QStringLiteral("djay Wave %1 is ready: press UPDATE at the top.").arg(u->version)
                                       : QStringLiteral("djay Wave %1 is the latest version.").arg(version()));
    });
    connect(&updater_, &Updater::progress, this, [this](int percent) { updateButton_->setText(QStringLiteral("UPDATING %1%").arg(percent)); });
    connect(&updater_, &Updater::failed, this, [this](const QString &why) {
        updateButton_->setEnabled(true);
        if (update_) updateButton_->setText(QStringLiteral("UPDATE %1").arg(update_->version));
        QMessageBox::information(this, QStringLiteral("Update Wave"), QStringLiteral("Wave did not update, and is unchanged: %1").arg(why));
    });
    connect(&updater_, &Updater::ready, this, [this] {
        updating_ = true;
        updateButton_->setText(QStringLiteral("RESTARTING…"));
        close();
        QApplication::quit();
    });
    updateTimer_.setInterval(6 * 3600 * 1000);
    connect(&updateTimer_, &QTimer::timeout, this, [this] { checkForUpdate(false); });
    updateTimer_.start();
    QTimer::singleShot(5000, this, [this] { checkForUpdate(false); });

    if (!session_->demo()) {
        useController(new midi::Listener(this));
        midi_->setLearned(session_->settings.view("midi_learned").toJsonArray());
        midi_->setForce(session_->settings.flag("midi_force"));
        midi_->start();
        // A virtual controller for trying the controller's buttons without one (see Listener::listenVirtual).
        const QString virtualMap = qEnvironmentVariable("DJAY_WAVE_VIRTUAL_MIDI");
        if (!virtualMap.isEmpty()) midi_->listenVirtual(virtualMap);
        touch_.apply();
    }

    qApp->setStyleSheet(wave::styleSheet(session_->settings.number("settings_scale")));
    syncNav();
    updateStatus();
    for (const auto &[key, action] : std::vector<std::pair<QKeySequence, std::function<void()>>>{
             {QKeySequence(Qt::Key_F2), [this] { toggleSettings(); }}, {QKeySequence(Qt::Key_F11), [this] { toggleFullscreen(); }},
             {QKeySequence(Qt::Key_Escape), [this] { escape(); }}}) {
        auto *s = new QShortcut(key, this);
        connect(s, &QShortcut::activated, this, action);
    }
    for (const auto &[key, factor] : std::vector<std::pair<QString, double>>{{"+", .5}, {"=", .5}, {"-", 2}}) {
        auto *s = new QShortcut(QKeySequence(key), canvas_);
        s->setContext(Qt::WidgetWithChildrenShortcut);
        connect(s, &QShortcut::activated, this, [this, factor = factor] { zoomBy(factor); });
    }
    connect(qApp, &QGuiApplication::screenAdded, this, [this] { holdWindowed_ = false; settings_->refreshScreens(); ensureDisplay(); });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this] { settings_->refreshScreens(); ensureDisplay(); });
    QTimer::singleShot(0, this, &MainWindow::ensureDisplay);
    if (!session_->settingsError.isEmpty()) showBanner(session_->settingsError, "warn", {}, {}, 15000);
    qApp->installEventFilter(this);
}

MainWindow::~MainWindow() {
    if (midi_) midi_->stop();
}

QPushButton *MainWindow::toolbarButton(const QString &title, std::function<void()> action) {
    QPushButton *b = button(title);
    b->setFocusPolicy(Qt::NoFocus);
    connect(b, &QPushButton::clicked, this, action);
    return b;
}

// --- Frames --------------------------------------------------------------------------------------------

void MainWindow::frame() {
    const bool playing = session_->animating();
    if (!(playing || canvas_->needsFrames()) || pages_->currentWidget() != canvas_ || isMinimized()) {
        frameTimer_.stop();  // idle: no frames until something changes
        canvas_->update();
        return;
    }
    if (!playing) {  // only a long title scrolling or the end warning: the info bar alone, 20 times a second
        if (frameTimer_.interval() != 50) frameTimer_.setInterval(50);
        canvas_->frame(true);
        return;
    }
#ifdef Q_OS_WIN
    // Wake just before the refresh and let the compositor release the paint: one paint per refresh.
    DwmFlush();
#endif
    const double t = now();
    const bool info = t - infoAt_ >= .05;
    if (info) infoAt_ = t;
    canvas_->frame(info);
    paceFrames();
}

void MainWindow::paceFrames() {
    if (pages_->currentWidget() != canvas_ || isMinimized()) return;
    const bool playing = session_->animating();
    if (!(playing || canvas_->needsFrames())) return;
    QScreen *s = screen() ? screen() : QGuiApplication::primaryScreen();
    const double hz = std::clamp(std::min(session_->settings.number("refresh_hz"), s ? s->refreshRate() : 60.0), 20.0, 240.0);
#ifdef Q_OS_WIN
    const int interval = playing ? std::max(1, int(std::floor(1000 / hz)) - 4) : 50;
#else
    const int interval = playing ? std::max(1, int(std::lround(1000 / hz))) : 50;
#endif
    if (frameTimer_.interval() != interval) frameTimer_.setInterval(interval);
    if (!frameTimer_.isActive()) frameTimer_.start();
}

// --- Status ----------------------------------------------------------------------------------------------

QString MainWindow::pillText() const {
    QString colour, words;
    if (session_->demo()) { colour = "#8d96a0"; words = "DEMO"; }
    else if (!session_->listenError().isEmpty()) { colour = "#ff4d4d"; words = "OSC PORT BUSY"; }
    else if (session_->connected()) { colour = "#2fd16b"; words = "DJAY"; }
    else if (host::djayPid()) { colour = "#ff9f1a"; words = session_->everHeard() ? "DJAY QUIET" : "NO OSC FROM DJAY"; }
    else { colour = "#ff4d4d"; words = "DJAY OFF"; }
    return QStringLiteral("<span style=\"color:%1; font-size:20px;\">●</span>&nbsp;%2").arg(colour, words.toHtmlEscaped());
}

void MainWindow::updateStatus() {
    const QString pill = pillText();
    if (status_->text() != pill) status_->setText(pill);
    status_->setToolTip(session_->status());
    if (settings_) settings_->setStatus(session_->status());
}

void MainWindow::readouts() {
    clock_->setText(QTime::currentTime().toString("HH:mm"));
    if (++wifiTick_ % 10 == 0) pollWifi();
    updateStatus();
    const Settings &s = session_->settings;
    const auto b = s.flag("battery") ? battery() : std::nullopt;
    battery_->setVisible(b.has_value());
    if (!b) return;
    const QString colour = b->plugged ? "#2fd16b" : b->percent <= 20 ? "#ff4d4d" : b->percent <= 40 ? "#ff9f1a" : "#d9dde2";
    battery_->setText(QStringLiteral("<span style=\"color:%1\">%2 %3%</span>").arg(colour, b->plugged ? QStringLiteral("⚡") : QStringLiteral("▮")).arg(b->percent));
    if (plugged_ == true && !b->plugged) {
        showBanner(QStringLiteral("Running on battery: %1%. Check the charger.").arg(b->percent), "warn", {}, {}, 15000, "battery", QStringLiteral("BATTERY %1%").arg(b->percent));
        qCWarning(lcWindow) << "Charger unplugged at" << b->percent << "%";
    } else if (b->plugged && bannerKey_ == "battery") {
        hideBanner("battery");
    }
    if (!b->plugged && b->percent <= 15 && bannerKey_ != "battery")
        showBanner(QStringLiteral("Battery low: %1%. Plug in the charger.").arg(b->percent), "warn", {}, {}, 0, "battery", QStringLiteral("BATTERY %1%").arg(b->percent));
    plugged_ = b->plugged;
}

namespace {
// The two or three words on the chip, when the caller gave none.
QString briefFor(const QString &key, const QString &tone) {
    static const std::map<QString, QString> words{
        {"notice", "NOTICE"}, {"learn", "LEARNING"}, {"port", "OSC PORT"}, {"osc", "NOT LINKED"}, {"restart", "DECK INFO"},
        {"djay", "NO DJAY"}, {"monitor", "MONITOR"}, {"diagnostics", "GITHUB"}, {"restart-djay", "DJAY"}, {"power", "CLOSING"}};
    const auto it = words.find(key);
    if (it != words.end()) return it->second;
    return tone == QLatin1String("warn") ? QStringLiteral("WARNING") : QStringLiteral("NOTE");
}
}  // namespace

void MainWindow::showBanner(const QString &text, const QString &tone, const QString &action, std::function<void()> callback,
                            int timeoutMs, const QString &key, const QString &brief) {
    bannerKey_ = key;
    bannerText_ = text;
    bannerAction_ = action;
    bannerCallback_ = std::move(callback);
    chip_->setText(brief.isEmpty() ? briefFor(key, tone) : brief);
    chip_->setAccessibleName(text);
    chip_->setToolTip(text);
    mark(chip_, "tone", tone);
    chip_->show();
    if (chipText_) chipText_->setText(text);   // open already: it keeps up
    if (timeoutMs) bannerTimer_.start(timeoutMs);
    else bannerTimer_.stop();
}

void MainWindow::hideBanner(const QString &key) {
    if (key.isEmpty() || key == bannerKey_) {
        chip_->hide();
        if (chipBox_) chipBox_->close();
        bannerKey_.clear();
    }
}

// A popup opens behind an always-on-top Wave unless it is on top too.
static void popupOnTop(QWidget *popup, bool top) {
#ifdef Q_OS_WIN
    if (top) SetWindowPos(reinterpret_cast<HWND>(popup->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    Q_UNUSED(popup) Q_UNUSED(top)
#endif
}

void MainWindow::openBrightness() {
    // A big slider under its button. The screen's own backlight where Windows can set it (a Surface, a laptop, most
    // monitors); otherwise it dims Wave's own picture, as the booth dimmer does.
    auto *box = new QFrame(this, Qt::Popup);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName("chipBox");
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(22, 16, 22, 16);
    layout->setSpacing(10);
    auto *title = new QLabel(QStringLiteral("Brightness"));
    title->setStyleSheet(QStringLiteral("font-weight:700; font-size:18px;"));
    layout->addWidget(title);
    auto *row = new QHBoxLayout;
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(10, 100);
    slider->setFixedWidth(360);
    slider->setMinimumHeight(48);
    slider->setStyleSheet(QStringLiteral(
        "QSlider { background:transparent; }"
        "QSlider::groove:horizontal { height:10px; background:#2a2f36; border-radius:5px; }"
        "QSlider::sub-page:horizontal { background:#1a79eb; border-radius:5px; }"
        "QSlider::handle:horizontal { width:40px; height:40px; margin:-15px 0; border-radius:20px; background:#f1f3f5; }"));
    auto *percent = new QLabel;
    percent->setMinimumWidth(56);
    percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(slider);
    row->addWidget(percent);
    layout->addLayout(row);
    auto *note = new QLabel(QStringLiteral("Checking this screen…"));
    note->setStyleSheet(QStringLiteral("color:#9aa3ad; font-size:13px;"));
    layout->addWidget(note);
    const auto shown = [percent](int v) { percent->setText(QStringLiteral("%1%").arg(v)); };

    auto hardware = std::make_shared<bool>(false);
    // Every step of a drag goes to the screen at once; the brightness worker skips to the newest when the screen is
    // slower than the finger.
    connect(slider, &QSlider::valueChanged, box, [this, shown, hardware](int v) {
        shown(v);
        if (*hardware) host::brightness::write(quintptr(winId()), v);
        else { setView("dim", v / 100.0); saveTimer_.start(); }
    });
    // Until Windows has said, the slider is the software dimmer's.
    slider->setEnabled(false);
    shown(100);
    auto *watcher = new QFutureWatcher<int>(box);
    connect(watcher, &QFutureWatcherBase::finished, box, [watcher, slider, note, hardware, shown, this] {
        const int now = watcher->result();
        *hardware = now >= 0;
        slider->blockSignals(true);
        slider->setValue(*hardware ? std::max(10, now) : int(std::lround(std::clamp(session_->settings.number("dim"), .1, 1.0) * 100)));
        slider->blockSignals(false);
        shown(slider->value());
        slider->setEnabled(true);
        note->setText(*hardware ? QStringLiteral("The screen's own backlight.")
                                : QStringLiteral("This screen has no brightness control Windows can set, so this dims Wave's picture."));
        qCInfo(lcWindow) << "Brightness:" << (*hardware ? QStringLiteral("hardware %1%").arg(now) : QStringLiteral("software only"));
    });
    watcher->setFuture(host::brightness::read(quintptr(winId())));
    box->adjustSize();
    const QPoint under = brightnessButton_->mapToGlobal(QPoint(brightnessButton_->width() / 2, brightnessButton_->height() + 8));
    const QRect area = screen()->geometry();
    box->move(std::clamp(under.x() - box->width() / 2, area.left() + 8, area.right() - box->width() - 8), under.y());
    box->show();
    popupOnTop(box, onTop_);
}

void MainWindow::openPlayer(int deck) {
    // What a CDJ-3000 has on the player, set in djay for this deck: QUANTIZE and its beat value, MASTER TEMPO (djay's
    // key lock), the tempo range, BEAT JUMP, SLIP and the jog wheel's mode. djay's own state is shown and follows any
    // change made in djay or on the controller.
    if (!session_->bridgeConnected()) return;
    auto *box = new QFrame(this, Qt::Popup);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName("chipBox");
    auto *layout = new QGridLayout(box);
    layout->setContentsMargins(22, 16, 22, 18);
    layout->setHorizontalSpacing(16);
    layout->setVerticalSpacing(12);
    auto *title = new QLabel(QStringLiteral("DECK %1 · PLAYER").arg(deck + 1));
    title->setStyleSheet(QStringLiteral("font-weight:700; font-size:18px;"));
    layout->addWidget(title, 0, 0, 1, 2);

    const auto onOff = std::vector<std::pair<QString, QVariant>>{{QStringLiteral("OFF"), 0}, {QStringLiteral("ON"), 1}};
    struct Row { QLabel *label; Segmented *choice; };
    auto rows = std::make_shared<std::map<QString, Row>>();
    int at = 1;
    auto add = [&](const QString &key, const QString &name, const std::vector<std::pair<QString, QVariant>> &options,
                   std::function<void(const QVariant &)> chosen) {
        auto *label = new QLabel(name);
        label->setStyleSheet(QStringLiteral("color:#9aa3ad; font-size:14px; font-weight:600;"));
        auto *choice = new Segmented(options, options.front().second);
        choice->setMinimumHeight(52);
        connect(choice, &Segmented::changed, box, std::move(chosen));
        layout->addWidget(label, at, 0);
        layout->addWidget(choice, at, 1);
        ++at;
        (*rows)[key] = {label, choice};
    };
    add(QStringLiteral("quantize"), QStringLiteral("QUANTIZE"),
        {{QStringLiteral("OFF"), 0.0}, {QStringLiteral("1/8"), .125}, {QStringLiteral("1/4"), .25}, {QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1.0}},
        [this, deck](const QVariant &v) {
            if (v.toDouble() > 0) session_->setPlayer(deck, QStringLiteral("qbeats"), v.toDouble());
            session_->setPlayer(deck, QStringLiteral("quantize"), v.toDouble() > 0 ? 1 : 0);
        });
    add(QStringLiteral("keylock"), QStringLiteral("MASTER TEMPO"), onOff,
        [this, deck](const QVariant &v) { session_->setPlayer(deck, QStringLiteral("keylock"), v.toInt()); });
    std::vector<std::pair<QString, QVariant>> ranges;
    for (double r : session_->flags(deck).player.ranges)
        ranges.emplace_back(r >= .99 ? QStringLiteral("WIDE") : QStringLiteral("±%1").arg(r * 100, 0, 'g', 3), r);
    if (!ranges.empty())
        add(QStringLiteral("range"), QStringLiteral("TEMPO RANGE\n(every deck)"), ranges,
            [this, deck](const QVariant &v) { session_->setPlayer(deck, QStringLiteral("range"), v.toDouble()); });
    add(QStringLiteral("jump"), QStringLiteral("BEAT JUMP"),
        {{QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1.0}, {QStringLiteral("2"), 2.0}, {QStringLiteral("4"), 4.0},
         {QStringLiteral("8"), 8.0}, {QStringLiteral("16"), 16.0}, {QStringLiteral("32"), 32.0}},
        [this, deck](const QVariant &v) { session_->setPlayer(deck, QStringLiteral("jump"), v.toDouble()); });
    add(QStringLiteral("slip"), QStringLiteral("SLIP"), onOff,
        [this, deck](const QVariant &v) { session_->setPlayer(deck, QStringLiteral("slip"), v.toInt()); });
    add(QStringLiteral("vinyl"), QStringLiteral("JOG MODE"), {{QStringLiteral("VINYL"), 1}, {QStringLiteral("CDJ"), 0}},
        [this, deck](const QVariant &v) { session_->setPlayer(deck, QStringLiteral("vinyl"), v.toInt()); });

    // djay's state into the rows (quietly), and rows djay doesn't have hidden.
    auto refresh = [this, deck, rows] {
        const PlayerSettings &p = session_->flags(deck).player;
        const auto set = [&](const QString &key, bool known, const QVariant &value) {
            const auto it = rows->find(key);
            if (it == rows->end()) return;
            it->second.label->setVisible(known);
            it->second.choice->setVisible(known);
            if (known) it->second.choice->setValue(value);
        };
        set(QStringLiteral("quantize"), p.quantize >= 0, p.quantize == 1 ? std::max(.125, p.quantizeBeats) : 0.0);
        set(QStringLiteral("keylock"), p.keyLock >= 0, p.keyLock);
        set(QStringLiteral("range"), p.range > 0, p.range);
        set(QStringLiteral("jump"), p.jumpBeats >= 0, p.jumpBeats);   // 0 until djay's length is first chosen
        set(QStringLiteral("slip"), p.slip >= 0, p.slip);
        set(QStringLiteral("vinyl"), p.vinyl >= 0, p.vinyl);
    };
    refresh();
    connect(session_, &Session::changed, box, refresh);
    box->adjustSize();
    const QRect area = screen()->geometry();
    box->move(area.center().x() - box->width() / 2, std::max(area.top() + 60, area.center().y() - box->height() / 2));
    box->show();
    popupOnTop(box, onTop_);
}

void MainWindow::openChip() {
    // The whole message under its chip; a tap anywhere else puts it away.
    auto *box = new QFrame(this, Qt::Popup);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setObjectName("chipBox");
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(18, 14, 18, 14);
    layout->setSpacing(12);
    auto *text = new QLabel(bannerText_);
    text->setWordWrap(true);
    text->setFixedWidth(420);
    layout->addWidget(text);
    auto *row = new QHBoxLayout;
    row->addStretch();
    layout->addLayout(row);
    const auto add = [&](const QString &title) {
        auto *b = new QPushButton(title);
        b->setMinimumSize(120, 44);
        row->addWidget(b);
        return b;
    };
    if (!bannerAction_.isEmpty())
        connect(add(bannerAction_), &QPushButton::clicked, box, [this, box, run = bannerCallback_] {
            box->close();
            if (run) run();
        });
    connect(add(QStringLiteral("DISMISS")), &QPushButton::clicked, box, [this, box] {
        box->close();
        hideBanner();
    });
    chipBox_ = box;
    chipText_ = text;
    box->adjustSize();
    const QPoint under = chip_->mapToGlobal(QPoint(chip_->width() / 2, chip_->height() + 8));
    const QRect area = screen()->geometry();
    box->move(std::clamp(under.x() - box->width() / 2, area.left() + 8, area.right() - box->width() - 8), under.y());
    box->show();
    popupOnTop(box, onTop_);
}

// --- Navigation ------------------------------------------------------------------------------------------

void MainWindow::syncNav() {
    mark(browseButton_, "selected", pages_->currentWidget() == browser_);
    if (wifiButton_) mark(wifiButton_, "selected", wifiPage_ && pages_->currentWidget() == wifiPage_);
    mark(djayButton_, "selected", djayShown_);
    mark(settingsButton_, "selected", pages_->currentWidget() == settings_);
#ifdef Q_OS_WIN
    if (keyboardButton_) keyboardButton_->setVisible(!session_->demo() && session_->settings.text("keyboard") == QLatin1String("windows"));
#endif
}

void MainWindow::toggleSettings() {
    const bool opening = pages_->currentWidget() != settings_;
    pages_->setCurrentWidget(opening ? static_cast<QWidget *>(settings_) : canvas_);
    syncNav();
    if (opening) settings_->refresh();
    else { canvas_->setFocus(); canvas_->update(); paceFrames(); }
}

void MainWindow::toggleWifi() {
    if (!wifiPage_) return;
    const bool opening = pages_->currentWidget() != wifiPage_;
    qCInfo(lcWindow) << (opening ? "Opening" : "Closing") << "WI-FI";
    pages_->setCurrentWidget(opening ? static_cast<QWidget *>(wifiPage_) : canvas_);
    syncNav();
    if (!opening) { canvas_->setFocus(); canvas_->update(); paceFrames(); }
}

void MainWindow::pollWifi() {
    // Off the GUI thread: Windows' Wi-Fi service can be slow to answer. Not while the page asks for itself.
    if (!wifi_ || wifiPolling_ || (wifiPage_ && wifiPage_->isVisible())) return;
    wifiPolling_ = true;
    auto *watcher = new QFutureWatcher<wifi::Status>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        wifiPolling_ = false;
        showWifi(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([backend = wifi_] { return backend->status(false); }));
}

void MainWindow::showWifi(const wifi::Status &s) {
    if (!wifiButton_) return;
    wifiButton_->setVisible(s.available);
    const bool on = !s.connected.isEmpty() || s.online;
    const int iconBars = !on ? 0 : s.signal > 0 ? std::max(1, wifi::bars(s.signal)) : 3;
    wifiButton_->setIcon(wifiIcon(iconBars, !on));
    wifiButton_->setToolTip(!s.connected.isEmpty() ? QStringLiteral("Wi-Fi: %1").arg(s.connected)
                            : s.online             ? QStringLiteral("Wi-Fi: connected")
                                                   : QStringLiteral("Wi-Fi: not connected"));
    wifiButton_->setAccessibleName(!s.connected.isEmpty() ? QStringLiteral("Wi-Fi, connected to %1").arg(s.connected)
                                   : s.online             ? QStringLiteral("Wi-Fi, connected")
                                                          : QStringLiteral("Wi-Fi, not connected"));
}

void MainWindow::showPage(const QString &name) {
    if (name == QLatin1String("wifi")) { if (wifiPage_ && pages_->currentWidget() != wifiPage_) toggleWifi(); return; }
    if (name == QLatin1String("browser")) { if (pages_->currentWidget() != browser_) toggleBrowser(); return; }
    if (name == QLatin1String("guide")) { openGuide(); return; }
    if (pages_->currentWidget() != settings_) toggleSettings();
    if (name != QLatin1String("settings")) settings_->openPage(name.toUpper());
}

void MainWindow::browse(bool byKnob) {
    qCInfo(lcWindow) << (byKnob ? "VIEW" : "BROWSE") << ":" << (pages_->currentWidget() != browser_ ? "opening" : "closing") << "the browser";
    toggleBrowser(byKnob);
}

void MainWindow::toggleBrowser(bool byKnob) {
    const bool opening = pages_->currentWidget() != browser_;
    pages_->setCurrentWidget(opening ? static_cast<QWidget *>(browser_) : canvas_);
    syncNav();
    if (opening && byKnob) browser_->focusForKnob();
    else if (!opening) { canvas_->update(); paceFrames(); }
    if (opening) {
        syncLoadTargets();
        browser_->reload();  // djay may have added tracks since
    }
}

void MainWindow::escape() {
    if (pages_->currentWidget() == browser_) {
        if (browser_->keyboardShown()) browser_->hideKeyboard();
        else if (!browser_->goBack()) toggleBrowser();
    } else if (pages_->currentWidget() == settings_) {
        toggleSettings();
    } else if (wifiPage_ && pages_->currentWidget() == wifiPage_) {
        if (wifiPage_->keyboardShown()) wifiPage_->hideKeyboard();
        else toggleWifi();
    } else if (isFullScreen()) {
        toggleFullscreen();
    }
}

void MainWindow::showDjay() {
    // djay in front, for anything only it can do (its settings, its streaming services). A tap on Wave brings Wave back.
    // Off the top first: dropping it afterwards would put Wave back above djay.
    djayShown_ = true;
    setOnTop(false);
    const QString why = host::openInDjay();
    if (!why.isEmpty()) {
        djayShown_ = false;
        setOnTop(session_->settings.flag("always_on_top"));
        showBanner(why, "warn", {}, {}, 8000);
        return;
    }
    syncNav();
    showDjayButtons(true);
    allowKeyboard();
    grabController();
    qCInfo(lcWindow) << "djay shown";
}

void MainWindow::openStreaming(const QString &source) {
    const QString name = source == QLatin1String("spotify") ? QStringLiteral("Spotify") : QStringLiteral("Beatport");
    if (!session_->showSource(QStringLiteral("back"))) {   // harmless, and says whether djay can be asked at all
        showBanner(session_->bridgeConnected() ? QStringLiteral("Close djay completely and open it again, then %1 can be opened from here.").arg(name)
                                               : QStringLiteral("djay isn't connected yet: %1 opens inside djay.").arg(name),
                   "warn", {}, {}, 8000);
        return;
    }
    if (pages_->currentWidget() == browser_) {   // back from djay, Wave is on its waveforms
        browser_->hideKeyboard();
        toggleBrowser();
    }
    showDjay();
    if (!djayShown_) return;
    streaming_ = session_->showSource(source);
    qCInfo(lcWindow) << "djay shown on" << name;
}

void MainWindow::showDjayButtons(bool on) {
    // djay fills the screen, so Wave leaves two buttons of itself on top: WAVE in the place of DJAY and KEYBOARD beside
    // it, where djay's top bar is empty. A touch screen needs no taskbar or keys to get back, or to type.
    if (!on) {
        if (backButton_) backButton_->hide();
        if (djayKeyboardButton_) djayKeyboardButton_->hide();
        return;
    }
    if (!backButton_) {
        const auto make = [this](const QString &text, Qt::WindowFlags more) {
            auto *b = new QPushButton(text);   // no parent: showing it must not bring Wave up too
            connect(this, &QObject::destroyed, b, &QObject::deleteLater);
            b->setAttribute(Qt::WA_ShowWithoutActivating);
            b->setAttribute(Qt::WA_TranslucentBackground);   // or the window's square corners show around the rounded button
            b->setAttribute(Qt::WA_QuitOnClose, false);
            b->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | more);
            b->setFocusPolicy(Qt::NoFocus);
            return b;
        };
        // The two halves of one control, in Wave's own colours: dark enough to stand out on a white sign-in page too.
        const QString half = QStringLiteral("QPushButton { color: white; padding: 0; font-weight: 700; font-size: 14px; "
                                            "border: 2px solid #1a79eb; %1 } QPushButton:pressed { background: #2b87f3; }");
        backButton_ = make(QStringLiteral("\u2039  WAVE"), {});
        backButton_->setAccessibleName(QStringLiteral("WAVE"));
        backButton_->setStyleSheet(half.arg(QStringLiteral("background: #1a79eb; border-top-left-radius: 11px; border-bottom-left-radius: 11px;")));
        connect(backButton_, &QPushButton::clicked, this, [this] {
            qCInfo(lcWindow) << "WAVE : back from djay";
            leaveDjay();
            comeBack();
            grabController();
        });
        // Never takes the focus: what is typed goes to the field tapped in djay.
        djayKeyboardButton_ = make(QStringLiteral("\u2328  KEYBOARD"), Qt::WindowDoesNotAcceptFocus);
        djayKeyboardButton_->setAccessibleName(QStringLiteral("KEYBOARD"));
        djayKeyboardButton_->setStyleSheet(half.arg(QStringLiteral("background: #14161a; border-top-right-radius: 11px; border-bottom-right-radius: 11px;")));
#ifdef Q_OS_WIN
        // Said to Windows too, so that a finger's tap leaves djay in front as a mouse's click does.
        const HWND hwnd = reinterpret_cast<HWND>(djayKeyboardButton_->winId());
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
#endif
        connect(djayKeyboardButton_, &QPushButton::clicked, this, [this] { toggleDjayKeyboard(); });
    }
    const QRect place(djayButton_->mapToGlobal(QPoint(0, 0)), djayButton_->size());
    backButton_->setGeometry(place);
    djayKeyboardButton_->setGeometry(place.right() + 1, place.top(), 132, place.height());
    for (QPushButton *b : {backButton_, djayKeyboardButton_}) {
        b->show();
        b->raise();
    }
}

void MainWindow::leaveDjay() {
    djayShown_ = false;
    showDjayButtons(false);
    closeDjayKeyboard();
    if (streaming_) session_->showSource(QStringLiteral("back"));
    streaming_ = false;
    syncNav();
}

void MainWindow::toggleDjayKeyboard() {
    if (touch::windowsKeyboardShown() || touch::onScreenKeyboardShown()) {
        qCInfo(lcWindow) << "KEYBOARD over djay: away";
        djayKeyboard_ = false;
        touch::hideKeyboards();   // up, however it came
        return;
    }
    qCInfo(lcWindow) << "KEYBOARD over djay: up";
    allowKeyboard();
    raiseKeyboard();
}

void MainWindow::allowKeyboard() {
    // Off while Wave has its own keyboard (touch::Guard). Anywhere else (djay, a sign-in page, the Store) the DJ types
    // with Windows': allowed "always", and brought up here too, as Windows doesn't do it for every tap.
    if (!touch::available() || touchModeBefore_) return;
    touchModeBefore_ = touch::mode();
    if (*touchModeBefore_ != touch::kAlways) touch::setMode(touch::kAlways);
    fieldSeen_.clear();
}

void MainWindow::watchKeyboard() {
    const auto other = touch::otherProgramInFront();
    if (!other) return;
    if (!*other) {   // Wave is in front again
        if (touchModeBefore_) closeDjayKeyboard();
        return;
    }
    allowKeyboard();   // djay, the desktop, a browser, the Store: whatever is in front that isn't Wave
    const QString field = touch::focusedTextField(quintptr(winId()));
    const bool fresh = !field.isEmpty() && field != fieldSeen_;
    fieldSeen_ = field;
    if (!fresh || touch::windowsKeyboardShown() || touch::onScreenKeyboardShown()) return;
    qCInfo(lcWindow) << "A text box has the cursor: keyboard up";
    raiseKeyboard();
}

void MainWindow::raiseKeyboard() {
    djayKeyboard_ = true;
    touch::showWindowsKeyboard();
    QTimer::singleShot(1500, this, [this] {
        if (!djayKeyboard_ || !touchModeBefore_) return;   // back in Wave meanwhile
        const bool touchUp = touch::windowsKeyboardShown(), screenUp = touch::onScreenKeyboardShown();
        qCInfo(lcWindow) << "Keyboard:" << (touchUp ? "Windows' touch keyboard is up" : screenUp ? "the On-Screen Keyboard is up"
                                              : "the touch keyboard did not come up: starting the On-Screen Keyboard");
        if (!touchUp && !screenUp) touch::showOnScreenKeyboard();
    });
}

void MainWindow::closeDjayKeyboard() {
    if (djayKeyboard_ || touchModeBefore_) touch::hideKeyboards();
    djayKeyboard_ = false;
    if (touchModeBefore_) touch::setMode(*touchModeBefore_);
    touchModeBefore_.reset();
}

void MainWindow::comeBack() {
    if (isMinimized()) showNormal();
    if (session_->settings.fillDisplay()) ensureDisplay();
    raise();
    activateWindow();
    host::reclaimForeground(quintptr(winId()));
    setOnTop(session_->settings.flag("always_on_top"));
}

// --- The controller ----------------------------------------------------------------------------------------

void MainWindow::useController(midi::Listener *listener) {
    midi_ = listener;
    connect(midi_, &midi::Listener::controller, this, &MainWindow::onController, Qt::QueuedConnection);
    connect(session_, &Session::controlsViaDjay, midi_, &midi::Listener::setViaDjay);
    connect(session_, &Session::controllerEvents, midi_, &midi::Listener::fromDjay);
    connect(midi_, &midi::Listener::heard, this, [this](int status, int data1, int value) {
        if (!learning_) return;
        const midi::Kind kind = *learning_;
        learning_.reset();
        midi_->setLearning(false);
        QJsonArray learned = session_->settings.view("midi_learned").toJsonArray();
        for (int i = learned.size() - 1; i >= 0; --i) {  // the same control learned again: its new job replaces the old
            const QJsonObject o = learned[i].toObject();
            if (o.value("status").toInt() == status && o.value("data1").toInt() == data1) learned.removeAt(i);
        }
        learned.append(midi::learnedEntry(kind, status, data1, learningDeck_));
        session_->settings.setView("midi_learned", learned.toVariantList());
        persist();
        midi_->setLearned(learned);
        qCInfo(lcWindow) << "Learned" << midi::kindName(kind) << "as" << Qt::hex << status << data1 << "(value" << value << ")";
        showBanner(QStringLiteral("Learned: %1").arg(midi::kindName(kind).toUpper() + (learningDeck_ < 0 ? QString() : QStringLiteral(" %1").arg(learningDeck_ + 1))),
                   "info", {}, {}, 4000, "learn");
        if (settings_) settings_->refresh();
    }, Qt::QueuedConnection);
}

void MainWindow::learn(midi::Kind kind, int deck) {
    if (!midi_) return;
    learning_ = kind;
    learningDeck_ = deck;
    midi_->setLearning(true);
    showBanner(QStringLiteral("%1 the controller's %2 now").arg(kind == midi::Kind::Browse ? QStringLiteral("Turn") : QStringLiteral("Press"),
                                                                 midi::kindName(kind).toUpper() + (deck < 0 ? QString() : QStringLiteral(" %1").arg(deck + 1))),
               "info", QStringLiteral("CANCEL"), [this] {
                   learning_.reset();
                   if (midi_) midi_->setLearning(false);
                   hideBanner("learn");
               }, 20000, "learn");
}

void MainWindow::clearLearned() {
    session_->settings.setView("midi_learned", QVariantList());
    persist();
    if (midi_) midi_->setLearned({});
    if (settings_) settings_->refresh();
}

QString MainWindow::learnedSummary() const {
    const QJsonArray learned = session_->settings.view("midi_learned").toJsonArray();
    if (learned.isEmpty()) return QStringLiteral("Nothing learned yet.");
    QStringList parts;
    for (const QJsonValue &v : learned) parts << v.toObject().value("kind").toString().toUpper();
    return QStringLiteral("Learned: %1").arg(parts.join(", "));
}

void MainWindow::onController(midi::Kind kind, int value, int deck) {
    idle_.touched(now());
    const Settings &s = session_->settings;
    if (kind == midi::Kind::SamplerZoom) {
        if (s.flag("sampler_zoom")) {
            session_->knobZoom(value, s.flag("sampler_zoom_reverse"));
            canvas_->update();
        }
        return;
    }
    if (kind == midi::Kind::Zoom) {
        zoomBy(std::pow(2.0, -value / 4.0));
        return;
    }
    if (!controllerSeen_) {
        controllerSeen_ = true;
        qCInfo(lcWindow) << "The browse controls are read from the controller";
    }
    if (kind != midi::Kind::Browse)
        qCInfo(lcWindow) << "Controller:" << midi::kindName(kind) << (deck < 0 ? QString() : QStringLiteral("deck %1").arg(deck + 1));
    if (kind == midi::Kind::View) {
        browse(true);
        return;
    }
    if (pages_->currentWidget() != browser_) {
        // The knob turned or pushed on the waveforms: the browser opens, as a deck's does.
        if (pages_->currentWidget() == canvas_ && (kind == midi::Kind::Browse || kind == midi::Kind::Press)) toggleBrowser(true);
        return;
    }
    if (kind == midi::Kind::Browse) {
        const int row = browser_->step(value);
        qCInfo(lcWindow) << "Controller: browse" << value << "-> row" << row << (browser_->selectedTrack() ? browser_->selectedTrack()->title : QString());
    } else if (kind == midi::Kind::Press) {
        if (browser_->showsList()) browser_->enter();
        else browser_->loadHighlighted(deck);
    } else if (kind == midi::Kind::Load) {   // LOAD opens a folder too: "Load, or open a folder"
        if (!browser_->enter()) browser_->loadHighlighted(deck);
    } else if (kind == midi::Kind::Back && !browser_->goBack()) {
        toggleBrowser();
    }
}

void MainWindow::syncLoadTargets() {
    std::map<int, QString> loaded;
    for (int i = 0; i < 4; ++i) loaded[i] = session_->deck(i).meta.id;
    std::set<int> playing;
    for (int i = 0; i < 4; ++i) if (session_->playing(i)) playing.insert(i);
    browser_->setDecks(loaded, session_->loadUnavailable(), session_->order(), playing);
    // The deck to mix from: the playing master, else a playing deck, else the master or any loaded one.
    int from = -1, best = 0, key = -1;
    for (int i = 0; i < 4; ++i) {
        const auto &status = session_->deck(i).status;
        if (!status || !status->loaded) continue;
        const int k = status->key >= 0 ? status->key : status->songKey;   // as it sounds now
        const bool master = session_->flags(i).master;
        const int rank = session_->playing(i) ? (master ? 4 : 3) : master ? 2 : 1;
        if (k >= 0 && rank > best) { from = i; best = rank; key = k; }
    }
    browser_->setMatchKey(key, from);
}

QString MainWindow::controllerSummary() const {
    if (!midi_) return QStringLiteral("Wave can't read the controller here.");
    const QString status = midi_->status();
    const bool viaDjay = midi_->viaDjay();
    const QStringList inputs = viaDjay ? QStringList() : midi_->inputs(), mapped = viaDjay ? QStringList() : midi_->controllers();
    QStringList parts;
    if (!inputs.isEmpty()) parts << QStringLiteral("MIDI inputs: %1.").arg(inputs.join(", "));
    if (!mapped.isEmpty()) parts << QStringLiteral("Rekordbox's map for %1.").arg(mapped.join(", "));
    parts << learnedSummary();
    if (controllerSeen_) parts << QStringLiteral("Wave has heard from it.");
    if (!status.isEmpty()) parts << status;
    return parts.join(' ');
}

// --- djay --------------------------------------------------------------------------------------------------

void MainWindow::grabController() {
    // The browse knob and LOAD are Wave's while it is in front; with djay shown, or Wave away, they are djay's again.
    if (!midi_) return;
    session_->grabController(djayShown_ || isMinimized() || !isVisible() ? 0 : midi_->wantsEveryMessage() ? 2 : 1);
}

void MainWindow::rest() {
    // The screen stays on, and Windows awake, through a set. Left alone with nothing playing for the minutes in
    // Settings, Wave blacks the screen and puts the computer to sleep itself (djay's open audio holds Windows up).
    const double t = now();
    const bool woke = t - restTick_ > 5;
    restTick_ = t;
    bool touched = woke || updating_ || closingDjay_;
    if (const uint32_t input = host::power::lastInput(); input != lastInput_) {
        lastInput_ = input;
        touched = true;
    }
    bool deck = false;   // a deck playing or moved: a cue, a jog wheel on a stopped one
    for (int i = 0; i < 4; ++i) {
        const double at = session_->position(i).value_or(-1);
        if (std::abs(at - restPositions_[size_t(i)]) > .05) deck = true;
        restPositions_[size_t(i)] = at;
        deck = deck || session_->playing(i);
    }
    if (deck) blackScreen(false);
    if (touched || deck) idle_.touched(t);
    const IdleRest::Now state = idle_.at(t, session_->settings.number("sleep_minutes"));
    const bool black = black_ && black_->isVisible();
    if ((state.stayAwake && !black) != awake_) {
        awake_ = state.stayAwake && !black;
        keepAwake(awake_);
        qCInfo(lcWindow) << (awake_ ? "Keeping the screen awake" : "Letting the computer rest");
    }
    // On the DJ account Wave is the computer's screen, whatever is in front. Elsewhere, in another program, Windows'
    // own timers decide.
    const bool onStage = appliance() || isActiveWindow() || djayShown_;
    if (state.warnSeconds && onStage && !black)
        showBanner(QStringLiteral("Nothing is playing: going to sleep in %1 s. Touch the screen to stay awake.").arg(state.warnSeconds),
                   "warn", {}, {}, 0, "sleep", QStringLiteral("SLEEP %1").arg(state.warnSeconds));
    else if (bannerKey_ == QLatin1String("sleep"))
        hideBanner("sleep");
    if (state.sleep && onStage) {
        qCInfo(lcWindow) << "Nothing playing, nothing touched: black screen, then sleep";
        persist();
        blackScreen(true);
        QTimer::singleShot(700, this, [this] {
            if (!black_ || !black_->isVisible()) return;   // touched meanwhile
            const double before = now();
            if (qEnvironmentVariableIsSet("DJAY_WAVE_NO_SLEEP")) { qCInfo(lcWindow) << "(not sleeping: DJAY_WAVE_NO_SLEEP)"; return; }
            if (const QString why = host::power::sleep(); !why.isEmpty()) qCWarning(lcWindow) << "Didn't sleep:" << why;
            if (now() - before > 5) blackScreen(false);   // it slept, and this is the morning after
        });
    }
}

void MainWindow::blackScreen(bool on) {
    // Black until touched, so the screen is dark even where Windows won't sleep.
    if (!on) {
        if (!black_ || !black_->isVisible()) return;
        black_->hide();
        idle_.touched(now());
        if (!djayShown_) { raise(); activateWindow(); }
        return;
    }
    if (!black_) black_ = new BlackScreen(this, [this] { blackScreen(false); });
    black_->setGeometry(screen()->geometry());
    black_->show();
    black_->raise();
    black_->activateWindow();
}

void MainWindow::watch() {
    if (session_->demo()) return;
    rest();
    grabController();
    const double t = now();
    // Back in front after djay took the screen to load a track.
    if (t < reclaimUntil_ && !isActiveWindow() && !djayShown_) comeBack();
    const uint32_t pid = host::djayPid();
    if (!pid && djayShown_) {   // djay was closed from its own window: nothing to stand in front of
        leaveDjay();
        comeBack();
    }
    // djay started with Wave, once, a moment after Wave is up.
    if (!pid && session_->settings.flag("start_djay") && djayStartedAt_ == 0 && t - startedAt_ > 2 && host::djayInstalled()) {
        djayStartedAt_ = t;
        qCInfo(lcWindow) << "Starting djay";
        const QString why = host::openInDjay();
        if (!why.isEmpty()) showBanner(why, "warn", {}, {}, 10000, "djay");
        else reclaimUntil_ = t + 12;  // djay's window opens over Wave: Wave comes back in front
    }
    // What Wave needs from the DJ, one thing at a time.
    if (!session_->listenError().isEmpty()) {
        if (bannerKey_ != "port")
            showBanner(session_->listenError() + QStringLiteral(". Choose another port in Settings › DJAY (and the same in djay)."), "warn",
                       QStringLiteral("SETTINGS"), [this] { showPage(QStringLiteral("DJAY")); }, 0, "port");
    } else if (pid && !session_->everHeard() && t - startedAt_ > 20 && (!djayStartedAt_ || t - djayStartedAt_ > 30)) {
        if (bannerKey_.isEmpty())
            showBanner(QStringLiteral("Wave isn't connected to djay yet. Finish djay's welcome screens; if this stays, close djay completely "
                                      "and open it again. (Nothing needs setting up in djay.)"), "warn", {}, {}, 0, "osc");
    } else if (bannerKey_ == "osc" && session_->everHeard()) {
        hideBanner("osc");
    }
    if (const auto missing = session_->decksWithoutSong(); !missing.empty() && !restartHinted_ && t - startedAt_ > 4) {
        restartHinted_ = true;
        QStringList decks;
        for (int d : missing) decks << QString::number(d + 1);
        qCInfo(lcWindow) << "Decks playing without a song from djay:" << decks;
        showBanner(QStringLiteral("djay tells Wave what is loaded only when it changes. For deck %1: in djay's Settings › OSC press Restart, or load the track again.")
                       .arg(decks.join(", ")), "warn", {}, {}, 30000, "restart");
    }
    if (pages_->currentWidget() == browser_) syncLoadTargets();
}

// --- Settings changes --------------------------------------------------------------------------------------

void MainWindow::persist() { session_->save(); }

void MainWindow::setView(const QString &key, const QVariant &value) {
    session_->settings.setView(key, value);
    if (key == "zoom_beats") session_->endKnobZoom();
    if (key == "sleep_minutes") idle_.touched(now());
    if (key == "tap_to_open") browser_->setOpenOn(value.toString());
    if (key == "keyboard") { browser_->setKeyboard(value.toString()); touch_.apply(); syncNav(); }
    if (key == "touch_keyboard_off") touch_.apply();
    if ((key == "keyboard" || key == "touch_keyboard_off") && settings_) settings_->refresh();
    if (key == "dim") static_cast<Dimmer *>(dimmer_)->refresh();
    if (key == "always_on_top") setOnTop(value.toBool());
    if (key == "midi_force" && midi_) midi_->setForce(value.toBool());
    if (key == "waveform_source" || key == "waveform_colours") session_->refreshWaveforms();
    if (key == "key_notation") {
        setKeyNotation(value.toString());
        for (QWidget *w : browser_->findChildren<QWidget *>()) w->update();
    }
    canvas_->update();
    persist();
}

void MainWindow::setCount(int count) {
    session_->settings.setDeckCount(count);
    count_->setValue(count);
    canvas_->update();
    persist();
    if (settings_) settings_->refresh();
}

void MainWindow::setDeckOrder(const QString &order) {
    if (!deckOrder(order, session_->settings.deckCount())) {
        showBanner(QStringLiteral("Deck order must use each number 1, 2, 3, 4 once"), "warn", {}, {}, 5000);
        return;
    }
    session_->settings.setDeckOrderText(order);
    canvas_->update();
    persist();
}

void MainWindow::setColoursChanged() {
    canvas_->invalidate();
    persist();
}

void MainWindow::setScale(double scale) {
    session_->settings.setView("settings_scale", scale);
    qApp->setStyleSheet(wave::styleSheet(scale));
    persist();
}

void MainWindow::zoomBy(double factor) {
    // Smooth zoom from a trackpad, wheel, controller or key: 4 to 512 beats across the lane.
    const double beats = std::clamp(session_->zoomBeats() * factor, 4.0, 512.0);
    session_->settings.setView("zoom_beats", beats);
    session_->endKnobZoom();  // a pinch or the keys take over from the knob until it moves again
    if (settings_) settings_->zoomChanged(beats);
    canvas_->update();
    saveTimer_.start();
}

void MainWindow::checkForUpdate(bool asked) {
    if (!asked && (session_->demo() || !session_->settings.flag("check_updates"))) return;
    checkAsked_ = checkAsked_ || asked;
    updater_.check();
}

void MainWindow::offerUpdate() {
    if (!update_) return;
    if (!updater_.canInstall()) {  // a development build: the release page has it
        QDesktopServices::openUrl(QUrl(update_->page));
        return;
    }
    for (int i = 0; i < 4; ++i)
        if (session_->playing(i)) {
            QMessageBox::information(this, QStringLiteral("Update Wave"), QStringLiteral("Stop every deck first: Wave restarts to update."));
            return;
        }
    if (QMessageBox::question(this, QStringLiteral("Update Wave"),
                              QStringLiteral("Update djay Wave to %1?\n\nWave downloads it from GitHub, checks it and restarts. "
                                             "djay keeps running and Wave picks up its decks again.").arg(update_->version)) != QMessageBox::Yes)
        return;
    updateButton_->setEnabled(false);
    updateButton_->setText(QStringLiteral("UPDATING 0%"));
    updater_.install(*update_);
}

void MainWindow::installWave() {
    if (QMessageBox::question(this, QStringLiteral("Install djay Wave"),
                              QStringLiteral("Install djay Wave in Program Files, with shortcuts in the Start menu and on the desktop?\n\n"
                                             "Windows asks for permission. Your settings stay as they are, and Wave restarts from its new home.")) !=
        QMessageBox::Yes)
        return;
    const QString why = install::installHere();
    if (!why.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Install djay Wave"), QStringLiteral("Wave was not installed: %1").arg(why));
        return;
    }
    // The installed copy takes over: this one quits first, so it is the only Wave.
    updating_ = true;  // djay keeps running
    const QString target = install::target();
    QProcess::startDetached(target, {"--after-install"}, QFileInfo(target).absolutePath());
    close();
    QApplication::quit();
}

void MainWindow::toggleKeyboard() {
    if (touch::windowsKeyboardShown() || touch::onScreenKeyboardShown()) { touch::hideKeyboards(); return; }
    showKeyboard();
}

void MainWindow::showKeyboard() {
    touch::showWindowsKeyboard();
    QTimer::singleShot(1500, this, [] {
        if (touch::windowsKeyboardShown() || touch::onScreenKeyboardShown()) return;
        touch::showOnScreenKeyboard();
    });
}

void MainWindow::sendDiagnostics() {
    // Wave's log as a GitHub issue, for whoever fixes Wave: the page opens filled in, the DJ presses Submit.
    QString log;
    for (const QString name : {QStringLiteral("crash.log"), QStringLiteral("wave.log")}) {
        QFile f(QDir(logFolder()).filePath(name));
        if (!f.open(QIODevice::ReadOnly)) continue;
        if (f.size() > 400000) f.seek(f.size() - 400000);
        const QString text = QString::fromUtf8(f.readAll());
        if (!text.trimmed().isEmpty()) log += (name == QLatin1String("crash.log") ? QStringLiteral("--- crash.log ---\n") + text + QStringLiteral("--- wave.log ---\n") : text);
    }
    const QStringList secrets{qEnvironmentVariable("USERNAME"), qEnvironmentVariable("USER"), qEnvironmentVariable("COMPUTERNAME"),
                              QSysInfo::machineHostName()};
    auto clean = [&](const QString &text) { return diagnostics::redact(text, secrets, QDir::homePath()); };
    QStringList decks;
    for (int i = 0; i < 4; ++i) {
        const osc::Deck &d = session_->osc().deck(i);
        if (d.seenSong || d.timeAt >= 0)
            decks << QStringLiteral("deck %1: %2 · %3 s %4").arg(i + 1).arg(d.loaded ? d.title : QStringLiteral("empty")).arg(d.time, 0, 'f', 1)
                         .arg(d.playing ? QStringLiteral("playing") : QStringLiteral("paused"));
    }
    const QString djay = QStringLiteral("djay %1, %2; OSC port %3, %4 packets from %5; library %6")
                             .arg(host::djayVersion().isEmpty() ? QStringLiteral("(version unknown)") : host::djayVersion(),
                                  host::djayPid() ? QStringLiteral("running") : QStringLiteral("not running"))
                             .arg(session_->oscPort())
                             .arg(session_->receiver() ? session_->receiver()->packets() : 0)
                             .arg(session_->receiver() && !session_->receiver()->sender().isEmpty() ? session_->receiver()->sender() : QStringLiteral("nowhere"),
                                  djayLibraryFile().isEmpty() ? QStringLiteral("not found") : QStringLiteral("found"));
    const QString header = clean(QStringLiteral("**Wave diagnostics** · djay Wave %1 · %2 · %3\n%4\n%5")
                                     .arg(version(), QSysInfo::prettyProductName(), QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                                          djay, decks.join(QStringLiteral("; "))));
    const auto report = diagnostics::build(clean(log), header,
                                           clean(QString::fromUtf8(QJsonDocument(session_->settings.json()).toJson(QJsonDocument::Indented))));
    QGuiApplication::clipboard()->setText(report.full);
    QDesktopServices::openUrl(diagnostics::issueUrl(QString::fromLatin1(kRepo), report));
    qCInfo(lcWindow) << "Diagnostics opened on GitHub:" << report.body.size() << "characters on the page," << report.full.size() << "on the clipboard";
    if (appliance()) {
        steppedBack_ = true;
        setOnTop(false);
        showBanner(QStringLiteral("GitHub opens in your web browser: press Submit new issue there, then close the browser to come back"), "info", {},
                   {}, 20000, "diagnostics");
    } else {
        showBanner(QStringLiteral("GitHub is open with Wave's diagnostics: press Submit new issue there (a longer log is on the clipboard)"), "info", {},
                   {}, 15000, "diagnostics");
        showMinimized();
    }
}

void MainWindow::openLog() {
    QDir().mkpath(logFolder());
    QDesktopServices::openUrl(QUrl::fromLocalFile(logFolder()));
}

void MainWindow::startDesktop() {
    if (host::power::desktopRunning()) return;
    qCInfo(lcWindow) << "Starting Windows' desktop behind Wave";
    if (const QString why = host::power::desktop(); !why.isEmpty()) {
        showBanner(why, "warn", {}, {}, 8000);
        return;
    }
    reclaimUntil_ = now() + 12;   // the desktop arriving mustn't end up in front
}

void MainWindow::openGuide() {
    if (!guide_) {
        guide_ = new SetupGuide(this);
        connect(this, &QObject::destroyed, guide_, &QObject::deleteLater);
    }
    guide_->start();
}

void MainWindow::stepBack() {
    steppedBack_ = true;
    reclaimUntil_ = 0;   // and not taken back from it
    setOnTop(false);
    allowKeyboard();
}

void MainWindow::stepAway(const QString &what, const QString &open) {
    qCInfo(lcWindow) << "Stepping away to" << what << "(djay and Wave keep running)";
    // Appliance: Wave is the shell, so Windows' desktop and taskbar are started first; elsewhere they are there already.
    if (appliance() && !host::power::desktopRunning()) {
        if (const QString why = host::power::desktop(); !why.isEmpty()) showBanner(why, "warn", {}, {}, 8000);
    }
    if (djayShown_) leaveDjay();
    stepBack();
    if (!awayButton_) {
        awayButton_ = new QPushButton(QStringLiteral("\u2039  BACK TO WAVE"));   // no parent: showing it must not bring Wave up
        connect(this, &QObject::destroyed, awayButton_, &QObject::deleteLater);
        awayButton_->setObjectName("backToWave");
        awayButton_->setAccessibleName(QStringLiteral("BACK TO WAVE"));
        awayButton_->setAttribute(Qt::WA_ShowWithoutActivating);
        awayButton_->setAttribute(Qt::WA_TranslucentBackground);
        awayButton_->setAttribute(Qt::WA_QuitOnClose, false);
        awayButton_->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        awayButton_->setFocusPolicy(Qt::NoFocus);
        awayButton_->setStyleSheet(QStringLiteral(
            "QPushButton { color: white; background: #1a79eb; border: 2px solid #8fc1ff; border-radius: 14px; padding: 0 22px; "
            "font-weight: 800; font-size: 18px; } QPushButton:pressed { background: #2b87f3; }"));
        connect(awayButton_, &QPushButton::clicked, this, &MainWindow::backToWave);
    }
    const QScreen *s = screen() ? screen() : QGuiApplication::primaryScreen();
    const QRect area = s ? s->geometry() : QRect(0, 0, 1280, 800);
    const QSize size(260, 54);
    awayButton_->setGeometry(area.center().x() - size.width() / 2, area.top() + 8, size.width(), size.height());
    // Launch any Windows URI while Wave still holds foreground rights, then minimise Wave so closing a dialog or
    // starting Explorer can't re-activate Wave and hide BACK TO WAVE before Windows' window appears.
    if (!open.isEmpty()) QDesktopServices::openUrl(QUrl(open));
    showMinimized();
    awayButton_->show();
    awayButton_->raise();
#ifdef Q_OS_WIN
    SetWindowPos(reinterpret_cast<HWND>(awayButton_->winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif
    keepAway_.start(2000);   // over whatever opens later too (the Store comes up after a moment)
}

bool MainWindow::steppedAway() const { return awayButton_ && awayButton_->isVisible(); }

void MainWindow::backToWave() {
    qCInfo(lcWindow) << "BACK TO WAVE";
    keepAway_.stop();
    if (awayButton_) awayButton_->hide();
    steppedBack_ = false;
    closeDjayKeyboard();
    reclaimUntil_ = now() + 4;
    comeBack();   // shown again as it was (full screen on its monitor), on top
    grabController();
    if (wifiPage_ && pages_->currentWidget() == wifiPage_) wifiPage_->refresh(true);   // after LOCATION SETTINGS
}

void MainWindow::firstRun() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (session_->demo()) return;
    if (touch::available()) fieldTimer_.start(600);   // from here on: whenever Wave isn't in front
    if (desktopAccount() && !session_->settings.flag("guide_done")) {   // the DJ account's first start
        openGuide();
        return;
    }
    if (host::djayInstalled()) return;
    showBanner(QStringLiteral("djay Pro isn't installed on this computer. Wave shows djay's decks: install djay Pro from the Microsoft Store."),
               "warn", QStringLiteral("OPEN STORE"), [] { QDesktopServices::openUrl(QUrl(QStringLiteral("ms-windows-store://pdp/?productid=9P9RB7ZF49XK"))); },
               0, "djay");
#endif
}

void MainWindow::setOnTop(bool on) {
    if (on != onTop_) qCInfo(lcWindow) << "Wave" << (on ? "on top" : "no longer on top");
    onTop_ = on;
#ifdef Q_OS_WIN
    // Not over a popup that is open: re-asserting would cover it.
    if (!QApplication::activePopupWidget())
        SetWindowPos(reinterpret_cast<HWND>(winId()), on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    if (windowHandle()) windowHandle()->setFlag(Qt::WindowStaysOnTopHint, on);
#endif
    if (guide_) guide_->keepAbove();   // the guide stays in view over Wave and djay
}

void MainWindow::changeEvent(QEvent *e) {
    // Back in Wave after djay was shown: on top again.
    if (e->type() == QEvent::ActivationChange && isActiveWindow()) {
        const bool wasAway = steppedAway();
        steppedBack_ = false;
        keepAway_.stop();
        if (awayButton_) awayButton_->hide();   // back by the taskbar, Alt+Tab or BACK TO WAVE
        if (djayShown_) leaveDjay();
        closeDjayKeyboard();   // after a Windows window too
        showDjayButtons(false);
        setOnTop(session_->settings.flag("always_on_top"));
        if (wasAway && wifiPage_ && pages_->currentWidget() == wifiPage_) wifiPage_->refresh(true);
    }
    if (e->type() == QEvent::WindowStateChange) {
        paceFrames();
        const bool full = isFullScreen();
        minimiseButton_->setVisible(full && !appliance());
        closeButton_->setVisible(full || appliance());
    }
    QMainWindow::changeEvent(e);
}

bool MainWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result) {
#ifdef Q_OS_WIN
    const MSG *msg = static_cast<const MSG *>(message);
    if (type == "windows_generic_MSG" && msg && (msg->message == WM_QUERYENDSESSION || msg->message == WM_ENDSESSION)) powering_ = true;
    if (type == "windows_generic_MSG" && msg && msg->message == WM_POWERBROADCAST && msg->wParam == PBT_APMRESUMEAUTOMATIC) {
        qCInfo(lcWindow) << "Woke from sleep";
        blackScreen(false);
        connectedScreen_ = nullptr;
        for (int ms : {1500, 5000}) QTimer::singleShot(ms, this, &MainWindow::ensureDisplay);
    }
#endif
    return QMainWindow::nativeEvent(type, message, result);
}

bool MainWindow::eventFilter(QObject *o, QEvent *e) {
    if (e->type() == QEvent::MouseButtonPress && session_->settings.text("keyboard") == QLatin1String("windows") &&
        o->inherits("QLineEdit") && static_cast<QWidget *>(o)->window() == this)
        QTimer::singleShot(300, this, [this] {
            if (!touch::windowsKeyboardShown() && !touch::onScreenKeyboardShown()) showKeyboard();
        });
    return QMainWindow::eventFilter(o, e);
}

// --- The monitor ---------------------------------------------------------------------------------------------

void MainWindow::selectScreen(const QString &key) {
    session_->settings.setDisplayKey(key);
    // Selecting a physical monitor means filling it, not positioning a small window.
    session_->settings.setFillDisplay(!key.isEmpty());
    connectedScreen_ = nullptr;
    holdWindowed_ = false;
    if (!key.isEmpty()) ensureDisplay();
    else if (isFullScreen()) leaveFullscreen();
    persist();
    settings_->refresh();
}

void MainWindow::ensureDisplay() {
    // Fill the remembered monitor whenever it is connected; otherwise stay a window.
    if (!session_->settings.fillDisplay() || isMinimized()) return;  // minimised by the DJ: stays so until shown
    if (session_->settings.displayKey().isEmpty()) {  // full screen and no monitor chosen yet: the one Wave is on
        QScreen *s = screen() ? screen() : QGuiApplication::primaryScreen();
        if (!s) return;
        session_->settings.setDisplayKey(screenKey(s));
        saveTimer_.start();
    }
    const QString key = session_->settings.displayKey();
    // On top as set, unless djay was asked for (DJAY): Windows can drop it (waking from sleep, another full-screen
    // app), so it's put back each time the monitor is checked.
    if (!djayShown_ && !isMinimized() && !steppedBack_)
        setOnTop(session_->settings.flag("always_on_top"));
    QScreen *found = nullptr;
    for (QScreen *s : QGuiApplication::screens()) if (screenKey(s) == key) found = s;
    if (!found) {
        if (connectedScreen_) {
            leaveFullscreen();
            showBanner(QStringLiteral("Monitor unplugged · windowed until it is connected again"), "warn", {}, {}, 8000, "monitor");
        }
        return;
    }
    if (holdWindowed_) return;
    // macOS animates into full screen for about a second and may not report it meanwhile.
    if (found == connectedScreen_ && now() - boundAt_ < 3) return;
#ifdef Q_OS_WIN
    const bool resized = geometry() != found->geometry();  // the taskbar can take part of the monitor back
#else
    const bool resized = false;
#endif
    if (found != connectedScreen_ || !isFullScreen() || resized) bind(found);
}

void MainWindow::bind(QScreen *screen) {
    // The full screen, never the taskbar-excluding work area.
    if (!windowHandle()) winId();
    showNormal();
    windowHandle()->setScreen(screen);
    setGeometry(screen->geometry());
    showFullScreen();
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(winId());
    MONITORINFO info{};
    info.cbSize = sizeof info;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)) {
        const RECT r = info.rcMonitor;  // covers the panel; rcWork excludes the taskbar
        SetWindowPos(hwnd, session_->settings.flag("always_on_top") ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left,
                     r.bottom - r.top, SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
#endif
    connectedScreen_ = screen;
    boundAt_ = now();
}

void MainWindow::leaveFullscreen() {
    connectedScreen_ = nullptr;
    showNormal();
    const QRect area = (screen() ? screen() : QGuiApplication::primaryScreen())->availableGeometry();
    const int w = std::min(1280, area.width()), h = std::min(800, area.height());
    setGeometry(area.x() + (area.width() - w) / 2, area.y() + (area.height() - h) / 2, w, h);
}

void MainWindow::changeFullscreen(bool on) {
    session_->settings.setFillDisplay(on);
    holdWindowed_ = false;
    if (on) {
        // The monitor the window is on now becomes the one to return to.
        QScreen *s = screen() ? screen() : QGuiApplication::primaryScreen();
        session_->settings.setDisplayKey(screenKey(s));
        bind(s);
    } else {
        leaveFullscreen();
    }
    persist();
    settings_->refresh();
}

void MainWindow::toggleFullscreen() {
    if (isFullScreen()) {
        holdWindowed_ = true;  // Esc or F11 out of full screen holds a window until the monitor is plugged in again
        leaveFullscreen();
    } else {
        changeFullscreen(true);
    }
}

void MainWindow::showPowerMenu() {
    // Appliance mode: Wave is the computer's only screen, so × (and Alt+F4) is the power button.
    QDialog box(this);
    box.setWindowTitle(QStringLiteral("djay Wave"));
    auto *layout = new QVBoxLayout(&box);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(14);
    auto *question = new QLabel(QStringLiteral("Sleep, restart, shut down or leave?"));
    question->setStyleSheet(QStringLiteral("font-size:20px; font-weight:700;"));
    layout->addWidget(question);
    layout->addWidget(new QLabel(QStringLiteral("QUIT TO DESKTOP closes djay and Wave and leaves you on Windows' desktop.\n"
                                                "DESKTOP shows Windows (the Store, Settings) with djay and Wave still running: BACK TO WAVE at the top returns.\n"
                                                "STORE UPDATES opens the Microsoft Store's updates, for djay.\n"
                                                "SIGN OUT closes both, so you can pick your other account.")));
    auto *grid = new QGridLayout;
    grid->setSpacing(10);
    layout->addLayout(grid);
    QAbstractButton *chosen = nullptr;
    const auto button = [&](const QString &text, int row, int column, int columns = 1) {   // big, for fingertips
        auto *b = new QPushButton(text);
        b->setMinimumSize(190, 60);
        b->setAutoDefault(false);
        grid->addWidget(b, row, column, 1, columns);
        connect(b, &QPushButton::clicked, &box, [&chosen, &box, b] { chosen = b; box.accept(); });
        return b;
    };
    QPushButton *sleep = button(QStringLiteral("SLEEP"), 0, 0);
    QPushButton *restart = button(QStringLiteral("RESTART PC"), 0, 1);
    QPushButton *off = button(QStringLiteral("SHUT DOWN"), 0, 2);
    QPushButton *leave = button(QStringLiteral("SIGN OUT"), 1, 0);
    QPushButton *desk = button(QStringLiteral("DESKTOP"), 1, 1);
    QPushButton *quit = button(QStringLiteral("QUIT TO DESKTOP"), 1, 2);
    QPushButton *store = button(QStringLiteral("STORE UPDATES"), 2, 0, 3);
    button(QStringLiteral("CANCEL"), 3, 0, 3);
    box.exec();
    if (chosen == sleep) {
        qCInfo(lcWindow) << "Appliance: sleep";
        persist();
        if (const QString why = host::power::sleep(); !why.isEmpty()) showBanner(QStringLiteral("Didn't sleep: ") + why, "warn", {}, {}, 6000);
    } else if (chosen == restart || chosen == off) {
        powerOff(chosen == restart);
    } else if (chosen == leave) {
        signOut();
    } else if (chosen == quit) {
        quitToDesktop();
    } else if (chosen == desk) {
        stepAway(QStringLiteral("Windows' desktop"));
    } else if (chosen == store) {
        stepAway(QStringLiteral("the Microsoft Store"), QStringLiteral("ms-windows-store://downloadsandupdates"));
    }
}

bool MainWindow::deckPlaying() {
    for (int i = 0; i < 4; ++i)
        if (session_->playing(i)) {
            showBanner(QStringLiteral("Deck %1 is playing: stop it first").arg(i + 1), "warn", {}, {}, 6000, {}, QStringLiteral("STOP DECK %1").arg(i + 1));
            return true;
        }
    return false;
}

void MainWindow::closeDjayThen(std::function<void(bool closed)> then) {
    // djay closes in its own time, so that it saves its library; and Wave mustn't start it again meanwhile.
    closingDjay_ = true;
    djayStartedAt_ = now();
    host::closeDjay();
    const double asked = now();
    auto *wait = new QTimer(this);
    connect(wait, &QTimer::timeout, this, [this, wait, asked, then] {
        if (host::djayPid() && now() - asked < 8) return;
        wait->stop();
        wait->deleteLater();
        closingDjay_ = false;
        then(!host::djayPid());
    });
    wait->start(250);
}

void MainWindow::restartDjay() {
    if (session_->demo() || closingDjay_ || deckPlaying()) return;
    if (host::djayPid()) {   // asked first: one stray tap shouldn't take djay away
        QDialog box(this);
        box.setWindowTitle(QStringLiteral("djay Wave"));
        auto *layout = new QVBoxLayout(&box);
        layout->setContentsMargins(24, 20, 24, 20);
        layout->setSpacing(14);
        auto *question = new QLabel(QStringLiteral("Restart djay?"));
        question->setStyleSheet(QStringLiteral("font-size:20px; font-weight:700;"));
        layout->addWidget(question);
        layout->addWidget(new QLabel(QStringLiteral("djay closes and opens again. Wave stays.")));
        auto *row = new QHBoxLayout;
        row->setSpacing(10);
        layout->addLayout(row);
        const auto button = [&](const QString &text) {
            auto *b = new QPushButton(text);
            b->setMinimumSize(190, 60);
            b->setAutoDefault(false);
            row->addWidget(b);
            return b;
        };
        connect(button(QStringLiteral("RESTART DJAY")), &QPushButton::clicked, &box, &QDialog::accept);
        connect(button(QStringLiteral("CANCEL")), &QPushButton::clicked, &box, &QDialog::reject);
        if (box.exec() != QDialog::Accepted || closingDjay_ || deckPlaying()) return;   // the controller may have started one
    }
    qCInfo(lcWindow) << "Restarting djay";
    showBanner(QStringLiteral("Restarting djay…"), "info", {}, {}, 0, "restart-djay");
    closeDjayThen([this](bool closed) {
        if (!closed) {
            qCInfo(lcWindow) << "djay did not close";
            showBanner(QStringLiteral("djay didn't close. It may be asking something."), "warn", QStringLiteral("SHOW DJAY"),
                       [this] { showDjay(); }, 15000, "restart-djay");
            return;
        }
        closingDjay_ = true;
        QTimer::singleShot(1000, this, [this] {   // Windows takes a moment to let go of a closed app
            closingDjay_ = false;
            djayStartedAt_ = now();
            if (const QString why = host::openInDjay(); !why.isEmpty()) {
                showBanner(why, "warn", {}, {}, 8000, "restart-djay");
                return;
            }
            reclaimUntil_ = now() + 12;   // djay's window opens over Wave: Wave comes back in front
            showBanner(QStringLiteral("djay is starting again…"), "info", {}, {}, 8000, "restart-djay");
        });
    });
}

void MainWindow::powerOff(bool restart) {
    if (closingDjay_ || deckPlaying()) return;
    qCInfo(lcWindow) << "Appliance:" << (restart ? "restart" : "shut down");
    powering_ = true;
    persist();
    showBanner(restart ? QStringLiteral("Restarting…") : QStringLiteral("Shutting down…"), "info", {}, {}, 0, "power");
    if (const QString why = restart ? host::power::restart() : host::power::shutDown(); !why.isEmpty()) {
        powering_ = false;
        hideBanner("power");
        showBanner(why, "warn", {}, {}, 8000);
    }
}

void MainWindow::signOut() {
    if (closingDjay_ || deckPlaying()) return;
    qCInfo(lcWindow) << "Appliance: sign out";
    powering_ = true;
    persist();
    showBanner(QStringLiteral("Signing out…"), "info", {}, {}, 0, "power");
    closeDjayThen([this](bool) {   // signing out closes a djay that wouldn't
        if (const QString why = host::power::signOut(); !why.isEmpty()) {
            powering_ = false;
            hideBanner("power");
            showBanner(why, "warn", {}, {}, 8000);
        }
    });
}

void MainWindow::quitToDesktop() {
    if (closingDjay_ || deckPlaying()) return;
    // The desktop first: Wave is this account's shell, and closing it with nothing behind would leave a black screen.
    if (const QString why = host::power::desktop(); !why.isEmpty()) {
        showBanner(why, "warn", {}, {}, 8000);
        return;
    }
    qCInfo(lcWindow) << "Appliance: closing djay and Wave, to Windows' desktop";
    persist();
    showBanner(QStringLiteral("Closing djay…"), "info", {}, {}, 0, "power");
    closeDjayThen([this](bool closed) {
        if (!closed || !host::power::desktopRunning()) {
            qCInfo(lcWindow) << "Not quitting:" << (closed ? "no desktop yet" : "djay did not close");
            hideBanner("power");
            showBanner(closed ? QStringLiteral("Windows' desktop didn't appear: Wave stays.")
                              : QStringLiteral("djay didn't close. It may be asking something."), "warn", {}, {}, 10000);
            return;
        }
        powering_ = true;
        close();
        QApplication::quit();
    });
}

void MainWindow::closeEvent(QCloseEvent *e) {
    if (appliance() && !updating_ && !powering_) {
        e->ignore();
        QTimer::singleShot(0, this, [this] { showPowerMenu(); });
        return;
    }
    qCInfo(lcWindow) << "Wave is closing";
    keepAwake(false);
    fieldTimer_.stop();
    closeDjayKeyboard();
    touch_.restore();
    frameTimer_.stop();
    watchTimer_.stop();
    screenTimer_.stop();
    browser_->shutdown();
    if (midi_) midi_->stop();
    persist();
    QMainWindow::closeEvent(e);
}

}  // namespace wave
