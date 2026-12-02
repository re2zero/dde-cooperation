// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "waylandshadowsubsystem.h"

#include "waylandcapture.h"
#include "waylandconnection.h"
#include "waylandinput.h"

#include "common/log.h"

#include <wayland-client.h>

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>

namespace cooperation_core {
namespace control {
namespace wayland {

namespace {

struct WaylandContext {
    WaylandConnection connection;
    std::unique_ptr<WaylandCapture> capture;
    std::unique_ptr<WaylandInput> input;
    std::thread thread;
    std::atomic<bool> running { false };
    std::atomic<bool> started { false };
    std::mutex startMutex;
    std::condition_variable startCv;
    QString startError;
};

struct WaylandShadowSubsystem {
    rdpShadowSubsystem common {};
    WaylandContext *ctx { nullptr };
};

WaylandShadowSubsystem *fromCommon(rdpShadowSubsystem *subsystem)
{
    return reinterpret_cast<WaylandShadowSubsystem *>(subsystem);
}

BOOL onSynchronize(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT32 flags)
{
    Q_UNUSED(subsystem)
    Q_UNUSED(client)
    Q_UNUSED(flags)
    return TRUE;
}

BOOL onKeyboard(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT16 flags,
                UINT8 code)
{
    Q_UNUSED(client)

    auto *self = fromCommon(subsystem);
    if (self && self->ctx && self->ctx->input)
        self->ctx->input->postKeyboard(flags, code);
    return TRUE;
}

BOOL onUnicodeKeyboard(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT16 flags,
                       UINT16 code)
{
    Q_UNUSED(client)

    auto *self = fromCommon(subsystem);
    if (self && self->ctx && self->ctx->input)
        self->ctx->input->postUnicode(flags, code);
    return TRUE;
}

BOOL onMouse(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT16 flags, UINT16 x,
             UINT16 y)
{
    Q_UNUSED(client)

    auto *self = fromCommon(subsystem);
    if (self && self->ctx && self->ctx->input)
        self->ctx->input->postMouse(flags, x, y);
    return TRUE;
}

BOOL onRelativeMouse(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT16 flags,
                     INT16 xDelta, INT16 yDelta)
{
    Q_UNUSED(client)

    auto *self = fromCommon(subsystem);
    if (self && self->ctx && self->ctx->input)
        self->ctx->input->postRelative(flags, xDelta, yDelta);
    return TRUE;
}

BOOL onExtendedMouse(rdpShadowSubsystem *subsystem, rdpShadowClient *client, UINT16 flags,
                     UINT16 x, UINT16 y)
{
    Q_UNUSED(client)

    auto *self = fromCommon(subsystem);
    if (self && self->ctx && self->ctx->input)
        self->ctx->input->postExtended(flags, x, y);
    return TRUE;
}

void processSubsystemMessages(WaylandShadowSubsystem *subsystem, WaylandContext *ctx)
{
    if (!subsystem || !ctx || !subsystem->common.MsgPipe)
        return;

    wMessage message {};
    while (MessageQueue_Peek(subsystem->common.MsgPipe->In, &message, TRUE)) {
        if (message.id == SHADOW_MSG_IN_REFRESH_REQUEST_ID) {
            // A client has just activated or requested a full refresh. The
            // compositor frame may be unchanged since the previous client, so
            // republish the current surface instead of waiting for a diff.
            shadow_subsystem_frame_update(&subsystem->common);
        } else if (message.id == WMQ_QUIT) {
            ctx->running.store(false);
        }
        if (message.Free)
            message.Free(&message);
    }
}

void runCaptureLoop(WaylandShadowSubsystem *subsystem)
{
    WaylandContext *ctx = subsystem ? subsystem->ctx : nullptr;
    if (!ctx)
        return;

    QString reason;
    if (!ctx->connection.connectDisplay(&reason, true, true)) {
        WLOG << "phone control: Wayland capture connect failed:" << reason.toStdString();
        ctx->startError = reason;
        ctx->running.store(false);
        {
            std::lock_guard<std::mutex> lock(ctx->startMutex);
            ctx->started.store(true);
        }
        ctx->startCv.notify_all();
        return;
    }

    ctx->capture = std::make_unique<WaylandCapture>(&ctx->connection, &subsystem->common);
    if (!ctx->capture->init(&reason)) {
        WLOG << "phone control: Wayland capture init failed:" << reason.toStdString();
        ctx->startError = reason;
        ctx->running.store(false);
        {
            std::lock_guard<std::mutex> lock(ctx->startMutex);
            ctx->started.store(true);
        }
        ctx->startCv.notify_all();
        return;
    }

    ctx->input = std::make_unique<WaylandInput>(&ctx->connection, &subsystem->common);
    if (!ctx->input->init(&reason)) {
        // A control session without input is not usable; fail it instead of
        // advertising a view-only stream that silently drops every event.
        WLOG << "phone control: Wayland input init failed:" << reason.toStdString();
        ctx->startError = reason;
        ctx->running.store(false);
        {
            std::lock_guard<std::mutex> lock(ctx->startMutex);
            ctx->started.store(true);
        }
        ctx->startCv.notify_all();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(ctx->startMutex);
        ctx->started.store(true);
    }
    ctx->startCv.notify_all();

    auto *display = ctx->connection.display();
    const int waylandFd = display ? wl_display_get_fd(display) : -1;
    const int inputFd = ctx->input ? ctx->input->eventFd() : -1;

    auto nextFrame = std::chrono::steady_clock::now();
    while (ctx->running.load()) {
        processSubsystemMessages(subsystem, ctx);
        if (!ctx->running.load())
            break;

        if (display) {
            wl_display_dispatch_pending(display);
            wl_display_flush(display);
        }

        struct pollfd fds[2] = {
            { waylandFd, POLLIN, 0 },
            { inputFd, POLLIN, 0 },
        };
        const int nfds = inputFd >= 0 ? 2 : 1;
        const int rc = poll(fds, static_cast<nfds_t>(nfds), 16);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            WLOG << "phone control: Wayland capture poll failed";
            ctx->running.store(false);
            break;
        }

        if (waylandFd >= 0 && (fds[0].revents & (POLLIN | POLLERR | POLLHUP))) {
            if (wl_display_dispatch(display) < 0) {
                WLOG << "phone control: Wayland display dispatch failed";
                ctx->running.store(false);
                break;
            }
        }

        if (inputFd >= 0 && (fds[1].revents & POLLIN)) {
            uint64_t value = 0;
            const ssize_t n = read(inputFd, &value, sizeof(value));
            Q_UNUSED(n)
        }
        if (ctx->input)
            ctx->input->dispatch();

        const auto now = std::chrono::steady_clock::now();
        const auto *server = subsystem->common.server;
        const bool hasClient = server && server->clients
                && ArrayList_Count(server->clients) > 0;
        if (hasClient && ctx->capture && !ctx->capture->framePending()
            && now >= nextFrame) {
            uint32_t fps = subsystem->common.captureFrameRate;
            if (fps == 0)
                fps = 16;
            fps = std::max<uint32_t>(1, std::min<uint32_t>(fps, 30));
            ctx->capture->requestFrame();
            nextFrame = now + std::chrono::milliseconds(1000 / fps);
        }
    }

