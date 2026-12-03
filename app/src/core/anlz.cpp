#include "core/anlz.h"

#include <cmath>

namespace wave {

QColor cueColour(bool memory, int number) {
    if (memory) return QColor(255, 190, 0);  // amber
    // djay's hot cue colours, slot by slot
    static const QColor hotCues[] = {{230, 40, 40}, {255, 145, 20}, {240, 220, 45}, {70, 230, 70},
                                     {50, 200, 215}, {35, 70, 205}, {160, 60, 205}, {230, 70, 160}};
    return number >= 1 && number <= 8 ? hotCues[number - 1] : QColor(0, 200, 130);
}

double originalBpm(const std::vector<Beat> &grid) {
    for (const Beat &beat : grid)
        if (beat.bpm > 0) return beat.bpm;
    double total = 0;
    int intervals = 0;
    for (size_t i = 1; i < grid.size(); ++i) {
        const double delta = grid[i].timeMs - grid[i - 1].timeMs;
        if (delta > 0) { total += delta; ++intervals; }
    }
    return intervals && total > 0 ? 60000.0 / (total / intervals) : 0.0;
}

std::vector<Beat> steadyGrid(double bpm, double anchorSec, int anchorNumber, double duration) {
    std::vector<Beat> grid;
    if (!(bpm > 20 && bpm < 400) || !(duration > 0) || duration > 4 * 3600) return grid;
    const double step = 60.0 / bpm;
    const long first = long(std::ceil((0 - anchorSec) / step - 1e-9));
    const long last = long(std::floor((duration - anchorSec) / step + 1e-9));
    grid.reserve(size_t(std::max(0L, last - first + 1)));
    for (long n = first; n <= last; ++n) {
        const int number = int(((anchorNumber - 1 + n) % 4 + 4) % 4) + 1;
        grid.push_back({(anchorSec + n * step) * 1000.0, number, bpm});
    }
    return grid;
}

}  // namespace wave
