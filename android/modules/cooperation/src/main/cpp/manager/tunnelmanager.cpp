// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tunnelmanager.h"

#include "log.h"
#include "session/tunnelproto.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

// Must match sessionproto.h: picojson stores integers as int64 when this is
// defined, and mixing the two layouts in one shared library breaks parsing.
#ifndef PICOJSON_USE_INT64
#define PICOJSON_USE_INT64
#endif
#include "picojson/picojson.h"

namespace {
constexpr const char *kRdpServiceId = "rdp";

bool setNonBlocking(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool parseStreamId(const picojson::object &object, uint32_t *id)
{
    const auto it = object.find("stream");
    if (it == object.end()) {
        DLOG("TunnelManager: json has no stream field");
        return false;
    }

#ifdef PICOJSON_USE_INT64
    if (it->second.is<int64_t>()) {
        const int64_t value = it->second.get<int64_t>();
        if (value < 1 || value > 4294967295LL)
            return false;
        *id = static_cast<uint32_t>(value);
        return true;
    }
#endif

    if (!it->second.is<double>()) {
        WLOG("TunnelManager: stream field is not a number");
        return false;
    }

    const double value = it->second.get<double>();
    if (!std::isfinite(value) || value < 1.0 || value > 4294967295.0
        || value != std::floor(value)) {
        DLOG("TunnelManager: stream value out of range: %f", value);
        return false;
    }

    *id = static_cast<uint32_t>(value);
    return true;
}
}   // namespace

TunnelManager::TunnelManager()
{
    if (::pipe(_wakePipe) != 0) {
        ELOG("TunnelManager: create wake pipe failed: %s", std::strerror(errno));
        _wakePipe[0] = _wakePipe[1] = -1;
        return;
    }
    setNonBlocking(_wakePipe[0]);
    setNonBlocking(_wakePipe[1]);
    _thread = std::thread(&TunnelManager::run, this);
}

TunnelManager::~TunnelManager()
{
    _stopping = true;
    wake();
    if (_thread.joinable())
        _thread.join();

    for (int &fd : _wakePipe) {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }
}

void TunnelManager::setSendHandler(SendHandler handler)
{
    // Must be set before the first startLocalForward(); the tunnel thread only
    // reads it afterwards.
    _send = std::move(handler);
}

int TunnelManager::startLocalForward(const std::string &serviceId)
{
    if (serviceId != kRdpServiceId) {
        WLOG("TunnelManager: service not allowed: %s", serviceId.c_str());
        return 0;
    }
    if (!_send || _wakePipe[1] < 0)
        return 0;

    Event event;
    event.type = Event::StartForward;
    event.serviceId = serviceId;
    event.result = std::make_shared<std::promise<int>>();
    auto future = event.result->get_future();
    postEvent(std::move(event));

    if (future.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
        WLOG("TunnelManager: start forward timed out");
        return 0;
    }
    return future.get();
}

void TunnelManager::stopLocalForward(const std::string &serviceId)
{
    if (_wakePipe[1] < 0)
        return;

    Event event;
    event.type = Event::StopForward;
    event.serviceId = serviceId;
    postEvent(std::move(event));
}

void TunnelManager::stopAll()
{
    if (_wakePipe[1] < 0)
        return;

    Event event;
    event.type = Event::StopAllForwards;
    postEvent(std::move(event));
}

void TunnelManager::onTunnelMessage(int mask, const std::string &payload)
{
    if (payload.size() > static_cast<size_t>(TUNNEL_MAX_FRAME_SIZE)) {
        WLOG("TunnelManager: drop oversized frame, mask:%d size:%zu", mask,
             payload.size());
        return;
    }

    Event event;
    event.type = Event::Frame;
    event.mask = mask;
    event.payload = payload;
    postEvent(std::move(event));
}

void TunnelManager::onPeerDisconnected()
{
    Event event;
    event.type = Event::PeerDisconnected;
    postEvent(std::move(event));
}

void TunnelManager::postEvent(Event event)
{
    {
        std::lock_guard<std::mutex> locker(_eventsMutex);
        if (_queuedBytes + event.payload.size() > kMaxQueuedBytes) {
            WLOG("TunnelManager: event queue overflow, closing streams");
            _events.clear();
            _queuedBytes = 0;
            Event overflow;
            overflow.type = Event::Overflow;
            _events.push_back(std::move(overflow));
        } else {
            _queuedBytes += event.payload.size();
            _events.push_back(std::move(event));
        }
    }
    wake();
}

void TunnelManager::wake()
{
    if (_wakePipe[1] < 0)
        return;

    const char byte = 1;
    const ssize_t bytes = ::write(_wakePipe[1], &byte, sizeof(byte));
    (void)bytes;
}

void TunnelManager::run()
{
    DLOG("TunnelManager: thread started");

    while (!_stopping) {
        std::vector<pollfd> fds;
        std::map<int, std::string> forwardByFd;
        std::map<int, uint32_t> streamByFd;

        fds.push_back(pollfd { _wakePipe[0], POLLIN, 0 });

        for (auto &entry : _forwards) {
            if (entry.second.fd < 0)
                continue;
            fds.push_back(pollfd { entry.second.fd, POLLIN, 0 });
            forwardByFd.insert(std::make_pair(entry.second.fd, entry.first));
        }

        for (auto &entry : _streams) {
            short events = 0;
            if (entry.second.ready && entry.second.unacked < kWindowSize)
                events |= POLLIN;
            if (!entry.second.pending.empty())
                events |= POLLOUT;
            fds.push_back(pollfd { entry.second.fd, events, 0 });
            streamByFd.insert(std::make_pair(entry.second.fd, entry.first));
        }

        const int timeout = (_forwards.empty() && _streams.empty()) ? -1 : kTickMs;
        const int ret = ::poll(fds.data(), fds.size(), timeout);
        if (ret < 0) {
            if (errno == EINTR)
                continue;
            ELOG("TunnelManager: poll failed: %s", std::strerror(errno));
            break;
        }

        const bool topologyChanged = drainEvents();
        checkDeadlines();
        if (topologyChanged)
            continue;

        for (size_t i = 1; i < fds.size(); ++i) {
            const short revents = fds[i].revents;
            if (revents == 0)
                continue;

            const auto forwardIt = forwardByFd.find(fds[i].fd);
            if (forwardIt != forwardByFd.end()) {
                const auto current = _forwards.find(forwardIt->second);
                if (current != _forwards.end() && (revents & POLLIN))
                    acceptConnections(current->first);
                continue;
            }

            const auto streamIt = streamByFd.find(fds[i].fd);
            if (streamIt == streamByFd.end())
                continue;

            const uint32_t id = streamIt->second;
            const auto current = _streams.find(id);
            if (current == _streams.end())
                continue;

            if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
                destroyStream(id, true, "socket error");
                continue;
            }

            if (revents & POLLOUT) {
                flushLocal(current->second);
                if (_streams.find(id) == _streams.end())
                    continue;
            }

            if (revents & POLLIN) {
                const auto stream = _streams.find(id);
                if (stream != _streams.end())
                    readLocal(stream->second);
            }
        }
    }

