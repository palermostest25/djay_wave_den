// WI-FI: the networks around, and joining one, from inside Wave (a djay Wave box has no taskbar to do it from).
// Tap a network, type its password on Wave's keyboard if it has one, CONNECT. The work runs off the GUI thread.
#pragma once

#include "core/wifi.h"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace wave {

class TouchKeyboard;

class WifiPage : public QWidget {
    Q_OBJECT
public:
    explicit WifiPage(std::shared_ptr<wifi::Backend> backend, QWidget *parent = nullptr);
    ~WifiPage() override;

    void refresh(bool scan);                 // ask Windows again (scan: look for networks first)
    const wifi::Status &status() const { return status_; }
    bool busy() const { return busy_ > 0; }
    bool keyboardShown() const;
    void hideKeyboard();
    void select(const QString &ssid);
    void join();
    void leave();
    void forget();
    void allowLocation();   // the account's location switches on (or, when locked, FIX LOCATION), then the list again

    // For the tests.
    QListWidget *list() const { return list_; }
    QLineEdit *password() const { return password_; }
    QLabel *message() const { return message_; }
    QPushButton *joinButton() const { return join_; }

signals:
    void closeRequested();
    void windowsWifiRequested();                          // Windows' own list of networks, in front of Wave
    void adminPrompt(bool showing);                       // Windows is asking for an administrator: Wave not on top
    void statusChanged(const wave::wifi::Status &status);

protected:
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;

private:
    void display(const wifi::Status &status);
    void showSelected();
    void say(const QString &text, bool problem = false);
    const wifi::Network *selected() const;
    // ``work`` off the GUI thread, then ``then`` with its answer ("" or why not) back on it.
    void run(const QString &doing, std::function<QString()> work, std::function<void(const QString &)> then, bool refreshAfter = true);

    std::shared_ptr<wifi::Backend> backend_;
    wifi::Status status_;
    QString chosen_;                         // the network picked, by name: it stays picked across refreshes
    int busy_ = 0, refreshes_ = 0;
    bool scanning_ = false;
    QLabel *summary_, *name_, *details_, *message_;
    QListWidget *list_;
    QLineEdit *password_;
    QPushButton *scan_, *show_, *join_, *leave_, *forget_;
    QWidget *passwordRow_;
    QWidget *locationBar_;
    QLabel *locationText_;
    QPushButton *allowLocation_;
    TouchKeyboard *keyboard_;
    QTimer timer_;
};

}  // namespace wave
