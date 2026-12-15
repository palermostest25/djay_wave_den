// Everything the deck screen shows, kept up to date: djay's decks (from its OSC), each loaded track found in djay's
// library (its file, BPM, key, hot cues), Wave's own waveform of that file, the playback timelines, touch previews
// and the zoom. The window reads it to draw; nothing here draws.
#pragma once

#include "app/receiver.h"
#include "core/anlz.h"
#include "core/djaywave.h"
#include "core/djaylib.h"
#include "core/osc.h"
#include "core/settings.h"
#include "core/timeline.h"
#include "host/bridge.h"

#include <QFutureWatcher>
#include <QImage>
#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <array>
#include <atomic>
#include <map>
#include <memory>

namespace wave {

struct TrackInfo {
    QString path;                  // the audio file, "" when djay plays a stream or Wave can't find it
    QString title, artist, key, artwork, error;
    QString id;                    // djay's title ID, "" when not found in its library
};

// What djay reports about a deck beyond its position.
struct DeckStatus {
    bool loaded = false, playing = false;
    QString segment, upcoming;     // djay's song structure: Intro, Buildup, Drop, Breakdown, Outro...
    int songKey = -1, key = -1;    // djay's key index: the track's, and as it plays now
    double meterDb = -300;
};

// The deck's player settings as djay has them, as a CDJ's: -1 (or < 0) where this djay doesn't say.
struct PlayerSettings {
    int quantize = -1, keyLock = -1, slip = -1, vinyl = -1;   // 0 or 1
    double quantizeBeats = -1, jumpBeats = -1;                // in beats: 0.125 to 32
    double range = -1;                                        // the tempo fader's range: 0.08 is ±8% (djay: one for every deck)
    std::vector<double> ranges;                               // the ones djay offers
    bool known() const { return quantize >= 0 || keyLock >= 0 || slip >= 0; }
    bool operator==(const PlayerSettings &) const = default;
};

// What only the bridge says about a deck: the lamps on it, and a new track still on its way in.
// (Kept apart from DeckView, which starts over with every song, and a loading deck has none yet.)
struct DeckFlags {
    bool known = false;            // the bridge reports this deck
    bool sync = false, master = false, keySync = false;  // keySync: djay says this deck's key matches
    bool loading = false;          // djay is fetching the new track, or hasn't analysed a streamed one yet
    QString title, artist;         // that track
    PlayerSettings player;
};

// What djay knows of a loaded song beyond its waveform (the bridge reads it from djay): the sections (Intro, Buildup,
// Drop...), the vocal and kick-drum regions, and where the tempo and the key change.
struct SongStructure {
    std::vector<SongSection> sections;
    std::vector<std::pair<double, double>> vocal, kick;
    std::vector<std::pair<double, double>> tempo;   // (seconds, BPM) where the tempo changes; the first is the start
    std::vector<std::pair<double, int>> key;        // (seconds, djay key index) where the key changes
    bool known = false;
};

struct DeckView {
    std::shared_ptr<const Analysis> analysis;   // what is drawn
    std::shared_ptr<const Analysis> own;        // Wave's analysis of the song, where djay's waveform isn't used
    std::vector<Cue> cues;         // what is drawn: the library's, with the hot cues djay has on its pads now
    std::vector<Cue> filed;        // as djay's library has them
    std::vector<Beat> grid;        // djay's beat grid, from its bar and beat as the deck plays (else the track's BPM)
    TrackInfo meta;
    QString error;                 // why there is nothing to show, if so
    double currentBpm = 0, originalBpm = 0;
    PlaybackTimeline timeline{false};
    std::optional<DeckStatus> status;
    uint64_t generation = 0;       // a new number per track (and per live-level redraw), for caches
    uint64_t song = 0;             // djay's song counter this view was made for
    bool live = false;             // a streamed track: its waveform is the level heard so far
    double gridAnchor = 1e9;       // the beat grid's anchor (seconds) and number, as last built
    int gridNumber = 0;
};

class Session : public QObject {
    Q_OBJECT
public:
    static constexpr double kPreviewHold = 3.0, kPreviewReturn = .35;
    static constexpr double kKnobNear = 4.0, kKnobFar = 128.0;

    explicit Session(const QString &settingsPath, bool demo = false, QObject *parent = nullptr);
    ~Session() override;

    Settings settings;
    QString settingsPath;
    QString settingsError;
    bool save();

    const DeckView &deck(int i) const { return decks_[size_t(i)]; }
    std::vector<int> order() const { return settings.order(); }
    std::optional<double> position(int idx) const;
    std::optional<double> previewPosition(int idx) const;
    bool playing(int idx) const;
    bool animating() const;
    QString status() const { return status_; }
    bool connected() const;        // djay's OSC heard in the last couple of seconds
    bool everHeard() const { return osc_.lastPacket >= 0; }
    bool demo() const { return demo_; }
    int oscPort() const;
    QString listenError() const { return listenError_; }
    void listen();                 // (again) on the port in Settings
    Receiver *receiver() const { return receiver_; }
    // Decks djay streams positions for without having said what is loaded (Wave started after djay's tracks were
    // loaded: djay sends a song only when it changes).
    std::vector<int> decksWithoutSong() const;
    const osc::Decks &osc() const { return osc_; }

    double zoomBeats() const;
    double knobZoom(int value, bool reverse);
    void endKnobZoom() { knobBeats_.reset(); }
    void previewHold(int idx, double seconds);
    void previewRelease(int idx);

    // Hands a track to djay, which loads it on a deck that isn't playing.
    QString loadUnavailable() const;
    bool loadTrack(const DjayTrack &track, int deck = -1);  // deck 0-3, or -1: the first stopped one
    bool loading() const { return loading_.has_value(); }

