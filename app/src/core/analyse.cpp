#include "core/analyse.h"

#include "core/audio.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace wave {
namespace {

constexpr quint32 kMagic = 0x444a5756;  // "DJWV"
constexpr quint32 kFormat = 2;           // bump when the analysis changes: older caches are analysed again

// Band crossovers (Hz), as Rekordbox splits its three-band waveform.
constexpr double kLowTop = 180, kHighBottom = 2600;
// Each band's peak, times this, is a full-height column: lows are loud, highs quiet.
constexpr double kLowScale = 1.25, kMidScale = 1.9, kHighScale = 3.4;

}  // namespace

BandAnalyser::Biquad BandAnalyser::lowPass(double f, double rate) {
    // RBJ's cookbook, Q = 1/sqrt(2): a Butterworth stage
    const double w = 2 * M_PI * f / rate, c = std::cos(w), alpha = std::sin(w) / (2 * M_SQRT1_2);
    const double a0 = 1 + alpha;
    Biquad q;
    q.b0 = (1 - c) / 2 / a0; q.b1 = (1 - c) / a0; q.b2 = (1 - c) / 2 / a0;
    q.a1 = -2 * c / a0; q.a2 = (1 - alpha) / a0;
    return q;
}

BandAnalyser::Biquad BandAnalyser::highPass(double f, double rate) {
    const double w = 2 * M_PI * f / rate, c = std::cos(w), alpha = std::sin(w) / (2 * M_SQRT1_2);
    const double a0 = 1 + alpha;
    Biquad q;
    q.b0 = (1 + c) / 2 / a0; q.b1 = -(1 + c) / a0; q.b2 = (1 + c) / 2 / a0;
    q.a1 = -2 * c / a0; q.a2 = (1 - alpha) / a0;
    return q;
}

BandAnalyser::BandAnalyser(int sampleRate) : rate_(std::max(8000, sampleRate)), perColumn_(double(rate_) / kColumnsPerSecond) {
    const double nyquistSafe = rate_ * .45;
    low1_ = low2_ = lowPass(kLowTop, rate_);
    high1_ = high2_ = highPass(std::min(kHighBottom, nyquistSafe), rate_);
    midLo1_ = midLo2_ = highPass(kLowTop, rate_);
    midHi1_ = midHi2_ = lowPass(std::min(kHighBottom, nyquistSafe), rate_);
}

void BandAnalyser::feed(const float *samples, int count) {
    for (int i = 0; i < count; ++i) {
        const double x = samples[i];
        const double lo = low2_.run(low1_.run(x));
        const double hi = high2_.run(high1_.run(x));
        const double mid = midHi2_.run(midHi1_.run(midLo2_.run(midLo1_.run(x))));
        peakLow_ = std::max(peakLow_, float(std::abs(lo)));
        peakMid_ = std::max(peakMid_, float(std::abs(mid)));
        peakHigh_ = std::max(peakHigh_, float(std::abs(hi)));
        inColumn_ += 1;
        if (inColumn_ >= perColumn_) {
            inColumn_ -= perColumn_;
            low_.push_back(peakLow_);
            mid_.push_back(peakMid_);
            high_.push_back(peakHigh_);
            peakLow_ = peakMid_ = peakHigh_ = 0;
        }
    }
}

Analysis BandAnalyser::finish(double duration) {
    if (inColumn_ > perColumn_ * .25) {
        low_.push_back(peakLow_);
        mid_.push_back(peakMid_);
        high_.push_back(peakHigh_);
    }
    Analysis a;
    a.duration = duration > 0 ? duration : low_.size() / double(kColumnsPerSecond);
    const size_t n = low_.size();
    a.low.resize(n); a.mid.resize(n); a.high.resize(n);
    // A gentle curve, as Rekordbox's heights read: quiet detail visible, loud parts not all flat at the top.
    auto shape = [](double v) { return float(std::clamp(std::pow(std::clamp(v, 0.0, 1.5), .8), 0.0, 1.0)); };
    for (size_t i = 0; i < n; ++i) {
        a.low[i] = shape(low_[i] * kLowScale);
        a.mid[i] = shape(mid_[i] * kMidScale);
        a.high[i] = shape(high_[i] * kHighScale);
    }
    return a;
}