    closeAllStreams(false);
    for (auto &entry : _forwards) {
        if (entry.second.fd >= 0) {
            ::shutdown(entry.second.fd, SHUT_RDWR);
            ::close(entry.second.fd);
        }
    }
    _forwards.clear();
    DLOG("TunnelManager: thread stopped");
}

bool TunnelManager::drainEvents()
{
    char buffer[256];
    while (::read(_wakePipe[0], buffer, sizeof(buffer)) > 0) {
    }

    std::deque<Event> events;
    {
        std::lock_guard<std::mutex> locker(_eventsMutex);
        events.swap(_events);
        _queuedBytes = 0;
    }

    bool topologyChanged = false;
    for (auto &event : events) {
        const size_t forwards = _forwards.size();
        const size_t streams = _streams.size();
        handleEvent(event);
        if (_forwards.size() != forwards || _streams.size() != streams)
            topologyChanged = true;
    }
    return topologyChanged;
}

void TunnelManager::handleEvent(Event &event)
{
    switch (event.type) {
    case Event::Frame:
        switch (event.mask) {
        case TUNNEL_OPEN:
            handleOpen(event.payload);
            break;
        case TUNNEL_OPEN_ACK:
            handleOpenAck(event.payload);
            break;
        case TUNNEL_DATA:
            handleData(event.payload);
            break;
        case TUNNEL_ACK:
            handleAck(event.payload);
            break;
        case TUNNEL_CLOSE:
            handleClose(event.payload);
            break;
        default:
            break;
        }
        break;

    case Event::StartForward: {
        int port = 0;
        const auto existing = _forwards.find(event.serviceId);
        if (existing != _forwards.end()) {
            port = existing->second.port;
        } else if (_forwards.size() < kMaxForwards) {
            const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
                                    IPPROTO_TCP);
            if (fd >= 0) {
                const int reuse = 1;
                ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

                sockaddr_in address {};
                address.sin_family = AF_INET;
                address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                address.sin_port = 0;

                socklen_t length = sizeof(address);
                if (::bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0
                    && ::listen(fd, 8) == 0
                    && ::getsockname(fd, reinterpret_cast<sockaddr *>(&address), &length) == 0) {
                    port = ntohs(address.sin_port);
                    _forwards.insert(std::make_pair(event.serviceId, Forward { fd, static_cast<uint16_t>(port) }));
                    DLOG("TunnelManager: forwarding service %s on 127.0.0.1:%d",
                         event.serviceId.c_str(), port);
                } else {
                    ELOG("TunnelManager: listen failed: %s", std::strerror(errno));
                    ::close(fd);
                }
            } else {
                ELOG("TunnelManager: socket failed: %s", std::strerror(errno));
            }
        }

        if (event.result) {
            try {
                event.result->set_value(port);
            } catch (const std::future_error &) {
            }
        }
        break;
    }

    case Event::StopForward:
        closeForward(event.serviceId, true);
        break;

    case Event::StopAllForwards: {
        const auto services = _forwards;
        for (const auto &entry : services)
            closeForward(entry.first, true);
        break;
    }

    case Event::PeerDisconnected:
        DLOG("TunnelManager: peer disconnected");
        closeAllStreams(false);
        for (auto &entry : _forwards) {
            if (entry.second.fd >= 0) {
                ::shutdown(entry.second.fd, SHUT_RDWR);
                ::close(entry.second.fd);
            }
        }
        _forwards.clear();
        break;

    case Event::Overflow:
        closeAllStreams(false);
        break;
    }
}

