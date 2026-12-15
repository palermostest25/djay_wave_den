#include "ui/settings_page.h"

#include "app/gig.h"
#include "app/dj_account.h"
#include "app/install.h"
#include "app/session.h"
#include "app/updater.h"
#include "host/djay.h"
#include "host/midi.h"
#include "ui/canvas.h"
#include "ui/mainwindow.h"
#include "ui/widgets.h"

#include <QColorDialog>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QScreen>
#include <QScrollArea>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

namespace wave {
namespace {

const char *kRepo = "https://github.com/palermostest25/djay_wave_den";

// One settings page: cards of rows.
class Page : public QScrollArea {
public:
    explicit Page(const QString &title) {
        setWidgetResizable(true);
        setFrameShape(QFrame::NoFrame);
        auto *body = new QWidget;
        body->setObjectName("settingsBody");
        column_ = new QVBoxLayout(body);
        column_->setContentsMargins(4, 4, 18, 24);
        column_->setSpacing(16);
        auto *heading = new QLabel(title);
        heading->setObjectName("pageHeading");
        column_->addWidget(heading);
        column_->addStretch();
        setWidget(body);
    }
    QVBoxLayout *card(const QString &title = {}) {
        auto *card = new QFrame;
        card->setObjectName("card");
        card_ = new QVBoxLayout(card);
        card_->setContentsMargins(22, 14, 22, 14);
        card_->setSpacing(0);
        if (!title.isEmpty()) {
            auto *label = new QLabel(title.toUpper());
            label->setObjectName("cardTitle");
            card_->addWidget(label);
        }
        column_->insertWidget(column_->count() - 1, card);
        rows_ = 0;
        return card_;
    }
    // Title and help at the left, the control at the right. Tapping the words flips a switch.
    QLabel *row(const QString &title, QWidget *control = nullptr, const QString &help = {}) {
        auto *row = new QFrame;
        row->setObjectName("row");
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0, 12, 0, 12);
        line->setSpacing(24);
        auto *words = new QVBoxLayout;
        words->setSpacing(3);
        auto *name = new QLabel(title);
        name->setObjectName("rowTitle");
        name->setWordWrap(true);
        words->addWidget(name);
        auto *text = new QLabel(help);
        text->setObjectName("rowHelp");
        text->setWordWrap(true);
        words->addWidget(text);
        // Only now, inside its row: a label made visible without a parent opens as a window of its own (Wave's startup
        // flashed one per row on Windows).
        if (help.isEmpty()) text->hide();
        line->addLayout(words, 1);
        if (control) {
            line->addWidget(control, 0, Qt::AlignVCenter | Qt::AlignRight);
            if (auto *sw = qobject_cast<Switch *>(control)) {
                sw->setAccessibleName(title);
                name->installEventFilter(new Toggler(sw, name));
            }
        }
        if (rows_++) {
            auto *rule = new QFrame;
            rule->setObjectName("rule");
            rule->setFixedHeight(1);
            card_->addWidget(rule);
        }
        card_->addWidget(row);
        return text;
    }
    QVBoxLayout *current() const { return card_; }

private:
    struct Toggler : QObject {
        Toggler(Switch *sw, QObject *parent) : QObject(parent), sw(sw) {}
        bool eventFilter(QObject *, QEvent *e) override {
            if (e->type() == QEvent::MouseButtonRelease) sw->toggle();
            return false;
        }
        Switch *sw;
    };
    QVBoxLayout *column_, *card_ = nullptr;
    int rows_ = 0;
};

QWidget *buttons(std::initializer_list<QWidget *> items) {
    auto *holder = new QWidget;
    holder->setObjectName("buttons");
    auto *line = new QHBoxLayout(holder);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(10);
    for (QWidget *w : items) line->addWidget(w);
    return holder;
}

QPushButton *action(const QString &title, std::function<void()> f) {
    QPushButton *b = button(title);
    QObject::connect(b, &QPushButton::clicked, b, f);
    return b;
}

}  // namespace

SettingsPage::SettingsPage(MainWindow *window) : window_(window) {
    setObjectName("settings");
    setAttribute(Qt::WA_StyledBackground);
    build();
}

