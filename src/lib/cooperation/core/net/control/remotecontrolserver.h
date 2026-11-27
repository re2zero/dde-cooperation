// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef REMOTE_CONTROL_SERVER_H
#define REMOTE_CONTROL_SERVER_H

#include "controlprotocol.h"

#include <QObject>
#include <QSize>
#include <QString>

namespace cooperation_core {
namespace control {

// Backend abstraction for the RDP shadow server. The phone-facing protocol and
// the state machine only depend on this interface, so G1 (in-process shadow vs
// helper process) can change without touching 205-208.
class RemoteControlServer : public QObject
{
    Q_OBJECT
public:
    enum class State {
        Idle,
        Starting,
        Listening,
        ClientConnected,
        Stopping,
        Failed,
    };
    Q_ENUM(State)

    struct Config {
        QString bindAddress { QStringLiteral("127.0.0.1") };
        quint16 port { 0 };   // 0 = pick an ephemeral port from the reserved range
        QString username;
        QString password;
        QString configPath;   // certificate/config root
        int maxClients { 1 };
        int fps { kDefaultFps };
        QSize screenSize;
        int authMaxAttempts { 3 };
        qint64 expiresAt { 0 };   // Unix epoch ms; 0 = no expiry
    };

    explicit RemoteControlServer(QObject *parent = nullptr);
    ~RemoteControlServer() override;

    virtual bool available(QString *reason = nullptr) const = 0;
    // Synchronous; when it returns true the loopback port is already listening.
    virtual bool start(const Config &config) = 0;
    // Synchronous; tears the backend down in <= 1 s once clients disconnected.
    virtual void stop() = 0;
    virtual State state() const = 0;
    virtual quint16 port() const = 0;
    virtual QString certificateFingerprint() const = 0;   // sha256:<64 lowercase hex>
    virtual ControlError lastError() const = 0;

Q_SIGNALS:
    void started();
    void clientConnected(const QString &username);
    void clientDisconnected();
    void authFailed();
    void failed(int error, const QString &detail);
    void stopped();
};

}   // namespace control
}   // namespace cooperation_core

#endif   // REMOTE_CONTROL_SERVER_H