    // The bridge inside djay (Windows): live decks from djay itself. The controller plays djay; Wave only shows it and loads tracks.
    host::Bridge *bridge() const { return bridge_; }
    bool bridgeConnected() const { return bridge_ && bridge_->connected(); }
    // The controller's browser controls: 1 to Wave (it is in front), 2 with every knob (learning), 0 to djay.
    void grabController(int level);
    // djay's own library, large, on "beatport" or "spotify"; "back" for its size from before. False if the bridge can't.
    bool showSource(const QString &source);
    // One of the deck's player settings in djay (deck 0-3): quantize 0|1, qbeats B, keylock 0|1, slip 0|1, jump B,
    // vinyl 0|1, range FRACTION. False without the bridge.
    bool setPlayer(int deck, const QString &what, double value);
    void bridgeState(const QJsonArray &decks);
    const SongStructure &structure(int deck) const { return structure_[size_t(deck)]; }
    void bridgeAnalysis(const QJsonObject &analysis);
    void bridgeWave(const QJsonObject &wave);   // djay's own waveform of a deck's song
    void refreshWaveforms();                    // after the waveform choice changed in Settings
    // What Rekordbox's collection and the sticks call each file: djay knows a file it was handed only by its name.
    void setKnownTracks(const std::vector<DjayTrack> &files);
    // Where the deck's file is, as djay's bridge reports it ("" otherwise).
    QString bridgePath(int deck) const { return pathHint_[size_t(deck)]; }

    const DeckFlags &flags(int deck) const { return flags_[size_t(deck)]; }
    // How long a streamed track may say Loading before Wave shows what it has (seconds); tests shorten it.
    double streamWait = 90;

    // Feeds a packet as if djay sent it (tests, the demo feed).
    void feed(const QByteArray &packet, double when);

    // What of an OSC packet still counts while the bridge is connected: only what the bridge doesn't send. Two
    // sources for one position, song or loop would overwrite each other.
    static std::vector<osc::Message> besideBridge(const std::vector<osc::Message> &messages, osc::Decks &decks);

signals:
    void changed();
    void analysisChanged();
    void statusChanged(const QString &status);
    void loadStatus(const QString &message);
    void notice(const QString &message);
    void trackLoaded(int deck);    // a deck got a new song from djay
    void loaded(int deck);         // the track Wave asked djay for is on a deck
    void controlsViaDjay(bool on);                       // the bridge passes the controller on (Windows)
    void controllerEvents(const QJsonArray &events);

private:
    void receive(const QByteArray &packet, double when);
    void receiveOsc(const QByteArray &packet, double when);
    void apply(const std::vector<osc::Message> &messages, double when);
    void resolve(int idx);
    void showWaveform(int idx);   // the deck's waveform as Settings asks: djay's own or Wave's, in which colours
    bool haveDjayWave(int idx) const;   // djay's waveform of the song now on the deck has been read
    bool updateLoading(int idx);        // flags_'s loading; true when it changed
    bool nameFromFile(int idx);   // the title and artist of the deck's file, where they are known
    void clearDeck(int idx, bool keepSong = false);
    void updateGrid(int idx);
    void recordLevel(int idx);
    void poll();
    void refreshCues();           // hot cues set or deleted in djay while the track is on a deck
    bool showCues(int idx);       // puts a deck's cues together; true when they changed
    std::array<std::optional<std::vector<Cue>>, 4> padCues_;  // djay's hot cues, from the bridge
    double cuesAt_ = 0;
    bool cuesBusy_ = false;
    std::shared_ptr<std::pair<qint64, QStringList>> cuesSeen_ =  // (djay's data version, decks' title IDs)
        std::make_shared<std::pair<qint64, QStringList>>(-1, QStringList());
    void setStatus(const QString &s);

    bool demo_ = false;
    host::Bridge *bridge_ = nullptr;
    int grab_ = 0, grabSent_ = -1;   // grabController's, and what the bridge was last told
    bool controls_ = false;          // the connected bridge can grab
    std::array<QString, 4> pathHint_;
    std::map<QString, std::pair<QString, QString>> knownFiles_;  // lower-case path -> title, artist
    std::array<SongStructure, 4> structure_;
    std::array<std::shared_ptr<const DjayWave>, 4> djayWave_;  // the last the bridge read; matched to the song by path
    struct BridgeSong { QString name, artist, path; double duration = 0; bool loaded = false; double songBpm = 0;
                        bool busy = false; double since = 0; };  // busy: djay is fetching it; since: when it arrived
    std::array<BridgeSong, 4> bridgeSong_;
    std::array<DeckFlags, 4> flags_;
    std::array<DeckView, 4> decks_;
    osc::Decks osc_;
    Receiver *receiver_ = nullptr;
    QString listenError_;
    QString status_;
    std::map<int, std::pair<double, std::optional<double>>> previews_;
    std::optional<double> knobBeats_;
    QThreadPool analysisPool_;
    std::shared_ptr<std::unique_ptr<DjayLibrary>> library_;  // used only on the analysis pool's thread
    std::array<std::shared_ptr<std::atomic<bool>>, 4> cancel_;
    std::array<double, 4> resolveAt_{};  // when to look a deck's new song up (its fields arrive one by one)
    std::array<std::vector<float>, 4> level_;
    std::array<double, 4> levelPublished_{};
    QTimer pollTimer_;
    uint64_t nextGeneration_ = 1;
    struct Loading { QString title, path; double deadline; std::array<uint64_t, 4> songs; };
    std::optional<Loading> loading_;
    double started_ = 0;
};

}  // namespace wave