QString analysisCacheFolder() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (base.isEmpty()) base = QDir::tempPath();
    return QDir(base).filePath(QStringLiteral("djay Wave/waveforms"));
}

QByteArray serialise(const Analysis &a) {
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s << kMagic << kFormat << a.duration << quint32(a.low.size());
    auto put = [&](const std::vector<float> &v) {
        QByteArray bytes(qsizetype(v.size()), '\0');
        for (size_t i = 0; i < v.size(); ++i) bytes[qsizetype(i)] = char(uchar(std::lround(std::clamp(v[i], 0.f, 1.f) * 255)));
        s.writeRawData(bytes.constData(), int(bytes.size()));
    };
    put(a.low); put(a.mid); put(a.high);
    return out;
}

bool deserialise(const QByteArray &data, Analysis &a) {
    QDataStream s(data);
    s.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0, format = 0, n = 0;
    double duration = 0;
    s >> magic >> format >> duration >> n;
    if (s.status() != QDataStream::Ok || magic != kMagic || format != kFormat || n > 150u * 3600 * 4) return false;
    if (data.size() < 4 + 4 + 8 + 4 + qint64(n) * 3) return false;
    auto get = [&](std::vector<float> &v) {
        QByteArray bytes(qsizetype(n), '\0');
        if (s.readRawData(bytes.data(), int(n)) != int(n)) return false;
        v.resize(n);
        for (quint32 i = 0; i < n; ++i) v[i] = uchar(bytes[qsizetype(i)]) / 255.f;
        return true;
    };
    a = Analysis{};
    a.duration = duration;
    return get(a.low) && get(a.mid) && get(a.high);
}

std::shared_ptr<Analysis> analyseFile(const QString &path, QString *error, const std::atomic<bool> *cancel) {
    const QFileInfo info(path);
    if (!info.isFile()) {
        if (error) *error = QStringLiteral("The file isn't there: %1").arg(QDir::toNativeSeparators(path));
        return nullptr;
    }
    const QByteArray key = QCryptographicHash::hash(
        (info.absoluteFilePath() + '|' + QString::number(info.size()) + '|' + QString::number(info.lastModified().toMSecsSinceEpoch())).toUtf8(),
        QCryptographicHash::Sha1).toHex();
    const QString cacheFile = QDir(analysisCacheFolder()).filePath(QString::fromLatin1(key) + ".wave");
    {
        QFile f(cacheFile);
        auto a = std::make_shared<Analysis>();
        if (f.open(QIODevice::ReadOnly) && deserialise(f.readAll(), *a) && !a->empty()) {
            a->songPath = path;
            return a;
        }
    }
    std::unique_ptr<BandAnalyser> bands;
    audio::Format format;
    QString why;
    const bool ok = audio::decode(
        path, [&](const audio::Format &f) { format = f; bands = std::make_unique<BandAnalyser>(f.sampleRate); },
        [&](const float *s, int n) {
            if (cancel && cancel->load()) return false;
            bands->feed(s, n);
            return true;
        },
        &why);
    if (cancel && cancel->load()) {
        if (error) *error = QStringLiteral("Cancelled");
        return nullptr;
    }
    if (!ok || !bands) {
        if (error) *error = why.isEmpty() ? QStringLiteral("The audio couldn't be decoded") : why;
        return nullptr;
    }
    auto a = std::make_shared<Analysis>(bands->finish(format.duration));
    if (a->empty()) {
        if (error) *error = QStringLiteral("No audio in the file");
        return nullptr;
    }
    a->songPath = path;
    QDir().mkpath(analysisCacheFolder());
    QSaveFile out(cacheFile);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(serialise(*a));
        out.commit();
    }
    return a;
}

}  // namespace wave
