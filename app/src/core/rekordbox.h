// Rekordbox's libraries, strictly read-only (as Rekordbox Wave reads them): the collection (master.db) and every USB
// stick's export (PIONEER/rekordbox/exportLibrary.db), both SQLCipher databases. They are listed in Wave's browser
// beside djay's own library as tracks and playlists, so a DJ who prepares in Rekordbox can load from either.
#pragma once

#include "core/djaylib.h"

#include <QString>

#include <map>
#include <vector>

namespace wave {

struct RekordboxContent {
    std::map<QString, DjayTrack> tracks;
    std::vector<DjayPlaylist> playlists;   // the collection and each stick as a folder, their playlists beneath
    QString error;                         // why nothing was read, "" when something was or nothing is installed
};

// master.db and each mounted stick's library (local drives only). Quiet and empty when there is none.
RekordboxContent readRekordbox();
QString rekordboxMasterDatabase();
// The sticks with a Rekordbox export and each export's size and time: it changes when one comes, goes or is written.
QString stickSignature();
int keyIndexFromName(const QString &name);   // "Am", "F#m", "Db" -> djay's key index (-1 if not a key)

}  // namespace wave
