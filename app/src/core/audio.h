// Audio files decoded to mono floats, a block at a time: Media Foundation on Windows (MP3, AAC/M4A, WAV, FLAC,
// ALAC, WMA), Core Audio on macOS (all it plays), and Wave's own reader for WAV and AIFF everywhere (and the only
// one on Linux, where Wave is just tested).
#pragma once

#include <QString>

#include <functional>

namespace wave::audio {

struct Format { int sampleRate = 0; double duration = 0; };  // duration 0 when the decoder can't tell beforehand

// Calls ``begin`` once with the format, then ``block`` with mono samples until the file ends or ``block`` returns false.
// False (and ``error``) when the file can't be decoded.
bool decode(const QString &path, const std::function<void(const Format &)> &begin,
            const std::function<bool(const float *samples, int count)> &block, QString *error = nullptr);

// WAV (PCM 8/16/24/32-bit, float 32/64) and AIFF/AIFC (PCM, big or little endian), read directly.
bool decodePcmFile(const QString &path, const std::function<void(const Format &)> &begin,
                   const std::function<bool(const float *, int)> &block, QString *error = nullptr);

}  // namespace wave::audio
