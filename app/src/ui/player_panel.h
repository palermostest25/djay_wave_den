// The player settings a CDJ-3000 has on its touch screen, for djay's decks: QUANTIZE and its beat value, MASTER TEMPO
// (djay's key lock), SLIP, VINYL (the jog wheel's mode), BEAT JUMP and the TEMPO RANGE. ALL sets every deck at once;
// a deck's own tab then changes just that deck. What is lit is djay's own state, and follows changes made in djay.
#pragma once

#include <QFrame>
#include <QVariant>

#include <functional>
#include <vector>

class QLabel;
class QPushButton;

namespace wave {

class Session;
struct PlayerSettings;

class PlayerPanel : public QFrame {
    Q_OBJECT
public:
    // deck: the tab shown first, 0-3, or -1 for ALL.
    PlayerPanel(Session *session, int deck, QWidget *parent = nullptr);
    int deck() const { return deck_; }
    void showDeck(int deck);   // -1: ALL

private:
    struct Choice { QPushButton *button; QString what; double value; };
    void refresh();
    std::vector<int> targets() const;   // the decks a change goes to
    void apply(const QString &what, double value);
    QPushButton *tile(const QString &text, const QString &what);
    QWidget *pills(const QString &what, const std::vector<std::pair<QString, double>> &options);

    Session *session_;
    int deck_ = -1;
    std::vector<std::pair<QPushButton *, int>> tabs_;
    std::vector<std::pair<QPushButton *, QString>> tiles_;   // on/off: quantize, keylock, slip, vinyl
    std::vector<Choice> choices_;                            // values: qbeats, jump, range
    QWidget *rangeRow_ = nullptr;
    QLabel *note_ = nullptr;
};

// Lit, half lit (some decks of ALL) or off, from what each target deck says (-1: unknown).
enum class Lit { Off, Some, On };
Lit litFrom(const std::vector<double> &values, double want);

}  // namespace wave
