// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandconnection.h"

#include "common/log.h"

#include <wayland-client.h>

#include <ext-image-capture-source-client-protocol.h>
#include <ext-image-copy-capture-client-protocol.h>
#include <screencopy-client-protocol.h>
#include <virtual-keyboard-client-protocol.h>
#include <virtual-pointer-client-protocol.h>

#include <cstring>

namespace cooperation_core {
namespace control {
namespace wayland {

WaylandConnection::~WaylandConnection()
{
    disconnect();
}

void WaylandConnection::reset()
{
    m_display = nullptr;
    m_registry = nullptr;
    m_shm = nullptr;
    m_seat = nullptr;
    m_output = nullptr;
    m_screencopy = nullptr;
    m_virtualKeyboard = nullptr;
    m_virtualPointer = nullptr;
    m_imageCopyCapture = nullptr;
    m_outputCaptureSource = nullptr;
    m_screencopyVersion = 0;
    m_virtualPointerVersion = 0;
    m_outputWidth = 0;
    m_outputHeight = 0;
    m_outputX = 0;
    m_outputY = 0;
    m_outputScale = 1;
    m_outputReady = false;
}

void WaylandConnection::disconnect()
{
    if (m_display)
        wl_display_disconnect(m_display);

    reset();
}

bool WaylandConnection::connectDisplay(QString *reason, bool requireCapture, bool requireInput)
{
    disconnect();

    m_display = wl_display_connect(nullptr);
    if (!m_display) {
        if (reason)
            *reason = QStringLiteral("Wayland display connect failed");
        return false;
    }

    m_registry = wl_display_get_registry(m_display);
    if (!m_registry) {
        disconnect();
        if (reason)
            *reason = QStringLiteral("Wayland registry unavailable");
        return false;
    }

    static const wl_registry_listener registryListener = {
        WaylandConnection::onGlobal,
        WaylandConnection::onGlobalRemove,
    };
    wl_registry_add_listener(m_registry, &registryListener, this);

    // Output geometry/mode/done arrive in a few roundtrips. Keep the bound
    // output alive and stop after the first complete description.
    for (int i = 0; i < 6 && !m_outputReady; ++i) {
        if (wl_display_roundtrip(m_display) < 0)
            break;
    }

    if (!m_shm) {
        disconnect();
        if (reason)
            *reason = QStringLiteral("wl_shm missing");
        return false;
    }
    if (!m_output || !m_outputReady) {
        disconnect();
        if (reason)
            *reason = QStringLiteral("no usable wl_output");
        return false;
    }
    if (m_outputWidth == 0 || m_outputHeight == 0) {
        disconnect();
        if (reason)
            *reason = QStringLiteral("output has no current mode");
        return false;
    }

    if (requireCapture && !hasCapture()) {
        disconnect();
        if (reason)
            *reason = QStringLiteral(
                    "wlr-screencopy missing (ext-image-copy-capture not implemented)");
        return false;
    }
    if (requireInput && (!m_seat || !m_virtualKeyboard || !m_virtualPointer)) {
        disconnect();
        if (reason) {
            if (!m_seat)
                *reason = QStringLiteral("wl_seat missing");
            else if (!m_virtualKeyboard)
                *reason = QStringLiteral("virtual keyboard protocol missing");
            else
                *reason = QStringLiteral("virtual pointer protocol missing (treeland patch required)");
        }
        return false;
    }

    return true;
}

void WaylandConnection::onGlobal(void *data, wl_registry *registry, uint32_t name,
                                 const char *interface, uint32_t version)
{
    auto *self = static_cast<WaylandConnection *>(data);
    if (!self || !interface)
        return;

    if (std::strcmp(interface, wl_shm_interface.name) == 0) {
        self->m_shm = static_cast<wl_shm *>(
                wl_registry_bind(registry, name, &wl_shm_interface, 1));
    } else if (std::strcmp(interface, wl_seat_interface.name) == 0) {
        self->m_seat = static_cast<wl_seat *>(
                wl_registry_bind(registry, name, &wl_seat_interface, version < 7 ? version : 7));
    } else if (std::strcmp(interface, wl_output_interface.name) == 0) {
        self->addOutput(registry, name, version);
    } else if (std::strcmp(interface, zwlr_screencopy_manager_v1_interface.name) == 0) {
        self->m_screencopyVersion = version < 3 ? version : 3;
        self->m_screencopy = static_cast<zwlr_screencopy_manager_v1 *>(
                wl_registry_bind(registry, name, &zwlr_screencopy_manager_v1_interface,
                                 self->m_screencopyVersion));
    } else if (std::strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
        self->m_virtualKeyboard = static_cast<zwp_virtual_keyboard_manager_v1 *>(
                wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1));
    } else if (std::strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
        self->m_virtualPointerVersion = version < 2 ? version : 2;
        self->m_virtualPointer = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface,
                                 self->m_virtualPointerVersion));
    } else if (std::strcmp(interface, ext_image_copy_capture_manager_v1_interface.name)
               == 0) {
        self->m_imageCopyCapture = static_cast<ext_image_copy_capture_manager_v1 *>(
                wl_registry_bind(registry, name, &ext_image_copy_capture_manager_v1_interface,
                                 1));
    } else if (std::strcmp(interface,
                           ext_output_image_capture_source_manager_v1_interface.name)
               == 0) {
        self->m_outputCaptureSource =
                static_cast<ext_output_image_capture_source_manager_v1 *>(
                        wl_registry_bind(registry, name,
                                         &ext_output_image_capture_source_manager_v1_interface,
                                         1));
    }
}

