// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CONTROL_CONFIRM_DIALOG_H
#define CONTROL_CONFIRM_DIALOG_H

#include "global_defines.h"

class QCloseEvent;
class QShowEvent;
class QTimer;

namespace cooperation_core {
namespace control {

// Non-blocking DDialog confirmation with a 60 s timeout. Uses the same
// DDialog look as the screen-casting confirmation; the state machine owns the
// dialog lifetime and closes it when the phone cancels or the session drops.
class ControlConfirmDialog : public CooperationDialog
{
    Q_OBJECT
public:
    explicit ControlConfirmDialog(const QString &deviceName, QWidget *parent = nullptr);
    ~ControlConfirmDialog() override;

    void startTimeout(int milliseconds);

Q_SIGNALS:
    void timedOut();

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void finish(bool accepted);

    QTimer *timeoutTimer { nullptr };
    bool finished { false };
    bool centered { false };
};

}   // namespace control
}   // namespace cooperation_core

#endif   // CONTROL_CONFIRM_DIALOG_H
