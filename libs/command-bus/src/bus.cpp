// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/ascii.h>
#include <supple/base/closest.h>
#include <supple/cmd/bus.h>
#include <supple/cmd/describe.h>
#include <supple/diagctx/commands.h>
#include <supple/product.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <set>
#include "bus_detail.h"

namespace supple::cmd {
using detail::exposureName;
using detail::kindName;
using detail::stringField;

json::Value encodeError(const Error& error, ErrorFormat format) {
    auto out = json::Value::object({{"code", error.code}, {"message", error.message}});
    if (format != ErrorFormat::Cli || !error.path.empty()) out["path"] = error.path;
    if (format != ErrorFormat::Cli || !error.hint.empty()) out["hint"] = error.hint;
    if (format != ErrorFormat::Command && error.loc) {
        out["line"] = error.loc->line;
        out["column"] = error.loc->column;
    }
    if (!error.details.empty()) {
        auto details = json::Value::array();
        for (const auto& detail : error.details) details.push_back(encodeError(detail, format));
        out["details"] = std::move(details);
    }
    return out;
}

namespace detail {
std::string kindName(Kind kind) {
    switch (kind) {
        case Kind::Query:
            return "query";
        case Kind::Edit:
            return "edit";
        case Kind::Action:
            return "action";
    }
    return {};
}
std::string exposureName(Exposure exposure) {
    switch (exposure) {
        case Exposure::McpTool:
            return "mcp-tool";
        case Exposure::McpExec:
            return "mcp-exec";
        case Exposure::Internal:
            return "internal";
    }
    return {};
}
std::string stringField(const json::Value& value, std::string_view key) {
    const auto* member = value.find(key);
    return member && member->isString() ? member->asString() : std::string{};
}
}  // namespace detail

namespace {
[[maybe_unused]] bool validName(std::string_view name) {
    if (name.empty()) return false;
    bool segmentStart = true;
    for (char ch : name) {
        if (ch == '.') {
            if (segmentStart) return false;
            segmentStart = true;
        } else if (segmentStart) {
            if (ch < 'a' || ch > 'z') return false;
            segmentStart = false;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-'))
            return false;
    }
    return !segmentStart;
}
json::Value exampleJson(const Example& example) {
    return json::Value::object({{"title", example.title},
                                {"args", example.args},
                                {"result", example.result},
                                {"fixture", example.fixture}});
}
json::Value commandJson(const CommandInfo& info) {
    auto out = json::Value::object({{"name", info.name},
                                    {"version", info.version},
                                    {"kind", kindName(info.kind)},
                                    {"exposure", exposureName(info.exposure)},
                                    {"summary", info.summary},
                                    {"description", info.description},
                                    {"tags", json::Value::array()}});
    if (!info.mcpHint.empty()) out["mcp_hint"] = info.mcpHint;
    for (const auto& tag : info.tags) out["tags"].push_back(tag);
    out["args"] = info.argsSchema;
    out["result"] = info.resultSchema;
    out["errors"] = json::Value::array();
    for (const auto& error : info.errors) {
        auto item =
            json::Value::object({{"code", error.code}, {"when", error.when}, {"hint", error.hint}});
        out["errors"].push_back(std::move(item));
    }
    out["examples"] = json::Value::array();
    for (const auto& example : info.examples) out["examples"].push_back(exampleJson(example));
    return out;
}
json::Value objectSchema(std::initializer_list<std::pair<std::string, json::Value>> fields,
                         std::initializer_list<std::string> required = {}) {
    auto out = json::Value::object({{"type", "object"}, {"properties", json::Value::object()}});
    for (const auto& [name, schema] : fields) out["properties"][name] = schema;
    out["required"] = json::Value::array();
    for (const auto& name : required) out["required"].push_back(name);
    out["additionalProperties"] = false;
    return out;
}
json::Value typeSchema(std::string_view type) {
    return json::Value::object({{"type", std::string(type)}});
}
// Handler schemas stay strict; exported schemas also describe the diagnostics
// that dispatch attaches after a successful invocation/transaction.
json::Value warningSchema() {
    return typeSchema("object");  // the shared contract is documented once, outside tool schemas
}
json::Value warningArray() {
    auto out = typeSchema("array");
    out["items"] = warningSchema();
    return out;
}
json::Value replySchema(json::Value raw) {
    if (auto* alternatives = raw.find("oneOf"); alternatives && alternatives->isArray()) {
        for (auto& variant : raw["oneOf"].asArray()) variant = replySchema(std::move(variant));
        return raw;
    }
    if (auto* alternatives = raw.find("anyOf"); alternatives && alternatives->isArray()) {
        for (auto& variant : raw["anyOf"].asArray()) variant = replySchema(std::move(variant));
        return raw;
    }
    const auto* type = raw.find("type");
    if (!type || !type->isString()) return raw;  // any JSON, including replies with diagnostics
    if (type->asString() != "object") {
        auto wrapped =
            objectSchema({{"result", raw}, {"warnings", warningArray()}}, {"result", "warnings"});
        auto out = json::Value::object();
        out["oneOf"] = json::Value::array();
        out["oneOf"].push_back(std::move(raw));
        out["oneOf"].push_back(std::move(wrapped));
        return out;
    }
    if (!raw.find("properties")) raw["properties"] = json::Value::object();
    auto* existing = raw["properties"].find("warnings");
    auto combined = warningArray();
    if (existing) {
        const auto old = *existing;
        const auto* oldType = old.find("type");
        if (oldType && *oldType == "array") {
            combined = old;
            combined.asObject().erase("maxItems");
            combined.asObject().erase("uniqueItems");
            if (const auto* items = old.find("items")) {
                const auto* itemType = items->find("type");
                if (itemType && *itemType == "object") {
                    combined["items"] = warningSchema();
                } else {
                    combined["items"] = json::Value::object();
                    combined["items"]["anyOf"] = json::Value::array();
                    combined["items"]["anyOf"].push_back(*items);
                    combined["items"]["anyOf"].push_back(warningSchema());
                }
            }
        } else {
            // A command-owned scalar/object warning keeps its value. Only
            // warning-bearing replies turn it into the first array entry.
            combined["items"] = json::Value::object();
            combined["items"]["anyOf"] = json::Value::array();
            combined["items"]["anyOf"].push_back(old);
            combined["items"]["anyOf"].push_back(warningSchema());
            auto variants = json::Value::array();
            variants.push_back(old);
            variants.push_back(std::move(combined));
            combined = json::Value::object();
            combined["anyOf"] = std::move(variants);
        }
    }
    raw["properties"]["warnings"] = std::move(combined);
    return raw;
}
void appendWarnings(json::Value& result, const std::vector<Warning>& warnings) {
    if (warnings.empty()) return;
    if (!result.isObject()) {
        auto wrapped = json::Value::object({{"result", std::move(result)}});
        result = std::move(wrapped);
    }
    if (!result.find("warnings")) result["warnings"] = json::Value::array();
    if (!result["warnings"].isArray()) {
        auto previous = std::move(result["warnings"]);
        result["warnings"] = json::Value::array();
        result["warnings"].push_back(std::move(previous));
    }
    const std::size_t commandWarnings = result["warnings"].size();
    for (const auto& warning : warnings) {
        auto& entries = result["warnings"].asArray();
        const bool alreadyReported = std::any_of(
            entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(commandWarnings),
            [&](const json::Value& entry) {
                const auto* code = entry.find("code");
                const auto* message = entry.find("message");
                const auto* path = entry.find("path");
                return code && message && path && *code == warning.code &&
                       *message == warning.message && *path == warning.path;
            });
        if (alreadyReported) continue;
        auto value = json::Value::object(
            {{"code", warning.code}, {"message", warning.message}, {"path", warning.path}});
        if (!warning.reason.empty()) value["reason"] = warning.reason;
        result["warnings"].push_back(std::move(value));
    }
}

Error requiredField(std::string_view field) {
    return Error("schema.missing", "missing required field", json::pointerJoin("", field),
                 "provide \"" + std::string(field) + "\"");
}
Status validateFields(const json::Value& args, std::initializer_list<std::string_view> required,
                      std::initializer_list<std::string_view> allowed) {
    if (!args.isObject()) return Error("schema.type", "expected object", "", "use an object");
    std::vector<Error> errors;
    for (auto key : required) {
        const auto* value = args.find(key);
        if (!value)
            errors.push_back(requiredField(key));
        else if (!value->isString())
            errors.emplace_back("schema.type", "expected string", json::pointerJoin("", key),
                                "use a string");
    }
    for (const auto& member : args.asObject()) {
        bool known = false;
        for (auto key : allowed)
            if (member.key == key) known = true;
        if (!known)
            errors.emplace_back("schema.unknown_member", "unknown member",
                                json::pointerJoin("", member.key), "remove this member");
    }
    if (errors.empty()) return {};
    if (errors.size() == 1) return errors.front();
    Error error("schema.invalid", "invalid arguments");
    error.details = std::move(errors);
    return error;
}
Status validateBatch(const json::Value& args) {
    std::vector<Error> errors;
    auto closed = [&](const json::Value& object, const std::string& path,
                      std::initializer_list<std::string_view> allowed) {
        if (!object.isObject()) {
            errors.emplace_back("schema.type", "expected object", path, "use an object");
            return false;
        }
        for (const auto& member : object.asObject()) {
            if (std::find(allowed.begin(), allowed.end(), member.key) != allowed.end()) continue;
            const auto closest = closestMatch(member.key, {allowed.begin(), allowed.size()});
            errors.emplace_back(
                "schema.unknown_member", "unknown member", json::pointerJoin(path, member.key),
                closest.empty() ? "remove this member" : "did you mean \"" + closest + "\"?");
        }
        return true;
    };
    auto field = [&](const json::Value& object, const std::string& path, std::string_view key,
                     bool required, std::string_view type) {
        const auto* value = object.find(key);
        const auto memberPath = json::pointerJoin(path, key);
        if (!value) {
            if (required)
                errors.emplace_back("schema.missing", "missing required field", memberPath,
                                    "provide \"" + std::string(key) + "\"");
        } else if ((type == "string" && !value->isString()) ||
                   (type == "array" && !value->isArray()) ||
                   (type == "object" && !value->isObject())) {
            errors.emplace_back("schema.type", "expected " + std::string(type), memberPath,
                                "use " + std::string(type));
        }
    };
    if (closed(args, "", {"label", "steps"})) {
        field(args, "", "label", false, "string");
        field(args, "", "steps", true, "array");
        const auto* steps = args.find("steps");
        if (steps && steps->isArray()) {
            for (std::size_t i = 0; i < steps->size(); ++i) {
                const auto path = json::pointerJoin("/steps", std::to_string(i));
                const auto& step = steps->at(i);
                if (!closed(step, path, {"command", "args", "as"})) continue;
                field(step, path, "command", true, "string");
                field(step, path, "args", false, "object");
                field(step, path, "as", false, "string");
            }
        }
    }
    if (errors.empty()) return {};
    if (errors.size() == 1) return errors.front();
    Error error("schema.invalid", "invalid arguments");
    error.details = std::move(errors);
    return error;
}
std::string pointerPrefix(std::string_view prefix, std::string_view path) {
    // Only JSON pointers nest; a text position ("1:43", notation) stays as it is.
    if (!path.empty() && path.front() != '/') return std::string(path);
    return std::string(prefix) + std::string(path);
}
void prefixError(Error& error, std::string_view prefix) {
    error.path = pointerPrefix(prefix, error.path);
    for (auto& detail : error.details) prefixError(detail, prefix);
}
Result<std::pair<std::string, int>> parseCommand(std::string_view command) {
    const auto at = command.find('@');
    if (at == std::string_view::npos) return std::pair{std::string(command), 0};
    std::string name(command.substr(0, at));
    auto suffix = command.substr(at + 1);
    if (suffix.empty() || suffix.front() == '0')
        return Error("command.version", "invalid command version", "/command",
                     "use @ followed by a positive integer");
    int version = 0;
    for (char ch : suffix) {
        if (ch < '0' || ch > '9' || version > 1000000)
            return Error("command.version", "invalid command version", "/command",
                         "use @ followed by a positive integer");
        version = version * 10 + (ch - '0');
    }
    return std::pair{std::move(name), version};
}
std::string availableVersions(const Registry& registry, std::string_view name) {
    std::string result;
    for (auto* info : registry.all())
        if (info->name == name) {
            if (!result.empty()) result += ", ";
            result += std::to_string(info->version);
        }
    return result;
}
Result<json::Value> resolveReference(const json::Value& value,
                                     const std::map<std::string, json::Value>& saved,
                                     const std::string& path) {
    if (value.isString()) {
        auto text = value.asString();
        if (text.size() >= 4 && text.substr(0, 2) == "${" && text.back() == '}') {
            auto expr = text.substr(2, text.size() - 3);
            auto dot = expr.find('.');
            std::string name = expr.substr(0, dot);
            auto it = saved.find(name);
            const json::Value* current = it == saved.end() ? nullptr : &it->second;
            std::size_t pos = dot;
            while (current && pos != std::string::npos) {
                std::size_t next = expr.find('.', pos + 1);
                auto key = expr.substr(pos + 1, next == std::string::npos ? next : next - pos - 1);
                if (current->isObject())
                    current = current->find(key);
                else if (current->isArray()) {
                    if (key.empty() || !std::all_of(key.begin(), key.end(),
                                                    [](char ch) { return ch >= '0' && ch <= '9'; }))
                        current = nullptr;
                    else {
                        std::size_t index = 0;
                        auto [end, error] =
                            std::from_chars(key.data(), key.data() + key.size(), index);
                        current = error == std::errc{} && end == key.data() + key.size() &&
                                          index < current->size()
                                      ? &current->at(index)
                                      : nullptr;
                    }
                } else
                    current = nullptr;
                pos = next;
            }
            if (!current) {
                std::string names;
                for (const auto& [available, unused] : saved) {
                    (void)unused;
                    if (!names.empty()) names += ", ";
                    names += available;
                }
                return Error("batch.bad_reference", "unknown step reference \"" + expr + "\"", path,
                             "available names: " + (names.empty() ? "(none)" : names));
            }
            return *current;
        }
        return value;
    }
    if (value.isArray()) {
        json::Value out = json::Value::array();
        for (std::size_t i = 0; i < value.size(); ++i) {
            auto child =
                resolveReference(value.at(i), saved, json::pointerJoin(path, std::to_string(i)));
            if (!child) return child.error();
            out.push_back(std::move(*child));
        }
        return out;
    }
    if (value.isObject()) {
        json::Value out = json::Value::object();
        for (const auto& member : value.asObject()) {
            auto child = resolveReference(member.value, saved, json::pointerJoin(path, member.key));
            if (!child) return child.error();
            out[member.key] = std::move(*child);
        }
        return out;
    }
    return value;
}
}  // namespace

Result<json::Value> CommandInfo::Prepared::operator()(Context& context) const {
    Context::InvocationScope scope(context);
    for (const auto& w : warnings) context.warn(w.code, w.message, w.path);
    return run(context);
}

Status CommandInfo::validate(const json::Value& input) const {
    auto call = prepare(input);
    if (!call) return std::move(call).error();
    return {};
}

Result<json::Value> CommandInfo::invoke(const json::Value& input, Context& context) const {
    auto call = prepare(input);
    if (!call) return std::move(call).error();
    return (*call)(context);
}

Registry::Registry() {
    auto addMeta = [&](std::string name, Kind kind, Exposure exposure, std::string summary,
                       json::Value argsSchema, json::Value resultSchema,
                       std::function<Status(const json::Value&)> validate,
                       std::function<Result<json::Value>(const json::Value&, Context&)> invoke,
                       Example example) {
        CommandInfo info(std::move(name), kind, exposure);
        info.summary = std::move(summary);
        info.description = info.summary;
        info.argsSchema = std::move(argsSchema);
        info.resultSchema = std::move(resultSchema);
        info.validateResult = [](const json::Value&) -> Status { return {}; };
        info.prepare = [validate = std::move(validate), invoke = std::move(invoke)](
                           const json::Value& input) -> Result<CommandInfo::Prepared> {
            SUPPLE_TRY(validate(input));
            return CommandInfo::Prepared{{}, [&](Context& ctx) { return invoke(input, ctx); }};
        };
        info.examples.push_back(std::move(example));
        addInfo(std::move(info));
    };
    auto string = typeSchema("string");
    auto anyObject = typeSchema("object");
    auto waitTimeout = typeSchema("number");
    waitTimeout["minimum"] = 0.0;
    waitTimeout["description"] =
        "Seconds to block (default 30). A larger value is clamped to 30 and reported as "
        "timeout_clamped_s.";
    addMeta(
        "registry.list", Kind::Query, Exposure::McpExec, "List available commands.",
        objectSchema({{"tag", string}, {"kind", string}, {"text", string}, {"group", string}}),
        anyObject,
        [](const json::Value& args) -> Status {
            SUPPLE_TRY(validateFields(args, {}, {"tag", "kind", "text", "group"}));
            for (auto key : {"tag", "kind", "text", "group"})
                if (auto* value = args.find(key); value && !value->isString())
                    return Error("schema.type", "expected string", json::pointerJoin("", key));
            return {};
        },
        [](const json::Value& args, Context& ctx) -> Result<json::Value> {
            return ctx.service<const Registry>().listResult(
                stringField(args, "tag"), stringField(args, "kind"), stringField(args, "text"),
                stringField(args, "group"));
        },
        {"List commands", json::Value::object(), json::Value::object(), "empty"});
    addMeta(
        "registry.describe", Kind::Query, Exposure::McpExec, "Describe a command.",
        objectSchema({{"command", string}}, {"command"}), anyObject,
        [](const json::Value& args) { return validateFields(args, {"command"}, {"command"}); },
        [](const json::Value& args, Context& ctx) -> Result<json::Value> {
            auto parsed = parseCommand(stringField(args, "command"));
            if (!parsed) return parsed.error();
            auto* info = ctx.service<const Registry>().find(parsed->first, parsed->second);
            if (!info) {
                auto versions = availableVersions(ctx.service<const Registry>(), parsed->first);
                if (!versions.empty())
                    return Error("command.version", "unknown command version", "/command",
                                 "available versions: " + versions);
                return ctx.service<const Registry>().unknown(parsed->first);
            }
            return commandJson(*info);
        },
        {"Describe registry.list", json::Value::object(), json::Value::object(), "empty"});
    addMeta(
        "registry.groups", Kind::Query, Exposure::McpExec,
        "List the command groups, with one line each.", objectSchema({{"group", string}}),
        anyObject,
        [](const json::Value& args) -> Status {
            SUPPLE_TRY(validateFields(args, {}, {"group"}));
            if (auto* value = args.find("group"); value && !value->isString())
                return Error("schema.type", "expected string", "/group");
            return {};
        },
        [](const json::Value& args, Context& ctx) -> Result<json::Value> {
            return ctx.service<const Registry>().groupsResult(stringField(args, "group"));
        },
        {"List one group", json::Value::object(), json::Value::object(), "empty"});
    describeGroup("registry", "The command registry: list, describe and group the commands.");
    describeGroup("batch", "Run several commands atomically (in the DAW, one undo step).");
    describeGroup("job", "Background jobs: status, wait and cancel.");
    auto stepSchema =
        objectSchema({{"command", string}, {"args", anyObject}, {"as", string}}, {"command"});
    auto stepsSchema = typeSchema("array");
    stepsSchema["items"] = std::move(stepSchema);
    stepsSchema["maxItems"] = 256;
    addMeta("batch", Kind::Edit, Exposure::McpTool, "Run commands atomically.",
            objectSchema({{"label", string}, {"steps", stepsSchema}}, {"steps"}), anyObject,
            validateBatch,
            [](const json::Value&, Context&) -> Result<json::Value> {
                return Error("command.internal", "batch must run through Dispatcher");
            },
            {"Empty batch", json::Value::object(), json::Value::object(), "empty"});
    addMeta(
        "job.status", Kind::Query, Exposure::McpExec, "Get a job's status.",
        objectSchema({{"job", string}}, {"job"}), anyObject,
        [](const json::Value& args) { return validateFields(args, {"job"}, {"job"}); },
        [](const json::Value& args, Context& ctx) {
            return ctx.service<JobManager>().status(stringField(args, "job"));
        },
        {"Get job", json::Value::object(), json::Value::object(), "job_running"});
    addMeta(
        "job.get", Kind::Query, Exposure::McpExec, "Get a job's status and progress.",
        objectSchema({{"job", string}}, {"job"}), anyObject,
        [](const json::Value& args) { return validateFields(args, {"job"}, {"job"}); },
        [](const json::Value& args, Context& ctx) {
            return ctx.service<JobManager>().status(stringField(args, "job"));
        },
        {"Get render job", json::Value::object(), json::Value::object(), "job_running"});
    addMeta(
        "job.wait", Kind::Query, Exposure::McpExec, "Wait for a job.",
        objectSchema({{"job", string}, {"timeout_s", waitTimeout}}, {"job"}), anyObject,
        [](const json::Value& args) -> Status {
            SUPPLE_TRY(validateFields(args, {"job"}, {"job", "timeout_s"}));
            if (auto* timeout = args.find("timeout_s");
                timeout && (!timeout->isNumber() || timeout->asDouble() < 0))
                return Error("schema.out_of_range",
                             "timeout_s must be a nonnegative number of seconds", "/timeout_s",
                             "a value above 30 is clamped to 30");
            return {};
        },
        [](const json::Value& args, Context& ctx) -> Result<json::Value> {
            const auto* timeout = args.find("timeout_s");
            const double requested = timeout ? timeout->asDouble() : kMaxWaitSeconds;
            const double seconds = std::min(requested, kMaxWaitSeconds);
            const auto until = std::chrono::steady_clock::now() +
                               std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                   std::chrono::duration<double>(seconds));
            auto& jobs = ctx.service<JobManager>();
            for (;;) {
                // Worker completions can need model-thread publication/import.
                // Service posted work during the wait so it can finish the job.
                ctx.service<Dispatcher>().flushJobEvents();
                auto status = jobs.wait(stringField(args, "job"), 0);
                if (!status) return status.error();
                const auto remaining =
                    std::chrono::duration<double>(until - std::chrono::steady_clock::now()).count();
                if (*status->find("status") != "running" || remaining <= 0) {
                    if (requested > kMaxWaitSeconds)
                        (*status)["timeout_clamped_s"] = kMaxWaitSeconds;
                    return status;
                }
                auto waited = jobs.wait(stringField(args, "job"), std::min(0.01, remaining));
                if (!waited) return waited.error();
            }
        },
        {"Wait for job", json::Value::object(), json::Value::object(), "job_running"});
    addMeta(
        "job.cancel", Kind::Action, Exposure::McpExec, "Cancel a job.",
        objectSchema({{"job", string}}, {"job"}), anyObject,
        [](const json::Value& args) { return validateFields(args, {"job"}, {"job"}); },
        [](const json::Value& args, Context& ctx) -> Result<json::Value> {
            auto& jobs = ctx.service<JobManager>();
            SUPPLE_TRY(jobs.cancel(stringField(args, "job")));
            return jobs.status(stringField(args, "job"));
        },
        {"Cancel job", json::Value::object(), json::Value::object(), "job_running"});
    addMeta(
        "job.list", Kind::Query, Exposure::McpExec, "List session jobs.", objectSchema({}),
        anyObject, [](const json::Value& args) { return validateFields(args, {}, {}); },
        [](const json::Value&, Context& ctx) -> Result<json::Value> {
            return ctx.service<JobManager>().list();
        },
        {"List jobs", json::Value::object(), json::Value::object(), "empty"});
    const auto builtin = [&](const char* name) -> CommandInfo& { return *commands_.at({name, 1}); };
    auto& listExample = builtin("registry.list").examples.front();
    listExample.args["text"] = "registry.list";
    listExample.result["commands"] = json::Value::array();
    json::Value listed = json::Value::object();
    const auto& self = builtin("registry.list");
    listed["name"] = self.name;
    listed["version"] = self.version;
    listed["kind"] = kindName(self.kind);
    listed["summary"] = self.summary;
    listed["exposure"] = exposureName(self.exposure);
    listExample.result["commands"].push_back(std::move(listed));
    auto& describe = builtin("registry.describe").examples.front();
    describe.args["command"] = "registry.list";
    describe.result = commandJson(builtin("registry.list"));
    auto& groupsExample = builtin("registry.groups").examples.front();
    groupsExample.args["group"] = "registry";
    groupsExample.result["groups"] = json::Value::array();
    auto oneGroup = json::Value::object(
        {{"name", "registry"}, {"count", 3}, {"summary", groups_.at("registry")}});
    groupsExample.result["groups"].push_back(std::move(oneGroup));
    auto& batchExample = builtin("batch").examples.front();
    batchExample.args["steps"] = json::Value::array();
    batchExample.result["label"] = "";
    batchExample.result["results"] = json::Value::array();
    for (auto name : {"job.status", "job.get", "job.wait", "job.cancel"}) {
        auto& ex = builtin(name).examples.front();
        ex.args["job"] = "jb_1";
        ex.result["job"] = "jb_1";
        ex.result["status"] = name == std::string_view("job.cancel") ? "cancelled" : "running";
        ex.result["progress"] = json::Value::object();
        ex.result["progress"]["fraction"] = 0.0;
        ex.result["progress"]["message"] = "";
        if (name == std::string_view("job.wait")) ex.args["timeout_s"] = 0;
    }
    // job.wait says what a large timeout_s does (the arg is clamped, not rejected).
    builtin("job.wait").description =
        "Wait for a job. Blocks for up to timeout_s seconds (default 30) until the job finishes; "
        "a larger timeout_s is accepted and clamped to 30, and the result then carries "
        "\"timeout_clamped_s\": 30. Otherwise the result is what job.status returns.";
    builtin("job.list").examples.front().result["jobs"] = json::Value::array();
}
void Registry::addInfo(CommandInfo info) {
    assert(!info.argsSchema.isNull() && !info.resultSchema.isNull());
    info.resultSchema = replySchema(std::move(info.resultSchema));
    assert(validName(info.name) && info.version > 0 && info.summary.size() <= 80);
    assert(info.exposure == Exposure::Internal || !info.examples.empty());
    auto key = std::pair{info.name, info.version};
    assert(!commands_.contains(key));
    commands_.emplace(std::move(key), std::make_shared<CommandInfo>(std::move(info)));
}
const CommandInfo* Registry::find(std::string_view name, int version) const {
    if (version) {
        auto it = commands_.find({std::string(name), version});
        return it == commands_.end() ? nullptr : it->second.get();
    }
    const CommandInfo* found = nullptr;
    auto it = commands_.lower_bound({std::string(name), 0});
    while (it != commands_.end() && it->first.first == name) {
        found = it->second.get();
        ++it;
    }
    return found;
}
std::vector<const CommandInfo*> Registry::all() const {
    std::vector<const CommandInfo*> out;
    out.reserve(commands_.size());
    for (const auto& [key, value] : commands_) {
        (void)key;
        out.push_back(value.get());
    }
    return out;
}
namespace {
json::Value groupsJson(const Registry& registry, std::string_view group) {
    auto result = json::Value::object({{"groups", json::Value::array()}});
    for (const auto& info : registry.groupInfos()) {
        if (!group.empty() && info.name != group) continue;
        auto item = json::Value::object({{"name", info.name},
                                         {"count", static_cast<long long>(info.commands)},
                                         {"summary", info.summary}});
        result["groups"].push_back(std::move(item));
    }
    return result;
}
}  // namespace
Result<json::Value> Registry::groupsResult(std::string_view group) const {
    auto result = groupsJson(*this, group);
    if (!group.empty() && result.find("groups")->asArray().empty())
        return unknownGroup(group, groupsJson(*this, {}));
    return result;
}
Result<json::Value> Registry::listResult(std::string_view tag, std::string_view kind,
                                         std::string_view text, std::string_view group) const {
    if (!kind.empty() && kind != "query" && kind != "edit" && kind != "action")
        return Error("command.invalid_args", "unknown kind \"" + std::string(kind) + "\"", "/kind",
                     "kind is one of query, edit, action (lowercase)");
    if (!group.empty() && groupsJson(*this, group).find("groups")->asArray().empty())
        return unknownGroup(group, groupsJson(*this, {}));
    if (!tag.empty()) {
        std::set<std::string> tags;
        for (auto* info : all()) tags.insert(info->tags.begin(), info->tags.end());
        if (!tags.count(std::string(tag))) {
            std::string names;
            for (const auto& known : tags) names += (names.empty() ? "" : ", ") + known;
            return Error("command.invalid_args", "unknown tag \"" + std::string(tag) + "\"", "/tag",
                         names.empty() ? "no command carries a tag; search with text instead"
                                       : "tag is one of " + names);
        }
    }
    auto result = json::Value::object({{"commands", json::Value::array()}});
    const std::string needle = ascii::lower(text);
    bool anyPublic = false;
    for (auto* info : all()) {
        if (!group.empty() && groupOf(info->name) != group) continue;
        if (!tag.empty() &&
            std::find(info->tags.begin(), info->tags.end(), tag) == info->tags.end())
            continue;
        if (!kind.empty() && kindName(info->kind) != kind) continue;
        if (!needle.empty() && ascii::lower(info->name).find(needle) == std::string::npos &&
            ascii::lower(info->summary).find(needle) == std::string::npos)
            continue;
        if (info->exposure != Exposure::Internal) anyPublic = true;
        auto item = json::Value::object({{"name", info->name},
                                         {"version", info->version},
                                         {"kind", kindName(info->kind)},
                                         {"summary", info->summary},
                                         {"exposure", exposureName(info->exposure)}});
        result["commands"].push_back(std::move(item));
    }
    // The list holds internal commands too, which the index drops: a search that found only those
    // is as empty to the agent as one that found nothing.
    if (!anyPublic) {
        // Say which filters found nothing, so the hint can fit them.
        result["filters"] = json::Value::object();
        for (const auto& [key, value] : {std::pair<const char*, std::string_view>{"group", group},
                                         {"kind", kind},
                                         {"tag", tag},
                                         {"text", text}})
            if (!value.empty()) result["filters"][key] = std::string(value);
        // A word nothing's summary has may still be said by a group's line ("sidechain" is
        // route's): name those groups, those other than the one searched, for it is the wrong
        // group that the pointer is for.
        if (!needle.empty()) {
            result["groups"] = json::Value::array();
            for (const auto& info : groupInfos())
                if (info.name != group &&
                    ascii::lower(info.summary).find(needle) != std::string::npos)
                    result["groups"].push_back(info.name);
        }
    }
    return result;
}
std::string Registry::groupOf(std::string_view commandName) {
    return std::string(commandName.substr(0, commandName.find('.')));
}
void Registry::describeGroup(std::string prefix, std::string summary) {
    assert(!prefix.empty() && prefix.find('.') == std::string::npos);
    assert(!summary.empty() && summary.size() <= kMaxGroupSummary);
    [[maybe_unused]] const bool added =
        groups_.emplace(std::move(prefix), std::move(summary)).second;
    assert(added);
}
std::vector<Registry::GroupInfo> Registry::groupInfos() const {
    std::map<std::string, std::size_t> counts;
    std::string last;
    for (const auto& [key, info] : commands_) {
        if (info->exposure == Exposure::Internal || key.first == last) continue;
        last = key.first;  // a command with several versions counts once
        ++counts[groupOf(key.first)];
    }
    std::vector<GroupInfo> out;
    for (const auto& [name, count] : counts) {
        const auto line = groups_.find(name);
        out.push_back({name, line == groups_.end() ? std::string() : line->second, count});
    }
    return out;
}
Error Registry::unknown(std::string_view name) const {
    std::vector<std::string_view> names;
    std::string last;
    for (auto* info : all())
        if (info->name != last) {
            names.push_back(info->name);
            last = info->name;
        }
    std::string hint;
    for (int i = 0; i < 3 && !names.empty(); ++i) {
        auto choice = closestMatch(name, names);
        if (choice.empty()) break;
        if (!hint.empty()) hint += ", ";
        hint += choice;
        names.erase(std::remove(names.begin(), names.end(), choice), names.end());
    }
    return Error("command.unknown", "unknown command \"" + std::string(name) + "\"", "/command",
                 hint.empty() ? "describe {} lists the command groups, describe {group} a group's "
                                "commands, describe {text} searches (over a control socket: "
                                "registry.groups, registry.list)"
                              : "did you mean " + hint + "?");
}
json::Value Registry::exportJson() const {
    auto out = json::Value::object({{"schema", "supple.command-registry/1.0"},
                                    {"product", std::string(product::kName)},
                                    {"version", std::string(product::kVersion)},
                                    {"groups", json::Value::object()}});
    for (const auto& [name, summary] : groups_) out["groups"][name] = summary;
    out["commands"] = json::Value::object();
    for (auto* info : all())
        out["commands"][info->name + "@" + std::to_string(info->version)] = commandJson(*info);
    return out;
}
std::uint64_t Host::clockMs() const {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

Dispatcher::~Dispatcher() {
    host_.stopJobs();
    host_.dispatcherAttached(nullptr);
}

Result<json::Value> Dispatcher::guarded(Admission admission,
                                        const std::function<Result<json::Value>()>& body) {
    admissions_.push_back(std::move(admission));
    struct Pop {
        std::vector<Admission>& entries;
        ~Pop() { entries.pop_back(); }
    } pop{admissions_};
    return body();
}

namespace {
diagctx::CommandOrigin breadcrumbOrigin(Origin::Type type) {
    switch (type) {
        case Origin::Type::Ui:
            return diagctx::CommandOrigin::Ui;
        case Origin::Type::Lua:
            return diagctx::CommandOrigin::Script;
        case Origin::Type::Mcp:
            return diagctx::CommandOrigin::Mcp;
        case Origin::Type::Rpc:
            return diagctx::CommandOrigin::Rpc;
        case Origin::Type::Test:
            return diagctx::CommandOrigin::Test;
        case Origin::Type::Internal:
            return diagctx::CommandOrigin::Internal;
        case Origin::Type::Agent:
            return diagctx::CommandOrigin::Agent;
    }
    return diagctx::CommandOrigin::Internal;
}
}  // namespace

Dispatcher::Dispatcher(const Registry& registry, Host& host) : registry_(registry), host_(host) {
    jobs_.setWaker([this] { host_.workQueued(); });
    host_.dispatcherAttached(this);
}

Result<json::Value> Dispatcher::execute(const Invocation& invocation) {
    auto result = dispatch(invocation);
    flushJobEvents();
    host_.commandFinished();
    return result;
}
void Dispatcher::post(std::string label, std::function<Status()> work, PostKind kind) {
    {
        std::lock_guard lock(postedMutex_);
        posted_.push_back({std::move(label), std::move(work), kind});
    }
    host_.workQueued();
}

void Dispatcher::flushJobEvents() {
    // Posted work first (it may execute commands, which flush again: the queue
    // is taken before running so nothing runs twice).
    for (;;) {
        std::vector<Posted> work;
        {
            std::lock_guard lock(postedMutex_);
            work.swap(posted_);
            if (transactionDepth_ > 0) {
                // Edits wait for the open transaction to close; they keep
                // their place ahead of anything posted later.
                auto edits = std::stable_partition(work.begin(), work.end(), [](const Posted& p) {
                    return p.kind != PostKind::Edit;
                });
                posted_.insert(posted_.begin(), std::make_move_iterator(edits),
                               std::make_move_iterator(work.end()));
                work.erase(edits, work.end());
            }
        }
        if (work.empty()) break;
        for (auto& [label, fn, kind] : work)
            if (auto done = fn(); !done) {
                auto payload =
                    json::Value::object({{"label", label}, {"error", done.error().toString()}});
                host_.emit("bus.post_failed", std::move(payload));
            }
    }
    for (auto& [topic, payload] : jobs_.drainEvents()) host_.emit(topic, std::move(payload));
}
Result<json::Value> Dispatcher::transact(std::string_view label, const Origin& origin,
                                         const std::function<Result<json::Value>()>& body) {
    if (transactionDepth_ > 0) return body();  // join the transaction already open
    auto transaction = host_.beginTransaction(origin, label);
    if (!transaction) return transaction.error();
    transactionFailure_.reset();
    ++transactionDepth_;
    auto result = body();
    --transactionDepth_;
    if (auto failure = std::exchange(transactionFailure_, {})) {
        Error error("transaction.restore_failed", "an invocation could not be restored", {},
                    "repair the reported host state before retrying the transaction");
        error.details.push_back(std::move(*failure));
        if (!result) error.details.push_back(result.error());
        result = std::move(error);
    }
    if (!result) {
        auto rollback = host_.rollbackTransaction(*transaction);
        if (!rollback) {
            auto error = rollback.error();
            error.details.push_back(result.error());
            return error;
        }
        return result;
    }
    auto committed = host_.commitTransaction(*transaction);
    if (!committed) {
        auto rollback = host_.rollbackTransaction(*transaction);
        if (!rollback) {
            auto error = rollback.error();
            error.details.push_back(committed.error());
            return error;
        }
        return committed.error();
    }
    return result;
}
Result<json::Value> Dispatcher::dispatch(const Invocation& invocation) {
    for (const auto& admit : admissions_)
        if (auto allowed = admit(invocation); !allowed) return allowed.error();
    const bool inBatch = transactionDepth_ > 0;
    if (inBatch && transactionFailure_) return *transactionFailure_;
    const auto start = std::chrono::steady_clock::now();
    auto parsed = parseCommand(invocation.command);
    auto name = parsed ? parsed->first : invocation.command;
    auto* info = parsed ? registry_.find(name, parsed->second) : nullptr;
    std::optional<json::Value> resolvedArgs;
    auto record = [&](const Result<json::Value>& result) {
        LogRecord log;
        log.seq = ++sequence_;
        log.time_ms = host_.clockMs();
        log.origin = invocation.origin;
        log.command = name;
        log.version = info ? info->version : parsed ? parsed->second : 0;
        log.args = resolvedArgs ? std::move(*resolvedArgs) : invocation.args;
        log.ok = result.ok();
        if (result) {
            log.resultDigest = json::writeCompactPrefix(*result, 200);
        } else {
            log.errorCode = result.error().code;
        }
        log.duration_us =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now() - start)
                                           .count());
        host_.log(std::move(log));
    };
    auto finish = [&](Result<json::Value> result) {
        record(result);
        return result;
    };
    if (!parsed) return finish(parsed.error());
    if (!info) {
        auto versions = availableVersions(registry_, name);
        if (!versions.empty())
            return finish(Error("command.version", "unknown version of \"" + name + "\"",
                                "/command", "available versions: " + versions));
        return finish(registry_.unknown(name));
    }
    // A registered command: it is noted for a crash report (its name and origin category, never
    // its arguments), and marked ended on every path out of here. An unknown name returned above
    // and is never noted.
    const diagctx::CommandScope breadcrumb(info->name, breadcrumbOrigin(invocation.origin.type));
    auto prepared = info->prepare(invocation.args);
    if (!prepared) {
        Error error("command.invalid_args", "invalid arguments for " + name, "/args",
                    "fix the listed argument errors");
        auto inner = std::move(prepared).error();
        if (inner.details.empty()) {
            prefixError(inner, "/args");
            error.details.push_back(std::move(inner));
        } else {
            for (auto& detail : inner.details) {
                prefixError(detail, "/args");
                error.details.push_back(std::move(detail));
            }
        }
        // Clients often show only the outer hint. Keep all the diagnostics
        // in details, but make the first correction visible immediately.
        const auto& first = error.details.front();
        if (!first.hint.empty() && first.path.size() + first.hint.size() <= 300)
            error.hint = first.path + " — " + first.hint;
        return finish(std::move(error));
    }
    if (inBatch && info->kind == Kind::Action && !host_.actionTransactional(name))
        return finish(Error("batch.not_transactional", "action cannot run inside a transaction",
                            "/command", "run it outside batch or make the host transaction-safe"));
    if (name == "batch") {
        if (inBatch)
            return finish(
                Error("batch.not_transactional", "nested batch is unsupported", "/command"));
        return finish(batch(invocation.args, invocation.origin));
    }
    Context context = host_.makeContext(invocation.origin);
    context.provide<const Registry>(registry_);
    context.provide<JobManager>(jobs_);
    context.provide<Dispatcher>(*this);
    auto invoke = [&]() -> Result<json::Value> {
        auto saved = inBatch ? host_.invocationSavepoint()
                             : Result<std::function<Status()>>(std::function<Status()>{});
        if (!saved) return saved.error();
        auto fail = [&](Error error) -> Result<json::Value> {
            if (*saved) {
                auto restored = (*saved)();
                if (!restored) {
                    if (!transactionFailure_) transactionFailure_ = restored.error();
                    error.details.push_back(restored.error());
                }
            }
            return error;
        };
        auto result = (*prepared)(context);
        resolvedArgs = context.takeResolvedArgs();
        if (!result) {
            auto error = result.error();
            if (!error.path.empty() && error.path.front() == '/' &&
                error.path.rfind("/args", 0) != 0)
                prefixError(error, "/args");
            return fail(std::move(error));
        }
        auto checked = info->validateResult(*result);
        if (!checked) {
            Error error("command.bad_result", "handler returned a value outside its result schema",
                        "/result", "fix the command handler or result schema");
            error.details.push_back(checked.error());
            return fail(std::move(error));
        }
        if (info->kind != Kind::Query)
            host_.invoked(name, info->version, resolvedArgs ? *resolvedArgs : invocation.args,
                          info->kind);
        return result;
    };
    Result<json::Value> result = Error("command.internal", "unreachable");
    if (info->kind == Kind::Edit && !inBatch) {
        result = transact(name, invocation.origin, invoke);
    } else
        result = invoke();
    if (result) appendWarnings(*result, context.warnings());
    return finish(std::move(result));
}
Result<json::Value> Dispatcher::batch(const json::Value& args, const Origin& origin) {
    const auto& steps = *args.find("steps");
    if (steps.size() > 256)
        return Error("batch.too_many_steps", "batch has more than 256 steps", "/steps",
                     "split the batch into at most 256 steps");
    // Resolve all command names and transaction constraints before any handler runs.
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps.at(i);
        auto path = json::pointerJoin("/steps", std::to_string(i));
        auto parsed = parseCommand(step.find("command")->asString());
        if (!parsed) {
            auto error = parsed.error();
            prefixError(error, path);
            return error;
        }
        auto* info = registry_.find(parsed->first, parsed->second);
        if (!info) {
            auto versions = availableVersions(registry_, parsed->first);
            auto error = versions.empty() ? registry_.unknown(parsed->first)
                                          : Error("command.version", "unknown command version",
                                                  "/command", "available versions: " + versions);
            prefixError(error, path);
            return error;
        }
        if (info->name == "batch" ||
            (info->kind == Kind::Action && !host_.actionTransactional(info->name)))
            return Error("batch.not_transactional", "step cannot run inside a transaction", path,
                         "remove this action or make it transaction-safe in the host");
    }
    auto label = stringField(args, "label");
    return transact(label, origin, [&]() -> Result<json::Value> {
        auto result = json::Value::object({{"label", label}, {"results", json::Value::array()}});
        std::map<std::string, json::Value> saved;
        for (std::size_t i = 0; i < steps.size(); ++i) {
            const auto& step = steps.at(i);
            auto path = json::pointerJoin("/steps", std::to_string(i));
            const auto* rawArgs = step.find("args");
            auto resolved =
                resolveReference(rawArgs ? *rawArgs : json::Value::object(), saved, path + "/args");
            if (!resolved) return resolved.error();
            Invocation invocation{step.find("command")->asString(), std::move(*resolved), origin};
            auto output = dispatch(invocation);
            if (!output) {
                auto detail = output.error();
                prefixError(detail, path);
                Error error("batch.step_failed", "batch step " + std::to_string(i) + " failed",
                            path, "fix this step and retry the batch");
                error.details.push_back(std::move(detail));
                return error;
            }
            if (auto* alias = step.find("as"); alias) saved[alias->asString()] = *output;
            result["results"].push_back(std::move(*output));
        }
        return result;
    });
}

schema::Schema<Ref> refSchema() {
    json::Value exported = json::Value::object();
    exported["oneOf"] = json::Value::array();
    exported["oneOf"].push_back(typeSchema("string"));
    exported["oneOf"].push_back(typeSchema("object"));
    return schema::Schema<Ref>(
        "ref",
        [](const json::Value& value, Ref& out, schema::DecodeCtx& ctx, const std::string& path) {
            if (!value.isString() && !value.isObject()) {
                ctx.error("schema.type", "reference must be an ID or selector", path,
                          "use an ID string or selector object");
                return false;
            }
            out.value = value;
            return true;
        },
        [](const Ref& ref) { return ref.value; }, exported);
}
Result<std::string> resolveRef(Context& context, std::string_view kind, const Ref& ref) {
    if (ref.value.isString()) return ref.value.asString();
    return context.service<RefResolver>().resolve(kind, ref);
}

}  // namespace supple::cmd
