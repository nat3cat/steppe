// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/files.h>
#include <supple/cmd/inline_audio.h>
#include <supple/mcp/server.h>
#include <supple/product.h>
#include <supple/rpc/model_loop.h>
#include "native_writer.h"
#include "wire_size.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#include <condition_variable>
#include <mutex>
#include <thread>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <string_view>

namespace supple::mcp {
namespace {
json::Value typeSchema(std::string_view type) {
    return json::Value::object({{"type", std::string(type)}});
}
json::Value objectSchema(std::initializer_list<std::pair<std::string, json::Value>> properties,
                         std::initializer_list<std::string> required = {}) {
    auto value = typeSchema("object");
    value["properties"] = json::Value::object();
    for (const auto& [name, schema] : properties) value["properties"][name] = schema;
    value["required"] = json::Value::array();
    for (const auto& name : required) value["required"].push_back(name);
    value["additionalProperties"] = false;
    return value;
}
json::Value response(const json::Value& id, json::Value value) {
    return json::Value::object({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(value)}});
}
json::Value error(const json::Value& id, int code, std::string message) {
    auto out =
        json::Value::object({{"jsonrpc", "2.0"}, {"id", id}, {"error", json::Value::object()}});
    out["error"]["code"] = code;
    out["error"]["message"] = std::move(message);
    return out;
}
std::string stringField(const json::Value& value, std::string_view key) {
    auto* part = value.isObject() ? value.find(key) : nullptr;
    return part && part->isString() ? part->asString() : std::string{};
}
json::Value genericInput(std::string_view name) {
    const auto string = typeSchema("string"), object = typeSchema("object");
    if (name == "exec")
        return objectSchema({{"command", string}, {"args", object}, {"batch", object}});
    if (name == "query") return objectSchema({{"command", string}, {"args", object}}, {"command"});
    return objectSchema({{"command", string},
                         {"group", string},
                         {"tag", string},
                         {"kind", string},
                         {"text", string}});
}
Status validateGenericInput(std::string_view name, const json::Value& args) {
    if (!args.isObject())
        return Error("mcp.arguments", "tool arguments must be an object", "/arguments",
                     "send the named arguments shown by tools/list");
    const auto contract = genericInput(name);
    const auto& properties = *contract.find("properties");
    for (const auto& field : args.asObject()) {
        const auto path = json::pointerJoin("/arguments", field.key);
        const auto* property = properties.find(field.key);
        if (!property)
            return Error("mcp.arguments", "unknown tool argument", path,
                         "use only the arguments shown by tools/list");
        const auto type = stringField(*property, "type");
        if ((type == "string" && !field.value.isString()) ||
            (type == "object" && !field.value.isObject()))
            return Error("mcp.arguments", "tool argument must be a " + type, path,
                         "send a " + type + " as shown by tools/list");
    }
    for (const auto& required : contract.find("required")->asArray())
        if (!args.find(required.asString()))
            return Error("mcp.arguments", "missing required tool argument",
                         json::pointerJoin("/arguments", required.asString()),
                         "provide the argument shown by tools/list");
    return {};
}
json::Value tool(std::string name, std::string title, std::string description, json::Value input,
                 json::Value output = typeSchema("object")) {
    auto value = json::Value::object({{"name", std::move(name)},
                                      {"title", std::move(title)},
                                      {"description", std::move(description)},
                                      {"inputSchema", std::move(input)}});
    // MCP output schemas must describe an object; results declared as any
    // JSON value (an empty schema) advertise none.
    if (stringField(output, "type") == "object") value["outputSchema"] = std::move(output);
    return value;
}
json::Value toolFromInfo(const json::Value& info) {
    auto name = stringField(info, "name");
    std::replace(name.begin(), name.end(), '.', '_');
    auto title = stringField(info, "summary");
    auto description = stringField(info, "description");
    if (description.empty()) description = title;
    description += " See describe for errors and examples.";
    auto* args = info.find("args");
    auto input = args ? *args : objectSchema({});
    if (auto* props = input.find("properties"); props && props->isObject())
        for (auto& field : input["properties"].asObject()) {
            auto* unit = field.value.find("x-unit");
            if (!unit || !unit->isString()) continue;
            auto prior = stringField(field.value, "description");
            // core-schema's own description of a unit field already says strings are taken,
            // which makes its x-unit-strings flag redundant here.
            auto* strings = field.value.find("x-unit-strings");
            const bool said = strings && strings->isBool() && strings->asBool();
            field.value["description"] = prior + (prior.empty() ? "" : " ") + "(" +
                                         unit->asString() +
                                         (said ? ")" : "; accepts quantity strings)");
            if (said) field.value.asObject().erase("x-unit-strings");
        }
    auto value = tool(std::move(name), std::move(title), std::move(description), std::move(input),
                      json::Value::object());
    auto kind = stringField(info, "kind");
    value["annotations"] = json::Value::object();
    value["annotations"]["readOnlyHint"] = kind == "query";
    value["annotations"]["destructiveHint"] = kind == "action";
    auto command = stringField(info, "name");
    value["annotations"]["idempotentHint"] =
        command.ends_with(".set") || command.ends_with(".merge");
    return value;
}
// The commands whose results may name files to attach as audio content
// (ADR-0105): only these, so no other result (a script's, say) can make the
// adapter read a file.
bool inlineAudioCommand(std::string_view command) {
    command = command.substr(0, command.find('@'));
    return command == "render" || command == "render.mix" || command == "render.stems" ||
           command == "render.regions" || command == "render.audition" ||
           command == "music.preview" || command == "midi.preview";
}
// The `type: "audio"` blocks for a result's `inline_audio` descriptors, in
// their order, read from the files and base64-encoded here, once. They are
// charged against the output budget after the result's text and structured
// copies; a descriptor that cannot be attached stops the list and leaves
// `inline_audio_error` in the result (the blocks before it stay).
json::Value audioBlocks(json::Value& result) {
    json::Value blocks = json::Value::array();
    const auto* list = result.find("inline_audio");
    if (!list || !list->isArray() || !list->size()) return blocks;
    detail::WireSize size;
    // The envelope, the error below and the separators: a fixed allowance.
    constexpr std::size_t kReserve = 4096 + 2048;
    if (!size.value(result) ||
        size.quoted + size.plain + kReserve >= detail::NativeWriter::kCapacity)
        return blocks;
    std::size_t remaining = detail::NativeWriter::kCapacity - kReserve - size.quoted - size.plain;
    std::optional<Error> failure;
    for (std::size_t i = 0; i < list->size() && !failure; ++i) {
        const auto& entry = list->at(i);
        const auto at = "/inline_audio/" + std::to_string(i);
        const auto path = stringField(entry, "path");
        const auto mime = stringField(entry, "mime_type");
        const std::filesystem::path file(path);
        if (path.empty() || !file.is_absolute() || mime.empty() ||
            cmd::audioMimeType(file) != mime) {
            failure = Error("mcp.audio", "not an audio file the adapter attaches", at,
                            "read the file by its path");
            break;
        }
        // {"type":"audio","data":"","mimeType":""} and a comma.
        const std::size_t overhead = 41 + mime.size();
        const std::size_t budget = remaining > overhead ? (remaining - overhead) / 4 * 3 : 0;
        auto bytes = readFile(file, std::min(budget, cmd::kInlineAudioMaxBytes));
        if (!bytes) {
            failure = bytes.error().code == "file.too_large"
                          ? Error("mcp.audio_too_large",
                                  "audio does not fit the inline budget (" +
                                      std::to_string(cmd::kInlineAudioMaxBytes >> 20) +
                                      " MiB per result, inside the 64 MiB response)",
                                  at, "use preview: true or a shorter range, or read the file")
                          : Error("mcp.audio", "cannot read " + path + ": " + bytes.error().message,
                                  at, "render again, then read the file by its path");
            break;
        }
        auto block = json::Value::object(
            {{"type", "audio"}, {"data", base64Encode(*bytes)}, {"mimeType", mime}});
        remaining -= overhead + block["data"].asString().size();
        blocks.push_back(std::move(block));
    }
    if (failure) result["inline_audio_error"] = rpc::errorJson(*failure);
    return blocks;
}
}  // namespace

