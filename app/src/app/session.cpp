#include "app/session.h"

#include "core/analyse.h"
#include "core/clock.h"
#include "core/djaymeta.h"
#include "core/keys.h"
#include "host/djay.h"

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QtConcurrent>

#include <cmath>

Q_LOGGING_CATEGORY(lcSession, "wave.session")

namespace wave {
namespace {

constexpr double kResolveDelay = .3;   // djay sends a song's title, artist and length one by one: looked up once all came
constexpr double kQuiet = 2.0;         // no OSC for this long: djay isn't sending

// A demo track: a few minutes of shaped bands with a grid and cues, for --demo and screenshots.
std::shared_ptr<Analysis> demoAnalysis(int deck) {
    auto a = std::make_shared<Analysis>();
    const double bpm = 120 + deck * 4, seconds = 240;
    const int columns = int(seconds * kColumnsPerSecond);
    a->low.resize(columns); a->mid.resize(columns); a->high.resize(columns);
    for (int i = 0; i < columns; ++i) {
        const double t = i / double(kColumnsPerSecond), beat = std::fmod(t * bpm / 60, 1.0);
        const double section = 0.55 + 0.45 * std::sin(t / 23 + deck);
        const double kick = std::exp(-beat * 9) * section;
        a->low[i] = float(std::clamp(0.15 + 0.8 * kick, 0.0, 1.0));
        a->mid[i] = float(std::clamp(0.2 + 0.35 * section * (0.6 + 0.4 * std::sin(t * 7.3 + deck)), 0.0, 1.0));
        a->high[i] = float(std::clamp(0.1 + 0.25 * std::exp(-std::fmod(beat + .5, 1.0) * 14) + 0.05 * std::sin(t * 31), 0.0, 1.0));
    }
    a->duration = seconds;
    a->originalBpm = bpm;
    a->grid = steadyGrid(bpm, 0, 1, seconds);
    for (int k = 0; k < 4; ++k) {
        Cue c;
        c.timeSec = 16 + k * 48 * 60 / bpm;
        c.number = k + 1;
        c.color = cueColour(false, c.number);
        if (k == 2) c.endSec = c.timeSec + 8 * 60 / bpm;
        a->cues.push_back(c);
    }
    Cue start;
    start.timeSec = 8;
    start.memory = true;
    start.color = cueColour(true, 0);
    a->cues.push_back(start);
    return a;
}

struct Resolved {
    uint64_t song = 0;
    TrackInfo meta;
    std::shared_ptr<const Analysis> analysis;
    std::vector<Cue> cues;
    double bpm = 0;
    bool live = false;
    QString error;
};

}  // namespace

Session::Session(const QString &path, bool demo, QObject *parent)
    : QObject(parent), settingsPath(path), demo_(demo), library_(std::make_shared<std::unique_ptr<DjayLibrary>>()) {
    QString error;
    if (!settings.load(settingsPath, &error)) settingsError = error;
    analysisPool_.setMaxThreadCount(1);
    for (auto &c : cancel_) c = std::make_shared<std::atomic<bool>>(false);
    started_ = now();
    if (demo_) {
        static const char *titles[][4] = {{"Night Drive", "Lumen", "8A", "Drop"}, {"Second Sun", "Okara", "11B", "Buildup"},
                                          {"Glass Hours", "Vela Ray", "5A", "Intro"}, {"Undertow", "Mira Kade", "2B", "Outro"}};
        for (int i = 0; i < 4; ++i) {
            DeckView &d = decks_[size_t(i)];
            auto a = demoAnalysis(i);
            d.cues = a->cues;
            d.grid = a->grid;
            d.originalBpm = d.currentBpm = a->originalBpm;
            d.analysis = a;
            d.generation = nextGeneration_++;
            d.meta.title = titles[i][0];
            d.meta.artist = titles[i][1];
            d.meta.key = titles[i][2];
            DeckStatus s;
            s.loaded = true;
            s.playing = i != 3;
            s.segment = titles[i][3];
            s.upcoming = i == 1 ? QStringLiteral("Drop") : QString();
            d.status = s;
        }
        setStatus(QStringLiteral("DEMO · synthetic decks"));
        return;
    }
    // Tests run beside a real djay without hearing it or reaching into it.
    const bool alone = qEnvironmentVariableIsSet("DJAY_WAVE_NO_DJAY");
    if (!alone) {
        receiver_ = new Receiver(this);
        connect(receiver_, &Receiver::packet, this, &Session::receiveOsc, Qt::QueuedConnection);
        listen();
    }
    if (!alone && host::Bridge::supported()) {
        bridge_ = new host::Bridge(this);
        connect(bridge_, &host::Bridge::state, this, &Session::bridgeState);
        connect(bridge_, &host::Bridge::analysis, this, &Session::bridgeAnalysis);
        connect(bridge_, &host::Bridge::wave, this, &Session::bridgeWave);
        connect(bridge_, &host::Bridge::keyFormat, this, [this](int format) {
            setDjayKeyFormat(format);
            emit changed();
        });
        connect(bridge_, &host::Bridge::connectionChanged, this, [this](bool on) {
            if (!on) padCues_ = {};
            if (!on) { flags_ = {}; emit changed(); }
            if (!on && controls_) {
                controls_ = false;
                emit controlsViaDjay(false);
            }
            setStatus(on ? QStringLiteral("djay connected · direct link") : bridge_->problem());
            emit changed();
        });
        connect(bridge_, &host::Bridge::controlsReady, this, [this] {
            controls_ = true;
            grabSent_ = -1;
            grabController(grab_);
            emit controlsViaDjay(true);
        });
        connect(bridge_, &host::Bridge::controls, this, &Session::controllerEvents);
        bridge_->start();
    }
    pollTimer_.setInterval(100);
    connect(&pollTimer_, &QTimer::timeout, this, &Session::poll);
    pollTimer_.start();
}

Session::~Session() {
    if (receiver_) receiver_->stop();
    for (auto &c : cancel_) c->store(true);
    analysisPool_.clear();
    analysisPool_.waitForDone(3000);
}

bool Session::save() {
    QString error;
    if (!settings.save(settingsPath, &error)) {
        qCWarning(lcSession) << "Settings could not be saved:" << error;
        return false;
    }
    return true;
}

void Session::setStatus(const QString &s) {
    if (s == status_) return;
    status_ = s;
    emit statusChanged(s);
}

int Session::oscPort() const {
    const int port = int(settings.number("osc_port"));
    return port > 0 && port < 65536 ? port : 10000;
}

void Session::listen() {
    if (!receiver_) return;
    listenError_ = receiver_->listen(oscPort());
    if (!listenError_.isEmpty()) emit notice(listenError_);
    setStatus(listenError_.isEmpty() ? QStringLiteral("Waiting for djay") : listenError_);
}

bool Session::connected() const { return demo_ || (osc_.lastPacket >= 0 && now() - osc_.lastPacket < kQuiet); }

bool Session::playing(int idx) const {
    const DeckView &d = decks_[size_t(idx)];
    if (demo_) return d.status && d.status->playing;
    return d.timeline.playing.value_or(false);
}

std::optional<double> Session::position(int idx) const {
    const DeckView &d = decks_[size_t(idx)];
    if (demo_) return d.status && d.status->playing ? 40 + std::fmod(now() - started_ + idx * 17, 100.0) : 63.0;
    const double t = now();
    const auto p = d.timeline.stale(t) ? d.timeline.samplePosition : d.timeline.position(t);
    if (!p) return p;
    return *p + settings.number("osc_offset_ms") / 1000.0 * (d.timeline.playing.value_or(false) ? d.timeline.rate : 0);
}

std::optional<double> Session::previewPosition(int idx) const {
    const auto it = previews_.find(idx);
    if (it == previews_.end()) return std::nullopt;
    const auto [seconds, until] = it->second;
    if (!until) return seconds;
    const double t = now();
    const auto live = position(idx);
    if (!live || t >= *until + kPreviewReturn) return std::nullopt;
    if (t <= *until) return seconds;
    double blend = (t - *until) / kPreviewReturn;
    blend = blend * blend * (3 - 2 * blend);
    return seconds + (*live - seconds) * blend;
}

bool Session::animating() const {
    if (!previews_.empty()) return true;
    for (int i = 0; i < 4; ++i)
        if (decks_[size_t(i)].analysis && playing(i)) return true;
    return false;
}

double Session::zoomBeats() const { return knobBeats_.value_or(settings.number("zoom_beats")); }

double Session::knobZoom(int value, bool reverse) {
    const double base = std::clamp(settings.number("zoom_beats"), kKnobNear, kKnobFar);
    double x = std::clamp((value - 64) / (value > 64 ? 63.0 : 64.0), -1.0, 1.0);
    if (!reverse) x = -x;
    const double end = x > 0 ? kKnobFar : kKnobNear;
    knobBeats_ = base * std::pow(end / base, std::abs(x));
    emit changed();
    return *knobBeats_;
}

void Session::previewHold(int idx, double seconds) {
    // djay can't be moved from outside: a touch on the overview only looks at that part of the track.
    previews_[idx] = {seconds, std::nullopt};
    emit changed();
}

void Session::previewRelease(int idx) {
    auto it = previews_.find(idx);
    if (it == previews_.end()) return;
    it->second.second = now() + kPreviewHold;
}

std::vector<int> Session::decksWithoutSong() const {
    std::vector<int> out;
    if (demo_ || !connected()) return out;
    for (int i = 0; i < 4; ++i) {
        const osc::Deck &d = osc_.deck(i);
        if (!d.seenSong && d.timeAt >= 0 && (d.time > .05 || d.playing)) out.push_back(i);
    }
    return out;
}

void Session::feed(const QByteArray &packet, double when) { receive(packet, when); }

void Session::bridgeAnalysis(const QJsonObject &a) {
    const int n = a.value(QStringLiteral("n")).toInt();
    if (n < 1 || n > 4) return;
    SongStructure s;
    auto regions = [](const QJsonArray &list) {
        std::vector<std::pair<double, double>> out;
        for (const QJsonValue &v : list) { const QJsonArray r = v.toArray(); if (r.size() >= 2) out.emplace_back(r[0].toDouble(), r[1].toDouble()); }
        return out;
    };
    for (const QJsonValue &v : a.value(QStringLiteral("seg")).toArray()) {
        const QJsonArray r = v.toArray();
        if (r.size() >= 5) s.sections.push_back({r[0].toDouble(), r[1].toDouble(), r[3].toDouble(), r[4].toString()});
    }
    s.vocal = regions(a.value(QStringLiteral("vocal")).toArray());
    s.kick = regions(a.value(QStringLiteral("kick")).toArray());
    for (const QJsonValue &v : a.value(QStringLiteral("bpm")).toArray()) { const QJsonArray r = v.toArray(); if (r.size() == 2) s.tempo.emplace_back(r[0].toDouble(), r[1].toDouble()); }
    for (const QJsonValue &v : a.value(QStringLiteral("keyc")).toArray()) { const QJsonArray r = v.toArray(); if (r.size() == 2) s.key.emplace_back(r[0].toDouble(), r[1].toInt()); }
    s.known = a.value(QStringLiteral("hasSeg")).toBool() || !s.tempo.empty();
    structure_[size_t(n - 1)] = s;
    QStringList names;
    for (const SongSection &section : s.sections) names << section.name;
    qCInfo(lcSession) << "Deck" << n << ": djay's structure:" << s.sections.size() << "sections," << s.tempo.size() << "tempo points," << s.key.size() << "key points:" << names.join(", ");
    showWaveform(n - 1);   // the sections colour it
    emit changed();
}

void Session::setKnownTracks(const std::vector<DjayTrack> &files) {
    knownFiles_.clear();
    for (const DjayTrack &t : files) knownFiles_[QDir::fromNativeSeparators(t.path).toLower()] = {t.title, t.artist};
    bool any = false;
    for (int idx = 0; idx < 4; ++idx) any = nameFromFile(idx) || any;
    if (any) emit changed();
}

bool Session::nameFromFile(int idx) {
    DeckView &d = decks_[size_t(idx)];
    const QString path = d.meta.path.isEmpty() ? pathHint_[size_t(idx)] : d.meta.path;
    if (!d.song || path.isEmpty()) return false;
    const auto it = knownFiles_.find(QDir::fromNativeSeparators(path).toLower());
    if (it == knownFiles_.end() || (d.meta.title == it->second.first && d.meta.artist == it->second.second)) return false;
    d.meta.title = it->second.first;
    d.meta.artist = it->second.second;
    qCInfo(lcSession) << "Deck" << idx + 1 << "is" << d.meta.title << "by" << d.meta.artist << "(named from its file)";
    return true;
}

void Session::bridgeWave(const QJsonObject &o) {
    const int n = o.value(QStringLiteral("n")).toInt();
    if (n < 1 || n > 4) return;
    auto wave = parseDjayWave(o);
    if (!wave) return;
    djayWave_[size_t(n - 1)] = wave;
    qCInfo(lcSession) << "Deck" << n << ": djay's own waveform of" << wave->name << "," << wave->colours.size() << "columns," << wave->beats.size() << "beats";
    showWaveform(n - 1);
    if (updateLoading(n - 1)) emit changed();   // after the waveform is up, so Loading gives way to it
}

bool Session::haveDjayWave(int idx) const {
    const BridgeSong &song = bridgeSong_[size_t(idx)];
    const auto &djay = djayWave_[size_t(idx)];
    return djay && song.loaded && std::abs(djay->duration - song.duration) < 1 &&
           (djay->path.isEmpty() ? djay->name == song.name : djay->path == song.path);
}

// Loading: djay is still fetching the track, or it is a stream (no file Wave could read itself) that djay hasn't
// analysed yet. Not for ever: a stream djay gives no waveform for is then drawn from its level as it plays.
bool Session::updateLoading(int idx) {
    const BridgeSong &song = bridgeSong_[size_t(idx)];
    const bool loading = song.busy || (song.loaded && song.path.isEmpty() && !haveDjayWave(idx) && now() - song.since < streamWait);
    if (loading == flags_[size_t(idx)].loading) return false;
    flags_[size_t(idx)].loading = loading;
    qCInfo(lcSession) << "Deck" << idx + 1 << (loading ? "is loading" : "has finished loading");
    return true;
}

void Session::refreshWaveforms() {
    for (int idx = 0; idx < 4; ++idx) showWaveform(idx);
    emit changed();
}

void Session::showWaveform(int idx) {
    DeckView &d = decks_[size_t(idx)];
    if (!d.song) return;
    // djay's own, when it is of the song on the deck now and Settings doesn't ask for Wave's
    const auto &djay = djayWave_[size_t(idx)];
    const bool read = haveDjayWave(idx);
    const bool djays = read && settings.text("waveform_source") != QLatin1String("wave");
    std::shared_ptr<const Analysis> base = d.own;
    if (djays) base = djayAnalysis(*djay);
    else if (read && base && !djay->beats.empty()) {  // Wave's own picture, on djay's beat grid: djay's is exact
        auto gridded = std::make_shared<Analysis>(*base);
        gridded->grid = djayGrid(*djay);
        base = gridded;
    }
    if (!base) {  // nothing to draw it from: what showed djay's waveform before must not stay
        if (d.analysis && !d.live) { d.analysis.reset(); d.generation = nextGeneration_++; emit analysisChanged(); }
        return;
    }
    if (settings.text("waveform_colours") != QLatin1String("rgb") || djays) {
        auto shown = settings.text("waveform_colours") != QLatin1String("rgb") ? djayLook(*base, structure_[size_t(idx)].sections)
                                                                               : std::make_shared<Analysis>(*base);
        shown->cues = d.cues;
        base = shown;
    }
    d.analysis = base;
    d.error.clear();
    if (djays) d.live = false;  // djay has the whole waveform, of a streamed track too
    if (d.originalBpm <= 0 && base->originalBpm > 0) d.originalBpm = base->originalBpm;
    d.generation = nextGeneration_++;
    updateGrid(idx);
    if (d.grid.empty() && base->grid.empty() && d.originalBpm > 0) d.grid = steadyGrid(d.originalBpm, 0, 1, base->duration);
    emit analysisChanged();
    emit changed();
}

void Session::bridgeState(const QJsonArray &decks) {
    std::vector<osc::Message> out;
    auto add = [&](int n, const QString &rest, const QVariant &value) {
        osc::Message m;
        m.address = QStringLiteral("/djay/turntable%1/%2").arg(n).arg(rest);
        if (value.typeId() == QMetaType::QString) { m.types = QStringLiteral("s"); }
        else { m.types = QStringLiteral("f"); }
        m.args.push_back(value);
        out.push_back(std::move(m));
    };
    double sampledAt = -1;  // when djay's positions were read, on Wave's own clock
    bool lampsChanged = false;
    for (const QJsonValue &v : decks) {
        const QJsonObject o = v.toObject();
        const int n = o.value(QStringLiteral("n")).toInt();
        if (n < 1 || n > 4) continue;
        if (sampledAt < 0) sampledAt = o.value(QStringLiteral("at")).toDouble(-1);
        BridgeSong &prev = bridgeSong_[size_t(n - 1)];
        const bool loaded = o.value(QStringLiteral("loaded")).toBool() && o.value(QStringLiteral("dur")).toDouble() > 0;
        QString name = o.value(QStringLiteral("name")).toString();
        const QString path = o.value(QStringLiteral("path")).toString();
        if (name.isEmpty() && !path.isEmpty()) name = QFileInfo(path).completeBaseName();
        const QString artist = o.value(QStringLiteral("artist")).toString();
        const double duration = o.value(QStringLiteral("dur")).toDouble();
        const double bpm = o.value(QStringLiteral("bpm")).toDouble();
        const double rate = o.value(QStringLiteral("rate")).toDouble();
        const bool songChanged = loaded && (name != prev.name || path != prev.path || artist != prev.artist || std::abs(duration - prev.duration) > .01);
        // the track's own BPM as djay has it, apart from the tempo fader (0 until djay has analysed the track)
        const double own = o.value(QStringLiteral("songBpm")).toDouble();
        if (loaded != prev.loaded || songChanged) {
            structure_[size_t(n - 1)] = {};
            padCues_[size_t(n - 1)].reset();
            if (prev.loaded) add(n, QStringLiteral("song/loaded"), 0.0);
            if (loaded) {
                pathHint_[size_t(n - 1)] = path;
                prev.songBpm = own > 0 ? own : bpm > 0 ? (rate > .05 ? bpm / rate : bpm) : 0;
                add(n, QStringLiteral("song/title"), name);
                add(n, QStringLiteral("song/artist"), artist);
                add(n, QStringLiteral("song/duration"), duration);
                add(n, QStringLiteral("song/bpm"), prev.songBpm);
                add(n, QStringLiteral("song/loaded"), 1.0);
            } else {
                pathHint_[size_t(n - 1)].clear();
            }
            prev.name = name; prev.artist = artist; prev.path = path; prev.duration = duration; prev.loaded = loaded;
            prev.since = now();
        } else if (loaded && own > 0 && std::abs(own - prev.songBpm) > .001) {   // djay finished analysing it, or its grid was changed
            prev.songBpm = own;
            add(n, QStringLiteral("song/bpm"), own);
        }
        // the deck's lamps, and whether its new track is still on the way (djay names it before it has any of it)
        DeckFlags &shown = flags_[size_t(n - 1)];
        DeckFlags f = shown;
        f.known = true;
        f.sync = o.value(QStringLiteral("sync")).toInt() != 0;
        f.master = o.value(QStringLiteral("master")).toBool();
        f.keySync = loaded && o.value(QStringLiteral("keySync")).toBool();   // an empty deck matches nothing
        f.title = name;
        f.artist = artist;
        {
            PlayerSettings &pl = f.player;
            pl.quantize = o.value(QStringLiteral("q")).toInt(-1);
            pl.quantizeBeats = o.value(QStringLiteral("qb")).toDouble(-1);
            pl.keyLock = o.value(QStringLiteral("mt")).toInt(-1);
            pl.slip = o.value(QStringLiteral("slip")).toInt(-1);
            pl.jumpBeats = o.value(QStringLiteral("jump")).toDouble(-1);
            pl.vinyl = o.value(QStringLiteral("vinyl")).toInt(-1);
            pl.range = o.value(QStringLiteral("range")).toDouble(-1);
            pl.ranges.clear();
            for (const QJsonValue &r : o.value(QStringLiteral("ranges")).toArray())
                if (r.toDouble() > 0) pl.ranges.push_back(r.toDouble());
        }
        prev.busy = o.value(QStringLiteral("loaded")).toBool() && o.value(QStringLiteral("loading")).toBool();
        lampsChanged = lampsChanged || f.known != shown.known || f.sync != shown.sync || f.master != shown.master || f.keySync != shown.keySync || f.player != shown.player ||
                       (prev.busy && (f.title != shown.title || f.artist != shown.artist));
        shown = f;
        lampsChanged = updateLoading(n - 1) || lampsChanged;
        if (!loaded) continue;
        add(n, QStringLiteral("playback/playing"), o.value(QStringLiteral("playing")).toBool() ? 1.0 : 0.0);
        if (const int key = o.value(QStringLiteral("key")).toInt(-1); key >= 0 && key < 24) add(n, QStringLiteral("playback/key"), double(key));
        if (bpm > 0) add(n, QStringLiteral("playback/bpm"), bpm);
        const bool loop = o.value(QStringLiteral("loop")).toBool();
        if (loop) {
            add(n, QStringLiteral("loop/inTime"), o.value(QStringLiteral("loopA")).toDouble());
            add(n, QStringLiteral("loop/outTime"), o.value(QStringLiteral("loopB")).toDouble());
        }
        add(n, QStringLiteral("loop/active"), loop ? 1.0 : 0.0);
        add(n, QStringLiteral("playback/time"), o.value(QStringLiteral("time")).toDouble());
    }
    // A stamp that isn't just past (no stamp, another clock) is not believed.
    const double arrived = now();
    const bool believable = sampledAt > arrived - .5 && sampledAt <= arrived;
    if (!out.empty()) receive(osc::bundle(out), believable ? sampledAt : arrived);
    // LOOP IN with no OUT yet, as djay has it now (after the packet: the timeline drops an in point of its own accord)
    for (const QJsonValue &v : decks) {
        const QJsonObject o = v.toObject();
        const int idx = o.value(QStringLiteral("n")).toInt() - 1;
        if (idx < 0 || idx > 3) continue;
        const double in = o.value(QStringLiteral("loopIn")).toDouble(-1);
        auto &pending = decks_[size_t(idx)].timeline.pendingIn;
        const std::optional<double> armed = in >= 0 && o.value(QStringLiteral("loaded")).toBool() ? std::optional<double>(in) : std::nullopt;
        lampsChanged = lampsChanged || pending.has_value() != armed.has_value();
        pending = armed;
    }
    // after the song itself: a new one clears the deck
    bool cuesChanged = false;
    for (const QJsonValue &v : decks) {
        const QJsonObject o = v.toObject();
        const int idx = o.value(QStringLiteral("n")).toInt() - 1;
        if (idx < 0 || idx > 3 || !o.contains(QStringLiteral("cues"))) continue;
        std::vector<Cue> pads;
        for (const QJsonValue &c : o.value(QStringLiteral("cues")).toArray()) {
            const QJsonArray a = c.toArray();
            Cue cue;
            cue.number = a.at(0).toInt();
            cue.timeSec = a.at(1).toDouble();
            if (a.at(2).toDouble(-1) > cue.timeSec) cue.endSec = a.at(2).toDouble();
            cue.comment = a.at(3).toString();
            cue.color = djayCueColour(a.at(4).toInt(-1), cue.number);
            pads.push_back(cue);
        }
        padCues_[size_t(idx)] = std::move(pads);
        if (!showCues(idx)) continue;
        decks_[size_t(idx)].generation = nextGeneration_++;
        cuesChanged = true;
    }
    if (cuesChanged) emit analysisChanged();
    if (cuesChanged || lampsChanged) emit changed();
}


std::vector<osc::Message> Session::besideBridge(const std::vector<osc::Message> &messages, osc::Decks &decks) {
    static const QStringList theBridges = {"playback/time", "playback/playing", "playback/bpm", "playback/key", "song/title",
                                           "song/artist", "song/duration", "song/bpm", "song/loaded"};
    std::vector<osc::Message> out;
    const QString prefix = QStringLiteral("/djay/turntable");
    for (const osc::Message &m : messages) {
        const int n = m.address.startsWith(prefix) && m.address.size() > prefix.size() + 1 ? m.address[prefix.size()].digitValue() : -1;
        if (n >= 1 && n <= 4) {
            const QString rest = m.address.mid(prefix.size() + 2);
            if (rest == QLatin1String("playback/time")) decks.deck(n - 1).gridTime = m.number(0, -1);
            if (theBridges.contains(rest) || rest.startsWith(QLatin1String("loop/"))) continue;
        }
        out.push_back(m);
    }
    return out;
}

void Session::receiveOsc(const QByteArray &packet, double when) {
    if (bridgeConnected()) {
        apply(besideBridge(osc::parse(packet), osc_), when);
        return;
    }
    for (int i = 0; i < 4; ++i) osc_.deck(i).gridTime = -1;
    receive(packet, when);
}

void Session::receive(const QByteArray &packet, double when) { apply(osc::parse(packet), when); }

void Session::apply(const std::vector<osc::Message> &messages, double when) {
    const bool wasConnected = osc_.lastPacket >= 0 && when - osc_.lastPacket < kQuiet;
    std::array<unsigned, 4> changes{};
    for (const osc::Message &m : messages) {
        int idx = -1;
        const unsigned c = osc_.apply(m, when, &idx);
        if (idx >= 0) changes[size_t(idx)] |= c;
    }
    if (!wasConnected)
        setStatus(bridgeConnected() ? QStringLiteral("djay connected · direct link") : QStringLiteral("djay connected · OSC port %1").arg(oscPort()));
    bool visible = false;
    for (int idx = 0; idx < 4; ++idx) {
        const unsigned c = changes[size_t(idx)];
        if (!c) continue;
        const osc::Deck &o = osc_.deck(idx);
        DeckView &d = decks_[size_t(idx)];
        if (c & osc::Decks::Song) {
            resolveAt_[size_t(idx)] = now() + kResolveDelay;
            if (!o.loaded) {  // emptied, or the next song on its way: nothing of the last one stays on screen
                clearDeck(idx, true);
                visible = true;
            }
        }
        DeckStatus s;
        s.loaded = o.loaded;
        s.playing = o.playing;
        s.segment = o.segment;
        s.upcoming = o.upcoming;
        s.songKey = o.songKey;
        s.key = o.key;
        s.meterDb = o.meterDb;
        d.status = s;
        if (o.bpm > 0) d.currentBpm = o.bpm;
        const double original = o.songBpm > 0 ? o.songBpm : d.originalBpm;
        if (original > 0) d.originalBpm = original;
        if (o.key >= 0) d.meta.key = djayKeyName(o.key);
        d.timeline.rateHint = original > 0 && d.currentBpm > 0 ? std::optional<double>(d.currentBpm / original) : std::nullopt;
        d.timeline.beatSeconds = original > 0 ? std::optional<double>(60 / original) : std::nullopt;
        if (c & (osc::Decks::Position | osc::Decks::Transport | osc::Decks::Loop)) {
            d.timeline.timing({.08, .25, 0.0, .3});
            Observation obs;
            obs.position = o.time;
            obs.observedAt = std::min(o.timeAt >= 0 ? o.timeAt : when, now());
            obs.playing = o.playing;
            obs.loopActive = o.loopActive && o.loopOut > o.loopIn;
            if (*obs.loopActive) { obs.loopStart = o.loopIn; obs.loopEnd = o.loopOut; }
            d.timeline.observe(obs, now());
            updateGrid(idx);
            if (d.live) recordLevel(idx);
        }
        if (c & (osc::Decks::Song | osc::Decks::Transport | osc::Decks::Loop | osc::Decks::Info)) visible = true;
        if ((c & osc::Decks::Position) && (o.playing || d.analysis)) visible = true;
    }
    if (visible) emit changed();
}

void Session::clearDeck(int idx, bool keepSong) {
    DeckView &d = decks_[size_t(idx)];
    cancel_[size_t(idx)]->store(true);
    const uint64_t song = d.song;
    d = DeckView{};
    if (keepSong) d.song = song;
    level_[size_t(idx)].clear();
    previews_.erase(idx);
    emit analysisChanged();
}

void Session::updateGrid(int idx) {
    DeckView &d = decks_[size_t(idx)];
    const osc::Deck &o = osc_.deck(idx);
    if (d.analysis && !d.analysis->grid.empty()) {  // djay's own grid, every beat as it found them: exact
        d.grid.clear();
        return;
    }
    const double bpm = o.songBpm > 0 ? o.songBpm : d.originalBpm;
    const double duration = d.analysis ? d.analysis->duration : o.duration;
    if (!(bpm > 0) || !(duration > 0) || o.bar == 0) return;
    // djay counts bars and beats from 1, and its phase runs through each beat: the beat at ``time`` is this far in.
    const double beats = (o.bar - 1) * 4 + (o.beat - 1) + o.phase;
    const double anchor = (o.gridTime >= 0 ? o.gridTime : o.time) - beats * 60 / bpm;
    if (std::abs(anchor - d.gridAnchor) < .004 && !d.grid.empty()) return;
    d.gridAnchor = anchor;
    d.grid = steadyGrid(bpm, anchor, 1, duration);
}

void Session::recordLevel(int idx) {
    // A streamed track has no file to analyse: what djay's meter heard, column by column, is drawn behind the playhead.
    DeckView &d = decks_[size_t(idx)];
    const osc::Deck &o = osc_.deck(idx);
    if (!o.playing) return;
    auto &level = level_[size_t(idx)];
    const double duration = o.duration > 0 ? o.duration : 600;
    const size_t columns = size_t(duration * kColumnsPerSecond);
    if (level.size() != columns) level.resize(columns, 0.f);
    const long at = std::lround(o.time * kColumnsPerSecond);
    const float v = float(std::clamp((o.meterDb + 48) / 48, 0.0, 1.0));
    for (long i = at - 4; i <= at + 4; ++i)  // 50 readings a second over 150 columns: each fills its neighbours
        if (i >= 0 && size_t(i) < columns) level[size_t(i)] = std::max(level[size_t(i)], v);
    if (now() - levelPublished_[size_t(idx)] < .5) return;
    levelPublished_[size_t(idx)] = now();
    auto a = std::make_shared<Analysis>();
    a->duration = duration;
    a->threeBand = false;
    a->low = level;
    a->mid.resize(columns);
    a->high.resize(columns);
    for (size_t i = 0; i < columns; ++i) { a->mid[i] = level[i] * .72f; a->high[i] = level[i] * .38f; }
    d.analysis = a;
    d.generation = nextGeneration_++;
}

// The hot cues djay has on its pads come from the bridge at once; its library gets them much later.
bool Session::showCues(int idx) {
    DeckView &d = decks_[size_t(idx)];
    std::vector<Cue> cues = d.filed;
    if (const auto &pads = padCues_[size_t(idx)]) {
        cues.erase(std::remove_if(cues.begin(), cues.end(), [](const Cue &c) { return !c.memory; }), cues.end());
        cues.insert(cues.end(), pads->begin(), pads->end());
        std::sort(cues.begin(), cues.end(), [](const Cue &a, const Cue &b) { return a.timeSec < b.timeSec; });
    }
    const bool same = std::equal(cues.begin(), cues.end(), d.cues.begin(), d.cues.end(), [](const Cue &a, const Cue &b) {
        return a.timeSec == b.timeSec && a.endSec == b.endSec && a.number == b.number && a.memory == b.memory && a.comment == b.comment && a.color == b.color;
    });
    if (!same) d.cues = std::move(cues);
    return !same;
}

// djay writes a hot cue to its library as soon as it is set: read the loaded tracks' cues again when it has written.
void Session::refreshCues() {
    QStringList ids;
    for (const DeckView &d : decks_) ids << d.meta.id;
    if (ids.join(QString()).isEmpty()) return;
    using Found = std::array<std::optional<std::vector<Cue>>, 4>;
    auto library = library_;
    auto seen = cuesSeen_;
    auto *watcher = new QFutureWatcher<Found>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, ids] {
        watcher->deleteLater();
        cuesBusy_ = false;
        const Found found = watcher->result();
        bool any = false;
        for (int idx = 0; idx < 4; ++idx) {
            DeckView &d = decks_[size_t(idx)];
            const auto &cues = found[size_t(idx)];
            if (!cues || d.meta.id != ids[idx]) continue;
            d.filed = *cues;
            if (!showCues(idx)) continue;
            d.generation = nextGeneration_++;
            any = true;
            qCInfo(lcSession) << "Deck" << idx + 1 << ": djay's cues changed, now" << d.cues.size();
        }
        if (!any) return;
        emit analysisChanged();
        emit changed();
    });
    cuesBusy_ = true;
    watcher->setFuture(QtConcurrent::run(&analysisPool_, [library, seen, ids]() -> Found {
        Found found;
        if (!*library) return found;
        const std::pair<qint64, QStringList> now{(*library)->dataVersion(), ids};
        if (now.first < 0 || now == *seen) return found;
        *seen = now;
        for (int idx = 0; idx < 4; ++idx)
            if (!ids[idx].isEmpty()) found[size_t(idx)] = (*library)->trackData(ids[idx]).cues;
        return found;
    }));
}

