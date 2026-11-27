// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef FREERDP_SHADOW_SERVER_H
#define FREERDP_SHADOW_SERVER_H

#include "remotecontrolserver.h"

#include <memory>

namespace cooperation_core {
namespace control {

// In-process FreeRDP shadow backend (G1 default). When the build lacks the
// FreeRDP shadow development package, available() returns false and start()
// fails with CONTROL_UNSUPPORTED.
class FreeRdpShadowServer final : public RemoteControlServer
{
    Q_OBJECT
public:
    explicit FreeRdpShadowServer(QObject *parent = nullptr);
    ~FreeRdpShadowServer() override;

    static bool backendAvailable(QString *reason = nullptr);

    bool available(QString *reason = nullptr) const override;
    bool start(const Config &config) override;
    void stop() override;
    State state() const override;
    quint16 port() const override;
    QString certificateFingerprint() const override;
    ControlError lastError() const override;

private:
    // Creates, initializes and starts a shadow instance on one loopback port.
    // retryable is set when another port may succeed (the port was taken
    // between the free-port probe and the actual bind).
    bool startOnPort(quint16 port, bool *retryable);

    struct Impl;
    std::unique_ptr<Impl> d;
};

}   // namespace control
}   // namespace cooperation_core

#endif   // FREERDP_SHADOW_SERVER_H