void TunnelManager::acceptConnections(const std::string &serviceId)
{
    const auto current = _forwards.find(serviceId);
    if (current == _forwards.end())
        return;

    while (true) {
        const int fd = ::accept4(current->second.fd, nullptr, nullptr,
                                 SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                WLOG("TunnelManager: accept failed: %s", std::strerror(errno));
            break;
        }
        openStream(fd, serviceId);
    }
}

void TunnelManager::openStream(int fd, const std::string &serviceId)
{
    if (_streams.size() >= kMaxStreams) {
        WLOG("TunnelManager: too many streams, reject local connection");
        ::close(fd);
        return;
    }

    const int nodelay = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    const uint32_t id = nextStreamId();
    const std::string token = makeToken();

    Stream stream;
    stream.id = id;
    stream.serviceId = serviceId;
    stream.token = token;
    stream.fd = fd;
    stream.deadlineMs = nowMs() + kConnectTimeoutMs;
    _streams.insert(std::make_pair(id, std::move(stream)));

    if (!sendFrame(TUNNEL_OPEN, makeOpen(id, serviceId, token))) {
        destroyStream(id, false, "no session");
        return;
    }

    DLOG("TunnelManager: open stream %u service %s", id, serviceId.c_str());
}

void TunnelManager::handleOpen(const std::string &payload)
{
    picojson::value value;
    const std::string error = picojson::parse(value, payload);
    if (!error.empty() || !value.is<picojson::object>())
        return;

    const auto &object = value.get<picojson::object>();
    uint32_t id = 0;
    if (!parseStreamId(object, &id))
        return;

    const auto tokenIt = object.find("token");
    const std::string token = tokenIt != object.end() && tokenIt->second.is<std::string>()
            ? tokenIt->second.get<std::string>()
            : std::string();

    // The phone exposes no services to the PC in this release.
    WLOG("TunnelManager: reject open for unknown service, stream %u", id);
    sendFrame(TUNNEL_OPEN_ACK, makeOpenAck(id, false, token, "unknown service"));
}

