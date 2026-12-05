#include "host/bridge.h"

#include "host/djay.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

Q_LOGGING_CATEGORY(lcBridge, "wave.bridge")

namespace wave::host {

bool Bridge::supported() {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

Bridge::Bridge(QObject *parent) : QObject(parent) {
    timer_.setInterval(1500);
    connect(&timer_, &QTimer::timeout, this, &Bridge::tick);
}

Bridge::~Bridge() {
    stop_ = true;
#ifdef Q_OS_WIN
    if (commandPipe_) CloseHandle(static_cast<HANDLE>(commandPipe_));
#endif
    if (reader_) {
        reader_->wait(1500);
        if (reader_->isRunning()) reader_->terminate();
    }
}

void Bridge::start() {
    if (!supported()) return;
    tick();
    timer_.start();
}

void Bridge::setConnected(bool on, const QString &problem) {
    problem_ = problem;
    if (on == connected_) return;
    connected_ = on;
    emit connectionChanged(on);
}

#ifdef Q_OS_WIN
namespace {

constexpr const char *kStatePipe = "\\\\.\\pipe\\djay_wave_state";
constexpr const char *kCommandPipe = "\\\\.\\pipe\\djay_wave_cmd";

bool pipeExists() { return WaitNamedPipeA(kStatePipe, 1) || GetLastError() == ERROR_SEM_TIMEOUT; }

// The bridge DLL travels inside Wave's exe; djay (a Store app) can only load it from a folder app packages may read.
QString extractBridge(QString *why) {
    QFile resource(QStringLiteral(":/bridge/djay_bridge.dll"));
    if (!resource.open(QIODevice::ReadOnly)) {
        *why = QStringLiteral("This build of Wave doesn't carry the djay bridge");
        return {};
    }
    const QByteArray data = resource.readAll();
    const QString base = qEnvironmentVariable("ProgramData", QStringLiteral("C:\\ProgramData")) + QStringLiteral("\\DjayWave");
    QDir().mkpath(base);
    const QString file = base + QStringLiteral("\\djay_bridge_%1.dll").arg(QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex().left(10)));
    QFile existing(file);
    if (!existing.exists() || existing.size() != data.size()) {
        QFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size()) {
            *why = QStringLiteral("Can't write %1").arg(QDir::toNativeSeparators(file));
            return {};
        }
        out.close();
    }
    // all application packages may read and run it
    QProcess::execute(QStringLiteral("icacls"), {QDir::toNativeSeparators(base), QStringLiteral("/grant"), QStringLiteral("*S-1-15-2-1:(OI)(CI)(RX)"),
                                                 QStringLiteral("/grant"), QStringLiteral("*S-1-15-2-2:(OI)(CI)(RX)"), QStringLiteral("/T"), QStringLiteral("/Q")});
    return QDir::toNativeSeparators(file);
}

}  // namespace
#endif

