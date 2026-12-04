// A track as Wave draws it: the three-band waveform (Wave analyses the audio itself; djay keeps no waveform
// Wave can read), the beat grid and the cues. The layout is Rekordbox Wave's, so its renderer draws it unchanged.
#pragma once

#include <QColor>
#include <QString>

#include <optional>
#include <vector>

namespace wave {

struct Beat {
    double timeMs = 0;   // from the start of the track
    int number = 0;      // 1-4 within its bar
    double bpm = 0;      // 0 when unknown
};

struct Cue {
    double timeSec = 0;
    QColor color;
    bool memory = false;           // a marker (djay's start point), else a hot cue
    int number = 0;                // hot cue slot, 1-8
    std::optional<double> endSec;  // a saved loop's end
    QString comment;
};

// One track's analysis, as Wave draws it: three bands of 0..1 heights at 150 columns a second.
struct Analysis {
    std::vector<float> low, mid, high;
    std::vector<QRgb> colours;     // djay's RGB waveform: a colour per column, its height in ``low`` (empty: three bands)
    std::vector<float> core;       // with ``colours``: the average level, drawn brighter inside the peak (may be empty)
    double duration = 0;           // seconds
    bool threeBand = true;         // false: one level (a streamed track's live meter) shown in all three bands
    QString songPath;              // the audio file analysed
    std::vector<Beat> grid;
    std::vector<Cue> cues;
    double originalBpm = 0;

    bool empty() const { return low.empty(); }
    int columns() const { return int(low.size()); }
};

QColor cueColour(bool memory, int number);
double originalBpm(const std::vector<Beat> &grid);

// A steady grid: beats of ``bpm`` with one on ``anchorSec`` (beat ``anchorNumber`` of its bar), across ``duration``.
std::vector<Beat> steadyGrid(double bpm, double anchorSec, int anchorNumber, double duration);

}  // namespace wave
