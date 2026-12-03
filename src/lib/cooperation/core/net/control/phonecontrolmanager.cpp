// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "phonecontrolmanager.h"

#include "controlconfirmdialog.h"
#ifdef __linux__
#include "net/linux/noticeutil.h"
#else
#include "controlstatuswindow.h"
#endif
#include "freerdpshadowserver.h"

#include "common/log.h"
#include "configs/settings/configmanager.h"
#include "global_defines.h"
#include "net/networkutil.h"

#include <QApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QScreen>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtMath>

#include <cstring>

namespace cooperation_core {
namespace control {
namespace {

constexpr int kConfirmTimeoutMs = 60 * 1000;
constexpr int kClientConnectTimeoutMs = 5 * 1000;
constexpr int kReconnectTimeoutMs = 10 * 1000;
constexpr int kProjectionStashTimeoutMs = 5 * 1000;

QString randomHex(int bytes)
{
    QByteArray raw(bytes, 0);
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < bytes; i += 4) {
        const quint32 value = rng->generate();
        const int remain = qMin(4, bytes - i);
        std::memcpy(raw.data() + i, &value, static_cast<size_t>(remain));
    }
    return QString::fromLatin1(raw.toHex());
}

}   // namespace

PhoneControlManager::PhoneControlManager(QObject *parent)
    : QObject(parent)
{
#ifdef __linux__
    notice_ = new NoticeUtil(this);
    connect(notice_, &NoticeUtil::ActionInvoked, this, [this](const QString &action) {
        if (action == QStringLiteral("disconnect"))
            requestLocalStop();
    });
#endif
}

PhoneControlManager::~PhoneControlManager()
{
    // Do not touch NetworkUtil here: this singleton can be destroyed after
    // the network layer at process exit. The tunnel manager owns its own
    // teardown; only stop the local backend and close UI.
    stopTimer(confirmTimer_);
    stopTimer(clientTimer_);
    stopTimer(reconnectTimer_);
    stopTimer(projectionTimer_);
    closeConfirm();
    closeStatus();
    if (server_)
        server_->stop();
}

PhoneControlManager *PhoneControlManager::instance()
{
    static PhoneControlManager manager;
    return &manager;
}

std::string PhoneControlManager::handleSyncMessage(int mask, const std::string &json)
{
    ControlMessage message;
    ControlError error = CONTROL_PROTOCOL_ERROR;
    const bool ok = parseAndValidate(json, mask, &message, &error);

    ControlMessage response;
    response.flag = 22;   // DO_DONE
    response.error = ok ? CONTROL_OK : error;
    response.controlId = message.controlId;

    if (mask == APPLY_CONTROL) {
        // Version/tunnel rejection is delivered asynchronously through 206;
        // the synchronous response only means "the request was accepted for
        // processing". A bad envelope/controlId is a synchronous protocol error.
        const bool accepted = ok || error == CONTROL_UNSUPPORTED
                || error == CONTROL_TUNNEL_UNAVAILABLE;
        response.flag = accepted ? 20 : 22;   // DO_WAIT / DO_DONE
        if (accepted)
            response.error = CONTROL_OK;
    }
    return response.as_json();
}

void PhoneControlManager::setCasting(bool casting)
{
    if (state_ == State::Starting || state_ == State::Controlling
        || state_ == State::ReconnectWait || state_ == State::Pending) {
        casting_ = casting;
        return;
    }

    casting_ = casting;
    state_ = casting ? State::Casting : State::Idle;
}

bool PhoneControlManager::isControlling() const
{
    return state_ == State::Starting || state_ == State::Controlling
            || state_ == State::ReconnectWait;
}

bool PhoneControlManager::controlEnabled() const
{
    const QVariant value = ConfigManager::instance()->appAttribute(
            AppSettings::GenericGroup, QString::fromLatin1(AppSettings::PhoneControlEnabled));
    return value.isValid() ? value.toBool() : true;
}

QSize PhoneControlManager::nativeScreenSize() const
{
    QScreen *screen = QGuiApplication::primaryScreen();
    if (!screen)
        return {};
    const QSize logical = screen->geometry().size();
    const qreal ratio = screen->devicePixelRatio();
    return QSize(qRound(logical.width() * ratio), qRound(logical.height() * ratio));
}

bool PhoneControlManager::tokenValid() const
{
    return !username_.isEmpty() && !password_.isEmpty()
            && QDateTime::currentMSecsSinceEpoch() < expiresAt_;
}

QString PhoneControlManager::makeUsername()
{
    return QStringLiteral("coo-") + randomHex(4);
}

QString PhoneControlManager::makePassword()
{
    QByteArray raw(24, 0);
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < raw.size(); i += 4) {
        const quint32 value = rng->generate();
        const int remain = qMin(4, raw.size() - i);
        std::memcpy(raw.data() + i, &value, static_cast<size_t>(remain));
    }
    return QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding
                                            | QByteArray::OmitTrailingEquals));
}

