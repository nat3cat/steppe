// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <supple/base/environment.h>
#include <supple/cmd/bus.h>
#include <supple/cmd/describe.h>
#include <supple/cmd/examples.h>
#include <supple/cmd/reference.h>
#include <supple/diagctx/commands.h>
#include <supple/diagctx/inventory.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <thread>
using namespace supple;
using namespace supple::cmd;

namespace {
struct Amount {
    int value = 0;
};
struct Count {
    int count = 0;
};
struct Message {
    std::string text;
};
struct Toy {
    int count = 0;
};
struct Target {
    json::Value target;
};
struct JobStarted {
    std::string job, status;
};
struct FakeHost : Host {
    Toy toy;
    std::atomic<int> wakes{0};  // jobs and posts notify from their own threads
    void workQueued() override { ++wakes; }
    bool failRollback = false, failCapture = false, failRestore = false;
    int before = 0;
    int begins = 0, commits = 0, rollbacks = 0;
    std::vector<LogRecord> records;
    std::vector<std::pair<std::string, json::Value>> invokedCalls;  // what history would keep
    std::vector<std::string> events;
    void invoked(std::string_view command, int, const json::Value& args, Kind) override {
        invokedCalls.emplace_back(std::string(command), args);
    }
    Context makeContext(const Origin& origin) override {
        Context ctx(origin);
        ctx.provide(toy);
        return ctx;
    }
    Result<std::uint64_t> beginTransaction(const Origin&, std::string_view) override {
        before = toy.count;
        ++begins;
        return static_cast<std::uint64_t>(begins);
    }
    Status commitTransaction(std::uint64_t) override {
        ++commits;
        return {};
    }
    Status rollbackTransaction(std::uint64_t) override {
        toy.count = before;
        ++rollbacks;
        if (failRollback) return Error("test.rollback", "restore failed", "/instances/in_1");
        return okStatus();
    }
    Result<std::function<Status()>> invocationSavepoint() override {
        if (failCapture) return Error("test.capture", "snapshot refused", "/toy", "repair toy");
        return std::function<Status()>([this, saved = toy.count] {
            if (failRestore)
                return Status(Error("test.restore", "restore refused", "/toy", "repair toy"));
            toy.count = saved;
            return okStatus();
        });
    }
    void log(LogRecord record) override { records.push_back(std::move(record)); }
    void emit(std::string_view topic, json::Value) override { events.emplace_back(topic); }
    bool actionTransactional(std::string_view name) const override { return name == "toy.safe"; }
    std::uint64_t clockMs() const override { return 1234; }
};
Origin testOrigin{Origin::Type::Test, "unit", ""};
json::Value obj(std::string_view source) { return json::parse(source).value(); }
// A command's resolve step: the toy a selector such as {name: "counter"} means.
Status resolveToy(Target& args, Context&) {
    if (args.target != obj(R"({"name":"counter"})"))
        return Error("toy.ambiguous", "selector did not identify one toy", "/target",
                     "candidates: toy_1");
    args.target = "toy_1";
    return {};
}
Registry makeRegistry() {
    Registry registry;
    auto amount = schema::object<Amount>("amount")
                      .field("value", &Amount::value, schema::integerOf<int>())
                      .build();
    auto count = schema::object<Count>("count")
                     .field("count", &Count::count, schema::integerOf<int>())
                     .build();
    auto message = schema::object<Message>("message")
                       .field("text", &Message::text, schema::string().minLength(2))
                       .build();
    Command<Amount, Count> add;
    add.name = "toy.add";
    add.kind = Kind::Edit;
    add.exposure = Exposure::McpTool;
    add.summary = "Add to the toy counter.";
    add.description = "Returns the new counter value.";
    add.args = amount;
    add.result = count;
    add.examples = {{"Add three", obj("{\"value\":3}"), obj("{\"count\":3}"), "empty"}};
    add.run = [](const Amount& args, Context& ctx) -> Result<Count> {
        return Count{ctx.service<Toy>().count += args.value};
    };
    registry.add(std::move(add));
    Command<Amount, Count> set;
    set.name = "toy.set";
    set.kind = Kind::Edit;
    set.exposure = Exposure::McpTool;
    set.summary = "Set the toy counter.";
    set.args = amount;
    set.result = count;
    set.examples = {{"Set five", obj("{\"value\":5}"), obj("{\"count\":5}"), "empty"}};
    set.run = [](const Amount& args, Context& ctx) -> Result<Count> {
        return Count{ctx.service<Toy>().count = args.value};
    };
    registry.add(std::move(set));
    Command<NoArgs, Count> get;
    get.name = "toy.get";
    get.summary = "Get the toy counter.";
    get.args = schema::object<NoArgs>("no_args").build();
    get.result = count;
    get.examples = {{"Get zero", obj("{}"), obj("{\"count\":0}"), "empty"}};
    get.run = [](const NoArgs&, Context& ctx) -> Result<Count> {
        return Count{ctx.service<Toy>().count};
    };
    registry.add(std::move(get));
    Command<NoArgs, Count> fail;
    fail.name = "toy.fail";
    fail.kind = Kind::Edit;
    fail.exposure = Exposure::Internal;
    fail.summary = "Fail after changing the toy.";
    fail.args = schema::object<NoArgs>("no_args").build();
    fail.result = count;
    fail.run = [](const NoArgs&, Context& ctx) -> Result<Count> {
        ctx.service<Toy>().count = 999;
        return Error("toy.failed", "deliberate failure", "/value", "try another step");
    };
    registry.add(std::move(fail));
    Command<NoArgs, Count> unsafe;
    unsafe.name = "toy.unsafe";
    unsafe.kind = Kind::Action;
    unsafe.exposure = Exposure::Internal;
    unsafe.summary = "Run an unsafe action.";
    unsafe.args = schema::object<NoArgs>("no_args").build();
    unsafe.result = count;
    unsafe.run = [](const NoArgs&, Context&) -> Result<Count> { return Count{0}; };
    registry.add(std::move(unsafe));
    Command<NoArgs, Message> bad;
    bad.name = "toy.bad";
    bad.exposure = Exposure::Internal;
    bad.summary = "Return an invalid result.";
    bad.args = schema::object<NoArgs>("no_args").build();
    bad.result = message;
    bad.run = [](const NoArgs&, Context&) -> Result<Message> { return Message{"x"}; };
    registry.add(std::move(bad));
    Command<NoArgs, Count> safe;
    safe.name = "toy.safe";
    safe.kind = Kind::Action;
    safe.exposure = Exposure::Internal;
    safe.summary = "Run a safe action.";
    safe.args = schema::object<NoArgs>("no_args").build();
    safe.result = count;
    safe.run = [](const NoArgs&, Context& ctx) -> Result<Count> {
        return Count{ctx.service<Toy>().count};
    };
    registry.add(std::move(safe));
    Command<NoArgs, JobStarted> start;
    start.name = "toy.start";
    start.kind = Kind::Action;
    start.exposure = Exposure::Internal;
    start.summary = "Start a long toy job.";
    start.args = schema::object<NoArgs>("no_args").build();
    start.result = schema::object<JobStarted>("job_started")
                       .field("job", &JobStarted::job, schema::string())
                       .field("status", &JobStarted::status, schema::string())
                       .build();
    start.run = [](const NoArgs&, Context& ctx) -> Result<JobStarted> {
        return JobStarted{ctx.service<JobManager>().create(), "running"};
    };
    registry.add(std::move(start));
    Command<Target, Count> target;
    target.name = "toy.target.get";
    target.exposure = Exposure::Internal;
    target.summary = "Get a toy by reference.";
    target.args = schema::object<Target>("target").field("target", &Target::target).build();
    target.result = count;
    target.resolve = resolveToy;
    target.run = [](const Target& args, Context& ctx) -> Result<Count> {
        if (args.target.asString() != "toy_1") return Error("toy.unknown", "unknown toy");
        return Count{ctx.service<Toy>().count};
    };
    registry.add(std::move(target));
    return registry;
}
Result<json::Value> call(Dispatcher& dispatcher, std::string command,
                         json::Value args = json::Value::object()) {
    return dispatcher.execute({std::move(command), std::move(args), testOrigin});
}
}  // namespace

