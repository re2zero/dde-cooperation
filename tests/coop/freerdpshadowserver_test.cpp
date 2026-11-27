// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// Real FreeRDP shadow backend smoke test. Skipped unless COO_TEST_FREERDP=1
// and an X11 DISPLAY with the xcb platform plugin is available. The protocol
// and state-machine tests are independent of this backend.

#include "lib/cooperation/core/net/control/controlprotocol.h"
#include "lib/cooperation/core/net/control/freerdpshadowserver.h"

#include <gtest/gtest.h>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTemporaryDir>

using namespace cooperation_core::control;

namespace {

QString testUsername()
{
    return QStringLiteral("coo-7f3a1c2e");
}

QString testPassword()
{
    return QStringLiteral("Wq9_n2Kx4Tb8Lm5Rc1Yd6Hs3Pz0Vj7Fa");
}

}   // namespace

class FreeRdpShadowServerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (qEnvironmentVariableIsEmpty("COO_TEST_FREERDP"))
            GTEST_SKIP() << "set COO_TEST_FREERDP=1 to run the shadow backend test";
        QString reason;
        if (!FreeRdpShadowServer::backendAvailable(&reason))
            GTEST_SKIP() << "FreeRDP shadow unavailable: " << reason.toStdString();
    }
};

TEST_F(FreeRdpShadowServerTest, StartGeneratesCertificateAndListensOnLoopback)
{
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.maxClients = 1;
    config.fps = 30;
    config.screenSize = QSize(1920, 1080);

    QSignalSpy startedSpy(&server, &RemoteControlServer::started);
    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());
    EXPECT_EQ(server.state(), RemoteControlServer::State::Listening);
    EXPECT_GE(server.port(), 33900);
    EXPECT_LE(server.port(), 33999);
    EXPECT_TRUE(isValidFingerprint(server.certificateFingerprint().toStdString()));
    EXPECT_EQ(startedSpy.count(), 1);
    EXPECT_TRUE(QDir(configDir.path() + QStringLiteral("/shadow")).exists());

    // SEC-07: the generated shadow key must not be group/world readable even
    // when the process umask is 0002.
    const QFileInfo keyInfo(configDir.path() + QStringLiteral("/shadow/shadow.key"));
    ASSERT_TRUE(keyInfo.exists());
    const auto groupOrOther = QFileDevice::ReadGroup | QFileDevice::WriteGroup
            | QFileDevice::ReadOther | QFileDevice::WriteOther;
    EXPECT_EQ(keyInfo.permissions() & groupOrOther, QFileDevice::Permissions());
    EXPECT_TRUE(keyInfo.permissions().testFlag(QFileDevice::ReadOwner));
    EXPECT_TRUE(keyInfo.permissions().testFlag(QFileDevice::WriteOwner));

    // A second start must not leak a second listener.
    EXPECT_FALSE(server.start(config));
    EXPECT_EQ(server.lastError(), CONTROL_ALREADY_ACTIVE);

    server.stop();
    EXPECT_EQ(server.state(), RemoteControlServer::State::Idle);
    EXPECT_EQ(server.port(), 0);
    EXPECT_TRUE(server.certificateFingerprint().isEmpty());
}

TEST_F(FreeRdpShadowServerTest, StartAcceptsQhdConfiguration)
{
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(2560, 1440);

    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());
    EXPECT_EQ(server.state(), RemoteControlServer::State::Listening);
    EXPECT_GE(server.port(), 33900);
    EXPECT_LE(server.port(), 33999);
    EXPECT_TRUE(isValidFingerprint(server.certificateFingerprint().toStdString()));
    server.stop();
    EXPECT_EQ(server.state(), RemoteControlServer::State::Idle);
}

// S-10: the first loopback port in the range is occupied, so the backend must
// fall through to the next free one instead of failing with INTERNAL.
TEST_F(FreeRdpShadowServerTest, SkipsOccupiedFirstPort)
{
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    QTcpServer occupied;
    ASSERT_TRUE(occupied.listen(QHostAddress::LocalHost, 33900));

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(1920, 1080);

    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());
    EXPECT_EQ(server.state(), RemoteControlServer::State::Listening);
    EXPECT_NE(server.port(), 33900);
    EXPECT_GE(server.port(), 33901);
    EXPECT_LE(server.port(), 33999);

    server.stop();
    occupied.close();
}

TEST_F(FreeRdpShadowServerTest, RepeatedStartStopIsStable)
{
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(1920, 1080);

    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(server.start(config)) << "cycle " << i << " "
                                          << errorName(server.lastError());
        ASSERT_EQ(server.state(), RemoteControlServer::State::Listening);
        ASSERT_GE(server.port(), 33900);
        server.stop();
        ASSERT_EQ(server.state(), RemoteControlServer::State::Idle);
    }
}