void PhoneControlManager::onApplyControl(const QString &peerIp, const QByteArray &json)
{
    ControlMessage message;
    ControlError error = CONTROL_PROTOCOL_ERROR;
    if (!parseAndValidate(json.toStdString(), APPLY_CONTROL, &message, &error)) {
        WLOG << "phone control: invalid APPLY_CONTROL:" << errorName(error);
        if ((error == CONTROL_UNSUPPORTED || error == CONTROL_TUNNEL_UNAVAILABLE)
            && !message.controlId.empty()) {
            // 206 is the single result path for these two semantic rejections.
            const QString peer = message.selfIp.empty()
                    ? NetworkUtil::instance()->getConfirmTargetAddress()
                    : QString::fromStdString(message.selfIp);
            if (!peer.isEmpty()) {
                sendResultForPeer(peer, QString::fromStdString(message.controlId), false,
                                  error, errorName(error));
            }
        }
        // A bad controlId has no safe 206 target; the sync response is final.
        return;
    }

    // The session ext callback does not carry the socket address, so the
    // authenticated session target recorded at scan/share time is the peer
    // identity we can compare against.
    QString sessionPeer = peerIp;
    if (sessionPeer.isEmpty())
        sessionPeer = NetworkUtil::instance()->getConfirmTargetAddress();

    QString peer = sessionPeer;
    if (peer.isEmpty())
        peer = QString::fromStdString(message.selfIp);
    if (peer.isEmpty()) {
        WLOG << "phone control: APPLY_CONTROL without peer address";
        return;
    }
    if (!message.selfIp.empty() && !sessionPeer.isEmpty()
        && QString::fromStdString(message.selfIp) != sessionPeer) {
        WLOG << "phone control: selfIp mismatch, session peer:" << sessionPeer.toStdString();
        sendResultForPeer(sessionPeer, QString::fromStdString(message.controlId), false,
                          CONTROL_PROTOCOL_ERROR, QStringLiteral("self_ip_mismatch"));
        return;
    }

    if (state_ != State::Idle && state_ != State::Casting) {
        if (message.controlId == controlId_ && tokenValid()
            && (state_ == State::Starting || state_ == State::Controlling
                || state_ == State::ReconnectWait)) {
            DLOG << "phone control: duplicate request, resend 206:" << controlId_.toStdString();
            sendResult(true, CONTROL_OK);
            return;
        }
        if (state_ == State::Pending && message.controlId == controlId_)
            return;
        sendResultForPeer(peer, QString::fromStdString(message.controlId), false, CONTROL_ALREADY_ACTIVE,
                          QStringLiteral("already_active"));
        return;
    }

    if (!controlEnabled()) {
        sendResultForPeer(peer, QString::fromStdString(message.controlId), false, CONTROL_DISABLED,
                          QStringLiteral("disabled"));
        return;
    }

    QString reason;
    if (!FreeRdpShadowServer::backendAvailable(&reason)) {
        sendResultForPeer(peer, QString::fromStdString(message.controlId), false,
                          reason.contains(QStringLiteral("DISPLAY"))
                                  ? CONTROL_NO_DISPLAY
                                  : CONTROL_UNSUPPORTED,
                          reason);
        return;
    }

    const QSize size = nativeScreenSize();
    if (size.isValid() && (size.width() > 2560 || size.height() > 1440)) {
        sendResultForPeer(peer, QString::fromStdString(message.controlId), false,
                          CONTROL_RESOLUTION_UNSUPPORTED, QStringLiteral("resolution"));
        return;
    }

    peerIp_ = peer;
    controlId_ = QString::fromStdString(message.controlId);
    deviceName_ = QString::fromStdString(message.nick);
    if (deviceName_.isEmpty())
        deviceName_ = peerIp_;

    if (message.flag == 12 && grantedInSession_) {   // ASK_QUIET after first grant
        state_ = State::Starting;
        startControl();
    } else {
        state_ = State::Pending;
        showConfirm();
    }
}

