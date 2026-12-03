#include "core/djaymeta.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace wave {
namespace {

class Plist {
public:
    explicit Plist(const QByteArray &d) : d_(d), p_(reinterpret_cast<const uchar *>(d.constData())), n_(d.size()) {}
    QVariant top() {
        if (n_ < 40 || !d_.startsWith("bplist00")) return {};
        const uchar *t = p_ + n_ - 32;
        offsetSize_ = t[6];
        refSize_ = t[7];
        count_ = qFromBigEndian<quint64>(t + 8);
        const quint64 top = qFromBigEndian<quint64>(t + 16), table = qFromBigEndian<quint64>(t + 24);
        if (!offsetSize_ || offsetSize_ > 8 || !refSize_ || refSize_ > 8 || table >= quint64(n_) || count_ > quint64(n_) ||
            table + count_ * offsetSize_ > quint64(n_) - 32)
            return {};
        table_ = qint64(table);
        return object(top, 0);
    }

private:
    quint64 uint(qint64 at, int size) const {
        quint64 v = 0;
        for (int i = 0; i < size; ++i) v = v << 8 | p_[at + i];
        return v;
    }
    QVariant object(quint64 ref, int depth) {
        if (ref >= count_ || depth > 64) return {};
        const qint64 at = qint64(uint(table_ + qint64(ref * offsetSize_), offsetSize_));
        if (at < 8 || at >= n_) return {};
        const int marker = p_[at], kind = marker >> 4, info = marker & 15;
        qint64 body = at + 1;
        auto length = [&]() -> qint64 {
            if (info != 15) return info;
            if (body >= n_ || (p_[body] >> 4) != 1) return -1;
            const int bytes = 1 << (p_[body] & 15);
            if (body + 1 + bytes > n_) return -1;
            const qint64 len = qint64(uint(body + 1, bytes));
            body += 1 + bytes;
            return len;
        };
        switch (kind) {
        case 0: return info == 8 ? QVariant(false) : info == 9 ? QVariant(true) : QVariant();
        case 1: {
            const int bytes = 1 << info;
            if (body + bytes > n_ || bytes > 8) return {};
            const quint64 v = uint(body, bytes);
            return bytes == 8 ? QVariant(qint64(v)) : QVariant(qint64(v));
        }
        case 2: {
            const int bytes = 1 << info;
            if (body + bytes > n_) return {};
            if (bytes == 4) { quint32 b = quint32(uint(body, 4)); float f; std::memcpy(&f, &b, 4); return double(f); }
            if (bytes == 8) { quint64 b = uint(body, 8); double f; std::memcpy(&f, &b, 8); return f; }
            return {};
        }
        case 3: {
            if (body + 8 > n_) return {};
            quint64 b = uint(body, 8);
            double f;
            std::memcpy(&f, &b, 8);
            return f;
        }
        case 4: {
            const qint64 len = length();
            if (len < 0 || body + len > n_) return {};
            return d_.mid(body, len);
        }
        case 5: {
            const qint64 len = length();
            if (len < 0 || body + len > n_) return {};
            return QString::fromLatin1(d_.constData() + body, int(len));
        }
        case 6: {
            const qint64 len = length();
            if (len < 0 || body + 2 * len > n_) return {};
            QString s(int(len), Qt::Uninitialized);
            for (qint64 i = 0; i < len; ++i) s[int(i)] = QChar(ushort(uint(body + 2 * i, 2)));
            return s;
        }
        case 10: {
            const qint64 len = length();
            if (len < 0 || body + len * refSize_ > n_) return {};
            QVariantList list;
            for (qint64 i = 0; i < len; ++i) list << object(uint(body + i * refSize_, refSize_), depth + 1);
            return list;
        }
        case 13: {
            const qint64 len = length();
            if (len < 0 || body + 2 * len * refSize_ > n_) return {};
            QVariantMap map;
            for (qint64 i = 0; i < len; ++i) {
                const QString key = object(uint(body + i * refSize_, refSize_), depth + 1).toString();
                map.insert(key, object(uint(body + (len + i) * refSize_, refSize_), depth + 1));
            }
            return map;
        }
        }
        return {};
    }
    const QByteArray &d_;
    const uchar *p_;
    qint64 n_, table_ = 0;
    int offsetSize_ = 0, refSize_ = 0;
    quint64 count_ = 0;
};

}  // namespace

QString djayTitleId(const QString &title, const QString &artist, double duration) {
    const QString key = title.toLower() + '\t' + artist.toLower() + '\t' + QString::number(qint64(std::floor(std::max(0.0, duration))));
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex());
}

QStringList djayMetadataFolders() {
    QStringList out;
    const QString override = qEnvironmentVariable("DJAY_WAVE_METADATA");
    if (!override.isEmpty()) out << override;
#ifdef Q_OS_MACOS
    out << QDir::home().filePath(QStringLiteral("Library/Group Containers/VJXTL73S8G.com.algoriddim.userdata/Library/Application Support/Algoriddim/Metadata"));
#elif defined(Q_OS_WIN)
    out << QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath(QStringLiteral("Packages/59BEBC1A.djay_e3tqh12mt5rj6/LocalCache/Local/Algoriddim/djay/Metadata"));
#endif
    return out;
}

