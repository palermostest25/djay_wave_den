// djay's OSC packets, heard on a UDP port of their own thread (so a busy screen never delays their timestamps) and
// handed to the session with the moment each arrived.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QThread>

#include <atomic>
#include <mutex>

namespace wave {

class Receiver : public QObject {
    Q_OBJECT
public:
    explicit Receiver(QObject *parent = nullptr);
    ~Receiver() override;
    // Listens on ``port`` (all addresses, so djay on another computer can send too). "" or why it can't.
    QString listen(int port);
    void stop();
    int port() const { return port_; }
    qint64 packets() const { return packets_; }
    QString sender() const;          // where the packets come from, "" before any

signals:
    void packet(const QByteArray &data, double when);
    void failed(const QString &why);

private:
    QThread *thread_ = nullptr;
    QObject *worker_ = nullptr;
    int port_ = 0;
    std::atomic<qint64> packets_{0};
    QString sender_;
    mutable std::mutex lock_;
};

}  // namespace wave
