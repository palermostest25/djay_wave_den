#include "app/receiver.h"

#include "core/clock.h"

#include <QHostAddress>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QNetworkDatagram>
#include <QSemaphore>
#include <QUdpSocket>
#include <QVariant>

Q_LOGGING_CATEGORY(lcReceiver, "wave.osc")

namespace wave {

Receiver::Receiver(QObject *parent) : QObject(parent) {}

Receiver::~Receiver() { stop(); }

void Receiver::stop() {
    if (!thread_) return;
    QMetaObject::invokeMethod(worker_, "deleteLater", Qt::QueuedConnection);
    thread_->quit();
    thread_->wait(2000);
    delete thread_;
    thread_ = nullptr;
    worker_ = nullptr;
}

QString Receiver::listen(int port) {
    stop();
    port_ = port;
    thread_ = new QThread;
    thread_->setObjectName(QStringLiteral("OSC"));
    worker_ = new QObject;
    worker_->moveToThread(thread_);
    thread_->start(QThread::TimeCriticalPriority);
    QString error;
    QSemaphore done;
    QMetaObject::invokeMethod(worker_, [this, port, &error, &done] {
        auto *socket = new QUdpSocket(worker_);
        if (!socket->bind(QHostAddress::AnyIPv4, quint16(port), QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
            error = QStringLiteral("Wave can't listen on port %1: %2").arg(port).arg(socket->errorString());
            done.release();
            return;
        }
        // A deep receive buffer: four decks at 50 bundles a second never overflow it while Wave is briefly busy.
        socket->setSocketOption(QAbstractSocket::ReceiveBufferSizeSocketOption, QVariant(1 << 20));
        connect(socket, &QUdpSocket::readyRead, socket, [this, socket] {
            while (socket->hasPendingDatagrams()) {
                const QNetworkDatagram d = socket->receiveDatagram();
                const double when = now();
                if (!d.isValid()) continue;
                if (packets_++ == 0) {
                    std::lock_guard l(lock_);
                    sender_ = d.senderAddress().toString();
                    qCInfo(lcReceiver) << "First OSC packet from" << sender_;
                }
                emit packet(d.data(), when);
            }
        });
        done.release();
    }, Qt::QueuedConnection);
    done.acquire();
    if (!error.isEmpty()) {
        qCWarning(lcReceiver) << error;
        stop();
        port_ = 0;
        return error;
    }
    qCInfo(lcReceiver) << "Listening for djay's OSC on port" << port;
    return {};
}

QString Receiver::sender() const {
    std::lock_guard l(lock_);
    return sender_;
}

}  // namespace wave