void PhoneControlManager::showConfirm()
{
    closeConfirm();
    const QString autoConfirm = qEnvironmentVariable("COO_CONTROL_AUTO_CONFIRM");
    if (autoConfirm == QStringLiteral("1")) {
        QTimer::singleShot(0, this, [this] { startControl(); });
        return;
    }
    if (autoConfirm == QStringLiteral("0")) {
        QTimer::singleShot(0, this, [this] { rejectControl(CONTROL_REJECTED); });
        return;
    }

    // Parent the dialog to the application window so Wayland compositors
    // (Treeland included) place the transient dialog over it instead of
    // leaving it at a compositor-chosen position.
    confirmDialog_ = new ControlConfirmDialog(deviceName_, QApplication::activeWindow());
    connect(confirmDialog_, &ControlConfirmDialog::accepted, this, [this] {
        startControl();
    });
    connect(confirmDialog_, &ControlConfirmDialog::rejected, this, [this] {
        if (state_ == State::Pending)
            rejectControl(CONTROL_REJECTED);
    });
    connect(confirmDialog_, &ControlConfirmDialog::timedOut, this, [this] {
        if (state_ == State::Pending)
            rejectControl(CONTROL_TIMEOUT);
    });
    confirmDialog_->startTimeout(kConfirmTimeoutMs);
    confirmDialog_->show();
}

void PhoneControlManager::closeConfirm()
{
    if (!confirmDialog_)
        return;
    auto *dialog = confirmDialog_;
    confirmDialog_ = nullptr;
    dialog->deleteLater();
}

void PhoneControlManager::startControl()
{
    if (state_ != State::Pending && state_ != State::Starting)
        return;
    if (state_ == State::Starting && server_
        && server_->state() != RemoteControlServer::State::Idle) {
        return;   // duplicate acceptance signal
    }

    closeConfirm();
    state_ = State::Starting;
    resultSent_ = false;
    grantedInSession_ = true;
    username_ = makeUsername();
    password_ = makePassword();
    expiresAt_ = QDateTime::currentMSecsSinceEpoch() + kTokenTtlSeconds * 1000LL;

    if (!server_) {
        server_ = new FreeRdpShadowServer(this);
        connect(server_, &RemoteControlServer::clientConnected,
                this, &PhoneControlManager::handleServerClientConnected);
        connect(server_, &RemoteControlServer::clientDisconnected,
                this, &PhoneControlManager::handleServerClientDisconnected);
        connect(server_, &RemoteControlServer::authFailed,
                this, &PhoneControlManager::handleServerAuthFailed);
        connect(server_, &RemoteControlServer::failed,
                this, &PhoneControlManager::handleServerFailed);
    }

    RemoteControlServer::Config config;
    config.port = 0;
    config.username = username_;
    config.password = password_;
    config.configPath = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    config.maxClients = 1;
    config.fps = kDefaultFps;
    config.screenSize = nativeScreenSize();
    config.expiresAt = expiresAt_;

    if (!server_->start(config)) {
        const ControlError error = server_->lastError() == CONTROL_OK
                ? CONTROL_INTERNAL
                : server_->lastError();
        WLOG << "phone control: shadow start failed:" << errorName(error);
        sendResult(false, error, errorName(error));
        resetToIdle();
        return;
    }

    NetworkUtil *network = NetworkUtil::instance();
    const QString currentPeer = network->tunnelPeer();
    if (currentPeer.isEmpty()) {
        network->setTunnelPeer(peerIp_);
    } else if (currentPeer != peerIp_) {
        server_->stop();
        sendResult(false, CONTROL_BUSY, QStringLiteral("tunnel_peer_busy"));
        resetToIdle();
        return;
    }

    if (!network->registerTunnelService(QString::fromLatin1(kRdpServiceId), server_->port())) {
        server_->stop();
        sendResult(false, CONTROL_TUNNEL_UNAVAILABLE, QStringLiteral("tunnel_register_failed"));
        resetToIdle();
        return;
    }

    resultSent_ = true;
    sendResult(true, CONTROL_OK);
    scheduleTimer(clientTimer_, kClientConnectTimeoutMs, "clientTimeout");
    DLOG << "phone control: 206 accepted, controlId:" << controlId_.toStdString()
         << "port:" << server_->port();
}

