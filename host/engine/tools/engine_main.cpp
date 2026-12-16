// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// <slug>-engine: the headless DAW (spec: docs/specs/engine.md §6).
//
//   <slug>-engine exec '<json>' [--project FILE] [--save] [--workdir DIR] [--plugin-path P]...
//       One invocation {"command": ..., "args": {...}} or {"batch": {...}}
//       against the project (a new one when --project is absent or missing);
//       --save writes the project back afterwards. Prints the result JSON.
//   <slug>-engine registry [--markdown | --mcp-tools | --lua | --markdown-dir DIR | --groups |
//   --group NAME]
//       The engine's command registry, Markdown reference, MCP tool list or
//       the LuaLS annotations of the scripting bindings; --groups the command groups
//       with one line each, --group NAME one group's commands (what MCP describe shows).
//   <slug>-engine modules --markdown
//       The built-in rack module types as a Markdown reference.
//   <slug>-engine --mcp [--tools core|all] [--project FILE] [--workdir DIR] [--plugin-path P]...
//       Serve MCP over stdio against the in-process engine session.
//   <slug>-engine serve [--project FILE] [--instance NAME] [--socket PATH]
//       Serve the command bus on a Unix socket from the model thread.
//   <slug>-engine play FILE [--bar N] [--seconds S] [--block N] [--backend jack|portaudio|dummy]
//       Play a project through the audio device (to its end, or for S
//       seconds; Ctrl-C stops), then print engine.status.
#include "supple/diagnostics/frontend.h"
#include "supple/diagnostics/reports.h"

#include <supple/base/chars.h>
#include <supple/base/paths.h>
#include <supple/cmd/cli.h>
#include <supple/mcp/server.h>
#include <supple/rpc/model_loop.h>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include <supple/product.h>

#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/host/clap_host.h"

using namespace supple;
namespace fs = std::filesystem;

