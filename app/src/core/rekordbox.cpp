#include "core/rekordbox.h"

#include "core/djaymeta.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStorageInfo>
#include <QUrl>
#include <QVariant>

#include <sqlite3.h>

#include <set>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace wave {
namespace {

// Rekordbox's database keys, as pyrekordbox (MIT) publishes them, kept XOR-ed with its BLOB_KEY.
constexpr unsigned char kMasterKey[] = {0x02, 0x05, 0x05, 0x00, 0x50, 0x0c, 0x5e, 0x0a, 0x57, 0x50, 0x0c, 0x0b, 0x06, 0x54, 0x00, 0x02, 0x03, 0x53, 0x51, 0x07, 0x0c, 0x5e, 0x00, 0x5a, 0x0c, 0x00, 0x03, 0x57, 0x0e, 0x50, 0x52, 0x05, 0x05, 0x57, 0x00, 0x52, 0x0d, 0x5d, 0x51, 0x5c, 0x07, 0x52, 0x01, 0x57, 0x51, 0x54, 0x02, 0x09, 0x07, 0x02, 0x04, 0x54, 0x55, 0x09, 0x00, 0x5e, 0x00, 0x50, 0x02, 0x03, 0x0f, 0x57, 0x5a, 0x06};
constexpr unsigned char kDeviceKey[] = {0x44, 0x0d, 0x50, 0x02, 0x50, 0x56, 0x14, 0x0c, 0x5f, 0x5b, 0x00, 0x04, 0x0f, 0x50, 0x53, 0x50, 0x44, 0x03, 0x54, 0x17, 0x4e, 0x5a, 0x0d, 0x53, 0x04, 0x06, 0x58, 0x05, 0x46, 0x1a, 0x17, 0x5c, 0x54, 0x06, 0x43, 0x14, 0x56, 0x5a, 0x1e, 0x00, 0x04, 0x56, 0x5e, 0x5e, 0x00, 0x57, 0x15, 0x54, 0x4c, 0x03, 0x03, 0x0f, 0x01, 0x57, 0x5e, 0x5e, 0x5a, 0x11, 0x45, 0x41, 0x4e, 0x12, 0x0f, 0x42};

template <size_t N> QByteArray reveal(const unsigned char (&key)[N]) {
    static const char blob[] = "657f48f84c437cc1";
    QByteArray out(static_cast<int>(N), Qt::Uninitialized);
    for (size_t i = 0; i < N; ++i) out[int(i)] = char(key[i] ^ uchar(blob[i % 16]));
    return out;
}

// A prepared statement, bound and stepped; finalised when it goes.
class Query {
public:
    Query(sqlite3 *db, const QString &sql) {
        const QByteArray text = sql.toUtf8();
        if (sqlite3_prepare_v2(db, text.constData(), int(text.size()), &stmt_, nullptr) != SQLITE_OK) stmt_ = nullptr;
    }
    ~Query() { sqlite3_finalize(stmt_); }
    bool ok() const { return stmt_ != nullptr; }
    Query &bind(const QVariant &value) {
        ++index_;
        if (!stmt_) return *this;
        if (value.typeId() == QMetaType::Int || value.typeId() == QMetaType::LongLong)
            sqlite3_bind_int64(stmt_, index_, value.toLongLong());
        else {
            const QByteArray text = value.toString().toUtf8();
            sqlite3_bind_text(stmt_, index_, text.constData(), int(text.size()), SQLITE_TRANSIENT);
        }
        return *this;
    }
    bool next() { return stmt_ && sqlite3_step(stmt_) == SQLITE_ROW; }
    QString text(int c) const {
        const auto *p = reinterpret_cast<const char *>(sqlite3_column_text(stmt_, c));
        return p ? QString::fromUtf8(p) : QString();
    }
    double real(int c) const { return sqlite3_column_double(stmt_, c); }
    qint64 integer(int c) const { return sqlite3_column_int64(stmt_, c); }

private:
    sqlite3_stmt *stmt_ = nullptr;
    int index_ = 0;
};

QString pioneerFolder() {
#ifdef Q_OS_WIN
    return QDir(qEnvironmentVariable("APPDATA", QDir::homePath())).filePath("Pioneer");
#else
    return QDir::home().filePath("Library/Application Support/Pioneer");
#endif
}


std::unique_ptr<sqlite3, decltype(&sqlite3_close)> openDatabase(const QString &path, bool device, QString *error) {
    sqlite3 *db = nullptr;
    const QByteArray uri = QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()).toString(QUrl::FullyEncoded).toUtf8() + "?mode=ro";
    if (sqlite3_open_v2(uri.constData(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, nullptr) != SQLITE_OK) {
        if (error) *error = QString::fromUtf8(sqlite3_errmsg(db));
        sqlite3_close(db);
        return {nullptr, sqlite3_close};
    }
    sqlite3_busy_timeout(db, 250);
    const QByteArray key = reveal(device ? kDeviceKey : kMasterKey);
    sqlite3_key(db, key.constData(), int(key.size()));
    sqlite3_exec(db, "PRAGMA query_only=ON", nullptr, nullptr, nullptr);
    if (sqlite3_exec(db, "SELECT count(*) FROM sqlite_master", nullptr, nullptr, nullptr) != SQLITE_OK) {
        if (error) *error = QString::fromUtf8(sqlite3_errmsg(db));
        sqlite3_close(db);
        return {nullptr, sqlite3_close};
    }
    return {db, sqlite3_close};
}

bool has(sqlite3 *db, const QString &table, const QStringList &columns) {
    Query q(db, QStringLiteral("SELECT name FROM pragma_table_info(?)"));
    q.bind(table);
    QStringList found;
    while (q.next()) found << q.text(0);
    if (found.isEmpty()) return false;
    for (const QString &c : columns) if (!found.contains(c)) return false;
    return true;
}

QString joinedPath(const QString &root, QString relative) {
    relative.replace('\\', '/');
    while (relative.startsWith('/')) relative.remove(0, 1);
    return QDir(root).filePath(relative);
}

QStringList driveRoots() {
    QStringList roots;
#ifdef Q_OS_WIN
    // The drive letters themselves: asking Qt for every mounted volume took 21 seconds on the owner's PC.
    const DWORD letters = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(letters & (1u << i))) continue;
        const wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
        const UINT type = GetDriveTypeW(root);
        if (type == DRIVE_REMOVABLE || type == DRIVE_FIXED) roots << QDir::fromNativeSeparators(QString::fromWCharArray(root));
    }
