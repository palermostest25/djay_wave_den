// A deck's player settings in djay, as a CDJ has them: QUANTIZE and its beat value, MASTER TEMPO (djay's key lock), the
// TEMPO RANGE, BEAT JUMP and SLIP. ALL sets every deck at once; a deck's own choice then changes just that deck. What
// is chosen is djay's own state, and follows changes made in djay; under ALL a row whose decks differ has none chosen.
#pragma once

#include <QFrame>
#include <QVariant>

#include <map>

class QLabel;

namespace wave {

class Session;
class Segmented;

class PlayerPanel : public QFrame {
    Q_OBJECT
public:
    // deck: the deck shown first, 0-3, or -1 for ALL.
    PlayerPanel(Session *session, int deck, QWidget *parent = nullptr);
    int deck() const { return deck_; }
    void showDeck(int deck);   // -1: ALL
    Segmented *row(const QString &what) const;   // "decks", "quantize", "keylock", "range", "jump", "slip"

private:
    void refresh();
    std::vector<int> targets() const;   // the decks a change goes to
    void apply(const QString &what, double value);

    Session *session_;
    int deck_ = -1;
    Segmented *decks_ = nullptr;
    struct Row { QLabel *label; Segmented *choice; };
    std::map<QString, Row> rows_;
};

}  // namespace wave