namespace {
using cmd::cli::print;

int usage() {
    const auto slug = std::string(product::kSlug);
    std::fprintf(
        stderr,
        "usage: %s-engine exec '<json>' [--project FILE] [--save] [--workdir DIR] "
        "[--plugin-path P]...\n"
        "       %s-engine registry [--markdown | --mcp-tools | --lua | --markdown-dir DIR | "
        "--groups | --group NAME]\n"
        "       %s-engine modules --markdown\n"
        "       %s-engine --mcp [--tools core|all] [--project FILE] [--workdir DIR] [--plugin-path "
        "P]...\n"
        "       %s-engine serve [--project FILE] [--instance NAME] [--socket PATH]\n"
        "       %s-engine play FILE [--bar N] [--seconds S] [--block N] "
        "[--backend jack|portaudio|dummy] [--host-api NAME] [--output-device NAME] "
        "[--input-device NAME] [--rate HZ] [--inputs N] [--outputs N] [--plugin-path P]...\n",
        slug.c_str(), slug.c_str(), slug.c_str(), slug.c_str(), slug.c_str(), slug.c_str());
    return 2;
}

fs::path defaultWorkdir() {
    const fs::path base = paths::cache(true);
    return base / std::string(product::kSlug) / "engine";
}

// The user's render presets, as the app keeps them: <data>/<slug>/render-presets.
fs::path userRenderPresetDir() {
    return paths::data(true) / std::string(product::kSlug) / "render-presets";
}

std::atomic<bool> g_interrupted{false};

engine::AppOptions cliOptions() {
    engine::AppOptions options;
    if (const auto root = paths::config(); !root.empty())
        options.midiPreferencesFile = root / product::kSlug / "preferences.json";
    options.identity.name = std::string(product::kName);
    options.identity.vendor = std::string(product::kVendor);
    options.identity.version = std::string(product::kVersion);
    return options;
}

template <class T>
bool parseNumber(std::string_view text, T& value) {
    const char* end = text.data() + text.size();
    std::from_chars_result parsed{};
    if constexpr (std::is_floating_point_v<T>)
        parsed = fromChars(text.data(), end, value);  // Apple's libc++ has no floating from_chars
    else
        parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end &&
           std::isfinite(static_cast<double>(value));
}

int play(const cmd::Registry& registry, const std::vector<std::string>& args) {
    if (args.size() < 2) return usage();
    const fs::path project = fs::absolute(args[1]);
    engine::AppOptions options = cliOptions();
    json::Value start = json::Value::object();
    std::optional<std::int64_t> bar;
    std::optional<double> seconds;
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (i + 1 >= args.size()) return usage();
        const std::string& option = args[i];
        if (option == "--bar" || option == "--block" || option == "--inputs" ||
            option == "--outputs" || option == "--seconds" || option == "--rate") {
            const std::string key = option.substr(2);
            const std::string& text = args[++i];
            const bool integer = option != "--seconds" && option != "--rate";
            std::int64_t whole = 0;
            double real = 0;
            if (!(integer ? parseNumber(text, whole) : parseNumber(text, real)) ||
                (option == "--seconds" && real < 0)) {
                print(Error("cli.number", "invalid number for " + option, "/" + key,
                            integer ? "provide a complete decimal integer"
                                    : "provide a complete finite nonnegative number"));
                return 2;
            }
            if (option == "--bar")
                bar = whole;
            else if (option == "--seconds")
                seconds = real;
            else
                start[key] = integer ? json::Value(whole) : json::Value(real);
        } else if (args[i] == "--backend")
            start["backend"] = args[++i];
        else if (args[i] == "--host-api")
            start["host_api"] = args[++i];
        else if (args[i] == "--input-device")
            start["input_device"] = args[++i];
        else if (args[i] == "--output-device")
            start["output_device"] = args[++i];
        else if (args[i] == "--plugin-path")
            options.pluginPath.emplace_back(args[++i]);
        else
            return usage();
    }
    options.workdir = project.parent_path();
    options.renderPresetDir = userRenderPresetDir();
    options.musicDir = paths::data(true) / std::string(product::kSlug) / "music-code";
    // --plugin-path first, then the stock plugins built beside this binary, then the defaults.
    if (auto stock = host::stockPluginDir()) options.pluginPath.push_back(*stock);
    for (auto& p : host::defaultSearchPath()) options.pluginPath.push_back(p);
    auto app = engine::EngineApp::create(options);
    if (!app) {
        print(app.error());
        return 1;
    }
    if (auto st = (*app)->open(project); !st) {
        print(st.error());
        return 1;
    }
    cmd::Dispatcher dispatcher(registry, **app);
    (*app)->attachCommands(dispatcher);
    auto run = [&](const char* command, json::Value a) {
        return dispatcher.execute({command, std::move(a), {cmd::Origin::Type::Rpc, "cli", ""}});
    };
    auto seek = json::Value::object({{"bar", bar.value_or(1)}});
    for (auto [command, a] : {std::pair{"engine.start", start}, std::pair{"transport.seek", seek},
                              std::pair{"transport.play", json::Value::object()}}) {
        if (auto r = run(command, a); !r) {
            print(r.error());
            return 1;
        }
    }
    // Default length: from the start position to the last item's end, plus a second.
    const model::Session s = (*app)->view();
    const double endBeat = model::lastItemBeat(s);
    const double from = (*app)->engine()->transport().seconds;
    const double length = seconds.value_or(s.timeMap->secondsAt(endBeat) - from + 1.0);
    std::signal(SIGINT, [](int) { g_interrupted = true; });
    std::fprintf(stderr, "playing %s for %.1f s (Ctrl-C stops)\n",
                 project.filename().string().c_str(), length);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(length);
    while (!g_interrupted && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        (*app)->engine()->service();
    }
    auto status = run("engine.status", json::Value::object());
    (void)run("engine.stop", json::Value::object());
    if (!status) {
        print(status.error());
        return 1;
    }
    print(*status);
    return 0;
}

}  // namespace

