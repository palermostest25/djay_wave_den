#include "ui/setup_guide.h"

#include "app/session.h"
#include "host/djay.h"
#include "ui/mainwindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLoggingCategory>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <mmsystem.h>
#include <netlistmgr.h>
#endif

Q_LOGGING_CATEGORY(lcGuide, "wave.guide")

namespace wave {
namespace {

constexpr int kWidth = 520, kMargin = 24;

// "" when Windows can't say.
QString internet() {
#ifdef Q_OS_WIN
    INetworkListManager *manager = nullptr;
    if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_INetworkListManager, reinterpret_cast<void **>(&manager))))
        return {};
    VARIANT_BOOL connected = VARIANT_FALSE;
    const HRESULT hr = manager->get_IsConnectedToInternet(&connected);
    manager->Release();
    if (FAILED(hr)) return {};
    return connected == VARIANT_TRUE ? QStringLiteral("yes") : QStringLiteral("no");
#else
    return {};
#endif
}

QString controller() {
#ifdef Q_OS_WIN
    const UINT count = midiInGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        MIDIINCAPSW caps{};
        if (midiInGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR) return QString::fromWCharArray(caps.szPname);
    }
#endif
    return {};
}

QString line(const QString &mark, const QString &colour, const QString &text) {
    return QStringLiteral("<p style='margin:5px 0'><span style='color:%1; font-weight:700'>%2</span>&nbsp;&nbsp;%3</p>").arg(colour, mark, text.toHtmlEscaped());
}
QString good(const QString &text) { return line(QString(QChar(0x2713)), QStringLiteral("#34c759"), text); }
QString bad(const QString &text) { return line(QString(QChar(0x2717)), QStringLiteral("#ff453a"), text); }
QString note(const QString &text) { return line(QStringLiteral("!"), QStringLiteral("#ff9f1a"), text); }

}  // namespace

SetupGuide::SetupGuide(MainWindow *window)
    // No parent: it stays in view over djay, with Wave behind.
    : QWidget(nullptr, Qt::Tool | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint), window_(window) {
    setObjectName(QStringLiteral("guide"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_QuitOnClose, false);
    setWindowTitle(QStringLiteral("djay Wave set-up"));
    setFixedWidth(kWidth);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 14, 20, 16);
    outer->setSpacing(10);
    auto *head = new QHBoxLayout;
    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("guideTitle"));
    head->addWidget(title_, 1);
    shrink_ = new QPushButton(QStringLiteral("SHRINK"));
    connect(shrink_, &QPushButton::clicked, this, [this] { shrink(!compact_); });
    head->addWidget(shrink_);
    outer->addLayout(head);

    body_ = new QFrame;
    body_->setObjectName(QStringLiteral("guideBody"));
    auto *body = new QVBoxLayout(body_);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(10);
    text_ = new QLabel;
    text_->setWordWrap(true);
    text_->setTextFormat(Qt::PlainText);
    body->addWidget(text_);
    checks_ = new QLabel;
    checks_->setWordWrap(true);
    checks_->setTextFormat(Qt::RichText);
    body->addWidget(checks_);
    beatport_ = new QCheckBox(QStringLiteral("Set up Beatport"));
    spotify_ = new QCheckBox(QStringLiteral("Set up Spotify"));
    for (QCheckBox *box : {beatport_, spotify_}) {
        body->addWidget(box);
        connect(box, &QCheckBox::toggled, this, [this] { plan(); refresh(); });
    }
    action_ = new QPushButton;
    connect(action_, &QPushButton::clicked, this, &SetupGuide::act);
    body->addWidget(action_);
    auto *foot = new QHBoxLayout;
    back_ = new QPushButton(QStringLiteral("BACK"));
    next_ = new QPushButton(QStringLiteral("NEXT"));
    next_->setObjectName(QStringLiteral("primary"));
    connect(back_, &QPushButton::clicked, this, &SetupGuide::back);
    connect(next_, &QPushButton::clicked, this, &SetupGuide::next);
    foot->addWidget(back_);
    foot->addStretch(1);
    foot->addWidget(next_);
    body->addLayout(foot);
    outer->addWidget(body_);
    for (QPushButton *b : findChildren<QPushButton *>()) b->setFocusPolicy(Qt::NoFocus);

    timer_.setInterval(1500);
    connect(&timer_, &QTimer::timeout, this, &SetupGuide::refresh);
    plan();
}

void SetupGuide::plan() {
    steps_ = {QStringLiteral("checks"), QStringLiteral("djay")};
    if (beatport_->isChecked()) steps_ << QStringLiteral("beatport");
    if (spotify_->isChecked()) steps_ << QStringLiteral("spotify");
    steps_ << QStringLiteral("decks") << QStringLiteral("done");
}