#else
    // Local drives only: a network share can take seconds to answer, or never.
    static const std::set<QString> network = {"smbfs", "nfs", "afpfs", "webdav", "cifs", "ftp", "macfuse", "osxfuse", "fuse"};
    for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
        if (!volume.isValid() || !volume.isReady()) continue;
        const QString root = volume.rootPath();
        if (network.count(QString::fromUtf8(volume.fileSystemType()).toLower()) || root == "/" || root.startsWith("/System/")) continue;
#ifdef Q_OS_MACOS
        if (QFileInfo(root).absolutePath() != QLatin1String("/Volumes")) continue;
#endif
        roots << root;
    }
#endif
    return roots;
}

QStringList stickLibraries() {
    QStringList found;
    // tests: a folder standing in for a stick, or none of this computer's own USB sticks
    const QString standIn = qEnvironmentVariable("DJAY_WAVE_STICK_ROOT");
    if (standIn.isEmpty() && qEnvironmentVariableIsSet("DJAY_WAVE_NO_STICKS")) return found;
    for (const QString &root : standIn.isEmpty() ? driveRoots() : QStringList{standIn}) {
        const QString path = QDir(root).filePath("PIONEER/rekordbox/exportLibrary.db");
        if (QFileInfo(path).isFile()) found << path;
    }
    return found;
}

QString volumeName(const QString &root) {
    const QStorageInfo volume(root);
    if (!volume.name().isEmpty()) return volume.name();
    const QString folder = QDir(root).dirName();
    return folder.isEmpty() || folder.endsWith(':') ? QDir::toNativeSeparators(root).remove('\\') : folder;
}

