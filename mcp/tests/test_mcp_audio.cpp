// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio content for audio-capable agents (docs/specs/command-bus.md,
// command-bus.md#calls): a render result's `inline_audio` descriptors become
// `type: "audio"` blocks, in process and through the proxy.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/cmd/inline_audio.h>
#include <supple/json/write.h>
#include <supple/mcp/server.h>
#include <supple/product.h>
#if defined(_WIN32)
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

using namespace supple;
namespace fs = std::filesystem;

namespace {
struct Host : cmd::Host {
    cmd::Context makeContext(const cmd::Origin& origin) override { return cmd::Context(origin); }
    Result<std::uint64_t> beginTransaction(const cmd::Origin&, std::string_view) override {
        return std::uint64_t{1};
    }
    Status commitTransaction(std::uint64_t) override { return {}; }
    Status rollbackTransaction(std::uint64_t) override { return okStatus(); }
    Result<std::function<Status()>> invocationSavepoint() override {
        return std::function<Status()>([] { return okStatus(); });
    }
    void log(cmd::LogRecord) override {}
    void emit(std::string_view, json::Value) override {}
};

// Names files as a render does: `inline_audio: [{path, mime_type, bytes}]`,
// the MIME type given or the file's own.
struct FileArgs {
    std::vector<std::string> paths;
    std::optional<std::string> mime;
};
schema::Schema<FileArgs> fileArgs() {
    return schema::object<FileArgs>("file_args")
        .field("paths", &FileArgs::paths, schema::arrayOf(schema::string()))
        .field("mime", &FileArgs::mime, schema::string())
        .build();
}
json::Value parse(std::string_view input) { return json::parse(input).value(); }
json::Value describe(const FileArgs& a) {
    json::Value result = json::Value::object();
    json::Value list = json::Value::array();
    for (const auto& path : a.paths) {
        auto entry = json::Value::object(
            {{"path", path},
             {"mime_type", a.mime ? *a.mime : std::string(cmd::audioMimeType(path))}});
        std::error_code ec;
        entry["bytes"] = static_cast<std::int64_t>(fs::file_size(path, ec));
        list.push_back(std::move(entry));
    }
    result["inline_audio"] = std::move(list);
    return result;
}
cmd::Registry registry() {
    cmd::Registry r;
    r.describeGroup("render", "Renders for the audio tests.");
    r.describeGroup("other", "Not a render.");
    r.describeGroup("session", "What the query tool is there for.");
    for (const char* name : {"render.mix", "other.files"}) {
        cmd::Command<FileArgs, json::Value> c;
        c.name = name;
        c.kind = cmd::Kind::Action;
        c.exposure = std::string_view(name) == "render.mix" ? cmd::Exposure::McpTool
                                                            : cmd::Exposure::McpExec;
        c.summary = "Name audio files.";
        c.args = fileArgs();
        c.result = schema::any();
        c.examples = {{"None", parse(R"({"paths":[]})"), parse(R"({"inline_audio":[]})"), "empty"}};
        c.run = [](const FileArgs& a, cmd::Context&) -> Result<json::Value> { return describe(a); };
        r.add(std::move(c));
    }
    cmd::Command<FileArgs, json::Value> session;
    session.name = "session.describe";
    session.kind = cmd::Kind::Query;
    session.exposure = cmd::Exposure::McpTool;
    session.summary = "Name audio files too.";
    session.args = fileArgs();
    session.result = schema::any();
    session.examples = {
        {"None", parse(R"({"paths":[]})"), parse(R"({"inline_audio":[]})"), "empty"}};
    session.run = [](const FileArgs& a, cmd::Context&) -> Result<json::Value> {
        return describe(a);
    };
    r.add(std::move(session));
    // One that takes longer than a call may: the job goes on until the test ends it.
    cmd::Command<FileArgs, json::Value> slow;
    slow.name = "render.stems";
    slow.kind = cmd::Kind::Action;
    slow.exposure = cmd::Exposure::McpExec;
    slow.summary = "Name audio files later.";
    slow.args = fileArgs();
    slow.result = schema::any();
    slow.examples = {{"None", parse(R"({"paths":[]})"), parse(R"({"inline_audio":[]})"), "empty"}};
    slow.run = [](const FileArgs& a, cmd::Context& ctx) -> Result<json::Value> {
        if (!ctx.canAnswerLater()) return describe(a);
        return ctx.answerLater({.job = ctx.service<cmd::JobManager>().create(),
                                .seconds = 0,
                                .finish = [a](json::Value& out, cmd::Context&) {
                                    out["inline_audio"] = *describe(a).find("inline_audio");
                                }});
    };
    r.add(std::move(slow));
    return r;
}

struct Files {
    fs::path dir = fs::temp_directory_path() / std::string(product::kSlug) /
                   ("mcp-audio-" + std::to_string(::getpid()));
    Files() {
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~Files() { fs::remove_all(dir); }
    fs::path write(const std::string& name, std::vector<std::uint8_t> bytes) {
        const auto path = dir / name;
        REQUIRE(writeFileAtomic(path, bytes));
        return path;
    }
};

std::vector<std::uint8_t> pattern(std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    for (std::size_t i = 0; i < size; ++i) bytes[i] = static_cast<std::uint8_t>(i * 7 + 3);
    return bytes;
}

json::Value call(mcp::Server& server, std::string tool, const json::Value& arguments) {
    json::Value request = parse(R"({"jsonrpc":"2.0","id":7,"method":"tools/call"})");
    auto params = json::Value::object({{"name", std::move(tool)}, {"arguments", arguments}});
    request["params"] = std::move(params);
    auto output = server.handle(std::move(request));
    REQUIRE(output);
    const auto* result = output->find("result");
    REQUIRE_MESSAGE(result, json::writeCompact(*output));
    return *result;
}
json::Value pathsArgs(const std::vector<fs::path>& paths, std::string_view mime = {}) {
    json::Value args = json::Value::object();
    json::Value list = json::Value::array();
    for (const auto& path : paths) list.push_back(path.string());
    args["paths"] = std::move(list);
    if (!mime.empty()) args["mime"] = std::string(mime);
    return args;
}

// The checks both deployments share.
void checkAudio(mcp::Server& server, cmd::JobManager& jobs) {
    REQUIRE(server.handle(parse(
        R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","clientInfo":{"name":"audio-client"}}})")));
    Files files;
    const auto wavBytes = pattern(3001);
    const auto mp3Bytes = pattern(1234);
    const auto wav = files.write("take.wav", wavBytes);
    const auto mp3 = files.write("take.MP3", mp3Bytes);

    // A dedicated tool: the text block, then one audio block per file, in order.
    auto result = call(server, "render_mix", pathsArgs({wav, mp3}));
    REQUIRE_MESSAGE(result.find("isError") == nullptr, json::writeCompact(result));
    const auto& content = result.find("content")->asArray();
    REQUIRE(content.size() == 3);
    CHECK(content[0].find("type")->asString() == "text");
    CHECK(content[1].find("type")->asString() == "audio");
    CHECK(content[1].find("mimeType")->asString() == "audio/wav");
    CHECK(content[2].find("mimeType")->asString() == "audio/mpeg");
    auto decoded = base64Decode(content[1].find("data")->asString());
    REQUIRE(decoded);
    CHECK(*decoded == wavBytes);
    decoded = base64Decode(content[2].find("data")->asString());
    REQUIRE(decoded);
    CHECK(*decoded == mp3Bytes);
    // The text and structured copies keep the descriptors, never the audio.
    const auto& text = content[0].find("text")->asString();
    CHECK(text.find(content[1].find("data")->asString()) == std::string::npos);
    CHECK(text.size() < 1000);
    const auto* structured = result.find("structuredContent");
    REQUIRE(structured);
    CHECK(structured->find("inline_audio")->size() == 2);
    CHECK(structured->find("inline_audio_error") == nullptr);
    CHECK(parse(text) == *structured);

    // Through exec too.
    auto exec = json::Value::object({{"command", "render.mix"}, {"args", pathsArgs({wav})}});
    CHECK(call(server, "exec", exec).find("content")->size() == 2);
    // Any other command's descriptors are ignored: no file is read.
    exec["command"] = "other.files";
    result = call(server, "exec", exec);
    CHECK(result.find("content")->size() == 1);
    CHECK(result.find("structuredContent")->find("inline_audio_error") == nullptr);

    // A render that outlasts its call: whoever waits for its job gets the audio, with either tool
    // that runs a command by its name.
    exec["command"] = "render.stems";
    for (const char* tool : {"exec", "query"}) {
        CAPTURE(std::string(tool));
        result = call(server, "exec", exec);
        CHECK(result.find("content")->size() == 1);
        const auto job = *result.find("structuredContent")->find("job");
        REQUIRE(jobs.complete(job.asString(), json::Value::object({{"peak", 1}})));
        const auto wait = [&](const json::Value& id) {
            return call(server, tool,
                        json::Value::object({{"command", "job.wait"},
                                             {"args", json::Value::object({{"job", id}})}}));
        };
        result = wait(job);
        REQUIRE(result.find("content")->size() == 2);
        decoded = base64Decode(result.find("content")->at(1).find("data")->asString());
        REQUIRE(decoded);
        CHECK(*decoded == wavBytes);
        // What a job itself says is no word of the bus: no file is read.
        const auto other = jobs.create();
        REQUIRE(jobs.complete(
            other, *call(server, "render_mix", pathsArgs({wav})).find("structuredContent")));
        CHECK(wait(other).find("content")->size() == 1);
    }

    // A descriptor the adapter refuses stops the list, with a structured error.
    const auto missing = files.dir / "gone.wav";
    result = call(server, "render_mix", pathsArgs({wav, missing, mp3}));
    CHECK(result.find("content")->size() == 2);  // text + the first file
    auto error = *result.find("structuredContent")->find("inline_audio_error");
    CHECK(error.find("code")->asString() == "mcp.audio");
    CHECK(error.find("path")->asString() == "/inline_audio/1");
    CHECK_FALSE(error.find("hint")->asString().empty());
    // A MIME type the extension does not match, or a relative path.
    const auto notes = files.write("notes.txt", pattern(10));
    for (const auto& args : {pathsArgs({wav}, "audio/mpeg"), pathsArgs({notes}, "audio/wav"),
                             pathsArgs({fs::path("take.wav")}, "audio/wav")}) {
        result = call(server, "render_mix", args);
        CHECK(result.find("content")->size() == 1);
        CHECK(result.find("structuredContent")
                  ->find("inline_audio_error")
                  ->find("code")
                  ->asString() == "mcp.audio");
    }

    // Past the inline budget: mcp.audio_too_large, nothing attached.
    const auto large = files.write("large.wav", pattern(cmd::kInlineAudioMaxBytes + 1));
    result = call(server, "render_mix", pathsArgs({large}));
    CHECK(result.find("content")->size() == 1);
    error = *result.find("structuredContent")->find("inline_audio_error");
    CHECK(error.find("code")->asString() == "mcp.audio_too_large");
    CHECK(error.find("path")->asString() == "/inline_audio/0");
    // Exactly at it: attached.
    const auto full = files.write("full.wav", pattern(cmd::kInlineAudioMaxBytes));
    result = call(server, "render_mix", pathsArgs({full}));
    REQUIRE(result.find("content")->size() == 2);
    CHECK(result.find("content")->at(1).find("data")->asString().size() ==
          (cmd::kInlineAudioMaxBytes + 2) / 3 * 4);
}

struct ModelQueue {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::function<void()>> tasks;
    bool stopping = false;
    std::thread thread;
    ModelQueue()
        : thread([this] {
              while (true) {
                  std::function<void()> task;
                  {
                      std::unique_lock lock(mutex);
                      cv.wait(lock, [&] { return stopping || !tasks.empty(); });
                      if (stopping && tasks.empty()) break;
                      task = std::move(tasks.front());
                      tasks.pop_front();
                  }
                  task();
              }
          }) {}
    ~ModelQueue() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        cv.notify_all();
        thread.join();
    }
    void post(std::function<void()> task) {
        {
            std::lock_guard lock(mutex);
            tasks.push_back(std::move(task));
        }
        cv.notify_one();
    }
};
}  // namespace