TEST_CASE("dispatch, versions, validation, results and log") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    CHECK(call(dispatcher, "toy.ad").error().code == "command.unknown");
    CHECK(call(dispatcher, "toy.ad").error().hint.find("toy.add") != std::string::npos);
    CHECK(call(dispatcher, "toy.add@3").error().code == "command.version");
    CHECK(call(dispatcher, "toy.add@x").error().code == "command.version");
    auto invalid = requireError(call(dispatcher, "toy.add", obj("{\"valeu\":2}")));
    CHECK(invalid.code == "command.invalid_args");
    CHECK(invalid.details.size() == 2);
    CHECK(invalid.hint.find(invalid.details.front().hint) != std::string::npos);
    const auto badField =
        requireError(call(dispatcher, "toy.add", obj(R"({"value":3,"valeu":2})")));
    CHECK(badField.hint.find("/args/valeu") != std::string::npos);
    CHECK(badField.hint.find("value") != std::string::npos);
    auto added = requireValue(call(dispatcher, "toy.add@1", obj("{\"value\":3}")));
    CHECK(added.find("count")->asInt() == 3);
    CHECK(host.begins == 1);
    CHECK(host.commits == 1);
    auto failed = requireError(call(dispatcher, "toy.fail"));
    CHECK(failed.code == "toy.failed");
    CHECK(failed.path == "/args/value");
    CHECK(host.toy.count == 3);
    CHECK(host.rollbacks == 1);
    CHECK(call(dispatcher, "toy.bad").error().code == "command.bad_result");
    CHECK(host.records.back().errorCode == "command.bad_result");
    CHECK(host.records.back().time_ms == 1234);
    CHECK(host.records.back().origin.client == "unit");
    CHECK(host.records.back().resultDigest.empty());
}
TEST_CASE("batch atomicity and references") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto input = obj(
        R"({"label":"two steps","steps":[{"command":"toy.add","args":{"value":4},"as":"first"},{"command":"toy.add","args":{"value":"${first.count}"}}]})");
    auto result = call(dispatcher, "batch", input);
    REQUIRE(result);
    CHECK(host.toy.count == 8);
    CHECK(host.begins == 1);
    CHECK(host.commits == 1);
    CHECK(host.records.size() == 3);
    CHECK(host.records[1].args.find("value")->asInt() == 4);
    auto failed = requireError(call(
        dispatcher, "batch",
        obj(R"({"steps":[{"command":"toy.set","args":{"value":5}},{"command":"toy.fail"}]})")));
    CHECK(failed.code == "batch.step_failed");
    CHECK(failed.path == "/steps/1");
    CHECK(failed.details.front().path.find("/steps/1") == 0);
    CHECK(host.toy.count == 8);
    CHECK(host.rollbacks == 1);
    auto ref = requireError(call(
        dispatcher, "batch",
        obj(R"({"steps":[{"command":"toy.set","args":{"value":5}},{"command":"toy.add","args":{"value":"${missing.count}"}}]})")));
    CHECK(ref.code == "batch.bad_reference");
    CHECK(host.toy.count == 8);
    auto unknown = requireError(
        call(dispatcher, "batch",
             obj(R"({"steps":[{"command":"toy.set","args":{"value":5}},{"command":"toy.ad"}]})")));
    CHECK(unknown.code == "command.unknown");
    CHECK(host.toy.count == 8);
    auto unsafe =
        requireError(call(dispatcher, "batch", obj(R"({"steps":[{"command":"toy.unsafe"}]})")));
    CHECK(unsafe.code == "batch.not_transactional");
    auto safe = call(dispatcher, "batch", obj(R"({"steps":[{"command":"toy.safe"}]})"));
    CHECK(safe);
    auto many = json::Value::object({{"steps", json::Value::array()}});
    for (int i = 0; i < 257; ++i) many["steps"].push_back(obj("{\"command\":\"toy.get\"}"));
    const auto tooMany = requireError(call(dispatcher, "batch", many));
    CHECK(tooMany.code == "command.invalid_args");
    CHECK(tooMany.details.front().code == "schema.items");
    CHECK(tooMany.hint.find("256") != std::string::npos);
    // null leaves an optional member out, as in every other command.
    const auto bare = requireValue(
        call(dispatcher, "batch",
             obj(R"({"label":null,"steps":[{"command":"toy.get","args":null,"as":null}]})")));
    CHECK(bare.find("label")->asString().empty());
    CHECK(bare.find("results")->size() == 1);
}
TEST_CASE("commands are grouped by name prefix, each group with its one line") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to and read.");
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto groups = requireValue(call(dispatcher, "registry.groups"));
    std::map<std::string, std::pair<long long, std::string>> byName;
    for (const auto& entry : groups.find("groups")->asArray())
        byName[entry.find("name")->asString()] = {entry.find("count")->asInt(),
                                                  entry.find("summary")->asString()};
    // The library's own groups and the declared one; an Internal command is not counted.
    CHECK(byName.count("registry") == 1);
    CHECK(byName.at("registry").first == 3);
    CHECK(byName.at("batch").first == 1);
    CHECK(byName.at("toy").second == "A counter that tests add to and read.");
    for (const auto& [name, line] : byName) {
        INFO(name);
        CHECK_FALSE(line.second.empty());
        CHECK(line.second.size() <= Registry::kMaxGroupSummary);
    }
    auto one = requireValue(call(dispatcher, "registry.groups", obj(R"({"group":"toy"})")));
    CHECK(one.find("groups")->size() == 1);
    CHECK_FALSE(call(dispatcher, "registry.groups", obj(R"({"group":"nope"})")));
    CHECK_FALSE(call(dispatcher, "registry.groups", obj(R"({"group":3})")));
    // registry.list narrows to one group, by the name's first segment.
    auto listed = requireValue(call(dispatcher, "registry.list", obj(R"({"group":"toy"})")));
    CHECK(listed.find("commands")->size() > 1);
    long long publicToys = 0;
    for (const auto& entry : listed.find("commands")->asArray()) {
        CHECK(Registry::groupOf(entry.find("name")->asString()) == "toy");
        if (entry.find("exposure")->asString() != "internal") ++publicToys;
    }
    CHECK(publicToys > 0);
    CHECK(byName.at("toy").first == publicToys);
    auto batch = requireValue(call(dispatcher, "registry.list", obj(R"({"group":"batch"})")));
    CHECK(batch.find("commands")->size() == 1);
    // A prefix with no declared line reads empty, so a test can say which group lacks one.
    Registry bare;
    CHECK(bare.groups().count("registry") == 1);
    CHECK(registry.exportJson().find("groups")->find("toy") != nullptr);
}
TEST_CASE("the group index and the row index shape the registry's answers") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to and read.");
    const auto groups = groupIndex(*registry.groupsResult());
    CHECK(groups.find("columns")->size() == 3);
    CHECK(groups.find("namespaces") == nullptr);
    CHECK(groups.find("hint")->asString().find("describe {group") != std::string::npos);
    for (const auto& row : groups.find("groups")->asArray()) CHECK(row.asArray().size() == 3);
    // Rows: the public commands of the group only (an Internal command is not an agent's).
    const auto rows = rowIndex(*registry.listResult("", "", "", "toy"));
    REQUIRE(rows.find("namespaces")->find("toy"));
    for (const auto& row : rows.find("namespaces")->find("toy")->asArray())
        CHECK(row.asArray().at(0).asString() != "toy.safe");
    CHECK(rows.find("truncated") == nullptr);
    // Past the cap the answer says so and says how to narrow it; the count is not given.
    auto many = json::Value::object({{"commands", json::Value::array()}});
    for (std::size_t i = 0; i < kIndexRowCap + 5; ++i) {
        auto item =
            json::Value::object({{"name", "g" + std::to_string(i % 3) + ".c" + std::to_string(i)},
                                 {"kind", "query"},
                                 {"summary", "s"},
                                 {"exposure", "mcp-exec"}});
        many["commands"].push_back(std::move(item));
    }
    const auto capped = rowIndex(many);
    std::size_t shown = 0;
    for (const auto& member : capped.find("namespaces")->asObject()) shown += member.value.size();
    CHECK(shown == kIndexRowCap);
    CHECK(capped.find("truncated")->asBool());
    CHECK(capped.find("hint")->asString().find("narrow") != std::string::npos);
    CHECK(capped.find("count") == nullptr);
    // Exactly the cap is not truncated.
    many["commands"].asArray().resize(kIndexRowCap);
    CHECK(rowIndex(many).find("truncated") == nullptr);
    const auto error = unknownGroup("zz", *registry.groupsResult());
    CHECK(error.code == "command.unknown_group");
    CHECK(error.hint.find("toy") != std::string::npos);
    const auto counter = unknownGroup("Counter", *registry.groupsResult());
    CHECK(counter.hint.starts_with("Try describe {group: toy}"));
    CHECK(counter.hint.find("registry") != std::string::npos);
}
TEST_CASE("the reference splits by group: an index, then one file per group") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to and read.");
    const auto index = markdownIndex(registry);
    CHECK(index.find("[`toy`](toy.md)") != std::string::npos);
    CHECK(index.find("A counter that tests add to and read.") != std::string::npos);
    CHECK(index.find("toy.add") == std::string::npos);  // the index lists groups, not commands
    const auto toy = markdownGroup(registry, "toy");
    CHECK(toy.find("## `toy.add@1`") != std::string::npos);
    CHECK(toy.find("A counter that tests add to and read.") != std::string::npos);
    CHECK(toy.find("## `batch@1`") == std::string::npos);
    CHECK(markdownGroup(registry, "batch").find("## `batch@1`") != std::string::npos);
    // Every command is in exactly one group's file, the whole reference being their union.
    std::size_t headings = 0;
    for (const auto& group : registry.groupInfos()) {
        const auto text = markdownGroup(registry, group.name);
        for (auto at = text.find("\n## `"); at != std::string::npos;
             at = text.find("\n## `", at + 1))
            ++headings;
    }
    std::size_t expected = 0;
    const auto whole = markdownReference(registry);
    for (auto at = whole.find("\n## `"); at != std::string::npos; at = whole.find("\n## `", at + 1))
        ++expected;
    CHECK(headings == expected);
    const auto directory = std::filesystem::temp_directory_path() / "supple-bus-md-test";
    std::filesystem::remove_all(directory);
    REQUIRE(writeMarkdownDirectory(registry, directory));
    CHECK(std::filesystem::exists(directory / "index.md"));
    for (const auto& group : registry.groupInfos())
        CHECK(std::filesystem::exists(directory / (group.name + ".md")));
    std::filesystem::remove_all(directory);
}
TEST_CASE("group files summarize a large result and link every field from <group>.results.md") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to and read.");
    // A job command's result: the finished report, with nested members, or the job's ticket.
    const auto exported = obj(R"({"title": "toy_report_reply", "oneOf": [
        {"type": "object", "title": "toy_report", "properties": {
            "peak": {"type": "integer", "description": "Highest count.", "minimum": 0},
            "stages": {"type": "array", "description": "One per stage.", "items": {
                "type": "object", "properties": {
                    "name": {"type": "string", "description": "Stage name."},
                    "level": {"type": ["number", "null"], "x-unit": "dB",
                              "description": "Peak level|or null."}},
                "required": ["name"]}},
            "by_voice": {"type": "object", "description": "Per voice.",
                         "additionalProperties": {"type": "object", "properties": {
                             "nodes": {"type": "integer", "description": "Nodes used."}}}},
            "mode": {"type": "string", "enum": ["fast", "full"]}},
         "required": ["peak", "stages"]},
        {"type": "object", "title": "toy_job",
         "description": "With job true. Follow it with job.get for the result.",
         "properties": {"job": {"type": "string", "description": "Job ID."}},
         "required": ["job"]}]})");
    Command<Count, json::Value> report;
    report.name = "toy.report";
    report.exposure = Exposure::McpTool;
    report.summary = "Report the toy's stages.";
    report.args = schema::object<Count>("count").build();
    report.result = schema::Schema<json::Value>(
        "toy_report_reply",
        [](const json::Value& v, json::Value& out, schema::DecodeCtx&, const std::string&) {
            out = v;
            return true;
        },
        [](const json::Value& v) { return v; }, exported);
    report.examples = {{"Job", obj("{}"), obj(R"({"job":"job_1"})"), "empty"}};
    report.run = [](const Count&, Context&) -> Result<json::Value> {
        return obj(R"({"job":"job_1"})");
    };
    registry.add(std::move(report));
    const auto* info = registry.find("toy.report");
    REQUIRE(info);
    // registry.describe keeps the declared schema (with the bus's own `warnings` per shape).
    const auto full = json::writeCanonical(info->resultSchema);
    CHECK(info->resultSchema.find("oneOf")->at(1).find("properties")->find("warnings"));
    const auto budget = full.size() - 1;

    // The whole reference prints the schema whole; so does a group file under a large budget.
    CHECK(markdownReference(registry).find(full) != std::string::npos);
    CHECK(markdownGroup(registry, "toy").find(full) != std::string::npos);
    CHECK(markdownGroupResults(registry, "toy").empty());
    CHECK(markdownIndex(registry).find("toy.results.md") == std::string::npos);

    // Over the budget: each shape's top-level fields, the nested ones left to the results file.
    const auto toy = markdownGroup(registry, "toy", budget);
    CHECK(toy.find(full) == std::string::npos);
    CHECK(toy.find("[`toy.report@1` in `toy.results.md`](toy.results.md#toyreport1)") !=
          std::string::npos);
    CHECK(toy.find("`registry.describe {command: \"toy.report@1\"}`") != std::string::npos);
    CHECK(toy.find("Shape 1 of 2: **`toy_report`** (object)") != std::string::npos);
    CHECK(toy.find("Shape 2 of 2: **`toy_job`** (object). With job true. Follow it with job.get "
                   "for the result.") != std::string::npos);
    CHECK(toy.find("| `peak` | integer | yes | Highest count. At least 0. |") != std::string::npos);
    CHECK(toy.find("| `stages` | array of object | yes | One per stage. |") != std::string::npos);
    CHECK(toy.find("| `mode` | string |  | One of: fast, full. |") != std::string::npos);
    CHECK(toy.find("| `job` | string | yes | Job ID. |") != std::string::npos);
    CHECK(toy.find("stages[].name") == std::string::npos);
    // Commands with small results in the same file are still printed whole.
    CHECK(toy.find("## `toy.add@1`") != std::string::npos);
    CHECK(toy.find("### Result\n\n```json\n") != std::string::npos);

    const auto fields = markdownGroupResults(registry, "toy", budget);
    CHECK(fields.starts_with("# `toy` result fields\n"));
    CHECK(fields.find("## `toy.report@1`\n\nBack to [`toy.report@1`](toy.md#toyreport1).") !=
          std::string::npos);
    CHECK(fields.find("| `stages[].name` | string | yes | Stage name. |") != std::string::npos);
    CHECK(
        fields.find("| `stages[].level` | number or null |  | Peak level\\|or null. Unit: dB. |") !=
        std::string::npos);
    CHECK(fields.find("| `by_voice.<key>.nodes` | integer |  | Nodes used. |") !=
          std::string::npos);
    CHECK(fields.find("| `job` | string | yes | Job ID. |") != std::string::npos);
    CHECK(fields.find("toy.add") == std::string::npos);
    CHECK(markdownIndex(registry, budget)
              .find("| [`toy`](toy.md) ([result fields](toy.results.md)) |") != std::string::npos);

    // The directory gets the results file only while a result is over the budget; a rerun under
    // a larger budget removes it, so the tree depends only on the registry and the budget.
    const auto directory = std::filesystem::temp_directory_path() / "supple-bus-md-results-test";
    std::filesystem::remove_all(directory);
    REQUIRE(writeMarkdownDirectory(registry, directory, budget));
    CHECK(std::filesystem::exists(directory / "toy.results.md"));
    CHECK_FALSE(std::filesystem::exists(directory / "batch.results.md"));
    REQUIRE(writeMarkdownDirectory(registry, directory));
    CHECK_FALSE(std::filesystem::exists(directory / "toy.results.md"));
    CHECK(std::filesystem::exists(directory / "toy.md"));
    std::filesystem::remove_all(directory);
}
TEST_CASE("the reference is the agent's: public commands, pattern labels and typed results") {
    struct Guard {
        std::optional<std::string> hash, side, seen;
        std::optional<double> gain;
    };
    struct Report {
        int peak = 0;
        std::optional<bool> truncated;  // present only when the reply was cut
    };
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to and read.");
    Command<Guard, Report> peek;
    peek.name = "toy.peek";
    peek.exposure = Exposure::McpTool;
    peek.summary = "Read the toy's peak.";
    peek.args =
        schema::object<Guard>("guard")
            .field("hash", &Guard::hash,
                   schema::string().pattern("^sha256:[a-f0-9]{64}$", "the hash from toy.get"))
            .field("side", &Guard::side,
                   schema::string().pattern("^(main|input)$", "main or input"))
            .field("gain", &Guard::gain, schema::number().unit(schema::Unit::dB))
            .field("seen", &Guard::seen, schema::string().recorded("what was there."))
            .build();
    peek.result = schema::object<Report>("report")
                      .field("peak", &Report::peak, schema::integerOf<int>().doc("Highest count."))
                      .field("truncated", &Report::truncated,
                             schema::boolean().doc("Present when the reply was cut."))
                      .build();
    peek.examples = {{"Peek", obj("{}"), obj("{\"peak\":0}"), "empty"}};
    peek.run = [](const Guard& args, Context& ctx) -> Result<Report> {
        Report report{ctx.service<Toy>().count, std::nullopt};
        if (args.hash) report.truncated = true;
        return report;
    };
    registry.add(std::move(peek));
    const auto toy = markdownGroup(registry, "toy");
    // Internal commands stay registered but are not in the reference, whole or by group.
    REQUIRE(registry.find("toy.safe"));
    CHECK(registry.find("toy.safe")->exposure == Exposure::Internal);
    for (const auto& text : {toy, markdownReference(registry)}) {
        CHECK(text.find("toy.safe") == std::string::npos);
        CHECK(text.find("Exposure: `internal`") == std::string::npos);
        CHECK(text.find("## `toy.peek@1`") != std::string::npos);
    }
    // A pattern's label is the argument's description.
    CHECK(toy.find("| `hash` | string |  |  |  | the hash from toy.get |") != std::string::npos);
    // A pattern that spells out its values exports no label for machine clients; the reference
    // shows the pattern, its bars escaped for the table.
    const auto* side = registry.find("toy.peek")->argsSchema.find("properties")->find("side");
    REQUIRE(side);
    CHECK_FALSE(side->find("description"));
    CHECK(toy.find("| `side` | string |  |  |  | Matches `^(main\\|input)$`. |") !=
          std::string::npos);
    // The typed result is printed whole: the conditional member is listed, described and not
    // required.
    const auto* info = registry.find("toy.peek");
    REQUIRE(info);
    const auto& properties = *info->resultSchema.find("properties");
    REQUIRE(properties.find("truncated"));
    CHECK(properties.find("truncated")->find("description")->asString() ==
          "Present when the reply was cut.");
    const auto& required = info->resultSchema.find("required")->asArray();
    CHECK(std::find(required.begin(), required.end(), json::Value("peak")) != required.end());
    CHECK(std::find(required.begin(), required.end(), json::Value("truncated")) == required.end());
    CHECK(toy.find("\"truncated\": {") != std::string::npos);
    CHECK(toy.find("Present when the reply was cut.") != std::string::npos);
    // The reply leaves an absent member out and validates either way.
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto plain = requireValue(call(dispatcher, "toy.peek"));
    CHECK(plain.find("truncated") == nullptr);
    CHECK(info->validateResult(plain));
    const auto cut = requireValue(call(
        dispatcher, "toy.peek",
        obj(R"({"hash":"sha256:0000000000000000000000000000000000000000000000000000000000000000"})")));
    CHECK(cut.find("truncated")->asBool());
    CHECK(info->validateResult(cut));
    // The MCP tool's input schema carries the same description, and names a unit field's unit
    // once: its description already says strings are taken.
    const auto tools = mcpToolList(registry);
    bool listed = false;
    for (const auto& tool : tools.asArray()) {
        if (tool.find("name")->asString() != "toy_peek") continue;
        listed = true;
        CHECK_FALSE(tool.find("inputSchema")->find("title"));  // the tool has its name
        const auto& input = *tool.find("inputSchema")->find("properties");
        CHECK(input.find("hash")->find("description")->asString() == "the hash from toy.get");
        CHECK_FALSE(input.find("side")->find("description"));
        const auto& gain = *input.find("gain");
        CHECK(gain.find("description")->asString() ==
              "Quantity strings are range-checked by the server. (dB)");
        CHECK(gain.find("x-unit")->asString() == "dB");
        CHECK_FALSE(gain.find("x-unit-strings"));
        // What only a recorded step gives is described, but not offered.
        CHECK_FALSE(input.find("seen"));
        CHECK(info->argsSchema.find("properties")->find("seen")->find("description")->asString() ==
              "Recorded in history: what was there.");
    }
    CHECK(listed);
}
TEST_CASE("registry.list text matches names and summaries in any ASCII case") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto named = [&](const char* text) {
        auto args = json::Value::object({{"text", text}});
        auto listed = requireValue(call(dispatcher, "registry.list", args));
        std::set<std::string> names;
        for (const auto& entry : listed.find("commands")->asArray())
            names.insert(entry.find("name")->asString());
        return names;
    };
    // toy.add's summary is "Add to the toy counter."
    CHECK(named("add to the").count("toy.add") == 1);
    CHECK(named("ADD TO THE").count("toy.add") == 1);
    CHECK(named("Add To The").count("toy.add") == 1);
    CHECK(named("TOY.ADD").count("toy.add") == 1);  // names too
    CHECK(named("nothing like this").empty());
    // Only ASCII is folded: a non-ASCII letter matches itself and nothing else.
    CHECK(named("\xC3\x89").empty());
}
TEST_CASE("an empty or invalid search says why and what to try") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to; sidechain-free.");
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto ask = [&](const char* json) { return call(dispatcher, "registry.list", obj(json)); };
    // A kind or tag that does not exist is an error naming the valid values.
    auto kind = requireError(ask(R"({"kind":"Query"})"));
    CHECK(kind.code == "command.invalid_args");
    CHECK(kind.path == "/args/kind");
    CHECK(kind.hint.find("query, edit, action") != std::string::npos);
    CHECK(ask(R"({"kind":"query"})"));
    auto tag = requireError(ask(R"({"tag":"nonesuch"})"));
    CHECK(tag.code == "command.invalid_args");
    CHECK(tag.path == "/args/tag");
    // An unknown group is refused the way describe refuses it.
    auto group = requireError(ask(R"({"group":"fxx"})"));
    CHECK(group.code == "command.unknown_group");
    CHECK(group.hint.find("toy") != std::string::npos);
    CHECK(group.hint.find("describe") != std::string::npos);
    auto groupsOnly = requireError(call(dispatcher, "registry.groups", obj(R"({"group":"fxx"})")));
    CHECK(groupsOnly.code == "command.unknown_group");
    // No match: the answer is empty; the groups whose line mentions the word are named.
    auto none = requireValue(ask(R"({"text":"sidechain"})"));
    CHECK(none.find("commands")->size() == 0);
    REQUIRE(none.find("groups"));
    CHECK(none.find("groups")->asArray().at(0).asString() == "toy");
    auto nothing = requireValue(ask(R"({"text":"zzzz"})"));
    CHECK(nothing.find("groups")->size() == 0);
    // The index turns an empty answer into a hint that says why and where to look.
    const auto shaped = rowIndex(none);
    CHECK(shaped.find("namespaces")->size() == 0);
    const auto hint = shaped.find("hint")->asString();
    CHECK(hint.find("No command") != std::string::npos);
    CHECK(hint.find("toy") != std::string::npos);
    CHECK(hint.find("describe {}") != std::string::npos);
    CHECK(rowIndex(nothing).find("hint")->asString().find("describe {}") != std::string::npos);
}
TEST_CASE("an empty answer inside a group points at other groups, and fits the filters given") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to; sidechain-free.");
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto ask = [&](const char* json) {
        auto listed = requireValue(call(dispatcher, "registry.list", obj(json)));
        return rowIndex(listed);
    };
    // The word is in toy's line; searched inside batch it finds nothing there, and the pointer is
    // to the other group (the wrong-group case is what the pointer is for).
    auto wrongGroup = ask(R"({"group":"batch","text":"sidechain"})");
    CHECK(wrongGroup.find("namespaces")->size() == 0);
    auto hint = wrongGroup.find("hint")->asString();
    CHECK(hint.find("in other groups") != std::string::npos);
    CHECK(hint.find("toy") != std::string::npos);
    // Inside the group whose own line says it there is nothing else to point at.
    hint = ask(R"({"group":"toy","text":"sidechain"})").find("hint")->asString();
    CHECK(hint.find("in other groups") == std::string::npos);
    // The hint fits the filters given: no text, no talk of text search.
    hint = ask(R"({"group":"registry","kind":"edit"})").find("hint")->asString();
    CHECK(hint.find("text searches") == std::string::npos);
    CHECK(hint.find("registry") != std::string::npos);
    CHECK(hint.find("edit") != std::string::npos);
    CHECK(hint.find("describe {group: registry}") != std::string::npos);
    hint = ask(R"({"text":"zzzz"})").find("hint")->asString();
    CHECK(hint.find("text searches") != std::string::npos);
    CHECK(hint.find("zzzz") != std::string::npos);
}
TEST_CASE("a search that matches only internal commands is an empty answer with its hint") {
    auto registry = makeRegistry();
    registry.describeGroup("toy", "A counter that tests add to; runs a safe action.");
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    // toy.safe is Internal ("Run a safe action."): registry.list still lists it, the index does
    // not.
    auto args = json::Value::object({{"text", "a safe action"}});
    auto listed = requireValue(call(dispatcher, "registry.list", args));
    REQUIRE(listed.find("commands")->size() == 1);
    CHECK(listed.find("commands")->asArray().at(0).find("exposure")->asString() == "internal");
    REQUIRE(listed.find("filters"));
    CHECK(listed.find("filters")->find("text")->asString() == "a safe action");
    const auto shaped = rowIndex(listed);
    CHECK(shaped.find("namespaces")->size() == 0);
    const auto hint = shaped.find("hint")->asString();
    CHECK(hint.find("No command matches text a safe action") != std::string::npos);
    CHECK(hint.find("Groups whose line mentions it: toy") != std::string::npos);
    CHECK(hint.find("text searches") != std::string::npos);
}
TEST_CASE("an unknown command or group points at the walk through the groups") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    // Nothing close in name: the hint says how to look, not "use registry.list".
    auto far = requireError(
        call(dispatcher, "registry.describe", obj(R"({"command":"qqqqqqqqqqqqqqqq"})")));
    CHECK(far.code == "command.unknown");
    CHECK(far.hint.find("describe {}") != std::string::npos);
    CHECK(far.hint.find("describe {text}") != std::string::npos);
    CHECK(far.hint.find("use registry.list") == std::string::npos);
    // A near miss still says what it probably meant.
    auto near = requireError(call(dispatcher, "registry.describe", obj(R"({"command":"toy.ad"})")));
    CHECK(near.hint.find("did you mean") != std::string::npos);
    // An unknown group says what a group is, and where the groups are listed.
    auto group = requireError(call(dispatcher, "registry.list", obj(R"({"group":"toy.add"})")));
    CHECK(group.hint.find("before its first '.'") != std::string::npos);
    CHECK(group.hint.find("describe {}") != std::string::npos);
}
TEST_CASE("meta commands, generators and examples") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto listed = requireValue(
        call(dispatcher, "registry.list", obj("{\"kind\":\"edit\",\"text\":\"toy\"}")));
    CHECK(listed.find("commands")->size() == 3);
    auto index = requireValue(call(dispatcher, "registry.list"));
    for (const auto& entry : index.find("commands")->asArray()) {
        auto* exposure = entry.find("exposure");
        REQUIRE(exposure);
        auto* info = registry.find(entry.find("name")->asString(),
                                   static_cast<int>(entry.find("version")->asInt()));
        REQUIRE(info);
        const auto expected = info->exposure == Exposure::McpTool   ? "mcp-tool"
                              : info->exposure == Exposure::McpExec ? "mcp-exec"
                                                                    : "internal";
        CHECK(exposure->asString() == expected);
    }
    auto described =
        requireValue(call(dispatcher, "registry.describe", obj("{\"command\":\"toy.add\"}")));
    CHECK(described.find("name")->asString() == "toy.add");
    auto missingVersion =
        requireError(call(dispatcher, "registry.describe", obj("{\"command\":\"toy.add@9\"}")));
    CHECK(missingVersion.code == "command.version");
    auto exported = registry.exportJson();
    CHECK(exported.find("schema")->asString() == "supple.command-registry/1.0");
    CHECK(exported.find("commands")->find("toy.add@1") != nullptr);
    auto tools = mcpToolList(registry);
    bool sawAdd = false;
    for (const auto& tool : tools.asArray())
        if (tool.find("name")->asString() == "toy_add") sawAdd = true;
    CHECK(sawAdd);
    CHECK(markdownReference(registry).find("toy.add@1") != std::string::npos);
    CHECK(runExamples(registry, [](std::string_view) { return std::make_unique<FakeHost>(); }));
}
TEST_CASE("job lifecycle, cancellation, timeout and event throttling") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto started = requireValue(call(dispatcher, "toy.start"));
    auto id = started.find("job")->asString();
    CHECK(id == "jb_1");
    CHECK(started.find("status")->asString() == "running");
    CHECK(dispatcher.jobs().progress(id, 0.25, "working"));
    CHECK(dispatcher.jobs().progress(id, 0.5, "working"));
    dispatcher.flushJobEvents();
    CHECK(host.events.size() == 1);
    auto timed =
        requireValue(call(dispatcher, "job.wait", obj("{\"job\":\"jb_1\",\"timeout_s\":0.01}")));
    CHECK(timed.find("status")->asString() == "running");
    Status workerStatus;
    std::thread worker([&] {
        dispatcher.post("test.complete", [&] {
            workerStatus = dispatcher.jobs().complete(id, obj("{\"count\":7}"));
            return workerStatus;
        });
    });
    // It returns as soon as the job is done; the bound only keeps a worker
    // thread that never runs from hanging the case, so it is not a second.
    auto done = call(dispatcher, "job.wait", obj("{\"job\":\"jb_1\",\"timeout_s\":30}"));
    worker.join();
    CHECK(workerStatus);
    REQUIRE(done);
    REQUIRE(done->find("status")->asString() == "done");
    CHECK(done->find("result")->find("count")->asInt() == 7);
    CHECK(host.events.back() == "job.done");
    // A too-long timeout is clamped, not rejected, and says so; the wait above
    // returned on time, so it carries no clamp field.
    CHECK(timed.find("timeout_clamped_s") == nullptr);
    auto clamped =
        requireValue(call(dispatcher, "job.wait", obj("{\"job\":\"jb_1\",\"timeout_s\":300}")));
    CHECK(clamped.find("status")->asString() == "done");
    CHECK(clamped.find("timeout_clamped_s")->asDouble() == kMaxWaitSeconds);
    auto negative =
        requireError(call(dispatcher, "job.wait", obj("{\"job\":\"jb_1\",\"timeout_s\":-1}")));
    // The dispatcher wraps argument validation; the cause is in the details.
    CHECK(negative.code == "command.invalid_args");
    REQUIRE(negative.details.size() == 1);
    CHECK(negative.details.front().code == "schema.out_of_range");
    CHECK_FALSE(call(dispatcher, "job.wait", obj("{\"job\":\"jb_1\",\"timeout_s\":\"soon\"}")));
    CHECK(dispatcher.jobs().wait("jb_1", 1e9)->find("timeout_clamped_s")->asDouble() == 30.0);
    CHECK_FALSE(dispatcher.jobs().wait("jb_1", -1.0));
    auto second = dispatcher.jobs().create();
    CHECK(call(dispatcher, "job.cancel", obj("{\"job\":\"jb_2\"}")));
    CHECK(dispatcher.jobs().cancelled(second));
    CHECK(dispatcher.jobs().status(second)->find("status")->asString() == "cancelled");
    CHECK(dispatcher.jobs().status(second)->find("result") == nullptr);
    CHECK(dispatcher.jobs().cancel(second, obj(R"({"status":"render.stale_target"})")));
    auto annotated = requireValue(dispatcher.jobs().status(second));
    CHECK(*annotated.find("status") == "cancelled");
    REQUIRE(annotated.find("result"));
    CHECK(*annotated.find("result")->find("status") == "render.stale_target");
    CHECK_FALSE(dispatcher.jobs().complete(second, json::Value::object()));
    bool published = false;
    CHECK_FALSE(
        dispatcher.jobs().completeWith(second, json::Value::object(), [&] { published = true; }));
    CHECK_FALSE(published);
    CHECK(call(dispatcher, "job.status", obj("{\"job\":\"missing\"}")).error().code ==
          "job.unknown");
    CHECK(call(dispatcher, "job.list"));
    auto third = dispatcher.jobs().create();
    CHECK(dispatcher.jobs().fail(third, Error("toy.failed", "oops").withLoc({3, 4})));
    CHECK(dispatcher.jobs().status(third)->find("error")->find("line")->asInt() == 3);
    CHECK(dispatcher.jobs().status(third)->find("error")->find("column")->asInt() == 4);
    CHECK(dispatcher.jobs().status(third)->find("error")->find("code")->asString() == "toy.failed");
    auto fourth = dispatcher.jobs().create();
    CHECK(dispatcher.jobs().completeWith(fourth, json::Value::object(), [&] { published = true; }));
    CHECK(published);
}