QString djayMetadataFile(const QString &titleId, const QStringList &folders) {
    const QString name = titleId + QStringLiteral(".djayMetadata");
    for (const QString &folder : folders) {
        const QDir root(folder);
        if (QFileInfo(root.filePath(name)).isFile()) return root.filePath(name);
        // One file per track, in about 256 subfolders whose naming isn't known: each looked in.
        for (const QString &sub : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString f = root.filePath(sub + '/' + name);
            if (QFileInfo(f).isFile()) return f;
        }
    }
    return {};
}

QVariant readBinaryPlist(const QByteArray &data) { return Plist(data).top(); }

QByteArray inflate(const QByteArray &zlib) {
    if (zlib.size() < 2) return {};
    // qUncompress wants the expected size first (big-endian); it grows past a guess that is too small.
    QByteArray framed(4, '\0');
    qToBigEndian(quint32(std::min<qint64>(qint64(zlib.size()) * 8, 64 << 20)), framed.data());
    return qUncompress(framed + zlib);
}

std::optional<DjayAnalysis> readDjayMetadata(const QByteArray &bytes, QString *error) {
    auto fail = [&](const QString &why) { if (error) *error = why; return std::nullopt; };
    if (bytes.startsWith("DJMD")) return fail(QStringLiteral("djay keeps its analysis encrypted on Windows: not read yet"));
    const QVariantMap root = readBinaryPlist(bytes).toMap();
    if (root.isEmpty()) return fail(QStringLiteral("djay's analysis file isn't a plist Wave can read"));
    const QVariantMap colours = root.value("waveColorsInfo").toMap(), beats = root.value("deepBeatTrackerInfo").toMap(),
                      info = root.value("info").toMap(), key = root.value("keyInfo").toMap();
    const QByteArray raw = inflate(colours.value("compressedNormalRateWaveSamplesColors").toByteArray());
    const double rate = colours.value("normalRateSampleRate").toDouble();
    if (raw.size() < 4 || !(rate > 10 && rate < 2000)) return fail(QStringLiteral("djay hasn't made a colour waveform for this track"));
    DjayAnalysis out;
    auto a = std::make_shared<Analysis>();
    const int n = int(raw.size() / 2);
    a->low.resize(size_t(n));
    a->mid.assign(size_t(n), 0.f);
    a->high.assign(size_t(n), 0.f);
    a->colours.resize(size_t(n));
    const auto *p = reinterpret_cast<const uchar *>(raw.constData());
    for (int i = 0; i < n; ++i) {
        const quint16 v = qFromLittleEndian<quint16>(p + 2 * i);  // RGB565: silence is an even dark grey (0x3186)
        const float r = ((v >> 11) & 31) / 31.f, g = ((v >> 5) & 63) / 63.f, b = (v & 31) / 31.f;
        const float m = std::max({r, g, b, 1e-6f});
        a->low[size_t(i)] = m;  // the brightness is the level: the column's height
        a->colours[size_t(i)] = qRgb(int(std::lround(255 * r / m)), int(std::lround(255 * g / m)), int(std::lround(255 * b / m)));
    }
    a->duration = n / rate;
    a->threeBand = false;
    // Every beat djay found (big-endian float seconds), counted in bars from its first downbeat.
    const QByteArray beatBytes = inflate(beats.value("compressedBeats").toByteArray());
    const int first = beats.value("firstDownBeatIndex").toInt();
    const double bpm = beats.value("bpm").toDouble();
    const auto *bp = reinterpret_cast<const uchar *>(beatBytes.constData());
    for (int i = 0; i + 4 <= beatBytes.size(); i += 4) {
        const quint32 bits = qFromBigEndian<quint32>(bp + i);
        float t;
        std::memcpy(&t, &bits, 4);
        if (!std::isfinite(t) || t < -1 || t > a->duration + 5) continue;
        const int index = i / 4;
        a->grid.push_back({double(t) * 1000.0, ((index - first) % 4 + 4) % 4 + 1, bpm});
    }
    a->originalBpm = bpm > 0 ? bpm : originalBpm(a->grid);
    out.analysis = a;
    out.key = key.contains("keyIndex") ? key.value("keyIndex").toInt() : -1;
    out.title = info.value("Name").toString();
    out.artist = info.value("Artist").toString();
    out.source = info.value("source").toInt();
    return out;
}

std::optional<DjayAnalysis> loadDjayMetadata(const QString &file, QString *error) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("djay's analysis can't be read: %1").arg(f.errorString());
        return std::nullopt;
    }
    return readDjayMetadata(f.readAll(), error);
}

}  // namespace wave
