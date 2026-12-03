// Wave's own analysis of an audio file: Rekordbox-style three-band heights (lows, mids, highs) at 150 columns a
// second, as Rekordbox Wave draws them. Kept on disk per file (by its path, size and time), so a track loads at
// once the second time.
#pragma once

#include "core/anlz.h"

#include <atomic>
#include <functional>
#include <memory>

namespace wave {

constexpr int kColumnsPerSecond = 150;

// Splits mono samples into three bands and keeps each column's peak: fed block by block, as decoded.
class BandAnalyser {
public:
    explicit BandAnalyser(int sampleRate);
    void feed(const float *samples, int count);
    Analysis finish(double duration);  // the heights, scaled to 0..1

private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };
    static Biquad lowPass(double f, double rate);
    static Biquad highPass(double f, double rate);
    int rate_;
    double perColumn_, inColumn_ = 0;
    Biquad low1_, low2_, high1_, high2_, midLo1_, midLo2_, midHi1_, midHi2_;
    float peakLow_ = 0, peakMid_ = 0, peakHigh_ = 0;
    std::vector<float> low_, mid_, high_;
};

// The analysis of ``path``: from Wave's cache when it has it, else decoded and analysed (and cached). Empty, with
// ``error``, when the file can't be read. ``cancel`` stops a long decode early.
std::shared_ptr<Analysis> analyseFile(const QString &path, QString *error = nullptr, const std::atomic<bool> *cancel = nullptr);

QString analysisCacheFolder();
QByteArray serialise(const Analysis &a);
bool deserialise(const QByteArray &data, Analysis &a);

}  // namespace wave