std::string Server::commandOf(std::string_view tool, const json::Value& args) const {
    if (tool == "exec") return args.find("batch") ? std::string() : stringField(args, "command");
    const auto it = commands_.find(std::string(tool));
    return it == commands_.end() ? std::string() : it->second;
}

Server::Server(const cmd::Registry& registry, cmd::Dispatcher& dispatcher, ToolSet tools) {
    invoke_ = [&dispatcher](std::string_view name, const json::Value& args,
                            const cmd::Origin& origin) {
        return dispatcher.execute({std::string(name), args, origin});
    };
    dedicated_ = cmd::mcpToolList(registry, tools == ToolSet::All);
    for (auto* info : registry.all()) {
        if (registry.find(info->name) != info) continue;
        kinds_[info->name] = info->kind;
        if (info->exposure != cmd::Exposure::Internal &&
            (tools == ToolSet::All || info->exposure == cmd::Exposure::McpTool)) {
            std::string toolName = info->name;
            std::replace(toolName.begin(), toolName.end(), '.', '_');
            commands_[toolName] = info->name;
        }
    }
    queryTool_ = registry.find("session.describe") != nullptr;
}
Server::Server(rpc::Client& client, Reconnect reconnect, ToolSet tools)
    : proxyClient_(&client), reconnect_(std::move(reconnect)), toolSet_(tools) {
    invoke_ = [this, &client](std::string_view name, const json::Value& args, const cmd::Origin&) {
        auto call = client.callWithDelivery(name, args);
        delivery_ = call.delivery;
        return std::move(call.result);
    };
}
Result<std::unique_ptr<Server>> Server::proxy(rpc::Client& client, Reconnect reconnect,
                                              ToolSet tools) {
    auto server = std::unique_ptr<Server>(new Server(client, std::move(reconnect), tools));
    auto ready = server->refreshCatalogue();
    if (!ready) return ready.error();
    return server;
}
Status Server::prepareProxy() {
    if (!proxyClient_) return {};
    auto generation = proxyClient_->connectionGeneration();
    if (!generation && reconnect_) {
        SUPPLE_TRY(reconnect_(origin_));
        generation = proxyClient_->connectionGeneration();
    }
    if (generation && generation == catalogueGeneration_) return {};
    return refreshCatalogue();
}
Status Server::refreshCatalogue() {
    catalogueGeneration_ = 0;  // failed refreshes must never admit calls with stale kinds
    auto listed = proxyClient_->call("registry.list");
    if (!listed) return listed.error();
    auto* commands = listed->find("commands");
    if (!commands || !commands->isArray())
        return Error("mcp.registry", "remote registry.list returned no commands");
    const auto generation = proxyClient_->connectionGeneration();
    if (!generation)
        return Error("mcp.registry", "connection closed while reading the command catalogue",
                     "/commands", "retry after the application has restarted");
    if (*listed == index_) {
        catalogueGeneration_ = generation;
        return {};
    }
    json::Value dedicated = json::Value::array();
    std::map<std::string, std::string> commandsByTool;
    std::map<std::string, cmd::Kind> kinds;
    std::map<std::string, const json::Value*> latest;
    for (const auto& item : commands->asArray()) {
        auto name = stringField(item, "name");
        auto* version = item.find("version");
        if (!version || !version->isInt()) continue;
        auto prior = latest.find(name);
        if (prior == latest.end() || version->asInt() > prior->second->find("version")->asInt())
            latest[name] = &item;
    }
    for (const auto& [name, info] : latest) {
        auto exposure = stringField(*info, "exposure");
        if (exposure != "mcp-tool" && exposure != "mcp-exec" && exposure != "internal")
            return Error("mcp.registry", "remote registry.list has no valid command exposure",
                         "/commands",
                         "update the running application and proxy to matching versions");
        auto kind = stringField(*info, "kind");
        kinds[name] = kind == "query"  ? cmd::Kind::Query
                      : kind == "edit" ? cmd::Kind::Edit
                                       : cmd::Kind::Action;
        if (exposure == "internal" || (toolSet_ == ToolSet::Core && exposure != "mcp-tool"))
            continue;
        auto args = json::Value::object(
            {{"command", name + "@" + std::to_string(info->find("version")->asInt())}});
        auto described = proxyClient_->call("registry.describe", args);
        if (!described) return described.error();
        auto definition = toolFromInfo(*described);
        auto toolName = stringField(definition, "name");
        commandsByTool[toolName] = name;
        dedicated.push_back(std::move(definition));
    }
    if (proxyClient_->connectionGeneration() != generation)
        return Error("mcp.registry", "connection changed while reading the command catalogue",
                     "/commands", "retry after the application has restarted");
    const bool notify = initialized_ && !index_.isNull();
    index_ = std::move(*listed);
    dedicated_ = std::move(dedicated);
    commands_.swap(commandsByTool);
    kinds_.swap(kinds);
    queryTool_ = latest.contains("session.describe");
    catalogueGeneration_ = generation;
    if (notify) toolsChanged_ = true;
    return {};
}
json::Value Server::takeNotifications() {
    auto notifications = json::Value::array();
    if (toolsChanged_) {
        auto changed = json::Value::object(
            {{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}});
        notifications.push_back(std::move(changed));
        toolsChanged_ = false;
    }
    return notifications;
}
json::Value Server::tools() const {
    auto out = dedicated_;
    out.push_back(
        tool("describe", "Describe commands",
             "No arguments: the command groups, one line each. group: that group's commands. "
             "text, kind or tag: search across groups. command: one command's arguments, results, "
             "errors and examples.",
             genericInput("describe")));
    out.push_back(tool("exec", "Execute a command", "Run one command or an atomic batch.",
                       genericInput("exec")));
    if (queryTool_)
        out.push_back(
            tool("query", "Query the session", "Run a read-only command.", genericInput("query")));
    return out;
}
Result<json::Value> Server::call(std::string_view name, const json::Value& args) {
    SUPPLE_TRY(prepareProxy());
    delivery_ = rpc::Delivery::Sent;  // local validation is never permission to retry
    auto result = callTool(name, args);
    if (result || !proxyClient_) return result;
    const bool unsent = delivery_ == rpc::Delivery::Unsent;
    if (!unsent && proxyClient_->connectionGeneration()) return result;
    // Refresh for the next call even when this one was sent but unanswered.
    // Only a request known not to have been sent may run again; reroute it
    // through fresh query admission and dedicated-tool lookup before retrying.
    const auto ready = prepareProxy();
    return ready && unsent ? callTool(name, args) : result;
}
Result<json::Value> Server::callTool(std::string_view name, const json::Value& args) {
    if (name == "describe" || name == "exec" || (name == "query" && queryTool_))
        SUPPLE_TRY(validateGenericInput(name, args));
    if (name == "describe") {
        auto command = stringField(args, "command");
        if (!command.empty()) {
            auto params = json::Value::object({{"command", command}});
            auto described = invoke_("registry.describe", params, origin_);
            if (!described) return described.error();
            return cmd::compactDescribe(std::move(*described));
        }
        const auto group = stringField(args, "group");
        const bool filtered = !group.empty() || !stringField(args, "tag").empty() ||
                              !stringField(args, "kind").empty() ||
                              !stringField(args, "text").empty();
        if (!filtered) {
            auto groups = invoke_("registry.groups", json::Value::object(), origin_);
            if (!groups) return groups.error();
            return cmd::groupIndex(*groups);
        }
        json::Value filters = json::Value::object();
        for (auto key : {"group", "tag", "kind", "text"})
            if (auto value = stringField(args, key); !value.empty()) filters[key] = value;
        auto listed = invoke_("registry.list", filters, origin_);
        if (!listed) return listed.error();
        return cmd::rowIndex(*listed);
    }
    if (name == "exec") {
        if (auto* batch = args.find("batch")) return invoke_("batch", *batch, origin_);
        auto command = stringField(args, "command");
        if (command.empty())
            return Error("mcp.arguments", "exec needs command or batch", "/arguments",
                         "provide command and args, or batch");
        auto* params = args.find("args");
        return invoke_(command, params ? *params : json::Value::object(), origin_);
    }
    if (name == "query" && queryTool_) {
        auto command = stringField(args, "command");
        auto it = kinds_.find(command);
        if (it == kinds_.end() || it->second != cmd::Kind::Query)
            return Error("mcp.query", "query needs a registered read-only command",
                         "/arguments/command", "use describe to find a query command");
        auto* params = args.find("args");
        return invoke_(command, params ? *params : json::Value::object(), origin_);
    }
    auto it = commands_.find(std::string(name));
    if (it == commands_.end()) return Error("mcp.tool", "unknown tool", "/name", "use tools/list");
    return invoke_(it->second, args, origin_);
}
std::optional<json::Value> Server::handle(json::Value request) {
    if (!request.isObject()) return error(nullptr, -32600, "Invalid Request");
    auto* id = request.find("id");
    auto* version = request.find("jsonrpc");
    auto* method = request.find("method");
    auto* params = request.find("params");
    const bool validId = id && (id->isString() || id->isInt() || id->isNull());
    if (validId && !rpc::requestIdFits(*id)) {
        auto reply = error(nullptr, -32600, "Request ID exceeds 1024 serialized bytes");
        reply["error"]["data"] =
            rpc::errorJson(Error("rpc.id_size", "request ID exceeds 1024 serialized bytes", "/id",
                                 "use a shorter request ID"));
        return reply;
    }
    if (!version || !version->isString() || version->asString() != "2.0" || !method ||
        !method->isString() || (id && !validId) ||
        (params && !(params->isObject() || params->isArray())))
        return error(validId ? *id : json::Value(nullptr), -32600, "Invalid Request");
    if (!id) return std::nullopt;
    if (params && !params->isObject()) return error(*id, -32602, "Invalid params");
    auto args = params ? std::move(request["params"]) : json::Value::object();
    auto name = method->asString();
    if (name == "initialize") {
        auto* requested = args.find("protocolVersion");
        if (!requested || !requested->isString())
            return error(*id, -32602, "Missing protocolVersion");
        auto* clientInfo = args.find("clientInfo");
        auto* meta = args.find("_meta");
        auto stringMember = [](const json::Value* object, std::string_view key) {
            const auto* member = object ? object->find(key) : nullptr;
            return !member || member->isString();
        };
        if (clientInfo && (!clientInfo->isObject() || !stringMember(clientInfo, "name") ||
                           !stringMember(clientInfo, "version")))
            return error(*id, -32602, "clientInfo must be an object with string name/version");
        if (meta && (!meta->isObject() || !stringMember(meta, "agent")))
            return error(*id, -32602, "_meta must be an object with a string agent");
        origin_.client = clientInfo ? stringField(*clientInfo, "name") : std::string{};
        origin_.agent = meta ? stringField(*meta, "agent") : std::string{};
        auto versionName = requested->asString();
        if (versionName != "2025-06-18" && versionName != "2025-11-25") versionName = "2025-11-25";
        if (proxyClient_) {
            auto ready = prepareProxy();
            if (!ready) return error(*id, -32000, ready.error().toString());
            auto hello = json::Value::object(
                {{"client", origin_.client.empty() ? "mcp-client" : origin_.client},
                 {"agent", origin_.agent},
                 {"protocol", 1},
                 {"mcp", true}});
            auto greeted = proxyClient_->call("rpc.hello", hello);
            if (!greeted) return error(*id, -32000, greeted.error().toString());
        }
        initialized_ = true;
        auto result = json::Value::object(
            {{"protocolVersion", versionName}, {"capabilities", json::Value::object()}});
        result["capabilities"]["tools"] = json::Value::object();
        if (proxyClient_) result["capabilities"]["tools"]["listChanged"] = true;
        result["serverInfo"] = json::Value::object();
        result["serverInfo"]["name"] = std::string(product::kSlug);
        result["serverInfo"]["version"] = std::string(product::kVersion);
        result["instructions"] =
            "Dedicated tools cover common commands (or all public commands with --tools all). "
            "Use describe to discover other commands, then exec or query to call them. "
            "Calling describe with no arguments lists the command groups, one line each; "
            "describe {group} lists a group's commands and describe {command} gives one "
            "command's arguments. "
            "Successful command results may include warnings: command warnings followed by "
            "bus diagnostics {code: string, message: string, path: string}, with reason: string "
            "(a fixed word for the cause) where the code names its causes. Paths are retained "
            "as emitted. Non-object results with bus warnings become {result: value, warnings: "
            "[...]}. Batch warnings stay on each step's result.";
        return response(*id, std::move(result));
    }
    if (!initialized_) return error(*id, -32000, "Initialize first");
    if (name == "ping") return response(*id, json::Value::object());
    if (name == "tools/list") {
        auto ready = prepareProxy();
        if (!ready) return error(*id, -32000, ready.error().toString());
        auto result = json::Value::object({{"tools", tools()}});
        return response(*id, std::move(result));
    }
    if (name == "tools/call") {
        auto toolName = stringField(args, "name");
        auto* arguments = args.find("arguments");
        if (toolName.empty() || (arguments && !arguments->isObject()))
            return error(*id, -32602, "tools/call needs name and object arguments");
        auto result = call(toolName, arguments ? *arguments : json::Value::object());
        if (!result && result.error().code == "mcp.tool") return error(*id, -32601, "Unknown tool");
        if (result && !detail::resultFits(*result)) result = detail::responseTooLarge();
        auto output = json::Value::object({{"content", json::Value::array()}});
        json::Value text = json::Value::object();
        text["type"] = "text";
        json::Value audio = json::Value::array();
        if (result) {
            // Audio content (ADR-0105) from the files the result names; the
            // text and structured copies carry the descriptors, not the audio.
            if (result->isObject() &&
                inlineAudioCommand(commandOf(toolName, arguments ? *arguments : json::Value())))
                audio = audioBlocks(*result);
            // MCP structured content is an object; other results go as text only.
            text["text"] = json::writeCompact(*result);
            if (result->isObject()) output["structuredContent"] = std::move(*result);
        } else {
            output["isError"] = true;
            auto diagnostic = rpc::errorJson(result.error());
            detail::WireSize size;
            const bool fits =
                size.value(diagnostic) && size.plain < (detail::NativeWriter::kCapacity - 4096) / 2;
            if (!fits) result = detail::responseTooLarge();
            output["structuredContent"] =
                fits ? std::move(diagnostic) : rpc::errorJson(result.error());
            text["text"] = result.error().toString();
        }
        output["content"].push_back(std::move(text));
        for (auto& block : audio.asArray()) output["content"].push_back(std::move(block));
        return response(*id, std::move(output));
    }
    return error(*id, -32601, "Method not found");
}
namespace {

// The byte source the framing loop waits on: a stream (tests, in-process) or an
// fd it can poll with the tick's deadline.
struct Reader {
    virtual ~Reader() = default;
    virtual int wait(
        int timeoutMs,
        const std::vector<Tick::Watch>& watches) = 0;  // >0 ready, 0 not ready (yet), <0 end
    // After wait() > 0: up to `limit` (> 0) ready bytes ending at the first
    // newline, valid until the next call; empty at the end.
    virtual std::string_view take(std::size_t limit) = 0;
    virtual void pause(bool) {}
    virtual Status status() const { return {}; }
};

struct StreamReader : Reader {
    explicit StreamReader(std::istream& input) : input_(input) {}
    int wait(int, const std::vector<Tick::Watch>&) override {
        if (input_.rdbuf()->in_avail() > 0) return 1;
        return input_.peek() == std::char_traits<char>::eof() ? -1 : 1;
    }
    // Copies only what the stream holds (or the byte wait() peeked), so an
    // interactive stream never blocks for more and later lines stay unread.
    std::string_view take(std::size_t limit) override {
        auto* buffer = input_.rdbuf();
        const auto ready =
            static_cast<std::size_t>(std::max<std::streamsize>(buffer->in_avail(), 1));
        limit = std::min({limit, ready, sizeof(chunk_)});
        std::size_t n = 0;
        while (n < limit) {
            const auto next = buffer->sbumpc();
            if (std::char_traits<char>::eq_int_type(next, std::char_traits<char>::eof())) {
                input_.setstate(std::ios::eofbit);
                break;
            }
            chunk_[n++] = std::char_traits<char>::to_char_type(next);
            if (chunk_[n - 1] == '\n') break;
        }
        return {chunk_, n};
    }
    std::istream& input_;
    char chunk_[4096];
};

// Buffered: a multi-megabyte request costs a few reads, not a poll and a read
// per byte.
struct FdReader : Reader {
    explicit FdReader(int fd) : fd_(fd) {
#if defined(_WIN32)
        reader_ = std::thread([this] { readLoop(); });
#endif
    }
#if defined(_WIN32)
    ~FdReader() override {
        {
            std::lock_guard lock(mutex_);
            quit_ = true;
        }
        consumed_.notify_one();
        // Cancellation can race the reader's entry into synchronous ReadFile.
        // Retry only during shutdown until it exits; no idle polling.
        while (WaitForSingleObject(reader_.native_handle(), 10) == WAIT_TIMEOUT)
            CancelSynchronousIo(reader_.native_handle());
        reader_.join();
    }
#endif
    Status status() const override {
        return readError_.load() ? Status(Error("mcp.read", "failed to read stdio input", "/stdin",
                                                "check the input pipe or file"))
                                 : Status{};
    }
    void pause(bool value) override {
#if defined(_WIN32)
        {
            std::lock_guard lock(mutex_);
            paused_ = value;
        }
        consumed_.notify_one();
#else
        (void)value;
#endif
    }
    int wait(int timeoutMs, const std::vector<Tick::Watch>& watches) override {
        const bool buffered = pos_ < end_;
        if (buffered && watches.empty()) return 1;
#if defined(_WIN32)
        std::vector<WaitItem> fds{{inputReady_.waitable(), kWaitRead, 0}};
#else
        std::vector<WaitItem> fds{{fd_, kWaitRead, 0}};
#endif
        for (const auto& watch : watches) fds.push_back({watch.source, watch.events, 0});
        const int ready = waitFor(fds, buffered ? 0 : timeoutMs);
        if (ready < 0) {
            if (errno == EINTR) return 0;
            readError_.store(errno ? errno : EIO);
            return -1;
        }
        bool serviced = false;
        for (std::size_t i = 0; i < watches.size(); ++i) {
            if (!fds[i + 1].ready) continue;
            // The owner validates snapshots if a preceding callback removed a
            // later fd; callbacks only publish work, service runs below.
            watches[i].ready(fds[i + 1].ready);
            serviced = true;
        }
        if (serviced) return 0;
        if (buffered) return 1;
        if (ready == 0) return 0;
        if (fds[0].ready & kWaitInvalid) {
            readError_.store(EBADF);
            return -1;
        }
        return (fds[0].ready & (kWaitRead | kWaitHangup | kWaitError)) ? 1 : -1;
    }
    std::string_view take(std::size_t limit) override {
        if (pos_ == end_) {
#if defined(_WIN32)
            {
                std::lock_guard lock(mutex_);
                if (!inboxSize_) return {};
                inputReady_.drain();
                std::copy_n(inbox_, inboxSize_, buffer_);
                pos_ = 0;
                end_ = inboxSize_;
                inboxSize_ = 0;
            }
            consumed_.notify_one();
#else
            ssize_t n;
            do n = ::read(fd_, buffer_, sizeof(buffer_));
            while (n < 0 && errno == EINTR);
            if (n <= 0) {
                if (n < 0) readError_.store(errno);
                return {};
            }
            pos_ = 0;
            end_ = static_cast<std::size_t>(n);
#endif
        }
        const char* start = buffer_ + pos_;
        std::size_t n = std::min(limit, end_ - pos_);
        if (const void* newline = std::memchr(start, '\n', n))
            n = static_cast<std::size_t>(static_cast<const char*>(newline) - start) + 1;
        pos_ += n;
        return {start, n};
    }
#if defined(_WIN32)
    void readLoop() {
        const auto handle = reinterpret_cast<HANDLE>(detail::checkedNativeHandle(fd_));
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                consumed_.wait(lock, [this] { return quit_ || (!paused_ && inboxSize_ == 0); });
                if (quit_) return;
            }
            DWORD count = 0;
            const bool ok = ReadFile(handle, inbox_, sizeof(inbox_), &count, nullptr) != 0;
            if (!ok) {
                const auto code = GetLastError();
                if (code != ERROR_BROKEN_PIPE && code != ERROR_HANDLE_EOF)
                    readError_.store(static_cast<int>(code));
            }
            {
                std::lock_guard lock(mutex_);
                inboxSize_ = ok ? count : 0;
                inputReady_.notify();
            }
            if (!ok || !count) return;
        }
    }
    WakeEvent inputReady_;
    std::mutex mutex_;
    std::condition_variable consumed_;
    bool quit_ = false;
    bool paused_ = false;
    char inbox_[65536];
    std::size_t inboxSize_ = 0;
    std::thread reader_;