// One library's tracks and playlists, under ``prefix`` (ids are made unique per source) and a folder named ``title``.
void readOne(sqlite3 *db, bool device, const QString &root, const QString &prefix, const QString &title, RekordboxContent *out) {
    std::map<QString, QString> idOf;   // this source's content id -> the track's id in the browser
    std::vector<QString> everyTrack;
    std::set<QString> listed;   // the same song twice on a source (same title, artist and length) is one row
    const QString sql = device
        ? QStringLiteral("SELECT c.content_id,c.title,coalesce(a.name,''),coalesce(c.bpmx100,0)/100.0,coalesce(%1,''),"
                         "CASE WHEN coalesce(c.length,0)>36000 THEN c.length/1000.0 ELSE coalesce(c.length,0) END,c.path "
                         "FROM content c LEFT JOIN artist a ON a.artist_id=c.artist_id_artist %2")
              .arg(has(db, "key", {"key_id", "name"}) && has(db, "content", {"key_id"}) ? "k.name" : "''",
                   has(db, "key", {"key_id", "name"}) && has(db, "content", {"key_id"}) ? "LEFT JOIN \"key\" k ON k.key_id=c.key_id" : "")
        : QStringLiteral("SELECT c.ID,c.Title,coalesce(a.Name,''),coalesce(c.BPM,0)/100.0,coalesce(k.ScaleName,''),coalesce(c.Length,0),c.FolderPath "
                         "FROM djmdContent c LEFT JOIN djmdArtist a ON a.ID=c.ArtistID LEFT JOIN djmdKey k ON k.ID=c.KeyID "
                         "WHERE coalesce(c.rb_local_deleted,0)=0");
    Query q(db, sql);
    std::set<QString> unread;  // key names Wave couldn't make sense of, for the log
    while (q.next()) {
        const QString title = q.text(1);
        if (title.isEmpty() || title.startsWith(QLatin1String("$A"))) continue;   // streamed: its metadata is encrypted, and it has no file
        DjayTrack t;
        t.title = title;
        t.artist = q.text(2);
        t.bpm = q.real(3);
        t.key = keyIndexFromName(q.text(4));
        if (t.key < 0 && unread.size() < 6) unread.insert(q.text(4));
        t.duration = q.real(5);
        t.path = device ? joinedPath(root, q.text(6)) : QDir::fromNativeSeparators(q.text(6));
        if (t.path.isEmpty()) continue;
        t.id = djayTitleId(t.title, t.artist, t.duration);
        t.uri = QUrl::fromLocalFile(t.path).toString();
        idOf[q.text(0)] = t.id;
        if (listed.insert(t.id).second) everyTrack.push_back(t.id);
        out->tracks.emplace(t.id, t);
    }
    unread.erase(QString());
    unread.erase(QString());
    if (!unread.empty()) qInfo().noquote() << title << ": keys not read, for example" << QStringList(unread.begin(), unread.end()).join(" | ");
    const QString folder = prefix + QStringLiteral("root");
    out->playlists.push_back({folder, title, {}, true, {}});
    out->playlists.push_back({prefix + QStringLiteral("all"), QStringLiteral("All tracks"), folder, false, everyTrack});
    const QString table = device ? "playlist" : "djmdPlaylist";
    const QString idC = device ? "playlist_id" : "ID", nameC = device ? "name" : "Name", parentC = device ? "playlist_id_parent" : "ParentID",
                  attrC = device ? "attribute" : "Attribute", seqC = device ? "sequenceNo" : "Seq";
    const QString memberT = device ? "playlist_content" : "djmdSongPlaylist", listC = device ? "playlist_id" : "PlaylistID",
                  contentC = device ? "content_id" : "ContentID", orderC = device ? "sequenceNo" : "TrackNo";
    if (!has(db, table, {idC, nameC, parentC, attrC, seqC}) || !has(db, memberT, {listC, contentC, orderC})) return;
    std::map<QString, size_t> at;
    Query lists(db, QStringLiteral("SELECT %1,%2,coalesce(%3,''),coalesce(%4,0) FROM %5 ORDER BY %6").arg(idC, nameC, parentC, attrC, table, seqC));
    while (lists.next()) {
        if (lists.integer(3) > 1) continue;   // smart lists and the like are Rekordbox's own
        DjayPlaylist p;
        p.id = prefix + lists.text(0);
        p.name = lists.text(1);
        const QString parent = lists.text(2);
        p.parent = parent.isEmpty() || parent == QLatin1String("root") || parent == QLatin1String("0") ? folder : prefix + parent;
        p.folder = lists.integer(3) == 1;
        at[lists.text(0)] = out->playlists.size();
        out->playlists.push_back(p);
    }
    Query members(db, QStringLiteral("SELECT %1,%2 FROM %3 ORDER BY %1,%4").arg(listC, contentC, memberT, orderC));
    while (members.next()) {
        const auto list = at.find(members.text(0));
        const auto track = idOf.find(members.text(1));
        if (list != at.end() && track != idOf.end()) out->playlists[list->second].tracks.push_back(track->second);
    }
}

}  // namespace

