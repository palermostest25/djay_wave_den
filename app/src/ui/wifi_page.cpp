#include "ui/wifi_page.h"

#include "ui/widgets.h"

#include <QEvent>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLoggingCategory>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QtConcurrent>

Q_LOGGING_CATEGORY(lcWifiPage, "wave.wifi")

namespace wave {

using wifi::Network;
using wifi::Status;

WifiPage::WifiPage(std::shared_ptr<wifi::Backend> backend, QWidget *parent) : QWidget(parent), backend_(std::move(backend)) {
    setObjectName("wifi");
    setAttribute(Qt::WA_StyledBackground);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    auto *page = new QWidget;
    auto *body = new QVBoxLayout(page);
    body->setContentsMargins(30, 20, 30, 20);
    body->setSpacing(16);
    auto *top = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("Wi-Fi"));
    title->setObjectName("pageTitle");
    top->addWidget(title);
    summary_ = new QLabel;
    summary_->setObjectName("wifiSummary");
    top->addSpacing(18);
    top->addWidget(summary_, 1);
    scan_ = button(QStringLiteral("SCAN"));
    scan_->setToolTip(QStringLiteral("Look for networks again"));
    connect(scan_, &QPushButton::clicked, this, [this] { refresh(true); });
    top->addWidget(scan_);
    QPushButton *done = button(QStringLiteral("DONE"));
    done->setObjectName("primary");
    connect(done, &QPushButton::clicked, this, [this] { hideKeyboard(); emit closeRequested(); });
    top->addWidget(done);
    body->addLayout(top);

    // Windows 11 shows the networks around only to apps allowed to use location: said, with the way to allow it.
    locationBar_ = new QFrame;
    locationBar_->setObjectName("locationBar");
    auto *bar = new QHBoxLayout(locationBar_);
    bar->setContentsMargins(18, 12, 18, 12);
    bar->setSpacing(12);
    locationText_ = new QLabel;
    locationText_->setWordWrap(true);
    bar->addWidget(locationText_, 1);
    allowLocation_ = button(QStringLiteral("ALLOW LOCATION"));
    allowLocation_->setObjectName("primary");
    connect(allowLocation_, &QPushButton::clicked, this, &WifiPage::allowLocation);
    bar->addWidget(allowLocation_);
    QPushButton *settings = button(QStringLiteral("LOCATION SETTINGS"));
    connect(settings, &QPushButton::clicked, this, [this] { emit windowsSettingsRequested(QStringLiteral("ms-settings:privacy-location")); });
    bar->addWidget(settings);
    locationBar_->hide();
    body->addWidget(locationBar_);

