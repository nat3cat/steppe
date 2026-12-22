// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/closest.h>
#include <supple/cmd/bus.h>
#include <supple/diagctx/commands.h>
#include <supple/product.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <fstream>
#include <set>

namespace supple::cmd {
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

namespace {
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

std::string stringField(const json::Value& value, std::string_view key) {
    const auto* member = value.find(key);
    return member && member->isString() ? member->asString() : std::string{};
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
bool matches(const json::Value& expected, const json::Value& actual) {
    if (expected.isString() && expected.asString() == "<any>") return true;
    if (expected.isArray() && actual.isArray() && expected.size() == actual.size()) {
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (!matches(expected.at(i), actual.at(i))) return false;
        return true;
    }
    if (expected.isObject() && actual.isObject() && expected.size() == actual.size()) {
        for (const auto& member : expected.asObject()) {
            const auto* value = actual.find(member.key);
            if (!value || !matches(member.value, *value)) return false;
        }
        return true;
    }
    return expected == actual;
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
std::vector<std::string_view> Registry::namesById() const {
    std::vector<std::string_view> names(nextId_);
    for (const auto& [key, info] : commands_) names[info->id] = info->name;
    return names;
}
void Registry::addInfo(CommandInfo info) {
    assert(!info.argsSchema.isNull() && !info.resultSchema.isNull());
    info.resultSchema = replySchema(std::move(info.resultSchema));
    assert(validName(info.name) && info.version > 0 && info.summary.size() <= 80);
    assert(info.exposure == Exposure::Internal || !info.examples.empty());
    auto key = std::pair{info.name, info.version};
    assert(!commands_.contains(key));
    info.id = nextId_++;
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
// Letters A-Z folded to a-z; every other byte, UTF-8 included, is left as it is.
std::string asciiLower(std::string_view text) {
    std::string out(text);
    for (char& ch : out)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return out;
}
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
    const std::string needle = asciiLower(text);
    bool anyPublic = false;
    for (auto* info : all()) {
        if (!group.empty() && groupOf(info->name) != group) continue;
        if (!tag.empty() &&
            std::find(info->tags.begin(), info->tags.end(), tag) == info->tags.end())
            continue;
        if (!kind.empty() && kindName(info->kind) != kind) continue;
        if (!needle.empty() && asciiLower(info->name).find(needle) == std::string::npos &&
            asciiLower(info->summary).find(needle) == std::string::npos)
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
                    asciiLower(info.summary).find(needle) != std::string::npos)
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
    // The names go out once, now that the registry is built (a process without a diagnostics
    // supervisor sends nothing); the ring then holds ids only.
    if (diagctx::claimCommands()) {
        breadcrumbs_ = true;
        const auto names = registry_.namesById();
        diagctx::announceCommandNames(names);
    }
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
    // A registered command: it enters the crash report's breadcrumbs (its id and origin
    // category, never its arguments), and leaves them on every path out of here. An unknown
    // name returned above and never enters.
    const diagctx::CommandScope breadcrumb(breadcrumbs_, info->id,
                                           breadcrumbOrigin(invocation.origin.type));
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

Status runExamples(const Registry& registry, const FixtureFactory& factory,
                   const FixtureAvailable& available) {
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal) continue;
        for (const auto& example : info->examples) {
            if (available && !available(example.fixture)) continue;
            auto host = factory(example.fixture);
            if (!host)
                return Error("command.example", "unknown example fixture", "",
                             "provide fixture \"" + example.fixture + "\"");
            Dispatcher dispatcher(registry, *host);
            host->setupFixture(dispatcher, example.fixture);
            auto output = dispatcher.execute({info->name + "@" + std::to_string(info->version),
                                              example.args,
                                              {Origin::Type::Test, "examples", {}}});
            if (!output)
                return Error("command.example",
                             "example failed: " + info->name + ": " + output.error().toString(), "",
                             "update the example or handler");
            if (!matches(example.result, *output))
                return Error("command.example", "example result differs: " + info->name, "",
                             "update the expected result or handler");
        }
    }
    return {};
}
json::Value groupIndex(const json::Value& groupsResult) {
    auto out = json::Value::object({{"columns", json::Value::array()}});
    for (auto column : {"group", "count", "summary"}) out["columns"].push_back(column);
    out["groups"] = json::Value::array();
    if (const auto* groups = groupsResult.find("groups"); groups && groups->isArray())
        for (const auto& item : groups->asArray()) {
            json::Value row = json::Value::array();
            row.push_back(stringField(item, "name"));
            const auto* count = item.find("count");
            row.push_back(count && count->isNumber() ? count->asInt() : 0LL);
            row.push_back(stringField(item, "summary"));
            out["groups"].push_back(std::move(row));
        }
    out["hint"] =
        "describe {group: <name>} lists a group's commands; describe {text: <words>} searches "
        "names and summaries; describe {command: <name>} gives one command's arguments.";
    return out;
}
json::Value rowIndex(const json::Value& listResult) {
    auto out = json::Value::object({{"columns", json::Value::array()}});
    for (auto column : {"name", "kind", "summary"}) out["columns"].push_back(column);
    out["namespaces"] = json::Value::object();
    bool truncated = false;
    std::size_t rows = 0;
    if (const auto* commands = listResult.find("commands"); commands && commands->isArray())
        for (const auto& item : commands->asArray()) {
            if (stringField(item, "exposure") == "internal") continue;
            if (rows == kIndexRowCap) {
                truncated = true;
                break;
            }
            ++rows;
            const auto name = stringField(item, "name");
            auto& group = out["namespaces"][Registry::groupOf(name)];
            if (!group.isArray()) group = json::Value::array();
            json::Value row = json::Value::array();
            row.push_back(name);
            row.push_back(stringField(item, "kind"));
            row.push_back(stringField(item, "summary"));
            group.push_back(std::move(row));
        }
    if (rows == 0) {
        std::string given, others;
        const auto* filters = listResult.find("filters");
        std::string group, text;
        if (filters && filters->isObject())
            for (const auto& member : filters->asObject()) {
                if (member.value.isString()) {
                    given +=
                        (given.empty() ? "" : ", ") + member.key + " " + member.value.asString();
                    if (member.key == "group") group = member.value.asString();
                    if (member.key == "text") text = member.value.asString();
                }
            }
        if (const auto* named = listResult.find("groups"); named && named->isArray())
            for (const auto& name : named->asArray())
                others += (others.empty() ? "" : ", ") + name.asString();
        std::string hint =
            "No command matches" + (given.empty() ? std::string() : " " + given) + ".";
        if (!text.empty())
            hint += " text searches command names and one-line summaries, in any case.";
        if (!others.empty())
            hint +=
                group.empty()
                    ? " Groups whose line mentions it: " + others + "."
                    : " Not in this group; in other groups whose line mentions it: " + others + ".";
        hint += group.empty() ? " describe {} lists the groups, describe {group: <name>} a group's "
                                "commands."
                              : " describe {group: " + group +
                                    "} alone lists the whole group; "
                                    "describe {} lists the groups.";
        out["hint"] = std::move(hint);
    }
    if (truncated) {
        out["truncated"] = true;
        out["hint"] =
            "More commands match than are shown: narrow the filter with group, kind, tag or a "
            "longer text.";
    }
    return out;
}
namespace {
// A pattern worth keeping in a compact view names its choices, like ^(audio|midi)$.
bool enumeratingPattern(const json::Value& pattern) {
    return pattern.isString() && pattern.asString().find('|') != std::string::npos;
}
// One schema as the compact view shows it; `depth` is how many more levels of object
// properties are spelled out (arrays and alternatives do not spend a level). Below that an
// object lists its field names under `fields`, or, without `shapes`, only its type.
json::Value compactSchema(const json::Value& schema, int depth, bool shapes) {
    if (!schema.isObject()) return schema;
    auto out = json::Value::object();
    for (auto key : {"title", "type", "description", "enum", "const"})
        if (const auto* value = schema.find(key)) out[key] = *value;
    if (const auto* pattern = schema.find("pattern"); pattern && enumeratingPattern(*pattern))
        out["pattern"] = *pattern;
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            auto list = json::Value::array();
            for (const auto& variant : alternatives->asArray())
                list.push_back(compactSchema(variant, depth, shapes));
            out[key] = std::move(list);
        }
    if (const auto* items = schema.find("items"))
        out["items"] = compactSchema(*items, depth, shapes);
    if (const auto* properties = schema.find("properties");
        properties && properties->isObject() && !properties->asObject().empty()) {
        if (depth > 0) {
            auto fields = json::Value::object();
            for (const auto& member : properties->asObject())
                fields[member.key] = compactSchema(member.value, depth - 1, shapes);
            out["properties"] = std::move(fields);
            if (const auto* required = schema.find("required");
                required && required->isArray() && !required->asArray().empty())
                out["required"] = *required;
        } else if (shapes) {
            auto names = json::Value::array();
            for (const auto& member : properties->asObject()) names.push_back(member.key);
            out["fields"] = std::move(names);
        }
    }
    return out;
}
// A field's type as one word or phrase: "integer", "array of object", "string (a|b)".
std::string typePhrase(const json::Value& schema) {
    if (!schema.isObject()) return "any";
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            std::string out;
            for (const auto& variant : alternatives->asArray())
                out += (out.empty() ? "" : " or ") + typePhrase(variant);
            return out.empty() ? "any" : out;
        }
    const auto* type = schema.find("type");
    if (!type || !type->isString()) return "any";
    std::string out = type->asString();
    if (out == "array") {
        if (const auto* items = schema.find("items")) out += " of " + typePhrase(*items);
    } else if (const auto* pattern = schema.find("pattern");
               pattern && enumeratingPattern(*pattern)) {
        auto choices = pattern->asString();
        if (choices.starts_with("^(") && choices.ends_with(")$"))
            choices = choices.substr(2, choices.size() - 4);
        out += " (" + choices + ")";
    }
    return out;
}
// The densest view: each object's top-level fields as [field, type, description] rows, the
// columns named once as describe's other answers do.
json::Value compactTable(const json::Value& schema) {
    if (!schema.isObject()) return schema;
    for (auto key : {"oneOf", "anyOf"})
        if (const auto* alternatives = schema.find(key); alternatives && alternatives->isArray()) {
            auto out = json::Value::object();
            if (const auto* title = schema.find("title")) out["title"] = *title;
            auto list = json::Value::array();
            for (const auto& variant : alternatives->asArray())
                list.push_back(compactTable(variant));
            out[key] = std::move(list);
            return out;
        }
    const auto* properties = schema.find("properties");
    if (!properties || !properties->isObject() || properties->asObject().empty())
        return compactSchema(schema, 0, false);
    auto out = json::Value::object();
    for (auto key : {"title", "description"})
        if (const auto* value = schema.find(key)) out[key] = *value;
    out["columns"] = json::Value::array();
    for (auto column : {"field", "type", "description"}) out["columns"].push_back(column);
    out["rows"] = json::Value::array();
    for (const auto& member : properties->asObject()) {
        auto row = json::Value::array();
        row.push_back(member.key);
        row.push_back(typePhrase(member.value));
        row.push_back(stringField(member.value, "description"));
        out["rows"].push_back(std::move(row));
    }
    if (const auto* required = schema.find("required");
        required && required->isArray() && !required->asArray().empty())
        out["required"] = *required;
    return out;
}
}  // namespace
json::Value compactDescribe(json::Value described, std::size_t budget) {
    if (json::writeCompact(described).size() < budget) return described;
    const auto* full = described.find("result");
    if (!full || !full->isObject()) return described;
    const auto fullSize = json::writeCompact(*full).size();
    const auto name = stringField(described, "name");
    const auto* version = described.find("version");
    const auto qualified =
        version && version->isNumber() ? name + "@" + std::to_string(version->asInt()) : name;
    // Spell out as many levels as fit, then the top-level fields with nested objects' field
    // names, then each object's top-level fields as rows (kept even if still over).
    constexpr int kDeepest = 6;
    const auto group = Registry::groupOf(name);
    json::Value trial;
    for (int depth = kDeepest; depth >= 0; --depth) {
        const auto shape = depth > 1 ? "result: objects spelled out " + std::to_string(depth) +
                                           " levels deep, then their field names under `fields`"
                           : depth == 1
                               ? std::string(
                                     "result: top-level fields with types and descriptions, "
                                     "nested objects as their field names under `fields`")
                               : std::string(
                                     "result: each object's top-level fields as [field, type, "
                                     "description] rows");
        trial = described;
        trial["result"] = depth > 0 ? compactSchema(*full, depth, true) : compactTable(*full);
        trial["result_view"] = "compact";
        trial["hint"] = "Compact " + shape +
                        ". Full schema (replies are validated against it): exec "
                        "registry.describe {command: " +
                        qualified + "}, the registry export or the Markdown reference for group " +
                        group + ".";
        if (json::writeCompact(trial).size() < budget) break;
    }
    if (json::writeCompact(trial["result"]).size() >= fullSize) return described;
    return trial;
}
Error unknownGroup(std::string_view group, const json::Value& groupsResult) {
    // A musician can know the word (such as "send") without knowing
    // which group owns it. Suggest a group without silently redirecting.
    const auto needle = asciiLower(group);
    std::string names, suggestion;
    int best = 0;
    if (const auto* groups = groupsResult.find("groups"); groups && groups->isArray())
        for (const auto& item : groups->asArray()) {
            if (!names.empty()) names += ", ";
            const auto name = stringField(item, "name");
            names += name;
            const auto summary = stringField(item, "summary");
            int score = 0;
            if (asciiLower(name) == needle)
                score = 3;
            else if (needle.size() >= 3) {
                const auto at = asciiLower(summary).find(needle);
                if (at != std::string::npos) score = at == 0 ? 2 : 1;
            }
            if (score > best) {
                suggestion = "Try describe {group: " + name + "}. " + summary + " ";
                best = score;
            }
        }
    return Error(
        "command.unknown_group", "unknown command group \"" + std::string(group) + "\"", "/group",
        suggestion + "A group is the part of a command name before its first '.'. Choose from " +
            names + ". describe {} lists them with one line each.");
}
json::Value mcpTool(const CommandMetadata& info, json::Value input) {
    json::Value tool = json::Value::object();
    std::string name = info.name;
    std::replace(name.begin(), name.end(), '.', '_');
    tool["name"] = name;
    tool["title"] = info.summary;
    // Some clients index only the first line or omit the title altogether.
    const auto& usage = info.mcpHint.empty() ? info.description : info.mcpHint;
    std::string text = info.summary;
    if (!usage.empty() && usage != text) text += " " + usage;
    tool["description"] = std::move(text);
    if (auto* properties = input.find("properties"); properties && properties->isObject())
        for (auto& field : input["properties"].asObject()) {
            auto* unit = field.value.find("x-unit");
            if (!unit || !unit->isString()) continue;
            auto* description = field.value.find("description");
            std::string updated = description && description->isString()
                                      ? description->asString() + " "
                                      : std::string{};
            // core-schema's own description of a unit field already says strings are taken,
            // which makes its x-unit-strings flag redundant here.
            auto* strings = field.value.find("x-unit-strings");
            const bool said = strings && strings->isBool() && strings->asBool();
            updated += "(" + unit->asString() + (said ? ")" : "; accepts quantity strings)");
            field.value["description"] = std::move(updated);
            if (said) field.value.asObject().erase("x-unit-strings");
        }
    tool["inputSchema"] = std::move(input);
    tool["annotations"] = json::Value::object();
    tool["annotations"]["readOnlyHint"] = info.kind == Kind::Query;
    tool["annotations"]["destructiveHint"] = info.kind == Kind::Action;
    tool["annotations"]["idempotentHint"] =
        info.name.ends_with(".set") || info.name.ends_with(".merge");
    return tool;
}

json::Value mcpToolList(const Registry& registry, bool allTools) {
    json::Value tools = json::Value::array();
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal ||
            (!allTools && info->exposure != Exposure::McpTool) || registry.find(info->name) != info)
            continue;
        tools.push_back(mcpTool(*info, info->argsSchema));
    }
    return tools;
}
namespace {
// The type a table row shows: the schema's own, or the types of its alternatives.
std::string typeColumn(const json::Value& schema) {
    if (auto* type = schema.find("type"); type && type->isString()) return type->asString();
    for (const char* key : {"oneOf", "anyOf"}) {
        auto* variants = schema.find(key);
        if (!variants || !variants->isArray()) continue;
        std::vector<std::string> names;
        for (std::size_t i = 0; i < variants->size(); ++i) {
            const auto& variant = variants->at(i);
            auto* type = variant.find("type");
            std::string name = type && type->isString()     ? type->asString()
                               : variant.find("properties") ? "object"
                                                            : "value";
            if (std::find(names.begin(), names.end(), name) == names.end())
                names.push_back(std::move(name));
        }
        std::string joined;
        for (const auto& name : names) joined += (joined.empty() ? "" : " or ") + name;
        if (!joined.empty()) return joined;
    }
    return "value";
}

void argumentRow(std::string& text, const std::string& key, const json::Value& schema) {
    auto* unit = schema.find("x-unit");
    auto* minimum = schema.find("minimum");
    auto* maximum = schema.find("maximum");
    if (auto* variants = schema.find("anyOf");
        variants && variants->isArray() && variants->size()) {
        minimum = variants->at(0).find("minimum");
        maximum = variants->at(0).find("maximum");
    }
    auto* fallback = schema.find("default");
    auto* description = schema.find("description");
    std::string range;
    if (minimum) range += json::writeCompact(*minimum);
    if (minimum || maximum) range += "..";
    if (maximum) range += json::writeCompact(*maximum);
    std::string about = description && description->isString() ? description->asString() : "";
    // A pattern that spells out its values exports no label (core-schema); the reader sees it here,
    // its bars escaped for the table.
    if (auto* pattern = schema.find("pattern"); about.empty() && pattern && pattern->isString()) {
        about = "Matches `";
        for (char c : pattern->asString())
            about += c == '|' ? std::string("\\|") : std::string(1, c);
        about += "`.";
    }
    if (auto* choices = schema.find("enum"); choices && choices->isArray() && choices->size()) {
        std::string list;
        for (std::size_t i = 0; i < choices->size(); ++i)
            list +=
                (i ? ", " : "") + (choices->at(i).isString() ? choices->at(i).asString()
                                                             : json::writeCompact(choices->at(i)));
        about += (about.empty() ? "" : " ") + std::string("One of: ") + list + ".";
    }
    text += "| `" + key + "` | " + typeColumn(schema) + " | " +
            (unit && unit->isString() ? unit->asString() : "") + " | " + range + " | " +
            (fallback ? json::writeCompact(*fallback) : "") + " | " + about + " |\n";
}

// The members of an object-valued argument, one level down: `target.fx`, and `ops[].op` for an
// array of objects. An argument that is one of several shapes lists the members of each.
void nestedRows(std::string& text, const std::string& key, const json::Value& schema) {
    std::vector<std::pair<std::string, const json::Value*>> objects;
    auto collect = [&](const std::string& prefix, const json::Value& s) {
        if (auto* properties = s.find("properties"); properties && properties->isObject())
            objects.emplace_back(prefix, &s);
    };
    auto walk = [&](const std::string& prefix, const json::Value& s) {
        collect(prefix, s);
        for (const char* alternatives : {"oneOf", "anyOf"})
            if (auto* variants = s.find(alternatives); variants && variants->isArray())
                for (std::size_t i = 0; i < variants->size(); ++i) collect(prefix, variants->at(i));
    };
    walk(key, schema);
    if (auto* items = schema.find("items"); items && items->isObject()) walk(key + "[]", *items);
    std::set<std::string> seen;
    for (const auto& [prefix, object] : objects)
        for (const auto& member : object->find("properties")->asObject()) {
            const std::string name = prefix + "." + member.key;
            if (!seen.insert(name).second) continue;
            argumentRow(text, name, member.value);
        }
}
}  // namespace