void SettingsPage::build() {
    Session *session = window_->session();
    Settings &s = session->settings;
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(30, 20, 30, 20);
    column->setSpacing(16);
    auto *top = new QHBoxLayout;
    auto *heading = new QLabel(QStringLiteral("Settings"));
    heading->setObjectName("pageTitle");
    top->addWidget(heading);
    top->addStretch();
    QPushButton *done = action(QStringLiteral("DONE"), [this] { window_->toggleSettings(); });
    done->setObjectName("primary");
    top->addWidget(done);
    column->addLayout(top);
    auto *body = new QHBoxLayout;
    body->setSpacing(22);
    menu_ = new QListWidget;
    menu_->setObjectName("settingsMenu");
    menu_->setAccessibleName(QStringLiteral("Settings sections"));
    menu_->setFixedWidth(240);
    menu_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    stack_ = new QStackedWidget;
    stack_->setObjectName("settingsPages");
    connect(menu_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
    body->addWidget(menu_);
    body->addWidget(stack_, 1);
    column->addLayout(body, 1);

    auto page = [this](const QString &name, const QString &title) {
        auto *p = new Page(title);
        stack_->addWidget(p);
        menu_->addItem(name);
        return p;
    };
    auto sw = [this, &s](const QString &key, std::function<void(bool)> changed = {}) {
        auto *control = new Switch(s.flag(key));
        connect(control, &Switch::toggled, this, changed ? changed : std::function<void(bool)>([this, key](bool v) { window_->setView(key, v); }));
        refreshers_.push_back([control, &s, key] { control->setQuietly(s.flag(key)); });
        return control;
    };
    auto seg = [this, &s](const QString &key, const std::vector<std::pair<QString, QVariant>> &options) {
        auto *control = new Segmented(options, s.view(key));
        connect(control, &Segmented::changed, this, [this, key](const QVariant &v) { window_->setView(key, v); });
        refreshers_.push_back([control, &s, key] { control->setValue(s.view(key)); });
        return control;
    };

    // DISPLAY ------------------------------------------------------------------------------------------
    Page *p = page(QStringLiteral("DISPLAY"), QStringLiteral("Display"));
    p->card(QStringLiteral("Screen"));
    screens_ = combo({}, {}, QStringLiteral("Target monitor"));
    connect(screens_, &QComboBox::activated, this, [this](int i) { window_->selectScreen(screens_->itemData(i).toString()); });
    p->row(QStringLiteral("Monitor"), screens_, QStringLiteral("Wave fills this screen whenever it is connected."));
    fullscreen_ = new Switch(s.fillDisplay());
    connect(fullscreen_, &Switch::toggled, this, [this](bool on) { window_->changeFullscreen(on); });
    p->row(QStringLiteral("Full screen"), fullscreen_, QStringLiteral("Wave opens filling the whole monitor, taskbar included, and stays so."));
    p->row(QStringLiteral("Keep Wave on top"), sw("always_on_top"), QStringLiteral("Other windows never cover the decks. DJAY at the top shows djay itself; tap Wave to come back."));
    p->row(QStringLiteral("Booth dimmer"), seg("dim", {{"100%", 1.0}, {"80%", .8}, {"60%", .6}, {"40%", .4}}),
           QStringLiteral("Darken the whole screen in a dark booth."));
    p->card(QStringLiteral("Keyboard"));
    if (touch::available()) {
        p->row(QStringLiteral("Typing in the browser"),
               seg("keyboard", {{QStringLiteral("Wave's keyboard"), "wave"}, {QStringLiteral("Windows touch keyboard"), "windows"}}),
               QStringLiteral("Wave's own keys under the search box, or Windows' touch keyboard, which comes up when you tap a text box."));
        touchMode_ = new Segmented({{QStringLiteral("Never"), touch::kNever}, {QStringLiteral("When no keyboard is attached"), touch::kNoKeyboard}},
                                   touch::mode());
        connect(touchMode_, &Segmented::changed, this, [this](const QVariant &v) { window_->touchGuard().choose(v.toInt()); });
        p->row(QStringLiteral("Windows shows its touch keyboard"), touchMode_, QStringLiteral("Windows' own setting, for typing in every app."));
        p->row(QStringLiteral("Turn Windows' keyboard off while Wave runs"), sw("touch_keyboard_off"),
               QStringLiteral("With Wave's keyboard chosen: off when Wave starts, back as it was when Wave closes."));
    } else {
        p->row(QStringLiteral("Typing in the browser"), nullptr, QStringLiteral("Wave's own keys come up under the search box: tap ABC."));
    }
    p->card(QStringLiteral("Decks"));
    count_ = new Segmented({{QStringLiteral("2 decks"), 2}, {QStringLiteral("4 decks"), 4}}, s.deckCount());
    connect(count_, &Segmented::changed, this, [this](const QVariant &v) { window_->setCount(v.toInt()); });
    p->row(QStringLiteral("Layout"), count_, QStringLiteral("Two or four stacked waveforms."));
    order_ = combo({{QStringLiteral("FLX10 · 3, 1, 2, 4"), "3,1,2,4"}, {QStringLiteral("Numeric · 1, 2, 3, 4"), "1,2,3,4"},
                    {QStringLiteral("Paired · 1, 3, 2, 4"), "1,3,2,4"}, {QStringLiteral("Reverse · 4, 3, 2, 1"), "4,3,2,1"}},
                   s.deckOrderText(), QStringLiteral("Deck order"));
    order_->setEditable(true);
    if (order_->findData(s.deckOrderText()) < 0) order_->setEditText(s.deckOrderText());
    connect(order_, &QComboBox::activated, this, [this](int i) { window_->setDeckOrder(order_->itemData(i).toString()); });
    connect(order_->lineEdit(), &QLineEdit::editingFinished, this, [this] {
        const int i = order_->findText(order_->currentText());
        window_->setDeckOrder(i >= 0 ? order_->itemData(i).toString() : order_->currentText().remove(' '));
    });
    p->row(QStringLiteral("Deck order"), order_, QStringLiteral("Top to bottom. Type your own, such as 2,1,4,3."));
    p->card(QStringLiteral("Text"));
    auto *scale = new Segmented({{QStringLiteral("Standard"), 1.0}, {QStringLiteral("Large"), 1.25}, {QStringLiteral("Larger"), 1.5},
                                 {QStringLiteral("Largest"), 2.0}}, s.number("settings_scale"));
    connect(scale, &Segmented::changed, this, [this](const QVariant &v) { window_->setScale(v.toDouble()); });
    p->row(QStringLiteral("Settings text"), scale, QStringLiteral("The size of everything on this page."));
    auto *ui = new Segmented({{QStringLiteral("Small"), .85}, {QStringLiteral("Standard"), 1.0}, {QStringLiteral("Large"), 1.25},
                              {QStringLiteral("Larger"), 1.5}}, s.uiScale());
    connect(ui, &Segmented::changed, this, [this, &s](const QVariant &v) { s.setUiScale(v.toDouble()); window_->setColoursChanged(); });
    p->row(QStringLiteral("Deck text"), ui, QStringLiteral("Cue flags, bar numbers and deck numbers on the waveforms."));

    // WAVEFORM -----------------------------------------------------------------------------------------
    p = page(QStringLiteral("WAVEFORM"), QStringLiteral("Waveform"));
    p->card(QStringLiteral("Source"));
    p->row(QStringLiteral("Waveform from"),
           seg("waveform_source", {{QStringLiteral("DJAY"), QStringLiteral("djay")},
                                   {QStringLiteral("WAVE"), QStringLiteral("wave")}}),
           QStringLiteral("DJAY: djay's own waveform and beat grid, read from inside djay. WAVE: Wave analyses the audio file "
                          "itself."));
    p->row(QStringLiteral("Waveform colours"),
           seg("waveform_colours", {{QStringLiteral("BY SECTION"), QStringLiteral("sections")},
                                    {QStringLiteral("BY SOUND"), QStringLiteral("rgb")}}),
           QStringLiteral("BY SECTION: as djay, a colour for each Intro, Buildup, Drop... BY SOUND: colours that follow the frequencies. "
                          "The Colours and Band colours below are for WAVE with BY SOUND."));
    p->card(QStringLiteral("View"));
    std::vector<std::pair<QString, QVariant>> zooms;
    for (int b : {4, 8, 16, 32, 64, 128, 256, 512})
        zooms.emplace_back(QStringLiteral("%1 %2 · %3 beats").arg(b / 4).arg(b == 4 ? "bar" : "bars").arg(b), b);
    zoom_ = combo(zooms, {}, QStringLiteral("Waveform zoom"));
    zoomChanged(s.number("zoom_beats"));
    connect(zoom_, &QComboBox::activated, this, [this](int i) { window_->setView("zoom_beats", zoom_->itemData(i).toDouble()); });
    p->row(QStringLiteral("Zoom"), zoom_, QStringLiteral("Also: pinch, scroll, or + and − on the keyboard."));
    p->row(QStringLiteral("Sampler knob zooms"), sw("sampler_zoom"),
           QStringLiteral("The controller's sampler volume knob: its middle is the zoom above, its ends 1 bar and 32 bars. "
                          "djay still hears it too, unless you unmap it in djay."));
    p->row(QStringLiteral("Sampler knob direction"),
           seg("sampler_zoom_reverse", {{QStringLiteral("Clockwise zooms in"), false}, {QStringLiteral("Clockwise zooms out"), true}}));
    p->row(QStringLiteral("Playhead"), seg("playhead", {{QStringLiteral("AZ · 32%"), .32}, {QStringLiteral("Centre"), .5}, {QStringLiteral("Left · 20%"), .2}}),
           QStringLiteral("Where the playing point sits across the lane."));
    auto *style = new Segmented({{QStringLiteral("Rekordbox"), "Rekordbox"}, {QStringLiteral("Wave classic"), "Wave classic"}}, s.text("style"));
    connect(style, &Segmented::changed, this, [this, &s](const QVariant &v) { s.setStyle(v.toString()); window_->setColoursChanged(); });
    p->row(QStringLiteral("Colours"), style, QStringLiteral("Rekordbox's three-band colours (as Rekordbox Wave), or Wave's brighter set."));
    auto pick = [this, &s](int band, const QString &name) {
        return action(name.toUpper(), [this, &s, band, name] {
            const QColor c = QColorDialog::getColor(s.colours()[size_t(band)], this, QStringLiteral("%1 waveform band").arg(name));
            if (c.isValid()) { s.setColour(band, c); window_->setColoursChanged(); }
        });
    };
    p->row(QStringLiteral("Band colours"), buttons({pick(0, "Low"), pick(1, "Mid"), pick(2, "High")}), QStringLiteral("Pick each band yourself."));
    p->card(QStringLiteral("Marks"));
    p->row(QStringLiteral("Beat and bar markers"), sw("grid"), QStringLiteral("Red downbeats, white beats, outside the waveform."));
    p->row(QStringLiteral("Bar numbers"), sw("bar_numbers"), QStringLiteral("Every fourth bar, under the lane."));
    p->row(QStringLiteral("Hot cues and memory cues"), sw("cues"), QStringLiteral("Coloured flags for djay's hot cues, and its start point."));
    p->row(QStringLiteral("Saved and live loops"), sw("loops"), QStringLiteral("Brackets for saved loops, shading while one plays."));
    p->card(QStringLiteral("Levels"));
    for (int band = 0; band < 3; ++band) {
        auto *spin = new QDoubleSpinBox;
        spin->setRange(.1, 3);
        spin->setSingleStep(.1);
        spin->setSuffix(QStringLiteral(" ×"));
        spin->setValue(s.gains()[size_t(band)]);
        spin->setMinimumWidth(160);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, &s, band](double v) { s.setGain(band, v); window_->setColoursChanged(); });
        static const char *names[] = {"Low", "Mid", "High"};
        p->row(QStringLiteral("%1 band level").arg(names[band]), spin);
    }

    // DECK INFO ----------------------------------------------------------------------------------------
    p = page(QStringLiteral("DECK INFO"), QStringLiteral("Deck information"));
    p->card();
    p->row(QStringLiteral("Information bar"), sw("deck_info"), QStringLiteral("Track, time, BPM, key and the whole-track overview under the lanes."));
    p->row(QStringLiteral("Artwork"), sw("artwork"), QStringLiteral("The sleeve beside each deck."));
    time_ = seg("time_mode", {{QStringLiteral("Remaining"), "remain"}, {QStringLiteral("Elapsed"), "elapsed"}});
    p->row(QStringLiteral("Time"), time_, QStringLiteral("Tap the time on a deck to flip it, too."));
    p->row(QStringLiteral("Key notation"), seg("key_notation", {{QStringLiteral("As djay"), "djay"}, {QStringLiteral("Alphanumeric 8A"), "alphanumeric"},
                                                        {QStringLiteral("Classic Am"), "classic"}}),
           QStringLiteral("On the decks and in the browser. Alphanumeric is the Camelot-style wheel."));
    p->row(QStringLiteral("Bar size"), seg("info_size", {{QStringLiteral("Compact"), .8}, {QStringLiteral("Standard"), 1.0}, {QStringLiteral("Large"), 1.25}}));
    p->row(QStringLiteral("End-of-track warning"), seg("end_warning", {{QStringLiteral("Off"), 0}, {QStringLiteral("15 s"), 15}, {QStringLiteral("30 s"), 30}, {QStringLiteral("60 s"), 60}}),
           QStringLiteral("The time turns red and the overview flashes."));
    p->row(QStringLiteral("Battery"), sw("battery"), QStringLiteral("Battery level in the top bar, and a warning when the charger comes out."));
    p->row(QStringLiteral("Song structure"), sw("segments"), QStringLiteral("djay's sections on each deck: the one playing (INTRO, DROP...) and the next."));
    p->row(QStringLiteral("Streamed tracks"), sw("live_level"),
           QStringLiteral("A track with no file Wave can read (TIDAL, Beatport...): its level drawn as it plays, nothing ahead of the playhead."));

    // BROWSER ------------------------------------------------------------------------------------------
    p = page(QStringLiteral("BROWSER"), QStringLiteral("Browser"));
    p->card();
    controller_ = p->row(QStringLiteral("Controller"), nullptr, QStringLiteral(" "));
    p->row(QStringLiteral("Open a playlist with"), seg("tap_to_open", {{QStringLiteral("Double tap"), "double"}, {QStringLiteral("Single tap"), "single"}}),
           QStringLiteral("Double tap lets a finger scroll the list and pick without opening anything by accident."));
    p->card(QStringLiteral("Controller"));
    p->row(QStringLiteral("Teach Wave your controller"), nullptr,
           QStringLiteral("Only needed if a control doesn't work by itself. Tap its button below, then turn or press it on the "
                          "controller. Wave hears the controller through djay."));
    learn_ = p->row(QStringLiteral("Learn"), buttons({action(QStringLiteral("KNOB"), [this] { window_->learn(midi::Kind::Browse); }),
                                                    action(QStringLiteral("PUSH"), [this] { window_->learn(midi::Kind::Press); }),
                                                    action(QStringLiteral("BACK"), [this] { window_->learn(midi::Kind::Back); }),
                                                    action(QStringLiteral("VIEW"), [this] { window_->learn(midi::Kind::View); }),
                                                    action(QStringLiteral("LOAD"), [this] { window_->learn(midi::Kind::Load); })}),
                    QStringLiteral(" "));
    p->row(QStringLiteral("Learn each deck's LOAD"), buttons({action(QStringLiteral("LOAD 1"), [this] { window_->learn(midi::Kind::Load, 0); }),
                                                           action(QStringLiteral("LOAD 2"), [this] { window_->learn(midi::Kind::Load, 1); }),
                                                           action(QStringLiteral("LOAD 3"), [this] { window_->learn(midi::Kind::Load, 2); }),
                                                           action(QStringLiteral("LOAD 4"), [this] { window_->learn(midi::Kind::Load, 3); })}),
           QStringLiteral("Each loads onto its own deck. The plain LOAD above picks an empty deck, else a stopped one."));
    p->row(QStringLiteral("Forget what Wave learned"), buttons({action(QStringLiteral("CLEAR"), [this] { window_->clearLearned(); })}));
    p->row(QStringLiteral("Open the controller even if Windows doesn't share it"), sw("midi_force", [this](bool on) { window_->setView("midi_force", on); }),
           QStringLiteral("Only if djay isn't using it: with classic Windows MIDI, whichever app opens a controller first keeps it."));

    // DJAY ---------------------------------------------------------------------------------------------
    p = page(QStringLiteral("DJAY"), QStringLiteral("djay Pro"));
    p->card(QStringLiteral("Connection"));
    status_ = p->row(QStringLiteral("Status"), nullptr, session->status().isEmpty() ? QStringLiteral(" ") : session->status());
    installed_ = p->row(QStringLiteral("djay"), nullptr, QStringLiteral(" "));
    p->row(QStringLiteral("Set up djay"), nullptr,
           QStringLiteral("Nothing to set up: Wave reads the decks from djay itself. Only if it can\u2019t: in djay, Settings > OSC, "
                          "IP address 127.0.0.1, port %1, then Start (needs djay PRO).").arg(session->oscPort()));
    auto *port = new QSpinBox;
    port->setRange(1024, 65535);
    port->setValue(session->oscPort());
    port->setMinimumHeight(44);
    connect(port, &QSpinBox::editingFinished, this, [this, port] {
        if (port->value() == window_->session()->oscPort()) return;
        window_->setView("osc_port", port->value());
        window_->session()->listen();
    });
    p->row(QStringLiteral("OSC port"), port, QStringLiteral("The port djay sends to (Settings › OSC in djay). 10000 unless you changed it."));
    auto *offset = new QSpinBox;
    offset->setRange(-500, 500);
    offset->setSingleStep(10);
    offset->setSuffix(QStringLiteral(" ms"));
    offset->setValue(int(s.number("osc_offset_ms")));
    offset->setMinimumHeight(44);
    connect(offset, &QSpinBox::valueChanged, this, [this](int v) { window_->setView("osc_offset_ms", v); });
    p->row(QStringLiteral("Waveform timing"), offset,
           QStringLiteral("If the beats you hear land before or after the playhead, move the waveforms by this much (+ moves them ahead)."));
    p->card(QStringLiteral("djay itself"));
    p->row(QStringLiteral("Start djay with Wave"), sw("start_djay"), QStringLiteral("djay starts when Wave does, if it isn't running."));
    p->row(QStringLiteral("djay"), buttons({action(QStringLiteral("SHOW DJAY"), [this] { window_->showDjay(); }),
                                             action(QStringLiteral("RESTART DJAY"), [this] { window_->restartDjay(); })}),
           QStringLiteral("SHOW DJAY puts djay in front, for anything only it can do (tap Wave to come back). RESTART DJAY closes and reopens it."));
    p->row(QStringLiteral("Set-up guide"), buttons({action(QStringLiteral("SET-UP GUIDE"), [this] { window_->openGuide(); })}),
           QStringLiteral("Checks, djay, Beatport and Spotify sign-in, four decks."));
    p->row(QStringLiteral("Loading"), nullptr,
           QStringLiteral("LOAD 1-4 in Wave's browser puts the track on that deck. A playing deck is never loaded onto."));

    // SYSTEM -------------------------------------------------------------------------------------------
    p = page(QStringLiteral("SYSTEM"), QStringLiteral("System"));
    if (install::offered()) {
        p->card(QStringLiteral("Install"));
        QPushButton *installWave = action(QStringLiteral("INSTALL WAVE"), [this] { window_->installWave(); });
        installWave->setObjectName("primary");
        p->row(QStringLiteral("Install djay Wave"), buttons({installWave}),
               QStringLiteral("This is the portable download. Install puts it in Program Files with Start menu and desktop shortcuts; "
                              "remove it from Windows' installed apps."));
    }