void TunnelManager::handleOpenAck(const std::string &payload)
{
    picojson::value value;
    const std::string error = picojson::parse(value, payload);
    if (!error.empty() || !value.is<picojson::object>())
        return;

    const auto &object = value.get<picojson::object>();
    uint32_t id = 0;
    if (!parseStreamId(object, &id)) {
        WLOG("TunnelManager: invalid OPEN_ACK: %s", payload.c_str());
        return;
    }

    const auto streamIt = _streams.find(id);
    if (streamIt == _streams.end() || streamIt->second.ready)
        return;

    const auto tokenIt = object.find("token");
    if (tokenIt == object.end() || !tokenIt->second.is<std::string>()
        || tokenIt->second.get<std::string>() != streamIt->second.token) {
        WLOG("TunnelManager: stream %u token mismatch, ignore", id);
        return;
    }

    const auto okIt = object.find("ok");
    const bool ok = okIt != object.end() && okIt->second.is<bool>() && okIt->second.get<bool>();
    if (!ok) {
        std::string reason = "rejected";
        const auto reasonIt = object.find("reason");
        if (reasonIt != object.end() && reasonIt->second.is<std::string>())
            reason = reasonIt->second.get<std::string>();
        WLOG("TunnelManager: stream %u rejected: %s", id, reason.c_str());
        destroyStream(id, false, "rejected");
        return;
    }

    streamIt->second.ready = true;
    streamIt->second.deadlineMs = 0;
    DLOG("TunnelManager: stream %u opened", id);
    flushLocal(streamIt->second);
    if (_streams.find(id) != _streams.end())
        readLocal(_streams.find(id)->second);
}

void TunnelManager::handleData(const std::string &payload)
{
    if (payload.size() < 4)
        return;

    bool ok = false;
    const uint32_t id = readU32(payload, 0, &ok);
    if (!ok)
        return;

    const auto streamIt = _streams.find(id);
    if (streamIt == _streams.end() || !streamIt->second.ready)
        return;

    const std::string chunk = payload.substr(4);
    if (chunk.empty())
        return;

    if (streamIt->second.pending.size() + chunk.size() > kMaxPending) {
        WLOG("TunnelManager: stream %u pending overflow", id);
        destroyStream(id, true, "pending overflow");
        return;
    }

    streamIt->second.pending.append(chunk);
    flushLocal(streamIt->second);
}

void TunnelManager::handleAck(const std::string &payload)
{
    if (payload.size() < 8)
        return;

    bool ok = false;
    const uint32_t id = readU32(payload, 0, &ok);
    if (!ok)
        return;
    const uint32_t consumed = readU32(payload, 4, &ok);
    if (!ok)
        return;

    const auto streamIt = _streams.find(id);
    if (streamIt == _streams.end())
        return;

    streamIt->second.unacked = consumed >= streamIt->second.unacked
            ? 0
            : streamIt->second.unacked - consumed;

    if (streamIt->second.unacked < kWindowLowWater)
        readLocal(streamIt->second);
}

void TunnelManager::handleClose(const std::string &payload)
{
    if (payload.size() < 4)
        return;

    bool ok = false;
    const uint32_t id = readU32(payload, 0, &ok);
    if (!ok)
        return;

    destroyStream(id, false, "peer closed");
}

void TunnelManager::readLocal(Stream &stream)
{
    if (!stream.ready)
        return;

    while (stream.unacked < kWindowSize) {
        const int want = std::min<int>(kChunkSize, kWindowSize - static_cast<int>(stream.unacked));
        char buffer[kChunkSize];
        const ssize_t bytes = ::read(stream.fd, buffer, want);
        if (bytes > 0) {
            std::string frame;
            appendU32(frame, stream.id);
            frame.append(buffer, static_cast<size_t>(bytes));
            if (!sendFrame(TUNNEL_DATA, frame)) {
                destroyStream(stream.id, false, "send failed");
                return;
            }
            stream.unacked += static_cast<uint32_t>(bytes);
            continue;
        }

        if (bytes == 0) {
            destroyStream(stream.id, true, "local closed");
            return;
        }

        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return;

        destroyStream(stream.id, true, "read failed");
        return;
    }
}

void TunnelManager::flushLocal(Stream &stream)
{
    while (!stream.pending.empty()) {
        const ssize_t bytes = ::write(stream.fd, stream.pending.data(), stream.pending.size());
        if (bytes > 0) {
            stream.pending.erase(0, static_cast<size_t>(bytes));

            std::string ack;
            appendU32(ack, stream.id);
            appendU32(ack, static_cast<uint32_t>(bytes));
            if (!sendFrame(TUNNEL_ACK, ack)) {
                destroyStream(stream.id, false, "send failed");
                return;
            }
            continue;
        }

        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;

        destroyStream(stream.id, true, "write failed");
        return;
    }
}

