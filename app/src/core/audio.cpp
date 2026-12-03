#include "core/audio.h"

#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>
#endif
#ifdef Q_OS_MACOS
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace wave::audio {
namespace {

constexpr int kBlock = 16384;

// One frame of ``channels`` interleaved samples in ``bits``-bit ``kind`` ('i' integer, 'f' float), mixed to mono.
float sample(const uchar *p, int bits, char kind, bool bigEndian) {
    switch (bits) {
    case 8: return kind == 'u' ? (int(p[0]) - 128) / 128.f : qint8(p[0]) / 128.f;
    case 16: return (bigEndian ? qFromBigEndian<qint16>(p) : qFromLittleEndian<qint16>(p)) / 32768.f;
    case 24: {
        const int v = bigEndian ? (int(qint8(p[0])) << 16) | (p[1] << 8) | p[2] : (int(qint8(p[2])) << 16) | (p[1] << 8) | p[0];
        return v / 8388608.f;
    }
    case 32:
        if (kind == 'f') {
            const quint32 bitsv = bigEndian ? qFromBigEndian<quint32>(p) : qFromLittleEndian<quint32>(p);
            float f;
            std::memcpy(&f, &bitsv, 4);
            return f;
        }
        return float((bigEndian ? qFromBigEndian<qint32>(p) : qFromLittleEndian<qint32>(p)) / 2147483648.0);
    case 64: {
        const quint64 bitsv = bigEndian ? qFromBigEndian<quint64>(p) : qFromLittleEndian<quint64>(p);
        double d;
        std::memcpy(&d, &bitsv, 8);
        return float(d);
    }
    }
    return 0;
}

// The sample rate of an AIFF's 80-bit extended float.
double extended(const uchar *p) {
    const int exponent = ((p[0] & 0x7F) << 8) | p[1];
    const quint64 mantissa = qFromBigEndian<quint64>(p + 2);
    if (!exponent && !mantissa) return 0;
    return std::ldexp(double(mantissa), exponent - 16383 - 63) * ((p[0] & 0x80) ? -1 : 1);
}

bool pump(QFile &f, qint64 offset, qint64 bytes, int channels, int bits, char kind, bool bigEndian,
          const std::function<bool(const float *, int)> &block) {
    const int frameBytes = channels * bits / 8;
    if (frameBytes <= 0 || !f.seek(offset)) return false;
    std::vector<float> mono;
    qint64 left = bytes - bytes % frameBytes;
    while (left > 0) {
        const QByteArray chunk = f.read(std::min<qint64>(left, qint64(kBlock) * frameBytes));
        if (chunk.isEmpty()) break;
        left -= chunk.size();
        const int frames = int(chunk.size() / frameBytes);
        mono.resize(size_t(frames));
        const auto *p = reinterpret_cast<const uchar *>(chunk.constData());
        for (int i = 0; i < frames; ++i) {
            float sum = 0;
            for (int c = 0; c < channels; ++c) sum += sample(p + (i * channels + c) * (bits / 8), bits, kind, bigEndian);
            mono[size_t(i)] = sum / float(channels);
        }
        if (!block(mono.data(), frames)) return true;
    }
    return true;
}

#ifdef Q_OS_WIN
template <typename T> void release(T *&p) { if (p) { p->Release(); p = nullptr; } }

bool decodeMediaFoundation(const QString &path, const std::function<void(const Format &)> &begin,
                           const std::function<bool(const float *, int)> &block, QString *error) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (SUCCEEDED(co)) CoUninitialize();
        if (error) *error = QStringLiteral("Media Foundation is not available");
        return false;
    }
    IMFSourceReader *reader = nullptr;
    IMFMediaType *want = nullptr, *got = nullptr;
    bool ok = false;
    auto fail = [&](const QString &why, HRESULT hr) {
        if (error) *error = QStringLiteral("%1 (0x%2)").arg(why).arg(quint32(hr), 8, 16, QChar('0'));
    };
    HRESULT hr = MFCreateSourceReaderFromURL(reinterpret_cast<LPCWSTR>(QFileInfo(path).absoluteFilePath().utf16()), nullptr, &reader);
    if (FAILED(hr)) { fail(QStringLiteral("Windows can't open this file"), hr); goto done; }
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    MFCreateMediaType(&want);
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want);
    if (FAILED(hr)) { fail(QStringLiteral("Windows can't decode this file"), hr); goto done; }
    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got);
    if (FAILED(hr)) { fail(QStringLiteral("No audio format"), hr); goto done; }
    {
        UINT32 rate = 0, channels = 0;
        got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        if (!rate || !channels) { fail(QStringLiteral("No audio format"), E_FAIL); goto done; }
        Format format;
        format.sampleRate = int(rate);
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var)) && var.vt == VT_UI8)
            format.duration = double(var.uhVal.QuadPart) / 1e7;
        PropVariantClear(&var);
        begin(format);
        std::vector<float> mono;
        for (;;) {
            DWORD flags = 0;
            IMFSample *s = nullptr;
            hr = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &s);
            if (FAILED(hr)) { if (s) s->Release(); fail(QStringLiteral("Decoding stopped"), hr); goto done; }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { if (s) s->Release(); break; }
            if (!s) continue;
            IMFMediaBuffer *buffer = nullptr;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&buffer))) {
                BYTE *data = nullptr;
                DWORD bytes = 0;
                if (SUCCEEDED(buffer->Lock(&data, nullptr, &bytes))) {
                    const int frames = int(bytes / (sizeof(float) * channels));
                    mono.resize(size_t(frames));
                    const auto *f = reinterpret_cast<const float *>(data);
                    for (int i = 0; i < frames; ++i) {
                        float sum = 0;
                        for (UINT32 c = 0; c < channels; ++c) sum += f[size_t(i) * channels + c];
                        mono[size_t(i)] = sum / float(channels);
                    }
                    buffer->Unlock();
                    const bool more = block(mono.data(), frames);
                    buffer->Release();
                    s->Release();
                    if (!more) break;
                    continue;
                }
                buffer->Release();
            }
            s->Release();
        }
        ok = true;
    }