TEST_F(FreeRdpShadowServerTest, RejectsWrongPasswordAndAcceptsCorrect)
{
    const QString client = qEnvironmentVariable("COO_TEST_FREERDP_CLIENT");
    if (client.isEmpty())
        GTEST_SKIP() << "set COO_TEST_FREERDP_CLIENT to an xfreerdp3 binary";

    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(1920, 1080);
    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());

    const QString endpoint = QStringLiteral("/v:127.0.0.1:%1").arg(server.port());
    const QStringList common { endpoint, QStringLiteral("/cert:ignore"),
                               QStringLiteral("/sec:tls"),
                               QStringLiteral("/size:800x600"),
                               QStringLiteral("/log-level:OFF") };

    QSignalSpy connectedSpy(&server, &RemoteControlServer::clientConnected);
    QProcess wrong;
    wrong.start(client, QStringList { endpoint, QStringLiteral("/u:") + config.username,
                                      QStringLiteral("/p:wrong-password") }
                           + common);
    ASSERT_TRUE(wrong.waitForStarted(5000));
    wrong.waitForFinished(8000);
    if (wrong.state() != QProcess::NotRunning)
        wrong.kill();
    // Let a delayed connected signal surface before asserting its absence.
    QCoreApplication::processEvents();
    EXPECT_EQ(connectedSpy.count(), 0);

    QProcess correct;
    correct.start(client, QStringList { endpoint, QStringLiteral("/u:") + config.username,
                                        QStringLiteral("/p:") + config.password }
                              + common);
    ASSERT_TRUE(correct.waitForStarted(5000));
    ASSERT_TRUE(connectedSpy.wait(10000)) << "client did not authenticate: "
                                           << correct.readAllStandardError().toStdString();
    EXPECT_EQ(connectedSpy.count(), 1);
    correct.kill();
    correct.waitForFinished(5000);

    server.stop();
    EXPECT_EQ(server.state(), RemoteControlServer::State::Idle);
}

TEST_F(FreeRdpShadowServerTest, RejectsExpiredCredentials)
{
    const QString client = qEnvironmentVariable("COO_TEST_FREERDP_CLIENT");
    if (client.isEmpty())
        GTEST_SKIP() << "set COO_TEST_FREERDP_CLIENT to an xfreerdp3 binary";

    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(1920, 1080);
    config.expiresAt = QDateTime::currentMSecsSinceEpoch() - 1000;
    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());

    QSignalSpy connectedSpy(&server, &RemoteControlServer::clientConnected);
    const QString endpoint = QStringLiteral("/v:127.0.0.1:%1").arg(server.port());
    QProcess clientProcess;
    clientProcess.start(client, QStringList { endpoint,
                                              QStringLiteral("/u:") + config.username,
                                              QStringLiteral("/p:") + config.password,
                                              QStringLiteral("/cert:ignore"),
                                              QStringLiteral("/sec:tls"),
                                              QStringLiteral("/size:800x600"),
                                              QStringLiteral("/log-level:OFF") });
    ASSERT_TRUE(clientProcess.waitForStarted(5000));
    clientProcess.waitForFinished(8000);
    if (clientProcess.state() != QProcess::NotRunning)
        clientProcess.kill();
    QCoreApplication::processEvents();
    EXPECT_EQ(connectedSpy.count(), 0);
    server.stop();
}

TEST_F(FreeRdpShadowServerTest, RejectsUnsupportedResolution)
{
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(3840, 2160);

    EXPECT_FALSE(server.start(config));
    EXPECT_EQ(server.lastError(), CONTROL_RESOLUTION_UNSUPPORTED);
    EXPECT_EQ(server.state(), RemoteControlServer::State::Idle);
}

// SEC-02/SEC-10: the single credential is burned after authMaxAttempts wrong
// logins; the server reports it so the state machine can stop the backend.
TEST_F(FreeRdpShadowServerTest, ReportsAuthFailedAfterAttemptLimit)
{
    const QString client = qEnvironmentVariable("COO_TEST_FREERDP_CLIENT");
    if (client.isEmpty())
        GTEST_SKIP() << "set COO_TEST_FREERDP_CLIENT to an xfreerdp3 binary";

    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    FreeRdpShadowServer server;
    RemoteControlServer::Config config;
    config.username = testUsername();
    config.password = testPassword();
    config.configPath = configDir.path();
    config.screenSize = QSize(1920, 1080);
    config.authMaxAttempts = 3;

    QSignalSpy connectedSpy(&server, &RemoteControlServer::clientConnected);
    QSignalSpy authFailedSpy(&server, &RemoteControlServer::authFailed);
    ASSERT_TRUE(server.start(config)) << errorName(server.lastError());

    const QString endpoint = QStringLiteral("/v:127.0.0.1:%1").arg(server.port());
    for (int attempt = 0; attempt < config.authMaxAttempts; ++attempt) {
        QProcess wrong;
        wrong.start(client, QStringList { endpoint, QStringLiteral("/u:") + config.username,
                                          QStringLiteral("/p:wrong-password"),
                                          QStringLiteral("/cert:ignore"),
                                          QStringLiteral("/sec:tls"),
                                          QStringLiteral("/size:800x600"),
                                          QStringLiteral("/log-level:OFF") });
        ASSERT_TRUE(wrong.waitForStarted(5000));
        wrong.waitForFinished(8000);
        if (wrong.state() != QProcess::NotRunning)
            wrong.kill();
    }

    EXPECT_TRUE(authFailedSpy.wait(3000));
    EXPECT_GE(authFailedSpy.count(), 1);
    EXPECT_EQ(connectedSpy.count(), 0);

    server.stop();
    EXPECT_EQ(server.state(), RemoteControlServer::State::Idle);
}