void Session::poll() {
    const double t = now();
    for (int idx = 0; idx < 4; ++idx)
        if (resolveAt_[size_t(idx)] > 0 && t >= resolveAt_[size_t(idx)]) {
            resolveAt_[size_t(idx)] = 0;
            resolve(idx);
        }
    if (loading_) {
        for (int idx = 0; idx < 4; ++idx) {
            const osc::Deck &o = osc_.deck(idx);
            const bool sameFile = !pathHint_[size_t(idx)].isEmpty() &&
                                  QDir::fromNativeSeparators(pathHint_[size_t(idx)]).compare(QDir::fromNativeSeparators(loading_->path), Qt::CaseInsensitive) == 0;
            if (o.song != loading_->songs[size_t(idx)] && o.loaded && (sameFile || normalised(o.title) == normalised(loading_->title))) {
                emit loadStatus(QStringLiteral("Loaded %1 on deck %2").arg(loading_->title).arg(idx + 1));
                emit loaded(idx);
                loading_.reset();
                break;
            }
        }
        if (loading_ && t > loading_->deadline) {
            emit loadStatus(connected() ? QStringLiteral("djay didn't report %1 on a deck").arg(loading_->title)
                                        : QStringLiteral("Sent %1 to djay (its OSC is off, so Wave can't see which deck)").arg(loading_->title));
            loading_.reset();
        }
    }
    if (!demo_ && !cuesBusy_ && t >= cuesAt_) {
        cuesAt_ = t + 1;
        refreshCues();
    }
    if (!demo_ && listenError_.isEmpty()) {
        if (osc_.lastPacket >= 0 && t - osc_.lastPacket >= kQuiet)
            setStatus(host::djayPid() ? QStringLiteral("djay stopped answering")
                                      : QStringLiteral("djay isn't running"));
    }
}

