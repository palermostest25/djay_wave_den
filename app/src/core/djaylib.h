// djay's library (MediaLibrary.db beside "djay Media Library"), strictly read-only: what the touch browser lists
// (every track, playlists, history, search) and what the deck screen needs for a loaded track (its file, BPM, key,
// hot cues and start point). Every record is keyed by djay's title ID, the same for one track across collections.
// One thread at a time; reads are snapshots, re-read when djay has written (SQLite's data_version).
#pragma once

#include "core/anlz.h"
#include "core/tsaf.h"

#include <QDateTime>
#include <QMetaType>
#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <optional>
#include <vector>

struct sqlite3;

namespace wave {

struct DjayTrack {
    QString id;                    // djay's title ID
    QString title, artist, album, genre;
    double duration = 0, bpm = 0;
    int key = -1;                  // djay's key index (keyName)
    QString path;                  // the local file, "" for a streamed track
    QString uri;                   // where djay has it (file:// or a service's)
    qint64 row = 0;                // its row in djay's database
};

struct DjayPlaylist {
    QString id, name, parent;
    bool folder = false;
    std::vector<QString> tracks;   // title IDs, in order
};

struct DjayHistory {
    QString id, device;
    QDateTime start;
    std::vector<std::pair<QString, int>> tracks;  // (title ID, deck number or 0), in the order played
};

struct DjayTrackData {
    std::vector<Cue> cues;         // hot cues (and saved loops), and the start point as a marker
    std::optional<double> startPoint;
    double bpm = 0;
    int key = -1;
    bool straightGrid = true;
    QString debug;                 // the records as read, for the log
};

// djay's key index as djay names keys (as djay writes it: Bbm, F#...), "" outside 0-23.
QString djayKeyName(int index);
QString djayKeyCamelot(int index);  // 8A, 3B...
bool djayKeysMatch(int a, int b);   // mix in key: the same place on the wheel, or one step along the same ring
// A hot cue's colour as djay draws it (its own palette, read from djay); without one, the pad's usual colour.
QColor djayCueColour(int colorIndex, int number);

QString djayLibraryFolder();       // ~/Music/djay/djay Media Library(.djayMediaLibrary)
QString djayLibraryFile();         // ...\MediaLibrary.db, "" when djay has none on this computer
// A file:// URI as djay writes it ("file:///C:%5CUsers%5C..." on Windows) as a local path.
QString pathFromUri(const QString &uri);
QString normalised(const QString &text);  // for matching titles: folded, spaces squeezed

class DjayLibrary {
public:
    static std::unique_ptr<DjayLibrary> open(const QString &file, QString *error = nullptr);
    ~DjayLibrary();

    qint64 dataVersion();          // changes whenever djay commits
    // Everything, re-read when djay has written since: tracks by title ID, playlists, history.
    bool refresh(QString *error = nullptr);
    const std::map<QString, DjayTrack> &tracks() const { return tracks_; }
    const std::vector<DjayPlaylist> &playlists() const { return playlists_; }
    const std::vector<DjayHistory> &history() const { return history_; }
    int generation() const { return generation_; }  // bumped each time refresh() read something new

    // The track djay reports on a deck (OSC sends its title, artist and length).
    std::optional<DjayTrack> match(const QString &title, const QString &artist, double duration) const;
    DjayTrackData trackData(const QString &id);
    // The newest history entry per deck (1-4): what djay last loaded there, as (title ID, when).
    std::map<int, std::pair<QString, QDateTime>> lastLoaded();

private:
    DjayLibrary() = default;
    std::vector<std::pair<qint64, QByteArray>> records(const QString &collection, const QString &key = {});
    sqlite3 *db_ = nullptr;
    QString file_;
    qint64 version_ = -1;
    int generation_ = 0;
    std::map<QString, DjayTrack> tracks_;
    std::vector<DjayPlaylist> playlists_;
    std::vector<DjayHistory> history_;
};

}  // namespace wave
Q_DECLARE_METATYPE(wave::DjayTrack)