    auto *split = new QHBoxLayout;
    split->setSpacing(22);
    list_ = new QListWidget;
    list_->setObjectName("networks");
    list_->setAccessibleName(QStringLiteral("Wi-Fi networks"));
    list_->setIconSize(QSize(40, 40));
    list_->setSpacing(2);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setFocusPolicy(Qt::NoFocus);
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { select(item->data(Qt::UserRole).toString()); });
    split->addWidget(list_, 3);

    auto *card = new QFrame;
    card->setObjectName("card");
    auto *detail = new QVBoxLayout(card);
    detail->setContentsMargins(24, 20, 24, 20);
    detail->setSpacing(12);
    name_ = new QLabel;
    name_->setObjectName("wifiName");
    name_->setWordWrap(true);
    detail->addWidget(name_);
    details_ = new QLabel;
    details_->setObjectName("rowHelp");
    details_->setWordWrap(true);
    detail->addWidget(details_);
    passwordRow_ = new QWidget;
    auto *pw = new QHBoxLayout(passwordRow_);
    pw->setContentsMargins(0, 0, 0, 0);
    pw->setSpacing(10);
    password_ = new QLineEdit;
    password_->setPlaceholderText(QStringLiteral("Password"));
    password_->setEchoMode(QLineEdit::Password);
    password_->setAccessibleName(QStringLiteral("Wi-Fi password"));
    password_->installEventFilter(this);
    connect(password_, &QLineEdit::returnPressed, this, &WifiPage::join);
    pw->addWidget(password_, 1);
    show_ = button(QStringLiteral("SHOW"));
    show_->setCheckable(true);
    connect(show_, &QPushButton::toggled, this, [this](bool on) {
        password_->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
        show_->setText(on ? QStringLiteral("HIDE") : QStringLiteral("SHOW"));
    });
    pw->addWidget(show_);
    detail->addWidget(passwordRow_);
    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);
    join_ = button(QStringLiteral("CONNECT"));
    join_->setObjectName("primary");
    connect(join_, &QPushButton::clicked, this, &WifiPage::join);
    leave_ = button(QStringLiteral("DISCONNECT"));
    connect(leave_, &QPushButton::clicked, this, &WifiPage::leave);
    forget_ = button(QStringLiteral("FORGET"));
    forget_->setToolTip(QStringLiteral("Forget its password: it won't join by itself any more"));
    connect(forget_, &QPushButton::clicked, this, &WifiPage::forget);
    actions->addWidget(join_);
    actions->addWidget(leave_);
    actions->addWidget(forget_);
    actions->addStretch();
    detail->addLayout(actions);
    message_ = new QLabel;
    message_->setObjectName("wifiMessage");
    message_->setWordWrap(true);
    detail->addWidget(message_);
    detail->addStretch();
    split->addWidget(card, 2);
    body->addLayout(split, 1);
    column->addWidget(page, 1);

    keyboard_ = new TouchKeyboard(password_);
    keyboard_->done = [this] { if (password_->text().size()) join(); };
    column->addWidget(keyboard_);

    // While the page is open: what Windows says now every 10 s, a fresh scan every 30 s.
    timer_.setInterval(10000);
    connect(&timer_, &QTimer::timeout, this, [this] { if (!busy()) refresh(++refreshes_ % 3 == 0); });
    showSelected();
}

WifiPage::~WifiPage() = default;

void WifiPage::showEvent(QShowEvent *) {
    refresh(true);
    timer_.start();
}

void WifiPage::hideEvent(QHideEvent *) {
    timer_.stop();
    hideKeyboard();
}

bool WifiPage::eventFilter(QObject *o, QEvent *e) {
    if (o == password_ && e->type() == QEvent::MouseButtonPress) keyboard_->show();
    return QWidget::eventFilter(o, e);
}

bool WifiPage::keyboardShown() const { return keyboard_->isVisible(); }
void WifiPage::hideKeyboard() { keyboard_->hide(); }

void WifiPage::refresh(bool scan) {
    if (!backend_ || scanning_) return;
    scanning_ = true;
    if (scan) { scan_->setEnabled(false); scan_->setText(QStringLiteral("LOOKING…")); }
    auto *watcher = new QFutureWatcher<Status>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        scanning_ = false;
        scan_->setEnabled(true);
        scan_->setText(QStringLiteral("SCAN"));
        display(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([backend = backend_, scan] { return backend->status(scan); }));
}