void Session::resolve(int idx) {
    DeckView &d = decks_[size_t(idx)];
    const osc::Deck &o = osc_.deck(idx);
    if (!o.loaded || o.title.isEmpty()) {
        if (!o.loaded) clearDeck(idx, true);
        return;
    }
    if (d.song == o.song && (d.analysis || !d.error.isEmpty())) return;
    cancel_[size_t(idx)]->store(true);
    cancel_[size_t(idx)] = std::make_shared<std::atomic<bool>>(false);
    auto cancel = cancel_[size_t(idx)];
    const uint64_t song = o.song;
    const QString title = o.title, artist = o.artist;
    const double duration = o.duration;
    const QString hint = pathHint_[size_t(idx)];
    d = DeckView{};
    d.song = song;
    d.status = DeckStatus{o.loaded, o.playing, o.segment, o.upcoming, o.songKey, o.key, o.meterDb};
    d.meta.title = title;
    d.meta.artist = artist;
    d.meta.key = djayKeyName(o.key >= 0 ? o.key : o.songKey);
    d.originalBpm = o.songBpm;
    d.currentBpm = o.bpm;
    d.generation = nextGeneration_++;
    d.error = QStringLiteral("Finding %1…").arg(title);
    level_[size_t(idx)].clear();
    // The position djay last sent, so a paused deck shows where it is at once.
    if (o.timeAt >= 0) {
        Observation obs;
        obs.position = o.time;
        obs.observedAt = std::min(o.timeAt, now());
        obs.playing = o.playing;
        d.timeline.observe(obs, now());
    }
    updateGrid(idx);
    emit trackLoaded(idx);
    emit analysisChanged();
    emit changed();
    nameFromFile(idx);
    showWaveform(idx);   // djay's own may be here already
    qCInfo(lcSession) << "Deck" << idx + 1 << "loaded" << title << "by" << artist << duration << "s";
    auto library = library_;
    auto *watcher = new QFutureWatcher<Resolved>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, idx] {
        watcher->deleteLater();
        Resolved r = watcher->result();
        DeckView &d = decks_[size_t(idx)];
        if (d.song != r.song) return;  // another song came meanwhile
        if (!r.meta.title.isEmpty()) d.meta.title = r.meta.title;
        if (!r.meta.artist.isEmpty()) d.meta.artist = r.meta.artist;
        if (d.meta.key.isEmpty()) d.meta.key = r.meta.key;
        d.meta.path = r.meta.path;
        d.meta.id = r.meta.id;
        d.filed = r.cues;
        showCues(idx);
        d.live = r.live;
        if (d.originalBpm <= 0 && r.bpm > 0) d.originalBpm = r.bpm;
        d.own = r.analysis;
        if (r.analysis) {
            d.analysis = r.analysis;
            d.error.clear();
        } else if (!d.analysis) {
            d.error = r.error;
        }
        d.generation = nextGeneration_++;
        nameFromFile(idx);
        updateGrid(idx);
        if (d.grid.empty() && d.analysis && d.analysis->grid.empty() && d.originalBpm > 0) d.grid = steadyGrid(d.originalBpm, 0, 1, d.analysis->duration);
        emit analysisChanged();
        emit changed();
        showWaveform(idx);
    });
    watcher->setFuture(QtConcurrent::run(&analysisPool_, [library, cancel, song, title, artist, duration, idx, hint]() -> Resolved {
        Resolved r;
        r.song = song;
        if (cancel->load()) return r;
        QString error;
        if (!*library) {
            const QString file = djayLibraryFile();
            *library = file.isEmpty() ? nullptr : DjayLibrary::open(file, &error);
            if (!*library && error.isEmpty()) error = QStringLiteral("djay's library wasn't found in Music\\djay");
        }
        auto finish = [&](const QString &file) -> Resolved {
            QString why;
            auto analysis = analyseFile(file, &why, cancel.get());
            if (!analysis) {
                r.error = QStringLiteral("No waveform: %1").arg(why);
                qCWarning(lcSession) << "Deck" << idx + 1 << "analysis failed:" << why;
                return r;
            }
            analysis->cues = r.cues;
            analysis->originalBpm = r.bpm;
            r.analysis = analysis;
            return r;
        };
        // djay's own analysis of this track first: its RGB waveform and beat grid, for every track djay has analysed
        // (its library's, Rekordbox's, a USB stick's, streamed), found by djay's title ID for what OSC reported.
        const QString id = djayTitleId(title, artist, duration);
        if (const QString metaFile = djayMetadataFile(id); !metaFile.isEmpty()) {
            QString why;
            if (auto meta = loadDjayMetadata(metaFile, &why)) {
                r.meta.id = id;
                r.meta.key = djayKeyName(meta->key);
                r.bpm = meta->analysis->originalBpm;
                if (*library) {
                    (*library)->refresh();
                    const DjayTrackData data = (*library)->trackData(id);
                    r.cues = data.cues;
                    if (auto track = (*library)->match(title, artist, duration)) r.meta.path = track->path;
                }
                meta->analysis->cues = r.cues;
                r.analysis = meta->analysis;
                qCInfo(lcSession) << "Deck" << idx + 1 << ": djay's own waveform for" << title << "(" << id << ")," << meta->analysis->columns()
                                  << "columns," << meta->analysis->grid.size() << "beats," << r.cues.size() << "cues";
                return r;
            }
            qCInfo(lcSession) << "Deck" << idx + 1 << ": djay's analysis of" << title << "not read:" << why;
        } else {
            qCInfo(lcSession) << "Deck" << idx + 1 << ": no analysis of" << title << "by djay (" << id << ")";
        }
        std::optional<DjayTrack> track;
        if (*library) {
            (*library)->refresh(&error);
            track = (*library)->match(title, artist, duration);
            // djay may not have written a track it has just added yet: a second look, a moment later.
            for (int i = 0; i < 8 && !track && hint.isEmpty() && !cancel->load(); ++i) {
                QThread::msleep(500);
                (*library)->refresh();
                track = (*library)->match(title, artist, duration);
            }
        } else if (hint.isEmpty()) {
            r.error = QStringLiteral("No waveform: %1").arg(error);
            return r;
        }
        if (cancel->load()) return r;
        if (!track) {
            if (!hint.isEmpty()) {  // the bridge knows the file even where djay's own library does not
                r.meta.path = hint;
                return finish(hint);
            }
            r.live = true;
            r.error = QStringLiteral("Not in djay's library: the waveform follows the sound as it plays");
            qCInfo(lcSession) << "Deck" << idx + 1 << ":" << title << "not found in djay's library";
            return r;
        }
        r.meta.id = track->id;
        r.meta.path = track->path;
        r.meta.key = djayKeyName(track->key);
        r.bpm = track->bpm;
        const DjayTrackData data = (*library)->trackData(track->id);
        r.cues = data.cues;
        if (data.bpm > 0) r.bpm = data.bpm;
        qCInfo(lcSession).noquote() << "Deck" << idx + 1 << "track" << track->id << QDir::toNativeSeparators(track->path)
                                    << "cues" << r.cues.size() << "records:" << data.debug.left(1500);
        const QString file = track->path.isEmpty() ? hint : track->path;
        if (file.isEmpty()) {
            r.live = true;
            r.error = QStringLiteral("Streamed track: the waveform follows the sound as it plays");
            return r;
        }
        r.meta.path = file;
        return finish(file);
    }));
}

