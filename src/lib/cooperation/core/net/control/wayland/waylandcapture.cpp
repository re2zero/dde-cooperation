// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandcapture.h"

#include "waylandconnection.h"

#include "common/log.h"

#include <wayland-client.h>

#include <screencopy-client-protocol.h>

#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace cooperation_core {
namespace control {
namespace wayland {

namespace {

uint32_t freeRdpFormatFromShm(uint32_t format)
{
    switch (format) {
    case WL_SHM_FORMAT_XRGB8888:
        return PIXEL_FORMAT_BGRX32;
    case WL_SHM_FORMAT_ARGB8888:
        return PIXEL_FORMAT_BGRA32;
    case WL_SHM_FORMAT_XBGR8888:
        return PIXEL_FORMAT_RGBX32;
    case WL_SHM_FORMAT_ABGR8888:
        return PIXEL_FORMAT_RGBA32;
    default:
        return 0;
    }
}

int createAnonymousFile(size_t size)
{
    int fd = static_cast<int>(syscall(SYS_memfd_create, "dde-cooperation-shadow",
                                      MFD_CLOEXEC));
    if (fd < 0)
        return -1;

    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }

    return fd;
}

}   // namespace

WaylandCapture::WaylandCapture(WaylandConnection *connection, rdpShadowSubsystem *subsystem)
    : m_subsystem(subsystem)
    , m_connection(connection)
{
}

WaylandCapture::~WaylandCapture()
{
    finishFrame();
    destroyBuffer();
}

bool WaylandCapture::init(QString *reason)
{
    if (!m_connection || !m_subsystem) {
        if (reason)
            *reason = QStringLiteral("capture context invalid");
        return false;
    }

    m_shm = m_connection->shm();
    m_manager = m_connection->screencopyManager();
    if (!m_shm || !m_manager || !m_connection->output()) {
        if (reason) {
            if (!m_shm)
                *reason = QStringLiteral("wl_shm missing");
            else if (!m_manager)
                *reason = QStringLiteral("wlr-screencopy manager missing");
            else
                *reason = QStringLiteral("wl_output missing");
        }
        return false;
    }

    return true;
}

void WaylandCapture::requestFrame()
{
    if (m_pending || !m_manager || !m_connection || !m_connection->output())
        return;

    m_yInverted = false;
    m_frame = zwlr_screencopy_manager_v1_capture_output(m_manager, 0,
                                                        m_connection->output());
    if (!m_frame) {
        WLOG << "phone control: screencopy capture request failed";
        return;
    }

    static const zwlr_screencopy_frame_v1_listener listener = {
        WaylandCapture::onBuffer,
        WaylandCapture::onFlags,
        WaylandCapture::onReady,
        WaylandCapture::onFailed,
        WaylandCapture::onDamage,
        WaylandCapture::onLinuxDmabuf,
        WaylandCapture::onBufferDone,
    };
    zwlr_screencopy_frame_v1_add_listener(m_frame, &listener, this);
    m_pending = true;
}

bool WaylandCapture::ensureBuffer(uint32_t format, uint32_t width, uint32_t height,
                                  uint32_t stride)
{
    if (m_buffer && m_format == format && m_width == width && m_height == height
        && m_stride == stride) {
        return true;
    }

    destroyBuffer();

    if (width == 0 || height == 0 || stride == 0)
        return false;

    const size_t size = static_cast<size_t>(stride) * height;
    if (size == 0 || size > (1ULL << 32))
        return false;

    const int fd = createAnonymousFile(size);
    if (fd < 0) {
        WLOG << "phone control: cannot create shm backing file";
        return false;
    }

    void *data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        close(fd);
        WLOG << "phone control: cannot map shm buffer";
        return false;
    }

    wl_shm_pool *pool = wl_shm_create_pool(m_shm, fd, static_cast<int32_t>(size));
    if (!pool) {
        munmap(data, size);
        close(fd);
        return false;
    }

    wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, static_cast<int32_t>(width),
                                                 static_cast<int32_t>(height),
                                                 static_cast<int32_t>(stride), format);
    wl_shm_pool_destroy(pool);
    close(fd);

    if (!buffer) {
        munmap(data, size);
        return false;
    }

    m_buffer = buffer;
    m_data = static_cast<uint8_t *>(data);
    m_size = size;
    m_format = format;
    m_width = width;
    m_height = height;
    m_stride = stride;
    return true;
}

void WaylandCapture::destroyBuffer()
{
    if (m_buffer) {
        wl_buffer_destroy(m_buffer);
        m_buffer = nullptr;
    }
    if (m_data) {
        munmap(m_data, m_size);
        m_data = nullptr;
    }
    m_size = 0;
    m_format = 0;
    m_width = 0;
    m_height = 0;
    m_stride = 0;
}