void PhoneControlManager::rejectControl(ControlError error)
{
    closeConfirm();
    if (!resultSent_ && !controlId_.isEmpty() && !peerIp_.isEmpty())
        sendResult(false, error, errorName(error));
    resetToIdle();
}

void PhoneControlManager::stopControl(bool notifyPeer, const QString &reason,
                                      ControlError error, const QString &stage)
{
    if (state_ == State::Idle && !server_)
        return;

    state_ = State::Stopping;
    stopTimer(confirmTimer_);
    stopTimer(clientTimer_);
    stopTimer(reconnectTimer_);
    closeConfirm();
    closeStatus();

    // Withdraw the tunnel service before stopping shadow so the phone cannot
    // open a new stream while the server is tearing down.
    if (!controlId_.isEmpty() && !peerIp_.isEmpty())
        NetworkUtil::instance()->unregisterTunnelService(QString::fromLatin1(kRdpServiceId));
    if (server_) {
        server_->stop();
    }

    if (notifyPeer && !controlId_.isEmpty() && !peerIp_.isEmpty()) {
        if (!reason.isEmpty())
            sendStop(reason);
        else
            sendCancel(error, stage);
    }

    resetToIdle();
}

void PhoneControlManager::resetToIdle()
{
    const bool wasControl = state_ != State::Idle && state_ != State::Casting;
    controlId_.clear();
    peerIp_.clear();
    deviceName_.clear();
    username_.clear();
    password_.clear();
    expiresAt_ = 0;
    resultSent_ = false;
    state_ = casting_ ? State::Casting : State::Idle;
    if (wasControl && projectionPending_)
        flushProjection();
}

void PhoneControlManager::sendResult(bool accept, ControlError error, const QString &detail)
{
    ControlMessage message;
    message.flag = accept ? 30 : 32;
    message.controlId = controlId_.toStdString();
    message.error = error;
    if (accept) {
        message.service = kRdpServiceId;
        message.username = username_.toStdString();
        message.password = password_.toStdString();
        message.certFingerprint = server_ ? server_->certificateFingerprint().toStdString()
                                          : std::string();
        message.width = nativeScreenSize().width();
        message.height = nativeScreenSize().height();
        message.fps = kDefaultFps;
        message.expiresAt = expiresAt_;
    } else {
        message.detail = detail.toStdString();
    }
    Q_EMIT sendMessage(peerIp_, APPLY_CONTROL_RESULT, QString::fromStdString(message.as_json()));
}

void PhoneControlManager::sendResultForPeer(const QString &peer, const QString &controlId,
                                            bool accept, ControlError error,
                                            const QString &detail)
{
    // Rejections for requests that never became the active control still need
    // the target/controlId from the incoming message.
    const QString savedPeer = peerIp_;
    const QString savedId = controlId_;
    peerIp_ = peer;
    controlId_ = controlId;
    sendResult(accept, error, detail);
    peerIp_ = savedPeer;
    controlId_ = savedId;
}

void PhoneControlManager::sendCancel(ControlError error, const QString &stage)
{
    ControlMessage message;
    message.flag = 12;
    message.controlId = controlId_.toStdString();
    message.error = error;
    message.stage = stage.isEmpty() ? "active" : stage.toStdString();
    Q_EMIT sendMessage(peerIp_, APPLY_CONTROL_CANCELED, QString::fromStdString(message.as_json()));
}

void PhoneControlManager::sendStop(const QString &reason)
{
    ControlMessage message;
    message.flag = 12;
    message.controlId = controlId_.toStdString();
    message.reason = reason.toStdString();
    Q_EMIT sendMessage(peerIp_, APPLY_CONTROL_STOP, QString::fromStdString(message.as_json()));
}

void PhoneControlManager::onControlResult(const QString &peerIp, const QByteArray &json)
{
    Q_UNUSED(peerIp)
    Q_UNUSED(json)
    // The PC is the sender of 206; a result arriving here is a stale peer.
}