namespace {
constexpr const char* kReferenceNotes =
    "\nSuccessful replies may include `warnings`: command warnings followed by bus "
    "diagnostics `{code: string, message: string, path: string}`, with `reason: string`, a fixed "
    "word for the cause, where the code names its causes. Paths are retained as "
    "supplied by the decoder or "
    "handler. "
    "Batch steps carry their own warnings in `results[i].warnings`. A non-object "
    "result with bus warnings is `{result: <value>, warnings: [...]}`. "
    "Replies without bus warnings keep their original shape.\n"
    "\nIn an argument table, a member of an object argument is listed under it as "
    "`argument.member` (`argument[].member` for a list of objects).\n";

// The anchor a Markdown renderer (GitHub's rule) gives a heading: lower case, letters, digits,
// '-' and '_' kept, spaces made '-', everything else dropped. "`music.check@1`" -> musiccheck1.
std::string headingAnchor(std::string_view heading) {
    std::string anchor;
    for (char c : heading) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u))
            anchor += static_cast<char>(std::tolower(u));
        else if (c == '-' || c == '_')
            anchor += c;
        else if (c == ' ')
            anchor += '-';
    }
    return anchor;
}
std::string commandHeading(const CommandInfo* info) {
    return "`" + info->name + "@" + std::to_string(info->version) + "`";
}
// Table cells stay on one line, their bars escaped.
std::string tableCell(std::string_view text) {
    std::string cell;
    for (char c : text) {
        if (c == '|')
            cell += "\\|";
        else if (c == '\n' || c == '\r')
            cell += ' ';
        else
            cell += c;
    }
    return cell;
}
// A result field's type: typeColumn, with `type` lists joined and an array naming its items.
std::string resultType(const json::Value& schema) {
    std::string type;
    if (auto* types = schema.find("type"); types && types->isArray()) {
        for (std::size_t i = 0; i < types->size(); ++i)
            if (types->at(i).isString()) type += (i ? " or " : "") + types->at(i).asString();
    }
    if (type.empty()) type = typeColumn(schema);
    if (auto* items = schema.find("items"); type == "array" && items && items->isObject())
        type += " of " + resultType(*items);
    return type;
}
// What a result row says of a field: its description, then unit, range, pattern and choices.
std::string resultNotes(const json::Value& schema) {
    auto* description = schema.find("description");
    std::string about = description && description->isString() ? description->asString() : "";
    const auto add = [&](const std::string& more) { about += (about.empty() ? "" : " ") + more; };
    if (auto* unit = schema.find("x-unit"); unit && unit->isString())
        add("Unit: " + unit->asString() + ".");
    auto* minimum = schema.find("minimum");
    auto* maximum = schema.find("maximum");
    if (minimum && maximum)
        add("Range: " + json::writeCompact(*minimum) + ".." + json::writeCompact(*maximum) + ".");
    else if (minimum)
        add("At least " + json::writeCompact(*minimum) + ".");
    else if (maximum)
        add("At most " + json::writeCompact(*maximum) + ".");
    if (auto* pattern = schema.find("pattern"); !description && pattern && pattern->isString())
        add("Matches `" + pattern->asString() + "`.");
    if (auto* constant = schema.find("const")) add("Always " + json::writeCompact(*constant) + ".");
    if (auto* choices = schema.find("enum"); choices && choices->isArray() && choices->size()) {
        std::string list;
        for (std::size_t i = 0; i < choices->size(); ++i)
            list +=
                (i ? ", " : "") + (choices->at(i).isString() ? choices->at(i).asString()
                                                             : json::writeCompact(choices->at(i)));
        add("One of: " + list + ".");
    }
    return tableCell(about);
}
bool requiredIn(const json::Value& object, const std::string& key) {
    if (auto* required = object.find("required"); required && required->isArray())
        for (std::size_t i = 0; i < required->size(); ++i)
            if (required->at(i).isString() && required->at(i).asString() == key) return true;
    return false;
}
// The shapes a result may take: each alternative of a top-level oneOf/anyOf, else the schema.
std::vector<const json::Value*> resultShapes(const json::Value& schema) {
    std::vector<const json::Value*> shapes;
    if (!schema.find("properties"))
        for (const char* key : {"oneOf", "anyOf"})
            if (auto* variants = schema.find(key); variants && variants->isArray()) {
                for (std::size_t i = 0; i < variants->size(); ++i)
                    shapes.push_back(&variants->at(i));
                break;
            }
    if (shapes.empty()) shapes.push_back(&schema);
    return shapes;
}
// A shape's heading line: its title and type, then its own description (the job form says
// "With job true...").
std::string shapeLine(const json::Value& shape, std::size_t index, std::size_t count) {
    auto* title = shape.find("title");
    std::string line =
        count > 1 ? "Shape " + std::to_string(index + 1) + " of " + std::to_string(count) + ": "
                  : std::string();
    line += "**`" + (title && title->isString() ? title->asString() : std::string("result")) +
            "`** (" + resultType(shape) + ")";
    if (auto* description = shape.find("description"); description && description->isString())
        line += ". " + description->asString();
    return line + "\n";
}
constexpr const char* kResultTableHead =
    "| Field | Type | Required | Description |\n| --- | --- | --- | --- |\n";