void WaylandCapture::processFrame()
{
    if (!m_subsystem || !m_subsystem->server || !m_data)
        return;

    rdpShadowServer *server = m_subsystem->server;
    rdpShadowSurface *surface = server->surface;
    if (!surface || surface->width == 0 || surface->height == 0)
        return;

    if (ArrayList_Count(server->clients) < 1)
        return;

    const uint32_t sourceFormat = freeRdpFormatFromShm(m_format);
    if (sourceFormat == 0) {
        WLOG << "phone control: unsupported screencopy format" << m_format;
        return;
    }

    const uint8_t *source = m_data;
    uint32_t sourceStride = m_stride;
    if (m_yInverted) {
        m_flipped.resize(m_size);
        for (uint32_t y = 0; y < m_height; ++y) {
            const uint8_t *srcRow = m_data + static_cast<size_t>(m_height - 1 - y) * m_stride;
            std::memcpy(m_flipped.data() + static_cast<size_t>(y) * m_stride, srcRow,
                        m_stride);
        }
        source = m_flipped.data();
        sourceStride = m_stride;
    }

    RECTANGLE_16 rect {};
    bool notify = false;
    EnterCriticalSection(&surface->lock);

    const int changed = shadow_capture_compare_with_format(
            surface->data, surface->format, surface->scanline, surface->width,
            surface->height, source, sourceFormat, sourceStride, &rect);
    if (changed <= 0) {
        LeaveCriticalSection(&surface->lock);
        if (changed < 0)
            WLOG << "phone control: screencopy compare failed";
        return;
    }

    RECTANGLE_16 surfaceRect {};
    surfaceRect.right = static_cast<UINT16>(std::min<uint32_t>(surface->width, 0xFFFF));
    surfaceRect.bottom = static_cast<UINT16>(std::min<uint32_t>(surface->height, 0xFFFF));
    shadow_capture_align_clip_rect(&rect, &surfaceRect);

    const uint32_t width = rect.right - rect.left;
    const uint32_t height = rect.bottom - rect.top;
    if (width > 0 && height > 0) {
        const BOOL copied = freerdp_image_copy_no_overlap(
                surface->data, surface->format, surface->scanline, rect.left, rect.top,
                width, height, source, sourceFormat, sourceStride, rect.left, rect.top,
                nullptr, FREERDP_FLIP_NONE);
        if (copied) {
            region16_union_rect(&surface->invalidRegion, &surface->invalidRegion, &rect);
            notify = true;
        } else {
            WLOG << "phone control: screencopy surface copy failed";
        }
    }

    LeaveCriticalSection(&surface->lock);

    if (notify) {
        // Clients read surface->data while consuming this notification; calling
        // it under the surface lock deadlocks the capture thread (the first
        // frame never returns). Match the X11 subsystem: publish after unlock,
        // then clear the invalid region under the lock.
        shadow_subsystem_frame_update(m_subsystem);
        EnterCriticalSection(&surface->lock);
        region16_clear(&surface->invalidRegion);
        LeaveCriticalSection(&surface->lock);
    }
}

void WaylandCapture::finishFrame()
{
    if (m_frame) {
        zwlr_screencopy_frame_v1_destroy(m_frame);
        m_frame = nullptr;
    }
    m_pending = false;
}

void WaylandCapture::onBuffer(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t format,
                              uint32_t width, uint32_t height, uint32_t stride)
{
    Q_UNUSED(frame)

    auto *self = static_cast<WaylandCapture *>(data);
    if (!self)
        return;
    self->ensureBuffer(format, width, height, stride);
}

void WaylandCapture::onFlags(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t flags)
{
    Q_UNUSED(frame)

    auto *self = static_cast<WaylandCapture *>(data);
    if (self)
        self->m_yInverted = (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
}

void WaylandCapture::onReady(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t tvSecHi,
                             uint32_t tvSecLo, uint32_t tvNsec)
{
    Q_UNUSED(frame)
    Q_UNUSED(tvSecHi)
    Q_UNUSED(tvSecLo)
    Q_UNUSED(tvNsec)

    auto *self = static_cast<WaylandCapture *>(data);
    if (!self)
        return;
    self->processFrame();
    self->finishFrame();
}

void WaylandCapture::onFailed(void *data, zwlr_screencopy_frame_v1 *frame)
{
    Q_UNUSED(frame)

    auto *self = static_cast<WaylandCapture *>(data);
    if (!self)
        return;
    WLOG << "phone control: screencopy frame failed";
    self->finishFrame();
}

void WaylandCapture::onDamage(void *data, zwlr_screencopy_frame_v1 *frame, uint32_t x,
                              uint32_t y, uint32_t width, uint32_t height)
{
    Q_UNUSED(data)
    Q_UNUSED(frame)
    Q_UNUSED(x)
    Q_UNUSED(y)
    Q_UNUSED(width)
    Q_UNUSED(height)
}

void WaylandCapture::onLinuxDmabuf(void *data, zwlr_screencopy_frame_v1 *frame,
                                   uint32_t format, uint32_t width, uint32_t height)
{
    Q_UNUSED(data)
    Q_UNUSED(frame)
    Q_UNUSED(format)
    Q_UNUSED(width)
    Q_UNUSED(height)
}

void WaylandCapture::onBufferDone(void *data, zwlr_screencopy_frame_v1 *frame)
{
    Q_UNUSED(frame)

    auto *self = static_cast<WaylandCapture *>(data);
    if (!self || !self->m_frame)
        return;
    if (!self->m_buffer) {
        // No usable wl_shm buffer: end the frame instead of leaving it
        // pending forever. The next request retries buffer creation.
        WLOG << "phone control: screencopy frame has no shm buffer";
        self->finishFrame();
        return;
    }

    zwlr_screencopy_frame_v1_copy(self->m_frame, self->m_buffer);
}

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core