void PhoneControlManager::onControlStop(const QString &peerIp, const QByteArray &json)
{
    ControlMessage message;
    if (!parseAndValidate(json.toStdString(), APPLY_CONTROL_STOP, &message))
        return;
    if (message.controlId != controlId_.toStdString())
        return;
    Q_UNUSED(peerIp)
    stopControl(false, QString(), CONTROL_OK, QString());
}

void PhoneControlManager::onControlCanceled(const QString &peerIp, const QByteArray &json)
{
    ControlMessage message;
    if (!parseAndValidate(json.toStdString(), APPLY_CONTROL_CANCELED, &message))
        return;
    if (message.controlId != controlId_.toStdString())
        return;
    Q_UNUSED(peerIp)
    const QString error = QString::fromLatin1(errorName(static_cast<ControlError>(message.error)));
    WLOG << "phone control: canceled by phone:" << error.toStdString();
    stopControl(false, QString(), static_cast<ControlError>(message.error),
                QString::fromStdString(message.stage));
}

void PhoneControlManager::onPeerDisconnected(const QString &peerIp)
{
    Q_UNUSED(peerIp)
    // The session is gone: a stashed 201 can no longer be served.
    clearProjection();
    stopControl(false, QString(), CONTROL_SESSION_LOST, QStringLiteral("active"));
    grantedInSession_ = false;
    casting_ = false;
    state_ = State::Idle;
}

void PhoneControlManager::onProjectionRequest(const QString &selfIp, int flag)
{
    switch (state_) {
    case State::Controlling:
    case State::ReconnectWait:
        // The phone is switching back. Its 207/208 may still be queued behind
        // this 201, so wait for the control teardown before opening the cast
        // window (state-machine.md 3.1, at most 5 s).
        stashProjection(selfIp, flag);
        DLOG << "phone control: 201 deferred until control stops";
        return;
    case State::Pending:
    case State::Starting: {
        // A cast request before the RDP client is up means the phone gave up
        // control: answer 208 CANCELED, clean up, then process the 201.
        const QString stage = state_ == State::Pending ? QStringLiteral("apply")
                                                       : QStringLiteral("starting");
        stashProjection(selfIp, flag);
        stopControl(true, QString(), CONTROL_CANCELED, stage);
        return;
    }
    case State::Stopping:
        stashProjection(selfIp, flag);
        return;
    case State::Idle:
    case State::Casting:
        break;
    }

    Q_EMIT projectionRequestReady(flag, selfIp);
}

void PhoneControlManager::stashProjection(const QString &selfIp, int flag)
{
    projectionPending_ = true;
    projectionSelfIp_ = selfIp;
    projectionFlag_ = flag;

    // Keep the budget measured from the first 201; a retransmission must not
    // extend the window indefinitely.
    if (projectionTimer_)
        return;

    int timeout = kProjectionStashTimeoutMs;
    bool ok = false;
    const int override = qEnvironmentVariableIntValue("COO_CONTROL_PROJECTION_STASH_MS", &ok);
    if (ok && override > 0)
        timeout = override;

    projectionTimer_ = new QTimer(this);
    projectionTimer_->setSingleShot(true);
    connect(projectionTimer_, &QTimer::timeout, this, [this] {
        if (!projectionPending_)
            return;
        if (state_ == State::Controlling || state_ == State::ReconnectWait) {
            // No 207/208 arrived: drop control locally so reopening the cast
            // window cannot create a mirror loop.
            WLOG << "phone control: 201 stash timed out, stopping control";
            stopControl(false, QString(), CONTROL_CANCELED, QStringLiteral("active"));
        } else if (state_ == State::Stopping) {
            flushProjection();
        }
    });
    projectionTimer_->start(timeout);
}

void PhoneControlManager::flushProjection()
{
    if (!projectionPending_)
        return;

    projectionPending_ = false;
    stopTimer(projectionTimer_);
    const QString selfIp = projectionSelfIp_;
    const int flag = projectionFlag_;
    projectionSelfIp_.clear();
    projectionFlag_ = 10;
    Q_EMIT projectionRequestReady(flag, selfIp);
}

void PhoneControlManager::clearProjection()
{
    projectionPending_ = false;
    projectionSelfIp_.clear();
    projectionFlag_ = 10;
    stopTimer(projectionTimer_);
}

