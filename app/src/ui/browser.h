// The touch browser, in the style of a deck's own: categories down the left (tracks, playlists, artists, keys,
// history, search), a back bar with tappable breadcrumbs and search across the top, drill-down lists and tracks in
// the middle, and the load bar below. djay's library is read on a worker of its own, so the waveforms never wait.
// LOAD 1-4 puts the track on that deck. A deck that is playing is never loaded onto.
#pragma once

#include "core/djaylib.h"

#include <QPointer>
#include <QThreadPool>
#include <QWidget>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QStackedWidget;
class QTableView;
class QTimer;

namespace wave {

class DeckButton;
class TrackModel;
class CategoryModel;
class NavTile;
class LoadBar;
class TouchKeyboard;
struct LibrarySnapshot;

class BrowserPage : public QWidget {
    Q_OBJECT
public:
    explicit BrowserPage(QWidget *parent = nullptr);
    ~BrowserPage() override;

    // The controller's knob, push and BACK driving this browser.
    int step(int delta);
    bool enter();
    bool goBack();
    void loadHighlighted(int deck = -1) { load(deck); }   // -1: an empty deck, else a stopped one
    bool showsList() const;
    void focusForKnob();
    void focusSearch();
    bool keyboardShown() const;
    void hideKeyboard();
    void reload();                           // djay's library read again (it changes as djay adds tracks)

    std::optional<DjayTrack> selectedTrack() const;
    void setOpenOn(const QString &mode) { openOn_ = mode; }
    void setKeyboard(const QString &which) { keyboardMode_ = which; }
    // What each deck has now (djay's title IDs), for the deck numbers on rows, why LOAD can't be used ("" if it can),
    // the deck buttons' order on screen and which decks are playing.
    void setDecks(const std::map<int, QString> &loaded, const QString &unavailable, const std::vector<int> &order = {},
                  const std::set<int> &playing = {});
    // The key to mix with (djay's key index) and its deck, 0-3; -1 when no deck says. Matching keys show green.
    void setMatchKey(int key, int deck);
    void showLoadStatus(const QString &text);
    void shutdown();
    int trackCount() const;

signals:
    void loadRequested(const wave::DjayTrack &track, int deck);
    void tracksRead(const std::vector<wave::DjayTrack> &files);   // every track with a file and a name beyond the file's
    void streamingRequested(const QString &source);               // BEATPORT or SPOTIFY: "beatport", "spotify"

private:
    struct View {
        QString kind;   // tracks, playlists, artists, keys, history
        QString id;     // a playlist, folder, artist, key or session; "" for the top
        bool operator==(const View &) const = default;
    };
    void navigate(const View &view, const QString &title, bool remember = true);
    void openCategory(const QString &kind);
    void tapped(int row);
    void openItem(int row);
    void backTo(int level);
    void setHeading();
    void refreshView();
    void sortBy(int column);
    QString matchName() const;
    void selectionChanged();
    void load(int deck);
    void syncDeckButtons();
    void checkSticks();   // a stick plugged in, pulled or rewritten: the libraries are read again
    QString lockedBecause(int deck) const;
    void toggleKeyboard();

    std::shared_ptr<std::unique_ptr<DjayLibrary>> library_;
    std::shared_ptr<const LibrarySnapshot> snapshot_;
    QThreadPool worker_, stickPool_;
    bool reading_ = false, closed_ = false, checkingSticks_ = false;
    int matchDeck_ = -1;
    QString openOn_ = "double", keyboardMode_ = "wave", kind_ = "TRACK", title_ = "TRACKS", unavailable_;
    View view_{"tracks", {}};
    std::vector<std::pair<QString, View>> trail_;
    std::pair<int, bool> sort_{1, false};  // column, descending
    std::optional<std::pair<int, double>> lastTap_, lastTrackTap_;

    std::map<QString, NavTile *> tiles_;
    QPushButton *back_;
    QWidget *crumbs_;
    QHBoxLayout *crumbRow_;
    QLineEdit *search_;
    QStackedWidget *stack_;
    CategoryModel *categories_;
    QListView *list_;
    TrackModel *model_;
    QTableView *table_;
    TouchKeyboard *keyboard_;
    QLabel *message_;
    LoadBar *loadBar_;
    QHBoxLayout *deckRow_ = nullptr;
    std::array<DeckButton *, 4> deckButtons_{};
    std::vector<int> deckOrder_;
    std::set<int> playing_;
    QTimer *debounce_;
    QTimer *sticks_;
};

}  // namespace wave
