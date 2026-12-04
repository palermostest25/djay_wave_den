// The controller's browser controls: the browse knob turning and pushed, BACK, VIEW, each deck's LOAD, the waveform
// zoom (SHIFT + BROWSE) and the sampler volume knob as a zoom. Decoded with Rekordbox's own MIDI maps where Rekordbox
// is installed too, and with what the DJ taught Wave in Settings (MIDI learn). Nothing is ever sent to the controller.
//
// djay holds the controller. On Windows Wave's bridge inside djay passes the browser controls on (fromDjay): djay's own
// map for the controller says what is what, and nothing needs sharing or Rekordbox. Without the bridge Wave opens the
// controller too, only where Windows shares one between apps (Windows MIDI Services), never taking it from djay. On
// macOS CoreMIDI always shares it.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>

#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

namespace wave::midi {

enum class Kind { Browse, Press, Back, View, Load, Zoom, SamplerZoom };
struct Action { Kind kind; int deck = -1; };          // deck: for LOAD, -1 when the map doesn't say
using Table = std::map<std::pair<int, int>, Action>;  // (status, data1) -> action

bool shared();                                         // Windows shares the controller between apps here
std::optional<Action> browseAction(const QString &function, int status, const QString &control = {});
std::pair<QString, Table> loadMap(const QString &csvText, const QString &fileName);
std::optional<std::pair<QString, Table>> findMap(const QString &device, const std::vector<std::pair<QString, Table>> &maps);
std::vector<std::array<int, 3>> messages(const QByteArray &data);  // (status, data1, data2)
QStringList mappingFolders();
QString kindName(Kind k);
std::optional<Kind> kindNamed(const QString &name);
Table learnedTable(const QJsonArray &learned);
QJsonObject learnedEntry(Kind kind, int status, int data1, int deck);

class Listener : public QObject {
    Q_OBJECT
public:
    explicit Listener(QObject *parent = nullptr);
    ~Listener() override;
    void start();
    void stop();
    QStringList controllers() const;     // connected controllers Rekordbox has a map for
    QStringList inputs() const;          // every MIDI input
    std::set<Kind> controls() const;     // the controls Wave knows (maps and learned)
    QString status() const;
    void setLearned(const QJsonArray &learned);
    void setLearning(bool on) { learning_ = on; }  // every message reported (heard), none acted on
    // The bridge reads the controller through djay: Wave doesn't open it itself then (it would hear everything twice).
    void setViaDjay(bool on) { viaDjay_ = on; }
    bool viaDjay() const { return viaDjay_; }
    // The bridge's events: djay's library actions {"a":name,"v":value,"s":status,"d":data1} and raw messages
    // {"dev":name,"m":hex}. A message Wave has its own job for (taught, or a DDJ's push and BACK) is read raw, and what
    // djay does with the same control is left out.
    void fromDjay(const QJsonArray &events);
    bool wantsEveryMessage() const;   // learning, or taught a knob the bridge only passes on when asked
    void setForce(bool on) { force_ = on; }        // open the controller even where Windows doesn't share it
    // For trying controller buttons with no controller: raw MIDI sent to the local socket "djay_wave_virtual_midi" is
    // decoded with ``mapFile`` (a Rekordbox .midi.csv) as a controller's would be. Only on when asked for.
    bool listenVirtual(const QString &mapFile);

signals:
    // Browse/Zoom: ``value`` steps (+ clockwise); SamplerZoom: the knob 0-127; others: a press.
    void controller(wave::midi::Kind kind, int value, int deck);
    void heard(int status, int data1, int value);  // while learning

public:
    void receive(quintptr port, const QByteArray &data);
    void addDevice(quintptr port, const QString &name, const Table &table);
    void receiveMessage(const Table &table, int status, int data1, int value);

private:
    void run();
    void loadMaps();
    bool attach(quintptr port, const QString &name);

    std::vector<std::pair<QString, Table>> maps_;
    bool mapsLoaded_ = false;
    mutable std::mutex lock_;
    std::map<quintptr, std::pair<QString, Table>> devices_;
    Table learned_;
    Table virtual_;   // the virtual controller's map
    static constexpr quintptr kVirtualPort = ~quintptr(0);
    QStringList inputs_;
    QString status_;
    QThread *thread_ = nullptr;
    std::atomic<bool> stop_{false}, learning_{false}, force_{false}, viaDjay_{false};
    std::set<std::pair<int, int>> claimed_;   // (status, data1) read raw from the bridge
#ifdef Q_OS_MACOS
public:
    void macPackets(const void *list, quintptr source);
#endif
};

}  // namespace wave::midi

Q_DECLARE_METATYPE(wave::midi::Kind)
