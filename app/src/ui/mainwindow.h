// Wave's one window: the toolbar (with a chip for what the DJ should know now) and the deck screen, the
// touch browser or Settings below. djay plays behind it; Wave follows djay's OSC and the controller, and only
// draws while something on screen moves.
#pragma once

#include "app/gig.h"
#include "app/updater.h"
#include "core/wifi.h"
#include "host/embed.h"
#include "core/idle.h"
#include "host/midi.h"

#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include <array>

#include <functional>
#include <map>
#include <memory>
#include <optional>

class QLabel;
class QPushButton;
class QStackedWidget;
class QFrame;
class QScreen;

namespace wave {

class Session;
class Canvas;
class BrowserPage;
class SettingsPage;
class SetupGuide;
class WindowsPage;
class Segmented;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(Session *session, QWidget *parent = nullptr);
    ~MainWindow() override;

    Session *session() const { return session_; }
    Canvas *canvas() const { return canvas_; }
    BrowserPage *browser() const { return browser_; }
    touch::Guard &touchGuard() { return touch_; }
    midi::Listener *midi() const { return midi_; }
    void useController(midi::Listener *listener);
    bool controllerSeen() const { return controllerSeen_; }

    // What Settings changes.
    void setView(const QString &key, const QVariant &value);
    void setCount(int count);
    void setDeckOrder(const QString &order);
    void setColoursChanged();
    void setScale(double scale);
    void setOnTop(bool on);
    void selectScreen(const QString &key);
    void changeFullscreen(bool on);
    void zoomBy(double factor);
    void toggleSettings();
    void toggleWifi();                    // WI-FI: Windows' own Wi-Fi settings, shown inside Wave
    void showPage(const QString &name);   // "settings", "browser" or a settings page by name
    void showDjay();                      // djay in front; the WAVE button over it comes back
    void openStreaming(const QString &source);   // djay in front with its library on "beatport" or "spotify"
    void checkForUpdate(bool asked);
    void installWave();
    void openLog();
    void sendDiagnostics();
    void showPowerMenu();
    void restartDjay();                   // djay closed and started again; Wave stays
    void quitToDesktop();                 // djay and Wave closed, Windows' desktop left (appliance)
    void signOut();                       // djay closed, then this account signed out (appliance)
    void startDesktop();                  // Windows' desktop behind Wave, which stays in front
    void openGuide();                     // the set-up guide: checks, djay, Beatport, Spotify, four decks
    void stepBack();                      // not on top for now: a Windows window is about to open
    // Out of the way so Windows can be used (the desktop, the Store, Settings), djay and Wave still running; BACK TO
    // WAVE stays at the top of the screen and puts Wave back as it was. ``open`` is what to show ({} = the desktop).
    void stepAway(const QString &what, const QString &open = {});
    void openWindowsWifi();               // Windows' Wi-Fi settings taken into Wave's WI-FI page (host/embed)
    void closeWindowsWifi();              // DONE: closed, and the decks again
    void backToWave();
    bool steppedAway() const;   // BACK TO WAVE is showing
    void toggleKeyboard();
    void showKeyboard();
    void powerOff(bool restart);
    void persist();
    void firstRun();
    void learn(midi::Kind kind, int deck = -1);   // the next control moved on the controller becomes ``kind`` (of ``deck``)
    void clearLearned();
    QString learnedSummary() const;
    void showBanner(const QString &text, const QString &tone = "info", const QString &action = {},
                    std::function<void()> callback = {}, int timeoutMs = 0, const QString &key = {}, const QString &brief = {});
    void hideBanner(const QString &key = {});
    QString controllerSummary() const;
    void grabController();   // tells djay's bridge whose the controller's browser controls are
    QString pillText() const;

protected:
    void closeEvent(QCloseEvent *) override;
    void changeEvent(QEvent *) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
    bool eventFilter(QObject *, QEvent *) override;

private:
    QPushButton *toolbarButton(const QString &title, std::function<void()> action);
    void frame();
    void paceFrames();
    void watch();                         // four times a second: djay, OSC, the decks
    void rest();                          // the screen awake through a set; asleep when left alone
    void blackScreen(bool on);            // black until touched
    void readouts();                      // once a second: clock, battery
    void updateStatus();
    void syncNav();
    void browse(bool byKnob = false);
    void toggleBrowser(bool byKnob = false);
    void escape();
    void onController(midi::Kind kind, int value, int deck);
    void syncLoadTargets();
    void comeBack();                      // after djay took the foreground to load a track
    bool deckPlaying();                   // and says so: nothing closes under a playing deck
    void closeDjayThen(std::function<void(bool closed)> then);   // asked to close, given 8 seconds
    void showDjayButtons(bool on);        // WAVE, over djay where its own DJAY button was, and KEYBOARD beside it
    void leaveDjay();                     // djay is no longer the screen: its buttons, keyboard and library size go back
    void toggleDjayKeyboard();            // KEYBOARD over djay: Windows' touch keyboard, allowed again while it is up
    void closeDjayKeyboard();
    void allowKeyboard();                 // out of Wave: Windows' keyboard allowed, and up by itself in a text box
    void watchKeyboard();                 // who is in front: that, or Wave's own keyboard setting back
    void raiseKeyboard();                 // the touch keyboard, or the On-Screen Keyboard if that doesn't come
    void openChip();
    void openBrightness();
    void openPlayer(int deck);   // a deck's player settings in djay, as on a CDJ: quantize, master tempo, range...
    void pollWifi();                      // what Windows says about Wi-Fi now, for the toolbar's icon
    void showWifi(const wifi::Status &status);
    void keepWindowsWifi();               // finds Windows' window, then keeps it filling the page
    QRect windowsSpace() const;           // the page's space for it, in physical pixels inside Wave
    void offerUpdate();
    void ensureDisplay();
    void bind(QScreen *screen);
    void leaveFullscreen();
    void toggleFullscreen();

