// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef WAYLAND_SHADOW_SUBSYSTEM_H
#define WAYLAND_SHADOW_SUBSYSTEM_H

#include <freerdp/server/shadow.h>

#include <QString>

namespace cooperation_core {
namespace control {
namespace wayland {

// Checks the running compositor for every global the Wayland shadow backend
// needs. It opens its own wl_display connection and does not touch Qt.
bool probe(QString *reason);

// FreeRDP custom shadow subsystem entry point.
int subsystemEntry(RDP_SHADOW_ENTRY_POINTS *points);

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core

#endif   // WAYLAND_SHADOW_SUBSYSTEM_H
