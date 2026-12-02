// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef WAYLAND_CAPTURE_H
#define WAYLAND_CAPTURE_H

#include <freerdp/server/shadow.h>

#include <QString>

#include <cstddef>
#include <cstdint>
#include <vector>

struct wl_buffer;
struct wl_shm;
struct zwlr_screencopy_frame_v1;
struct zwlr_screencopy_manager_v1;

namespace cooperation_core {
namespace control {
namespace wayland {

class WaylandConnection;

// wlr-screencopy based frame source. One frame is in flight at a time; the
// compositor copies into a wl_shm buffer and the shadow surface is updated from
// the resulting pixels.
class WaylandCapture
{
public:
    WaylandCapture(WaylandConnection *connection, rdpShadowSubsystem *subsystem);
    ~WaylandCapture();

    WaylandCapture(const WaylandCapture &) = delete;
    WaylandCapture &operator=(const WaylandCapture &) = delete;

    bool init(QString *reason);
    void requestFrame();
    bool framePending() const { return m_pending; }

private:
    static void onBuffer(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t format,
                         uint32_t width, uint32_t height, uint32_t stride);
    static void onFlags(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t flags);
    static void onReady(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t tvSecHi,
                        uint32_t tvSecLo, uint32_t tvNsec);
    static void onFailed(void *data, zwlr_screencopy_frame_v1 *frame);
    static void onDamage(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t x, uint32_t y,
                         uint32_t width, uint32_t height);
    static void onLinuxDmabuf(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t format,
                              uint32_t width, uint32_t height);
    static void onBufferDone(void *data, zwlr_screencopy_frame_v1 *frame);

    bool ensureBuffer(uint32_t format, uint32_t width, uint32_t height, uint32_t stride);
    void destroyBuffer();
    void processFrame();
    void finishFrame();

    rdpShadowSubsystem *m_subsystem { nullptr };
    WaylandConnection *m_connection { nullptr };
    wl_shm *m_shm { nullptr };
    zwlr_screencopy_manager_v1 *m_manager { nullptr };
    zwlr_screencopy_frame_v1 *m_frame { nullptr };
    wl_buffer *m_buffer { nullptr };
    uint8_t *m_data { nullptr };
    size_t m_size { 0 };
    uint32_t m_format { 0 };
    uint32_t m_width { 0 };
    uint32_t m_height { 0 };
    uint32_t m_stride { 0 };
    bool m_yInverted { false };
    bool m_pending { false };
    std::vector<uint8_t> m_flipped;
};

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core

#endif   // WAYLAND_CAPTURE_H
