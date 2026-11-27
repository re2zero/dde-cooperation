// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "controlstatuswindow.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace cooperation_core {
namespace control {

ControlStatusWindow::ControlStatusWindow(const QString &deviceName, QWidget *parent)
    : QWidget(parent, Qt::Window | Qt::WindowStaysOnTopHint)
{
    setWindowTitle(tr("Phone control"));
    setAttribute(Qt::WA_DeleteOnClose, false);

    messageLabel = new QLabel(
            tr("“%1” is controlling this computer.\nKeyboard and mouse input is shared.")
                    .arg(deviceName),
            this);
    messageLabel->setWordWrap(true);

    disconnectButton = new QPushButton(tr("Disconnect"), this);
    connect(disconnectButton, &QPushButton::clicked, this,
            &ControlStatusWindow::disconnectRequested);

    auto *buttonLayout = new QHBoxLayout;
    buttonLayout->addStretch();
    buttonLayout->addWidget(disconnectButton);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(messageLabel);
    layout->addLayout(buttonLayout);
    setMinimumWidth(340);
    adjustSize();
}

}   // namespace control
}   // namespace cooperation_core