QString rekordboxMasterDatabase() {
    const QString override = qEnvironmentVariable("RKBX_WAVE_MASTER_DB");
    if (!override.isEmpty()) return override;
    QFile options(QDir(pioneerFolder()).filePath("rekordboxAgent/storage/options.json"));
    if (options.open(QIODevice::ReadOnly)) {
        for (const QJsonValue &pair : QJsonDocument::fromJson(options.readAll()).object().value("options").toArray()) {
            const QJsonArray kv = pair.toArray();
            if (kv.size() == 2 && kv[0].toString() == QLatin1String("db-path") && QFileInfo::exists(kv[1].toString())) return kv[1].toString();
        }
    }
    return QDir(pioneerFolder()).filePath("rekordbox/master.db");
}

namespace {
// "Am", "F#m", "Db", "Bbm": the pitch class (0-11) and whether it is minor; false if it isn't a key.
bool parseKey(QString n, int *pitchClass, bool *minor) {
    n = n.trimmed();
    if (n.isEmpty()) return false;
    // "Amin" and "Fmaj" too, as some tag editors write them into a collection
    if (n.endsWith(QLatin1String("maj"))) n.chop(3);
    else if (n.endsWith(QLatin1String("min"))) n.chop(2);
    *minor = n.endsWith('m');
    if (*minor) n.chop(1);
    static const std::map<QString, int> pitch = {{"C", 0}, {"C#", 1}, {"Db", 1}, {"D", 2}, {"D#", 3}, {"Eb", 3}, {"E", 4}, {"F", 5}, {"F#", 6}, {"Gb", 6},
                                                 {"G", 7}, {"G#", 8}, {"Ab", 8}, {"A", 9}, {"A#", 10}, {"Bb", 10}, {"B", 11}};
    const auto it = pitch.find(n);
    if (it == pitch.end()) return false;
    *pitchClass = it->second;
    return true;
}
}  // namespace

int keyIndexFromName(const QString &name) {
    // Rekordbox can write keys the Camelot way (8A, 11B), as this DJ's stick does.
    for (int i = 0; i < 24; ++i)
        if (name.trimmed().compare(djayKeyCamelot(i), Qt::CaseInsensitive) == 0) return i;
    int wanted = 0;
    bool wantMinor = false;
    if (!parseKey(name, &wanted, &wantMinor)) return -1;
    for (int i = 0; i < 24; ++i) {   // djay's own table of its 24 keys, matched by pitch
        int pc = 0;
        bool minor = false;
        if (parseKey(djayKeyName(i), &pc, &minor) && pc == wanted && minor == wantMinor) return i;
    }
    return -1;
}

QString stickSignature() {
    QStringList parts;
    for (const QString &path : stickLibraries()) {
        const QFileInfo info(path);
        parts << QStringLiteral("%1|%2|%3").arg(path).arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
    }
    return parts.join('\n');
}

RekordboxContent readRekordbox() {
    RekordboxContent out;
    const QString master = rekordboxMasterDatabase();
    if (QFileInfo(master).isFile()) {
        QString error;
        if (auto db = openDatabase(master, false, &error)) readOne(db.get(), false, QFileInfo(master).absolutePath() + "/share", QStringLiteral("rbc:"), QStringLiteral("Rekordbox"), &out);
        else out.error = QStringLiteral("Rekordbox's collection can't be read: %1").arg(error);
    }
    int n = 0;
    for (const QString &path : stickLibraries()) {
        QString error;
        const QString root = QDir(QFileInfo(path).dir().absoluteFilePath("../..")).absolutePath();
        if (auto db = openDatabase(path, true, &error)) readOne(db.get(), true, root, QStringLiteral("rbu%1:").arg(++n), QStringLiteral("USB: ") + volumeName(root), &out);
    }
    return out;
}

}  // namespace wave