void SetupGuide::start() {
    aside_ = false;
    tried_ = false;
    addFailed_.clear();
    shrink(false);
    plan();
    QWidget::show();
    showStep(0);
    timer_.start();
    keepAbove();
    qCInfo(lcGuide) << "Set-up guide shown";
    // This account has never had djay: added at once when it is on the PC already.
    if (!host::djayInstalled()) addDjay();
}

void SetupGuide::showStep(int index) {
    at_ = std::clamp(index, 0, int(steps_.size()) - 1);
    const QString s = step();
    QString title, text, action;
    if (s == QLatin1String("checks")) {
        title = QStringLiteral("Check this PC");
        text = QStringLiteral("Tick the streaming services you use, then NEXT.");
    } else if (s == QLatin1String("djay")) {
        title = QStringLiteral("Open djay once");
        text = QStringLiteral("Tap SHOW DJAY and finish djay's welcome screens.\n\n"
                              "djay starts here as the free version. If you have PRO, get it back now: Restore Purchases (on djay's PRO "
                              "screen, or its menu > Account), with the Microsoft Store signed in as whoever bought it, or sign in to your "
                              "djay account. Your controller and four decks need PRO.\n\n"
                              "Wave needs nothing set in djay. Tap WAVE at the top to come back.");
        action = QStringLiteral("SHOW DJAY");
    } else if (s == QLatin1String("beatport") || s == QLatin1String("spotify")) {
        const bool beatport = s == QLatin1String("beatport");
        const QString name = beatport ? QStringLiteral("Beatport") : QStringLiteral("Spotify");
        title = QStringLiteral("Sign in to %1").arg(name);
        text = QStringLiteral("Tap OPEN %1, then log in inside djay with your own %2. The keyboard comes up in a text box; if not, tap KEYBOARD at the top.\n\n"
                              "When you're signed in, tap NEXT here.")
                   .arg(name.toUpper(), beatport ? QStringLiteral("Beatport streaming account") : QStringLiteral("Spotify Premium account"));
        action = QStringLiteral("OPEN %1").arg(name.toUpper());
    } else if (s == QLatin1String("decks")) {
        window_->setCount(4);
        title = QStringLiteral("Four decks");
        text = QStringLiteral("Wave is set to four decks. In djay, tap SHOW DJAY, then the layout menu at the top right (it says how many "
                              "decks, such as Two Decks) and choose Four Decks. Then tap WAVE.\n\n"
                              "Four Decks is djay PRO: if djay won't allow it, go BACK to the djay step, or use 2 DECKS in Wave.");
        action = QStringLiteral("SHOW DJAY");
    } else {
        title = QStringLiteral("All set");
        text = desktopAccount()
                   ? QStringLiteral("To get to your own account: the X at the top right, then SIGN OUT. djay and Wave close and Windows asks who to sign in.\n\n"
                                    "This guide is in Settings > DJAY if you want it again.")
                   : QStringLiteral("This guide is in Settings > DJAY if you want it again.");
    }
    title_->setText(title);
    text_->setText(text);
    action_->setText(action);
    action_->setVisible(!action.isEmpty());
    const bool first = s == QLatin1String("checks");
    checks_->setVisible(first);
    beatport_->setVisible(first);
    spotify_->setVisible(first);
    back_->setVisible(at_ > 0);
    next_->setText(s == QLatin1String("done") ? QStringLiteral("FINISH") : QStringLiteral("NEXT"));
    next_->setEnabled(true);
    refresh();
}

void SetupGuide::refresh() {
    if (step() != QLatin1String("checks")) {
        anchor();
        return;
    }
    const bool installed = host::djayInstalled(), running = installed && host::djayPid() != 0;
    const bool connected = running && window_->session()->bridgeConnected();
    QString html;
    if (installed) html += good(QStringLiteral("djay Pro is on this account"));
    else if (adding_) html += note(QStringLiteral("Adding djay Pro to this account…"));
    else html += bad(addFailed_.isEmpty() ? QStringLiteral("djay Pro isn't on this account yet") : addFailed_);
    if (connected) html += good(QStringLiteral("Wave is connected to djay"));
    else if (installed) html += note(running ? QStringLiteral("djay is running: waiting for Wave to connect") : QStringLiteral("djay isn't running yet"));
    const QString net = internet();
    if (!net.isEmpty()) html += net == QLatin1String("yes") ? good(QStringLiteral("Internet connected"))
                                                           : bad(QStringLiteral("No internet: streaming and sign-ins need it"));
    const QString midi = controller();
    html += midi.isEmpty() ? note(QStringLiteral("No controller seen: plug it in, if you use one")) : good(QStringLiteral("Controller: %1").arg(midi));
    if (host::processRunning("rekordbox.exe") || host::processRunning("Rekordbox Wave.exe"))
        html += note(QStringLiteral("Rekordbox is running too: close it, or it may keep the controller and sound"));
    checks_->setText(html);
    // The button: whatever would fix the first cross.
    action_->setVisible(!installed && !adding_);
    if (!installed) action_->setText(addFailed_.isEmpty() ? QStringLiteral("ADD DJAY TO THIS ACCOUNT") : QStringLiteral("OPEN MICROSOFT STORE"));
    next_->setEnabled(installed);
    anchor();
}