// With a command that leaves its work to a job (which the test ends) where the caller can wait,
// for at most `seconds`.
Registry laterRegistry(double seconds = kAnswerSeconds) {
    auto registry = makeRegistry();
    Command<NoArgs, Count> c("toy.long", Kind::Action, Exposure::Internal);
    c.summary = "Count for long.";
    c.args = schema::object<NoArgs>("no_args").build();
    c.result = schema::object<Count>("count").field("count", &Count::count).build();
    c.run = [seconds](const NoArgs&, Context& ctx) -> Result<Count> {
        ctx.warn("toy.slow", "counting takes long");
        if (!ctx.canAnswerLater()) return Count{1};
        return ctx.answerLater({.job = ctx.service<JobManager>().create(),
                                .seconds = seconds,
                                .finish = [](json::Value& out, Context& notes) {
                                    out["finished"] = true;
                                    out["inline_audio"] = json::Value::array();
                                    notes.warn("toy.finished", "the rest was added");
                                }});
    };
    registry.add(std::move(c));
    return registry;
}

TEST_CASE("a command that hands its work to a job is answered when that ends") {
    const auto registry = laterRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    std::vector<Result<json::Value>> answers;
    const auto ask = [&] {
        dispatcher.execute({"toy.long", json::Value::object(), testOrigin},
                           [&](Result<json::Value> r) { answers.push_back(std::move(r)); });
    };
    ask();
    dispatcher.flushJobEvents();
    CHECK(answers.empty());
    CHECK(dispatcher.nextAnswerDue());
    // The log has the command as one that worked, and what it answered then.
    CHECK(host.records.back().ok);
    CHECK(host.records.back().resultDigest == R"({"job":"jb_1","status":"running"})");
    CHECK(host.invokedCalls.size() == 1);
    // Other commands run meanwhile.
    CHECK(call(dispatcher, "toy.add", obj(R"({"value":2})")));
    CHECK(answers.empty());

    CHECK(dispatcher.jobs().complete("jb_1", obj(R"({"count":7})")));
    CHECK(answers.empty());  // it is told on the model thread
    dispatcher.flushJobEvents();
    REQUIRE(answers.size() == 1);
    CHECK(requireValue(answers.back()) ==
          obj(R"({"count":7,"finished":true,"inline_audio":[],"warnings":[
        {"code":"toy.slow","message":"counting takes long","path":""},
        {"code":"toy.finished","message":"the rest was added","path":""}]})"));
    CHECK_FALSE(dispatcher.nextAnswerDue());

    // The job's error is the command's, at the argument it names.
    ask();
    CHECK(dispatcher.jobs().fail("jb_2", Error("toy.failed", "no luck", "/value")));
    dispatcher.flushJobEvents();
    REQUIRE(answers.size() == 2);
    CHECK(requireError(answers.back()).code == "toy.failed");
    CHECK(requireError(answers.back()).path == "/args/value");

    ask();
    CHECK(call(dispatcher, "job.cancel", obj(R"({"job":"jb_3"})")));
    REQUIRE(answers.size() == 3);
    CHECK(requireError(answers.back()).code == "job.cancelled");
}

