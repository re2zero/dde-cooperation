// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lib/cooperation/core/net/control/controlprotocol.h"

#include <gtest/gtest.h>
#include <QJsonDocument>
#include <QJsonObject>

using namespace cooperation_core::control;

namespace {

constexpr char kId[] = "3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a40";
constexpr char kFingerprint[] =
        "sha256:9f2c4a1b8d7e6f5a4b3c2d1e0f9a8b7c6d5e4f3a2b1c0d9e8f7a6b5c4d3e2f1a";

std::string control205(int version = 1, bool tunnel = true, const std::string &id = kId,
                       int flag = 10)
{
    return "{\"v\":" + std::to_string(version)
            + ",\"flag\":" + std::to_string(flag)
            + ",\"controlId\":\"" + id + "\""
            + ",\"nick\":\"Xiaomi 14\",\"selfIp\":\"192.168.1.23\""
            + ",\"selfPort\":0,\"fingerprint\":\"\",\"tunnel\":"
            + (tunnel ? "true" : "false") + "}";
}

std::string control206Accept()
{
    return std::string("{\"v\":1,\"flag\":30,\"controlId\":\"") + kId
            + "\",\"error\":0,\"service\":\"rdp\",\"username\":\"coo-7f3a1c2e\""
              ",\"password\":\"Wq9_n2Kx4Tb8Lm5Rc1Yd6Hs3Pz0Vj7Fa\""
              ",\"certFingerprint\":\"" + kFingerprint + "\""
              ",\"width\":1920,\"height\":1080,\"fps\":30,\"expiresAt\":1764315945678}";
}

QJsonObject toJson(const std::string &json)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
}

}   // namespace

TEST(ControlProtocol, ConstantsAreFrozen)
{
    EXPECT_EQ(kProtocolVersion, 1);
    EXPECT_STREQ(kRdpServiceId, "rdp");
    EXPECT_EQ(kDefaultFps, 30);
    EXPECT_EQ(kTokenTtlSeconds, 600);
    EXPECT_EQ(static_cast<int>(APPLY_CONTROL), 205);
    EXPECT_EQ(static_cast<int>(APPLY_CONTROL_RESULT), 206);
    EXPECT_EQ(static_cast<int>(APPLY_CONTROL_STOP), 207);
    EXPECT_EQ(static_cast<int>(APPLY_CONTROL_CANCELED), 208);
    EXPECT_EQ(static_cast<int>(CONTROL_CANCELED), 15);
}

TEST(ControlProtocol, ControlIdValidation)
{
    EXPECT_TRUE(isValidControlId(kId));
    EXPECT_FALSE(isValidControlId(""));
    EXPECT_FALSE(isValidControlId("3f0c2a1e-8b7d-4c55-9a3e-7d2f6b1c9a4"));   // short
    EXPECT_FALSE(isValidControlId("3F0C2A1E-8B7D-4C55-9A3E-7D2F6B1C9A40"));  // upper
    EXPECT_FALSE(isValidControlId("3f0c2a1e-8b7d-3c55-9a3e-7d2f6b1c9a40"));   // version 3
    EXPECT_FALSE(isValidControlId("3f0c2a1e-8b7d-4c55-ca3e-7d2f6b1c9a40"));   // variant c
    EXPECT_FALSE(isValidControlId("3f0c2a1e8b7d-4c55-9a3e-7d2f6b1c9a40-"));   // hyphen
}

TEST(ControlProtocol, FingerprintValidation)
{
    EXPECT_TRUE(isValidFingerprint(kFingerprint));
    EXPECT_FALSE(isValidFingerprint(""));
    EXPECT_FALSE(isValidFingerprint("sha256:9F2C4A1B8D7E6F5A4B3C2D1E0F9A8B7C"
                                     "6D5E4F3A2B1C0D9E8F7A6B5C4D3E2F1A"));
    EXPECT_FALSE(isValidFingerprint("sha256:9f2c"));
    EXPECT_FALSE(isValidFingerprint("sha1:9f2c4a1b8d7e6f5a4b3c2d1e0f9a8b7c"
                                     "6d5e4f3a2b1c0d9e8f7a6b5c4d3e2f1a"));
}

