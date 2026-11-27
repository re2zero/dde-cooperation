// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "remotecontrolserver.h"

namespace cooperation_core {
namespace control {

RemoteControlServer::RemoteControlServer(QObject *parent)
    : QObject(parent)
{
}

RemoteControlServer::~RemoteControlServer() = default;

}   // namespace control
}   // namespace cooperation_core
