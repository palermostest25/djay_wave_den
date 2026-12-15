#include "ui/player_panel.h"

#include "app/session.h"
#include "ui/widgets.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace wave {

namespace {

// As a CDJ-3000's touch screen: dark, rounded tiles, the ones that are on lit.
const char *kStyle = R"(
QFrame#playerSheet { background:#111316; border:1px solid #2a2f36; border-radius:22px; }
QFrame#playerSheet QLabel { background:transparent; color:#f2f4f6; }
QLabel#playerTitle { font-size:13px; font-weight:700; color:#7d858e; letter-spacing:2px; }
QLabel#playerHeading { font-size:12px; font-weight:700; color:#7d858e; letter-spacing:1px; }
QLabel#playerNote { font-size:12px; color:#6b737c; }
QFrame#playerTabs { background:#1a1d22; border:1px solid #262a30; border-radius:16px; }
QFrame#playerTabs QPushButton { border:0; border-radius:12px; background:transparent; color:#9aa3ad; font-size:14px; font-weight:700;
                                min-height:40px; padding:0 18px; }
QFrame#playerTabs QPushButton[lit="on"] { background:#2b3038; color:#ffffff; }
QPushButton#playerTile { background:#1b1e23; border:1px solid #2a2f36; border-radius:16px; color:#c9ced4; font-size:15px; font-weight:800;
                         min-height:72px; min-width:132px; letter-spacing:1px; }
QPushButton#playerTile[lit="on"] { background:#1a79eb; border-color:#4b9bff; color:#ffffff; }
QPushButton#playerTile[lit="some"] { background:#18263a; border-color:#1a79eb; color:#d6e6ff; }
QPushButton#playerPill { background:#1b1e23; border:1px solid #2a2f36; border-radius:13px; color:#b4bcc5; font-size:14px; font-weight:700;
                         min-height:46px; min-width:58px; padding:0 8px; }
QPushButton#playerPill[lit="on"] { background:#f2f4f6; border-color:#ffffff; color:#0b0c0e; }
QPushButton#playerPill[lit="some"] { border-color:#9aa3ad; color:#f2f4f6; }
)";

void setLit(QPushButton *b, Lit lit) {
    const char *value = lit == Lit::On ? "on" : lit == Lit::Some ? "some" : "off";
    if (b->property("lit").toString() == QLatin1String(value)) return;
    b->setProperty("lit", QLatin1String(value));
    b->style()->unpolish(b);
    b->style()->polish(b);
}

QString rangeText(double r) { return QStringLiteral("±%1").arg(r * 100, 0, 'g', 3); }

double settingOf(const PlayerSettings &p, const QString &what) {
    if (what == QLatin1String("quantize")) return p.quantize;
    if (what == QLatin1String("keylock")) return p.keyLock;
    if (what == QLatin1String("slip")) return p.slip;
    if (what == QLatin1String("vinyl")) return p.vinyl;
    if (what == QLatin1String("qbeats")) return p.quantizeBeats;
    if (what == QLatin1String("jump")) return p.jumpBeats;
    if (what == QLatin1String("range")) return p.range;
    return -1;
}

}  // namespace

Lit litFrom(const std::vector<double> &values, double want) {
    int yes = 0, known = 0;
    for (double v : values) {
        if (v < 0) continue;
        ++known;
        if (std::abs(v - want) < 1e-3) ++yes;
    }
    if (!known || !yes) return Lit::Off;
    return yes == known ? Lit::On : Lit::Some;
}