void WaylandConnection::onGlobalRemove(void *data, wl_registry *registry, uint32_t name)
{
    Q_UNUSED(data)
    Q_UNUSED(registry)
    Q_UNUSED(name)
}

void WaylandConnection::addOutput(wl_registry *registry, uint32_t name, uint32_t version)
{
    // The first version of the shadow backend mirrors the primary output.
    // Further outputs are still enumerated by the compositor but not captured.
    if (m_output)
        return;

    // v4 adds name/description events; this listener only implements the
    // geometry/mode/done/scale set. Bind v3 so the compositor cannot send
    // events without a callback (libwayland aborts on a NULL listener slot).
    m_output = static_cast<wl_output *>(
            wl_registry_bind(registry, name, &wl_output_interface, version < 3 ? version : 3));
    if (m_output) {
        static const wl_output_listener outputListener = {
            WaylandConnection::onOutputGeometry,
            WaylandConnection::onOutputMode,
            WaylandConnection::onOutputDone,
            WaylandConnection::onOutputScale,
        };
        wl_output_add_listener(m_output, &outputListener, this);
    }
}

void WaylandConnection::onOutputGeometry(void *data, wl_output *output, int32_t x, int32_t y,
                                          int32_t physicalWidth, int32_t physicalHeight,
                                          int32_t subpixel, const char *make, const char *model,
                                          int32_t transform)
{
    Q_UNUSED(output)
    Q_UNUSED(physicalWidth)
    Q_UNUSED(physicalHeight)
    Q_UNUSED(subpixel)
    Q_UNUSED(make)
    Q_UNUSED(model)
    Q_UNUSED(transform)

    auto *self = static_cast<WaylandConnection *>(data);
    if (!self)
        return;
    self->m_outputX = x;
    self->m_outputY = y;
}

void WaylandConnection::onOutputMode(void *data, wl_output *output, uint32_t flags, int32_t width,
                                      int32_t height, int32_t refresh)
{
    Q_UNUSED(output)
    Q_UNUSED(refresh)

    auto *self = static_cast<WaylandConnection *>(data);
    if (!self || width <= 0 || height <= 0)
        return;

    if ((flags & WL_OUTPUT_MODE_CURRENT) || (self->m_outputWidth == 0)) {
        self->m_outputWidth = static_cast<uint32_t>(width);
        self->m_outputHeight = static_cast<uint32_t>(height);
    }
}

void WaylandConnection::onOutputDone(void *data, wl_output *output)
{
    Q_UNUSED(output)

    auto *self = static_cast<WaylandConnection *>(data);
    if (self)
        self->m_outputReady = true;
}

void WaylandConnection::onOutputScale(void *data, wl_output *output, int32_t factor)
{
    Q_UNUSED(output)

    auto *self = static_cast<WaylandConnection *>(data);
    if (self && factor > 0)
        self->m_outputScale = static_cast<uint32_t>(factor);
}

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core
