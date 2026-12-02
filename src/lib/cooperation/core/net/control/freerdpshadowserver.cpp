// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "freerdpshadowserver.h"

#include "common/log.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QStandardPaths>
#include <QTcpServer>
#include <QThread>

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

#    ifdef ENABLE_WAYLAND_SHADOW
#        include "wayland/waylandshadowsubsystem.h"
#    endif

#    ifdef __linux__
#        include <X11/Xlib.h>
#        include <X11/extensions/XTest.h>
#        include <X11/keysym.h>
#    endif
#endif

namespace cooperation_core {
namespace control {
namespace {

constexpr int kPortRangeBegin = 33900;
constexpr int kPortRangeEnd = 33999;
// A probe followed by a later bind is racy. Retry a few loopback ports when
// shadow_server_start fails, so a port taken in that window does not surface
// as CONTROL_INTERNAL.
constexpr int kPortAttempts = 8;

#ifdef ENABLE_PHONE_CONTROL
bool readIntSetting(rdpShadowServer *server, FreeRDP_Settings_Keys_Bool key, bool value)
{
    return freerdp_settings_set_bool(server->settings, key, value ? TRUE : FALSE) != FALSE;
}

bool readUIntSetting(rdpShadowServer *server, FreeRDP_Settings_Keys_UInt32 key, UINT32 value)
{
    return freerdp_settings_set_uint32(server->settings, key, value) != FALSE;
}

#    ifdef __linux__
/**
 * FreeRDP 3.22's X11 shadow subsystem ships a stub for RDP unicode keyboard
 * events ("not implemented"), so text committed by the phone IME (CJK,
 * accented characters) would never reach X11 applications. Type the code
 * point through XTest with a spare keycode whose keysym is set per character,
 * the same technique xdotool uses.
 *
 * The shadow calls this from its client input thread; the Xlib connection is
 * shared, so calls are serialized.
 */
bool injectUnicodeKey(UINT16 flags, UINT16 code)
{
    static std::once_flag initOnce;
    static std::mutex mutex;
    static Display *display = nullptr;
    static int spareKeycode = 0;

    // Surrogate halves and control characters have no keysym of their own.
    if (code == 0 || (code >= 0xD800 && code <= 0xDFFF))
        return false;

    std::call_once(initOnce, []() {
        XInitThreads();
        display = XOpenDisplay(nullptr);
        if (!display)
            return;

        int minKeycode = 0;
        int maxKeycode = 0;
        XDisplayKeycodes(display, &minKeycode, &maxKeycode);
        int perKeycode = 0;
        KeySym *mapping = XGetKeyboardMapping(display, static_cast<KeyCode>(minKeycode),
                                              maxKeycode - minKeycode + 1, &perKeycode);
        if (!mapping)
            return;

        // Highest keycode without a keysym: the server needs one free slot
        // for characters that are not on the current layout.
        for (int keycode = maxKeycode; keycode >= minKeycode && !spareKeycode; --keycode) {
            bool unused = true;
            for (int i = 0; i < perKeycode; ++i) {
                if (mapping[(keycode - minKeycode) * perKeycode + i] != NoSymbol) {
                    unused = false;
                    break;
                }
            }
            if (unused)
                spareKeycode = keycode;
        }
        XFree(mapping);
        if (!spareKeycode) {
            WLOG << "phone control: no spare X11 keycode for unicode input";
            XCloseDisplay(display);
            display = nullptr;
        }
    });

    std::lock_guard<std::mutex> lock(mutex);
    if (!display)
        return false;

    if (flags & KBD_FLAGS_RELEASE) {
        XTestGrabControl(display, True);
        XTestFakeKeyEvent(display, spareKeycode, False, CurrentTime);
        XTestGrabControl(display, False);
        XSync(display, False);
        // The key-up is matched by keycode; the character mapping is only
        // needed while the press is being translated.
        KeySym none = NoSymbol;
        XChangeKeyboardMapping(display, spareKeycode, 1, &none, 1);
        XSync(display, False);
        return true;
    }

    // X11 encodes Unicode code points as 0x01000000 | code point; Latin-1
    // characters keep the code point itself.
    KeySym keysym = ((code >= 0x20 && code <= 0x7E) || (code >= 0xA0 && code <= 0xFF))
            ? static_cast<KeySym>(code)
            : static_cast<KeySym>(0x01000000 | code);
    XChangeKeyboardMapping(display, spareKeycode, 1, &keysym, 1);
    XSync(display, False);
    XTestGrabControl(display, True);
    XTestFakeKeyEvent(display, spareKeycode, True, CurrentTime);
    XTestGrabControl(display, False);
    XFlush(display);
    return true;
}
#    endif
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
    bool waylandBackend { false };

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

#    ifdef __linux__
    static BOOL onUnicodeKeyboardEvent(rdpShadowSubsystem *subsystem, rdpShadowClient *client,
                                       UINT16 flags, UINT16 code)
    {
        (void)subsystem;
        (void)client;
        // Best effort: a character the X server rejects must not fail the
        // session.
        injectUnicodeKey(flags, code);
        return TRUE;
    }
#    endif
#endif
};

namespace {

#ifdef ENABLE_PHONE_CONTROL
QList<quint16> pickLoopbackPorts(quint16 requested)
{
    auto tryPort = [](quint16 port) {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, port))
            return false;
        probe.close();
        return true;
    };

