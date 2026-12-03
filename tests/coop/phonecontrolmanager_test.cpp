// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lib/cooperation/core/net/control/freerdpshadowserver.h"
#include "lib/cooperation/core/net/control/phonecontrolmanager.h"
#include "lib/cooperation/core/net/helper/phonehelper.h"
#include "lib/cooperation/core/global_defines.h"
#include "configs/settings/configmanager.h"
#ifdef __linux__
#include "lib/cooperation/core/net/linux/noticeutil.h"
#endif

#include <gtest/gtest.h>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QCoreApplication>
#include <QTest>

using namespace cooperation_core::control;
using cooperation_core::PhoneHelper;

namespace {

constexpr char kId[] = "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40";

QString control205(int version = 1, bool tunnel = true, const QString &id = kId,
                   int flag = 10, const QString &selfIp = "192.168.1.23")
{
    return QStringLiteral("{\"v\":%1,\"flag\":%2,\"controlId\":\"%3\","
                          "\"nick\":\"Xiaomi 14\",\"selfIp\":\"%4\","
                          "\"selfPort\":0,\"fingerprint\":\"\",\"tunnel\":%5}")
            .arg(version)
            .arg(flag)
            .arg(id, selfIp, tunnel ? "true" : "false");
}

QJsonObject toJson(const std::string &json)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
}

}   // namespace

class PhoneControlManagerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        manager = PhoneControlManager::instance();
        manager->onPeerDisconnected(QString());
        // projectionRequestReady is queued to PhoneHelper; a mobile left over
        // from another test would open its modal confirmation dialog inside
        // this suite's event loops.
        PhoneHelper::instance()->onDisconnect(nullptr);
        qunsetenv("COO_CONTROL_AUTO_CONFIRM");
        qunsetenv("COO_CONTROL_PROJECTION_STASH_MS");
        ConfigManager::instance()->setAppAttribute(
                AppSettings::GenericGroup,
                AppSettings::PhoneControlEnabled, true);
    }

    void TearDown() override
    {
        manager->onPeerDisconnected(QString());
        PhoneHelper::instance()->onDisconnect(nullptr);
        qunsetenv("COO_CONTROL_AUTO_CONFIRM");
        qunsetenv("COO_CONTROL_PROJECTION_STASH_MS");
        ConfigManager::instance()->setAppAttribute(
                AppSettings::GenericGroup,
                AppSettings::PhoneControlEnabled, true);
    }

    PhoneControlManager *manager { nullptr };
};

TEST_F(PhoneControlManagerTest, Sync205ValidReturnsWait)
{
    const QJsonObject res = toJson(PhoneControlManager::handleSyncMessage(
            APPLY_CONTROL, control205().toStdString()));
    EXPECT_EQ(res.value("v").toInt(), 1);
    EXPECT_EQ(res.value("flag").toInt(), 20);
}

TEST_F(PhoneControlManagerTest, Sync205MalformedReturnsProtocolError)
{
    const QJsonObject res = toJson(PhoneControlManager::handleSyncMessage(
            APPLY_CONTROL, control205(1, true, "bad-id").toStdString()));
    EXPECT_EQ(res.value("flag").toInt(), 22);
    EXPECT_EQ(res.value("error").toInt(), static_cast<int>(CONTROL_PROTOCOL_ERROR));
}

TEST_F(PhoneControlManagerTest, Sync205UnsupportedVersionReturnsWait)
{
    const QJsonObject res = toJson(PhoneControlManager::handleSyncMessage(
            APPLY_CONTROL, control205(2).toStdString()));
    EXPECT_EQ(res.value("flag").toInt(), 20);
    EXPECT_EQ(res.value("error").toInt(), static_cast<int>(CONTROL_OK));
}

TEST_F(PhoneControlManagerTest, Sync206ReturnsDone)
{
    const std::string json = std::string("{\"v\":1,\"flag\":32,\"controlId\":\"") + kId
            + "\",\"error\":2}";
    const QJsonObject res = toJson(PhoneControlManager::handleSyncMessage(
            APPLY_CONTROL_RESULT, json));
    EXPECT_EQ(res.value("flag").toInt(), 22);
}

