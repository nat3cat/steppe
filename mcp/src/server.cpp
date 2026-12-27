// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/files.h>
#include <supple/cmd/describe.h>
#include <supple/cmd/inline_audio.h>
#include <supple/mcp/server.h>
#include <supple/product.h>
#include <supple/rpc/model_loop.h>
#include <algorithm>
#include <string>
#include <string_view>
#include "native_writer.h"
#include "wire_size.h"

namespace supple::mcp {
namespace {
json::Value objectSchema(std::initializer_list<std::pair<std::string, json::Value>> properties,
                         std::initializer_list<std::string> required = {}) {
    auto value = schema::typeExport("object");
    value["properties"] = json::Value::object();
    for (const auto& [name, schema] : properties) value["properties"][name] = schema;
    value["required"] = json::Value::array();
    for (const auto& name : required) value["required"].push_back(name);
    value["additionalProperties"] = false;
    return value;
}
std::string stringField(const json::Value& value, std::string_view key) {
    auto* part = value.isObject() ? value.find(key) : nullptr;
    return part && part->isString() ? part->asString() : std::string{};
}
json::Value genericInput(std::string_view name) {
    const auto string = schema::typeExport("string"), object = schema::typeExport("object");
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
                 json::Value output = schema::typeExport("object")) {
    auto value = json::Value::object({{"name", std::move(name)},
                                      {"title", std::move(title)},
                                      {"description", std::move(description)},
                                      {"inputSchema", std::move(input)}});
    // MCP output schemas must describe an object; results declared as any
    // JSON value (an empty schema) advertise none.
    if (stringField(output, "type") == "object") value["outputSchema"] = std::move(output);
    return value;
}
// One order wherever a proxy's list came from, so that an unchanged one compares equal.
void sortTools(json::Value& tools) {
    auto& list = tools.asArray();
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
        return stringField(a, "name") < stringField(b, "name");
    });
}
// The commands whose results may name files to attach as audio content: only these, so no other
// result (a script's, say) can make the adapter read a file. A job's result is a part of what
// shows the job, whose own `inline_audio` the bus wrote (Dispatcher::finishResult).
bool inlineAudioCommand(std::string_view command) {
    command = command.substr(0, command.find('@'));
    return command == "render" || command == "render.mix" || command == "render.stems" ||
           command == "render.regions" || command == "render.audition" ||
           command == "music.preview" || command == "midi.preview" || command == "job.wait" ||
           command == "job.get" || command == "job.status";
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
    if (tool == "query") return stringField(args, "command");
    const auto it = commands_.find(std::string(tool));
    return it == commands_.end() ? std::string() : it->second;
}