done:
    release(got);
    release(want);
    release(reader);
    MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}
#endif

#ifdef Q_OS_MACOS
bool decodeCoreAudio(const QString &path, const std::function<void(const Format &)> &begin,
                     const std::function<bool(const float *, int)> &block, QString *error) {
    const QByteArray utf8 = QFileInfo(path).absoluteFilePath().toUtf8();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8 *>(utf8.constData()), utf8.size(), false);
    ExtAudioFileRef file = nullptr;
    OSStatus st = ExtAudioFileOpenURL(url, &file);
    CFRelease(url);
    if (st != noErr || !file) {
        if (error) *error = QStringLiteral("Core Audio can't open this file (%1)").arg(st);
        return false;
    }
    AudioStreamBasicDescription in{};
    UInt32 size = sizeof(in);
    ExtAudioFileGetProperty(file, kExtAudioFileProperty_FileDataFormat, &size, &in);
    SInt64 frames = 0;
    size = sizeof(frames);
    ExtAudioFileGetProperty(file, kExtAudioFileProperty_FileLengthFrames, &size, &frames);
    AudioStreamBasicDescription out{};
    out.mSampleRate = in.mSampleRate > 0 ? in.mSampleRate : 44100;
    out.mFormatID = kAudioFormatLinearPCM;
    out.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    out.mChannelsPerFrame = 1;  // Core Audio mixes down
    out.mBitsPerChannel = 32;
    out.mBytesPerFrame = out.mBytesPerPacket = 4;
    out.mFramesPerPacket = 1;
    st = ExtAudioFileSetProperty(file, kExtAudioFileProperty_ClientDataFormat, sizeof(out), &out);
    if (st != noErr) {
        ExtAudioFileDispose(file);
        if (error) *error = QStringLiteral("Core Audio can't decode this file (%1)").arg(st);
        return false;
    }
    Format format;
    format.sampleRate = int(out.mSampleRate);
    format.duration = frames > 0 ? double(frames) / in.mSampleRate : 0;
    begin(format);
    std::vector<float> buf(kBlock);
    for (;;) {
        AudioBufferList list;
        list.mNumberBuffers = 1;
        list.mBuffers[0].mNumberChannels = 1;
        list.mBuffers[0].mDataByteSize = UInt32(buf.size() * 4);
        list.mBuffers[0].mData = buf.data();
        UInt32 n = UInt32(buf.size());
        st = ExtAudioFileRead(file, &n, &list);
        if (st != noErr || n == 0) break;
        if (!block(buf.data(), int(n))) break;
    }
    ExtAudioFileDispose(file);
    return true;
}
#endif

}  // namespace

