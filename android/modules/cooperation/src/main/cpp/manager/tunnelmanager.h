// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef ANDROID_TUNNELMANAGER_H
#define ANDROID_TUNNELMANAGER_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// Phone side of the cooperation stream tunnel.
//
// The phone can only be reached behind NAT, so it exposes a loopback port and
// asks the PC to connect to a registered service. This is the same protocol as
// the PC TunnelManager (src/lib/common/manager/tunnelmanager.cpp):
//
//   OPEN / OPEN_ACK  JSON frames
//   DATA / ACK / CLOSE  big-endian binary frames
//
// Only services explicitly allowed here can be forwarded; the peer can never
// ask the phone to dial an arbitrary host or port.
class TunnelManager
{
public:
    // Returns false when the frame could not be handed to the session.
    using SendHandler = std::function<bool(int mask, const std::string &payload)>;

    TunnelManager();
    ~TunnelManager();

    TunnelManager(const TunnelManager &) = delete;
    TunnelManager &operator=(const TunnelManager &) = delete;

    void setSendHandler(SendHandler handler);

    // Listens on 127.0.0.1:0 and returns the port, or 0 on failure.
    int startLocalForward(const std::string &serviceId);
    void stopLocalForward(const std::string &serviceId);
    void stopAll();

    // Called from the session thread; must not block.
    void onTunnelMessage(int mask, const std::string &payload);
    void onPeerDisconnected();

private:
    struct Event {
        enum Type {
            Frame,
            StartForward,
            StopForward,
            StopAllForwards,
            PeerDisconnected,
            Overflow,
        };

        Type type { Frame };
        int mask { 0 };
        std::string payload;
        std::string serviceId;
        std::shared_ptr<std::promise<int>> result;
    };

    struct Stream {
        uint32_t id { 0 };
        std::string serviceId;
        std::string token;
        int fd { -1 };
        bool ready { false };
        std::string pending;          // bytes waiting for the local socket
        uint32_t unacked { 0 };       // bytes sent to the peer, not acked yet
        int64_t deadlineMs { 0 };     // OPEN_ACK deadline
    };

    struct Forward {
        int fd { -1 };
        uint16_t port { 0 };
    };

    void run();
    bool drainEvents();
    void handleEvent(Event &event);
    void acceptConnections(const std::string &serviceId);
    void openStream(int fd, const std::string &serviceId);

    void handleOpen(const std::string &payload);
    void handleOpenAck(const std::string &payload);
    void handleData(const std::string &payload);
    void handleAck(const std::string &payload);
    void handleClose(const std::string &payload);

    void readLocal(Stream &stream);
    void flushLocal(Stream &stream);
    void destroyStream(uint32_t id, bool notifyPeer, const char *reason);
    void closeForward(const std::string &serviceId, bool notifyPeer);
    void closeAllStreams(bool notifyPeer);
    void checkDeadlines();

    bool sendFrame(int mask, const std::string &payload);
    void postEvent(Event event);
    void wake();

    uint32_t nextStreamId();
    static std::string makeToken();
    static std::string makeOpen(uint32_t id, const std::string &service,
                                const std::string &token);
    static std::string makeOpenAck(uint32_t id, bool ok, const std::string &token,
                                   const std::string &reason);
    static void appendU32(std::string &out, uint32_t value);
    static uint32_t readU32(const std::string &data, size_t offset, bool *ok = nullptr);
    static int64_t nowMs();

    static constexpr int kChunkSize = 16 * 1024;
    static constexpr int kWindowSize = 256 * 1024;
    static constexpr int kWindowLowWater = 64 * 1024;
    static constexpr size_t kMaxPending = 1024 * 1024;
    static constexpr size_t kMaxQueuedBytes = 16 * 1024 * 1024;
    static constexpr int kConnectTimeoutMs = 5000;
    static constexpr int kTickMs = 200;
    static constexpr size_t kMaxStreams = 16;
    static constexpr size_t kMaxForwards = 4;

    SendHandler _send;
    std::thread _thread;
    std::atomic<bool> _stopping { false };
    int _wakePipe[2] { -1, -1 };

    std::mutex _eventsMutex;
    std::deque<Event> _events;
    size_t _queuedBytes { 0 };

    // Accessed only from the tunnel thread.
    std::map<std::string, Forward> _forwards;
    std::map<uint32_t, Stream> _streams;
};

#endif   // ANDROID_TUNNELMANAGER_H