PlayerPanel::PlayerPanel(Session *session, int deck, QWidget *parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), session_(session) {
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);   // the sheet's rounded corners
    setStyleSheet(QString::fromLatin1(kStyle));
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto *sheet = new QFrame;
    sheet->setObjectName("playerSheet");
    outer->addWidget(sheet);
    auto *body = new QVBoxLayout(sheet);
    body->setContentsMargins(26, 20, 26, 22);
    body->setSpacing(14);

    // ALL, then each deck djay reports.
    auto *top = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("PLAYER"));
    title->setObjectName("playerTitle");
    top->addWidget(title);
    top->addStretch(1);
    auto *tabs = new QFrame;
    tabs->setObjectName("playerTabs");
    auto *tabRow = new QHBoxLayout(tabs);
    tabRow->setContentsMargins(4, 4, 4, 4);
    tabRow->setSpacing(2);
    for (int d = -1; d < 4; ++d) {
        if (d >= 0 && !session_->flags(d).player.known()) continue;
        auto *b = new QPushButton(d < 0 ? QStringLiteral("ALL") : QStringLiteral("DECK %1").arg(d + 1));
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, [this, d] { showDeck(d); });
        tabRow->addWidget(b);
        tabs_.emplace_back(b, d);
    }
    top->addWidget(tabs);
    body->addLayout(top);

    auto *grid = new QGridLayout;
    grid->setSpacing(10);
    grid->addWidget(tile(QStringLiteral("QUANTIZE"), QStringLiteral("quantize")), 0, 0);
    grid->addWidget(tile(QStringLiteral("MASTER\nTEMPO"), QStringLiteral("keylock")), 0, 1);
    grid->addWidget(tile(QStringLiteral("SLIP"), QStringLiteral("slip")), 0, 2);
    grid->addWidget(tile(QStringLiteral("VINYL"), QStringLiteral("vinyl")), 0, 3);
    body->addLayout(grid);

    auto heading = [&](const QString &text) {
        auto *l = new QLabel(text);
        l->setObjectName("playerHeading");
        body->addWidget(l);
    };
    heading(QStringLiteral("QUANTIZE BEAT"));
    body->addWidget(pills(QStringLiteral("qbeats"), {{QStringLiteral("1/8"), .125}, {QStringLiteral("1/4"), .25}, {QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1}}));
    heading(QStringLiteral("BEAT JUMP"));
    body->addWidget(pills(QStringLiteral("jump"), {{QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1}, {QStringLiteral("2"), 2}, {QStringLiteral("4"), 4},
                                                   {QStringLiteral("8"), 8}, {QStringLiteral("16"), 16}, {QStringLiteral("32"), 32}}));
    std::vector<std::pair<QString, double>> ranges;
    for (int d = 0; d < 4 && ranges.empty(); ++d)
        for (double r : session_->flags(d).player.ranges) ranges.emplace_back(rangeText(r), r);
    if (!ranges.empty()) {
        rangeRow_ = new QWidget;
        auto *rl = new QVBoxLayout(rangeRow_);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(10);
        auto *h = new QLabel(QStringLiteral("TEMPO RANGE"));
        h->setObjectName("playerHeading");
        rl->addWidget(h);
        rl->addWidget(pills(QStringLiteral("range"), ranges));
        body->addWidget(rangeRow_);
    }
    note_ = new QLabel;
    note_->setObjectName("playerNote");
    note_->setWordWrap(true);
    body->addWidget(note_);

    connect(session_, &Session::changed, this, &PlayerPanel::refresh);
    showDeck(deck);
}

QPushButton *PlayerPanel::tile(const QString &text, const QString &what) {
    auto *b = new QPushButton(text);
    b->setObjectName("playerTile");
    b->setFocusPolicy(Qt::NoFocus);
    connect(b, &QPushButton::clicked, this, [this, b, what] {
        // On for all of them unless all are on already, as a CDJ's button toggles.
        apply(what, b->property("lit").toString() == QLatin1String("on") ? 0 : 1);
    });
    tiles_.emplace_back(b, what);
    return b;
}

QWidget *PlayerPanel::pills(const QString &what, const std::vector<std::pair<QString, double>> &options) {
    auto *row = new QWidget;
    auto *l = new QHBoxLayout(row);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);
    for (const auto &[text, value] : options) {
        auto *b = new QPushButton(text);
        b->setObjectName("playerPill");
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, [this, what, value = value] { apply(what, value); });
        l->addWidget(b);
        choices_.push_back({b, what, value});
    }
    l->addStretch(1);
    return row;
}

std::vector<int> PlayerPanel::targets() const {
    std::vector<int> out;
    for (int d = 0; d < 4; ++d)
        if ((deck_ < 0 || deck_ == d) && session_->flags(d).player.known()) out.push_back(d);
    return out;
}

void PlayerPanel::apply(const QString &what, double value) {
    // The tempo range is one for every deck in djay: sent once.
    const std::vector<int> decks = what == QLatin1String("range") && !targets().empty() ? std::vector<int>{targets().front()} : targets();
    for (int d : decks) session_->setPlayer(d, what, value);
}

void PlayerPanel::showDeck(int deck) {
    deck_ = deck;
    for (auto &[b, d] : tabs_) setLit(b, d == deck_ ? Lit::On : Lit::Off);
    refresh();
}

void PlayerPanel::refresh() {
    const std::vector<int> decks = targets();
    auto values = [&](const QString &what) {
        std::vector<double> v;
        for (int d : decks) v.push_back(settingOf(session_->flags(d).player, what));
        return v;
    };
    for (auto &[b, what] : tiles_) {
        const std::vector<double> v = values(what);
        b->setVisible(std::any_of(v.begin(), v.end(), [](double x) { return x >= 0; }));
        setLit(b, litFrom(v, 1));
    }
    for (const Choice &c : choices_) setLit(c.button, litFrom(values(c.what), c.value));
    note_->setText(deck_ < 0 ? QStringLiteral("ALL sets every deck; a deck's own tab then changes just that one. djay has one tempo range for every deck.")
                             : QStringLiteral("Deck %1 only. djay has one tempo range for every deck.").arg(deck_ + 1));
}

}  // namespace wave