bool decodePcmFile(const QString &path, const std::function<void(const Format &)> &begin,
                   const std::function<bool(const float *, int)> &block, QString *error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return false;
    }
    const QByteArray head = f.read(12);
    auto bad = [&](const QString &why) { if (error) *error = why; return false; };
    if (head.size() < 12) return bad(QStringLiteral("Too short to be audio"));
    const bool wav = head.startsWith("RIFF") && head.mid(8, 4) == "WAVE";
    const bool aiff = head.startsWith("FORM") && (head.mid(8, 4) == "AIFF" || head.mid(8, 4) == "AIFC");
    if (!wav && !aiff) return bad(QStringLiteral("Not a WAV or AIFF file"));
    const bool aifc = aiff && head.mid(8, 4) == "AIFC";
    int channels = 0, bits = 0, rate = 0;
    char kind = 'i';
    bool bigEndian = aiff;
    qint64 dataAt = -1, dataBytes = 0;
    qint64 pos = 12;
    while (pos + 8 <= f.size()) {
        f.seek(pos);
        const QByteArray ch = f.read(8);
        if (ch.size() < 8) break;
        const auto *p = reinterpret_cast<const uchar *>(ch.constData());
        const QByteArray id = ch.left(4);
        const qint64 n = wav ? qFromLittleEndian<quint32>(p + 4) : qFromBigEndian<quint32>(p + 4);
        const qint64 body = pos + 8;
        if (wav && id == "fmt ") {
            const QByteArray fmt = f.read(std::min<qint64>(n, 40));
            if (fmt.size() < 16) return bad(QStringLiteral("Damaged WAV format"));
            const auto *q = reinterpret_cast<const uchar *>(fmt.constData());
            int tag = qFromLittleEndian<quint16>(q);
            channels = qFromLittleEndian<quint16>(q + 2);
            rate = int(qFromLittleEndian<quint32>(q + 4));
            bits = qFromLittleEndian<quint16>(q + 14);
            if (tag == 0xFFFE && fmt.size() >= 26) tag = qFromLittleEndian<quint16>(q + 24);  // WAVE_FORMAT_EXTENSIBLE
            if (tag == 3) kind = 'f';
            else if (tag != 1) return bad(QStringLiteral("Compressed WAV (format %1)").arg(tag));
            if (bits == 8) kind = 'u';
        } else if (wav && id == "data") {
            dataAt = body;
            dataBytes = std::min(n, f.size() - body);
        } else if (aiff && id == "COMM") {
            const QByteArray comm = f.read(std::min<qint64>(n, 64));
            if (comm.size() < 18) return bad(QStringLiteral("Damaged AIFF"));
            const auto *q = reinterpret_cast<const uchar *>(comm.constData());
            channels = qFromBigEndian<quint16>(q);
            bits = qFromBigEndian<quint16>(q + 6);
            rate = int(std::lround(extended(q + 8)));
            if (aifc && comm.size() >= 22) {
                const QByteArray c = comm.mid(18, 4);
                if (c == "sowt") bigEndian = false;
                else if (c == "fl32" || c == "FL32") { kind = 'f'; bits = 32; }
                else if (c == "fl64" || c == "FL64") { kind = 'f'; bits = 64; }
                else if (c != "NONE" && c != "twos") return bad(QStringLiteral("Compressed AIFF (%1)").arg(QString::fromLatin1(c)));
            }
        } else if (aiff && id == "SSND") {
            const QByteArray off = f.read(8);
            const qint64 skip = off.size() == 8 ? qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(off.constData())) : 0;
            dataAt = body + 8 + skip;
            dataBytes = std::min(n - 8 - skip, f.size() - dataAt);
        }
        pos = body + n + (n & 1);
    }
    if (channels <= 0 || rate <= 0 || !(bits == 8 || bits == 16 || bits == 24 || bits == 32 || bits == 64) || dataAt < 0)
        return bad(QStringLiteral("Unsupported audio layout"));
    Format format;
    format.sampleRate = rate;
    format.duration = double(dataBytes) / (channels * bits / 8) / rate;
    begin(format);
    return pump(f, dataAt, dataBytes, channels, bits, kind, bigEndian, block);
}

bool decode(const QString &path, const std::function<void(const Format &)> &begin,
            const std::function<bool(const float *, int)> &block, QString *error) {
    if (!QFileInfo(path).isFile()) {
        if (error) *error = QStringLiteral("The file isn't there: %1").arg(path);
        return false;
    }
    QString pcmError;
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "wav" || suffix == "wave" || suffix == "aif" || suffix == "aiff" || suffix == "aifc") {
        if (decodePcmFile(path, begin, block, &pcmError)) return true;
    }
#ifdef Q_OS_WIN
    return decodeMediaFoundation(path, begin, block, error);
#elif defined(Q_OS_MACOS)
    return decodeCoreAudio(path, begin, block, error);
#else
    if (error) *error = pcmError.isEmpty() ? QStringLiteral("Only WAV and AIFF are decoded on this system") : pcmError;
    return false;
#endif
}

}  // namespace wave::audio