TEST_CASE("a caller that can't wait gets the whole answer at once") {
    const auto registry = laterRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    CHECK(*requireValue(call(dispatcher, "toy.long")).find("count") == 1);
    // Nor does a command inside a transaction leave its work to a job.
    std::optional<Result<json::Value>> inside;
    auto done = dispatcher.transact("edit", testOrigin, [&]() -> Result<json::Value> {
        dispatcher.execute({"toy.safe", json::Value::object(), testOrigin},
                           [&](Result<json::Value> r) { inside = std::move(r); });
        return json::Value::object();
    });
    CHECK(done);
    REQUIRE(inside);
    CHECK(*inside);
    CHECK_FALSE(dispatcher.nextAnswerDue());
}

TEST_CASE("a command that takes too long is answered with the job that goes on with it") {
    const auto registry = laterRegistry(0);
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto running =
        requireValue(dispatcher.executeWaiting({"toy.long", json::Value::object(), testOrigin}));
    CHECK(*running.find("job") == "jb_1");
    CHECK(*running.find("status") == "running");
    CHECK(running.find("finished") == nullptr);
    REQUIRE(running.find("warnings"));
    CHECK(running.find("warnings")->size() == 2);
    CHECK(*running.find("warnings")->at(1).find("code") == "job.running");
    // job.wait gives the rest, to a caller that waits elsewhere too.
    std::optional<Result<json::Value>> rest;
    dispatcher.execute({"job.wait", obj(R"({"job":"jb_1","timeout_s":300})"), testOrigin},
                       [&](Result<json::Value> r) { rest = std::move(r); });
    CHECK_FALSE(rest);
    CHECK(dispatcher.jobs().complete("jb_1", obj(R"({"count":7})")));
    dispatcher.flushJobEvents();
    REQUIRE(rest);
    CHECK(*requireValue(*rest).find("status") == "done");
    const auto whole = [](const json::Value& job) {
        CHECK(*job.find("result") == obj(R"({"count":7,"finished":true})"));
        CHECK(job.find("inline_audio"));
        CHECK(*job.find("warnings")->at(0).find("code") == "toy.finished");
    };
    whole(requireValue(*rest));
    whole(requireValue(call(dispatcher, "job.get", obj(R"({"job":"jb_1"})"))));
    whole(requireValue(call(dispatcher, "job.wait", obj(R"({"job":"jb_1"})"))));
    CHECK(requireValue(*rest).find("timeout_clamped_s")->asDouble() == kMaxWaitSeconds);
    // One that has no such job, and one whose time is over.
    CHECK(
        requireError(dispatcher.executeWaiting({"job.wait", obj(R"({"job":"jb_9"})"), testOrigin}))
            .code == "job.unknown");
    const auto id = dispatcher.jobs().create();
    auto waited = requireValue(dispatcher.executeWaiting(
        {"job.wait", json::Value::object({{"job", id}, {"timeout_s", 0}}), testOrigin}));
    CHECK(*waited.find("status") == "running");
}