    if (requested != 0)
        return tryPort(requested) ? QList<quint16> { requested } : QList<quint16> {};

    QList<quint16> ports;
    for (int port = kPortRangeBegin; port <= kPortRangeEnd; ++port) {
        if (tryPort(static_cast<quint16>(port)))
            ports.append(static_cast<quint16>(port));
    }
    return ports;
}
#endif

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
    if (!QGuiApplication::instance()) {
        if (reason)
            *reason = QStringLiteral("no QGuiApplication");
        return false;
    }

    const QString platform = QGuiApplication::platformName();
    if (platform == QStringLiteral("xcb")) {
        if (qEnvironmentVariableIsEmpty("DISPLAY")) {
            if (reason)
                *reason = QStringLiteral("no DISPLAY");
            return false;
        }
        return true;
    }

    if (platform == QStringLiteral("wayland") || platform.startsWith(QStringLiteral("wayland"))) {
#    ifdef ENABLE_WAYLAND_SHADOW
        if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
            if (reason)
                *reason = QStringLiteral("no WAYLAND_DISPLAY");
            return false;
        }
        return wayland::probe(reason);
#    else
        if (reason)
            *reason = QStringLiteral("Wayland shadow backend is not compiled in");
        return false;
#    endif
    }

    if (reason)
        *reason = QStringLiteral("unsupported platform: %1").arg(platform);
    return false;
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

    if (!QGuiApplication::instance()) {
        d->lastError = CONTROL_UNSUPPORTED;
        return false;
    }
    d->waylandBackend = QGuiApplication::platformName() != QStringLiteral("xcb");

    if (config.username.isEmpty() || config.password.isEmpty() || config.configPath.isEmpty()) {
        d->lastError = CONTROL_INTERNAL;
        return false;
    }

    if (config.screenSize.isValid()
        && (config.screenSize.width() > 2560 || config.screenSize.height() > 1440)) {
        d->lastError = CONTROL_RESOLUTION_UNSUPPORTED;
        return false;
    }

#ifndef ENABLE_PHONE_CONTROL
    d->lastError = CONTROL_UNSUPPORTED;
    return false;
#else
    const QList<quint16> ports = pickLoopbackPorts(config.port);
    if (ports.isEmpty()) {
        d->lastError = CONTROL_INTERNAL;
        WLOG << "phone control: no free loopback port";
        return false;
    }

    d->config = config;
    d->config.bindAddress = QStringLiteral("127.0.0.1");
    d->state = State::Starting;
    d->lastError = CONTROL_OK;

    if (d->waylandBackend) {
#ifdef ENABLE_WAYLAND_SHADOW
        shadow_subsystem_set_entry(&wayland::subsystemEntry);
#else
        shadow_subsystem_set_entry_builtin("X11");
#endif
    } else {
        shadow_subsystem_set_entry_builtin("X11");
    }

    bool shadowStarted = false;
    const int attempts = config.port != 0 ? 1 : qMin(kPortAttempts, ports.size());
    for (int attempt = 0; attempt < attempts; ++attempt) {
        bool retryable = false;
        if (startOnPort(ports.at(attempt), &retryable)) {
            shadowStarted = true;
            break;
        }
        if (!retryable)
            break;
        WLOG << "phone control: loopback port" << ports.at(attempt)
             << "taken between probe and bind, retrying";
    }

    if (!shadowStarted) {
        d->state = State::Failed;
        if (d->lastError == CONTROL_OK)
            d->lastError = CONTROL_INTERNAL;
        return false;
    }

    d->state = State::Listening;
    DLOG << "phone control shadow listening on 127.0.0.1:" << d->port;
    Q_EMIT started();
    return true;
