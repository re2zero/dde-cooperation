// SPDX-FileCopyrightText: 2024 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "secureconfig.h"

#include "sslcertconf.h"

#include <cstdlib>
#include <string>

namespace {

std::string &configuredProfile()
{
    static std::string path;
    return path;
}

// Android has no QStandardPaths. The app passes its cache directory through
// JNI; TMPDIR is only a fallback for debugging.
std::string certificateFile()
{
    std::string profile = configuredProfile();
    if (profile.empty()) {
        profile = "/data/local/tmp";
        if (const char *tmp = std::getenv("TMPDIR"); tmp && *tmp) {
            profile = tmp;
        }
    }

    SslCertConf::ins()->generateCertificate(profile);
    return SslCertConf::ins()->getCertificatePath();
}

}   // namespace

void SecureConfig::setProfilePath(const std::string &path)
{
    configuredProfile() = path;
}

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::serverContext()
{
    const auto certFile = certificateFile();

    // Create and prepare a new SSL server context
    auto context = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
    context->use_certificate_file(certFile, asio::ssl::context::pem);
    context->use_rsa_private_key_file(certFile, asio::ssl::context::pem);

    return context;
}

std::shared_ptr<NetUtil::Asio::SSLContext> SecureConfig::clientContext()
{
    const auto certFile = certificateFile();

    // Create and prepare a new SSL client context
    auto context = std::make_shared<NetUtil::Asio::SSLContext>(asio::ssl::context::tlsv13);
    // context->set_verify_mode(asio::ssl::verify_peer | asio::ssl::verify_fail_if_no_peer_cert);
    context->use_certificate_file(certFile, asio::ssl::context::pem);

    return context;
}