TEST_CASE("posted edits wait for the open transaction to close") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    std::vector<std::string> ran;
    auto result = dispatcher.transact("batch", testOrigin, [&]() -> Result<json::Value> {
        dispatcher.post(
            "edit", [&] { return ran.push_back("edit"), Status{}; }, Dispatcher::PostKind::Edit);
        dispatcher.post("service", [&] { return ran.push_back("service"), Status{}; });
        CHECK(host.wakes == 2);
        CHECK(ran.empty());           // wake never executes posted work on its producer
        dispatcher.flushJobEvents();  // what job.wait does inside a batch
        CHECK(ran == std::vector<std::string>{"service"});
        return json::Value::object();
    });
    REQUIRE(result);
    CHECK(ran == std::vector<std::string>{"service"});
    dispatcher.flushJobEvents();
    CHECK(ran == std::vector<std::string>{"service", "edit"});
}
TEST_CASE("generated registry, tools and reference match golden files") {
    auto registry = makeRegistry();
    const auto directory = std::filesystem::path(__FILE__).parent_path() / "golden";
    const std::pair<std::string, std::string> outputs[] = {
        {"registry.json", json::writeCanonical(registry.exportJson())},
        {"mcp-tools.json", json::writeCanonical(mcpToolList(registry))},
        {"commands.md", markdownReference(registry)},
    };
    for (const auto& [name, output] : outputs) {
        const auto file = directory / name;
        if (supple::environmentFlagEnabled("SUPPLE_UPDATE_BUS_GOLDENS")) {
            std::ofstream out(file, std::ios::binary);
            out << output;
            REQUIRE(out.good());
        }
        std::ifstream in(file, std::ios::binary);
        REQUIRE(in.good());
        std::string expected((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
        CHECK(expected == output);
    }
}

TEST_CASE("a resolve step settles the arguments before the handler and the log") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto result = call(dispatcher, "toy.target.get", obj(R"({"target":{"name":"counter"}})"));
    REQUIRE(result);
    CHECK(host.records.back().args.find("target")->asString() == "toy_1");
    auto ambiguous =
        requireError(call(dispatcher, "toy.target.get", obj(R"({"target":{"name":"other"}})")));
    CHECK(ambiguous.code == "toy.ambiguous");
    CHECK(ambiguous.hint.find("toy_1") != std::string::npos);
}

TEST_CASE("a command that runs another keeps its own resolved arguments in the log and history") {
    auto registry = makeRegistry();
    // The inner command resolves its target (toy.target.get). Each wrapper runs it from its
    // handler through the registry, on the wrapper's own context, as the engine's nesting
    // commands do (audio.quantize running item.split).
    std::string inner = "counter";
    const auto wrapper = [&](const char* name, bool resolves) {
        Command<Target, Count> c;
        c.name = name;
        c.kind = Kind::Edit;
        c.exposure = Exposure::Internal;
        c.summary = "Run toy.target.get inside.";
        c.args = schema::object<Target>("target").field("target", &Target::target).build();
        c.result = schema::object<Count>("count")
                       .field("count", &Count::count, schema::integerOf<int>())
                       .build();
        if (resolves)
            c.resolve = [](Target& args, Context& ctx) -> Status {
                SUPPLE_TRY(resolveToy(args, ctx));
                args.target = "outer:toy_1";  // not what the inner command settles on
                return {};
            };
        c.run = [&inner](const Target&, Context& ctx) -> Result<Count> {
            auto args = json::Value::object();
            args["target"] = json::Value::object();
            args["target"]["name"] = inner;
            auto r = ctx.service<const Registry>().find("toy.target.get")->invoke(args, ctx);
            if (!r) return r.error();
            return Count{static_cast<int>(r->find("count")->asInt())};
        };
        registry.add(std::move(c));
    };
    wrapper("toy.wrap", false);
    wrapper("toy.wrap.resolved", true);
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto selector = obj(R"({"target":{"name":"counter"}})");

    // The caller's arguments as sent: the inner command's resolve step does not replace them.
    REQUIRE(call(dispatcher, "toy.wrap", selector));
    CHECK(host.records.back().args == selector);
    REQUIRE(host.invokedCalls.size() == 1);
    CHECK(host.invokedCalls.back().first == "toy.wrap");
    CHECK(host.invokedCalls.back().second == selector);

    // A command with its own resolve step keeps what it resolved.
    REQUIRE(call(dispatcher, "toy.wrap.resolved", selector));
    CHECK(host.records.back().args.find("target")->asString() == "outer:toy_1");
    CHECK(host.invokedCalls.back().second.find("target")->asString() == "outer:toy_1");

    // A failing inner command leaves them alone too.
    inner = "other";
    auto failed = requireError(call(dispatcher, "toy.wrap", selector));
    CHECK(failed.code == "toy.ambiguous");
    CHECK(host.records.back().args == selector);

    // And the next top-level command still logs its own resolved arguments.
    REQUIRE(call(dispatcher, "toy.target.get", selector));
    CHECK(host.records.back().args.find("target")->asString() == "toy_1");
}

TEST_CASE("transaction rollback failure preserves the initiating error") {
    Registry registry;
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    host.failRollback = true;
    auto result =
        requireError(dispatcher.transact("rollback", Origin{}, []() -> Result<json::Value> {
            return Error("test.command", "command failed");
        }));
    CHECK(result.code == "test.rollback");
    REQUIRE(result.details.size() == 1);
    CHECK(result.details[0].code == "test.command");
}

TEST_CASE("savepoint capture refuses handlers and restore failure poisons caught transactions") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher bus(registry, host);
    host.failCapture = true;
    auto result = bus.transact("capture", testOrigin, [&]() -> Result<json::Value> {
        auto rejected = requireError(bus.execute({"toy.add", obj(R"({"value":3})"), testOrigin}));
        CHECK(rejected.code == "test.capture");
        CHECK(host.toy.count == 0);
        return json::Value();  // A capture failure may be caught safely.
    });
    REQUIRE(result);
    host.failCapture = false;
    host.failRestore = true;
    result = bus.transact("restore", testOrigin, [&]() -> Result<json::Value> {
        auto rejected = requireError(bus.execute({"toy.fail", obj("{}"), testOrigin}));
        CHECK(rejected.code == "toy.failed");
        REQUIRE(rejected.details.size() == 1);
        CHECK(rejected.details.front().code == "test.restore");
        auto blocked = bus.execute({"toy.add", obj(R"({"value":3})"), testOrigin});
        REQUIRE_FALSE(blocked);
        return json::Value();  // Swallowing the call error cannot allow commit.
    });
    REQUIRE_FALSE(result);
    CHECK(result.error().code == "transaction.restore_failed");
    CHECK(host.toy.count == 0);
    CHECK(host.commits == 1);
    CHECK(host.rollbacks == 1);
    host.failRestore = false;
    REQUIRE(bus.execute({"toy.add", obj(R"({"value":1})"), testOrigin}));
    CHECK(host.toy.count == 1);  // poison is scoped to the failed transaction
}