void resultRow(std::string& text, const std::string& path, const json::Value& schema,
               bool required) {
    text += "| `" + path + "` | " + resultType(schema) + " | " + (required ? "yes" : "") + " | " +
            resultNotes(schema) + " |\n";
}
// Every field below `prefix`, depth first: object members as `prefix.member`, list items as
// `prefix[]`, alternatives merged (each path once, its first appearance kept).
void resultFieldRows(std::string& text, const std::string& prefix, const json::Value& schema,
                     std::set<std::string>& seen, int depth) {
    if (depth > 16) return;
    if (auto* properties = schema.find("properties"); properties && properties->isObject())
        for (const auto& member : properties->asObject()) {
            const auto path = prefix.empty() ? member.key : prefix + "." + member.key;
            if (!seen.insert(path).second) continue;
            resultRow(text, path, member.value, requiredIn(schema, member.key));
            resultFieldRows(text, path, member.value, seen, depth + 1);
        }
    for (const char* key : {"oneOf", "anyOf"})
        if (auto* variants = schema.find(key); variants && variants->isArray())
            for (std::size_t i = 0; i < variants->size(); ++i)
                resultFieldRows(text, prefix, variants->at(i), seen, depth + 1);
    if (auto* items = schema.find("items"); items && items->isObject())
        resultFieldRows(text, prefix + "[]", *items, seen, depth + 1);
    if (auto* values = schema.find("additionalProperties"); values && values->isObject())
        resultFieldRows(text, prefix + ".<key>", *values, seen, depth + 1);
}
bool largeResult(const CommandInfo* info, std::size_t budget) {
    return json::writeCanonical(info->resultSchema).size() > budget;
}
std::string resultsFile(std::string_view group) { return std::string(group) + ".results.md"; }