    Session *session_;
    touch::Guard touch_;
    Updater updater_;
    midi::Listener *midi_ = nullptr;
    QWidget *root_;
    QFrame *toolbar_;
    Segmented *count_;
    QPushButton *browseButton_, *djayButton_, *restartButton_, *brightnessButton_, *wifiButton_ = nullptr, *installButton_, *updateButton_, *settingsButton_, *minimiseButton_, *closeButton_,
        *keyboardButton_ = nullptr;
    QLabel *status_, *battery_, *clock_;
    std::function<void()> bannerCallback_;
    QPushButton *chip_ = nullptr;         // the message in a word or two; openChip() says it all
    QPointer<QFrame> chipBox_;
    QPointer<QLabel> chipText_;
    QString bannerText_, bannerAction_;
    QString bannerKey_;
    QTimer bannerTimer_, frameTimer_, watchTimer_, clockTimer_, screenTimer_, updateTimer_, saveTimer_, fieldTimer_, keepAway_;
    QStackedWidget *pages_;
    Canvas *canvas_;
    BrowserPage *browser_;
    SettingsPage *settings_ = nullptr;
    SetupGuide *guide_ = nullptr;
    WindowsPage *wifiPage_ = nullptr;
    QTimer embedTimer_;
    std::optional<host::embed::Embedded> embedded_;   // Windows' window, while it is inside Wave
    double embedWaitUntil_ = 0;
    bool wifiPolling_ = false;
    int wifiTick_ = 0;
    QWidget *dimmer_;

    std::optional<Update> update_;
    bool updating_ = false, checkAsked_ = false;
    std::optional<bool> plugged_;
    bool onTop_ = false, powering_ = false, steppedBack_ = false, djayShown_ = false;
    QPushButton *backButton_ = nullptr, *djayKeyboardButton_ = nullptr;   // over djay
    QPushButton *awayButton_ = nullptr;   // BACK TO WAVE, over Windows while Wave stepped away
    bool streaming_ = false;              // djay was opened on a streaming service: a track on a deck comes back
    bool djayKeyboard_ = false;           // Wave brought one up over djay
    QString fieldSeen_;                   // the text box it last came up for: put away, it stays away
    std::optional<int> touchModeBefore_;  // Windows' touch keyboard setting, changed for it
    double reclaimUntil_ = 0;            // djay was handed a track: Wave takes the foreground back until then
    double startedAt_ = 0, djayStartedAt_ = 0;
    bool restartHinted_ = false;
    bool closingDjay_ = false;            // RESTART DJAY, SIGN OUT or QUIT TO DESKTOP under way
    IdleRest idle_;
    QWidget *black_ = nullptr;
    bool awake_ = false;                  // Windows has been told to keep the screen on
    uint32_t lastInput_ = 0;
    double restTick_ = 0;
    std::array<double, 4> restPositions_{-1, -1, -1, -1};
    std::optional<midi::Kind> learning_;
    int learningDeck_ = -1;
    bool controllerSeen_ = false;
    QPointer<QScreen> connectedScreen_;
    bool holdWindowed_ = false;
    double boundAt_ = -1e9;
    double infoAt_ = 0;
};

QString screenKey(const QScreen *screen);

}  // namespace wave