#endif
    int fd_;
    std::atomic<int> readError_{0};
    char buffer_[65536];
    std::size_t pos_ = 0, end_ = 0;
};

// Each span ends at the next service point (newline, 4 KiB boundary
// or refill). Service and dispatch both run on the model thread.
Status pump(Server& server, Reader& reader, std::ostream* output, const Tick& tick,
            detail::NativeWriter* writer = nullptr) {
    const bool periodic = tick.fn && !tick.deadline && !tick.watches;
    std::size_t bytes = 0;
    std::string frame;
    bool overflow = false;
    auto last = std::chrono::steady_clock::now();
    auto runTick = [&] {
        if (tick.fn) tick.fn();
        last = std::chrono::steady_clock::now();
    };
    const auto serviceTimeout = [&] {
        if (periodic)
            return rpc::detail::waitMilliseconds(last + tick.interval -
                                                 std::chrono::steady_clock::now());
        if (tick.deadline) {
            if (auto next = tick.deadline()) {
                const auto now = std::chrono::steady_clock::now();
                return *next <= now ? 0 : rpc::detail::waitMilliseconds(*next - now);
            }
        }
        return -1;
    };
    auto reserveOutput = [&]() -> Status {
        if (!writer) return {};
        if (writer->idle()) return writer->status();
        reader.pause(true);
        for (;;) {
            writer->drainProgress();
            SUPPLE_TRY(writer->status());
            if (writer->idle()) {
                reader.pause(false);
                return writer->status();
            }
            auto watches = tick.watches ? tick.watches() : std::vector<Tick::Watch>{};
            std::vector<WaitItem> sources{{writer->progress(), kWaitRead}};
            for (const auto& watch : watches) sources.push_back({watch.source, watch.events});
            const int timeout = serviceTimeout();
            if (timeout == 0) {
                runTick();
                continue;
            }
            const int ready = waitFor(sources, timeout);
            if (ready < 0) {
                if (errno == EINTR) {
                    runTick();
                    continue;
                }
                return Error("mcp.wait", "failed waiting for output/service", "/stdout",
                             "check native service sources");
            }
            bool serviced = ready == 0;
            for (std::size_t i = 0; i < watches.size(); ++i)
                if (sources[i + 1].ready) {
                    watches[i].ready(sources[i + 1].ready);
                    serviced = true;
                }
            if (serviced) runTick();
        }
    };
    auto deliver = [&](const json::Value& notifications,
                       std::optional<json::Value> reply) -> Status {
        detail::WireSize size{false};
        for (const auto& notification : notifications.asArray())
            if (!size.value(notification) || !size.add(1, 1))
                return Error("mcp.write", "notification packet exceeds output budget", "/stdout",
                             "check the server notification source");
        auto actual = std::move(reply);
        if (actual && (!size.value(*actual) || !size.add(1, 1))) {
            const auto* id = actual->find("id");
            auto fallback = error(id ? *id : json::Value(nullptr), -32000, "Response too large");
            fallback["error"]["data"] = rpc::errorJson(detail::responseTooLarge());
            actual = std::move(fallback);
            detail::WireSize finalSize{false};
            for (const auto& notification : notifications.asArray())
                if (!finalSize.value(notification) || !finalSize.add(1, 1))
                    return Error("mcp.write", "fallback notification exceeds output budget");
            if (!finalSize.value(*actual) || !finalSize.add(1, 1))
                return Error("mcp.write", "fallback exceeds output budget");
        }
        std::string packet;
        for (const auto& notification : notifications.asArray())
            packet += json::writeCompact(notification) + '\n';
        if (actual) packet += json::writeCompact(*actual) + '\n';
        if (packet.empty()) return {};
        if (writer) return writer->submit(std::move(packet));
        *output << packet;
        output->flush();
        return *output ? Status{} : Status(Error("mcp.write", "failed to write stdio response"));
    };
    constexpr std::size_t kServiceBytes = 4096;
    while (true) {
        SUPPLE_TRY(reserveOutput());
        const int timeout = serviceTimeout();
        if (timeout == 0) {
            runTick();
            continue;
        }
        auto watches = tick.watches ? tick.watches() : std::vector<Tick::Watch>{};
        const int ready = reader.wait(timeout, watches);
        if (ready < 0) break;
        if (ready == 0) {
            runTick();
            continue;
        }
        auto span = reader.take(kServiceBytes - bytes % kServiceBytes);
        if (span.empty()) break;
        bytes += span.size();
        const bool boundary = span.back() == '\n';
        if (boundary) span.remove_suffix(1);
        if (!overflow) {
            if (span.size() <= rpc::kMaxMessageBytes - frame.size())
                frame.append(span);
            else {
                frame.clear();
                overflow = true;
            }
        }
        if (!boundary) continue;
        if (overflow) {
            SUPPLE_TRY(deliver(json::Value::array(), error(nullptr, -32600, "Message too large")));
            frame.clear();
            overflow = false;
            continue;
        }
        auto parsed = json::parse(
            frame, {.maxBytes = rpc::kMaxMessageBytes, .maxValues = rpc::kMaxFrameValues});
        auto reply = parsed ? server.handle(std::move(*parsed))
                            : std::optional<json::Value>(error(nullptr, -32700, "Parse error"));
        if (!parsed) (*reply)["error"]["data"] = rpc::errorJson(parsed.error());
        SUPPLE_TRY(deliver(server.takeNotifications(), std::move(reply)));
        frame.clear();
    }
    if (overflow) {
        SUPPLE_TRY(deliver(json::Value::array(), error(nullptr, -32600, "Message too large")));
    }
    SUPPLE_TRY(reserveOutput());
    return reader.status();
}

}  // namespace

Status Server::serve(std::istream& input, std::ostream& output, Tick tick) {
    StreamReader reader(input);
    return pump(*this, reader, &output, tick);
}

Status Server::serve(int fd, std::ostream& output, Tick tick) {
    FdReader reader(fd);
    return pump(*this, reader, &output, tick);
}
Status Server::serve(int inputFd, int outputFd, Tick tick) {
    if (inputFd < 0)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#if defined(_WIN32)
    if (detail::checkedNativeHandle(inputFd) == -1)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#else
    if (::fcntl(inputFd, F_GETFD) < 0)
        return Error("mcp.read", "invalid input descriptor", "/stdin", "provide a pipe or file");
#endif
    auto writer = detail::NativeWriter::create(outputFd);
    if (!writer) return writer.error();
    FdReader reader(inputFd);
    return pump(*this, reader, nullptr, tick, writer->get());
}
}  // namespace supple::mcp
