// djay's own waveform, as the bridge reads it out of djay (a colour and a level per column, and the beat grid), and
// djay's look: each section of the song in its own colour, with white where it is bright.
#pragma once

#include "core/anlz.h"

#include <QJsonObject>

#include <memory>

namespace wave {

// One part of djay's song structure: Intro, Groove, Break, Buildup, Drop, Breakdown, Outro...
struct SongSection { double start = 0, end = 0, energy = 0; QString name; };

struct DjayWave {
    QString name, path;                 // the track djay read it from
    double duration = 0;                // seconds
    double rate = 0, levelRate = 0;     // columns a second, of the colours and of the levels
    std::vector<quint16> colours;       // RGB565
    std::vector<quint8> peak, rms;
    std::vector<double> beats;          // seconds
    std::vector<int> bars;              // each beat's place in its bar, 1-4
};

// The bridge's "wave" object; nullptr when it holds no whole waveform.
std::shared_ptr<const DjayWave> parseDjayWave(const QJsonObject &wave);

// djay's beat grid, every beat as it found them.
std::vector<Beat> djayGrid(const DjayWave &wave);

// As Wave draws it, one column per djay colour column, in djay's frequency colours.
std::shared_ptr<Analysis> djayAnalysis(const DjayWave &wave);

QColor sectionColour(const QString &name);

// ``base`` (djay's waveform, or Wave's own three bands) coloured by section as djay shows it.
std::shared_ptr<Analysis> djayLook(const Analysis &base, const std::vector<SongSection> &sections);

// The number of the bar that starts on beat ``beat`` of ``grid``: counted from its section's first bar, as djay does.
int sectionBar(const std::vector<Beat> &grid, size_t beat, const std::vector<SongSection> &sections);

}  // namespace wave
