// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef WAYLAND_CONNECTION_H
#define WAYLAND_CONNECTION_H

#include <QString>

#include <cstdint>

struct wl_display;
struct wl_registry;
struct wl_shm;
struct wl_seat;
struct wl_output;
struct zwlr_screencopy_manager_v1;
struct zwp_virtual_keyboard_manager_v1;
struct zwlr_virtual_pointer_manager_v1;
struct ext_image_copy_capture_manager_v1;
struct ext_output_image_capture_source_manager_v1;

namespace cooperation_core {
namespace control {
namespace wayland {

// A separate wl_display connection owned by the shadow subsystem. It is never
// the Qt platform connection: the compositor can be probed and the capture
// thread can dispatch without touching the UI event loop.
class WaylandConnection
{
public:
    WaylandConnection() = default;
    ~WaylandConnection();

    WaylandConnection(const WaylandConnection &) = delete;
    WaylandConnection &operator=(const WaylandConnection &) = delete;

    // Connects, binds the required globals and waits for the first output
    // description. requireCapture accepts either screencopy or
    // ext-image-copy-capture; requireInput requires both virtual keyboard and
    // virtual pointer.
    bool connectDisplay(QString *reason, bool requireCapture, bool requireInput);
    void disconnect();

    wl_display *display() const { return m_display; }
    wl_shm *shm() const { return m_shm; }
    wl_seat *seat() const { return m_seat; }
    wl_output *output() const { return m_output; }

    zwlr_screencopy_manager_v1 *screencopyManager() const { return m_screencopy; }
    zwp_virtual_keyboard_manager_v1 *virtualKeyboardManager() const { return m_virtualKeyboard; }
    zwlr_virtual_pointer_manager_v1 *virtualPointerManager() const { return m_virtualPointer; }
    ext_image_copy_capture_manager_v1 *imageCopyCaptureManager() const { return m_imageCopyCapture; }
    ext_output_image_capture_source_manager_v1 *outputCaptureSourceManager() const
    {
        return m_outputCaptureSource;
    }

    uint32_t screencopyVersion() const { return m_screencopyVersion; }
    uint32_t virtualPointerVersion() const { return m_virtualPointerVersion; }

    uint32_t outputWidth() const { return m_outputWidth; }
    uint32_t outputHeight() const { return m_outputHeight; }
    int32_t outputX() const { return m_outputX; }
    int32_t outputY() const { return m_outputY; }
    uint32_t outputScale() const { return m_outputScale; }
    bool outputReady() const { return m_outputReady; }

    // ext-image-copy-capture is bound for the follow-up backend but is not
    // implemented yet, so only screencopy can satisfy a capture requirement.
    bool hasCapture() const { return m_screencopy != nullptr; }

private:
    static void onGlobal(void *data, wl_registry *registry, uint32_t name,
                         const char *interface, uint32_t version);
    static void onGlobalRemove(void *data, wl_registry *registry, uint32_t name);

    static void onOutputGeometry(void *data, wl_output *output, int32_t x, int32_t y,
                                 int32_t physicalWidth, int32_t physicalHeight,
                                 int32_t subpixel, const char *make, const char *model,
                                 int32_t transform);
    static void onOutputMode(void *data, wl_output *output, uint32_t flags, int32_t width,
                             int32_t height, int32_t refresh);
    static void onOutputDone(void *data, wl_output *output);
    static void onOutputScale(void *data, wl_output *output, int32_t factor);

    void addOutput(wl_registry *registry, uint32_t name, uint32_t version);
    void reset();

    wl_display *m_display { nullptr };
    wl_registry *m_registry { nullptr };
    wl_shm *m_shm { nullptr };
    wl_seat *m_seat { nullptr };
    wl_output *m_output { nullptr };
    zwlr_screencopy_manager_v1 *m_screencopy { nullptr };
    zwp_virtual_keyboard_manager_v1 *m_virtualKeyboard { nullptr };
    zwlr_virtual_pointer_manager_v1 *m_virtualPointer { nullptr };
    ext_image_copy_capture_manager_v1 *m_imageCopyCapture { nullptr };
    ext_output_image_capture_source_manager_v1 *m_outputCaptureSource { nullptr };

    uint32_t m_screencopyVersion { 0 };
    uint32_t m_virtualPointerVersion { 0 };
    uint32_t m_outputWidth { 0 };
    uint32_t m_outputHeight { 0 };
    int32_t m_outputX { 0 };
    int32_t m_outputY { 0 };
    uint32_t m_outputScale { 1 };
    bool m_outputReady { false };
};

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core

#endif   // WAYLAND_CONNECTION_H
