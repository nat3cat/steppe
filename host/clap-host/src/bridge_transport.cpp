// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "bridge_transport.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>

namespace supple::host::bridge {

namespace {

#if !defined(_WIN32)
bool ready(int socket, short events, Deadline deadline) {
    for (;;) {
        int timeout = -1;
        if (deadline != Deadline::max()) {
            const auto remaining = deadline - std::chrono::steady_clock::now();
            if (remaining <= Deadline::duration::zero()) return false;
            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
            timeout = static_cast<int>(std::min<std::int64_t>(ms, INT32_MAX));
        }
        pollfd pfd{socket, events, 0};
        const int result = ::poll(&pfd, 1, timeout);
        if (result < 0 && errno == EINTR) continue;
        return result > 0 && (pfd.revents & events);
    }
}
bool writeAll(int s, const void* data, std::size_t n, int fd, Deadline deadline) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    bool fdPending = fd >= 0;
    while (n > 0) {
        if (!ready(s, POLLOUT, deadline)) return false;
        iovec iov{const_cast<std::uint8_t*>(p), n};
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))];
        if (fdPending) {
            std::memset(control, 0, sizeof control);
            msg.msg_control = control;
            msg.msg_controllen = sizeof control;
            cmsghdr* c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int));
            std::memcpy(CMSG_DATA(c), &fd, sizeof(int));
        }
        const ssize_t w = ::sendmsg(s, &msg,
#if defined(__linux__)
                                    MSG_NOSIGNAL | MSG_DONTWAIT
#else
                                    MSG_DONTWAIT
#endif
        );
        if (w < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
        if (w == 0) return false;
        fdPending = false;
        p += w;
        n -= static_cast<std::size_t>(w);
    }
    return true;
}

bool readAll(int s, void* data, std::size_t n, int* fd, Deadline deadline, int* descriptorCount) {
    auto* p = static_cast<std::uint8_t*>(data);
    while (n > 0) {
        if (!ready(s, POLLIN, deadline)) return false;
        iovec iov{p, n};
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)];
        if (fd) {
            msg.msg_control = control;
            msg.msg_controllen = sizeof control;
        }
        const ssize_t r = ::recvmsg(s, &msg,
#if defined(__linux__)
                                    MSG_CMSG_CLOEXEC | MSG_DONTWAIT
#else
                                    MSG_DONTWAIT
#endif
        );
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return false;
        }
        if (r == 0) return false;  // the peer is gone
        if (fd) {
            for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
                if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
                const auto count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (std::size_t i = 0; i < count; ++i) {
                    if (descriptorCount) ++*descriptorCount;
                    int received = -1;
                    std::memcpy(&received, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
#if defined(__APPLE__)
                    if (::fcntl(received, F_SETFD, FD_CLOEXEC) != 0) {
                        ::close(received);
                        return false;
                    }
#endif
                    if (*fd < 0)
                        *fd = received;
                    else
                        ::close(received);
                }
            }
            if (msg.msg_flags & MSG_CTRUNC) return false;
        }
        p += r;
        n -= static_cast<std::size_t>(r);
    }
    return true;
}

#endif
}  // namespace

std::optional<Error> tooLarge(const std::vector<std::uint8_t>& payload, std::size_t most) {
    if (payload.size() <= most) return {};
    return Error("bridge.message_size",
                 "the plug-in's state is larger than the " + std::to_string(most >> 20) +
                     " MiB that pass between the app and a plug-in's own process",
                 "/instance", "fx.set isolation in_process has no such bound");
}

bool sendFrame(Control socket, std::uint32_t head, std::uint32_t instance,
               const std::vector<std::uint8_t>& payload, Resource fd, int timeoutMs) {
    if (payload.size() > kMaxMessage) return false;
    auto deadline = deadlineAfter(timeoutMs);
    std::uint32_t prefix[3] = {static_cast<std::uint32_t>(payload.size()), head, instance};
#if defined(_WIN32)
    const auto attachment = static_cast<std::uint64_t>(fd);
    if (!socket || !socket->write(prefix, sizeof(prefix), deadline) ||
        !socket->write(&attachment, sizeof(attachment), deadline))
        return false;
#else
    if (!writeAll(socket, prefix, sizeof prefix, fd, deadline)) return false;
#endif
    for (std::size_t at = 0; at < payload.size(); at += kFramePart) {
        const std::size_t part = std::min(kFramePart, payload.size() - at);
        if (at) deadline = deadlineAfter(timeoutMs);
#if defined(_WIN32)
        if (!socket->write(payload.data() + at, part, deadline)) return false;
#else
        if (!writeAll(socket, payload.data() + at, part, -1, deadline)) return false;
#endif
    }
    return true;
}

bool recvFrame(Control socket, std::uint32_t& head, std::uint32_t& instance,
               std::vector<std::uint8_t>& payload, Resource* fd, int timeoutMs,
               int* descriptorCount) {
    auto deadline = deadlineAfter(timeoutMs);
    if (fd) *fd = -1;
    if (descriptorCount) *descriptorCount = 0;
    auto fail = [&] {
        if (fd && *fd >= 0) {
            closeResource(*fd);
            *fd = -1;
        }
        return false;
    };
    std::uint32_t prefix[3] = {0, 0, 0};
#if defined(_WIN32)
    std::uint64_t attachment = static_cast<std::uint64_t>(noResource);
    if (!socket || !socket->read(prefix, sizeof(prefix), deadline) ||
        !socket->read(&attachment, sizeof(attachment), deadline))
        return fail();
    const auto resource = static_cast<Resource>(attachment);
    if (resource != noResource) {
        // The bridge cannot duplicate into the parent. A reply containing a
        // numeric handle is a protocol violation, never authority to close a
        // parent handle chosen by untrusted plugin code.
        if (!socket->acceptsResources()) {
            socket->rejectResource();
            return false;
        }
        if (descriptorCount) *descriptorCount = 1;
        if (fd)
            *fd = resource;
        else
            closeResource(resource);
    }
#else
    if (!readAll(socket, prefix, sizeof prefix, fd, deadline, descriptorCount)) return fail();
#endif
    if (prefix[0] > kMaxMessage) return fail();
    head = prefix[1];
    instance = prefix[2];
    // Grown as it arrives: a size alone, which may be a corrupted peer's, takes no memory.
    payload.clear();
    while (payload.size() < prefix[0]) {
        const std::size_t at = payload.size();
        const std::size_t part = std::min(kFramePart, prefix[0] - at);
        if (at) deadline = deadlineAfter(timeoutMs);
        payload.resize(at + part);
#if defined(_WIN32)
        if (!socket->read(payload.data() + at, part, deadline)) return fail();
#else
        if (!readAll(socket, payload.data() + at, part, fd, deadline, descriptorCount))
            return fail();
#endif
    }
    return true;
}

}  // namespace supple::host::bridge
