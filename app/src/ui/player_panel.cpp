#include "ui/player_panel.h"

#include "app/session.h"
#include "ui/widgets.h"

#include <QGridLayout>
#include <QLabel>

#include <algorithm>
#include <cmath>
#include <optional>

namespace wave {

namespace {

// A deck's value for a row, -1 when djay didn't say.
double settingOf(const PlayerSettings &p, const QString &what) {
    if (what == QLatin1String("quantize")) return p.quantize < 0 ? -1 : p.quantize == 1 ? std::max(.125, p.quantizeBeats) : 0.0;
    if (what == QLatin1String("keylock")) return p.keyLock;
    if (what == QLatin1String("slip")) return p.slip;
    if (what == QLatin1String("jump")) return p.jumpBeats > 0 ? p.jumpBeats : -1;   // none until djay's length is first chosen
    if (what == QLatin1String("range")) return p.range > 0 ? p.range : -1;
    return -1;
}

}  // namespace

PlayerPanel::PlayerPanel(Session *session, int deck, QWidget *parent) : QFrame(parent, Qt::Popup), session_(session) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("chipBox");
    auto *layout = new QGridLayout(this);
    layout->setContentsMargins(22, 16, 22, 18);
    layout->setHorizontalSpacing(16);
    layout->setVerticalSpacing(12);
    auto *title = new QLabel(QStringLiteral("PLAYER"));
    title->setStyleSheet(QStringLiteral("font-weight:700; font-size:18px;"));
    layout->addWidget(title, 0, 0, 1, 2);

    int at = 1;
    auto add = [&](const QString &what, const QString &name, const std::vector<std::pair<QString, QVariant>> &options) {
        auto *label = new QLabel(name);
        label->setStyleSheet(QStringLiteral("color:#9aa3ad; font-size:14px; font-weight:600;"));
        auto *choice = new Segmented(options, options.front().second);
        choice->setMinimumHeight(52);
        layout->addWidget(label, at, 0);
        layout->addWidget(choice, at, 1);
        ++at;
        rows_[what] = {label, choice};
        return choice;
    };

    // ALL, then each deck djay reports.
    std::vector<std::pair<QString, QVariant>> decks{{QStringLiteral("ALL"), -1}};
    for (int d = 0; d < 4; ++d)
        if (session_->flags(d).player.known()) decks.emplace_back(QStringLiteral("DECK %1").arg(d + 1), d);
    decks_ = add(QStringLiteral("decks"), QStringLiteral("SET FOR"), decks);
    connect(decks_, &Segmented::changed, this, [this](const QVariant &v) { showDeck(v.toInt()); });

    const auto onOff = std::vector<std::pair<QString, QVariant>>{{QStringLiteral("OFF"), 0.0}, {QStringLiteral("ON"), 1.0}};
    const auto chosen = [this](const QString &what) {
        return [this, what](const QVariant &v) { apply(what, v.toDouble()); };
    };
    connect(add(QStringLiteral("quantize"), QStringLiteral("QUANTIZE"),
                {{QStringLiteral("OFF"), 0.0}, {QStringLiteral("1/8"), .125}, {QStringLiteral("1/4"), .25}, {QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1.0}}),
            &Segmented::changed, this, chosen(QStringLiteral("quantize")));
    connect(add(QStringLiteral("keylock"), QStringLiteral("MASTER TEMPO"), onOff), &Segmented::changed, this, chosen(QStringLiteral("keylock")));
    std::vector<std::pair<QString, QVariant>> ranges;
    for (int d = 0; d < 4 && ranges.empty(); ++d)
        for (double r : session_->flags(d).player.ranges)
            ranges.emplace_back(r >= .99 ? QStringLiteral("WIDE") : QStringLiteral("±%1").arg(r * 100, 0, 'g', 3), r);
    if (!ranges.empty())
        connect(add(QStringLiteral("range"), QStringLiteral("TEMPO RANGE\n(every deck)"), ranges), &Segmented::changed, this, chosen(QStringLiteral("range")));
    connect(add(QStringLiteral("jump"), QStringLiteral("BEAT JUMP"),
                {{QStringLiteral("1/2"), .5}, {QStringLiteral("1"), 1.0}, {QStringLiteral("2"), 2.0}, {QStringLiteral("4"), 4.0},
                 {QStringLiteral("8"), 8.0}, {QStringLiteral("16"), 16.0}, {QStringLiteral("32"), 32.0}}),
            &Segmented::changed, this, chosen(QStringLiteral("jump")));
    connect(add(QStringLiteral("slip"), QStringLiteral("SLIP"), onOff), &Segmented::changed, this, chosen(QStringLiteral("slip")));

    connect(session_, &Session::changed, this, &PlayerPanel::refresh);
    showDeck(deck);
}

Segmented *PlayerPanel::row(const QString &what) const {
    const auto it = rows_.find(what);
    return it == rows_.end() ? nullptr : it->second.choice;
}

std::vector<int> PlayerPanel::targets() const {
    std::vector<int> out;
    for (int d = 0; d < 4; ++d)
        if ((deck_ < 0 || deck_ == d) && session_->flags(d).player.known()) out.push_back(d);
    return out;
}

void PlayerPanel::apply(const QString &what, double value) {
    const std::vector<int> decks = targets();
    if (decks.empty()) return;
    if (what == QLatin1String("range")) { session_->setPlayer(decks.front(), what, value); return; }   // one for every deck in djay
    for (int d : decks) {
        if (what == QLatin1String("quantize")) {   // OFF, or on with that beat value
            if (value > 0) session_->setPlayer(d, QStringLiteral("qbeats"), value);
            session_->setPlayer(d, what, value > 0 ? 1 : 0);
        } else {
            session_->setPlayer(d, what, value);
        }
    }
}

void PlayerPanel::showDeck(int deck) {
    deck_ = deck;
    decks_->setValue(deck);
    refresh();
}

void PlayerPanel::refresh() {
    const std::vector<int> decks = targets();
    for (auto &[what, row] : rows_) {
        if (what == QLatin1String("decks")) continue;
        std::optional<double> same;
        bool known = false, differ = false;
        for (int d : decks) {
            const double v = settingOf(session_->flags(d).player, what);
            if (v < 0) continue;
            if (known && std::abs(*same - v) > 1e-3) differ = true;
            if (!known) same = v;
            known = true;
        }
        // Rows djay knows nothing of are hidden, except BEAT JUMP, which djay reports only once its length is chosen.
        const bool show = known || (what == QLatin1String("jump") && !decks.empty());
        row.label->setVisible(show);
        row.choice->setVisible(show);
        if (!known || differ) row.choice->clear();
        else row.choice->setValue(*same);
    }
}

}  // namespace wave
