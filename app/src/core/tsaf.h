// Algoriddim's "TSAF" serialisation, as djay keeps every record of its library (MediaLibrary.db, a YapDatabase):
// a 20-byte header, then one value. Values are typed by a leading byte; an object is its class name and then
// (value, key) pairs up to a 0 byte; every string read is numbered, and 0x05 N stands for the N-th string again
// (class names, keys and values alike). Worked out from djay 6's own records (research/FINDINGS.md); anything
// unexpected ends the read with what was understood so far, never a crash.
#pragma once

#include <QByteArray>
#include <QString>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace wave::tsaf {

struct Value {
    enum Type { Null, Bool, Int, Float, Date, String, Blob, Array, Object } type = Null;
    qint64 integer = 0;
    double number = 0;           // Float, and Date (seconds since 1 January 2001)
    QString text;                // String; Object: its class name
    QByteArray blob;
    std::vector<Value> items;    // Array
    std::vector<std::pair<QString, Value>> fields;  // Object, in order; "" for a value without a key

    bool isNull() const { return type == Null; }
    // An object's field, or null.
    const Value &operator[](const QString &key) const;
    double toNumber(double fallback = 0) const;
    QString toString() const;    // String's text, a number written out, else ""
    // The first object at any depth (this one included) whose class is ``cls``, or nullptr.
    const Value *find(const QString &cls) const;
    void collect(const QString &cls, std::vector<const Value *> &out) const;  // every one, depth first
    QString debug(int depth = 0) const;
};

// The record's value; a Null value when it isn't TSAF. ``complete`` says whether it was read to its end.
Value parse(const QByteArray &record, bool *complete = nullptr);

}  // namespace wave::tsaf
