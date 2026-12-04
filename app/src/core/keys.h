// Musical keys as the DJ wants them read: as djay names them, Alphanumeric (Camelot-style, 8A), or Classic (Am).
#pragma once

#include <QString>

namespace wave {

// "djay" (as djay names them), "alphanumeric" or "classic". Set once from Settings; read wherever a key is shown.
void setKeyNotation(const QString &notation);
QString keyNotation();

// How djay itself writes keys, which "djay" follows: 0 major names only (a minor key by its relative major), 1 musical,
// 2 Open Key, 3 Camelot.
void setDjayKeyFormat(int format);

// The key in the chosen notation; text it can't read as a key comes back as it is.
QString keyText(const QString &key);
QString keyText(const QString &key, const QString &notation);

}  // namespace wave