void SetupGuide::act() {
    aside_ = false;
    const QString s = step();
    if (s == QLatin1String("checks")) {
        if (addFailed_.isEmpty()) {
            tried_ = false;
            addDjay();
        } else {
            stepAside();
            QDesktopServices::openUrl(QUrl(QStringLiteral("ms-windows-store://pdp/?productid=9P9RB7ZF49XK")));
            addFailed_.clear();   // back from the Store: ADD again
        }
    } else if (s == QLatin1String("beatport") || s == QLatin1String("spotify")) {
        window_->openStreaming(s);
    } else {
        window_->showDjay();
    }
    keepAbove();
}

// djay on this PC for another account is added to this one from Windows' own copy: no download, no administrator.
void SetupGuide::addDjay() {
#ifdef Q_OS_WIN
    if (adding_ || tried_) return;
    tried_ = true;
    adding_ = new QProcess(this);
    connect(adding_, &QProcess::finished, this, [this] {
        const QString said = QString::fromLocal8Bit(adding_->readAll()).simplified();
        adding_->deleteLater();
        adding_ = nullptr;
        if (host::djayInstalled()) {
            qCInfo(lcGuide) << "djay added to this account";
            addFailed_.clear();
        } else {
            qCWarning(lcGuide) << "djay not added:" << said.left(500);
            addFailed_ = QStringLiteral("Windows couldn't add djay Pro: install it from the Microsoft Store");
        }
        refresh();
    });
    adding_->setProcessChannelMode(QProcess::MergedChannels);
    adding_->start(QStringLiteral("powershell.exe"),
                   {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"),
                    QStringLiteral("Add-AppxPackage -RegisterByFamilyName -MainPackage %1 -ErrorAction Stop").arg(QLatin1String(host::kDjayPackageFamily))});
    refresh();
#endif
}

void SetupGuide::next() {
    aside_ = false;
    if (step() == QLatin1String("done")) {
        close();
        return;
    }
    showStep(at_ + 1);
    keepAbove();
}

void SetupGuide::back() {
    aside_ = false;
    showStep(at_ - 1);
    keepAbove();
}

void SetupGuide::shrink(bool compact) {
    compact_ = compact;
    body_->setVisible(!compact);
    shrink_->setText(compact ? QStringLiteral("OPEN") : QStringLiteral("SHRINK"));
    anchor();
}

void SetupGuide::anchor() {
    const QScreen *screen = window_->screen() ? window_->screen() : QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect area = screen->availableGeometry();
    // Where the DJ dragged it, by its bottom right corner; at first, the bottom right of the screen.
    const QPoint corner = placed_ ? geometry().bottomRight() : area.bottomRight() - QPoint(kMargin, kMargin);
    layout()->activate();
    const int h = layout()->totalHeightForWidth(kWidth) > 0 ? layout()->totalHeightForWidth(kWidth) : sizeHint().height();
    if (height() != h) setFixedHeight(h);
    const QPoint at(corner.x() - width() + 1, corner.y() - h + 1);
    if (geometry().topLeft() != at) move(at - (geometry().topLeft() - pos()));
    if (isVisible()) placed_ = true;
}

void SetupGuide::keepAbove() {
    if (!isVisible() || aside_) return;
#ifdef Q_OS_WIN
    SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    raise();
#endif
}

void SetupGuide::stepAside() {
    aside_ = true;
#ifdef Q_OS_WIN
    SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#endif
    window_->stepBack();
}

bool SetupGuide::event(QEvent *e) {
    // Tapped again after a Windows window: in view again.
    if (e->type() == QEvent::WindowActivate && aside_) {
        aside_ = false;
        keepAbove();
    }
    return QWidget::event(e);
}

void SetupGuide::done() {
    timer_.stop();
    window_->setView(QStringLiteral("guide_done"), true);
}

void SetupGuide::closeEvent(QCloseEvent *e) {
    // Closed by the DJ, or finished. Not when Windows is signing out: the guide comes back next time then.
    if (!qApp->isSavingSession()) done();
    qCInfo(lcGuide) << "Set-up guide closed at" << step();
    QWidget::closeEvent(e);
}

}  // namespace wave