TEST_CASE("a batch with wrong members names each of them and runs nothing") {
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto result = requireError(call(dispatcher, "batch", obj(R"({"lable":3,"label":false,"steps":[
        {"command":"toy.add","args":{"value":1},"arg":{},"as":7},
        {"commmand":"toy.add","args":false},42]})")));
    CHECK(result.code == "command.invalid_args");
    REQUIRE(result.details.size() == 8);
    bool labelHint = false, commandHint = false, argsHint = false;
    for (const auto& error : result.details) {
        CHECK_FALSE(error.hint.empty());
        CHECK(error.path.starts_with("/args/"));
        if (error.path == "/args/lable") labelHint = error.hint.find("label") != std::string::npos;
        if (error.path == "/args/steps/1/commmand")
            commandHint = error.hint.find("command") != std::string::npos;
        if (error.path == "/args/steps/0/arg")
            argsHint = error.hint.find("args") != std::string::npos;
    }
    CHECK(labelHint);
    CHECK(commandHint);
    CHECK(argsHint);
    CHECK(host.begins == 0);
    CHECK(host.toy.count == 0);
    for (const auto input : {R"({"steps":[],"extra":1})",
                             R"({"steps":[{"command":"toy.add","args":{"value":1},"extra":1}]})"}) {
        CHECK_FALSE(call(dispatcher, "batch", obj(input)));
    }
    CHECK(host.toy.count == 0);
}

TEST_CASE("transient jobs wake their owner and leave public job history alone") {
    JobManager jobs;
    int wakes = 0;
    jobs.setWaker([&] { ++wakes; });
    const auto first = jobs.create();
    REQUIRE(jobs.complete(first, json::Value(1)));
    jobs.release(first);  // retained results belong to every client
    CHECK(jobs.drainEvents().size() == 1);
    for (int i = 0; i < 120; ++i) {
        auto id = jobs.create(JobManager::Retention::Transient);
        REQUIRE(jobs.progress(id, .2, "Checking"));
        REQUIRE(jobs.complete(id, json::Value(2)));
        REQUIRE(requireValue(jobs.status(id))["result"].asInt() == 2);
        jobs.release(id);
        CHECK_FALSE(jobs.status(id));
    }
    CHECK(wakes == 121);
    CHECK(jobs.drainEvents().empty());
    CHECK(jobs.list()["jobs"].size() == 1);
    CHECK(requireValue(jobs.status(first))["result"].asInt() == 1);
    auto id = jobs.create(JobManager::Retention::Transient);
    auto token = jobs.cancellationFlag(id);
    jobs.release(id);
    CHECK(token->load());
    CHECK(jobs.cancelled(id));
}

