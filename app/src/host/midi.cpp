#include "host/midi.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QRegularExpression>

#include <chrono>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#include <mmsystem.h>
#endif
#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#endif

Q_LOGGING_CATEGORY(lcMidi, "wave.midi")

namespace wave::midi {
namespace {

QStringList csvRow(const QString &line) {
    QStringList out;
    QString field;
    bool quoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') { field += '"'; ++i; }
            else if (c == '"') quoted = false;
            else field += c;
        } else if (c == '"') quoted = true;
        else if (c == ',') { out << field; field.clear(); }
        else field += c;
    }
    out << field;
    return out;
}

QString deviceKey(QString text) {
    text = text.toCaseFolded();
    text.remove(QRegularExpression("pioneer( dj)?|midi|\\(\\d+\\)"));
    return text.remove(QRegularExpression("[^a-z0-9]"));
}

}  // namespace

bool shared() {
    if (qEnvironmentVariableIsSet("WAVE_MIDI_SHARED")) return true;
#ifdef Q_OS_MACOS
    return true;
#elif defined(Q_OS_WIN)
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\MidiSrv", 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
#else
    return false;
#endif
}

std::optional<Action> browseAction(const QString &function, int status, const QString &control) {
    // By the function Rekordbox gives a control (the map's first column) and the control itself (its second):
    // DDJ-FLX10's are Browse, ForwardAndLoad (Browse+Press), Back, SwitchActiveWindow (BrowseView) and
    // SamplerVolume. Other controllers name them a little differently, so names are also matched loosely.
    auto squash = [](const QString &text) { QString k = text.toCaseFolded(); return k.remove(QRegularExpression("[^a-z0-9+]")); };
    const QString key = squash(function), button = squash(control);
    const bool note = (status & 0xF0) == 0x90, cc = (status & 0xF0) == 0xB0;
    if (key == QLatin1String("zoom") && cc) return Action{Kind::Zoom};  // SHIFT + BROWSE: the waveforms' zoom
    // Shifted or long-press layers do something else (tag a track, related tracks, area...).
    if (button.contains(QLatin1String("+shift")) || button.contains(QLatin1String("+longpress")) || key.contains("shift") ||
        key.contains("zoom") || key.contains("preview"))
        return std::nullopt;
    if (cc && key.contains("sampler") && (key.contains("vol") || key.contains("level") || key.contains("gain")))
        return Action{Kind::SamplerZoom};
    const bool browser = key.contains("brows") || key.contains("rotary") || key.contains("selector");
    if (browser && cc) return Action{Kind::Browse};
    if (note && (key == QLatin1String("forwardandload") || button == QLatin1String("browse+press"))) return Action{Kind::Press};
    static const QStringList presses = {"press", "push", "click", "focus", "enter", "select"};
    bool pressed = false;
    for (const QString &w : presses) pressed = pressed || key.contains(w);
    if ((browser && note && pressed) || ((key == "browse" || key == "browser") && note)) return Action{Kind::Press};
    static const QStringList backs = {"back", "browseback", "browserback", "browsebackward", "backbutton"};
    if (note && (backs.contains(key) || button == QLatin1String("back"))) return Action{Kind::Back};
    if (note && (key == QLatin1String("switchactivewindow") || button == QLatin1String("browseview") || key.contains("view")))
        return Action{Kind::View};  // BROWSE VIEW on the FLX10; VIEW, BrowserView... elsewhere
    const auto load = QRegularExpression("^load(?:track|deck|todeck)?(\\d?)$").match(key);
    if (note && load.hasMatch()) return Action{Kind::Load, load.captured(1).isEmpty() ? -1 : load.captured(1).toInt() - 1};
    return std::nullopt;
}

