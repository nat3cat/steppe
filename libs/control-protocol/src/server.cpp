// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/product.h>
#include <supple/rpc/model_loop.h>
#include <supple/rpc/protocol.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "endpoint_platform.h"
#include "socket_platform.h"
#include "wire.h"

namespace supple::rpc {
using detail::line;
using detail::validId;

namespace {
json::Value idTooLong() {
    return errorReply(nullptr, -32600, "Invalid Request",
                      Error("rpc.id_size", "request ID exceeds 1024 serialized bytes", "/id",
                            "use a shorter request ID"));
}
json::Value badParams(const json::Value& id, Error error) {
    return errorReply(id, -32602, "Invalid params", std::move(error));
}
}  // namespace

struct Server::Impl : std::enable_shared_from_this<Impl> {
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t kPeerBytes = 32 * 1024 * 1024;
    // Leave room for bounded error replies to requests already in flight.
    static constexpr std::size_t kOutputLimit = kPeerBytes - 64 * 1024;
    struct Subscription {
        std::string id;
        std::vector<std::string> topics;
        json::Value filter = json::Value::object();
    };
    struct Peer {
        std::atomic<net::Socket> fd = net::invalid;
        std::thread thread;
        net::Wake wake;  // output was queued, room returned or the server stops
        std::mutex outputMutex;
        bool paused = false;  // the I/O thread reads no more until room returns
        std::deque<std::string> output;
        std::size_t outputBytes = 0;
        std::size_t pendingRequests = 0;
        std::size_t pendingBytes = 0;
        bool greeted = false;
        cmd::Origin origin{cmd::Origin::Type::Rpc, {}, {}};
        std::vector<Subscription> subscriptions;
        std::uint64_t nextSubscription = 1;
        std::uint64_t dropped = 0;
        bool answering = false;  // model thread: a request has no answer yet

        // Under outputMutex. Reading more needs at least one byte of credit.
        bool hasRoom(std::size_t bytes) const {
            return pendingRequests < 16 && bytes <= kPeerBytes - pendingBytes &&
                   outputBytes < kOutputLimit;
        }
    };
    struct Budget {
        std::mutex mutex;
        std::size_t requests = 0, bytes = 0;
    };
    struct Admission {
        std::shared_ptr<Budget> budget;
        std::shared_ptr<Peer> peer;
        std::string frame;
        bool globalReleased = false, peerReleased = false;
        Admission(std::shared_ptr<Budget> b, std::shared_ptr<Peer> p, std::string f)
            : budget(std::move(b)), peer(std::move(p)), frame(std::move(f)) {}
        void begin() {
            if (globalReleased) return;
            std::lock_guard lock(budget->mutex);
            --budget->requests;
            budget->bytes -= frame.size();
            globalReleased = true;
        }
        void finish() {
            if (peerReleased) return;
            std::lock_guard lock(peer->outputMutex);
            --peer->pendingRequests;
            peer->pendingBytes -= frame.size();
            peerReleased = true;
            if (peer->paused) peer->wake.notify();
        }
        ~Admission() {
            begin();
            finish();
        }
    };
    const cmd::Registry& registry;
    cmd::Dispatcher& dispatcher;
    Post post;
    std::filesystem::path socket;
    net::Socket listener = net::invalid;
    net::Identity socketIdentity;
    std::unique_ptr<net::EndpointLock> ownership;  // held from start() until stop()
    std::thread acceptThread;
    net::Wake acceptWake;  // the server stops, or answerDue is another
    // When an answer's time is over (steady clock), for a model thread that sleeps till then.
    static constexpr Clock::rep kNever = std::numeric_limits<Clock::rep>::max();
    std::atomic<Clock::rep> answerDue = kNever;
    std::mutex peersMutex;
    std::vector<std::shared_ptr<Peer>> peers;
    std::map<std::string, std::uint64_t> topicSequence;
    // Model thread. The answers of a connection keep the order of its requests: while a job
    // works for one, those behind it wait here.
    std::map<const Peer*, std::deque<std::shared_ptr<Admission>>> held;
    std::atomic<bool> running = false;
    std::shared_ptr<Budget> budget = std::make_shared<Budget>();
    std::mutex rejectionMutex;  // bound concurrent DOM expansion of rejected frames
    Impl(const cmd::Registry& r, cmd::Dispatcher& d, Post p)
        : registry(r), dispatcher(d), post(std::move(p)) {}
    ~Impl() { stop(); }