QString Session::loadUnavailable() const {
    if (demo_) return QStringLiteral("Demo decks don't load tracks");
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    return QStringLiteral("djay runs on Windows and macOS");
#else
    return {};
#endif
}

void Session::grabController(int level) {
    grab_ = level;
    if (!controls_ || !bridgeConnected() || level == grabSent_) return;
    grabSent_ = level;
    bridge_->send(QStringLiteral("grab %1").arg(level));
}

bool Session::setPlayer(int deck, const QString &what, double value) {
    if (!bridgeConnected() || deck < 0 || deck > 3) return false;
    qCInfo(lcSession) << "Deck" << deck + 1 << what << value;
    bridge_->send(QStringLiteral("set %1 %2 %3").arg(deck + 1).arg(what).arg(value, 0, 'g', 6));
    return true;
}

bool Session::showSource(const QString &source) {
    if (!bridge_ || !bridge_->canShowSources()) return false;
    bridge_->send(QStringLiteral("source %1").arg(source));
    return true;
}

bool Session::loadTrack(const DjayTrack &track, int deck) {
    QString why = loadUnavailable();
    if (why.isEmpty() && track.path.isEmpty()) why = QStringLiteral("%1 is streamed: load it from djay's own browser").arg(track.title);
    if (why.isEmpty() && loading_) why = QStringLiteral("Still loading %1").arg(loading_->title);
    if (why.isEmpty() && deck >= 0 && osc_.deck(deck).playing) why = QStringLiteral("Deck %1 is playing").arg(deck + 1);
    if (why.isEmpty() && bridgeConnected()) {
        // Straight onto a deck: the one asked for, else an empty one, else a stopped one.
        if (deck < 0) {
            for (int i = 0; i < 4 && deck < 0; ++i) if (!osc_.deck(i).loaded) deck = i;
            for (int i = 0; i < 4 && deck < 0; ++i) if (!osc_.deck(i).playing) deck = i;
        }
        if (deck < 0) {
            emit loadStatus(QStringLiteral("Every deck is playing: pick a deck to load onto"));
            return false;
        }
        bridge_->send(QStringLiteral("load %1 %2").arg(deck + 1).arg(QDir::toNativeSeparators(track.path)));
        Loading l{track.title, track.path, now() + 10, {}};
        for (int i = 0; i < 4; ++i) l.songs[size_t(i)] = osc_.deck(i).song;
        loading_ = l;
        emit loadStatus(QStringLiteral("Loading %1 on deck %2…").arg(track.title).arg(deck + 1));
        return true;
    }
    if (why.isEmpty() && connected()) {
        bool stopped = false;
        for (int i = 0; i < 4; ++i) stopped = stopped || !osc_.deck(i).playing;
        if (!stopped) why = QStringLiteral("Every deck is playing: djay loads onto a stopped deck");
    }
    if (!why.isEmpty()) {
        emit loadStatus(why);
        return false;
    }
    const QString error = host::openInDjay(track.path);
    if (!error.isEmpty()) {
        emit loadStatus(error);
        return false;
    }
    Loading l{track.title, track.path, now() + 10, {}};
    for (int i = 0; i < 4; ++i) l.songs[size_t(i)] = osc_.deck(i).song;
    loading_ = l;
    emit loadStatus(deck < 0 ? QStringLiteral("Loading %1…").arg(track.title)
                             : QStringLiteral("Loading %1… djay picks the deck: Wave's direct link is off").arg(track.title));
    qCInfo(lcSession) << "Asked djay to load" << track.path;
    return true;
}

}  // namespace wave