std::pair<QString, Table> loadMap(const QString &text, const QString &fileName) {
    QString name = fileName.section('.', 0, 0);
    Table table;
    const QRegularExpression midi("^[89Bb][0-9A-Fa-f]{3}$");
    for (QString line : text.split('\n')) {
        line.remove('\r');
        if (line.startsWith(QChar(0xFEFF))) line.remove(0, 1);
        const QStringList row = csvRow(line);
        if (row.size() > 2 && row[0] == QLatin1String("@file")) name = row[2];
        if (row.size() < 8 || row[0].startsWith('#')) continue;
        if (midi.match(row[3].trimmed()).hasMatch()) {
            // One message, with each deck's MIDI channel offset in its deck column.
            const int status = row[3].left(2).toInt(nullptr, 16), data1 = row[3].mid(2, 2).toInt(nullptr, 16);
            const auto action = browseAction(row[0], status, row[1]);
            if (!action) continue;
            bool any = false;
            for (int deck = 0; deck < 4; ++deck) {
                bool numeric = false;
                const int offset = row[4 + deck].trimmed().toInt(&numeric);
                if (!numeric || offset >= 16) continue;
                any = true;
                Action a = *action;
                if (a.kind == Kind::Load || a.kind == Kind::Press)
                    a.deck = deck;
                table.try_emplace({status + offset, data1}, a);
            }
            if (!any) table.try_emplace({status, data1}, *action);  // a control for all decks; LoadDeck3 names its deck
            continue;
        }
        // Each deck's own whole message in its deck column (the FLX10's ForwardAndLoad: 9646, 9647, 9648, 9649).
        for (int deck = 0; deck < 4; ++deck) {
            const QString code = row[4 + deck].trimmed();
            if (!midi.match(code).hasMatch()) continue;
            const int status = code.left(2).toInt(nullptr, 16), data1 = code.mid(2, 2).toInt(nullptr, 16);
            auto action = browseAction(row[0], status, row[1]);
            if (!action) break;
            action->deck = deck;
            table.try_emplace({status, data1}, *action);
        }
    }
    return {name, table};
}

std::optional<std::pair<QString, Table>> findMap(const QString &device, const std::vector<std::pair<QString, Table>> &maps) {
    // The map whose controller name is the longest match inside the device name.
    const QString wanted = deviceKey(device);
    std::optional<std::pair<QString, Table>> best;
    int bestLength = 0;
    for (const auto &[name, table] : maps) {
        const QString key = deviceKey(name);
        if (!key.isEmpty() && wanted.contains(key) && key.size() > bestLength) { best = {name, table}; bestLength = int(key.size()); }
    }
    return best;
}

std::vector<std::array<int, 3>> messages(const QByteArray &data) {
    std::vector<std::array<int, 3>> out;
    int status = 0;
    std::vector<int> pending;
    bool sysex = false;
    for (const char raw : data) {
        const int byte = uchar(raw);
        if (byte >= 0xF8) continue;
        if (byte >= 0x80) {
            sysex = byte == 0xF0;
            status = byte < 0xF0 ? byte : 0;
            pending.clear();
            continue;
        }
        if (sysex || !status) continue;
        pending.push_back(byte);
        if (int(pending.size()) == (status >= 0xC0 && status < 0xE0 ? 1 : 2)) {
            out.push_back({status, pending.front(), pending.back()});
            pending.clear();  // running status keeps ``status``
        }
    }
    return out;
}

QStringList mappingFolders() {
    // Rekordbox's controller maps, where Rekordbox is installed too: they name each controller's browse knob, BACK and LOAD.
    QStringList folders;
    auto add = [&](const QString &folder) { if (QFileInfo(folder).isDir() && !folders.contains(folder)) folders << folder; };
#ifdef Q_OS_MACOS
    add(QDir::home().filePath("Library/Pioneer/rekordbox/MidiMappings"));
    for (const QString &app : QDir("/Applications").entryList({"rekordbox*"}, QDir::Dirs, QDir::Name | QDir::Reversed))
        add("/Applications/" + app + "/rekordbox.app/Contents/Resources/MidiMappings");
#else
    add(QDir(qEnvironmentVariable("APPDATA")).filePath("Pioneer/rekordbox/MidiMappings"));
    const QString pioneer = qEnvironmentVariable("ProgramFiles") + QStringLiteral("/Pioneer");
    for (const QString &app : QDir(pioneer).entryList({"rekordbox*"}, QDir::Dirs, QDir::Name | QDir::Reversed)) {
        const QString base = pioneer + '/' + app;
        add(base + "/MidiMappings");
        for (const QString &sub : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) add(base + "/" + sub + "/MidiMappings");
    }
#endif
    return folders;
}

