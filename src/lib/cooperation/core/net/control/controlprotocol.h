// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef CONTROL_PROTOCOL_H
#define CONTROL_PROTOCOL_H

#include <cstdint>
#include <string>

namespace cooperation_core {
namespace control {

inline constexpr int kProtocolVersion = 1;
inline constexpr char kRdpServiceId[] = "rdp";
inline constexpr int kDefaultFps = 30;
inline constexpr int kTokenTtlSeconds = 600;
inline constexpr int kMaxMessageBytes = 16 * 1024;

enum ControlMask : int {
    APPLY_CONTROL = 205,
    APPLY_CONTROL_RESULT = 206,
    APPLY_CONTROL_STOP = 207,
    APPLY_CONTROL_CANCELED = 208,
};

enum ControlError : int {
    CONTROL_OK = 0,
    CONTROL_BUSY = 1,
    CONTROL_REJECTED = 2,
    CONTROL_DISABLED = 3,
    CONTROL_UNSUPPORTED = 4,
    CONTROL_INTERNAL = 5,
    CONTROL_TIMEOUT = 6,
    CONTROL_AUTH_FAILED = 7,
    CONTROL_TLS_FAILED = 8,
    CONTROL_TUNNEL_UNAVAILABLE = 9,
    CONTROL_NO_DISPLAY = 10,
    CONTROL_PROTOCOL_ERROR = 11,
    CONTROL_SESSION_LOST = 12,
    CONTROL_ALREADY_ACTIVE = 13,
    CONTROL_RESOLUTION_UNSUPPORTED = 14,
    CONTROL_CANCELED = 15,
};

// One wire object carries all fields of 205-208. Required fields depend on the
// mask and are checked by parseAndValidate().
struct ControlMessage {
    int64_t version { kProtocolVersion };
    int64_t flag { 0 };
    std::string controlId;
    std::string nick;
    std::string selfIp;
    int64_t selfPort { 0 };
    std::string fingerprint;
    bool tunnel { false };

    // 206 accepted
    std::string service;
    std::string username;
    std::string password;
    std::string certFingerprint;
    std::string certSubject;
    int64_t width { 0 };
    int64_t height { 0 };
    int64_t fps { kDefaultFps };
    int64_t expiresAt { 0 };

    // 206 rejected / 208
    int64_t error { 0 };
    std::string detail;

    // 207 / 208
    std::string reason;
    std::string stage;

    std::string as_json() const;
};

// Parses and validates one control message for the given mask. On failure
// returns false and sets *error when it is not null.
bool parseAndValidate(const std::string &json, int mask, ControlMessage *message,
                      ControlError *error = nullptr);

bool isValidControlId(const std::string &id);
bool isValidFingerprint(const std::string &value);   // ^sha256:[0-9a-f]{64}$
bool isValidStage(const std::string &stage);
bool isValidStopReason(const std::string &reason);
bool isValidErrorCode(int64_t code);
const char *errorName(ControlError error);

}   // namespace control
}   // namespace cooperation_core

#endif   // CONTROL_PROTOCOL_H
