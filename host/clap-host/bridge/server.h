// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The bridge's main thread: the plug-ins it hosts, their main-thread work, and the host's
// requests of them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "../src/bridge_messages.h"
#include "../src/bridge_notifications.h"
#include "../src/bridge_transport.h"
#include "hosted_instance.h"
#include "supple/base/main_thread_wake.h"

namespace supple::host::bridge {

// A descriptor or handle a request came with: closed unless it is kept.
class Attachment {
  public:
    explicit Attachment(Resource resource) : resource_(resource) {}
    ~Attachment() {
        if (there()) closeResource(resource_);
    }
    Attachment(const Attachment&) = delete;
    Attachment& operator=(const Attachment&) = delete;
    bool there() const { return resource_ != noResource; }
    Resource get() const { return resource_; }
    Resource keep() { return std::exchange(resource_, noResource); }

  private:
    Resource resource_;
};

// What goes back for a request: the encoded reply, or the encoded error.
struct Answer {
    ReplyStatus status = ReplyStatus::Ok;
    Bytes payload;
};

class Server {
  public:
    explicit Server(Control control, std::size_t maxAnswer = kMaxMessage)
        : control_(control), maxAnswer_(maxAnswer) {}
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Serves until the host closes the control socket. The process's exit code.
    int run();

  private:
    using Payload = std::span<const std::uint8_t>;

    // One pass: what the plug-ins asked for, then a wait for them or the host. False to end.
    bool pass();
    // Reads one request and answers it. False when the host is gone.
    bool readRequest();
    Answer handle(Op op, std::uint32_t to, Payload payload, Attachment& sent);
    Answer handleOwn(Op op, Payload payload, Attachment& sent);
    Answer handleInstance(Op op, std::uint32_t to, Payload payload, Attachment& sent);

    Result<std::uint32_t> subscribe(const msg::Subscribe& request, Attachment& sent);
    Result<std::vector<std::uint32_t>> acknowledge();
    Status keepRun(const msg::KeepRun& request, Attachment& sent);
    Result<msg::Created> create(const msg::Create& request);

    // Something of `instance` is new.
    void publish(std::uint32_t instance);
    // Signals the host, once until it acknowledges. False when it is gone.
    bool announce();

    const Control control_;
    const std::size_t maxAnswer_;
    MainThreadWake wake_;  // outlives every instance and its callback threads
    std::map<std::uint32_t, std::unique_ptr<HostedInstance>> instances_;
    std::uint32_t nextId_ = 1;

    Resource outward_ = noResource;  // what announce() signals; there once subscribed
    NotificationLatch latch_;
    std::vector<std::uint32_t> published_;  // since the last acknowledgement, each once
    bool runKept_ = false;
};

}  // namespace supple::host::bridge