TEST(ControlProtocol, Parse205)
{
    ControlMessage msg;
    ControlError error = CONTROL_PROTOCOL_ERROR;
    ASSERT_TRUE(parseAndValidate(control205(), APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_OK);
    EXPECT_EQ(msg.version, 1);
    EXPECT_EQ(msg.flag, 10);
    EXPECT_EQ(msg.controlId, kId);
    EXPECT_EQ(msg.nick, "Xiaomi 14");
    EXPECT_EQ(msg.selfIp, "192.168.1.23");
    EXPECT_TRUE(msg.tunnel);
}

TEST(ControlProtocol, Parse205QuietFlag)
{
    ControlMessage msg;
    ASSERT_TRUE(parseAndValidate(control205(1, true, kId, 12), APPLY_CONTROL, &msg));
    EXPECT_EQ(msg.flag, 12);
}

TEST(ControlProtocol, VersionMismatchKeepsControlId)
{
    ControlMessage msg;
    ControlError error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate(control205(2), APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_UNSUPPORTED);
    EXPECT_EQ(msg.controlId, kId);
}

TEST(ControlProtocol, TunnelFalseIsRejected)
{
    ControlMessage msg;
    ControlError error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate(control205(1, false), APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_TUNNEL_UNAVAILABLE);
    EXPECT_EQ(msg.controlId, kId);
}

TEST(ControlProtocol, InvalidFieldsAreProtocolErrors)
{
    ControlMessage msg;
    ControlError error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate(control205(1, true, "not-a-uuid"), APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_PROTOCOL_ERROR);

    error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate(control205(1, true, kId, 30), APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_PROTOCOL_ERROR);

    error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate("", APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_PROTOCOL_ERROR);

    error = CONTROL_OK;
    EXPECT_FALSE(parseAndValidate("{", APPLY_CONTROL, &msg, &error));
    EXPECT_EQ(error, CONTROL_PROTOCOL_ERROR);
}

TEST(ControlProtocol, UnknownFieldsAreIgnored)
{
    std::string json = control205();
    json.insert(json.size() - 1, ",\"future\":{\"x\":1}");
    ControlMessage msg;
    EXPECT_TRUE(parseAndValidate(json, APPLY_CONTROL, &msg));
}

TEST(ControlProtocol, OversizeMessageRejected)
{
    std::string json = control205();
    json.append(static_cast<size_t>(kMaxMessageBytes), ' ');
    ControlMessage msg;
    EXPECT_FALSE(parseAndValidate(json, APPLY_CONTROL, &msg));
}

TEST(ControlProtocol, Parse206Accept)
{
    ControlMessage msg;
    ControlError error = CONTROL_PROTOCOL_ERROR;
    ASSERT_TRUE(parseAndValidate(control206Accept(), APPLY_CONTROL_RESULT, &msg, &error));
    EXPECT_EQ(msg.flag, 30);
    EXPECT_EQ(msg.error, CONTROL_OK);
    EXPECT_EQ(msg.service, "rdp");
    EXPECT_EQ(msg.username, "coo-7f3a1c2e");
    EXPECT_EQ(msg.certFingerprint, kFingerprint);
    EXPECT_EQ(msg.width, 1920);
    EXPECT_EQ(msg.height, 1080);
    EXPECT_EQ(msg.fps, 30);
    EXPECT_GT(msg.expiresAt, 0);
}

TEST(ControlProtocol, Parse206Reject)
{
    const std::string json = std::string("{\"v\":1,\"flag\":32,\"controlId\":\"") + kId
            + "\",\"error\":2,\"detail\":\"declined\"}";
    ControlMessage msg;
    ASSERT_TRUE(parseAndValidate(json, APPLY_CONTROL_RESULT, &msg));
    EXPECT_EQ(msg.flag, 32);
    EXPECT_EQ(msg.error, CONTROL_REJECTED);
    EXPECT_EQ(msg.detail, "declined");
}

TEST(ControlProtocol, Parse206RequiresError)
{
    const std::string json = std::string("{\"v\":1,\"flag\":32,\"controlId\":\"") + kId + "\"}";
    ControlMessage msg;
    EXPECT_FALSE(parseAndValidate(json, APPLY_CONTROL_RESULT, &msg));
}

TEST(ControlProtocol, Parse207)
{
    const std::string json = std::string("{\"v\":1,\"flag\":12,\"controlId\":\"") + kId
            + "\",\"reason\":\"switch_back\"}";
    ControlMessage msg;
    ASSERT_TRUE(parseAndValidate(json, APPLY_CONTROL_STOP, &msg));
    EXPECT_EQ(msg.reason, "switch_back");

    const std::string bad = std::string("{\"v\":1,\"flag\":12,\"controlId\":\"") + kId
            + "\",\"reason\":\"whatever\"}";
    EXPECT_FALSE(parseAndValidate(bad, APPLY_CONTROL_STOP, &msg));
}

TEST(ControlProtocol, Parse208)
{
    const std::string json = std::string("{\"v\":1,\"flag\":12,\"controlId\":\"") + kId
            + "\",\"error\":6,\"stage\":\"connecting\"}";
    ControlMessage msg;
    ASSERT_TRUE(parseAndValidate(json, APPLY_CONTROL_CANCELED, &msg));
    EXPECT_EQ(msg.error, CONTROL_TIMEOUT);
    EXPECT_EQ(msg.stage, "connecting");

    const std::string zero = std::string("{\"v\":1,\"flag\":12,\"controlId\":\"") + kId
            + "\",\"error\":0,\"stage\":\"connecting\"}";
    EXPECT_FALSE(parseAndValidate(zero, APPLY_CONTROL_CANCELED, &msg));

    const std::string badStage = std::string("{\"v\":1,\"flag\":12,\"controlId\":\"") + kId
            + "\",\"error\":6,\"stage\":\"later\"}";
    EXPECT_FALSE(parseAndValidate(badStage, APPLY_CONTROL_CANCELED, &msg));
}

TEST(ControlProtocol, SerializeIncludesZeroError)
{
    ControlMessage msg;
    msg.flag = 30;
    msg.controlId = kId;
    msg.service = "rdp";
    msg.username = "coo-7f3a1c2e";
    msg.password = "Wq9_n2Kx4Tb8Lm5Rc1Yd6Hs3Pz0Vj7Fa";
    msg.certFingerprint = kFingerprint;
    msg.width = 1920;
    msg.height = 1080;
    msg.expiresAt = 1764315945678LL;

    const QJsonObject obj = toJson(msg.as_json());
    EXPECT_EQ(obj.value("v").toInt(), 1);
    EXPECT_EQ(obj.value("flag").toInt(), 30);
    EXPECT_TRUE(obj.contains("error"));
    EXPECT_EQ(obj.value("error").toInt(-1), 0);
    EXPECT_EQ(obj.value("service").toString(), "rdp");
    EXPECT_TRUE(isValidFingerprint(obj.value("certFingerprint").toString().toStdString()));
}

TEST(ControlProtocol, ErrorNamesAreStable)
{
    EXPECT_STREQ(errorName(CONTROL_OK), "ok");
    EXPECT_STREQ(errorName(CONTROL_TUNNEL_UNAVAILABLE), "tunnel_unavailable");
    EXPECT_STREQ(errorName(CONTROL_RESOLUTION_UNSUPPORTED), "resolution_unsupported");
    EXPECT_STREQ(errorName(CONTROL_CANCELED), "canceled");
    EXPECT_STREQ(errorName(static_cast<ControlError>(99)), "unknown");
}
