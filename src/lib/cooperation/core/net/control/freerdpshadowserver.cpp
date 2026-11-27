// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "freerdpshadowserver.h"

#include "common/log.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QStandardPaths>
#include <QTcpServer>

#include <atomic>
#include <cstring>
#include <mutex>

#ifdef __GLIBC__
#    include <malloc.h>
#endif

#ifdef ENABLE_PHONE_CONTROL
#    include <freerdp/server/shadow.h>

#    include <openssl/evp.h>
#    include <openssl/pem.h>
#    include <openssl/x509.h>
#endif

namespace cooperation_core {
namespace control {
namespace {

constexpr int kPortRangeBegin = 33900;
constexpr int kPortRangeEnd = 33999;

#ifdef ENABLE_PHONE_CONTROL
bool readIntSetting(rdpShadowServer *server, FreeRDP_Settings_Keys_Bool key, bool value)
{
    return freerdp_settings_set_bool(server->settings, key, value ? TRUE : FALSE) != FALSE;
}

bool readUIntSetting(rdpShadowServer *server, FreeRDP_Settings_Keys_UInt32 key, UINT32 value)
{
    return freerdp_settings_set_uint32(server->settings, key, value) != FALSE;
}
#endif

}   // namespace

struct FreeRdpShadowServer::Impl {
    FreeRdpShadowServer *q { nullptr };
    RemoteControlServer::Config config;
    RemoteControlServer::State state { RemoteControlServer::State::Idle };
    quint16 port { 0 };
    QString fingerprint;
    ControlError lastError { CONTROL_OK };
    std::atomic<int> authAttempts { 0 };

#ifdef ENABLE_PHONE_CONTROL
    rdpShadowServer *server { nullptr };
    pfnShadowClientConnect prevClientConnect { nullptr };
    pfnShadowClientDisconnect prevClientDisconnect { nullptr };

    static int authenticate(rdpShadowSubsystem *subsystem, rdpShadowClient *client,
                            const char *user, const char *domain, const char *password)
    {
        (void)client;
        (void)domain;
        if (!subsystem || !subsystem->server)
            return -1;

        auto *self = static_cast<Impl *>(subsystem->server->ext);
        if (!self || self->config.username.isEmpty() || self->config.password.isEmpty())
            return -1;

        // The 600 s TTL is a server-side rule: a delayed client must not be
        // able to reuse credentials after 206 expiresAt.
        if (self->config.expiresAt > 0
            && QDateTime::currentMSecsSinceEpoch() >= self->config.expiresAt) {
            WLOG << "phone control: credentials expired";
            return -1;
        }

        const QByteArray expectedUser = self->config.username.toUtf8();
        const QByteArray expectedPass = self->config.password.toUtf8();
        const QByteArray actualUser = user ? QByteArray(user) : QByteArray();
        const QByteArray actualPass = password ? QByteArray(password) : QByteArray();

        auto equalConstantTime = [](const QByteArray &a, const QByteArray &b) {
            if (a.size() != b.size())
                return false;
            unsigned char diff = 0;
            for (int i = 0; i < a.size(); ++i)
                diff |= static_cast<unsigned char>(a[i] ^ b[i]);
            return diff == 0;
        };

        const bool ok = equalConstantTime(expectedUser, actualUser)
                && equalConstantTime(expectedPass, actualPass);
        if (ok) {
            self->authAttempts.store(0);
            // Emit only after the credential check succeeds. ClientConnect
            // runs before Authenticate, so emitting there would report a
            // failed-authentication client as connected.
            QMetaObject::invokeMethod(
                    self->q,
                    [self]() { Q_EMIT self->q->clientConnected(self->config.username); },
                    Qt::QueuedConnection);
            return 1;
        }

        const int attempts = self->authAttempts.fetch_add(1) + 1;
        WLOG << "phone control authentication failed, attempt:" << attempts;
        if (attempts >= self->config.authMaxAttempts) {
            QMetaObject::invokeMethod(
                    self->q,
                    [self]() { Q_EMIT self->q->authFailed(); },
                    Qt::QueuedConnection);
        }
        // FreeRDP treats only negative values as failure.
        return -1;
    }

    static BOOL onClientConnect(rdpShadowSubsystem *subsystem, rdpShadowClient *client)
    {
        auto *self = subsystem && subsystem->server
                ? static_cast<Impl *>(subsystem->server->ext)
                : nullptr;
        if (self && self->prevClientConnect)
            return self->prevClientConnect(subsystem, client);
        return TRUE;
    }

    static void onClientDisconnect(rdpShadowSubsystem *subsystem, rdpShadowClient *client)
    {
        auto *self = subsystem && subsystem->server
                ? static_cast<Impl *>(subsystem->server->ext)
                : nullptr;
        if (self) {
            QMetaObject::invokeMethod(
                    self->q,
                    [self]() { Q_EMIT self->q->clientDisconnected(); },
                    Qt::QueuedConnection);
        }
        if (self && self->prevClientDisconnect)
            self->prevClientDisconnect(subsystem, client);
    }
#endif
};

namespace {

quint16 pickLoopbackPort(quint16 requested)
{
    auto tryPort = [](quint16 port) {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, port))
            return false;
        probe.close();
        return true;
    };