#ifdef Q_OS_WIN
    p->card(QStringLiteral("DJ account"));
    p->row(QStringLiteral("Rekordbox Wave's DJ account"), buttons({action(QStringLiteral("SET UP…"), [this] {
               window_->stepBack();   // Windows asks first
               if (const QString why = djaccount::open(); !why.isEmpty()) window_->showBanner(why, "warn", {}, {}, 8000);
           })}),
           QStringLiteral("Windows IoT: make that account start djay Wave, or give it back to Rekordbox Wave. Asks for administrator permission. "
                          "To make a whole computer a djay Wave box, use Make-DjayWaveBox.ps1 (README)."));
#endif
    bool wifiHere = session->demo();
#ifdef Q_OS_WIN
    wifiHere = true;
#endif
    if (wifiHere) {
        p->card(QStringLiteral("Network"));
        p->row(QStringLiteral("Wi-Fi"), buttons({action(QStringLiteral("WI-FI…"), [this] { window_->showPage(QStringLiteral("wifi")); }),
                                                 action(QStringLiteral("WINDOWS WI-FI"), [this] { window_->openWindowsWifi(); })}),
               QStringLiteral("The networks around, and joining one with its password. WINDOWS WI-FI is Windows' own list, which works even "
                              "when location is off; BACK TO WAVE at the top brings Wave back."));
        p->row(QStringLiteral("Wi-Fi icon at the top opens"),
               seg("wifi_picker", {{QStringLiteral("Wave's list"), QStringLiteral("wave")}, {QStringLiteral("Windows' list"), QStringLiteral("windows")}}),
               QStringLiteral("Windows' list needs no location permission."));
    }
    p->card(QStringLiteral("Windows"));
    p->row(QStringLiteral("Use Windows"), buttons({action(QStringLiteral("DESKTOP"), [this] { window_->stepAway(QStringLiteral("Windows' desktop")); }),
                                                  action(QStringLiteral("STORE UPDATES"), [this] {
                                                      window_->stepAway(QStringLiteral("the Microsoft Store"), QStringLiteral("ms-windows-store://downloadsandupdates"));
                                                  })}),
           QStringLiteral("To fix something in Windows (djay's update in the Microsoft Store, a setting) with djay and Wave still running. "
                          "BACK TO WAVE at the top of the screen puts Wave back, nothing restarted."));
    p->card(QStringLiteral("While Wave runs"));
    p->row(QStringLiteral("Sleep when nothing is playing"),
           seg("sleep_minutes", {{QStringLiteral("5 min"), 5.0}, {QStringLiteral("15 min"), 15.0}, {QStringLiteral("30 min"), 30.0}, {QStringLiteral("Never"), 0.0}}),
           QStringLiteral("With every deck stopped and the screen untouched this long, the screen goes black and the computer sleeps. Never while a deck plays."));
    p->card(QStringLiteral("Updates"));
    p->row(QStringLiteral("Check for updates"), sw("check_updates"), QStringLiteral("When Wave starts and every few hours. Never installs during playback."));
    p->row(QStringLiteral("Now"), buttons({action(QStringLiteral("CHECK FOR UPDATES"), [this] { window_->checkForUpdate(true); })}));
    p->card(QStringLiteral("Profiles"));
    QPushButton *importButton = action(QStringLiteral("IMPORT…"), [this, session] {
        const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Import profile"), {}, QStringLiteral("JSON profiles (*.json)"));
        if (file.isEmpty()) return;
        Settings imported;
        QString error;
        if (!imported.load(file, &error)) { QMessageBox::warning(this, QStringLiteral("Profile could not be loaded"), error); return; }
        session->settings = imported;
        window_->persist();
        window_->setColoursChanged();
        window_->setScale(session->settings.number("settings_scale"));
        refresh();
    });
    QPushButton *exportButton = action(QStringLiteral("EXPORT…"), [this, session] {
        const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export profile"), QStringLiteral("djay-wave.json"),
                                                          QStringLiteral("JSON profiles (*.json)"));
        QString error;
        if (!file.isEmpty() && !session->settings.save(file, &error)) QMessageBox::warning(this, QStringLiteral("Profile could not be saved"), error);
    });
    p->row(QStringLiteral("Settings profiles"), buttons({importButton, exportButton}), QStringLiteral("Take your setup to another computer."));
    p->card(QStringLiteral("Problems"));
    p->row(QStringLiteral("Log"),
           buttons({action(QStringLiteral("SEND TO GITHUB"), [this] { window_->sendDiagnostics(); }),
                    action(QStringLiteral("OPEN LOG"), [this] { window_->openLog(); })}),
           QStringLiteral("SEND TO GITHUB opens an issue filled in with what Wave did (your user and computer names left out): press Submit."));
    p->row(QStringLiteral("Report a problem"), buttons({action(QStringLiteral("OPEN GITHUB"), [] {
               QDesktopServices::openUrl(QUrl(QString::fromLatin1(kRepo) + "/issues/new/choose"));
           })}));
    p->row(QStringLiteral("Keys"), nullptr, QStringLiteral("F2 settings · F11 full screen · + / − zoom · Escape back"));

    // ABOUT --------------------------------------------------------------------------------------------
    p = page(QStringLiteral("ABOUT"), QStringLiteral("About"));
    QVBoxLayout *about = p->card();
    auto *title = new QLabel(QStringLiteral("djay Wave %1").arg(version()));
    title->setObjectName("aboutTitle");
    about->addWidget(title);
    auto *text = new QLabel(QStringLiteral("An XDJ-AZ style deck screen and touch browser for Algoriddim djay Pro. djay stays the audio engine and "
                                           "keeps your controller; Wave is the screen, fed by djay's OSC and its library. Native C++: light on the CPU, cool on a tablet."));
    text->setObjectName("rowHelp");
    text->setWordWrap(true);
    about->addWidget(text);
    p->row(QStringLiteral("Website"), buttons({action(QStringLiteral("GITHUB"), [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kRepo))); })}));
    QVBoxLayout *credits = p->card(QStringLiteral("Credits and licences"));
    auto *words = new QLabel(QStringLiteral(
        "The sibling of Rekordbox Wave, based on rkbx_wave by mrmilbe (MIT). Qt under the LGPL v3; SQLite. djay's key wheel and library "
        "layout as What's Now Playing (MIT) documents them. djay is a trademark of Algoriddim GmbH; Rekordbox, XDJ-AZ and DDJ-FLX10 "
        "of AlphaTheta Corporation. Wave is not affiliated with or endorsed by either."));
    words->setObjectName("rowHelp");
    words->setWordWrap(true);
    credits->addWidget(words);

    menu_->setCurrentRow(0);
    refreshScreens();
}

