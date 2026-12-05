#include "core/djaylib.h"

#include <QDir>
#include <QStandardPaths>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#endif

Q_LOGGING_CATEGORY(lcDjayLib, "wave.library")

namespace wave {
namespace {

constexpr qint64 kAppleEpoch = 978307200;  // 1 January 2001, where djay's dates count from

QDateTime appleDate(double seconds) {
    return seconds > 0 ? QDateTime::fromMSecsSinceEpoch(qint64((kAppleEpoch + seconds) * 1000)) : QDateTime();
}

class Query {
public:
    Query(sqlite3 *db, const QString &sql) { ok_ = db && sqlite3_prepare_v2(db, sql.toUtf8().constData(), -1, &st_, nullptr) == SQLITE_OK; }
    ~Query() { if (st_) sqlite3_finalize(st_); }
    bool ok() const { return ok_; }
    void bind(int i, const QString &s) { const QByteArray u = s.toUtf8(); sqlite3_bind_text(st_, i, u.constData(), int(u.size()), SQLITE_TRANSIENT); }
    bool step() { return ok_ && sqlite3_step(st_) == SQLITE_ROW; }
    qint64 integer(int c) const { return sqlite3_column_int64(st_, c); }
    double real(int c) const { return sqlite3_column_double(st_, c); }
    bool null(int c) const { return sqlite3_column_type(st_, c) == SQLITE_NULL; }
    QString text(int c) const {
        const auto *t = reinterpret_cast<const char *>(sqlite3_column_text(st_, c));
        return t ? QString::fromUtf8(t, sqlite3_column_bytes(st_, c)) : QString();
    }
    QByteArray blob(int c) const {
        const void *b = sqlite3_column_blob(st_, c);
        return b ? QByteArray(static_cast<const char *>(b), sqlite3_column_bytes(st_, c)) : QByteArray();
    }

private:
    sqlite3_stmt *st_ = nullptr;
    bool ok_ = false;
};

QString bookmarkPath(const QByteArray &bookmark) {
#ifdef Q_OS_MACOS
    CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(bookmark.constData()), bookmark.size());
    Boolean stale = false;
    CFURLRef url = CFURLCreateByResolvingBookmarkData(nullptr, data, kCFURLBookmarkResolutionWithoutUIMask |
                                                      kCFURLBookmarkResolutionWithoutMountingMask, nullptr, nullptr, &stale, nullptr);
    QString path;
    if (url) {
        char buf[4096];
        if (CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8 *>(buf), sizeof buf)) path = QString::fromUtf8(buf);
        CFRelease(url);
    } else {
        // Not resolvable now (a drive not plugged in): the path the bookmark recorded, so the deck can say which file
        // it wants, and finds it once the drive is back.
        const void *keys[] = {kCFURLPathKey};
        CFArrayRef wanted = CFArrayCreate(nullptr, keys, 1, &kCFTypeArrayCallBacks);
        if (CFDictionaryRef props = CFURLCreateResourcePropertiesForKeysFromBookmarkData(nullptr, wanted, data)) {
            if (auto p = static_cast<CFStringRef>(CFDictionaryGetValue(props, kCFURLPathKey))) path = QString::fromCFString(p);
            CFRelease(props);
        }
        CFRelease(wanted);
    }
    CFRelease(data);
    return path;
#else
    Q_UNUSED(bookmark);
    return {};
#endif
}

// A track's fields from any object of djay's that carries them (a title ID, a location).
void take(DjayTrack &t, const tsaf::Value &o) {
    auto text = [&](const char *k, QString &into) {
        const QString v = o[QLatin1String(k)].toString();
        if (!v.isEmpty() && into.isEmpty()) into = v;
    };
    text("title", t.title);
    text("artist", t.artist);
    text("album", t.album);
    text("genre", t.genre);
    if (t.duration <= 0) t.duration = o[QStringLiteral("duration")].toNumber(0);
}

// Every string in arrays of ``v`` (depth first), for references to tracks and playlists.
void strings(const tsaf::Value &v, QStringList &out) {
    if (v.type == tsaf::Value::String) out << v.text;
    for (const auto &[k, f] : v.fields) strings(f, out);
    for (const auto &i : v.items) strings(i, out);
}

}  // namespace