    if (requested != 0)
        return tryPort(requested) ? requested : 0;

    for (int port = kPortRangeBegin; port <= kPortRangeEnd; ++port) {
        if (tryPort(static_cast<quint16>(port)))
            return static_cast<quint16>(port);
    }
    return 0;
}

#ifdef ENABLE_PHONE_CONTROL
QString computeCertificateFingerprint(const char *path)
{
    if (!path || !*path)
        return {};

    FILE *fp = std::fopen(path, "rb");
    if (!fp)
        return {};

    X509 *cert = PEM_read_X509(fp, nullptr, nullptr, nullptr);
    std::fclose(fp);
    if (!cert)
        return {};

    unsigned char digest[EVP_MAX_MD_SIZE] { 0 };
    unsigned int digestLen = 0;
    QString result;
    if (X509_digest(cert, EVP_sha256(), digest, &digestLen) == 1) {
        static const char hex[] = "0123456789abcdef";
        result.reserve(static_cast<int>(digestLen) * 2 + 7);
        result.append(QStringLiteral("sha256:"));
        for (unsigned int i = 0; i < digestLen; ++i) {
            result.append(QLatin1Char(hex[digest[i] >> 4]));
            result.append(QLatin1Char(hex[digest[i] & 0xf]));
        }
    }
    X509_free(cert);
    return result;
}
#endif

}   // namespace

FreeRdpShadowServer::FreeRdpShadowServer(QObject *parent)
    : RemoteControlServer(parent)
    , d(std::make_unique<Impl>())
{
    d->q = this;
}

FreeRdpShadowServer::~FreeRdpShadowServer()
{
    stop();
}

bool FreeRdpShadowServer::backendAvailable(QString *reason)
{
#ifdef ENABLE_PHONE_CONTROL
    if (qEnvironmentVariableIsEmpty("DISPLAY")) {
        if (reason)
            *reason = QStringLiteral("no DISPLAY");
        return false;
    }
    if (!QGuiApplication::instance()) {
        if (reason)
            *reason = QStringLiteral("no QGuiApplication");
        return false;
    }
    const QString platform = QGuiApplication::platformName();
    if (platform != QStringLiteral("xcb")) {
        if (reason)
            *reason = QStringLiteral("unsupported platform: %1").arg(platform);
        return false;
    }
    return true;
#else
    if (reason)
        *reason = QStringLiteral("FreeRDP shadow support is not compiled in");
    return false;
#endif
}

bool FreeRdpShadowServer::available(QString *reason) const
{
    return backendAvailable(reason);
}