int frontendMain(int argc, char** argv) {
    auto args = cmd::cli::arguments(argc, argv);
    if (args.empty()) return usage();
    // The plugin bridge (isolated fx).
    (void)host::locateBridgeExecutable(std::string(product::kSlug) + "-bridge");
    const auto& registry = engine::engineCommands();
    if (args[0] == "--mcp" || args[0] == "serve") {
        const bool rpcMode = args[0] == "serve";
        mcp::ToolSet tools = mcp::ToolSet::Core;
        engine::AppOptions options;
        options.identity.name = std::string(product::kName);
        options.identity.vendor = std::string(product::kVendor);
        options.identity.version = std::string(product::kVersion);
        fs::path project;
        std::string instance = "default";
        fs::path socket;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--project" && i + 1 < args.size())
                project = fs::absolute(args[++i]);
            else if (args[i] == "--workdir" && i + 1 < args.size())
                options.workdir = args[++i];
            else if (args[i] == "--plugin-path" && i + 1 < args.size())
                options.pluginPath.emplace_back(args[++i]);
            else if (!rpcMode && args[i] == "--tools" && i + 1 < args.size()) {
                const auto& value = args[++i];
                if (value != "core" && value != "all") return usage();
                tools = value == "all" ? mcp::ToolSet::All : mcp::ToolSet::Core;
            } else if (rpcMode && args[i] == "--instance" && i + 1 < args.size())
                instance = args[++i];
            else if (rpcMode && args[i] == "--socket" && i + 1 < args.size())
                socket = args[++i];
            else
                return usage();
        }
        // Render presets are the user's, shared with the app (ADR-0055); under
        // --workdir (tests) they stay in <workdir>/render-presets.
        if (options.workdir.empty()) {
            options.workdir = project.empty() ? defaultWorkdir() : project.parent_path();
            options.renderPresetDir = userRenderPresetDir();
            options.musicDir = paths::data(true) / std::string(product::kSlug) / "music-code";
            options.diagnosticsDir = supple::diagnostics::defaultDirectory();
        }
        if (auto stock = host::stockPluginDir()) options.pluginPath.push_back(*stock);
        for (auto& path : host::defaultSearchPath()) options.pluginPath.push_back(path);
        options.warnSuspectsOnStderr = true;  // a service says it once; exec never does
        auto app = engine::EngineApp::create(options);
        if (!app) {
            std::fprintf(stderr, "%s\n", app.error().toString().c_str());
            return 1;
        }
        if (!project.empty() && fs::exists(project)) {
            auto status = (*app)->open(project);
            if (!status) {
                std::fprintf(stderr, "%s\n", status.error().toString().c_str());
                return 1;
            }
        }
        // A service that outlives one call says once, on stderr, that the last run ended
        // unexpectedly (never on a protocol stream; never a prompt). The agent reads it with
        // crash.list and dismisses it with crash.acknowledge.
        // Engine runs only, and it says so: the app's own crash is the app's banner to show,
        // and an agent must not dismiss it from here.
        if (auto notice = supple::diagnostics::lastRunNotice((*app)->diagnosticsDir(),
                                                             supple::diagnostics::Role::Engine);
            notice && *notice)
            std::fprintf(stderr,
                         "%s Use crash.list to read it, and crash.acknowledge with an incident id "
                         "to dismiss it.\n",
                         supple::diagnostics::noticeText(**notice).c_str());
        cmd::Dispatcher dispatcher(registry, **app);
        rpc::Server* activeServer = nullptr;
        auto publishEvents = [&] {
            for (auto& [topic, payload] : (*app)->takeEvents())
                activeServer->publish(topic, payload);
        };
        (*app)->attachCommands(dispatcher);
        if (rpcMode) {
            rpc::ModelLoop loop;
            rpc::Timer deadline;
            std::vector<rpc::FdWatch> pluginWatches;
            std::function<void()> schedule;
            auto service = [&] {
                pluginWatches.clear();  // service may prune owners and close fds
                deadline.cancel();
                (*app)->tick();
                publishEvents();
                schedule();
            };
            schedule = [&] {
                deadline.cancel();
                if (auto next = (*app)->nextServiceDeadline()) deadline = loop.at(*next, service);
                pluginWatches.clear();
                for (const auto& watch : (*app)->serviceFds())
                    pluginWatches.push_back(
                        loop.watch(watch.fd, watch.events, [&, watch](short ready) {
                            (*app)->serviceFdReady(watch, ready);
                            service();
                        }));
            };
            auto wake =
                loop.watch((*app)->serviceWaitable(), supple::kWaitRead, [&](short) { service(); });
            rpc::Server server(registry, dispatcher, [&](auto task) {
                loop.post([&, task = std::move(task)] {
                    pluginWatches.clear();  // commands may replace instances
                    deadline.cancel();
                    task();
                    publishEvents();
                    schedule();
                });
            });
            activeServer = &server;
            auto started = server.start(socket.empty() ? rpc::socketPath(instance) : socket);
            if (!started) {
                std::fprintf(stderr, "%s\n", started.error().toString().c_str());
                return 1;
            }
            service();
            loop.run();
            wake.cancel();
            deadline.cancel();
            pluginWatches.clear();
            (*app)->stopEngine();  // commit captured takes while the session/bus still exist
            publishEvents();
            server.stop();
            (*app)->settleCleanSuspects();  // a run that ended well clears what it loaded normally
            return 0;
        }
        mcp::Server server(registry, dispatcher, tools);
        // The tick drains the app's events: MCP has no event channel, so they
        // would only pile up.
        mcp::Tick tick;
        tick.fn = [&] {
            (*app)->tick();
            (*app)->takeEvents();
        };
        tick.deadline = [&] { return (*app)->nextServiceDeadline(); };
        tick.watches = [&] {
            std::vector<mcp::Tick::Watch> watches{
                {(*app)->serviceWaitable(), supple::kWaitRead, [](short) {}}};
            for (const auto& watch : (*app)->serviceFds())
                watches.push_back({watch.fd, watch.events, [&, watch](short ready) {
                                       (*app)->serviceFdReady(watch, ready);
                                   }});
            return watches;
        };
        tick.fn();
        auto status = server.serve(cmd::cli::inputDescriptor(), cmd::cli::outputDescriptor(), tick);
        (*app)->stopEngine();  // EOF/error still finishes audio and MIDI takes on the model thread
        if (!status) {
            std::fprintf(stderr, "%s\n", status.error().toString().c_str());
            return 1;
        }
        (*app)->settleCleanSuspects();  // a run that ended well clears what it loaded normally
        return 0;
    }
    if (args[0] == "registry") return cmd::cli::showRegistry(registry, args, usage);
    if (args[0] == "modules") {
        if (args.size() != 2 || args[1] != "--markdown") return usage();
        const std::string md = engine::moduleReference();
        std::fwrite(md.data(), 1, md.size(), stdout);
        return 0;
    }
    if (args[0] == "play") return play(registry, args);
    if (args[0] != "exec" || args.size() < 2) return usage();

    engine::AppOptions options = cliOptions();
    fs::path project;
    bool save = false;
    for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--project" && i + 1 < args.size())
            project = fs::absolute(args[++i]);
        else if (args[i] == "--save")
            save = true;
        else if (args[i] == "--workdir" && i + 1 < args.size())
            options.workdir = args[++i];
        else if (args[i] == "--plugin-path" && i + 1 < args.size())
            options.pluginPath.emplace_back(args[++i]);
        else
            return usage();
    }
    if (options.workdir.empty()) {
        options.workdir = project.empty() ? defaultWorkdir() : project.parent_path();
        options.renderPresetDir = userRenderPresetDir();
        options.musicDir = paths::data(true) / std::string(product::kSlug) / "music-code";
    }
    if (auto stock = host::stockPluginDir()) options.pluginPath.push_back(*stock);
    for (auto& p : host::defaultSearchPath()) options.pluginPath.push_back(p);
    auto app = engine::EngineApp::create(options);
    if (!app) {
        print(app.error());
        return 1;
    }
    if (!project.empty() && fs::exists(project)) {
        auto st = (*app)->open(project);
        if (!st) {
            print(st.error());
            return 1;
        }
    }
    auto parsed = json::parse(args[1]);
    if (!parsed || !parsed->isObject()) {
        print(parsed ? Error("cli.invocation", "the invocation must be an object")
                     : parsed.error());
        return 1;
    }
    cmd::Dispatcher dispatcher(registry, **app);
    (*app)->attachCommands(dispatcher);
    auto result = cmd::cli::execute(dispatcher, std::move(*parsed),
                                    R"({"command": "session.describe", "args": {}})");
    if (!result) {
        print(result.error());
        return 1;
    }
    if (save) {
        const fs::path target = project.empty() ? (*app)->projectPath() : project;
        if (target.empty()) {
            print(Error("cli.save", "--save needs --project FILE"));
            return 1;
        }
        auto st = (*app)->save(target);
        if (!st) {
            print(st.error());
            return 1;
        }
    }
    print(*result);
    return 0;
}

int main(int argc, char** argv) {
    return supple::diagnostics::runFrontend(argc, argv, supple::diagnostics::Role::Engine,
                                            frontendMain);
}
