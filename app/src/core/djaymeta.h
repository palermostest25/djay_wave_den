// djay's own analysis of a track (<title ID>.djayMetadata, one file per track djay has analysed: local, Rekordbox's,
// a USB stick's or streamed). On macOS a binary plist in djay's group container; Windows' djay keeps the same files
// encrypted (DJMD header), not read yet. What Wave draws from it: djay's RGB waveform (172 columns a second, each a
// 16-bit RGB565 colour whose brightness is the level), its beat grid (every beat, and which is the first downbeat), its
// BPM and key. Format as djay-phrase-tool (MIT) documents it, the colours as worked out from the owner's tracks.
#pragma once

#include "core/anlz.h"

#include <QByteArray>
#include <QString>
#include <QVariant>

#include <memory>
#include <optional>

namespace wave {

// djay's title ID: the MD5 of title, artist and whole seconds, lower case, tab-separated.
QString djayTitleId(const QString &title, const QString &artist, double duration);

QStringList djayMetadataFolders();  // where djay keeps its analysis files on this computer
QString djayMetadataFile(const QString &titleId, const QStringList &folders = djayMetadataFolders());  // "" when none

// A binary plist (bplist00) as QVariant: maps, lists, strings, byte arrays, numbers, booleans. Null when damaged.
QVariant readBinaryPlist(const QByteArray &data);
QByteArray inflate(const QByteArray &zlib);  // a zlib stream, as djay compresses its arrays; "" when damaged

struct DjayAnalysis {
    std::shared_ptr<Analysis> analysis;  // colours and heights, the beat grid, the BPM
    int key = -1;                         // djay's key index
    QString title, artist;
    int source = 0;                       // 1 a file, 2 Spotify, 4 SoundCloud, 7 Apple Music...
};

// The analysis in ``file`` (or the plist's bytes): empty, with ``error``, when it can't be read.
std::optional<DjayAnalysis> readDjayMetadata(const QByteArray &bytes, QString *error = nullptr);
std::optional<DjayAnalysis> loadDjayMetadata(const QString &file, QString *error = nullptr);

}  // namespace wave
