#include "core/tsaf.h"

#include <QStringList>
#include <QtEndian>

#include <cstring>

namespace wave::tsaf {
namespace {

constexpr int kMaxDepth = 64;

class Reader {
public:
    explicit Reader(const QByteArray &b) : b_(b), raw_(reinterpret_cast<const uchar *>(b.constData())), n_(int(b.size())) {}
    bool failed = false;
    int pos = 20;

    bool more() const { return !failed && pos < n_; }
    int peek(int ahead = 0) const { return pos + ahead < n_ ? raw_[pos + ahead] : -1; }
    int next() {
        if (pos >= n_) { failed = true; return -1; }
        return raw_[pos++];
    }
    void align(int w) { if (pos % w) pos += w - pos % w; }
    bool need(int bytes) {
        if (pos + bytes > n_) { failed = true; return false; }
        return true;
    }

    QString cstring() {
        const int end = b_.indexOf('\0', pos);
        if (end < 0) { failed = true; return {}; }
        QString s = QString::fromUtf8(b_.constData() + pos, end - pos);
        pos = end + 1;
        strings_.push_back(s);
        return s;
    }
    QString ref() {
        const int i = next();
        if (i < 0 || i >= int(strings_.size())) { failed = true; return {}; }
        return strings_[size_t(i)];
    }
    bool atKey() const { return peek() == 0x08 || peek() == 0x05; }
    QString key() { return next() == 0x08 ? cstring() : ref(); }

    Value value(int t, int depth) {
        Value v;
        if (failed || depth > kMaxDepth) { failed = true; return v; }
        switch (t) {
        case 0x00: return v;
        case 0x08: v.type = Value::String; v.text = cstring(); return v;
        case 0x05: v.type = Value::String; v.text = ref(); return v;
        case 0x21: {  // a string wrapped in a type (a URL): its type byte, the string, a 0
            next();
            v.type = Value::String;
            v.text = cstring();
            if (peek() == 0) ++pos;
            return v;
        }
        case 0x0d: v.type = Value::Bool; v.integer = 0; return v;
        case 0x0e: v.type = Value::Bool; v.integer = 1; return v;
        case 0x2c: case 0x2d: case 0x2e: case 0x2f: v.type = Value::Int; v.integer = t - 0x2c; return v;  // 0-3 in the type itself
        case 0x0f: v.type = Value::Int; v.integer = next(); return v;
        case 0x0c:
            align(4);
            if (!need(4)) return v;
            v.type = Value::Int; v.integer = qFromLittleEndian<qint32>(raw_ + pos); pos += 4; return v;
        case 0x11: case 0x1a:
            align(4);
            if (!need(4)) return v;
            v.type = Value::Int; v.integer = qFromLittleEndian<quint32>(raw_ + pos); pos += 4; return v;
        case 0x12:
            align(8);
            if (!need(8)) return v;
            v.type = Value::Int; v.integer = qFromLittleEndian<qint64>(raw_ + pos); pos += 8; return v;
        case 0x13: {
            align(4);
            if (!need(4)) return v;
            const quint32 bits = qFromLittleEndian<quint32>(raw_ + pos);
            float f;
            std::memcpy(&f, &bits, 4);
            pos += 4;
            v.type = Value::Float; v.number = f; return v;
        }
        case 0x14: case 0x30: {
            align(8);
            if (!need(8)) return v;
            const quint64 bits = qFromLittleEndian<quint64>(raw_ + pos);
            std::memcpy(&v.number, &bits, 8);
            pos += 8;
            v.type = t == 0x30 ? Value::Date : Value::Float;
            return v;
        }
        case 0x15: {
            align(4);
            if (!need(4)) return v;
            const qint64 len = qFromLittleEndian<quint32>(raw_ + pos);
            pos += 4;
            if (len > n_ - pos) { failed = true; return v; }
            v.type = Value::Blob;
            v.blob = b_.mid(pos, len);
            pos += int(len);
            return v;
        }
        case 0x0a: case 0x0b: case 0x19: case 0x1b: {
            align(4);
            if (!need(4)) return v;
            const qint32 count = qFromLittleEndian<qint32>(raw_ + pos);
            pos += 4;
            if (count < 0 || count > n_) { failed = true; return v; }
            v.type = Value::Array;
            for (int i = 0; i < count && !failed; ++i) v.items.push_back(value(next(), depth + 1));
            return v;
        }
        case 0x2b: return object(depth + 1);
        default: failed = true; return v;
        }
    }

    Value object(int depth) {
        Value o;
        o.type = Value::Object;
        o.text = key();
        while (more()) {
            const int t = next();
            if (t == 0x00) return o;
            Value v = value(t, depth);
            if (failed) break;
            if (atKey()) {
                o.fields.emplace_back(key(), std::move(v));
            } else {
                if (peek() == 0 && peek(1) == 0) ++pos;  // a value with no key, then the object's end
                o.fields.emplace_back(QString(), std::move(v));
            }
        }
        return o;
    }

private:
    const QByteArray &b_;
    const uchar *raw_;
    int n_;
    std::vector<QString> strings_;
};

const Value &nullValue() {
    static const Value v;
    return v;
}

}  // namespace

const Value &Value::operator[](const QString &key) const {
    for (const auto &[k, v] : fields)
        if (k == key) return v;
    return nullValue();
}

double Value::toNumber(double fallback) const {
    switch (type) {
    case Bool: case Int: return double(integer);
    case Float: case Date: return number;
    case String: { bool ok = false; const double d = text.toDouble(&ok); return ok ? d : fallback; }
    default: return fallback;
    }
}

QString Value::toString() const {
    switch (type) {
    case String: return text;
    case Bool: case Int: return QString::number(integer);
    case Float: case Date: return QString::number(number);
    default: return {};
    }
}

const Value *Value::find(const QString &cls) const {
    if (type == Object && text == cls) return this;
    for (const auto &[k, v] : fields)
        if (const Value *f = v.find(cls)) return f;
    for (const Value &v : items)
        if (const Value *f = v.find(cls)) return f;
    return nullptr;
}

void Value::collect(const QString &cls, std::vector<const Value *> &out) const {
    if (type == Object && text == cls) out.push_back(this);
    for (const auto &[k, v] : fields) v.collect(cls, out);
    for (const Value &v : items) v.collect(cls, out);
}

QString Value::debug(int depth) const {
    switch (type) {
    case Null: return QStringLiteral("null");
    case Bool: return integer ? QStringLiteral("true") : QStringLiteral("false");
    case Int: return QString::number(integer);
    case Float: return QString::number(number, 'g', 10);
    case Date: return QStringLiteral("date(%1)").arg(number, 0, 'f', 3);
    case String: return '"' + text + '"';
    case Blob: return QStringLiteral("blob(%1)").arg(blob.size());
    case Array: {
        QStringList parts;
        for (const Value &v : items) parts << v.debug(depth + 1);
        return '[' + parts.join(", ") + ']';
    }
    case Object: {
        QStringList parts;
        for (const auto &[k, v] : fields) parts << (k.isEmpty() ? QStringLiteral("_") : k) + '=' + v.debug(depth + 1);
        return text + '{' + parts.join(", ") + '}';
    }
    }
    return {};
}

Value parse(const QByteArray &record, bool *complete) {
    if (complete) *complete = false;
    if (record.size() < 21 || !record.startsWith("TSAF")) return {};
    Reader r(record);
    Value v = r.value(r.next(), 0);
    if (complete) *complete = !r.failed;
    return v;
}

}  // namespace wave::tsaf