QString kindName(Kind k) {
    switch (k) {
    case Kind::Browse: return QStringLiteral("browse");
    case Kind::Press: return QStringLiteral("press");
    case Kind::Back: return QStringLiteral("back");
    case Kind::View: return QStringLiteral("view");
    case Kind::Load: return QStringLiteral("load");
    case Kind::Zoom: return QStringLiteral("zoom");
    case Kind::SamplerZoom: return QStringLiteral("samplerzoom");
    }
    return {};
}

std::optional<Kind> kindNamed(const QString &name) {
    for (Kind k : {Kind::Browse, Kind::Press, Kind::Back, Kind::View, Kind::Load, Kind::Zoom, Kind::SamplerZoom})
        if (kindName(k) == name) return k;
    return std::nullopt;
}

Table learnedTable(const QJsonArray &learned) {
    Table t;
    for (const QJsonValue &v : learned) {
        const QJsonObject o = v.toObject();
        const auto kind = kindNamed(o.value("kind").toString());
        if (!kind) continue;
        t[{o.value("status").toInt(), o.value("data1").toInt()}] = Action{*kind, o.value("deck").toInt(-1)};
    }
    return t;
}

QJsonObject learnedEntry(Kind kind, int status, int data1, int deck) {
    // A knob is learned by any message it sends; a button by its press. Both are kept as they came, channel included.
    return QJsonObject{{"kind", kindName(kind)}, {"status", status}, {"data1", data1}, {"deck", deck}};
}

Listener::Listener(QObject *parent) : QObject(parent) { qRegisterMetaType<wave::midi::Kind>(); }
Listener::~Listener() { stop(); }

void Listener::start() {
    if (thread_) return;
    stop_ = false;
    thread_ = QThread::create([this] { run(); });
    thread_->setObjectName("controller-midi");
    thread_->start();
}

void Listener::stop() {
    if (!thread_) return;
    stop_ = true;
    thread_->wait(3000);
    delete thread_;
    thread_ = nullptr;
}

void Listener::setLearned(const QJsonArray &learned) {
    std::lock_guard l(lock_);
    learned_ = learnedTable(learned);
    claimed_.clear();
}

bool Listener::wantsEveryMessage() const {
    if (learning_) return true;
    std::lock_guard l(lock_);
    for (const auto &[key, action] : learned_)
        if ((key.first & 0xF0) == 0xB0 && key.first != 0xB6) return true;
    return false;
}