TEST_CASE("audio MIME types follow the extension") {
    CHECK(cmd::audioMimeType("a.wav") == "audio/wav");
    CHECK(cmd::audioMimeType("a.WAV") == "audio/wav");
    CHECK(cmd::audioMimeType("a.mp3") == "audio/mpeg");
    CHECK(cmd::audioMimeType("a.ogg") == "audio/ogg");
    CHECK(cmd::audioMimeType("a.flac") == "audio/flac");
    CHECK(cmd::audioMimeType("a.aif") == "audio/aiff");
    CHECK(cmd::audioMimeType("a.aiff") == "audio/aiff");
    CHECK(cmd::audioMimeType("a.txt").empty());
    CHECK(cmd::audioMimeType("wav").empty());
}

TEST_CASE("in-process MCP attaches render audio as audio content") {
    auto commands = registry();
    Host host;
    cmd::Dispatcher dispatcher(commands, host);
    mcp::Server server(commands, dispatcher);
    checkAudio(server, dispatcher.jobs());
}

TEST_CASE("proxy MCP attaches render audio as audio content") {
    auto commands = registry();
    Host host;
    cmd::Dispatcher dispatcher(commands, host);
    ModelQueue model;
    rpc::Server rpcServer(commands, dispatcher, [&](auto task) { model.post(std::move(task)); });
    auto path = fs::temp_directory_path() / std::string(product::kSlug) /
                ("mcp-audio-" + std::to_string(::getpid()) + ".sock");
    auto started = rpcServer.start(path);
    if (!started) MESSAGE(started.error().toString());
    REQUIRE(started);
    rpc::Client client;
    REQUIRE(client.connect(path, "proxy", {}, true));
    auto proxy = mcp::Server::proxy(client);
    checkAudio(*proxy, dispatcher.jobs());
    client.close();
    rpcServer.stop();
}
