// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "controlconfirmdialog.h"

#include <QCloseEvent>
#include <QIcon>
#include <QShowEvent>
#include <QTimer>

namespace cooperation_core {
namespace control {

ControlConfirmDialog::ControlConfirmDialog(const QString &deviceName, QWidget *parent)
    : CooperationDialog(parent)
{
    setWindowTitle(tr("Phone control request"));
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
    setModal(false);
    setIcon(QIcon::fromTheme("dde-cooperation"));
    setMessage(tr("“%1” requests to control this computer. Allow keyboard and mouse control?")
                       .arg(deviceName));
    setWordWrapMessage(true);

    // Keep the same DDialog presentation as the screen-casting confirmation:
    // a normal cancel action and a recommended allow action.
    addButton(tr("Reject"), false, CooperationDialog::ButtonNormal);
    addButton(tr("Allow"), true, CooperationDialog::ButtonRecommend);
    setOnButtonClickedClose(false);

    connect(this, &CooperationDialog::buttonClicked, this, [this](int index, const QString &) {
        finish(index == 1);
    });

    timeoutTimer = new QTimer(this);
    timeoutTimer->setSingleShot(true);
    connect(timeoutTimer, &QTimer::timeout, this, [this] {
        if (finished)
            return;
        finished = true;
        timeoutTimer->stop();
        // Close without emitting accepted/rejected; the state machine maps the
        // timeout to CONTROL_TIMEOUT.
        done(0);
        Q_EMIT timedOut();
    });

    adjustSize();
}

ControlConfirmDialog::~ControlConfirmDialog() = default;

void ControlConfirmDialog::startTimeout(int milliseconds)
{
    timeoutTimer->start(milliseconds);
}

void ControlConfirmDialog::showEvent(QShowEvent *event)
{
    CooperationDialog::showEvent(event);
    if (centered)
        return;
    centered = true;

    // Center over the application window. A parent is required for Wayland:
    // the compositor places a transient dialog relative to its parent, while
    // an unparented top-level may land anywhere on the output. The explicit
    // move covers X11, where the final size is only known after the first
    // layout.
    QWidget *parent = parentWidget();
    if (!parent)
        return;
    const QRect parentRect = parent->frameGeometry();
    const QSize dialogSize = frameGeometry().size();
    move(parentRect.x() + (parentRect.width() - dialogSize.width()) / 2,
         parentRect.y() + (parentRect.height() - dialogSize.height()) / 2);
}

void ControlConfirmDialog::finish(bool accepted)
{
    if (finished)
        return;
    finished = true;
    timeoutTimer->stop();
    if (accepted)
        QDialog::accept();
    else
        QDialog::reject();
}

void ControlConfirmDialog::closeEvent(QCloseEvent *event)
{
    if (!finished) {
        finished = true;
        timeoutTimer->stop();
    }
    CooperationDialog::closeEvent(event);
}

}   // namespace control
}   // namespace cooperation_core