void PhoneControlManager::handleServerClientConnected(const QString &username)
{
    Q_UNUSED(username)
    if (state_ != State::Starting && state_ != State::Controlling
        && state_ != State::ReconnectWait) {
        return;
    }

    stopTimer(clientTimer_);
    stopTimer(reconnectTimer_);
    state_ = State::Controlling;
    grantedInSession_ = true;
    casting_ = false;
    Q_EMIT castWindowCloseRequested();
    showStatus();
}

void PhoneControlManager::handleServerClientDisconnected()
{
    if (state_ == State::Controlling) {
        state_ = State::ReconnectWait;
        scheduleTimer(reconnectTimer_, kReconnectTimeoutMs, "reconnectTimeout");
        DLOG << "phone control: client disconnected, waiting for reconnect";
    }
}

void PhoneControlManager::handleServerAuthFailed()
{
    if (state_ == State::Idle || state_ == State::Casting)
        return;
    WLOG << "phone control: authentication failed";
    stopControl(true, QString(), CONTROL_AUTH_FAILED,
                state_ == State::Controlling ? QStringLiteral("active")
                                             : QStringLiteral("connecting"));
}

void PhoneControlManager::handleServerFailed(int error, const QString &detail)
{
    if (state_ == State::Idle || state_ == State::Casting)
        return;
    WLOG << "phone control: backend failed:" << error << detail.toStdString();
    if (!resultSent_)
        sendResult(false, static_cast<ControlError>(error), errorName(static_cast<ControlError>(error)));
    else
        sendCancel(static_cast<ControlError>(error), QStringLiteral("active"));
    stopControl(false, QString(), static_cast<ControlError>(error), QStringLiteral("active"));
}

void PhoneControlManager::requestLocalStop()
{
    if (state_ == State::Controlling || state_ == State::ReconnectWait
        || state_ == State::Starting) {
        stopControl(true, QStringLiteral("user"), CONTROL_OK, QString());
    }
}

void PhoneControlManager::showStatus()
{
#ifdef __linux__
    if (!notice_)
        notice_ = new NoticeUtil(this);
    // Reconnecting can report the client again; keep one system notification
    // for the control session instead of stacking bubbles.
    notice_->closeNotification();
    const QStringList actions { QStringLiteral("disconnect"), tr("Disconnect") };
    notice_->notifyMessage(
            tr("Phone control"),
            tr("“%1” is controlling this computer.\nKeyboard and mouse input is shared.")
                    .arg(deviceName_),
            actions, QVariantMap(), 0);
#else
    if (statusWindow_)
        return;
    statusWindow_ = new ControlStatusWindow(deviceName_);
    connect(statusWindow_, &ControlStatusWindow::disconnectRequested,
            this, &PhoneControlManager::requestLocalStop);
    connect(statusWindow_, &QObject::destroyed, this, [this] { statusWindow_ = nullptr; });
    statusWindow_->show();
#endif
    Q_EMIT statusWindowShowRequested(deviceName_);
}

void PhoneControlManager::closeStatus()
{
#ifdef __linux__
    if (!notice_)
        return;
    notice_->closeNotification();
#else
    if (!statusWindow_)
        return;
    auto *window = statusWindow_;
    statusWindow_ = nullptr;
    window->close();
    window->deleteLater();
#endif
    Q_EMIT statusWindowCloseRequested();
}

void PhoneControlManager::scheduleTimer(QTimer *&timer, int milliseconds, const char *member)
{
    stopTimer(timer);
    timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, member] {
        if (std::strcmp(member, "clientTimeout") == 0) {
            sendCancel(CONTROL_TIMEOUT, QStringLiteral("connecting"));
            stopControl(false, QString(), CONTROL_TIMEOUT, QStringLiteral("connecting"));
        } else if (std::strcmp(member, "reconnectTimeout") == 0) {
            sendCancel(CONTROL_SESSION_LOST, QStringLiteral("active"));
            stopControl(false, QString(), CONTROL_SESSION_LOST, QStringLiteral("active"));
        }
    });
    timer->start(milliseconds);
}

void PhoneControlManager::stopTimer(QTimer *&timer)
{
    if (!timer)
        return;
    timer->stop();
    timer->deleteLater();
    timer = nullptr;
}

}   // namespace control
}   // namespace cooperation_core
