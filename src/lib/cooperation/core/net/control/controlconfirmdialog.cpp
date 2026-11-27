// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "controlconfirmdialog.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace cooperation_core {
namespace control {

ControlConfirmDialog::ControlConfirmDialog(const QString &deviceName, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Phone control request"));
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
    setModal(false);
    setMinimumWidth(360);

    messageLabel = new QLabel(
            tr("“%1” requests to control this computer. Allow keyboard and mouse control?")
                    .arg(deviceName),
            this);
    messageLabel->setWordWrap(true);

    rejectButton = new QPushButton(tr("Reject"), this);
    acceptButton = new QPushButton(tr("Allow"), this);
    acceptButton->setDefault(true);

    auto *buttonLayout = new QHBoxLayout;
    buttonLayout->addStretch();
    buttonLayout->addWidget(rejectButton);
    buttonLayout->addWidget(acceptButton);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(messageLabel);
    layout->addLayout(buttonLayout);

    connect(rejectButton, &QPushButton::clicked, this, [this] { finish(false); });
    connect(acceptButton, &QPushButton::clicked, this, [this] { finish(true); });

    timeoutTimer = new QTimer(this);
    timeoutTimer->setSingleShot(true);
    connect(timeoutTimer, &QTimer::timeout, this, [this] {
        if (finished)
            return;
        finished = true;
        close();
        Q_EMIT timedOut();
    });
}

ControlConfirmDialog::~ControlConfirmDialog() = default;

void ControlConfirmDialog::startTimeout(int milliseconds)
{
    timeoutTimer->start(milliseconds);
}

void ControlConfirmDialog::finish(bool accept)
{
    if (finished)
        return;
    finished = true;
    timeoutTimer->stop();
    close();
    if (accept)
        Q_EMIT accepted();
    else
        Q_EMIT rejected();
}

void ControlConfirmDialog::closeEvent(QCloseEvent *event)
{
    if (!finished) {
        finished = true;
        timeoutTimer->stop();
        Q_EMIT rejected();
    }
    QDialog::closeEvent(event);
}

}   // namespace control
}   // namespace cooperation_core