TEST_F(PhoneControlManagerTest, UnsupportedVersionSends206)
{
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205(2).toUtf8());
    ASSERT_EQ(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    EXPECT_EQ(args.at(0).toString(), QStringLiteral("192.168.1.23"));
    EXPECT_EQ(args.at(1).toInt(), APPLY_CONTROL_RESULT);
    const QJsonObject res = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(res.value("flag").toInt(), 32);
    EXPECT_EQ(res.value("error").toInt(), static_cast<int>(CONTROL_UNSUPPORTED));
}

TEST_F(PhoneControlManagerTest, TunnelFalseSends206)
{
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205(1, false).toUtf8());
    ASSERT_EQ(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    const QJsonObject res = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(res.value("flag").toInt(), 32);
    EXPECT_EQ(res.value("error").toInt(), static_cast<int>(CONTROL_TUNNEL_UNAVAILABLE));
}

TEST_F(PhoneControlManagerTest, InvalidControlIdDoesNotSend206)
{
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205(1, true, "bad-id").toUtf8());
    EXPECT_EQ(spy.count(), 0);
}

TEST_F(PhoneControlManagerTest, ValidRequestWithoutBackendRejects206)
{
    qputenv("COO_CONTROL_AUTO_CONFIRM", "0");
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205().toUtf8());
    QCoreApplication::processEvents();
    ASSERT_EQ(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    EXPECT_EQ(args.at(1).toInt(), APPLY_CONTROL_RESULT);
    const QJsonObject res = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(res.value("flag").toInt(), 32);
    EXPECT_NE(res.value("error").toInt(), static_cast<int>(CONTROL_OK));
    // The phone needs a machine-readable reason to show why control is
    // unavailable (no DISPLAY, no Wayland seat, missing virtual pointer, ...).
    EXPECT_FALSE(res.value("detail").toString().isEmpty());
}

TEST_F(PhoneControlManagerTest, AcceptPathPublishesComplete206)
{
    if (qEnvironmentVariableIsEmpty("COO_TEST_FREERDP"))
        GTEST_SKIP() << "set COO_TEST_FREERDP=1 to run the shadow accept path";
    QString reason;
    if (!FreeRdpShadowServer::backendAvailable(&reason))
        GTEST_SKIP() << "FreeRDP shadow unavailable: " << reason.toStdString();

    qputenv("COO_CONTROL_AUTO_CONFIRM", "1");
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205(1, true, kId, 10, "127.0.0.1").toUtf8());
    for (int i = 0; i < 100 && spy.isEmpty(); ++i)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

    ASSERT_EQ(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    EXPECT_EQ(args.at(0).toString(), QStringLiteral("127.0.0.1"));
    EXPECT_EQ(args.at(1).toInt(), APPLY_CONTROL_RESULT);
    const QJsonObject res = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(res.value("flag").toInt(), 30);
    EXPECT_EQ(res.value("controlId").toString(), QString::fromLatin1(kId));
    EXPECT_EQ(res.value("service").toString(), QStringLiteral("rdp"));
    EXPECT_EQ(res.value("username").toString().size(), 12);
    EXPECT_EQ(res.value("password").toString().size(), 32);
    EXPECT_TRUE(isValidFingerprint(res.value("certFingerprint").toString().toStdString()));
    EXPECT_GT(res.value("width").toInt(), 0);
    EXPECT_LE(res.value("width").toInt(), 2560);
    EXPECT_GT(res.value("height").toInt(), 0);
    EXPECT_LE(res.value("height").toInt(), 1440);
    EXPECT_GT(res.value("expiresAt").toVariant().toLongLong(),
              QDateTime::currentMSecsSinceEpoch());

    // Same controlId is idempotent: resend the existing 206, do not restart
    // the backend or rotate credentials.
    manager->onApplyControl(QString(), control205(1, true, kId, 12, "127.0.0.1").toUtf8());
    QCoreApplication::processEvents();
    ASSERT_EQ(spy.count(), 1);
    const QJsonObject duplicate = toJson(spy.takeFirst().at(2).toString().toStdString());
    EXPECT_EQ(duplicate.value("username").toString(), res.value("username").toString());
    EXPECT_EQ(duplicate.value("password").toString(), res.value("password").toString());
    EXPECT_EQ(duplicate.value("certFingerprint").toString(), res.value("certFingerprint").toString());

    const QString stopJson = QStringLiteral(
            "{\"v\":1,\"flag\":12,\"controlId\":\"%1\",\"reason\":\"switch_back\"}").arg(kId);
    manager->onControlStop(QStringLiteral("127.0.0.1"), stopJson.toUtf8());
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    EXPECT_TRUE(spy.isEmpty());
}