// A group file's Result section for a schema over the budget: each shape's top-level fields,
// then a link to every field in <group>.results.md. The exact schema stays in registry.describe,
// the registry export and `registry --markdown`.
void appendCompactResult(std::string& text, const CommandInfo* info) {
    const auto group = Registry::groupOf(info->name);
    const auto bytes = json::writeCanonical(info->resultSchema).size();
    const auto shapes = resultShapes(info->resultSchema);
    text += "\n### Result\n\nThe result schema is " + std::to_string((bytes + 512) / 1024) +
            " KB, so this lists " +
            (shapes.size() > 1 ? "each of its " + std::to_string(shapes.size()) + " shapes' "
                               : std::string("its ")) +
            "top-level fields. Every nested field: [" + commandHeading(info) + " in `" +
            resultsFile(group) + "`](" + resultsFile(group) + "#" +
            headingAnchor(commandHeading(info)) +
            "). The exact JSON Schema: `registry.describe {command: \"" + info->name + "@" +
            std::to_string(info->version) + "\"}` or `registry --markdown`.\n";
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const auto& shape = *shapes[i];
        text += "\n" + shapeLine(shape, i, shapes.size());
        auto* properties = shape.find("properties");
        if (!properties || !properties->isObject() || properties->asObject().empty()) continue;
        text += std::string("\n") + kResultTableHead;
        for (const auto& member : properties->asObject())
            resultRow(text, member.key, member.value, requiredIn(shape, member.key));
    }
}
// The reference is the agent's: internal commands (the GUI's own plumbing) are left out, as from
// the group index, `describe` and the MCP tools. They stay registered and callable, and
// `registry.list`, `registry.describe` and the registry export still show them. With a budget, a
// result schema over it is summarized (appendCompactResult); without, it is printed whole.
void appendCommandMarkdown(std::string& text, const CommandInfo* info,
                           std::optional<std::size_t> resultBudget = std::nullopt) {
    if (info->exposure == Exposure::Internal) return;
    text += "\n## " + commandHeading(info) + "\n\n";
    text += info->summary + "\n\n" + info->description + "\n\n";
    text += "Kind: `" + kindName(info->kind) + "`. Exposure: `" + exposureName(info->exposure) +
            "`.\n\n";
    text += "### Arguments\n\n| Field | Type | Unit | Range | Default | Description |\n";
    text += "| --- | --- | --- | --- | --- | --- |\n";
    if (auto* properties = info->argsSchema.find("properties");
        properties && properties->isObject())
        for (const auto& field : properties->asObject()) {
            argumentRow(text, field.key, field.value);
            nestedRows(text, field.key, field.value);
        }
    if (resultBudget && largeResult(info, *resultBudget))
        appendCompactResult(text, info);
    else
        text += "\n### Result\n\n```json\n" + json::writeCanonical(info->resultSchema) + "\n```\n";
    if (!info->errors.empty()) {
        text += "\n### Errors\n\n";
        for (const auto& error : info->errors)
            text += "- `" + error.code + "`: " + error.when + " Hint: " + error.hint + "\n";
    }
    text += "\n### Examples\n";
    for (const auto& example : info->examples)
        text += "\n**" + example.title + "** (`" + example.fixture + "`)\n\n```json\n" +
                json::writeCanonical(example.args) + "\n```\n\nResult:\n\n```json\n" +
                json::writeCanonical(example.result) + "\n```\n";
}
}  // namespace