Server::Server(const cmd::Registry& registry, cmd::Dispatcher& dispatcher, ToolSet tools) {
    invoke_ = [&dispatcher](std::string_view name, const json::Value& args,
                            const cmd::Origin& origin) {
        return dispatcher.executeWaiting({std::string(name), args, origin});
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
Server::Server(rpc::Client& client, Reconnect reconnect, ToolSet tools, json::Value known)
    : dedicated_(std::move(known)),
      proxyClient_(&client),
      reconnect_(std::move(reconnect)),
      toolSet_(tools) {
    sortTools(dedicated_);
    for (const auto& item : dedicated_.asArray())
        if (stringField(item, "name") == "session_describe") queryTool_ = true;
    invoke_ = [this, &client](std::string_view name, const json::Value& args, const cmd::Origin&) {
        auto call = client.callWithDelivery(name, args);
        delivery_ = call.delivery;
        return std::move(call.result);
    };
}
std::unique_ptr<Server> Server::proxy(rpc::Client& client, Reconnect reconnect, ToolSet tools,
                                      json::Value known) {
    return std::unique_ptr<Server>(
        new Server(client, std::move(reconnect), tools, std::move(known)));
}
void Server::tryProxy() {
    if (!proxyClient_) return;
    // A client gives a server that says nothing at its start up, and an app that
    // is busy or hangs may not answer for a minute.
    constexpr std::chrono::milliseconds kPatience{5000};
    const auto usual = proxyClient_->timeout();
    proxyClient_->setTimeout(std::min(usual, kPatience));
    (void)prepareProxy();  // the next call tries again, and reports what is wrong
    proxyClient_->setTimeout(usual);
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
        cmd::CommandMetadata metadata(name, kinds.at(name));
        metadata.summary = stringField(*described, "summary");
        metadata.description = stringField(*described, "description");
        metadata.mcpHint = stringField(*described, "mcp_hint");
        const auto* input = described->find("args");
        auto definition = cmd::mcpTool(metadata, input ? *input : objectSchema({}));
        auto toolName = stringField(definition, "name");
        commandsByTool[toolName] = name;
        dedicated.push_back(std::move(definition));
    }
    if (proxyClient_->connectionGeneration() != generation)
        return Error("mcp.registry", "connection changed while reading the command catalogue",
                     "/commands", "retry after the application has restarted");
    sortTools(dedicated);
    index_ = std::move(*listed);
    dedicated_ = std::move(dedicated);
    commands_.swap(commandsByTool);
    kinds_.swap(kinds);
    queryTool_ = latest.contains("session.describe");
    catalogueGeneration_ = generation;
    toolsChanged_ = !shown_.isNull() && tools() != shown_;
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
    std::string discovery =
        queryTool_ ? "Discover commands for Music Code synthesis, generative racks, MIDI, DSP, "
                     "plugins and mixing. "
                   : "Discover plugin sandbox commands for DSP, patches, rendering and analysis. ";
    discovery +=
        "No arguments lists groups. Use group for commands, text for names and summaries, "
        "kind or tag to filter, or command for full usage, schemas, errors and examples.";
    auto describe =
        tool("describe", "Describe commands", std::move(discovery), genericInput("describe"));
    describe["annotations"] = json::Value::object({{"readOnlyHint", true}});
    out.push_back(std::move(describe));
    out.push_back(tool("exec", "Execute a command",
                       "Run a registry command with args or an atomic batch.",
                       genericInput("exec")));
    if (queryTool_) {
        auto query = tool("query", "Query the session",
                          "Run a read-only registry command with args.", genericInput("query"));
        query["annotations"] = json::Value::object({{"readOnlyHint", true}});
        out.push_back(std::move(query));
    }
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
    if (!unsent) return result;
    if (!ready) return ready.error();
    return callTool(name, args);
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
        auto command = stringField(args, "command");
        if (auto* batch = args.find("batch")) {
            if (!command.empty() || args.find("args"))
                return Error("mcp.arguments", "exec takes command or batch, not both", "/arguments",
                             "put the command in the batch's steps, or drop batch");
            return invoke_("batch", *batch, origin_);
        }
        if (command.empty())
            return Error("mcp.arguments", "exec needs command or batch", "/arguments",
                         "provide command and args, or batch");
        auto* params = args.find("args");
        return invoke_(command, params ? *params : json::Value::object(), origin_);
    }
    if (name == "query" && queryTool_) {
        auto command = stringField(args, "command");
        auto it = kinds_.find(command.substr(0, command.find('@')));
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
std::string Server::instructions() const {
    std::string text =
        std::string(product::kName) +
        (queryTool_
             ? " DAW for recording, MIDI, Lua Music Code, modular racks, C++ DSP and mixing. "
               "session_describe shows tracks and sound sources. "
             : " plugin sandbox for testing instruments and effects, rendering and comparing "
               "sounds. ");
    text +=
        "Dedicated tools use underscores. Registry names use dots. "
        "describe {} lists groups, describe {group} lists commands and describe "
        "{command} gives full usage, schemas and examples. ";
    if (queryTool_) text += "Use query for read-only commands. ";
    return text +
           "Use exec with command and args, or batch for atomic edits. "
           "Successful command results may include warnings: command warnings followed by "
           "bus diagnostics {code: string, message: string, path: string}, with reason: string "
           "(a fixed word for the cause) where the code names its causes. Paths are retained "
           "as emitted. Non-object results with bus warnings become {result: value, warnings: "
           "[...]}. Batch warnings stay on each step's result.";
}
namespace {
// The reply to a request that is not JSON-RPC 2.0, or none when it is.
std::optional<json::Value> refusedEnvelope(const json::Value& request) {
    if (!request.isObject()) return rpc::errorReply(nullptr, -32600, "Invalid Request");
    const auto* id = request.find("id");
    const auto* version = request.find("jsonrpc");
    const auto* method = request.find("method");
    const auto* params = request.find("params");
    const bool validId = id && (id->isString() || id->isInt() || id->isNull());
    if (validId && !rpc::requestIdFits(*id))
        return rpc::errorReply(nullptr, -32600, "Request ID exceeds 1024 serialized bytes",
                               Error("rpc.id_size", "request ID exceeds 1024 serialized bytes",
                                     "/id", "use a shorter request ID"));
    if (!version || !version->isString() || version->asString() != "2.0" || !method ||
        !method->isString() || (id && !validId) ||
        (params && !(params->isObject() || params->isArray())))
        return rpc::errorReply(validId ? *id : json::Value(nullptr), -32600, "Invalid Request");
    return std::nullopt;
}
}  // namespace

std::optional<json::Value> Server::handle(json::Value request) {
    if (auto refused = refusedEnvelope(request)) return refused;
    const auto* id = request.find("id");
    if (!id) return std::nullopt;  // a notification
    const auto* params = request.find("params");
    if (params && !params->isObject()) return rpc::errorReply(*id, -32602, "Invalid params");
    const std::string method = request.find("method")->asString();
    const json::Value args = params ? std::move(request["params"]) : json::Value::object();
    if (method == "initialize") return initialize(*id, args);
    if (!initialized_) return rpc::errorReply(*id, -32000, "Initialize first");
    if (method == "ping") return rpc::reply(*id, json::Value::object());
    if (method == "tools/list") {
        tryProxy();
        toolsChanged_ = false;  // this answer is the news
        shown_ = tools();
        return rpc::reply(*id, json::Value::object({{"tools", shown_}}));
    }
    if (method == "tools/call") return toolReply(*id, args);
    return rpc::errorReply(*id, -32601, "Method not found");
}

json::Value Server::initialize(const json::Value& id, const json::Value& args) {
    auto* requested = args.find("protocolVersion");
    if (!requested || !requested->isString())
        return rpc::errorReply(id, -32602, "Missing protocolVersion");
    auto* clientInfo = args.find("clientInfo");
    auto* meta = args.find("_meta");
    auto stringMember = [](const json::Value* object, std::string_view key) {
        const auto* member = object ? object->find(key) : nullptr;
        return !member || member->isString();
    };
    if (clientInfo && (!clientInfo->isObject() || !stringMember(clientInfo, "name") ||
                       !stringMember(clientInfo, "version")))
        return rpc::errorReply(id, -32602, "clientInfo must be an object with string name/version");
    if (meta && (!meta->isObject() || !stringMember(meta, "agent")))
        return rpc::errorReply(id, -32602, "_meta must be an object with a string agent");
    origin_.client = clientInfo ? stringField(*clientInfo, "name") : std::string{};
    origin_.agent = meta ? stringField(*meta, "agent") : std::string{};
    auto versionName = requested->asString();
    if (versionName != "2025-06-18" && versionName != "2025-11-25") versionName = "2025-11-25";
    tryProxy();
    if (proxyClient_ && proxyClient_->connectionGeneration()) {
        // A connection made before this client introduced itself.
        auto hello =
            json::Value::object({{"client", origin_.client.empty() ? "mcp-client" : origin_.client},
                                 {"agent", origin_.agent},
                                 {"protocol", 1},
                                 {"mcp", true}});
        (void)proxyClient_->call("rpc.hello", hello);
    }
    initialized_ = true;
    auto result = json::Value::object(
        {{"protocolVersion", versionName}, {"capabilities", json::Value::object()}});
    result["capabilities"]["tools"] = json::Value::object();
    if (proxyClient_) result["capabilities"]["tools"]["listChanged"] = true;
    result["serverInfo"] = json::Value::object();
    result["serverInfo"]["name"] = std::string(product::kSlug);
    result["serverInfo"]["version"] = std::string(product::kVersion);
    result["instructions"] = instructions();
    return rpc::reply(id, std::move(result));
}

json::Value Server::toolReply(const json::Value& id, const json::Value& args) {
    auto toolName = stringField(args, "name");
    auto* arguments = args.find("arguments");
    if (toolName.empty() || (arguments && !arguments->isObject()))
        return rpc::errorReply(id, -32602, "tools/call needs name and object arguments");
    auto result = call(toolName, arguments ? *arguments : json::Value::object());
    if (!result && result.error().code == "mcp.tool")
        return rpc::errorReply(id, -32601, "Unknown tool");
    if (result && !detail::resultFits(*result)) result = detail::responseTooLarge();
    auto output = json::Value::object({{"content", json::Value::array()}});
    json::Value text = json::Value::object();
    text["type"] = "text";
    json::Value audio = json::Value::array();
    if (result) {
        // Audio content from the files the result names; the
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
        output["structuredContent"] = fits ? std::move(diagnostic) : rpc::errorJson(result.error());
        text["text"] = result.error().toString();
    }
    output["content"].push_back(std::move(text));
    for (auto& block : audio.asArray()) output["content"].push_back(std::move(block));
    return rpc::reply(id, std::move(output));
}
}  // namespace supple::mcp
