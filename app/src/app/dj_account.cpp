#include "app/dj_account.h"

#include "ui/widgets.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace wave::djaccount {
namespace {

#ifdef Q_OS_WIN
bool elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION e{};
    DWORD size = 0;
    const bool yes = GetTokenInformation(token, TokenElevation, &e, sizeof e, &size) && e.TokenIsElevated;
    CloseHandle(token);
    return yes;
}
#endif

class Window : public QDialog {
public:
    Window() {
        setWindowTitle(QStringLiteral("djay Wave: the DJ account"));
        resize(860, 620);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(22, 18, 22, 18);
        layout->setSpacing(12);
        auto *about = new QLabel(QStringLiteral(
            "For a PC set up with Rekordbox Wave on Windows IoT. SET UP makes the DJ account start with djay Wave, with Windows' desktop "
            "behind it. Rekordbox Wave stays installed, and BACK TO REKORDBOX WAVE undoes it. Sign out of the DJ account first, "
            "or restart afterwards."));
        about->setWordWrap(true);
        layout->addWidget(about);
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("DJ account name")));
        user_ = new QLineEdit(QStringLiteral("DJ"));
        user_->setMaxLength(20);
        user_->setStyleSheet(QStringLiteral("background:#1d2026; border:1px solid #30353d; border-radius:8px; padding:8px 12px;"));
        row->addWidget(user_, 1);
        check_ = button(row, QStringLiteral("CHECK"), QStringLiteral("Status"));
        layout->addLayout(row);
        out_ = new QPlainTextEdit;
        out_->setReadOnly(true);
        out_->setStyleSheet(QStringLiteral("background:#0b0c0e; border:1px solid #262a31; font-family:Consolas; font-size:13px; padding:8px;"));
        layout->addWidget(out_, 1);
        auto *foot = new QHBoxLayout;
        setUp_ = button(foot, QStringLiteral("SET UP DJAY WAVE"), QStringLiteral("Setup"));
        setUp_->setStyleSheet(QStringLiteral("color:white; background:#1a79eb; border-color:#1a79eb;"));
        giveBack_ = button(foot, QStringLiteral("BACK TO REKORDBOX WAVE"), QStringLiteral("Back"));
        foot->addStretch(1);
        close_ = new QPushButton(QStringLiteral("CLOSE"));
        connect(close_, &QPushButton::clicked, this, &QDialog::accept);
        foot->addWidget(close_);
        layout->addLayout(foot);
        for (QPushButton *b : findChildren<QPushButton *>()) b->setAutoDefault(false);
        script("Status");
    }

    void reject() override {
        if (!running_) QDialog::reject();   // not while Windows is being changed
    }

private:
    QPushButton *button(QHBoxLayout *into, const QString &title, const QString &action) {
        auto *b = new QPushButton(title);
        connect(b, &QPushButton::clicked, this, [this, action] { script(action); });
        into->addWidget(b);
        return b;
    }

    void busy(bool on) {
        running_ = on;
        for (QPushButton *b : {check_, setUp_, giveBack_, close_}) b->setEnabled(!on);
    }

    void script(const QString &action) {
        const QString user = user_->text().trimmed();
        if (user.isEmpty() || running_) return;
        // A folder of its own, and a fresh copy each time, from inside this exe.
        folder_ = std::make_unique<QTemporaryDir>();
        const QString path = folder_->filePath(QStringLiteral("dj-account.ps1"));
        QFile resource(QStringLiteral(":/dj/dj-account.ps1")), file(path);
        if (!folder_->isValid() || !resource.open(QIODevice::ReadOnly) || !file.open(QIODevice::WriteOnly) || file.write(resource.readAll()) <= 0) {
            out_->setPlainText(QStringLiteral("STOPPED: the set-up script couldn't be written out."));
            return;
        }
        file.close();
        out_->setPlainText(QStringLiteral("Working…"));
        busy(true);
        auto *p = new QProcess(this);
        p->setProcessChannelMode(QProcess::MergedChannels);
        connect(p, &QProcess::finished, this, [this, p] {
            out_->setPlainText(QString::fromUtf8(p->readAll()).trimmed());
            p->deleteLater();
            busy(false);
        });
        connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
            if (e != QProcess::FailedToStart) return;
            out_->setPlainText(QStringLiteral("STOPPED: PowerShell didn't start."));
            p->deleteLater();
            busy(false);
        });
        p->start(QStringLiteral("powershell.exe"),
                 {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
                  QStringLiteral("-File"), QDir::toNativeSeparators(path), QStringLiteral("-Action"), action, QStringLiteral("-User"), user,
                  QStringLiteral("-WaveExe"), QDir::toNativeSeparators(QCoreApplication::applicationFilePath())});
    }

    QLineEdit *user_ = nullptr;
    QPlainTextEdit *out_ = nullptr;
    QPushButton *check_ = nullptr, *setUp_ = nullptr, *giveBack_ = nullptr, *close_ = nullptr;
    std::unique_ptr<QTemporaryDir> folder_;
    bool running_ = false;
};

}  // namespace

QString open() {
#ifdef Q_OS_WIN
    const std::wstring exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = L"--dj-account";
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) return {};
    return GetLastError() == ERROR_CANCELLED ? QStringLiteral("Windows' permission was not given") : QStringLiteral("Windows did not start it");
#else
    return QStringLiteral("Only on Windows");
#endif
}

int run() {
#ifdef Q_OS_WIN
    if (!elevated()) {
        const QString why = open();
        if (why.isEmpty()) return 0;
        QMessageBox::warning(nullptr, QStringLiteral("djay Wave"), why);
        return 1;
    }
    qApp->setStyleSheet(wave::styleSheet(.75));
    Window window;
    window.exec();
    return 0;
#else
    return 1;
#endif
}

}  // namespace wave::djaccount