    std::shared_ptr<Admission> admit(const std::shared_ptr<Peer>& peer, std::string& frame) {
        std::lock_guard lock(budget->mutex);
        if (budget->requests >= 1024 || frame.size() > 64 * 1024 * 1024 - budget->bytes) return {};
        auto admission = std::make_shared<Admission>(budget, peer, std::move(frame));
        ++budget->requests;
        budget->bytes += admission->frame.size();
        return admission;
    }
    void rejectBusy(const std::shared_ptr<Peer>& peer, const std::string& frame) {
        // No model work is queued. Serialize this bounded preflight so rejected
        // clients cannot expand a DOM concurrently on every I/O thread.
        std::lock_guard lock(rejectionMutex);
        auto parsed =
            json::parse(frame, {.maxBytes = kMaxMessageBytes, .maxValues = kMaxFrameValues});
        const auto* id = parsed ? parsed->find("id") : nullptr;
        if (parsed && parsed->isObject() && !id) {
            std::fprintf(stderr, "rpc: rejected client notification\n");
            return;
        }
        if (id && validId(*id) && !requestIdFits(*id)) {
            enqueue(peer, idTooLong());
            return;
        }
        enqueue(peer, errorReply(id && requestIdFits(*id) ? *id : json::Value(nullptr), -32000,
                                 "Server busy",
                                 Error("rpc.busy", "global pending request budget exhausted", "",
                                       "retry later after outstanding requests complete")));
    }