#endif
}

bool FreeRdpShadowServer::startOnPort(quint16 port, bool *retryable)
{
#ifdef ENABLE_PHONE_CONTROL
    if (retryable)
        *retryable = false;

    auto *server = shadow_server_new();
    if (!server) {
        d->lastError = CONTROL_INTERNAL;
        return false;
    }
    d->server = server;
    server->ext = d.get();

    const QByteArray configPath = d->config.configPath.toUtf8();
    server->ConfigPath = strdup(configPath.constData());
    server->ipcSocket = strdup("bind-address,127.0.0.1");
    server->port = static_cast<DWORD>(port);
    server->maxClientsConnected = static_cast<size_t>(qMax(1, d->config.maxClients));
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
    server->h264FrameRate = static_cast<UINT32>(qMax(1, d->config.fps));

    if (shadow_server_init(server) < 0) {
        WLOG << "phone control: shadow_server_init failed";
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
            d->lastError = CONTROL_NO_DISPLAY;
            shadow_server_uninit(server);
            shadow_server_free(server);
            d->server = nullptr;
            return false;
        }
        if (screenWidth > 2560 || screenHeight > 1440) {
            d->lastError = CONTROL_RESOLUTION_UNSUPPORTED;
            shadow_server_uninit(server);
            shadow_server_free(server);
            d->server = nullptr;
            return false;
        }

        server->subsystem->captureFrameRate = static_cast<UINT32>(qMax(1, d->config.fps));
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
#    ifdef __linux__
        // The X11 shadow backend leaves unicode keyboard events unimplemented;
        // IME text from the phone is injected through XTest instead. The
        // Wayland subsystem uploads a keymap and handles Unicode itself.
        if (!d->waylandBackend)
            server->subsystem->UnicodeKeyboardEvent = &Impl::onUnicodeKeyboardEvent;
#    endif
    }

    if (shadow_server_start(server) < 0) {
        WLOG << "phone control: shadow_server_start failed on port" << port;
        // The port may have been taken between the probe and this bind, so the
        // caller may try another candidate. Other causes repeat and stay
        // bounded by kPortAttempts.
        if (retryable)
            *retryable = true;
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
        d->lastError = CONTROL_INTERNAL;
        d->port = 0;
        shadow_server_stop(server);
        shadow_server_uninit(server);
        shadow_server_free(server);
        d->server = nullptr;
        return false;
    }

    // FreeRDP creates the private key with the process umask (0664 on a shared
    // desktop); the shadow credential must stay owner-only (SEC-07).
    if (server->PrivateKeyFile
        && !QFile::setPermissions(QString::fromUtf8(server->PrivateKeyFile),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        WLOG << "phone control: failed to restrict shadow key permissions";
    }

    return true;
#else
    Q_UNUSED(port)
    Q_UNUSED(retryable)
    d->lastError = CONTROL_UNSUPPORTED;
    return false;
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

    // shadow_server_stop() signals the server thread and waits until every
    // client has removed itself from server->clients. That list entry is
    // dropped early in shadow_client_context_free(), before the client thread
    // finishes releasing its multiclient subscriber/encoder. Freeing the
    // subsystem immediately afterwards races with that tail and crashes inside
    // shadow_multiclient_release_subscriber (observed on the real cast-window
    // switch-back). Give the client thread a short grace period first.
    shadow_server_stop(server);

    int graceMs = 200;
    bool hasOverride = false;
    const int override = qEnvironmentVariableIntValue("COO_CONTROL_STOP_GRACE_MS", &hasOverride);
    if (hasOverride && override >= 0)
        graceMs = override;
    if (graceMs > 0)
        QThread::msleep(static_cast<unsigned long>(graceMs));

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
