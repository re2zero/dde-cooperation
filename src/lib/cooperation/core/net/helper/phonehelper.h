// SPDX-FileCopyrightText: 2024 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PHONEHELPER_H
#define PHONEHELPER_H

#include "discover/deviceinfo.h"

#include <QSize>

namespace cooperation_core {

inline constexpr char KdownloadUrl[] { "https://www.chinauos.com/resource/assistant" };

class MainWindow;
class ScreenMirroringWindow;
class PhoneHelper : public QObject
{
    Q_OBJECT

public:
    static PhoneHelper *instance();

    void registConnectBtn(MainWindow *window);
    static void buttonClicked(const QString &id, const DeviceInfoPointer info);
    static bool buttonVisible(const QString &id, const DeviceInfoPointer info);

    int notifyMessage(const QString &message, QStringList actions);
    void generateQRCode(const QString &ip, const QString &port, const QString &pin);
    void resetScreenMirroringWindow();

    // D10: ASK_QUIET may skip the dialog only for the same device after the
    // session already granted casting.
    static bool canSkipCastConfirm(int flag, bool grantedInSession,
                                   const QString &selfIp, const QString &deviceIp);

public Q_SLOTS:
    void onConnect(const DeviceInfoPointer info, int w, int h);
    void onDisconnect(const DeviceInfoPointer info);
    void onScreenMirroring(int flag, const QString &selfIp);
    void onScreenMirroringStop();
    void onScreenMirroringResize(int w, int h);

Q_SIGNALS:
    void addMobileInfo(const DeviceInfoPointer info);
    void disconnectMobile();
    void setQRCode(const QString &code);

private:
    explicit PhoneHelper(QObject *parent = nullptr);
    ~PhoneHelper();
    void processProjection(int flag, const QString &selfIp);

    DeviceInfoPointer m_mobileInfo { nullptr };
    ScreenMirroringWindow *m_screenwindow { nullptr };

    bool isInNotify =false;
    // 201 ASK_QUIET may skip the dialog only after this session already
    // granted casting for the same device (D10).
    bool m_castGrantedInSession { false };

    QSize m_viewSize;
};

}   // namespace cooperation_core

#endif   // PHONEHELPER_H