QString Bridge::inject(unsigned pid) {
#ifdef Q_OS_WIN
    QString why;
    const QString dll = extractBridge(&why);
    if (dll.isEmpty()) return why;
    HANDLE p = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!p) return QStringLiteral("Windows won't let Wave into djay (error %1)").arg(GetLastError());
    const std::wstring path = dll.toStdWString();
    const SIZE_T bytes = (path.size() + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(p, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    QString error;
    if (!remote || !WriteProcessMemory(p, remote, path.c_str(), bytes, nullptr)) {
        error = QStringLiteral("Couldn't reach djay's memory (error %1)").arg(GetLastError());
    } else {
        auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE t = CreateRemoteThread(p, nullptr, 0, load, remote, 0, nullptr);
        if (!t) {
            error = QStringLiteral("Couldn't start the bridge in djay (error %1)").arg(GetLastError());
        } else {
            WaitForSingleObject(t, 15000);
            DWORD code = 0;
            GetExitCodeThread(t, &code);
            if (!code) error = QStringLiteral("djay refused to load the bridge");
            CloseHandle(t);
        }
    }
    CloseHandle(p);
    qCInfo(lcBridge) << "Injected" << dll << "into djay" << pid << (error.isEmpty() ? QStringLiteral("ok") : error);
    return error;
#else
    Q_UNUSED(pid);
    return QStringLiteral("Windows only");
#endif
}

void Bridge::tick() {
#ifdef Q_OS_WIN
    if (connected_) return;
    if (reader_ && reader_->isRunning()) return;   // still connecting
    const unsigned pid = djayPid();
    if (!pid) {
        injectedPid_ = 0;
        setConnected(false, QStringLiteral("djay isn't running"));
        return;
    }
    if (!pipeExists()) {
        if (injectedPid_ == pid && GetTickCount64() / 1000.0 - injectedAt_ < 60) {
            setConnected(false, QStringLiteral("Waiting for djay's decks to start"));
            return;
        }
        const QString error = inject(pid);
        injectedPid_ = pid;
        injectedAt_ = GetTickCount64() / 1000.0;
        if (!error.isEmpty()) {
            setConnected(false, error);
            return;
        }
        setConnected(false, QStringLiteral("Waiting for djay's decks to start"));
        return;
    }
    delete reader_;
    reader_ = QThread::create([this] { readLoop(); });
    reader_->start();
#endif
}

void Bridge::readLoop() {
#ifdef Q_OS_WIN
    HANDLE pipe = CreateFileA(kStatePipe, GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return;
    HANDLE cmd = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 20 && cmd == INVALID_HANDLE_VALUE && !stop_; ++i) {
        cmd = CreateFileA(kCommandPipe, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (cmd == INVALID_HANDLE_VALUE) Sleep(250);
    }
    commandPipe_ = cmd == INVALID_HANDLE_VALUE ? nullptr : cmd;
    keyFormat_ = -1;
    controlsSaid_ = false;
    sources_ = false;
    QMetaObject::invokeMethod(this, [this] { setConnected(true, {}); }, Qt::QueuedConnection);
    QByteArray buffer;
    char chunk[16384];
    DWORD got = 0;
    while (!stop_ && ReadFile(pipe, chunk, sizeof chunk, &got, nullptr) && got) {
        buffer.append(chunk, int(got));
        int nl;
        QJsonArray lastDecks;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QJsonObject o = QJsonDocument::fromJson(buffer.left(nl)).object();
            buffer.remove(0, nl + 1);
            if (o.contains(QStringLiteral("ctl"))) {   // the controller: at once, ahead of the decks
                const QJsonArray events = o.value(QStringLiteral("ctl")).toArray();
                QMetaObject::invokeMethod(this, [this, events] { emit controls(events); }, Qt::QueuedConnection);
                continue;
            }
            if (o.value(QStringLiteral("sources")).toInt() == 1) sources_ = true;
            if (!controlsSaid_ && o.value(QStringLiteral("controls")).toInt() == 1) {
                controlsSaid_ = true;
                QMetaObject::invokeMethod(this, [this] { emit controlsReady(); }, Qt::QueuedConnection);
            }
            if (const int format = o.value(QStringLiteral("keyFormat")).toInt(-1); format >= 0 && format != keyFormat_) {
                keyFormat_ = format;
                QMetaObject::invokeMethod(this, [this, format] { emit keyFormat(format); }, Qt::QueuedConnection);
            }
            if (o.contains(QStringLiteral("decks"))) {
                lastDecks = o.value(QStringLiteral("decks")).toArray();
                continue;
            }
            // one per song, whenever djay has finished it: never skipped, and after the decks that say which song
            if (!lastDecks.isEmpty()) {
                QMetaObject::invokeMethod(this, [this, lastDecks] { emit this->state(lastDecks); }, Qt::QueuedConnection);
                lastDecks = {};
            }
            if (o.contains(QStringLiteral("analysis"))) {
                const QJsonObject a = o.value(QStringLiteral("analysis")).toObject();
                QMetaObject::invokeMethod(this, [this, a] { emit analysis(a); }, Qt::QueuedConnection);
            } else if (o.contains(QStringLiteral("wave"))) {
                const QJsonObject w = o.value(QStringLiteral("wave")).toObject();
                QMetaObject::invokeMethod(this, [this, w] { emit wave(w); }, Qt::QueuedConnection);
            }
        }
        if (!lastDecks.isEmpty()) QMetaObject::invokeMethod(this, [this, lastDecks] { emit this->state(lastDecks); }, Qt::QueuedConnection);
    }
    CloseHandle(pipe);
    if (commandPipe_) { CloseHandle(static_cast<HANDLE>(commandPipe_)); commandPipe_ = nullptr; }
    if (!stop_) QMetaObject::invokeMethod(this, [this] { setConnected(false, QStringLiteral("The djay bridge went quiet")); }, Qt::QueuedConnection);
#endif
}

void Bridge::send(const QString &command) {
#ifdef Q_OS_WIN
    if (!commandPipe_) return;
    const QByteArray line = command.toUtf8() + '\n';
    DWORD written = 0;
    WriteFile(static_cast<HANDLE>(commandPipe_), line.constData(), DWORD(line.size()), &written, nullptr);
    qCDebug(lcBridge) << "->" << command;
#else
    Q_UNUSED(command);
#endif
}

}  // namespace wave::host
