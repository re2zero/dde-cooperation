// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "controlprotocol.h"

#include <cmath>
#include <cstring>

#ifndef PICOJSON_USE_INT64
#define PICOJSON_USE_INT64
#endif
#include "picojson/picojson.h"

namespace cooperation_core {
namespace control {
namespace {

bool readInt(const picojson::object &obj, const char *key, int64_t *out, bool required,
             int64_t minValue, int64_t maxValue)
{
    auto it = obj.find(key);
    if (it == obj.end())
        return !required;

    const picojson::value &v = it->second;
    int64_t value = 0;
    if (v.is<int64_t>()) {
        value = v.get<int64_t>();
    } else if (v.is<double>()) {
        const double d = v.get<double>();
        if (!std::isfinite(d) || d != std::floor(d))
            return false;
        if (d < static_cast<double>(minValue) || d > static_cast<double>(maxValue))
            return false;
        value = static_cast<int64_t>(d);
    } else {
        return false;
    }

    if (value < minValue || value > maxValue)
        return false;
    *out = value;
    return true;
}

bool readString(const picojson::object &obj, const char *key, std::string *out, bool required,
                size_t maxLength)
{
    auto it = obj.find(key);
    if (it == obj.end())
        return !required;
    if (!it->second.is<std::string>())
        return false;
    const std::string &s = it->second.get<std::string>();
    if (s.size() > maxLength)
        return false;
    *out = s;
    return true;
}

bool readBool(const picojson::object &obj, const char *key, bool *out, bool required)
{
    auto it = obj.find(key);
    if (it == obj.end())
        return !required;
    if (!it->second.is<bool>())
        return false;
    *out = it->second.get<bool>();
    return true;
}

picojson::value str(const std::string &s)
{
    return picojson::value(s);
}

}   // namespace

bool isValidControlId(const std::string &id)
{
    if (id.size() != 36)
        return false;
    static const int hyphens[] = { 8, 13, 18, 23 };
    int hyphenIndex = 0;
    for (size_t i = 0; i < id.size(); ++i) {
        if (hyphenIndex < 4 && static_cast<int>(i) == hyphens[hyphenIndex]) {
            if (id[i] != '-')
                return false;
            ++hyphenIndex;
            continue;
        }
        const char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    if (hyphenIndex != 4)
        return false;
    // UUIDv4: version nibble 4, variant nibble 8/9/a/b.
    if (id[14] != '4')
        return false;
    const char variant = id[19];
    return variant == '8' || variant == '9' || variant == 'a' || variant == 'b';
}

bool isValidFingerprint(const std::string &value)
{
    static const char prefix[] = "sha256:";
    const size_t prefixLen = sizeof(prefix) - 1;
    if (value.size() != prefixLen + 64)
        return false;
    if (value.compare(0, prefixLen, prefix) != 0)
        return false;
    for (size_t i = prefixLen; i < value.size(); ++i) {
        const char c = value[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

bool isValidStage(const std::string &stage)
{
    return stage == "apply" || stage == "starting" || stage == "connecting"
            || stage == "active";
}

bool isValidStopReason(const std::string &reason)
{
    return reason == "switch_back" || reason == "user" || reason == "cast_resume"
            || reason == "session_end" || reason == "timeout";
}

bool isValidErrorCode(int64_t code)
{
    return code >= CONTROL_OK && code <= CONTROL_CANCELED;
}

const char *errorName(ControlError error)
{
    switch (error) {
    case CONTROL_OK: return "ok";
    case CONTROL_BUSY: return "busy";
    case CONTROL_REJECTED: return "rejected";
    case CONTROL_DISABLED: return "disabled";
    case CONTROL_UNSUPPORTED: return "unsupported";
    case CONTROL_INTERNAL: return "internal";
    case CONTROL_TIMEOUT: return "timeout";
    case CONTROL_AUTH_FAILED: return "auth_failed";
    case CONTROL_TLS_FAILED: return "tls_failed";
    case CONTROL_TUNNEL_UNAVAILABLE: return "tunnel_unavailable";
    case CONTROL_NO_DISPLAY: return "no_display";
    case CONTROL_PROTOCOL_ERROR: return "protocol_error";
    case CONTROL_SESSION_LOST: return "session_lost";
    case CONTROL_ALREADY_ACTIVE: return "already_active";
    case CONTROL_RESOLUTION_UNSUPPORTED: return "resolution_unsupported";
    case CONTROL_CANCELED: return "canceled";
    }
    return "unknown";
}

std::string ControlMessage::as_json() const
{
    picojson::object obj;
    obj["v"] = picojson::value(version);
    obj["flag"] = picojson::value(flag);
    obj["controlId"] = str(controlId);
    if (!nick.empty())
        obj["nick"] = str(nick);
    if (!selfIp.empty())
        obj["selfIp"] = str(selfIp);
    obj["selfPort"] = picojson::value(selfPort);
    if (!fingerprint.empty())
        obj["fingerprint"] = str(fingerprint);
    obj["tunnel"] = picojson::value(tunnel);

    if (!service.empty())
        obj["service"] = str(service);
    if (!username.empty())
        obj["username"] = str(username);
    if (!password.empty())
        obj["password"] = str(password);
    if (!certFingerprint.empty())
        obj["certFingerprint"] = str(certFingerprint);
    if (!certSubject.empty())
        obj["certSubject"] = str(certSubject);
    if (width > 0)
        obj["width"] = picojson::value(width);
    if (height > 0)
        obj["height"] = picojson::value(height);
    if (fps > 0)
        obj["fps"] = picojson::value(fps);
    if (expiresAt > 0)
        obj["expiresAt"] = picojson::value(expiresAt);
    // 206 requires error even when it is 0; the other masks ignore the field.
    obj["error"] = picojson::value(error);
    if (!detail.empty())
        obj["detail"] = str(detail);
    if (!reason.empty())
        obj["reason"] = str(reason);
    if (!stage.empty())
        obj["stage"] = str(stage);

    return picojson::value(obj).serialize();
}

bool parseAndValidate(const std::string &json, int mask, ControlMessage *message,
                      ControlError *error)
{
    if (!message)
        return false;
    if (error)
        *error = CONTROL_PROTOCOL_ERROR;

    if (json.empty() || json.size() > static_cast<size_t>(kMaxMessageBytes))
        return false;

    picojson::value root;
    const std::string parseError = picojson::parse(root, json);
    if (!parseError.empty() || !root.is<picojson::object>())
        return false;

    const picojson::object &obj = root.get<picojson::object>();
    ControlMessage msg;

    if (!readInt(obj, "v", &msg.version, true, 1, INT64_MAX))
        return false;
    if (!readString(obj, "controlId", &msg.controlId, true, 36)
        || !isValidControlId(msg.controlId))
        return false;
    if (!readInt(obj, "flag", &msg.flag, true, 0, 100))
        return false;
    if (!readString(obj, "nick", &msg.nick, false, 128)
        || !readString(obj, "selfIp", &msg.selfIp, false, 64)
        || !readString(obj, "fingerprint", &msg.fingerprint, false, 256)
        || !readInt(obj, "selfPort", &msg.selfPort, false, 0, 65535)
        || !readBool(obj, "tunnel", &msg.tunnel, false))
        return false;
    // Keep the common fields available even when the version is unsupported:
    // the PC must answer that case with 206 UNSUPPORTED, not silently drop it.
    *message = msg;
    if (msg.version != kProtocolVersion) {
        if (error)
            *error = CONTROL_UNSUPPORTED;
        return false;
    }

    switch (mask) {
    case APPLY_CONTROL:
        if (msg.flag != 10 && msg.flag != 12)   // ASK_NEEDCONFIRM / ASK_QUIET
            return false;
        if (!msg.tunnel) {
            if (error)
                *error = CONTROL_TUNNEL_UNAVAILABLE;
            return false;
        }
        break;
    case APPLY_CONTROL_RESULT: {
        if (msg.flag != 30 && msg.flag != 32)   // REPLY_ACCEPT / REPLY_REJECT
            return false;
        if (!readInt(obj, "error", &msg.error, true, 0, CONTROL_CANCELED)
            || !isValidErrorCode(msg.error))
            return false;
        if (msg.flag == 30) {
            if (msg.error != CONTROL_OK
                || !readString(obj, "service", &msg.service, true, 32)
                || !readString(obj, "username", &msg.username, true, 32)
                || !readString(obj, "password", &msg.password, true, 64)
                || !readString(obj, "certFingerprint", &msg.certFingerprint, true, 80)
                || !readString(obj, "certSubject", &msg.certSubject, false, 256)
                || !readInt(obj, "width", &msg.width, true, 1, 2560)
                || !readInt(obj, "height", &msg.height, true, 1, 1440)
                || !readInt(obj, "fps", &msg.fps, false, 1, 120)
                || !readInt(obj, "expiresAt", &msg.expiresAt, true, 1, INT64_MAX))
                return false;
            if (msg.service != kRdpServiceId || !isValidFingerprint(msg.certFingerprint))
                return false;
        } else if (msg.error == CONTROL_OK) {
            return false;
        }
        if (!readString(obj, "detail", &msg.detail, false, 256))
            return false;
        break;
    }
    case APPLY_CONTROL_STOP:
        if (msg.flag != 12)
            return false;
        if (!readString(obj, "reason", &msg.reason, true, 32)
            || !isValidStopReason(msg.reason))
            return false;
        break;
    case APPLY_CONTROL_CANCELED:
        if (msg.flag != 12)
            return false;
        if (!readInt(obj, "error", &msg.error, true, 1, CONTROL_CANCELED)
            || !isValidErrorCode(msg.error))
            return false;
        if (!readString(obj, "stage", &msg.stage, true, 16)
            || !isValidStage(msg.stage))
            return false;
        break;
    default:
        return false;
    }

    *message = msg;
    if (error)
        *error = CONTROL_OK;
    return true;
}

}   // namespace control
}   // namespace cooperation_core
