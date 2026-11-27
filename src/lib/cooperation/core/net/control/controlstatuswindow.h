// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CONTROL_STATUS_WINDOW_H
#define CONTROL_STATUS_WINDOW_H

#include <QWidget>

class QLabel;
class QPushButton;

namespace cooperation_core {
namespace control {

// Small always-on-top window shown while the phone controls this computer.
class ControlStatusWindow : public QWidget
{
    Q_OBJECT
public:
    explicit ControlStatusWindow(const QString &deviceName, QWidget *parent = nullptr);

Q_SIGNALS:
    void disconnectRequested();

private:
    QLabel *messageLabel { nullptr };
    QPushButton *disconnectButton { nullptr };
};

}   // namespace control
}   // namespace cooperation_core

#endif   // CONTROL_STATUS_WINDOW_H
