#include "ui/artwork.h"

#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#endif

namespace wave {
namespace {

constexpr int kSide = 192;            // pixels: enough for a deck's sleeve on a dense screen
constexpr int kKept = 500;
constexpr qint64 kLargest = 24 << 20;  // no tag worth reading is bigger

quint32 big(const char *p) { return qFromBigEndian<quint32>(p); }
quint32 syncsafe(const char *p) {
    return (quint32(p[0] & 0x7f) << 21) | (quint32(p[1] & 0x7f) << 14) | (quint32(p[2] & 0x7f) << 7) | quint32(p[3] & 0x7f);
}

// The picture inside a tag's frame: found by how a JPEG or PNG starts, past whatever names and types come first.
QImage picture(const QByteArray &frame) {
    const qsizetype jpeg = frame.indexOf(QByteArray("\xff\xd8\xff", 3)), png = frame.indexOf(QByteArray("\x89PNG", 4));
    const qsizetype at = jpeg >= 0 && (png < 0 || jpeg < png) ? jpeg : png;
    return at < 0 ? QImage() : QImage::fromData(frame.mid(at));
}

// An ID3v2 tag at the file's position: its first picture.
QImage id3(QFile &f) {
    const QByteArray head = f.read(10);
    if (head.size() < 10 || !head.startsWith("ID3")) return {};
    const int version = head[3];
    const QByteArray tag = f.read(qMin<qint64>(syncsafe(head.constData() + 6), kLargest));
    const int idSize = version == 2 ? 3 : 4, headerSize = version == 2 ? 6 : 10;
    qsizetype at = 0;
    if (version > 2 && (head[5] & 0x40) && tag.size() > 4)  // an extended header first
        at = version == 4 ? syncsafe(tag.constData()) : big(tag.constData()) + 4;
    while (at >= 0 && at + headerSize <= tag.size() && tag[at]) {
        const char *h = tag.constData() + at;
        const quint32 size = version == 2 ? (quint32(uchar(h[3])) << 16 | quint32(uchar(h[4])) << 8 | uchar(h[5]))
                             : version == 4 ? syncsafe(h + 4) : big(h + 4);
        if (!size || size > quint32(tag.size() - at - headerSize)) break;
        if (QByteArray(h, idSize) == (version == 2 ? "PIC" : "APIC")) return picture(tag.mid(at + headerSize, size));
        at += headerSize + qsizetype(size);
    }
    return {};
}

// AIFF and WAV carry their ID3 tag in a chunk of its own.
QImage chunked(QFile &f, bool little) {
    f.seek(12);
    for (int i = 0; i < 200; ++i) {
        const QByteArray h = f.read(8);
        if (h.size() < 8) break;
        const quint32 size = little ? qFromLittleEndian<quint32>(h.constData() + 4) : big(h.constData() + 4);
        if (h.left(4).toUpper() == "ID3 ") return id3(f);
        if (!f.seek(f.pos() + size + (size & 1))) break;
    }
    return {};
}

QImage flac(QFile &f) {
    f.seek(4);
    for (int i = 0; i < 100; ++i) {
        const QByteArray h = f.read(4);
        if (h.size() < 4) break;
        const quint32 size = big(h.constData()) & 0xffffff;
        if ((h[0] & 0x7f) == 6) return picture(f.read(qMin<qint64>(size, kLargest)));
        if ((h[0] & 0x80) || !f.seek(f.pos() + size)) break;
    }
    return {};
}

QImage tagged(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray head = f.peek(12);
    if (head.startsWith("ID3")) return id3(f);
    if (head.startsWith("FORM")) return chunked(f, false);
    if (head.startsWith("RIFF")) return chunked(f, true);
    if (head.startsWith("fLaC")) return flac(f);
    return {};
}

// What Explorer would show for the file: M4A and the other kinds Windows reads itself.
QImage shell(const QString &path) {
    QImage image;
#ifdef Q_OS_WIN
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellItemImageFactory *factory = nullptr;
    const std::wstring name = QString(path).replace('/', '\\').toStdWString();
    if (SUCCEEDED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_PPV_ARGS(&factory)))) {
        HBITMAP bitmap = nullptr;
        if (SUCCEEDED(factory->GetImage(SIZE{kSide, kSide}, SIIGBF_THUMBNAILONLY, &bitmap))) {
            image = QImage::fromHBITMAP(bitmap);
            DeleteObject(bitmap);
        }
        factory->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
#else
    Q_UNUSED(path);
#endif
    return image;
}

}  // namespace

Artwork::Artwork() { pool_.setMaxThreadCount(2); }

Artwork &Artwork::instance() {
    static Artwork *one = new Artwork;   // lives as long as the program: its threads may outlast the windows
    return *one;
}

QImage Artwork::read(const QString &path) {
    QImage image = tagged(path);
    if (image.isNull()) image = shell(path);
    return image.isNull() || image.width() <= kSide ? image : image.scaled(kSide, kSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

QImage Artwork::get(const QString &path) {
    if (path.isEmpty()) return {};
    const auto it = images_.constFind(path);
    if (it != images_.constEnd()) return *it;
    images_.insert(path, QImage());   // asked for: not asked again
    order_ << path;
    while (order_.size() > kKept) images_.remove(order_.takeFirst());
    pool_.start([this, path] {
        const QImage image = read(path);
        if (image.isNull()) return;
        QMetaObject::invokeMethod(this, [this, path, image] {
            if (!images_.contains(path)) return;
            images_.insert(path, image);
            emit ready();
        }, Qt::QueuedConnection);
    });
    return {};
}

}  // namespace wave