void Listener::fromDjay(const QJsonArray &events) {
    for (const QJsonValue &v : events) {
        const QJsonObject o = v.toObject();
        if (o.contains(QStringLiteral("m"))) {
            Table table;
            // Pioneer's DDJ layout: the browse knob's push (djay uses it for something else, or nothing), BACK, and the
            // sampler volume knob. XDJs and mixers have pads and other things on these.
            if (o.value(QStringLiteral("dev")).toString().contains(QLatin1String("DDJ"), Qt::CaseInsensitive))
                table = {{{0x96, 0x41}, {Kind::Press}}, {{0x96, 0x65}, {Kind::Back}}, {{0xB6, 0x03}, {Kind::SamplerZoom}}};
            {
                std::lock_guard l(lock_);
                for (const auto &[key, action] : learned_) table[key] = action;
            }
            for (const auto &[status, data1, value] : messages(QByteArray::fromHex(o.value(QStringLiteral("m")).toString().toLatin1()))) {
                if (learning_) {
                    if (value || (status & 0xF0) == 0xB0) emit heard(status, data1, value);
                    continue;
                }
                if (table.count({status, data1})) claimed_.insert({status, data1});
                receiveMessage(table, status, data1, value);
            }
            continue;
        }
        if (learning_ || claimed_.count({o.value(QStringLiteral("s")).toInt(), o.value(QStringLiteral("d")).toInt()})) continue;
        const QString name = o.value(QStringLiteral("a")).toString();
        const double value = o.value(QStringLiteral("v")).toDouble();
        if (value == 0) continue;   // a button let go
        if (name == QLatin1String("libraryRotary") || name == QLatin1String("sectionRotary")) {
            // djay counts up the list as positive; Wave's steps are positive down it (the knob turned clockwise).
            int steps = -qRound(value);
            if (!steps) steps = value > 0 ? -1 : 1;
            emit controller(name.startsWith('l') ? Kind::Browse : Kind::Zoom, steps, -1);
        } else if (name == QLatin1String("libraryUp") || name == QLatin1String("libraryDown")) {
            emit controller(Kind::Browse, name.endsWith(QLatin1String("Up")) ? -1 : 1, -1);
        } else if (name == QLatin1String("libraryBack")) {
            emit controller(Kind::Back, 0, -1);
        } else if (name == QLatin1String("librarySelect") || name == QLatin1String("toggleLibrarySource")) {
            emit controller(Kind::Press, 0, -1);   // most maps put toggleLibrarySource on the knob's push
        } else if (name == QLatin1String("toggleLibraryVisible")) {
            emit controller(Kind::View, 0, -1);
        } else if (name == QLatin1String("loadSelection")) {
            emit controller(Kind::Load, 0, -1);
        } else if (name.startsWith(QLatin1String("load")) && name.size() > 4) {
            if (const int deck = name[4].digitValue(); deck >= 1 && deck <= 4) emit controller(Kind::Load, 0, deck - 1);
        }
    }
}

QStringList Listener::controllers() const {
    std::lock_guard l(lock_);
    QStringList names;
    for (const auto &[port, device] : devices_) if (!names.contains(device.first)) names << device.first;
    names.sort();
    return names;
}

QStringList Listener::inputs() const {
    std::lock_guard l(lock_);
    return inputs_;
}

std::set<Kind> Listener::controls() const {
    std::lock_guard l(lock_);
    std::set<Kind> kinds;
    for (const auto &[port, device] : devices_) for (const auto &[key, action] : device.second) kinds.insert(action.kind);
    for (const auto &[key, action] : learned_) kinds.insert(action.kind);
    return kinds;
}

QString Listener::status() const {
    if (viaDjay_) return QStringLiteral("Wave reads the controller through djay: nothing to set up.");
    std::lock_guard l(lock_);
    return status_;
}

void Listener::loadMaps() {
    std::vector<std::pair<QString, Table>> maps;
    QStringList seen;
    for (const QString &folder : mappingFolders())
        for (const QString &file : QDir(folder).entryList({"*.midi.csv"}, QDir::Files, QDir::Name)) {
            QFile f(QDir(folder).filePath(file));
            if (!f.open(QIODevice::ReadOnly)) continue;
            auto map = loadMap(QString::fromUtf8(f.readAll()), file);
            if (!map.second.empty() && !seen.contains(map.first)) { seen << map.first; maps.push_back(std::move(map)); }
        }
    maps_ = std::move(maps);
    mapsLoaded_ = true;
}

bool Listener::attach(quintptr port, const QString &name) {
    const auto found = findMap(name, maps_);
    if (!found) return false;
    std::lock_guard l(lock_);
    devices_[port] = *found;
    qCInfo(lcMidi) << "Controller" << found->first << "on" << name << "with Rekordbox's map";
    return true;
}

void Listener::addDevice(quintptr port, const QString &name, const Table &table) {
    std::lock_guard l(lock_);
    devices_[port] = {name, table};
}

