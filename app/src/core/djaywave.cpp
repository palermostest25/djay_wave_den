#include "core/djaywave.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <map>

namespace wave {
namespace {

QByteArray bytes(const QJsonObject &o, const char *key) {
    return QByteArray::fromBase64(o.value(QLatin1String(key)).toString().toLatin1());
}

QRgb expand565(quint16 v) {
    const int r = v >> 11 & 31, g = v >> 5 & 63, b = v & 31;
    return qRgb(r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2);
}

QRgb mix(const QColor &from, double white) {
    const double w = std::clamp(white, 0.0, 1.0);
    return qRgb(int(from.red() + (255 - from.red()) * w), int(from.green() + (255 - from.green()) * w),
                int(from.blue() + (255 - from.blue()) * w));
}

}  // namespace

std::shared_ptr<const DjayWave> parseDjayWave(const QJsonObject &o) {
    auto w = std::make_shared<DjayWave>();
    w->name = o.value(QStringLiteral("name")).toString();
    w->path = o.value(QStringLiteral("path")).toString();
    w->duration = o.value(QStringLiteral("dur")).toDouble();
    w->rate = o.value(QStringLiteral("rate")).toDouble();
    w->levelRate = o.value(QStringLiteral("levelRate")).toDouble();
    const QByteArray colours = bytes(o, "colors"), peak = bytes(o, "peak"), rms = bytes(o, "rms");
    if (!(w->rate > 0) || !(w->levelRate > 0) || colours.size() < 2 || peak.isEmpty()) return nullptr;
    w->colours.resize(size_t(colours.size() / 2));
    for (size_t i = 0; i < w->colours.size(); ++i)  // little-endian, as djay holds them
        w->colours[i] = quint16(quint8(colours[qsizetype(i * 2)]) | quint8(colours[qsizetype(i * 2 + 1)]) << 8);
    w->peak.assign(peak.begin(), peak.end());
    w->rms.assign(rms.begin(), rms.end());
    for (const QJsonValue &v : o.value(QStringLiteral("beats")).toArray()) w->beats.push_back(v.toDouble());
    for (const QJsonValue &v : o.value(QStringLiteral("bars")).toArray()) w->bars.push_back(v.toInt());
    return w;
}

std::vector<Beat> djayGrid(const DjayWave &w) {
    std::vector<Beat> grid;
    for (size_t i = 0; i < w.beats.size(); ++i) {
        Beat b;
        b.timeMs = w.beats[i] * 1000;
        b.number = i < w.bars.size() && w.bars[i] >= 1 ? w.bars[i] : int(i % 4) + 1;
        const size_t j = i + 1 < w.beats.size() ? i : i - 1;
        if (w.beats.size() > 1 && w.beats[j + 1] > w.beats[j]) b.bpm = 60 / (w.beats[j + 1] - w.beats[j]);
        grid.push_back(b);
    }
    return grid;
}

std::shared_ptr<Analysis> djayAnalysis(const DjayWave &w) {
    auto a = std::make_shared<Analysis>();
    const size_t n = w.colours.size();
    a->duration = double(n) / w.rate;
    a->songPath = w.path;
    a->low.resize(n);
    a->core.resize(n);
    a->mid.resize(n);
    a->high.resize(n);
    a->colours.resize(n);
    const double step = w.levelRate / w.rate;  // levels are finer than colours
    for (size_t i = 0; i < n; ++i) {
        const size_t from = std::min(size_t(double(i) * step), w.peak.size() - 1);
        const size_t to = std::clamp(size_t(double(i + 1) * step), from + 1, w.peak.size());
        int peak = 0, rms = 0, count = 0;
        for (size_t j = from; j < to; ++j) {
            peak = std::max<int>(peak, w.peak[j]);
            if (j < w.rms.size()) { rms += w.rms[j]; ++count; }
        }
        // a little expanded, as djay draws it: loud stays loud, and the dips between the kicks show
        a->low[i] = std::pow(float(peak) / 255.f, 1.5f);
        a->core[i] = count ? std::pow(float(rms) / float(count) / 255.f, 1.5f) : 0.f;
        a->colours[i] = expand565(w.colours[i]);
    }
    a->grid = djayGrid(w);
    a->originalBpm = originalBpm(a->grid);
    return a;
}

QColor sectionColour(const QString &name) {
    // As djay's own overview shows them (picked from its window). Matched by letters only: "Pre-Chorus", "PreChorus".
    static const std::map<QString, QColor> colours = {
        {"intro", QColor("#2d7be5")}, {"outro", QColor("#2d7be5")}, {"groove", QColor("#10a7a0")}, {"buildup", QColor("#d5861a")},
        {"drop", QColor("#5b48e0")}, {"breakdown", QColor("#937f4b")}, {"break", QColor("#8e9bb0")}, {"trim", QColor("#555d68")},
        {"verse", QColor("#00a46e")}, {"chorus", QColor("#c8406a")}, {"prechorus", QColor("#d97000")}, {"postchorus", QColor("#c8406a")},
        {"instrumental", QColor("#1c9fb8")}, {"inst", QColor("#1c9fb8")}, {"bridge", QColor("#9a6ab8")}, {"vocal", QColor("#c8406a")}};
    QString key;
    for (const QChar c : name)
        if (c.isLetter()) key += c.toLower();
    const auto it = colours.find(key);
    return it == colours.end() ? QColor("#8e9bb0") : it->second;
}

std::shared_ptr<Analysis> djayLook(const Analysis &base, const std::vector<SongSection> &sections) {
    auto a = std::make_shared<Analysis>(base);
    const size_t n = base.low.size();
    if (!n) return a;
    const bool djays = base.colours.size() == n;  // djay's colours say how bright; else Wave's bands do
    a->colours.resize(n);
    a->core.resize(n);
    a->mid.resize(n);
    a->high.resize(n);
    // Wave's own bands: white where the highs stand out against the rest of this track.
    float usual = 0, bright = 1;
    if (!djays && base.high.size() == n) {
        std::vector<float> sorted = base.high;
        std::sort(sorted.begin(), sorted.end());
        usual = sorted[n * 3 / 4];
        bright = std::max(usual + .01f, sorted[n * 98 / 100]);
    }
    size_t section = 0;
    QColor body = sectionColour(QString());
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) * base.duration / double(n);
        while (section < sections.size() && t >= sections[section].end) ++section;
        // a shade darker than the section's own colour, so the bright parts stand out of it as they do in djay
        body = sectionColour(section < sections.size() && t >= sections[section].start ? sections[section].name : QString()).darker(118);
        double white = 0;
        if (djays) {
            const QRgb c = base.colours[i];
            white = (0.3 * qRed(c) + 0.59 * qGreen(c) + 0.11 * qBlue(c) - 162) / 74;
        } else {
            const float low = base.low[i], mid = i < base.mid.size() ? base.mid[i] : 0, high = i < base.high.size() ? base.high[i] : 0;
            const float height = std::max({low, mid, high});
            white = (high - usual) / (bright - usual);
            a->low[i] = std::pow(std::min(1.f, height), 1.5f);
            a->core[i] = std::pow(std::min(1.f, low * .6f), 1.5f);
        }
        a->colours[i] = mix(body, std::clamp(white, 0.0, 1.0) * .88);
    }
    return a;
}

int sectionBar(const std::vector<Beat> &grid, size_t beat, const std::vector<SongSection> &sections) {
    if (beat >= grid.size()) return 0;
    const double t = grid[beat].timeMs / 1000;
    double from = -1e9;
    for (const SongSection &s : sections)
        if (s.start <= t + .2) from = s.start;
    int bar = 0;
    for (size_t i = beat + 1; i-- > 0 && grid[i].timeMs / 1000 >= from - .2;)
        if (grid[i].number == 1) ++bar;
    return bar;
}

}  // namespace wave
