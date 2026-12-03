// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef PHONE_CONTROL_MANAGER_H
#define PHONE_CONTROL_MANAGER_H

#include "controlprotocol.h"

#include <QByteArray>
#include <QObject>
#include <QSize>
#include <QString>

#include <string>

class QTimer;

namespace cooperation_core {
#ifdef __linux__
class NoticeUtil;
#endif

namespace control {

class RemoteControlServer;
class ControlConfirmDialog;
#ifndef __linux__
class ControlStatusWindow;
#endif

// PC-side state machine for 205-208. Lives on the main thread; the session
// worker only validates the JSON envelope and queues the message here.
class PhoneControlManager : public QObject
{
    Q_OBJECT
public:
    ~PhoneControlManager() override;

    static PhoneControlManager *instance();

    // Called from the session worker. Produces the synchronous RPC response.
    static std::string handleSyncMessage(int mask, const std::string &json);

    void setCasting(bool casting);
    bool isCasting() const { return casting_; }
    bool isControlling() const;
    QString currentControlId() const { return controlId_; }

public Q_SLOTS:
    void onApplyControl(const QString &peerIp, const QByteArray &json);
    void onControlResult(const QString &peerIp, const QByteArray &json);
    void onControlStop(const QString &peerIp, const QByteArray &json);
    void onControlCanceled(const QString &peerIp, const QByteArray &json);
    void onPeerDisconnected(const QString &peerIp);

    // 201 APPLY_PROJECTION: finish an active control before the cast window is
    // reopened. The request is released through projectionRequestReady().
    void onProjectionRequest(const QString &selfIp, int flag);

    void handleServerClientConnected(const QString &username);
    void handleServerClientDisconnected();
    void handleServerAuthFailed();
    void handleServerFailed(int error, const QString &detail);

    void requestLocalStop();

Q_SIGNALS:
    void sendMessage(const QString &target, int mask, const QString &json);
    void castWindowCloseRequested();
    void projectionRequestReady(int flag, const QString &selfIp);
    void statusWindowShowRequested(const QString &deviceName);
    void statusWindowCloseRequested();
    void errorNotification(const QString &message);

private:
    enum class State {
        Idle,
        Casting,
        Pending,
        Starting,
        Controlling,
        ReconnectWait,
        Stopping,
    };

    explicit PhoneControlManager(QObject *parent = nullptr);

    void showConfirm();
    void closeConfirm();
    void startControl();
    void rejectControl(ControlError error);
    void stopControl(bool notifyPeer, const QString &reason, ControlError error,
                     const QString &stage);
    void resetToIdle();
    void sendResult(bool accept, ControlError error, const QString &detail = QString());
    void sendResultForPeer(const QString &peer, const QString &controlId, bool accept,
                           ControlError error, const QString &detail = QString());
    void sendCancel(ControlError error, const QString &stage);
    void sendStop(const QString &reason);
    void showStatus();
    void closeStatus();
    void stashProjection(const QString &selfIp, int flag);
    void flushProjection();
    void clearProjection();
    bool controlEnabled() const;
    QSize nativeScreenSize() const;
    bool tokenValid() const;
    static QString makeUsername();
    static QString makePassword();
    void scheduleTimer(QTimer *&timer, int milliseconds, const char *member);
    void stopTimer(QTimer *&timer);

    State state_ { State::Idle };
    bool casting_ { false };
    bool grantedInSession_ { false };
    bool resultSent_ { false };
    QString peerIp_;
    QString controlId_;
    QString deviceName_;
    QString username_;
    QString password_;
    qint64 expiresAt_ { 0 };

    bool projectionPending_ { false };
    QString projectionSelfIp_;
    int projectionFlag_ { 10 };
    QTimer *projectionTimer_ { nullptr };

    RemoteControlServer *server_ { nullptr };
    ControlConfirmDialog *confirmDialog_ { nullptr };
#ifdef __linux__
    NoticeUtil *notice_ { nullptr };
#else
    ControlStatusWindow *statusWindow_ { nullptr };
#endif
    QTimer *confirmTimer_ { nullptr };
    QTimer *clientTimer_ { nullptr };
    QTimer *reconnectTimer_ { nullptr };
};

}   // namespace control
}   // namespace cooperation_core

#endif   // PHONE_CONTROL_MANAGER_H