std::string markdownReference(const Registry& registry) {
    std::string text =
        std::string("# Command reference\n\nGenerated from the command registry.\n") +
        kReferenceNotes;
    for (auto* info : registry.all()) appendCommandMarkdown(text, info);
    return text;
}
std::string markdownGroup(const Registry& registry, std::string_view group,
                          std::size_t resultBudget) {
    const auto line = registry.groups().find(std::string(group));
    std::string text = "# `" + std::string(group) + "` commands\n\n" +
                       (line == registry.groups().end() ? std::string() : line->second + "\n\n") +
                       "Generated from the command registry; `index.md` lists the groups.\n" +
                       kReferenceNotes;
    for (auto* info : registry.all())
        if (Registry::groupOf(info->name) == group) appendCommandMarkdown(text, info, resultBudget);
    return text;
}
std::string markdownGroupResults(const Registry& registry, std::string_view group,
                                 std::size_t resultBudget) {
    std::string text;
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal || Registry::groupOf(info->name) != group ||
            !largeResult(info, resultBudget))
            continue;
        text += "\n## " + commandHeading(info) + "\n\nBack to [" + commandHeading(info) + "](" +
                std::string(group) + ".md#" + headingAnchor(commandHeading(info)) + ").\n";
        const auto shapes = resultShapes(info->resultSchema);
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            const auto& shape = *shapes[i];
            text += "\n" + shapeLine(shape, i, shapes.size());
            std::string rows;
            std::set<std::string> seen;
            resultFieldRows(rows, "", shape, seen, 0);
            if (!rows.empty()) text += std::string("\n") + kResultTableHead + rows;
        }
    }
    if (text.empty()) return text;
    return "# `" + std::string(group) +
           "` result fields\n\nGenerated from the command registry. Every field of the results "
           "too large to print whole in [`" +
           std::string(group) + ".md`](" + std::string(group) +
           ".md), one table per shape: an object's members as `field.member`, a list's items as "
           "`field[]` (`field[].member`), a map's values as `field.<key>`. Required is relative "
           "to the enclosing object. The exact JSON Schema: `registry.describe {command}` or "
           "`registry --markdown`.\n" +
           text;
}
std::string markdownIndex(const Registry& registry, std::size_t resultBudget) {
    std::string text =
        "# Command groups\n\nGenerated from the command registry. Read this index, then the file "
        "of "
        "the group you need (`<group>.md`: every command of the group with its arguments, result, "
        "errors and examples). The live `describe` tool gives the same walk: groups, a group's "
        "commands, one command.\n\n| Group | Commands | What it is |\n| --- | --- | --- |\n";
    for (const auto& group : registry.groupInfos()) {
        std::string results;
        for (auto* info : registry.all())
            if (info->exposure != Exposure::Internal &&
                Registry::groupOf(info->name) == group.name && largeResult(info, resultBudget)) {
                results = " ([result fields](" + resultsFile(group.name) + "))";
                break;
            }
        text += "| [`" + group.name + "`](" + group.name + ".md)" + results + " | " +
                std::to_string(group.commands) + " | " + group.summary + " |\n";
    }
    return text;
}
Status writeMarkdownDirectory(const Registry& registry, const std::filesystem::path& directory,
                              std::size_t resultBudget) {
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec)
        return Error("io.write", "cannot create " + directory.string() + ": " + ec.message(),
                     "/directory", "choose a directory that can be created");
    const auto write = [&](const std::string& file, const std::string& text) -> Status {
        std::ofstream out(directory / file, std::ios::binary);
        out << text;
        if (!out.good())
            return Error("io.write", "cannot write " + (directory / file).string(), "/directory",
                         "check the directory is writable");
        return {};
    };
    SUPPLE_TRY(write("index.md", markdownIndex(registry, resultBudget)));
    for (const auto& group : registry.groupInfos()) {
        SUPPLE_TRY(write(group.name + ".md", markdownGroup(registry, group.name, resultBudget)));
        // A group's result fields file exists exactly when it has a large result: one left from
        // an earlier run is removed, so rerunning into the same directory gives the same tree.
        const auto results = markdownGroupResults(registry, group.name, resultBudget);
        if (!results.empty())
            SUPPLE_TRY(write(resultsFile(group.name), results));
        else if (std::filesystem::remove(directory / resultsFile(group.name), ec); ec)
            return Error("io.write",
                         "cannot remove " + (directory / resultsFile(group.name)).string() + ": " +
                             ec.message(),
                         "/directory", "check the directory is writable");
    }
    return {};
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