bool FreeRdpShadowServer::start(const Config &config)
{
    if (d->state == State::Starting || d->state == State::Listening
        || d->state == State::ClientConnected) {
        d->lastError = CONTROL_ALREADY_ACTIVE;
        return false;
    }

    QString reason;
    if (!available(&reason)) {
        d->lastError = reason.contains(QStringLiteral("DISPLAY"))
                ? CONTROL_NO_DISPLAY
                : CONTROL_UNSUPPORTED;
        WLOG << "phone control shadow unavailable:" << reason.toStdString();
        return false;
    }

    if (config.username.isEmpty() || config.password.isEmpty() || config.configPath.isEmpty()) {
        d->lastError = CONTROL_INTERNAL;
        return false;
    }

    if (config.screenSize.isValid()
        && (config.screenSize.width() > 2560 || config.screenSize.height() > 1440)) {
        d->lastError = CONTROL_RESOLUTION_UNSUPPORTED;
        return false;
    }

    const quint16 port = pickLoopbackPort(config.port);
    if (port == 0) {
        d->lastError = CONTROL_INTERNAL;
        WLOG << "phone control: no free loopback port";
        return false;
    }

#ifndef ENABLE_PHONE_CONTROL
    Q_UNUSED(port)
    d->lastError = CONTROL_UNSUPPORTED;
    return false;
#else
    d->config = config;
    d->config.bindAddress = QStringLiteral("127.0.0.1");
    d->config.port = port;
    d->state = State::Starting;
    d->lastError = CONTROL_OK;

    static std::once_flag entryOnce;
    std::call_once(entryOnce, [] {
        shadow_subsystem_set_entry_builtin("X11");
    });

    auto *server = shadow_server_new();
    if (!server) {
        d->state = State::Failed;
        d->lastError = CONTROL_INTERNAL;
        return false;
    }
    d->server = server;
    server->ext = d.get();

    const QByteArray configPath = d->config.configPath.toUtf8();
    server->ConfigPath = strdup(configPath.constData());
    server->ipcSocket = strdup("bind-address,127.0.0.1");
    server->port = static_cast<DWORD>(port);
    server->maxClientsConnected = static_cast<size_t>(qMax(1, config.maxClients));
    server->authentication = TRUE;
    server->ShowMouseCursor = TRUE;

    readIntSetting(server, FreeRDP_NlaSecurity, false);
    readIntSetting(server, FreeRDP_TlsSecurity, true);
    readIntSetting(server, FreeRDP_RdpSecurity, false);
    readIntSetting(server, FreeRDP_UseRdpSecurityLayer, false);
    readUIntSetting(server, FreeRDP_TlsSecLevel, 1);
    readIntSetting(server, FreeRDP_TcpKeepAlive, true);
    readUIntSetting(server, FreeRDP_TcpKeepAliveDelay, 5000);
    readUIntSetting(server, FreeRDP_TcpKeepAliveInterval, 1000);
    readUIntSetting(server, FreeRDP_TcpKeepAliveRetries, 3);

    // RQ1: RemoteFX keeps a 1080p static desktop under the 50% single-core
    // budget on Xvfb; AVC444/GFX costs more. B6 may revisit codec selection.
    readIntSetting(server, FreeRDP_SupportGraphicsPipeline, false);
    readIntSetting(server, FreeRDP_GfxH264, false);
    readIntSetting(server, FreeRDP_GfxAVC444, false);
    readIntSetting(server, FreeRDP_GfxAVC444v2, false);
    readIntSetting(server, FreeRDP_NSCodec, false);
    readIntSetting(server, FreeRDP_RemoteFxCodec, true);
    server->h264FrameRate = static_cast<UINT32>(qMax(1, config.fps));

    if (shadow_server_init(server) < 0) {
        WLOG << "phone control: shadow_server_init failed";
        d->state = State::Failed;
        d->lastError = CONTROL_INTERNAL;
        shadow_server_free(server);
        d->server = nullptr;
        return false;
    }

    if (server->subsystem) {
        const MONITOR_DEF &screen = server->subsystem->virtualScreen;
        const qint64 screenWidth = static_cast<qint64>(screen.right) - screen.left + 1;
        const qint64 screenHeight = static_cast<qint64>(screen.bottom) - screen.top + 1;
        if (screenWidth <= 0 || screenHeight <= 0) {
            d->state = State::Failed;
            d->lastError = CONTROL_NO_DISPLAY;
            shadow_server_uninit(server);
            shadow_server_free(server);
            d->server = nullptr;
            return false;
        }
        if (screenWidth > 2560 || screenHeight > 1440) {
            d->state = State::Failed;
            d->lastError = CONTROL_RESOLUTION_UNSUPPORTED;
            shadow_server_uninit(server);
            shadow_server_free(server);
            d->server = nullptr;
            return false;
        }

        server->subsystem->captureFrameRate = static_cast<UINT32>(qMax(1, config.fps));
        for (UINT32 i = 0; i < server->subsystem->numMonitors; ++i) {
            if (server->subsystem->monitors[i].flags == 1) {
                server->selectedMonitor = i;
                break;
            }
        }

        d->prevClientConnect = server->subsystem->ClientConnect;
        d->prevClientDisconnect = server->subsystem->ClientDisconnect;
        server->subsystem->Authenticate = &Impl::authenticate;
        server->subsystem->ClientConnect = &Impl::onClientConnect;
        server->subsystem->ClientDisconnect = &Impl::onClientDisconnect;
    }

    if (shadow_server_start(server) < 0) {
        WLOG << "phone control: shadow_server_start failed";
        d->state = State::Failed;
        d->lastError = CONTROL_INTERNAL;
        shadow_server_uninit(server);
        shadow_server_free(server);
        d->server = nullptr;
        return false;
    }

    d->port = port;
    d->fingerprint = computeCertificateFingerprint(server->CertificateFile);
    if (d->fingerprint.isEmpty()) {
        WLOG << "phone control: certificate fingerprint unavailable";
        d->state = State::Failed;
        d->lastError = CONTROL_INTERNAL;
        d->port = 0;
        shadow_server_stop(server);
        shadow_server_uninit(server);
        shadow_server_free(server);
        d->server = nullptr;
        return false;
    }

    d->state = State::Listening;
    DLOG << "phone control shadow listening on 127.0.0.1:" << port;
    Q_EMIT started();
    return true;
#endif
}

void FreeRdpShadowServer::stop()
{
#ifdef ENABLE_PHONE_CONTROL
    if (!d->server) {
        d->port = 0;
        d->fingerprint.clear();
        d->authAttempts.store(0);
        d->state = State::Idle;
        return;
    }

    d->state = State::Stopping;
    auto *server = d->server;
    d->server = nullptr;
    shadow_client_boardcast_quit(server, 0);
    shadow_server_stop(server);
    shadow_server_uninit(server);
    shadow_server_free(server);

#    ifdef __GLIBC__
    malloc_trim(0);
#    endif

    d->port = 0;
    d->fingerprint.clear();
    d->authAttempts.store(0);
    d->state = State::Idle;
    Q_EMIT stopped();
#else
    d->state = State::Idle;
#endif
}

RemoteControlServer::State FreeRdpShadowServer::state() const
{
    return d->state;
}

quint16 FreeRdpShadowServer::port() const
{
    return d->port;
}

QString FreeRdpShadowServer::certificateFingerprint() const
{
    return d->fingerprint;
}

ControlError FreeRdpShadowServer::lastError() const
{
    return d->lastError;
}

}   // namespace control
}   // namespace cooperation_core