bool Listener::listenVirtual(const QString &mapFile) {
    QFile f(mapFile);
    if (!f.open(QIODevice::ReadOnly)) {
        qCWarning(lcMidi) << "Virtual controller: can't read" << mapFile;
        return false;
    }
    {
        std::lock_guard l(lock_);
        virtual_ = loadMap(QString::fromUtf8(f.readAll()), QFileInfo(mapFile).fileName()).second;
    }
    auto *server = new QLocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(QStringLiteral("djay_wave_virtual_midi"));
    if (!server->listen(QStringLiteral("djay_wave_virtual_midi"))) return false;
    connect(server, &QLocalServer::newConnection, this, [this, server] {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] { receive(kVirtualPort, socket->readAll()); });
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        }
    });
    qCInfo(lcMidi) << "Virtual controller listening, with" << virtual_.size() << "controls from" << mapFile;
    return true;
}

void Listener::receive(quintptr port, const QByteArray &data) {
    Table table;
    {
        std::lock_guard l(lock_);
        const auto it = devices_.find(port);
        if (it != devices_.end()) table = it->second.second;
        if (port == kVirtualPort) table = virtual_;
        for (const auto &[key, action] : learned_) table[key] = action;  // learned over the map
    }
    for (const auto &[status, data1, value] : messages(data)) {
        if (learning_ && (value || (status & 0xF0) == 0xB0)) emit heard(status, data1, value);
        if (learning_) continue;  // while learning, nothing acts
        receiveMessage(table, status, data1, value);
    }
}

void Listener::receiveMessage(const Table &table, int status, int data1, int value) {
    const auto it = table.find({status, data1});
    if (it == table.end()) return;
    const Action &a = it->second;
    if (a.kind == Kind::Browse || a.kind == Kind::Zoom) {
        const int steps = value < 64 ? value : value - 128;  // an endless encoder: 1 a step clockwise, 127 a step back
        if (steps) emit controller(a.kind, steps, -1);
    } else if (a.kind == Kind::SamplerZoom) {
        emit controller(a.kind, value, -1);
    } else if (value) {
        emit controller(a.kind, 0, a.deck);
    }
}