TEST_CASE("job publication wakes outside the store lock") {
    cmd::JobManager jobs;
    const auto id = jobs.create();
    int wakes = 0;
    jobs.setWaker([&] {
        ++wakes;
        // A waker may inspect the store: publication must release its lock.
        REQUIRE(jobs.status(id));
    });
    REQUIRE(jobs.progress(id, 0.1, "working"));
    CHECK(wakes == 1);
    auto events = jobs.drainEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].first == "job.progress");
    REQUIRE(jobs.complete(id, json::Value::object()));
    CHECK(wakes == 2);
    events = jobs.drainEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].first == "job.done");
}

TEST_CASE("context and decoder warnings reach successful replies without weakening validation") {
    auto registry = makeRegistry();
    auto amount = schema::object<Amount>("warn_args")
                      .field("value", &Amount::value, schema::integerOf<int>())
                      .build();
    auto exported = amount.jsonSchema();
    int decodes = 0;
    schema::Schema<Amount> decoding(
        "warn_args",
        [amount, &decodes](const json::Value& v, Amount& out, schema::DecodeCtx& ctx,
                           const std::string& path) {
            ++decodes;
            if (!amount.decodeInto(v, out, ctx, path)) return false;
            if (ctx.warnings)
                ctx.warnings->push_back({"args.coerced", "argument was normalized", "/value"});
            return true;
        },
        [amount](const Amount& out) { return amount.encode(out); }, exported);
    Command<Amount, Count> command;
    command.name = "toy.warn";
    command.kind = Kind::Edit;
    command.exposure = Exposure::Internal;
    command.summary = "Return a successful edit with diagnostics.";
    command.args = decoding;
    command.result = schema::object<Count>("closed_count")
                         .field("count", &Count::count, schema::integerOf<int>())
                         .build();
    command.run = [](const Amount& a, Context& ctx) -> Result<Count> {
        ctx.warn("toy.adjusted", "count adjusted");
        return Count{ctx.service<Toy>().count += a.value};
    };
    registry.add(std::move(command));
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto result = dispatcher.execute({"toy.warn", obj(R"({"value":3})"), testOrigin});
    CHECK(decodes == 1);
    REQUIRE(result);
    CHECK((*result)["count"] == 3);
    REQUIRE((*result)["warnings"].size() == 2);
    CHECK((*result)["warnings"].at(0).find("code")->asString() == "args.coerced");
    CHECK((*result)["warnings"].at(0).find("path")->asString() == "/value");
    CHECK((*result)["warnings"].at(1).find("code")->asString() == "toy.adjusted");
    CHECK(host.commits == 1);
    const auto& replySchema = registry.find("toy.warn")->resultSchema;
    CHECK(*replySchema.find("additionalProperties") == false);
    CHECK(*replySchema.find("properties")->find("warnings") ==
          obj(R"({"type":"array","items":{"type":"object"}})"));
    // The handler was validated against its closed schema before diagnostics
    // were appended. A later call has its own fresh context.
    auto quiet = requireValue(dispatcher.execute({"toy.add", obj(R"({"value":1})"), testOrigin}));
    CHECK(quiet.find("warnings") == nullptr);
    auto batch = requireValue(dispatcher.execute(
        {"batch",
         obj(R"({"steps":[{"command":"toy.warn","args":{"value":2}},{"command":"toy.add","args":{"value":1}}]})"),
         testOrigin}));
    CHECK(batch.find("warnings") == nullptr);
    CHECK(batch["results"].at(0).find("warnings")->size() == 2);
    CHECK(batch["results"].at(1).find("warnings") == nullptr);
}

TEST_CASE("context warnings merge command diagnostics and preserve non-object results") {
    auto registry = makeRegistry();
    Command<NoArgs, json::Value> command;
    command.name = "toy.diagnostics";
    command.exposure = Exposure::Internal;
    command.summary = "Return command-owned warnings.";
    command.args = schema::object<NoArgs>("no_args").build();
    command.result = schema::any();
    command.run = [](const NoArgs&, Context& ctx) -> Result<json::Value> {
        ctx.warn("already", "already reported", "/file/thing");
        ctx.warn("additional", "second diagnostic", "4:2");
        return obj(
            R"({"ok":true,"warnings":["legacy",{"path":"/file/thing","code":"already","message":"already reported","severity":"warning"}]})");
    };
    registry.add(std::move(command));
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto result = dispatcher.execute({"toy.diagnostics", obj("{}"), testOrigin});
    REQUIRE(result);
    REQUIRE((*result)["warnings"].size() == 3);
    CHECK((*result)["warnings"].at(0) == "legacy");
    CHECK((*result)["warnings"].at(1).find("severity")->asString() == "warning");
    CHECK((*result)["warnings"].at(2).find("path")->asString() == "4:2");
    Command<NoArgs, int> scalar;
    scalar.name = "toy.scalar";
    scalar.exposure = Exposure::Internal;
    scalar.summary = "Return a scalar with a warning.";
    scalar.args = schema::object<NoArgs>("no_args").build();
    scalar.result = schema::integerOf<int>();
    scalar.run = [](const NoArgs&, Context& ctx) -> Result<int> {
        ctx.warn("scalar.warning", "scalar result");
        return 7;
    };
    registry.add(std::move(scalar));
    result = dispatcher.execute({"toy.scalar", obj("{}"), testOrigin});
    REQUIRE(result);
    CHECK((*result)["result"] == 7);
    REQUIRE((*result)["warnings"].size() == 1);
    CHECK((*result)["warnings"].at(0).find("path")->asString().empty());
    CHECK(registry.find("toy.scalar")
              ->resultSchema.find("oneOf")
              ->at(1)
              .find("properties")
              ->find("warnings") != nullptr);
}

TEST_CASE("warning result schemas extend typed command warning arrays") {
    struct ResultWithWarnings {
        std::vector<std::string> warnings;
    };
    Registry registry;
    Command<NoArgs, ResultWithWarnings> command;
    command.name = "toy.legacy";
    command.exposure = Exposure::Internal;
    command.summary = "Keep typed command warnings.";
    command.args = schema::object<NoArgs>("no_args").build();
    command.result = schema::object<ResultWithWarnings>("legacy_result")
                         .field("warnings", &ResultWithWarnings::warnings,
                                schema::arrayOf(schema::string()).maxItems(1))
                         .build();
    command.run = [](const NoArgs&, Context& ctx) -> Result<ResultWithWarnings> {
        ctx.warn("extra", "extra diagnostic");
        return ResultWithWarnings{{"legacy warning"}};
    };
    registry.add(std::move(command));
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    auto result = dispatcher.execute({"toy.legacy", obj("{}"), testOrigin});
    REQUIRE(result);
    REQUIRE((*result)["warnings"].size() == 2);
    CHECK((*result)["warnings"].at(0) == "legacy warning");
    const auto* warnings =
        registry.find("toy.legacy")->resultSchema.find("properties")->find("warnings");
    REQUIRE(warnings);
    CHECK(warnings->find("maxItems") == nullptr);
    REQUIRE(warnings->find("items")->find("anyOf"));
    CHECK(warnings->find("items")->find("anyOf")->size() == 2);
    CHECK(warnings->find("items")->find("anyOf")->at(1) == obj(R"({"type":"object"})"));
    CHECK(luaStubs(registry).find("(string|table)[]") != std::string::npos);

    struct ObjectWarnings {
        std::vector<Count> warnings;
    };
    Command<NoArgs, ObjectWarnings> objects;
    objects.name = "toy.objects";
    objects.exposure = Exposure::Internal;
    objects.summary = "Keep richer command warnings.";
    objects.args = schema::object<NoArgs>("no_args").build();
    objects.result =
        schema::object<ObjectWarnings>("object_warnings")
            .field("warnings", &ObjectWarnings::warnings,
                   schema::arrayOf(schema::object<Count>("count_warning")
                                       .field("count", &Count::count, schema::integerOf<int>())
                                       .build()))
            .build();
    objects.run = [](const NoArgs&, Context& ctx) -> Result<ObjectWarnings> {
        ctx.warn("extra", "extra diagnostic");
        return ObjectWarnings{{Count{3}}};
    };
    registry.add(std::move(objects));
    result = dispatcher.execute({"toy.objects", obj("{}"), testOrigin});
    REQUIRE(result);
    CHECK((*result)["warnings"].size() == 2);
    CHECK((*result)["warnings"].at(0).find("count")->asInt() == 3);
    CHECK(*registry.find("toy.objects")->resultSchema.find("properties")->find("warnings") ==
          obj(R"({"type":"array","items":{"type":"object"}})"));
}

namespace {
namespace dc = supple::diagctx;
struct Breadcrumbs {
    dc::CommandRecord crumbs[dc::kMaxCommandEntries];
    std::uint32_t count = dc::readCommands(crumbs);
    std::string name(std::uint32_t i) const { return {crumbs[i].name, crumbs[i].length}; }
};
}  // namespace