    // Resources stay alive until subsystemUninit(): FreeRDP stops the
    // subsystem before it drains connected clients, and those client threads
    // can still deliver input callbacks.
}

rdpShadowSubsystem *subsystemNew()
{
    auto *subsystem = static_cast<WaylandShadowSubsystem *>(
            std::calloc(1, sizeof(WaylandShadowSubsystem)));
    if (!subsystem)
        return nullptr;

    subsystem->ctx = new WaylandContext;
    subsystem->common.SynchronizeEvent = &onSynchronize;
    subsystem->common.KeyboardEvent = &onKeyboard;
    subsystem->common.UnicodeKeyboardEvent = &onUnicodeKeyboard;
    subsystem->common.MouseEvent = &onMouse;
    subsystem->common.RelMouseEvent = &onRelativeMouse;
    subsystem->common.ExtendedMouseEvent = &onExtendedMouse;
    return &subsystem->common;
}

UINT32 enumerateMonitors(MONITOR_DEF *monitors, UINT32 maxMonitors)
{
    if (!monitors || maxMonitors == 0)
        return 0;

    WaylandConnection connection;
    QString reason;
    if (!connection.connectDisplay(&reason, false, false)) {
        WLOG << "phone control: Wayland monitor enumeration failed:"
             << reason.toStdString();
        return 0;
    }

    const UINT32 width = connection.outputWidth();
    const UINT32 height = connection.outputHeight();
    if (width == 0 || height == 0)
        return 0;

    monitors[0].left = 0;
    monitors[0].top = 0;
    monitors[0].right = static_cast<INT32>(width) - 1;
    monitors[0].bottom = static_cast<INT32>(height) - 1;
    monitors[0].flags = 1;
    return 1;
}

int subsystemInit(rdpShadowSubsystem *subsystem)
{
    auto *self = fromCommon(subsystem);
    if (!self || !self->ctx)
        return -1;

    WaylandConnection connection;
    QString reason;
    if (!connection.connectDisplay(&reason, true, true)) {
        WLOG << "phone control: Wayland subsystem init failed:" << reason.toStdString();
        return -1;
    }

    const UINT32 width = connection.outputWidth();
    const UINT32 height = connection.outputHeight();
    if (width == 0 || height == 0)
        return -1;

    subsystem->numMonitors = 1;
    subsystem->monitors[0].left = 0;
    subsystem->monitors[0].top = 0;
    subsystem->monitors[0].right = static_cast<INT32>(width) - 1;
    subsystem->monitors[0].bottom = static_cast<INT32>(height) - 1;
    subsystem->monitors[0].flags = 1;
    subsystem->virtualScreen = subsystem->monitors[0];
    subsystem->captureFrameRate = 16;
    return 1;
}

int subsystemStart(rdpShadowSubsystem *subsystem)
{
    auto *self = fromCommon(subsystem);
    if (!self || !self->ctx)
        return -1;

    WaylandContext *ctx = self->ctx;
    if (ctx->running.exchange(true))
        return 1;

    ctx->started.store(false);
    ctx->startError.clear();

    try {
        ctx->thread = std::thread(runCaptureLoop, self);
    } catch (...) {
        ctx->running.store(false);
        return -1;
    }

    std::unique_lock<std::mutex> lock(ctx->startMutex);
    if (!ctx->startCv.wait_for(lock, std::chrono::seconds(5),
                               [ctx] { return ctx->started.load(); })) {
        ctx->running.store(false);
        lock.unlock();
        if (ctx->thread.joinable())
            ctx->thread.join();
        return -1;
    }

    if (!ctx->startError.isEmpty()) {
        ctx->running.store(false);
        lock.unlock();
        if (ctx->thread.joinable())
            ctx->thread.join();
        return -1;
    }

    return 1;
}

int subsystemStop(rdpShadowSubsystem *subsystem)
{
    auto *self = fromCommon(subsystem);
    if (!self || !self->ctx)
        return -1;

    WaylandContext *ctx = self->ctx;
    ctx->running.store(false);
    if (ctx->thread.joinable())
        ctx->thread.join();
    return 1;
}

int subsystemUninit(rdpShadowSubsystem *subsystem)
{
    auto *self = fromCommon(subsystem);
    if (!self || !self->ctx)
        return -1;

    subsystemStop(subsystem);

    // shadow_server_uninit() calls this after shadow_server_stop() has drained
    // the clients, so no input callback can race with the destruction here.
    if (self->ctx->input)
        self->ctx->input.reset();
    if (self->ctx->capture)
        self->ctx->capture.reset();
    self->ctx->connection.disconnect();
    return 1;
}

void subsystemFree(rdpShadowSubsystem *subsystem)
{
    auto *self = fromCommon(subsystem);
    if (!self)
        return;

    subsystemUninit(subsystem);
    delete self->ctx;
    self->ctx = nullptr;
    std::free(self);
}

}   // namespace

bool probe(QString *reason)
{
    WaylandConnection connection;
    return connection.connectDisplay(reason, true, true);
}

int subsystemEntry(RDP_SHADOW_ENTRY_POINTS *points)
{
    if (!points)
        return -1;

    points->New = &subsystemNew;
    points->Free = &subsystemFree;
    points->Init = &subsystemInit;
    points->Uninit = &subsystemUninit;
    points->Start = &subsystemStart;
    points->Stop = &subsystemStop;
    points->EnumMonitors = &enumerateMonitors;
    return 1;
}

}   // namespace wayland
}   // namespace control
}   // namespace cooperation_core