    void enqueue(const std::shared_ptr<Peer>& peer, json::Value value, bool event = false) {
        std::string message = line(value);
        std::lock_guard lock(peer->outputMutex);
        if (!event && message.size() > kMaxMessageBytes) {
            const auto* id = value.find("id");
            message = line(errorReply(id ? *id : json::Value(nullptr), -32000, "Response too large",
                                      Error("rpc.response_too_large", "response exceeds 16 MiB", "",
                                            "narrow the query")));
        }
        if (event &&
            (peer->output.size() >= 256 || peer->outputBytes + message.size() > 1024 * 1024)) {
            ++peer->dropped;
            return;
        }
        if (!event && peer->outputBytes + message.size() > kOutputLimit) {
            const auto* id = value.find("id");
            message = line(errorReply(
                id ? *id : json::Value(nullptr), -32000, "Response too large",
                Error("rpc.response_too_large", "outbound queue is full", "", "narrow the query")));
        }
        // Recheck the final fallback too, not just the original response.
        if (!event && message.size() > kMaxMessageBytes) message = line(idTooLong());
        peer->outputBytes += message.size();
        peer->output.push_back(std::move(message));
        if (peer->output.size() == 1) peer->wake.notify();
    }
    void dropNotice(const std::shared_ptr<Peer>& peer) {
        std::lock_guard lock(peer->outputMutex);
        if (!peer->dropped || peer->output.size() >= 256) return;
        auto notice = json::Value::object(
            {{"jsonrpc", "2.0"}, {"method", "event.dropped"}, {"params", json::Value::object()}});
        notice["params"]["count"] = peer->dropped;
        peer->dropped = 0;
        auto message = line(notice);
        peer->outputBytes += message.size();
        peer->output.push_back(std::move(message));
    }
    // Model thread, as is everything from here to run().
    void take(const std::shared_ptr<Admission>& admission) {
        held[admission->peer.get()].push_back(admission);
        serveHeld(admission->peer);
    }
    // The requests of one connection, up to one that a job works for.
    void serveHeld(const std::shared_ptr<Peer>& peer) {
        while (!peer->answering) {
            const auto at = held.find(peer.get());
            if (at == held.end()) break;
            const auto admission = std::move(at->second.front());
            at->second.pop_front();
            if (at->second.empty()) held.erase(at);
            admission->begin();
            peer->answering = true;
            respond(*peer, admission->frame,
                    [weak = weak_from_this(), admission](std::optional<json::Value> answer) {
                        if (auto self = weak.lock(); self && self->running)
                            self->answered(admission, std::move(answer));
                    });
        }
        watchAnswers();
    }
    void answered(const std::shared_ptr<Admission>& admission, std::optional<json::Value> answer) {
        const auto& peer = admission->peer;
        if (answer) enqueue(peer, std::move(*answer));
        admission->finish();
        peer->answering = false;
        // A job's answer comes from inside the dispatcher, where no other command may start.
        if (held.contains(peer.get()))
            post([weak = weak_from_this(), peer] {
                if (auto self = weak.lock(); self && self->running) self->serveHeld(peer);
            });
    }
    void watchAnswers() {
        const auto next = dispatcher.nextAnswerDue();
        const auto due = next ? next->time_since_epoch().count() : kNever;
        if (answerDue.exchange(due) > due) acceptWake.notify();
    }
    using Reply = std::function<void(std::optional<json::Value>)>;
    // Gives `reply` the answer to one frame, or none for a client's notification: at once, or
    // later for a command that a job works for.
    void respond(Peer& peer, const std::string& frame, Reply reply) {
        std::optional<Command> command;
        auto answer = read(peer, frame, command);
        if (!command) return reply(std::move(answer));
        dispatcher.execute({std::move(command->name), std::move(command->args), peer.origin},
                           [id = std::move(command->id), reply = std::move(reply)](
                               Result<json::Value> result) { reply(commandReply(id, result)); });
    }
    struct Command {
        json::Value id;
        std::string name;
        json::Value args;
    };
    // The answer to a frame that names no command, else the command.
    std::optional<json::Value> read(Peer& peer, const std::string& frame,
                                    std::optional<Command>& command) {
        auto parsed =
            json::parse(frame, {.maxBytes = kMaxMessageBytes, .maxValues = kMaxFrameValues});
        if (!parsed) return errorReply(nullptr, -32700, "Parse error", parsed.error());
        auto& request = *parsed;
        if (request.isArray())
            return errorReply(nullptr, -32600, "Invalid Request",
                              Error("rpc.batch", "JSON-RPC arrays are unsupported", "",
                                    "use the atomic batch command"));
        if (!request.isObject())
            return errorReply(nullptr, -32600, "Invalid Request",
                              Error("rpc.invalid_request", "expected a request object"));
        const auto* found = request.find("id");
        if (!found) {
            std::fprintf(stderr, "rpc: rejected client notification\n");
            return std::nullopt;
        }
        if (validId(*found) && !requestIdFits(*found)) return idTooLong();
        const json::Value id = validId(*found) ? *found : json::Value(nullptr);
        const auto* version = request.find("jsonrpc");
        const auto* method = request.find("method");
        const auto* params = request.find("params");
        if (!validId(*found) || !version || !version->isString() || version->asString() != "2.0" ||
            !method || !method->isString())
            return errorReply(id, -32600, "Invalid Request",
                              Error("rpc.invalid_request", "expected JSON-RPC 2.0 request", "",
                                    "use an object with id, method and object params"));
        if (params && !params->isObject())
            return badParams(id, Error("rpc.invalid_params", "params must be an object", "/params",
                                       "send an object of named arguments"));
        const std::string name = method->asString();
        json::Value args = params ? std::move(request["params"]) : json::Value::object();
        if (name == "rpc.hello") return hello(peer, id, args);
        if (!peer.greeted)
            return errorReply(id, -32000, "Handshake required",
                              Error("rpc.handshake", "rpc.hello is required first", "",
                                    "call rpc.hello with protocol 1"));
        if (name == "rpc.subscribe") return subscribe(peer, id, args);
        if (name == "rpc.unsubscribe") return unsubscribe(peer, id, args);
        command = Command{id, name, std::move(args)};
        return std::nullopt;
    }
    json::Value hello(Peer& peer, const json::Value& id, const json::Value& args) {
        const auto* client = args.find("client");
        const auto* protocol = args.find("protocol");
        const auto* agent = args.find("agent");
        const auto* mcp = args.find("mcp");
        if (!client || !client->isString() || !protocol || !protocol->isInt() ||
            protocol->asInt() != 1 || (agent && !agent->isString()) || (mcp && !mcp->isBool()))
            return badParams(id, Error("rpc.hello", "unsupported or incomplete handshake",
                                       "/params", "send client and protocol 1"));
        peer.greeted = true;
        peer.origin = {mcp && mcp->asBool() ? cmd::Origin::Type::Mcp : cmd::Origin::Type::Rpc,
                       client->asString(), agent ? agent->asString() : std::string{}};
        return reply(id, json::Value::object(
                             {{"server", std::string(product::kSlug)},
                              {"product", std::string(product::kName)},
                              {"version", std::string(product::kVersion)},
                              {"protocol", 1},
                              {"commands", static_cast<std::uint64_t>(registry.all().size())}}));
    }
    json::Value subscribe(Peer& peer, const json::Value& id, const json::Value& args) {
        const auto* topics = args.find("topics");
        const auto* filter = args.find("filter");
        if (!topics || !topics->isArray())
            return badParams(id,
                             Error("rpc.subscribe", "topics must be an array", "/params/topics"));
        if (filter && !filter->isObject())
            return badParams(id,
                             Error("rpc.subscribe", "filter must be an object", "/params/filter"));
        if (peer.subscriptions.size() >= 64)
            return errorReply(
                id, -32000, "Subscription limit",
                Error("rpc.subscriptions", "at most 64 subscriptions per peer", "/params/topics",
                      "unsubscribe an existing subscription before retrying"));
        Subscription sub;
        for (const auto& topic : topics->asArray()) {
            if (!topic.isString())
                return badParams(
                    id, Error("rpc.subscribe", "topic must be a string", "/params/topics"));
            sub.topics.push_back(topic.asString());
        }
        if (filter) sub.filter = *filter;
        sub.id = "sub_" + std::to_string(peer.nextSubscription++);
        auto result = json::Value::object({{"subscription", sub.id}});
        peer.subscriptions.push_back(std::move(sub));
        return reply(id, std::move(result));
    }
    json::Value unsubscribe(Peer& peer, const json::Value& id, const json::Value& args) {
        const auto* sub = args.find("subscription");
        if (!sub || !sub->isString())
            return badParams(id, Error("rpc.unsubscribe", "subscription must be a string",
                                       "/params/subscription"));
        std::erase_if(peer.subscriptions,
                      [&](const Subscription& item) { return item.id == sub->asString(); });
        return reply(id, json::Value::object());
    }
    static json::Value commandReply(const json::Value& id, Result<json::Value>& result) {
        if (result) return reply(id, std::move(*result));
        const auto& code = result.error().code;
        if (code == "command.unknown" || code == "command.version")
            return errorReply(id, -32601, "Method not found", result.error());
        if (code == "command.invalid_args") return badParams(id, result.error());
        return errorReply(id, -32000, "Command error", result.error());
    }
    void io(const std::shared_ptr<Peer>& peer) {
        char bytes[8192];
        std::string_view input;
        std::string frame;
        bool closing = false;
        std::string sending;
        std::size_t sent = 0;
        while (running) {
            // Scan only this read. If a complete frame cannot be posted,
            // leave its newline here and stop reading until credit returns.
            while (!input.empty()) {
                const auto part = input.substr(0, input.find('\n'));
                if (part.size() > kMaxMessageBytes - frame.size()) {
                    enqueue(peer, errorReply(nullptr, -32600, "Message too large",
                                             Error("rpc.message_size", "message exceeds 16 MiB")));
                    closing = true;
                    input = {};
                    break;
                }
                frame.append(part);
                input.remove_prefix(part.size());
                if (input.empty()) break;
                {
                    std::lock_guard lock(peer->outputMutex);
                    if (!peer->hasRoom(frame.size())) break;
                    ++peer->pendingRequests;
                    peer->pendingBytes += frame.size();
                }
                input.remove_prefix(1);
                auto admission = admit(peer, frame);
                if (!admission) {
                    {
                        std::lock_guard lock(peer->outputMutex);
                        --peer->pendingRequests;
                        peer->pendingBytes -= frame.size();
                    }
                    rejectBusy(peer, frame);
                } else {
                    auto weak = weak_from_this();
                    post([weak, admission] {
                        if (auto self = weak.lock(); self && self->running) self->take(admission);
                    });
                }
                frame.clear();
            }
            short events = 0;
            {
                std::lock_guard lock(peer->outputMutex);
                if (!closing && input.empty() && peer->hasRoom(1)) events |= POLLIN;
                if (!sending.empty() || !peer->output.empty()) events |= POLLOUT;
                if (closing && !events) break;
                peer->paused = !(events & POLLIN);
            }
            net::PollFd fds[]{{peer->fd, events, 0}, {peer->wake.fd(), POLLIN, 0}};
            const auto& pfd = fds[0];
            const int ready = net::poll(fds, 2, -1);
            if (ready < 0 && errno == EINTR) continue;
            if (fds[1].revents) peer->wake.drain();
            if (ready < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
            if (pfd.revents & POLLIN) {
                auto count = net::recv(peer->fd, bytes, sizeof(bytes));
                if (count <= 0) {
                    if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                    break;
                }
                input = {bytes, static_cast<std::size_t>(count)};
            }
            if (pfd.revents & POLLOUT) {
                if (sending.empty()) {
                    std::lock_guard lock(peer->outputMutex);
                    if (peer->output.empty()) continue;
                    sending = std::move(peer->output.front());
                    peer->output.pop_front();
                    sent = 0;
                }
                auto n = net::send(peer->fd, sending.data() + sent, sending.size() - sent);
                if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
                if (n <= 0) break;
                sent += static_cast<std::size_t>(n);
                {
                    std::lock_guard lock(peer->outputMutex);
                    peer->outputBytes -= static_cast<std::size_t>(n);
                }
                if (sent == sending.size()) {
                    sending.clear();
                    dropNotice(peer);
                }
            }
        }
        auto closingFd = peer->fd.exchange(net::invalid);
        if (closingFd != net::invalid) net::close(closingFd);
    }
    // For poll: till answerDue, or without end.
    int answerDueMilliseconds() const {
        const auto due = answerDue.load();
        if (due == kNever) return -1;
        return detail::waitMilliseconds(Clock::duration(due) - Clock::now().time_since_epoch());
    }
    // Wakes the model thread for an answer whose time is over. The accept thread's, which has
    // nothing else to do between connections.
    void endAnswerWaits() {
        auto due = answerDue.load();
        if (due > Clock::now().time_since_epoch().count()) return;
        if (!answerDue.compare_exchange_strong(due, kNever)) return;
        post([weak = weak_from_this()] {
            const auto self = weak.lock();
            if (!self || !self->running) return;
            self->dispatcher.flushJobEvents();
            self->watchAnswers();
        });
    }
    void acceptLoop() {
        while (running) {
            net::PollFd fds[]{{listener, POLLIN, 0}, {acceptWake.fd(), POLLIN, 0}};
            const int ready = net::poll(fds, 2, answerDueMilliseconds());
            if (fds[1].revents) acceptWake.drain();  // `running` is read after it
            endAnswerWaits();
            if (ready <= 0 || !(fds[0].revents & POLLIN)) continue;
            auto fd = net::accept(listener);
            if (fd == net::invalid) {
                // Out of descriptors, the connection stays pending: do not spin on it.
                if (errno != EINTR && errno != EAGAIN && errno != ECONNABORTED)
                    net::poll(&fds[1], 1, 50);
                continue;
            }
            std::vector<std::shared_ptr<Peer>> retired;
            {
                std::lock_guard lock(peersMutex);
                auto it = peers.begin();
                while (it != peers.end()) {
                    if ((*it)->fd.load() == net::invalid) {
                        retired.push_back(*it);
                        it = peers.erase(it);
                    } else
                        ++it;
                }
            }
            for (auto& old : retired)
                if (old->thread.joinable()) old->thread.join();
            auto peer = std::make_shared<Peer>();
            if (peer->wake.fd() == net::invalid) {
                net::close(fd);
                continue;
            }
            peer->fd = fd;
            {
                std::lock_guard lock(peersMutex);
                if (peers.size() >= 64) {
                    net::close(fd);
                    continue;
                }
                peers.push_back(peer);
            }
            peer->thread = std::thread([self = shared_from_this(), peer] { self->io(peer); });
        }
    }
    Status start(const std::filesystem::path& requested) {
        if (running) return Error("rpc.running", "server is already running");
        if (acceptWake.fd() == net::invalid) return Error("rpc.socket", "no wake descriptor");
        std::error_code ec;
        auto path = std::filesystem::absolute(requested, ec);
        if (ec) return Error("rpc.path", ec.message(), requested.string());
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec)
            return Error("rpc.path", ec.message(), net::pathName(path.parent_path()),
                         "Choose a writable private runtime directory owned by your user.");
        if (path.parent_path().filename() == product::kSlug &&
            net::privatePermissions(path.parent_path(), true) != 0)
            return Error("rpc.path", std::strerror(errno), net::pathName(path.parent_path()),
                         "Use a private runtime directory owned by your user; remove any symlink "
                         "or reparse point.");
        // The lock serializes stale-path inspection and bind across competing
        // processes, and stays held until stop(): a holder owns the endpoint.
        auto lockPath = path;
        lockPath += ".lock";
        auto lock = std::make_unique<net::EndpointLock>(lockPath);
        if (lock->heldElsewhere())
            return Error("rpc.address_in_use", "socket address is in use", net::pathName(path),
                         "choose another instance or socket path");
        if (!lock->valid()) return Error("rpc.path", std::strerror(errno), lockPath.string());
        net::Identity existing{};
        if (net::identity(path, existing)) {
            auto probe = net::open();
            sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            auto name = net::pathName(path);
            if (name.size() >= sizeof(addr.sun_path)) {
                if (probe != net::invalid) net::close(probe);
                return Error("rpc.path", "socket path is too long", name);
            }
            std::memcpy(addr.sun_path, name.c_str(), name.size() + 1);
            const bool probeReady = probe != net::invalid && net::nonblocking(probe) == 0;
            int connected = probeReady ? net::connect(probe, addr) : -1;
            int connectError = errno;
            if (probe != net::invalid) net::close(probe);
            if (!probeReady || connected == 0 || !existing.socket ||
                (connectError != ECONNREFUSED && connectError != ENOENT)) {
                return Error("rpc.address_in_use", "socket address is in use", name,
                             "choose another instance or socket path");
            }
            if (net::remove(path) != 0 && errno != ENOENT) {
                auto message = std::strerror(errno);
                return Error("rpc.path", message, name);
            }
        }
        listener = net::open();
        if (listener == net::invalid) {
            return Error("rpc.socket", std::strerror(errno));
        }
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        auto pathString = net::pathName(path);
        if (pathString.size() >= sizeof(address.sun_path)) {
            net::close(listener);
            listener = net::invalid;
            return Error("rpc.path", "socket path is too long", pathString);
        }
        std::memcpy(address.sun_path, pathString.c_str(), pathString.size() + 1);
        if (net::bind(listener, address) != 0) {
            int bindError = errno;
            auto message = std::strerror(errno);
            net::close(listener);
            listener = net::invalid;
            return Error(bindError == EADDRINUSE ? "rpc.address_in_use" : "rpc.socket", message,
                         pathString);
        }
        net::identity(path, socketIdentity);
        if (net::listen(listener) != 0) {
            auto message = std::strerror(errno);
            net::close(listener);
            listener = net::invalid;
            net::Identity current{};
            if (net::identity(path, current) && current == socketIdentity) net::remove(path);
            return Error("rpc.socket", message, pathString);
        }
        if (net::privatePermissions(path, false) != 0) {
            auto message = std::strerror(errno);
            net::close(listener);
            listener = net::invalid;
            net::Identity current{};
            if (net::identity(path, current) && current == socketIdentity) net::remove(path);
            return Error("rpc.path", message, pathString);
        }
        socket = path;
        ownership = std::move(lock);
        running = true;
        acceptThread = std::thread([self = shared_from_this()] { self->acceptLoop(); });
        return {};
    }
    void stop() {
        if (!running.exchange(false)) return;
        // Join before closing descriptors so neither loop observes a reused fd.
        acceptWake.notify();
        if (acceptThread.joinable()) acceptThread.join();
        acceptWake.drain();
        net::close(listener);
        listener = net::invalid;
        std::vector<std::shared_ptr<Peer>> copy;
        {
            std::lock_guard lock(peersMutex);
            copy = peers;
            peers.clear();
        }
        for (auto& peer : copy) peer->wake.notify();
        for (auto& peer : copy)
            if (peer->thread.joinable()) peer->thread.join();
        net::Identity current{};
        if (net::identity(socket, current) && current == socketIdentity) net::remove(socket);
        ownership.reset();  // after the path is gone, so a successor never sees it stale
    }
    void publish(std::string_view topic, const json::Value& payload) {
        auto sequence = ++topicSequence[std::string(topic)];
        std::vector<std::shared_ptr<Peer>> copy;
        {
            std::lock_guard lock(peersMutex);
            copy = peers;
        }
        for (auto& peer : copy)
            if (peer->greeted) {
                for (const auto& sub : peer->subscriptions) {
                    bool matches =
                        std::find(sub.topics.begin(), sub.topics.end(), topic) !=
                            sub.topics.end() ||
                        std::find(sub.topics.begin(), sub.topics.end(), "*") != sub.topics.end();
                    if (!matches) continue;
                    if (sub.filter.isObject() && !sub.filter.asObject().empty()) {
                        if (!payload.isObject()) continue;
                        bool filtered = false;
                        for (const auto& member : sub.filter.asObject()) {
                            auto* actual = payload.find(member.key);
                            if (!actual || *actual != member.value) {
                                filtered = true;
                                break;
                            }
                        }
                        if (filtered) continue;
                    }
                    json::Value event = json::Value::object();
                    event["jsonrpc"] = "2.0";
                    event["method"] = "event";
                    event["params"] = json::Value::object();
                    event["params"]["subscription"] = sub.id;
                    event["params"]["topic"] = std::string(topic);
                    event["params"]["seq"] = sequence;
                    event["params"]["payload"] = payload;
                    enqueue(peer, std::move(event), true);
                }
            }
    }
};
Server::Server(const cmd::Registry& registry, cmd::Dispatcher& dispatcher, Post post)
    : impl_(std::make_shared<Impl>(registry, dispatcher, std::move(post))) {}
Server::~Server() { stop(); }
Status Server::start(const std::filesystem::path& path) { return impl_->start(path); }
void Server::stop() { impl_->stop(); }
void Server::publish(std::string_view topic, const json::Value& payload) {
    impl_->publish(topic, payload);
}
std::filesystem::path Server::path() const { return impl_->socket; }
}  // namespace supple::rpc