void WifiPage::display(const Status &s) {
    status_ = s;
    emit statusChanged(s);
    const bool on = !s.connected.isEmpty() || s.online;
    if (!s.available) summary_->setText(s.why.isEmpty() ? QStringLiteral("No Wi-Fi") : s.why);
    else if (!s.connected.isEmpty()) summary_->setText(QStringLiteral("Connected to <b>%1</b>").arg(s.connected.toHtmlEscaped()));
    else if (s.online && s.needsLocation) summary_->setText(QStringLiteral("Connected (allow location to see the network name)"));
    else if (!s.why.isEmpty()) summary_->setText(s.why);
    else summary_->setText(QStringLiteral("Not connected"));
    mark(summary_, "tone", on ? QStringLiteral("ok") : QStringLiteral("warn"));
    locationBar_->setVisible(s.needsLocation);
    allowLocation_->setText(s.locationLocked ? QStringLiteral("FIX LOCATION") : QStringLiteral("ALLOW LOCATION"));
    locationText_->setText(s.locationLocked
        ? QStringLiteral("Windows lists the Wi-Fi networks around only to apps allowed to use location, and something has switched "
                         "location off for this whole computer (Windows calls it \"disabled by an administrator\"). FIX LOCATION "
                         "clears it: Windows asks for an administrator's password once. Saved networks still join from here.")
        : QStringLiteral("Windows lists the Wi-Fi networks around only to apps allowed to use location. ALLOW LOCATION turns it on "
                         "for Wave (nothing is tracked: Windows only asks so). Saved networks still join from here."));

    const int scroll = list_->verticalScrollBar() ? list_->verticalScrollBar()->value() : 0;
    list_->clear();
    for (const Network &n : s.networks) {
        QStringList bits;
        if (n.connected) bits << QStringLiteral("Connected");
        else if (n.saved) bits << QStringLiteral("Saved");
        if (!s.needsLocation || n.connected) bits << (n.security == wifi::Security::Open ? QStringLiteral("Open") : QStringLiteral("Secured"));
        auto *item = new QListWidgetItem(wifiIcon(wifi::bars(n.signal)), n.ssid + QStringLiteral("\n") + bits.join(QStringLiteral(" · ")));
        item->setData(Qt::UserRole, n.ssid);
        item->setSizeHint(QSize(0, 84));
        list_->addItem(item);
        if (n.ssid == chosen_) item->setSelected(true);
    }
    if (list_->verticalScrollBar()) list_->verticalScrollBar()->setValue(scroll);
    if (chosen_.isEmpty() || !selected()) {
        // Nothing picked yet: the joined one, so DISCONNECT is a tap away.
        chosen_ = s.connected;
        for (int i = 0; i < list_->count(); ++i) list_->item(i)->setSelected(list_->item(i)->data(Qt::UserRole).toString() == chosen_);
    }
    showSelected();
}

const Network *WifiPage::selected() const {
    for (const Network &n : status_.networks)
        if (n.ssid == chosen_) return &n;
    return nullptr;
}

void WifiPage::select(const QString &ssid) {
    if (ssid != chosen_) {
        password_->clear();
        say({});
    }
    chosen_ = ssid;
    for (int i = 0; i < list_->count(); ++i) list_->item(i)->setSelected(list_->item(i)->data(Qt::UserRole).toString() == ssid);
    showSelected();
    const Network *n = selected();
    if (n && !n->connected && wifi::needsPassword(*n)) {
        keyboard_->show();
        password_->setFocus();
    } else hideKeyboard();
}

void WifiPage::showSelected() {
    const Network *n = selected();
    const bool idle = !busy();
    if (!n) {
        name_->setText(status_.available ? QStringLiteral("Pick a network") : QStringLiteral("Wi-Fi"));
        details_->setText(status_.available ? QStringLiteral("Tap a network on the left to join it.")
                                            : (status_.why.isEmpty() ? QStringLiteral("Looking for Wi-Fi…") : status_.why));
        passwordRow_->hide();
        join_->hide();
        leave_->hide();
        forget_->hide();
        return;
    }
    name_->setText(n->ssid);
    QStringList bits;
    if (!status_.needsLocation || n->connected || n->signal > 0) bits << QStringLiteral("Signal %1 of 4").arg(wifi::bars(n->signal));
    if (!status_.needsLocation || n->connected) bits << wifi::securityName(n->security);
    if (n->saved && !n->connected) bits << QStringLiteral("saved: joins without the password");
    details_->setText(bits.join(QStringLiteral(" · ")));
    passwordRow_->setVisible(!n->connected && wifi::needsPassword(*n));
    join_->setVisible(!n->connected);
    join_->setEnabled(idle && wifi::joinable(*n));
    leave_->setVisible(n->connected);
    leave_->setEnabled(idle);
    forget_->setVisible(n->saved);
    forget_->setEnabled(idle);
    if (!wifi::joinable(*n) && message_->text().isEmpty())
        say(QStringLiteral("This network asks for a user name as well. Join it once in Windows' settings (X > DESKTOP), then it joins from here."));
}