void TunnelManager::destroyStream(uint32_t id, bool notifyPeer, const char *reason)
{
    const auto streamIt = _streams.find(id);
    if (streamIt == _streams.end())
        return;

    const int fd = streamIt->second.fd;
    _streams.erase(streamIt);

    if (fd >= 0) {
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
    }

    if (notifyPeer) {
        std::string frame;
        appendU32(frame, id);
        sendFrame(TUNNEL_CLOSE, frame);
    }

    DLOG("TunnelManager: stream %u closed: %s", id, reason ? reason : "");
}

void TunnelManager::closeForward(const std::string &serviceId, bool notifyPeer)
{
    const auto forwardIt = _forwards.find(serviceId);
    if (forwardIt == _forwards.end())
        return;

    const int fd = forwardIt->second.fd;
    _forwards.erase(forwardIt);

    if (fd >= 0) {
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
    }

    std::vector<uint32_t> ids;
    for (const auto &entry : _streams) {
        if (entry.second.serviceId == serviceId)
            ids.push_back(entry.first);
    }
    for (uint32_t id : ids)
        destroyStream(id, notifyPeer, "forward stopped");

    DLOG("TunnelManager: stopped forwarding service %s", serviceId.c_str());
}

void TunnelManager::closeAllStreams(bool notifyPeer)
{
    std::vector<uint32_t> ids;
    ids.reserve(_streams.size());
    for (const auto &entry : _streams)
        ids.push_back(entry.first);
    for (uint32_t id : ids)
        destroyStream(id, notifyPeer, "stopped");
}

void TunnelManager::checkDeadlines()
{
    if (_streams.empty())
        return;

    const int64_t now = nowMs();
    std::vector<uint32_t> expired;
    for (const auto &entry : _streams) {
        if (!entry.second.ready && entry.second.deadlineMs > 0
            && now >= entry.second.deadlineMs)
            expired.push_back(entry.first);
    }

    for (uint32_t id : expired)
        destroyStream(id, true, "open timeout");
}

bool TunnelManager::sendFrame(int mask, const std::string &payload)
{
    if (!_send)
        return false;
    return _send(mask, payload);
}

uint32_t TunnelManager::nextStreamId()
{
    static std::mutex mutex;
    static std::mt19937_64 engine(std::random_device {}());

    std::lock_guard<std::mutex> locker(mutex);
    for (;;) {
        const uint32_t id = static_cast<uint32_t>(engine());
        if (id != 0 && _streams.find(id) == _streams.end())
            return id;
    }
}

std::string TunnelManager::makeToken()
{
    static std::mutex mutex;
    static std::mt19937_64 engine(std::random_device {}());

    uint64_t first = 0;
    uint64_t second = 0;
    {
        std::lock_guard<std::mutex> locker(mutex);
        first = engine();
        second = engine();
    }

    char token[33];
    std::snprintf(token, sizeof(token), "%016llx%016llx",
                  static_cast<unsigned long long>(first),
                  static_cast<unsigned long long>(second));
    return std::string(token);
}

std::string TunnelManager::makeOpen(uint32_t id, const std::string &service,
                                    const std::string &token)
{
    char header[64];
    std::snprintf(header, sizeof(header), "{\"stream\":%u,\"service\":\"", id);
    std::string json(header);
    json.append(service);
    json.append("\",\"token\":\"");
    json.append(token);
    json.append("\"}");
    return json;
}

std::string TunnelManager::makeOpenAck(uint32_t id, bool ok, const std::string &token,
                                       const std::string &reason)
{
    char header[64];
    std::snprintf(header, sizeof(header), "{\"stream\":%u,\"ok\":", id);
    std::string json(header);
    json.append(ok ? "true" : "false");
    json.append(",\"token\":\"");
    json.append(token);
    json.append("\"");
    if (!reason.empty()) {
        json.append(",\"reason\":\"");
        json.append(reason);
        json.append("\"");
    }
    json.append("}");
    return json;
}

void TunnelManager::appendU32(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>((value >> 24) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>(value & 0xff));
}

uint32_t TunnelManager::readU32(const std::string &data, size_t offset, bool *ok)
{
    if (offset + 4 > data.size()) {
        if (ok)
            *ok = false;
        return 0;
    }

    if (ok)
        *ok = true;
    return (static_cast<uint32_t>(static_cast<unsigned char>(data[offset])) << 24)
            | (static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 16)
            | (static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 8)
            | static_cast<uint32_t>(static_cast<unsigned char>(data[offset + 3]));
}

int64_t TunnelManager::nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
