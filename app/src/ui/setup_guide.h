// The set-up guide: a compact window beside Wave (and beside djay) that walks a new account through what it needs:
// checks, djay itself, the streaming services the DJ ticks, and four decks. It only tells and opens things: sign-ins
// are typed by the DJ, in djay. Shown by itself on the DJ account's first start, and from Settings > DJAY.
#pragma once

#include <QStringList>
#include <QTimer>
#include <QWidget>

class QCheckBox;
class QFrame;
class QLabel;
class QProcess;
class QPushButton;

namespace wave {

class MainWindow;

class SetupGuide : public QWidget {
    Q_OBJECT
public:
    explicit SetupGuide(MainWindow *window);

    void start();            // from the first step, shown
    void keepAbove();        // after Wave changes what is on top
    QString step() const { return steps_.value(at_); }
    QStringList steps() const { return steps_; }
    void next();
    void back();

protected:
    void closeEvent(QCloseEvent *) override;
    bool event(QEvent *) override;

private:
    void plan();             // which steps there are, from the ticks
    void showStep(int index);
    void refresh();          // the checks, and what the step's button says
    void act();              // the step's own button
    void addDjay();          // djay, already on this PC, added to this account
    void stepAside();        // not on top while a Windows window is in use
    void shrink(bool compact);
    void anchor();           // the bottom right corner stays where it is
    void done();

    MainWindow *window_;
    QFrame *body_;
    QLabel *title_, *text_, *checks_;
    QCheckBox *beatport_, *spotify_;
    QPushButton *action_, *back_, *next_, *shrink_;
    QProcess *adding_ = nullptr;
    QString addFailed_;
    QTimer timer_;
    QStringList steps_;
    int at_ = 0;
    bool aside_ = false, compact_ = false, tried_ = false, placed_ = false;
};

}  // namespace wave