void WifiPage::say(const QString &text, bool problem) {
    message_->setText(text);
    mark(message_, "tone", problem ? QStringLiteral("warn") : QStringLiteral("ok"));
}

void WifiPage::run(const QString &doing, std::function<QString()> work, std::function<void(const QString &)> then, bool refreshAfter) {
    ++busy_;
    say(doing);
    showSelected();
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, then, refreshAfter] {
        --busy_;
        then(watcher->result());
        showSelected();
        if (refreshAfter) refresh(false);
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

void WifiPage::join() {
    const Network *found = selected();
    if (!found || busy()) return;
    const Network n = *found;
    const QString password = passwordRow_->isVisible() ? password_->text() : QString();
    if (passwordRow_->isVisible()) {
        if (const QString problem = wifi::passwordProblem(n.security, password); !problem.isEmpty()) {
            say(problem, true);
            keyboard_->show();
            return;
        }
    }
    hideKeyboard();
    qCInfo(lcWifiPage) << "Joining" << n.ssid << wifi::securityName(n.security);
    run(QStringLiteral("Connecting to %1…").arg(n.ssid), [backend = backend_, n, password] { return backend->join(n, password); },
        [this, n](const QString &why) {
            if (why.isEmpty()) {
                password_->clear();
                say(QStringLiteral("Connected to %1.").arg(n.ssid));
                return;
            }
            say(QStringLiteral("Not connected: %1").arg(why), true);
            password_->selectAll();
        });
}

void WifiPage::leave() {
    const Network *found = selected();
    if (!found || busy()) return;
    const Network n = *found;
    run(QStringLiteral("Disconnecting…"), [backend = backend_] { return backend->leave(); }, [this, n](const QString &why) {
        if (why.isEmpty()) say(QStringLiteral("Disconnected from %1. It joins again by itself at the next start.").arg(n.ssid));
        else say(why, true);
    });
}

void WifiPage::forget() {
    const Network *found = selected();
    if (!found || busy()) return;
    const Network n = *found;
    run(QStringLiteral("Forgetting %1…").arg(n.ssid), [backend = backend_, n] { return backend->forget(n); }, [this, n](const QString &why) {
        if (why.isEmpty()) say(QStringLiteral("%1 forgotten: joining it again asks for its password.").arg(n.ssid));
        else say(why, true);
    });
}

void WifiPage::allowLocation() {
    if (busy()) return;
    if (status_.locationLocked) {
        qCInfo(lcWifiPage) << "Fixing location for the whole computer";
        emit adminPrompt(true);
        run(QStringLiteral("Windows is asking for an administrator…"), [backend = backend_] { return backend->fixLocation(); },
            [this](const QString &why) {
                emit adminPrompt(false);
                if (!why.isEmpty()) { say(why, true); refresh(false); return; }
                say(QStringLiteral("Location is back on: looking for networks."));
                QTimer::singleShot(1500, this, [this] { refresh(true); });   // the location service starts first
            }, false);
        return;
    }
    qCInfo(lcWifiPage) << "Allowing location for the Wi-Fi list";
    run(QStringLiteral("Allowing location…"), [backend = backend_] { return backend->allowLocation(); }, [this](const QString &why) {
        if (!why.isEmpty()) { say(why, true); refresh(false); return; }
        say(QStringLiteral("Location allowed: looking for networks."));
        QTimer::singleShot(600, this, [this] { refresh(true); });   // Windows takes a moment to apply it
    }, false);
}

}  // namespace wave
