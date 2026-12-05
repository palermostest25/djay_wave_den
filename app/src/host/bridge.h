// Wave's link to djay Pro on Windows: a small bridge DLL (native/djay_bridge) that Wave loads into djay's process.
// It reads djay's decks and takes commands over two named pipes. Everything here is quiet on other systems.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>

class QThread;

namespace wave::host {

class Bridge : public QObject {
    Q_OBJECT
public:
    explicit Bridge(QObject *parent = nullptr);
    ~Bridge() override;

    static bool supported();         // Windows only
    void start();                    // keeps looking for djay, loading the bridge into it, and connecting
    bool connected() const { return connected_; }
    bool canShowSources() const { return connected_ && sources_; }   // this bridge knows "source ..."
    QString problem() const { return problem_; }   // why it is not connected, in words
    void send(const QString &command);              // "play 2", "seek 2 31.5", "load 3 C:\\music\\a.mp3", "source beatport"...

signals:
    void state(const QJsonArray &decks);            // one entry per deck, ~30 times a second
    void analysis(const QJsonObject &analysis);     // a deck's song structure, tempo and key over time, from djay
    void wave(const QJsonObject &wave);             // djay's own waveform of a deck's song, once per song
    void keyFormat(int format);                     // how djay writes keys (its own setting)
    void controlsReady();                           // this bridge can pass the controller's browser controls on
    void controls(const QJsonArray &events);        // those, while grabbed: djay's actions and the raw messages
    void connectionChanged(bool connected);

private:
    void tick();
    void setConnected(bool on, const QString &problem);
    QString inject(unsigned pid);
    void readLoop();

    QTimer timer_;
    std::atomic<bool> connected_{false};
    std::atomic<bool> stop_{false};
    std::atomic<bool> sources_{false};
    QString problem_;
    QThread *reader_ = nullptr;
    void *commandPipe_ = nullptr;     // HANDLE
    unsigned injectedPid_ = 0;
    double injectedAt_ = 0;
    int keyFormat_ = -1;
    bool controlsSaid_ = false;   // controlsReady sent for this connection
};

}  // namespace wave::host