TEST_F(PhoneControlManagerTest, DisabledSettingRejectsWithoutStarting)
{
    using namespace cooperation_core;
    ConfigManager::instance()->setAppAttribute(AppSettings::GenericGroup,
                                               AppSettings::PhoneControlEnabled, false);
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);
    manager->onApplyControl(QString(), control205().toUtf8());
    ASSERT_EQ(spy.count(), 1);
    const QList<QVariant> args = spy.takeFirst();
    const QJsonObject res = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(res.value("flag").toInt(), 32);
    EXPECT_EQ(res.value("error").toInt(), static_cast<int>(CONTROL_DISABLED));
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    ConfigManager::instance()->setAppAttribute(AppSettings::GenericGroup,
                                               AppSettings::PhoneControlEnabled, true);
}

TEST_F(PhoneControlManagerTest, CastingStateIsIndependentOfControlState)
{
    manager->setCasting(true);
    EXPECT_TRUE(manager->isCasting());
    manager->setCasting(false);
    EXPECT_FALSE(manager->isCasting());
    EXPECT_FALSE(manager->isControlling());
}

TEST_F(PhoneControlManagerTest, ClientConnectClosesCastWindowAndEntersControlling)
{
    manager->state_ = PhoneControlManager::State::Starting;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->casting_ = true;
    QSignalSpy castSpy(manager, &PhoneControlManager::castWindowCloseRequested);
    QSignalSpy statusSpy(manager, &PhoneControlManager::statusWindowShowRequested);

    manager->handleServerClientConnected(QStringLiteral("coo-7f3a1c2e"));
    EXPECT_TRUE(manager->isControlling());
    EXPECT_FALSE(manager->isCasting());
    EXPECT_EQ(castSpy.count(), 1);
    EXPECT_EQ(statusSpy.count(), 1);

    manager->handleServerClientDisconnected();
    EXPECT_EQ(manager->state_, PhoneControlManager::State::ReconnectWait);
    manager->onPeerDisconnected(QString());
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
}

TEST_F(PhoneControlManagerTest, LocalStopFromControllingResetsState)
{
    manager->state_ = PhoneControlManager::State::Controlling;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->peerIp_ = QStringLiteral("192.168.1.23");
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);

    manager->requestLocalStop();
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    EXPECT_TRUE(manager->currentControlId().isEmpty());
    // 207 is a best-effort notification; it must not be sent when the target
    // was already cleared, but here it is still known.
    ASSERT_EQ(spy.count(), 1);
    EXPECT_EQ(spy.takeFirst().at(1).toInt(), APPLY_CONTROL_STOP);
}

#ifdef __linux__
TEST_F(PhoneControlManagerTest, StatusNotificationDisconnectActionStopsControl)
{
    manager->state_ = PhoneControlManager::State::Controlling;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->peerIp_ = QStringLiteral("192.168.1.23");
    ASSERT_NE(manager->notice_, nullptr);
    QSignalSpy spy(manager, &PhoneControlManager::sendMessage);

    manager->notice_->ActionInvoked(QStringLiteral("disconnect"));

    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    ASSERT_EQ(spy.count(), 1);
    EXPECT_EQ(spy.takeFirst().at(1).toInt(), APPLY_CONTROL_STOP);
}
#endif