void SettingsPage::refresh() {
    Session *session = window_->session();
    const Settings &s = session->settings;
    for (const auto &r : refreshers_) r();
    if (count_) count_->setValue(s.deckCount());
    if (fullscreen_) fullscreen_->setQuietly(s.fillDisplay());
    if (touchMode_) touchMode_->setValue(touch::mode());
    if (zoom_) zoomChanged(s.number("zoom_beats"));
    if (controller_) controller_->setText(window_->controllerSummary());
    if (installed_) {
        const QString v = host::djayVersion();
        installed_->setText(!host::djayInstalled() ? QStringLiteral("djay Pro isn't installed on this computer")
                            : QStringLiteral("djay Pro%1 · %2").arg(v.isEmpty() ? QString() : ' ' + v,
                                                                     host::djayPid() ? QStringLiteral("running") : QStringLiteral("not running")));
    }
    if (learn_) learn_->setText(window_->learnedSummary());
    refreshScreens();
}

void SettingsPage::refreshScreens() {
    if (!screens_) return;
    const QString key = window_->session()->settings.displayKey();
    screens_->blockSignals(true);
    screens_->clear();
    screens_->addItem(QStringLiteral("Windowed · move freely"), QString());
    for (QScreen *screen : QGuiApplication::screens()) {
        const QRect r = screen->geometry();
        const double ratio = screen->devicePixelRatio();
        screens_->addItem(QStringLiteral("%1 · %2 × %3").arg(screen->name()).arg(std::lround(r.width() * ratio)).arg(std::lround(r.height() * ratio)),
                          screenKey(screen));
    }
    screens_->setCurrentIndex(std::max(0, screens_->findData(key)));
    screens_->blockSignals(false);
}

void SettingsPage::setStatus(const QString &text) {
    if (status_ && status_->text() != text) status_->setText(text.isEmpty() ? QStringLiteral(" ") : text);
}

void SettingsPage::zoomChanged(double beats) {
    if (!zoom_) return;
    int nearest = 0;
    for (int i = 1; i < zoom_->count(); ++i)
        if (std::abs(std::log2(zoom_->itemData(i).toDouble() / beats)) < std::abs(std::log2(zoom_->itemData(nearest).toDouble() / beats))) nearest = i;
    zoom_->blockSignals(true);
    zoom_->setCurrentIndex(nearest);
    zoom_->blockSignals(false);
}

void SettingsPage::openPage(const QString &name) {
    for (int row = 0; row < menu_->count(); ++row)
        if (menu_->item(row)->text() == name) menu_->setCurrentRow(row);
}

}  // namespace wave
