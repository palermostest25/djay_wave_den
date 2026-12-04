// Everything the deck screen shows, kept up to date: djay's decks (from its OSC), each loaded track found in djay's
// library (its file, BPM, key, hot cues), Wave's own waveform of that file, the playback timelines, touch previews
// and the zoom. The window reads it to draw; nothing here draws.
#pragma once

#include "app/receiver.h"
#include "core/anlz.h"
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

// What djay knows of a loaded song beyond its waveform (the bridge reads it from djay): the sections (Intro, Buildup,
// Drop...), the vocal and kick-drum regions, and where the tempo and the key change.
struct SongSection { double start = 0, end = 0, energy = 0; QString name; };
struct SongStructure {
    std::vector<SongSection> sections;
    std::vector<std::pair<double, double>> vocal, kick;
    std::vector<std::pair<double, double>> tempo;   // (seconds, BPM) where the tempo changes; the first is the start
    std::vector<std::pair<double, int>> key;        // (seconds, djay key index) where the key changes
    bool known = false;
};

struct DeckView {
    std::shared_ptr<const Analysis> analysis;
    std::vector<Cue> cues;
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
    void bridgeState(const QJsonArray &decks);
    const SongStructure &structure(int deck) const { return structure_[size_t(deck)]; }
    void bridgeAnalysis(const QJsonObject &analysis);
    // Where the deck's file is, as djay's bridge reports it ("" otherwise).
    QString bridgePath(int deck) const { return pathHint_[size_t(deck)]; }

    // djay's own waveform, copied from its window (Settings › DJAY): null when off or not yet pictured.
    const QImage *captured(int deck) const;
    const QImage &capturedWindow() const { return captureFull_; }
    QString captureProblem() const { return captureProblem_; }

    // Feeds a packet as if djay sent it (tests, the demo feed).
    void feed(const QByteArray &packet, double when);

signals:
    void changed();
    void analysisChanged();
    void statusChanged(const QString &status);
    void loadStatus(const QString &message);
    void notice(const QString &message);
    void trackLoaded(int deck);    // a deck got a new song from djay

private:
    void receive(const QByteArray &packet, double when);
    void resolve(int idx);
    void clearDeck(int idx, bool keepSong = false);
    void updateGrid(int idx);
    void recordLevel(int idx);
    void poll();
    void setStatus(const QString &s);

    bool demo_ = false;
    void capture();
    QTimer captureTimer_;
    std::atomic<bool> grabbing_{false};
    QImage captureFull_;
    std::array<QImage, 4> captured_;
    QString captureProblem_;
    host::Bridge *bridge_ = nullptr;
    std::array<QString, 4> pathHint_;
    std::array<SongStructure, 4> structure_;
    struct BridgeSong { QString name, artist, path; double duration = 0; bool loaded = false; double songBpm = 0; };
    std::array<BridgeSong, 4> bridgeSong_;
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