namespace {
// ---------------------------------------------------------------- LuaLS stubs
// The annotations the script bindings (libs/lua-bus) have: `q` and its
// namespaces, one class per command's arguments and result. Everything here is
// generated from the same JSON Schema an agent sees through `describe`, so it
// cannot drift from the bus.
std::string luaIdentifier(std::string_view name) {
    std::string out;
    for (char ch : name) out += (ch == '.' || ch == '-') ? '_' : ch;
    return out;
}
// A dotted table key becomes ["quoted"] when it is not a Lua identifier.
std::string luaFieldName(std::string_view name) {
    bool plain = !name.empty() && !(name.front() >= '0' && name.front() <= '9');
    for (char ch : name)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              ch == '_'))
            plain = false;
    return plain ? std::string(name) : "[\"" + std::string(name) + "\"]";
}
std::string oneLine(std::string_view text) {
    std::string out;
    bool space = false;
    for (char ch : text) {
        const bool blank = ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ';
        if (blank) {
            space = !out.empty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        out += ch;
    }
    return out;
}
std::string quoteLua(std::string_view text) {
    std::string out = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '\\') out += '\\';
        out += ch;
    }
    out += '"';
    return out;
}
const std::string kLuaNamespace = luaIdentifier(product::kName);

// JSON Schema → a LuaLS type expression. Nested objects collapse to `table`:
// naming every anonymous sub-object is not worth the noise.
std::string luaType(const json::Value& schema, const json::Value& root,
                    const json::Value* scope = nullptr, int depth = 0) {
    if (depth >= 32) return "any";
    if (schema.find("$defs")) scope = &schema;
    if (!schema.isObject()) return "any";
    if (const auto* ref = schema.find("$ref"); ref && ref->isString()) {
        auto target = json::resolveFragment(root, ref->asString());
        if (!target && scope) target = json::resolveFragment(*scope, ref->asString());
        return target ? luaType(*target, root, scope, depth + 1) : "any";
    }
    if (const auto* choices = schema.find("enum");
        choices && choices->isArray() && choices->size()) {
        std::string out;
        for (const auto& choice : choices->asArray()) {
            if (!out.empty()) out += "|";
            out += choice.isString() ? quoteLua(choice.asString()) : "string";
        }
        return out;
    }
    if (const auto* variants = schema.find("oneOf"); variants && variants->isArray()) {
        bool allObjects = true;
        for (const auto& alternative : variants->asArray()) {
            const auto* type = alternative.find("type");
            if (!type || !type->isString() || type->asString() != "object") allObjects = false;
        }
        return allObjects ? "table" : "string|table";
    }
    if (const auto* variants = schema.find("anyOf"); variants && variants->isArray()) {
        std::vector<std::string> types;
        for (const auto& alternative : variants->asArray()) {
            auto type = luaType(alternative, root, scope, depth + 1);
            if (type == "any") return type;
            if (std::find(types.begin(), types.end(), type) == types.end())
                types.push_back(std::move(type));
        }
        std::string out;
        for (const auto& type : types) {
            if (!out.empty()) out += "|";
            out += type;
        }
        return out.empty() ? "any" : out;
    }
    const auto* type = schema.find("type");
    if (!type) return "any";
    if (type->isArray()) {
        std::string out;
        for (const auto& alternative : type->asArray()) {
            if (!alternative.isString()) continue;
            if (!out.empty()) out += "|";
            out += alternative.asString();
        }
        return out.empty() ? "any" : out;
    }
    if (!type->isString()) return "any";
    const std::string& name = type->asString();
    if (name == "array") {
        const auto* items = schema.find("items");
        auto itemType = items ? luaType(*items, root, scope, depth + 1) : std::string("any");
        if (itemType.find('|') != std::string::npos) itemType = "(" + itemType + ")";
        return itemType + "[]";
    }
    if (name == "object") {
        if (const auto* extra = schema.find("additionalProperties"); extra && extra->isObject())
            return "table<string, " + luaType(*extra, root, scope, depth + 1) + ">";
        return "table";
    }
    if (name == "integer" || name == "number" || name == "string" || name == "boolean") return name;
    return "any";
}
bool hasProperties(const json::Value& schema) {
    const auto* properties = schema.find("properties");
    if (!properties || !properties->isObject() || properties->size() == 0) return false;
    // Common metadata alone must not narrow an otherwise open result table
    // (registry.list, for example, still has arbitrary business fields).
    const auto* additional = schema.find("additionalProperties");
    if (properties->size() == 1 && properties->find("warnings") &&
        (!additional || !additional->isBool() || additional->asBool()))
        return false;
    return true;
}
std::string fieldDoc(const json::Value& schema) {
    std::string doc;
    if (const auto* description = schema.find("description");
        description && description->isString())
        doc = oneLine(description->asString());
    if (const auto* fallback = schema.find("default"))
        doc += (doc.empty() ? "" : " ") + std::string("(default: ") +
               json::writeCompact(*fallback) + ")";
    return doc;
}
// One class per object schema: the arguments or the result of a command.
std::string luaClass(const std::string& name, const json::Value& schema) {
    std::string out = "---@class " + name + "\n";
    const auto* required = schema.find("required");
    auto isRequired = [&](const std::string& field) {
        if (!required || !required->isArray()) return false;
        for (const auto& item : required->asArray())
            if (item.isString() && item.asString() == field) return true;
        return false;
    };
    if (const auto* properties = schema.find("properties"); properties && properties->isObject())
        for (const auto& field : properties->asObject()) {
            out += "---@field " + luaFieldName(field.key) + (isRequired(field.key) ? " " : "? ") +
                   luaType(field.value, schema);
            const std::string doc = fieldDoc(field.value);
            if (!doc.empty()) out += " " + doc;
            out += "\n";
        }
    return out;
}
// The `fun(...): R` signature of one command.
std::string luaSignature(const CommandInfo& info) {
    std::string args;
    if (hasProperties(info.argsSchema)) {
        bool anyRequired = false;
        if (const auto* required = info.argsSchema.find("required");
            required && required->isArray())
            anyRequired = required->size() > 0;
        args = "args" + std::string(anyRequired ? ": " : "?: ") + kLuaNamespace + "." +
               luaIdentifier(info.name) + "_args";
    } else if (const auto* properties = info.argsSchema.find("properties");
               properties && properties->isObject() && properties->size() > 0) {
        args = "args?: table";
    }
    const std::string result = hasProperties(info.resultSchema)
                                   ? kLuaNamespace + "." + luaIdentifier(info.name) + "_result"
                                   : "table";
    return "fun(" + args + "): " + result;
}
}  // namespace

