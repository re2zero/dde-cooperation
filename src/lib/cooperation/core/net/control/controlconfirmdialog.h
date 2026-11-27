// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CONTROL_CONFIRM_DIALOG_H
#define CONTROL_CONFIRM_DIALOG_H

#include <QDialog>

class QLabel;
class QPushButton;
class QTimer;

namespace cooperation_core {
namespace control {

// Non-blocking confirmation with a 60 s timeout. The state machine owns the
// dialog lifetime and closes it when the phone cancels or the session drops.
class ControlConfirmDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ControlConfirmDialog(const QString &deviceName, QWidget *parent = nullptr);
    ~ControlConfirmDialog() override;

    void startTimeout(int milliseconds);

Q_SIGNALS:
    void accepted();
    void rejected();
    void timedOut();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void finish(bool accepted);

    QLabel *messageLabel { nullptr };
    QPushButton *rejectButton { nullptr };
    QPushButton *acceptButton { nullptr };
    QTimer *timeoutTimer { nullptr };
    bool finished { false };
};

}   // namespace control
}   // namespace cooperation_core

#endif   // CONTROL_CONFIRM_DIALOG_H
