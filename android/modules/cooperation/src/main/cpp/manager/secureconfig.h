// SPDX-FileCopyrightText: 2024 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef SECURECONFIG_H
#define SECURECONFIG_H

#include "asio/ssl_context.h"

#include <string>

class SecureConfig {
public:
    static std::shared_ptr<NetUtil::Asio::SSLContext> serverContext();

    static std::shared_ptr<NetUtil::Asio::SSLContext> clientContext();

    // Android app-private directory used for the generated certificate.
    // Must be set before the first session connect/listen.
    static void setProfilePath(const std::string &path);

private:
};

#endif // SECURECONFIG_H
