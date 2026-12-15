// Wave's controls, made for fingers on a booth screen: a phone-style switch, segmented choices, dropdowns
// styled like the rest of Wave, and the stylesheet that gives everything one look.
#pragma once

#include <QAbstractButton>
#include <QComboBox>
#include <QFrame>
#include <QIcon>
#include <QLineEdit>
#include <QPushButton>
#include <QVariant>
#include <QVariantAnimation>

#include <functional>
#include <vector>

namespace wave {

constexpr const char *kAccent = "#1a79eb";

QString styleSheet(double settingsScale);
QPushButton *button(const QString &title, QWidget *parent = nullptr);
void mark(QWidget *widget, const char *property, const QVariant &value);  // set a styled property and restyle
// The Wi-Fi signal: ``bars`` of 4 lit (0: none), crossed out when ``off`` (not connected).
QIcon wifiIcon(int bars, bool off = false);

class Switch : public QAbstractButton {
    Q_OBJECT
public:
    explicit Switch(bool checked = false, QWidget *parent = nullptr);
    QSize sizeHint() const override { return {62, 36}; }
    void setQuietly(bool on);      // as when Wave updates it: no animation, no signal

protected:
    void paintEvent(QPaintEvent *) override;

private:
    double knob_ = 0;
    QVariantAnimation slide_;
};

// A row of choices, one lit: for two to five options, quicker than a dropdown on a touch screen.
class Segmented : public QFrame {
    Q_OBJECT
public:
    Segmented(const std::vector<std::pair<QString, QVariant>> &options, const QVariant &value, QWidget *parent = nullptr);
    QVariant value() const;
    void setValue(const QVariant &value, bool notify = false);
    void clear();   // none chosen (as when the decks it stands for differ)

signals:
    void changed(const QVariant &value);

private:
    std::vector<std::pair<QPushButton *, QVariant>> buttons_;
};

// Wave's own keyboard, docked under what it types into: letters, and a #+= page of symbols (for Wi-Fi passwords).
class TouchKeyboard : public QWidget {
public:
    explicit TouchKeyboard(QLineEdit *target, QWidget *parent = nullptr);
    void setTarget(QLineEdit *target) { target_ = target; }
    std::function<void()> done;    // DONE pressed (after it hides)

private:
    QPushButton *key(const QString &text, std::function<void()> action);
    void showSymbols(bool on);
    QLineEdit *target_;
    bool shift_ = false;
    std::vector<std::pair<QPushButton *, QChar>> letters_;
    QWidget *letterRows_ = nullptr, *symbolRows_ = nullptr;
    QPushButton *shift_key_ = nullptr, *symbols_key_ = nullptr;
};

QComboBox *combo(const std::vector<std::pair<QString, QVariant>> &options = {}, const QVariant &value = {}, const QString &accessible = {});

}  // namespace wave
