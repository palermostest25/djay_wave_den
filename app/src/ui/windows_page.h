// A page of Wave that a window of Windows fills (Windows' Wi-Fi settings): Wave's own header with DONE above it, and
// the window itself taken into the space below (host/embed), so the desktop is never seen.
#pragma once

#include <QWidget>

class QLabel;

namespace wave {

class WindowsPage : public QWidget {
    Q_OBJECT
public:
    explicit WindowsPage(QWidget *parent = nullptr);
    void setTitle(const QString &title);
    void setStatus(const QString &text);   // shown in the space until the window is in it
    QWidget *space() const { return space_; }

signals:
    void done();

private:
    QLabel *title_;
    QLabel *status_;
    QWidget *space_;
};

}  // namespace wave