TEST_CASE("registered commands leave breadcrumbs: a name, an origin category, a state") {
    dc::detail::resetCommandsForTests();
    auto registry = makeRegistry();
    FakeHost host;
    Dispatcher dispatcher(registry, host);
    const auto crumbs = [] { return Breadcrumbs(); };

    SUBCASE("a command, its origin and its end") {
        REQUIRE(call(dispatcher, "toy.add", obj("{\"value\":2}")));
        const auto read = crumbs();
        REQUIRE(read.count == 1);
        CHECK(read.name(0) == "toy.add");
        CHECK(read.crumbs[0].origin == dc::CommandOrigin::Test);
        CHECK(read.crumbs[0].state == dc::CommandState::Ended);
    }
    SUBCASE("an unknown name or version never enters; a known one with bad arguments does") {
        CHECK_FALSE(call(dispatcher, "toy.ad"));
        CHECK_FALSE(call(dispatcher, "toy.add@3"));
        CHECK_FALSE(call(dispatcher, "not a command at all"));
        CHECK(crumbs().count == 0);
        CHECK_FALSE(call(dispatcher, "toy.add", obj("{\"valeu\":2}")));
        const auto read = crumbs();
        REQUIRE(read.count == 1);
        CHECK(read.name(0) == "toy.add");
        CHECK(read.crumbs[0].state == dc::CommandState::Ended);  // a failure is an end too
    }
    SUBCASE("the steps of a batch are entries of their own, in order, inside the batch's") {
        auto input = obj(
            R"({"label":"two","steps":[{"command":"toy.add","args":{"value":1}},{"command":"toy.get","args":{}}]})");
        REQUIRE(call(dispatcher, "batch", input));
        const auto read = crumbs();
        REQUIRE(read.count == 3);
        CHECK(read.name(0) == "batch");
        CHECK(read.name(1) == "toy.add");
        CHECK(read.name(2) == "toy.get");
        for (std::uint32_t i = 0; i < read.count; ++i)
            CHECK(read.crumbs[i].state == dc::CommandState::Ended);
    }
    SUBCASE("a command that is running reads as begun") {
        // A command can look at the ring from inside: its own entry is open.
        Command<NoArgs, Count> peek;
        peek.name = "toy.peek";
        peek.exposure = Exposure::Internal;
        peek.summary = "Read the breadcrumbs from inside a command.";
        peek.args = schema::object<NoArgs>("no_args").build();
        peek.result = schema::object<Count>("count")
                          .field("count", &Count::count, schema::integerOf<int>())
                          .build();
        static Breadcrumbs inside;
        peek.run = [](const NoArgs&, Context&) -> Result<Count> {
            inside = Breadcrumbs();
            return Count{0};
        };
        Registry local;
        local.add(std::move(peek));
        FakeHost localHost;
        dc::detail::resetCommandsForTests();
        Dispatcher mine(local, localHost);
        REQUIRE(mine.execute({"toy.peek", json::Value::object(), testOrigin}));
        REQUIRE(inside.count == 1);
        CHECK(inside.crumbs[0].state == dc::CommandState::Begun);
        CHECK(Breadcrumbs().crumbs[0].state == dc::CommandState::Ended);
    }
    SUBCASE("the origin is a category and every kind of origin maps to one") {
        const std::pair<Origin::Type, dc::CommandOrigin> map[]{
            {Origin::Type::Ui, dc::CommandOrigin::Ui},
            {Origin::Type::Lua, dc::CommandOrigin::Script},
            {Origin::Type::Mcp, dc::CommandOrigin::Mcp},
            {Origin::Type::Rpc, dc::CommandOrigin::Rpc},
            {Origin::Type::Test, dc::CommandOrigin::Test},
            {Origin::Type::Internal, dc::CommandOrigin::Internal},
            {Origin::Type::Agent, dc::CommandOrigin::Agent}};
        for (const auto& [type, category] : map)
            REQUIRE(dispatcher.execute(
                {"toy.get", json::Value::object(), Origin{type, "client-canary", "agent-canary"}}));
        const auto read = crumbs();
        REQUIRE(read.count == 7);
        for (std::size_t i = 0; i < 7; ++i) CHECK(read.crumbs[i].origin == map[i].second);
    }
    SUBCASE("nothing of the call but its name and category is noted") {
        REQUIRE(call(dispatcher, "toy.add", obj("{\"value\":5}")));
        REQUIRE(
            dispatcher.execute({"toy.get", json::Value::object(),
                                Origin{Origin::Type::Mcp, "canary-client-name", "canary-agent"}}));
        CHECK_FALSE(call(dispatcher, "canary.command.name"));
        const auto read = crumbs();
        REQUIRE(read.count == 2);
        const std::string_view bytes(reinterpret_cast<const char*>(read.crumbs),
                                     2 * sizeof(dc::CommandRecord));
        CHECK(bytes.find("toy.add") != std::string_view::npos);
        CHECK(bytes.find("canary") == std::string_view::npos);
    }
    SUBCASE("the ring keeps the last 64 of many") {
        for (int i = 0; i < 200; ++i) REQUIRE(call(dispatcher, "toy.get"));
        const auto read = crumbs();
        REQUIRE(read.count == 64);
        CHECK(read.crumbs[63].seq == 200);
        CHECK(read.crumbs[0].seq == 137);
    }
    dc::detail::resetCommandsForTests();
}

TEST_CASE("a failed job reports what it did before failing, when given") {
    // A render job that fails after writing files keeps them, so its snapshot must list them.
    cmd::JobManager jobs;
    const auto plain = jobs.create();
    REQUIRE(jobs.fail(plain, Error("toy.broken", "broken", "/x", "fix it")));
    auto status = jobs.status(plain);
    REQUIRE(status);
    CHECK((*status)["status"] == "failed");
    CHECK(status->find("result") == nullptr);
    CHECK(status->find("error")->find("code")->asString() == "toy.broken");

    const auto partial = jobs.create();
    REQUIRE(jobs.fail(partial, Error("toy.broken", "broken", "/x", "fix it"),
                      obj(R"({"files":[{"path":"a.wav"}]})")));
    status = jobs.status(partial);
    REQUIRE(status);
    CHECK((*status)["status"] == "failed");
    CHECK(status->find("error")->find("code")->asString() == "toy.broken");
    REQUIRE(status->find("result"));
    CHECK(*status->find("result") == obj(R"({"files":[{"path":"a.wav"}]})"));
    auto events = jobs.drainEvents();
    REQUIRE(events.size() == 2);
    CHECK(events[1].first == "job.done");
    CHECK(events[1].second.find("result") != nullptr);
}
TEST_CASE("an oversized describe answer keeps args whole and shows a compact result") {
    const auto leaf = [](const char* type, const std::string& description) {
        return json::Value::object({{"type", type}, {"description", description}});
    };
    const auto object = [](json::Value properties) {
        return json::Value::object({{"type", "object"},
                                    {"properties", std::move(properties)},
                                    {"required", json::Value::array()},
                                    {"additionalProperties", false}});
    };
    auto inner = json::Value::object();
    inner["depth"] = leaf("integer", "How deep.");
    auto nested = json::Value::object();
    nested["inner"] = object(inner);
    nested["note"] = leaf("string", std::string(40, 'n'));
    auto top = json::Value::object();
    top["kind"] = leaf("string", "audio or midi.");
    top["kind"]["pattern"] = "^(audio|midi)$";
    top["hash"] = leaf("string", "Content hash.");
    top["hash"]["pattern"] = "^sha256:[a-f0-9]{64}$" + std::string(400, '0');  // a long one
    top["nested"] = object(nested);
    top["list"] = json::Value::object({{"type", "array"}, {"items", object(nested)}});
    auto result = object(top);
    result["title"] = "toy_reply";
    auto args = object(json::Value::object({{"value", leaf("integer", std::string(300, 'a'))}}));
    auto described = json::Value::object({{"name", "toy.big"}, {"version", 2}});
    described["args"] = args;
    described["result"] = result;
    const auto size = [](const json::Value& value) { return json::writeCompact(value).size(); };

    // An answer that fits is unchanged.
    CHECK(compactDescribe(described, size(described) + 1) == described);

    // Just over: every level still spelled out, only the noise (strict flags, hash patterns) gone.
    auto roomy = compactDescribe(described, size(described));
    CHECK(roomy.find("result_view")->asString() == "compact");
    CHECK(*roomy.find("args") == args);
    const auto& roomyTop = *roomy.find("result")->find("properties");
    CHECK(roomyTop.find("kind")->find("pattern")->asString() == "^(audio|midi)$");
    CHECK(roomyTop.find("hash")->find("pattern") == nullptr);
    CHECK(roomy.find("result")->find("additionalProperties") == nullptr);
    CHECK(roomyTop.find("nested")->find("properties")->find("inner")->find("properties"));
    const auto hint = roomy.find("hint")->asString();
    CHECK(hint.find("registry.describe {command: toy.big@2}") != std::string::npos);
    CHECK(hint.find("group toy") != std::string::npos);
    CHECK(size(roomy) < size(described));

    // Tighter: the top level stays, deeper objects list their field names.
    json::Value view;
    for (auto budget = size(described); budget > size(args); --budget) {
        view = compactDescribe(described, budget);
        if (view.find("hint")->asString().find("`fields`") != std::string::npos &&
            view.find("hint")->asString().find("levels deep") == std::string::npos)
            break;
    }
    CHECK(*view.find("args") == args);
    const auto& shallow = *view.find("result")->find("properties");
    CHECK(shallow.find("kind")->find("description")->asString() == "audio or midi.");
    CHECK(shallow.find("nested")->find("properties") == nullptr);
    REQUIRE(shallow.find("nested")->find("fields"));
    CHECK(shallow.find("nested")->find("fields")->asArray().at(0).asString() == "inner");
    CHECK(shallow.find("list")->find("items")->find("fields"));

    // Tightest: each object's top-level fields as [field, type, description] rows.
    auto rows = compactDescribe(described, size(args) + 1);
    CHECK(*rows.find("args") == args);
    const auto& table = *rows.find("result");
    CHECK(table.find("title")->asString() == "toy_reply");
    CHECK(table.find("columns")->asArray().at(1).asString() == "type");
    const auto& first = table.find("rows")->asArray().at(0).asArray();
    CHECK(first.at(0).asString() == "kind");
    CHECK(first.at(1).asString() == "string (audio|midi)");
    CHECK(table.find("rows")->asArray().at(3).asArray().at(1).asString() == "array of object");
    CHECK(rows.find("hint")->asString().find("rows") != std::string::npos);
}