void Listener::run() {
    auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    loadMaps();
#ifdef Q_OS_WIN
    struct Port { HMIDIIN handle; std::unique_ptr<std::pair<Listener *, quintptr>> who; };
    std::vector<Port> ports;
    std::optional<QStringList> opened;
    struct Self { static void CALLBACK cb(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param, DWORD_PTR) {
        if (message != MIM_DATA) return;
        auto *who = reinterpret_cast<std::pair<Listener *, quintptr> *>(instance);
        const char bytes[3] = {char(param & 0xFF), char(param >> 8 & 0x7F), char(param >> 16 & 0x7F)};
        who->first->receive(who->second, QByteArray(bytes, 3));
    } };
    auto closeAll = [&] {
        for (Port &p : ports) { midiInStop(p.handle); midiInClose(p.handle); }
        ports.clear();
        opened.reset();
    };
    QStringList names;
    double listAt = 0, settleUntil = 0;
    while (!stop_) {
        const double t = now();
        if (t >= listAt) {
            listAt = t + 1;
            QStringList current;
            for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
                MIDIINCAPSW caps{};
                current << (midiInGetDevCapsW(i, &caps, sizeof caps) == MMSYSERR_NOERROR ? QString::fromWCharArray(caps.szPname) : QString());
            }
            if (current != names) {
                if (opened) { closeAll(); settleUntil = t + 3; }
                names = current;
                {
                    std::lock_guard l(lock_);
                    devices_.clear();
                    inputs_ = names;
                }
                for (int i = 0; i < names.size(); ++i) if (!names[i].isEmpty()) attach(quintptr(i + 1), names[i]);
                qCInfo(lcMidi) << "MIDI inputs" << names << "; with a Rekordbox map:" << controllers();
            }
        }
        // Only where Windows shares a controller between apps (Windows MIDI Services): with classic Windows MIDI, the
        // first app to open it keeps it, and Wave must never take djay's controller from it.
        const bool direct = !viaDjay_ && (shared() || force_);
        if (!direct && opened) closeAll();
        if (direct && !opened && t >= settleUntil) {
            opened = names;
            QStringList busy, open;
            for (int i = 0; i < names.size(); ++i) {
                if (names[i].isEmpty()) continue;
                Port p{nullptr, std::make_unique<std::pair<Listener *, quintptr>>(this, quintptr(i + 1))};
                if (midiInOpen(&p.handle, UINT(i), reinterpret_cast<DWORD_PTR>(&Self::cb), reinterpret_cast<DWORD_PTR>(p.who.get()),
                               CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
                    busy << names[i];
                    continue;
                }
                midiInStart(p.handle);
                open << names[i];
                ports.push_back(std::move(p));
            }
            std::lock_guard l(lock_);
            status_ = !busy.isEmpty() ? busy.join(", ") + QStringLiteral(" is held by another app (djay): Windows doesn't share it")
                    : open.isEmpty() ? QStringLiteral("No MIDI controller is connected") : QString();
            qCInfo(lcMidi) << "Opened" << open << "; held elsewhere:" << busy;
        }
        if (!direct) {
            std::lock_guard l(lock_);
            status_ = QStringLiteral("Windows MIDI Services isn't on this computer, so the controller can't be shared with djay");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    closeAll();
#elif defined(Q_OS_MACOS)
    MIDIClientRef client = 0;
    MIDIPortRef port = 0;
    if (MIDIClientCreate(CFSTR("djay Wave"), nullptr, nullptr, &client) != noErr ||
        MIDIInputPortCreate(client, CFSTR("djay Wave"), [](const MIDIPacketList *list, void *self, void *source) {
            static_cast<Listener *>(self)->macPackets(list, reinterpret_cast<quintptr>(source));
        }, this, &port) != noErr) {
        std::lock_guard l(lock_);
        status_ = QStringLiteral("MIDI unavailable");
        return;
    }
    std::set<MIDIEndpointRef> connected;
    while (!stop_) {
        std::set<MIDIEndpointRef> present;
        QStringList names;
        for (ItemCount i = 0; i < MIDIGetNumberOfSources(); ++i) {
            const MIDIEndpointRef source = MIDIGetSource(i);
            present.insert(source);
            CFStringRef name = nullptr;
            QString label;
            if (MIDIObjectGetStringProperty(source, kMIDIPropertyDisplayName, &name) == noErr && name) {
                label = QString::fromCFString(name);
                CFRelease(name);
            }
            names << label;
            if (connected.count(source)) continue;
            connected.insert(source);
            attach(quintptr(source), label);
            MIDIPortConnectSource(port, source, reinterpret_cast<void *>(quintptr(source)));
        }
        {
            std::lock_guard l(lock_);
            inputs_ = names;
            for (MIDIEndpointRef gone : connected) if (!present.count(gone)) devices_.erase(quintptr(gone));
        }
        for (auto it = connected.begin(); it != connected.end();) it = present.count(*it) ? std::next(it) : connected.erase(it);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
        for (int i = 0; i < 25 && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    MIDIClientDispose(client);
#else
    Q_UNUSED(now);
    std::lock_guard l(lock_);
    status_ = QStringLiteral("MIDI is read on Windows and macOS");
#endif
}

#ifdef Q_OS_MACOS
void Listener::macPackets(const void *data, quintptr source) {
    const auto *list = static_cast<const MIDIPacketList *>(data);
    const MIDIPacket *packet = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; ++i) {
        receive(source, QByteArray(reinterpret_cast<const char *>(packet->data), packet->length));
        packet = MIDIPacketNext(packet);
    }
}
#endif

}  // namespace wave::midi