std::string luaStubs(const Registry& registry) {
    std::string text = "---@meta\n";
    text += "-- " + std::string(product::kName) + " " + std::string(product::kVersion) +
            " scripting reference, generated from the command registry.\n";
    text +=
        "-- Do not edit: `<slug>-engine registry --lua` writes it, "
        "tools/gen/update-generated.sh regenerates it.\n";
    text +=
        "-- Successful replies can include .warnings: command warnings then {code,message,path}\n"
        "-- (and reason, where the code names its causes)\n";
    text +=
        "-- bus diagnostics. Non-object results with bus warnings become "
        "{result=...,warnings=...}.\n";
    text += "-- The `q` table of a script (libs/lua-bus, ADR-0006): every command is a\n";
    text +=
        "-- function, `q.run(name, args)` reaches any of them by name, "
        "`q.batch(label, body)`\n";
    text += "-- is one transaction, and `q.on(topic, handler)` subscribes to bus events.\n\n";
    text += "---@type " + kLuaNamespace + "\nq = nil\n\n";

    // Arguments and results first, in registry order (name, then version).
    for (auto* info : registry.all()) {
        if (info->name == "batch") continue;              // q.batch is the transaction
        if (registry.find(info->name) != info) continue;  // only the newest version
        if (hasProperties(info->argsSchema))
            text += luaClass(kLuaNamespace + "." + luaIdentifier(info->name) + "_args",
                             info->argsSchema) +
                    "\n";
        if (hasProperties(info->resultSchema))
            text += luaClass(kLuaNamespace + "." + luaIdentifier(info->name) + "_result",
                             info->resultSchema) +
                    "\n";
    }

    // One class per namespace of the bindings: q.fx.param.set is a field of
    // product.fx.param. The names come from the command names, so a namespace
    // and a command of the same name would collide (none does today).
    std::map<std::string, std::vector<const CommandInfo*>> namespaces;
    std::vector<const CommandInfo*> roots;
    for (auto* info : registry.all()) {
        if (info->name == "batch") continue;
        if (registry.find(info->name) != info) continue;
        const auto dot = info->name.rfind('.');
        if (dot == std::string::npos) {
            roots.push_back(info);
            continue;
        }
        const std::string path = info->name.substr(0, dot);
        namespaces[path].push_back(info);
        // A namespace that holds only other namespaces is a class as well.
        for (auto at = path.rfind('.'); at != std::string::npos; at = path.rfind('.', at - 1))
            namespaces.try_emplace(path.substr(0, at));
    }
    // The namespaces directly below `parent` ("" for q itself) as fields.
    const auto nested = [&](const std::string& parent) {
        std::string fields;
        const std::string prefix = parent.empty() ? "" : parent + ".";
        for (const auto& [path, commands] : namespaces)
            if (path.starts_with(prefix) && path.find('.', prefix.size()) == std::string::npos &&
                path != parent)
                fields += "---@field " + luaFieldName(path.substr(prefix.size())) + " " +
                          kLuaNamespace + "." + path + " Commands named " + path + ".*\n";
        return fields;
    };
    for (const auto& [path, commands] : namespaces) {
        text += "---@class " + kLuaNamespace + "." + path + "\n";
        for (const auto* info : commands)
            text += "---@field " + luaFieldName(info->name.substr(info->name.rfind('.') + 1)) +
                    " " + luaSignature(*info) + " " + oneLine(info->summary) + "\n";
        text += nested(path) + "\n";
    }

    text += "---@class " + kLuaNamespace + "\n" + nested("");
    for (const auto* info : roots)
        text += "---@field " + luaFieldName(info->name) + " " + luaSignature(*info) + " " +
                oneLine(info->summary) + "\n";
    text +=
        "---@field run fun(name: string, args?: table): any Run any registered command by "
        "name, e.g. the ones whose names are not Lua identifiers.\n";
    text +=
        "---@field batch fun(label: string, body: fun()) Run the calls inside body as one "
        "transaction: one undo step, rolled back when one of them fails.\n";
    text +=
        "---@field on fun(topic: string, handler: fun(payload: table, topic: string), "
        "filter?: table): integer Subscribe to bus events; returns a handle for q.off.\n";
    text += "---@field off fun(handle: integer) Drop a subscription.\n";
    text += "---@field log fun(...) Print a line to the script's log (the same as print).\n";
    text += "---@field null any The JSON null: Lua tables cannot hold nil.\n";
    text += "---@field name string The name this script runs under (its origin is `lua:<name>`).\n";
    return text;
}
}  // namespace supple::cmd