QString djayKeyName(int index) {
    // djay's key index, as its own table has it: even the major keys up by semitones from C, odd their relative minors
    static const char *names[24] = {"C", "Am", "Db", "Bbm", "D", "Bm", "Eb", "Cm", "E", "C#m", "F", "Dm",
                                    "Gb", "Ebm", "G", "Em", "Ab", "Fm", "A", "F#m", "Bb", "Gm", "B", "G#m"};
    return index >= 0 && index < 24 ? QString::fromLatin1(names[index]) : QString();
}

QString djayKeyCamelot(int index) {
    if (index < 0 || index >= 24) return {};
    int number = (7 * (index / 2) + 8) % 12;  // C major is 8B; a semitone up is seven round the wheel
    if (number == 0) number = 12;
    return QString::number(number) + (index % 2 ? 'A' : 'B');
}
bool djayKeysMatch(int a, int b) {
    const QString x = djayKeyCamelot(a), y = djayKeyCamelot(b);
    if (x.isEmpty() || y.isEmpty()) return false;
    const int apart = (x.chopped(1).toInt() - y.chopped(1).toInt() + 12) % 12;
    return apart == 0 || (x.back() == y.back() && (apart == 1 || apart == 11));
}


// Where Music lives on this computer: the folder Windows says (OneDrive may have moved it), then the usual places.
static QStringList musicFolders() {
    QStringList out;
    for (const QString &m : QStandardPaths::standardLocations(QStandardPaths::MusicLocation)) out << m;
    out << QDir::home().filePath(QStringLiteral("Music"));
    for (const char *name : {"OneDrive", "OneDriveConsumer", "OneDriveCommercial"}) {
        const QString od = qEnvironmentVariable(name);
        if (!od.isEmpty()) out << QDir(od).filePath(QStringLiteral("Music"));
    }
    out.removeDuplicates();
    return out;
}

QString djayLibraryFolder() {
    const QString override = qEnvironmentVariable("DJAY_WAVE_LIBRARY");
    if (!override.isEmpty()) return QFileInfo(override).isDir() ? override : QFileInfo(override).absolutePath();
    for (const QString &root : musicFolders())
        for (const QString &name : {QStringLiteral("djay Media Library.djayMediaLibrary"), QStringLiteral("djay Media Library")}) {
            const QString folder = QDir(root).filePath(QStringLiteral("djay/") + name);
            if (QFileInfo(QDir(folder).filePath("MediaLibrary.db")).isFile()) return folder;
        }
    return QDir(QDir::home().filePath(QStringLiteral("Music/djay"))).filePath(QStringLiteral("djay Media Library"));
}

QColor djayCueColour(int colorIndex, int number) {
    static const QRgb palette[] = {0xEB163A, 0xF27900, 0x007EFF, 0xF2B600, 0x22C715, 0xD12AB5, 0x00CCCA, 0x6A4DFF,
                                   0x33AAFF, 0x884DFF, 0x00E586, 0x00DEF2, 0xFFDD00, 0xF25100, 0xFF3377, 0xF73ED8};
    static const int usual[] = {2, 3, 1, 7, 14, 3, 1, 7};  // pads 1-8 as djay ships them
    if (colorIndex < 0 || colorIndex > 15) colorIndex = usual[number >= 1 ? (number - 1) % 8 : 0];
    return QColor(palette[colorIndex]);
}

QString djayLibraryFile() {
    const QString override = qEnvironmentVariable("DJAY_WAVE_LIBRARY");
    if (!override.isEmpty() && QFileInfo(override).isFile()) return override;
    const QString file = QDir(djayLibraryFolder()).filePath(QStringLiteral("MediaLibrary.db"));
    return QFileInfo(file).isFile() ? file : QString();
}

QString pathFromUri(const QString &uri) {
    if (!uri.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) return {};
    QString rest = uri.mid(5);
    while (rest.startsWith('/') && rest.size() > 1 && rest[1] == '/') rest.remove(0, 1);  // file:///x -> /x
    QString path = QUrl::fromPercentEncoding(rest.toUtf8());
    // Windows: "/C:\Users\..." (djay writes its backslashes percent-encoded)
    if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.remove(0, 1);
#ifdef Q_OS_WIN
    path = QDir::toNativeSeparators(path);
#else
    if (path.size() > 1 && path[1] == ':') path.replace('\\', '/');  // a Windows library read elsewhere (tests)
#endif
    return path;
}