TEST_F(PhoneControlManagerTest, ProjectionRequestImmediateWhenIdle)
{
    QSignalSpy ready(manager, &PhoneControlManager::projectionRequestReady);
    manager->onProjectionRequest(QStringLiteral("192.168.1.23"), 10);

    ASSERT_EQ(ready.count(), 1);
    EXPECT_EQ(ready.first().at(0).toInt(), 10);
    EXPECT_EQ(ready.first().at(1).toString(), QStringLiteral("192.168.1.23"));
}

TEST_F(PhoneControlManagerTest, ProjectionRequestWhileControllingWaitsFor207)
{
    manager->state_ = PhoneControlManager::State::Controlling;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->peerIp_ = QStringLiteral("192.168.1.23");
    QSignalSpy ready(manager, &PhoneControlManager::projectionRequestReady);

    manager->onProjectionRequest(QStringLiteral("192.168.1.23"), 12);
    EXPECT_EQ(ready.count(), 0);
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Controlling);

    const QString stopJson = QStringLiteral(
            "{\"v\":1,\"flag\":12,\"controlId\":\"%1\",\"reason\":\"switch_back\"}").arg(kId);
    manager->onControlStop(QStringLiteral("192.168.1.23"), stopJson.toUtf8());

    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    ASSERT_EQ(ready.count(), 1);
    EXPECT_EQ(ready.first().at(0).toInt(), 12);
    EXPECT_EQ(ready.first().at(1).toString(), QStringLiteral("192.168.1.23"));

    // The stashed request is released exactly once.
    manager->onControlStop(QStringLiteral("192.168.1.23"), stopJson.toUtf8());
    EXPECT_EQ(ready.count(), 1);
}

TEST_F(PhoneControlManagerTest, ProjectionRequestWhileStartingCancelsControl)
{
    manager->state_ = PhoneControlManager::State::Starting;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->peerIp_ = QStringLiteral("192.168.1.23");
    QSignalSpy sent(manager, &PhoneControlManager::sendMessage);
    QSignalSpy ready(manager, &PhoneControlManager::projectionRequestReady);

    manager->onProjectionRequest(QStringLiteral("192.168.1.23"), 12);

    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    ASSERT_EQ(sent.count(), 1);
    const QList<QVariant> args = sent.takeFirst();
    EXPECT_EQ(args.at(1).toInt(), APPLY_CONTROL_CANCELED);
    const QJsonObject cancel = toJson(args.at(2).toString().toStdString());
    EXPECT_EQ(cancel.value("error").toInt(), static_cast<int>(CONTROL_CANCELED));
    EXPECT_EQ(cancel.value("stage").toString(), QStringLiteral("starting"));

    ASSERT_EQ(ready.count(), 1);
    EXPECT_EQ(ready.first().at(0).toInt(), 12);
}

TEST_F(PhoneControlManagerTest, ProjectionStashTimeoutStopsControlLocally)
{
    qputenv("COO_CONTROL_PROJECTION_STASH_MS", "20");
    manager->state_ = PhoneControlManager::State::Controlling;
    manager->controlId_ = QString::fromLatin1(kId);
    manager->peerIp_ = QStringLiteral("192.168.1.23");
    QSignalSpy sent(manager, &PhoneControlManager::sendMessage);
    QSignalSpy ready(manager, &PhoneControlManager::projectionRequestReady);

    manager->onProjectionRequest(QStringLiteral("192.168.1.23"), 12);
    EXPECT_EQ(ready.count(), 0);

    for (int i = 0; i < 20 && ready.isEmpty(); ++i)
        QTest::qWait(10);

    ASSERT_EQ(ready.count(), 1);
    EXPECT_EQ(manager->state_, PhoneControlManager::State::Idle);
    EXPECT_TRUE(manager->currentControlId().isEmpty());
    // Local abandonment must not generate 207/208 on the wire.
    EXPECT_TRUE(sent.isEmpty());
    qunsetenv("COO_CONTROL_PROJECTION_STASH_MS");
}
