#include "ui/windows_page.h"

#include "ui/widgets.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace wave {

WindowsPage::WindowsPage(QWidget *parent) : QWidget(parent) {
    setObjectName("windowsPage");
    auto *body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    auto *header = new QWidget;
    header->setObjectName("windowsHeader");
    header->setStyleSheet(QStringLiteral("QWidget#windowsHeader { background:#0b0c0e; border-bottom:1px solid #24282d; }"));
    auto *row = new QHBoxLayout(header);
    row->setContentsMargins(20, 10, 20, 10);
    title_ = new QLabel;
    title_->setStyleSheet(QStringLiteral("color:#f2f4f6; font-size:20px; font-weight:700; background:transparent;"));
    row->addWidget(title_);
    row->addStretch(1);
    auto *done = button(QStringLiteral("DONE"));
    done->setObjectName("primary");
    connect(done, &QPushButton::clicked, this, &WindowsPage::done);
    row->addWidget(done);
    body->addWidget(header);
    space_ = new QWidget;
    space_->setObjectName("windowsSpace");
    space_->setStyleSheet(QStringLiteral("QWidget#windowsSpace { background:#111316; }"));
    auto *inside = new QVBoxLayout(space_);
    status_ = new QLabel;
    status_->setAlignment(Qt::AlignCenter);
    status_->setWordWrap(true);
    status_->setStyleSheet(QStringLiteral("color:#9aa3ad; font-size:16px; background:transparent;"));
    inside->addWidget(status_);
    body->addWidget(space_, 1);
}

void WindowsPage::setTitle(const QString &title) { title_->setText(title); }
void WindowsPage::setStatus(const QString &text) { status_->setText(text); }

}  // namespace wave