QString normalised(const QString &text) {
    QString s = text.normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    return s;
}

std::unique_ptr<DjayLibrary> DjayLibrary::open(const QString &file, QString *error) {
    auto lib = std::unique_ptr<DjayLibrary>(new DjayLibrary);
    lib->file_ = file;
    if (!QFileInfo(file).isFile()) {
        if (error) *error = QStringLiteral("djay's library isn't on this computer (%1)").arg(QDir::toNativeSeparators(file));
        return nullptr;
    }
    const QByteArray path = QDir::toNativeSeparators(file).toUtf8();
    if (sqlite3_open_v2(path.constData(), &lib->db_, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (error) *error = QStringLiteral("djay's library can't be opened: %1").arg(QString::fromUtf8(sqlite3_errmsg(lib->db_)));
        return nullptr;
    }
    sqlite3_busy_timeout(lib->db_, 400);
    Query check(lib->db_, QStringLiteral("SELECT count(*) FROM database2"));
    if (!check.step()) {
        if (error) *error = QStringLiteral("This isn't djay's library: %1").arg(QString::fromUtf8(sqlite3_errmsg(lib->db_)));
        return nullptr;
    }
    return lib;
}

DjayLibrary::~DjayLibrary() {
    if (db_) sqlite3_close(db_);
}

qint64 DjayLibrary::dataVersion() {
    Query q(db_, QStringLiteral("PRAGMA data_version"));
    return q.step() ? q.integer(0) : -1;
}

std::vector<std::pair<qint64, QByteArray>> DjayLibrary::records(const QString &collection, const QString &key) {
    std::vector<std::pair<qint64, QByteArray>> out;
    Query q(db_, key.isEmpty() ? QStringLiteral("SELECT rowid, data FROM database2 WHERE collection = ?1")
                               : QStringLiteral("SELECT rowid, data FROM database2 WHERE collection = ?1 AND key = ?2"));
    q.bind(1, collection);
    if (!key.isEmpty()) q.bind(2, key);
    while (q.step()) out.emplace_back(q.integer(0), q.blob(1));
    return out;
}

bool DjayLibrary::refresh(QString *error) {
    const qint64 version = dataVersion();
    if (version < 0) {
        if (error) *error = QStringLiteral("djay's library can't be read now");
        return false;
    }
    if (version == version_ && generation_) return true;
    version_ = version;
    std::map<QString, DjayTrack> tracks;
    // Every title djay knows, then where each is (a file, or a streaming service), then its BPM and key.
    {
        Query q(db_, QStringLiteral("SELECT rowid, key, data FROM database2 WHERE collection = 'mediaItemTitleIDs'"));
        while (q.step()) {
            const tsaf::Value v = tsaf::parse(q.blob(2));
            DjayTrack t;
            t.id = q.text(1);
            t.row = q.integer(0);
            take(t, v);
            if (!t.id.isEmpty()) tracks[t.id] = t;
        }
    }
    for (const QString &collection : {QStringLiteral("localMediaItemLocations"), QStringLiteral("globalMediaItemLocations")}) {
        const bool local = collection.startsWith('l');
        Query q(db_, QStringLiteral("SELECT key, data FROM database2 WHERE collection = ?1"));
        q.bind(1, collection);
        while (q.step()) {
            const QString id = q.text(0);
            const tsaf::Value v = tsaf::parse(q.blob(1));
            DjayTrack &t = tracks[id];
            if (t.id.isEmpty()) t.id = id;
            if (const tsaf::Value *title = v.find(QStringLiteral("ADCMediaItemTitleID"))) take(t, *title);
            take(t, v);
            QStringList uris;
            strings(v[QStringLiteral("sourceURIs")], uris);
            if (uris.isEmpty()) strings(v[QStringLiteral("sourceURI")], uris);
            for (const QString &u : uris) {
                if (t.uri.isEmpty() || (local && u.startsWith(QLatin1String("file:")))) t.uri = u;
                if (local && t.path.isEmpty()) t.path = pathFromUri(u);
            }
            const tsaf::Value &bookmark = v[QStringLiteral("urlBookmarkData")];
            if (local && t.path.isEmpty() && bookmark.type == tsaf::Value::Blob) t.path = bookmarkPath(bookmark.blob);
        }
    }
    {
        Query q(db_, QStringLiteral("SELECT d.key, i.bpm, i.manualBPM, i.keySignatureIndex FROM secondaryIndex_mediaItemAnalyzedDataIndex i "
                                   "JOIN database2 d ON d.rowid = i.rowid"));
        while (q.step()) {
            auto it = tracks.find(q.text(0));
            if (it == tracks.end()) continue;
            it->second.bpm = !q.null(2) && q.real(2) > 0 ? q.real(2) : q.real(1);
            if (!q.null(3)) it->second.key = int(q.integer(3));
        }
    }
    // Titles without a location are djay's suggestions and the like: not tracks the DJ has.
    for (auto it = tracks.begin(); it != tracks.end();) {
        if (it->second.uri.isEmpty() && it->second.path.isEmpty()) it = tracks.erase(it);
        else ++it;
    }
    // Playlists: each one's tracks are the title IDs it names (or the rows its view lists), folders the playlists they name.
    std::vector<DjayPlaylist> playlists;
    std::map<QString, size_t> byId;
    std::map<qint64, QString> rowToId;
    for (const auto &[id, t] : tracks) rowToId[t.row] = id;
    {
        Query q(db_, QStringLiteral("SELECT key, data FROM database2 WHERE collection = 'mediaItemPlaylists'"));
        std::vector<std::pair<DjayPlaylist, QStringList>> read;
        while (q.step()) {
            const tsaf::Value v = tsaf::parse(q.blob(1));
            DjayPlaylist p;
            p.id = q.text(0);
            p.name = v[QStringLiteral("name")].toString();
            QStringList refs;
            for (const auto &[k, f] : v.fields)
                if (f.type == tsaf::Value::Array) strings(f, refs);
            read.emplace_back(p, refs);
        }
        QSet<QString> playlistIds;
        for (const auto &[p, refs] : read) playlistIds.insert(p.id);
        for (auto &[p, refs] : read) {
            for (const QString &r : refs) {
                if (tracks.count(r)) p.tracks.push_back(r);
                else if (playlistIds.contains(r) && r != p.id) p.folder = true;
            }
            byId[p.id] = playlists.size();
            playlists.push_back(p);
        }
        for (const auto &[p, refs] : read)
            for (const QString &r : refs)
                if (byId.count(r) && r != p.id) playlists[byId[r]].parent = p.id;
    }
    // The YapDatabase view of each playlist (group = its ID): its rows in order, page by page.
    {
        Query q(db_, QStringLiteral("SELECT \"group\", pageKey, prevPageKey, data FROM view_mediaItemPlaylistView_page"));
        std::map<QString, std::vector<std::tuple<QString, QString, QByteArray>>> pages;
        while (q.step()) pages[q.text(0)].emplace_back(q.text(1), q.text(2), q.blob(3));
        for (auto &[group, list] : pages) {
            auto pit = byId.find(group);
            if (pit == byId.end()) {
                for (const auto &[id, idx] : byId)
                    if (playlists[idx].name == group) { pit = byId.find(id); break; }
            }
            if (pit == byId.end() || !playlists[pit->second].tracks.empty()) continue;
            // In order: the page with no previous page first, then each page that follows it.
            std::vector<QByteArray> ordered;
            QString prev;
            for (size_t guard = 0; guard < list.size(); ++guard) {
                auto it = std::find_if(list.begin(), list.end(), [&](const auto &p) { return std::get<1>(p) == prev; });
                if (it == list.end()) break;
                ordered.push_back(std::get<2>(*it));
                prev = std::get<0>(*it);
            }
            if (ordered.size() != list.size()) { ordered.clear(); for (auto &p : list) ordered.push_back(std::get<2>(p)); }
            DjayPlaylist &p = playlists[pit->second];
            for (const QByteArray &data : ordered)
                for (int i = 0; i + 8 <= data.size(); i += 8) {
                    qint64 row;
                    std::memcpy(&row, data.constData() + i, 8);
                    const auto r = rowToId.find(row);
                    if (r != rowToId.end()) p.tracks.push_back(r->second);
                    else {  // a row of another collection that names its track (a playlist entry)
                        Query e(db_, QStringLiteral("SELECT key, data FROM database2 WHERE rowid = ?1"));
                        e.bind(1, QString::number(row));
                        if (e.step()) {
                            const QString key = e.text(0);
                            if (tracks.count(key)) { p.tracks.push_back(key); continue; }
                            QStringList refs;
                            strings(tsaf::parse(e.blob(1)), refs);
                            for (const QString &s : refs)
                                if (tracks.count(s)) { p.tracks.push_back(s); break; }
                        }
                    }
                }
        }
    }
    // History: sessions, newest first, each with the tracks played in order.
    std::vector<DjayHistory> history;
    {
        std::map<QString, DjayHistory> sessions;
        Query q(db_, QStringLiteral("SELECT key, data FROM database2 WHERE collection = 'historySessions'"));
        while (q.step()) {
            const tsaf::Value v = tsaf::parse(q.blob(1));
            DjayHistory h;
            h.id = q.text(0);
            h.device = v[QStringLiteral("deviceName")].toString();
            h.start = appleDate(v[QStringLiteral("startDate")].toNumber());
            sessions[h.id] = h;
        }
        std::vector<std::tuple<QString, double, QString, int>> items;  // session, when, title ID, deck
        Query i(db_, QStringLiteral("SELECT data FROM database2 WHERE collection = 'historySessionItems'"));
        while (i.step()) {
            const tsaf::Value v = tsaf::parse(i.blob(0));
            const tsaf::Value *title = v.find(QStringLiteral("ADCMediaItemTitleID"));
            QString id = title ? (*title)[QStringLiteral("uuid")].toString() : QString();
            if (id.isEmpty()) id = v[QStringLiteral("titleID")].toString();
            items.emplace_back(v[QStringLiteral("sessionUUID")].toString(), v[QStringLiteral("startTime")].toNumber(),
                               id, int(v[QStringLiteral("deckNumber")].toNumber()));
        }
        std::sort(items.begin(), items.end(), [](const auto &a, const auto &b) { return std::get<1>(a) < std::get<1>(b); });
        for (const auto &[session, when, id, deck] : items) {
            DjayHistory &h = sessions[session];
            if (h.id.isEmpty()) { h.id = session; h.start = appleDate(when); }
            if (tracks.count(id)) h.tracks.emplace_back(id, deck);
        }
        for (auto &[id, h] : sessions)
            if (!h.tracks.empty()) history.push_back(h);
        std::sort(history.begin(), history.end(), [](const auto &a, const auto &b) { return a.start > b.start; });
    }
    tracks_ = std::move(tracks);
    playlists_ = std::move(playlists);
    history_ = std::move(history);
    ++generation_;
    qCInfo(lcDjayLib) << "djay's library:" << tracks_.size() << "tracks," << playlists_.size() << "playlists," << history_.size() << "history sessions";
    return true;
}

std::optional<DjayTrack> DjayLibrary::match(const QString &title, const QString &artist, double duration) const {
    const QString t = normalised(title), a = normalised(artist);
    if (t.isEmpty()) return std::nullopt;
    const DjayTrack *best = nullptr;
    double bestScore = 1e9;
    for (const auto &[id, track] : tracks_) {
        if (normalised(track.title) != t) continue;
        double score = 0;
        if (!a.isEmpty() || !track.artist.isEmpty()) score += normalised(track.artist) == a ? 0 : 50;
        if (duration > 0 && track.duration > 0) score += std::min(std::abs(track.duration - duration), 40.0);
        if (track.path.isEmpty()) score += 5;  // a file over a stream of the same song
        if (score < bestScore) { bestScore = score; best = &track; }
    }
    if (!best || bestScore >= 50) return std::nullopt;
    return *best;
}

DjayTrackData DjayLibrary::trackData(const QString &id) {
    DjayTrackData out;
    QStringList debug;
    for (const auto &[row, data] : records(QStringLiteral("mediaItemAnalyzedData"), id)) {
        const tsaf::Value v = tsaf::parse(data);
        const double manual = v[QStringLiteral("manualBPM")].toNumber(0);
        out.bpm = manual > 0 ? manual : v[QStringLiteral("bpm")].toNumber(0);
        if (!v[QStringLiteral("keySignatureIndex")].isNull()) out.key = int(v[QStringLiteral("keySignatureIndex")].toNumber(-1));
        if (!v[QStringLiteral("isStraightGrid")].isNull()) out.straightGrid = v[QStringLiteral("isStraightGrid")].toNumber(1) != 0;
        debug << v.debug();
    }
    for (const auto &[row, data] : records(QStringLiteral("mediaItemUserData"), id)) {
        const tsaf::Value v = tsaf::parse(data);
        debug << v.debug();
        // Hot cues: djay's cue objects, whatever the list holding them is called, each with its time and slot.
        std::vector<const tsaf::Value *> found;
        std::function<void(const tsaf::Value &)> walk = [&](const tsaf::Value &o) {
            if (o.type == tsaf::Value::Object && o.text.contains(QLatin1String("Cue"), Qt::CaseInsensitive) &&
                !o.text.contains(QLatin1String("Magic"))) found.push_back(&o);
            for (const auto &[k, f] : o.fields) walk(f);
            for (const auto &i : o.items) walk(i);
        };
        walk(v);
        int slot = 0;
        for (const tsaf::Value *c : found) {
            ++slot;
            auto num = [&](std::initializer_list<const char *> names) -> std::optional<double> {
                for (const char *n : names) {
                    const tsaf::Value &f = (*c)[QLatin1String(n)];
                    if (!f.isNull() && f.type != tsaf::Value::String) return f.toNumber();
                }
                return std::nullopt;
            };
            const auto time = num({"time", "startTime", "position", "location"});
            if (!time || *time < 0) continue;
            Cue cue;
            cue.timeSec = *time;
            const auto number = num({"number", "index", "cueNumber", "slot"});
            cue.number = number ? int(*number) + (num({"index"}) && !num({"number"}) ? 1 : 0) : slot;
            const auto end = num({"endTime", "loopEndTime"});
            if (end && *end > *time) cue.endSec = end;
            cue.comment = (*c)[QStringLiteral("comment")].toString();
            if (cue.comment.isEmpty()) cue.comment = (*c)[QStringLiteral("name")].toString();
            cue.color = djayCueColour(int(num({"colorIndex"}).value_or(-1)), cue.number);
            out.cues.push_back(cue);
        }
        for (const char *k : {"startPoint", "startTime", "startCueTime"}) {
            const tsaf::Value &f = v[QLatin1String(k)];
            if (f.type == tsaf::Value::Float || f.type == tsaf::Value::Int) { out.startPoint = f.toNumber(); break; }
        }
    }
    if (!out.startPoint)
        for (const auto &[row, data] : records(QStringLiteral("mediaItemLocalAnalyzedData"), id)) {
            const tsaf::Value v = tsaf::parse(data);
            const tsaf::Value &f = v[QStringLiteral("magicStartCueTime")];
            if (!f.isNull()) out.startPoint = f.toNumber();
        }
    if (out.startPoint) {
        Cue start;
        start.timeSec = *out.startPoint;
        start.memory = true;
        start.color = cueColour(true, 0);
        out.cues.push_back(start);
    }
    std::sort(out.cues.begin(), out.cues.end(), [](const Cue &a, const Cue &b) { return a.timeSec < b.timeSec; });
    out.debug = debug.join(QStringLiteral(" | "));
    return out;
}

std::map<int, std::pair<QString, QDateTime>> DjayLibrary::lastLoaded() {
    std::map<int, std::pair<QString, QDateTime>> out;
    for (const auto &[row, data] : records(QStringLiteral("historySessionItems"))) {
        const tsaf::Value v = tsaf::parse(data);
        const int deck = int(v[QStringLiteral("deckNumber")].toNumber(0));
        if (deck < 1 || deck > 4) continue;
        const QDateTime when = appleDate(v[QStringLiteral("startTime")].toNumber());
        const tsaf::Value *title = v.find(QStringLiteral("ADCMediaItemTitleID"));
        const QString id = title ? (*title)[QStringLiteral("uuid")].toString() : QString();
        if (id.isEmpty()) continue;
        auto it = out.find(deck);
        if (it == out.end() || it->second.second < when) out[deck] = {id, when};
    }
    return out;
}

}  // namespace wave
