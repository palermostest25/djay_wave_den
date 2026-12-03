#include "core/osc.h"

#include <QtEndian>

#include <cmath>
#include <cstring>

namespace wave::osc {
namespace {

constexpr int kMaxDepth = 8;

int pad4(int n) { return (n + 3) & ~3; }

// A string at ``pos``: NUL-terminated, padded to four bytes. False if it runs off the end.
bool readString(const QByteArray &data, int &pos, QString *out) {
    const int end = data.indexOf('\0', pos);
    if (end < 0) return false;
    if (out) *out = QString::fromUtf8(data.constData() + pos, end - pos);
    pos = pad4(end + 1);
    return pos <= data.size();
}

bool readMessage(const QByteArray &data, Message &m) {
    int pos = 0;
    if (!readString(data, pos, &m.address) || !m.address.startsWith('/')) return false;
    if (pos >= data.size()) return true;  // no type tags: no arguments (old OSC)
    QString tags;
    if (!readString(data, pos, &tags) || !tags.startsWith(',')) return false;
    m.types = tags.mid(1);
    const auto *raw = reinterpret_cast<const uchar *>(data.constData());
    for (const QChar t : m.types) {
        switch (t.toLatin1()) {
        case 'f': {
            if (pos + 4 > data.size()) return false;
            const quint32 bits = qFromBigEndian<quint32>(raw + pos);
            float f;
            std::memcpy(&f, &bits, 4);
            m.args.emplace_back(double(f));
            pos += 4;
            break;
        }
        case 'i':
            if (pos + 4 > data.size()) return false;
            m.args.emplace_back(double(qFromBigEndian<qint32>(raw + pos)));
            pos += 4;
            break;
        case 'd': {
            if (pos + 8 > data.size()) return false;
            const quint64 bits = qFromBigEndian<quint64>(raw + pos);
            double d;
            std::memcpy(&d, &bits, 8);
            m.args.emplace_back(d);
            pos += 8;
            break;
        }
        case 'h': case 't':
            if (pos + 8 > data.size()) return false;
            m.args.emplace_back(double(qFromBigEndian<qint64>(raw + pos)));
            pos += 8;
            break;
        case 's': case 'S': {
            QString s;
            if (!readString(data, pos, &s)) return false;
            m.args.emplace_back(s);
            break;
        }
        case 'b': {
            if (pos + 4 > data.size()) return false;
            const qint32 n = qFromBigEndian<qint32>(raw + pos);
            pos += 4;
            if (n < 0 || pos + n > data.size()) return false;
            m.args.emplace_back(data.mid(pos, n));
            pos = pad4(pos + n);
            break;
        }
        case 'T': m.args.emplace_back(true); break;
        case 'F': m.args.emplace_back(false); break;
        case 'N': case 'I': m.args.emplace_back(QVariant()); break;
        default: return false;  // a type Wave can't size: the rest can't be read
        }
    }
    return true;
}

void parseInto(const QByteArray &data, std::vector<Message> &out, int depth) {
    if (depth > kMaxDepth || data.isEmpty()) return;
    if (data.startsWith(QByteArrayLiteral("#bundle\0"))) {
        int pos = 16;  // "#bundle\0" and the 8-byte time tag
        const auto *raw = reinterpret_cast<const uchar *>(data.constData());
        while (pos + 4 <= data.size()) {
            const qint32 n = qFromBigEndian<qint32>(raw + pos);
            pos += 4;
            if (n <= 0 || pos + n > data.size()) return;
            parseInto(data.mid(pos, n), out, depth + 1);
            pos += n;
        }
        return;
    }
    Message m;
    if (readMessage(data, m)) out.push_back(std::move(m));
}

void putString(QByteArray &out, const QString &s) {
    out += s.toUtf8();
    out += '\0';
    while (out.size() % 4) out += '\0';
}

// "/djay/turntable3/..." -> 2 and the rest ("playback/time"); -1 when it isn't a deck's.
int deckOf(const QString &address, const QString &prefix, QString *rest) {
    if (!address.startsWith(prefix)) return -1;
    const int digit = prefix.size();
    if (address.size() <= digit + 1 || !address[digit].isDigit() || address[digit + 1] != '/') return -1;
    const int n = address[digit].digitValue();
    if (n < 1 || n > 4) return -1;
    if (rest) *rest = address.mid(digit + 2);
    return n - 1;
}

}  // namespace

double Message::number(int i, double fallback) const {
    if (i < 0 || i >= int(args.size())) return fallback;
    const QVariant &v = args[size_t(i)];
    if (v.typeId() == QMetaType::Double) return v.toDouble();
    if (v.typeId() == QMetaType::Bool) return v.toBool() ? 1 : 0;
    if (v.typeId() == QMetaType::QString) {
        bool ok = false;
        const double d = v.toString().toDouble(&ok);
        return ok ? d : fallback;
    }
    return fallback;
}

QString Message::text(int i) const {
    if (i < 0 || i >= int(args.size())) return {};
    const QVariant &v = args[size_t(i)];
    if (v.typeId() == QMetaType::QString) return v.toString();
    if (v.typeId() == QMetaType::Double) return QString::number(v.toDouble());
    return {};
}

std::vector<Message> parse(const QByteArray &packet) {
    std::vector<Message> out;
    parseInto(packet, out, 0);
    return out;
}

QByteArray encode(const Message &m) {
    QByteArray out;
    putString(out, m.address);
    QString tags = QStringLiteral(",");
    for (const QVariant &v : m.args) tags += v.typeId() == QMetaType::QString ? 's' : 'f';
    putString(out, tags);
    for (const QVariant &v : m.args) {
        if (v.typeId() == QMetaType::QString) { putString(out, v.toString()); continue; }
        const float f = float(v.toDouble());
        quint32 bits;
        std::memcpy(&bits, &f, 4);
        char be[4];
        qToBigEndian(bits, be);
        out.append(be, 4);
    }
    return out;
}

QByteArray bundle(const std::vector<Message> &messages) {
    QByteArray out("#bundle\0", 8);
    out += QByteArray(7, '\0') + '\1';  // "immediately"
    for (const Message &m : messages) {
        const QByteArray one = encode(m);
        char be[4];
        qToBigEndian(qint32(one.size()), be);
        out.append(be, 4);
        out += one;
    }
    return out;
}

unsigned Decks::apply(const Message &m, double now, int *deckOut) {
    lastPacket = now;
    if (deckOut) *deckOut = -1;
    const QString &a = m.address;
    if (a == QLatin1String("/djay/mixer/crossfader")) {
        mixer_.crossfader = m.number();
        mixer_.seen = true;
        return Info;
    }
    QString rest;
    int idx = deckOf(a, QStringLiteral("/djay/turntable"), &rest);
    bool mixer = false;
    if (idx < 0) {
        idx = deckOf(a, QStringLiteral("/djay/mixer/turntable"), &rest);
        mixer = idx >= 0;
    }
    if (idx < 0) return None;
    if (deckOut) *deckOut = idx;
    Deck &d = decks_[size_t(idx)];
    auto setNumber = [&](double &field, unsigned change) -> unsigned {
        const double v = m.number(0, field);
        if (v == field) return None;
        field = v;
        return change;
    };
    if (mixer) {
        if (rest == QLatin1String("meter")) { d.meterDb = m.number(0, -300); return Level; }
        if (rest == QLatin1String("lineFader")) return setNumber(d.lineFader, Info);
        if (rest == QLatin1String("eq/low")) return setNumber(d.eqLow, Info);
        if (rest == QLatin1String("eq/mid")) return setNumber(d.eqMid, Info);
        if (rest == QLatin1String("eq/high")) return setNumber(d.eqHigh, Info);
        if (rest == QLatin1String("filter/position")) return setNumber(d.filter, Info);
        return None;
    }
    if (rest == QLatin1String("playback/time")) {
        d.time = m.number(0, d.time);
        d.timeAt = now;
        return Position;
    }
    if (rest == QLatin1String("playback/bar")) { d.bar = m.number(0, d.bar); return None; }
    if (rest == QLatin1String("playback/beat")) { d.beat = m.number(0, d.beat); return None; }
    if (rest == QLatin1String("playback/phase")) { d.phase = m.number(0, d.phase); return None; }
    if (rest == QLatin1String("playback/barPhase")) { d.barPhase = m.number(0, d.barPhase); return None; }
    if (rest == QLatin1String("playback/playing")) {
        const bool on = m.number() > .5;
        if (on == d.playing) return None;
        d.playing = on;
        return Transport;
    }
    if (rest == QLatin1String("playback/bpm")) return setNumber(d.bpm, Info);
    if (rest == QLatin1String("playback/key")) {
        const int k = int(std::lround(m.number(0, -1)));
        if (k == d.key) return None;
        d.key = k;
        return Info;
    }
    if (rest == QLatin1String("playback/segment/type")) {
        const QString s = m.text();
        if (s == d.segment) return None;
        d.segment = s;
        return Info;
    }
    if (rest == QLatin1String("playback/segment/upcomingType")) {
        const QString s = m.text();
        if (s == d.upcoming) return None;
        d.upcoming = s;
        return Info;
    }
    if (rest == QLatin1String("loop/inTime")) return setNumber(d.loopIn, Loop);
    if (rest == QLatin1String("loop/outTime")) return setNumber(d.loopOut, Loop);
    if (rest == QLatin1String("loop/active")) {
        const bool on = m.number() > .5;
        if (on == d.loopActive) return None;
        d.loopActive = on;
        return Loop;
    }
    if (rest == QLatin1String("loop/beats")) { d.loopBeats = m.text(); return Loop; }
    if (!rest.startsWith(QLatin1String("song/"))) return None;
    d.seenSong = true;
    const QString field = rest.mid(5);
    auto setText = [&](QString &value) -> unsigned {
        const QString s = m.text();
        if (s == value) return None;
        value = s;
        d.song = ++songs_;
        return Song;
    };
    if (field == QLatin1String("title")) return setText(d.title);
    if (field == QLatin1String("artist")) return setText(d.artist);
    if (field == QLatin1String("album")) { d.album = m.text(); return Info; }
    if (field == QLatin1String("genre")) { d.genre = m.text(); return Info; }
    if (field == QLatin1String("bpm")) return setNumber(d.songBpm, Info);
    if (field == QLatin1String("key")) {
        d.songKey = int(std::lround(m.number(0, -1)));
        return Info;
    }
    if (field == QLatin1String("duration")) {
        const double v = m.number(0, d.duration);
        if (v == d.duration) return None;
        d.duration = v;
        d.song = ++songs_;
        return Song;
    }
    if (field == QLatin1String("loaded")) {
        const bool on = m.number() > .5;
        if (on == d.loaded) return None;
        d.loaded = on;
        d.song = ++songs_;
        if (!on) {  // the deck emptied, or a new song is on its way: what was there no longer is
            d.title.clear(); d.artist.clear(); d.album.clear(); d.genre.clear();
            d.segment.clear(); d.upcoming.clear();
        }
        return Song;
    }
    return None;
}

QString keyName(int index, bool *ok) {
    static const char *names[24] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B",
                                    "Cm", "C#m", "Dm", "Ebm", "Em", "Fm", "F#m", "Gm", "G#m", "Am", "Bbm", "Bm"};
    const bool good = index >= 0 && index < 24;
    if (ok) *ok = good;
    return good ? QString::fromLatin1(names[index]) : QString();
}

}  // namespace wave::osc
