// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// <slug>-mcp: MCP over stdio for the running app. It starts whether the app runs
// or not, shows the tools of the engine it was built with, and reaches the app
// when a tool is called.
#include <supple/base/files.h>
#include <supple/base/paths.h>
#include <supple/cmd/bus.h>
#include <supple/json/parse.h>
#include <supple/mcp/server.h>
#include <supple/product.h>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>
#include "start_command.h"

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#define fileno _fileno
#endif

// mcp/tools/embed_tools.cmake
extern "C" {
extern const unsigned char supple_core_tools[], supple_all_tools[];
extern const std::size_t supple_core_tools_size, supple_all_tools_size;
}

namespace {
using namespace supple;
json::Value knownTools(mcp::ToolSet tools) {
    const bool all = tools == mcp::ToolSet::All;
    const std::string_view text(
        reinterpret_cast<const char*>(all ? supple_all_tools : supple_core_tools),
        all ? supple_all_tools_size : supple_core_tools_size);
    auto parsed = json::parse(text);
    return parsed && parsed->isArray() ? std::move(*parsed) : json::Value::array();
}
}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::filesystem::path path;
    std::string instance;
    mcp::ToolSet tools = mcp::ToolSet::Core;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--socket" && i + 1 < argc)
            path = argv[++i];
        else if (std::string_view(argv[i]) == "--instance" && i + 1 < argc)
            instance = argv[++i];
        else if (std::string_view(argv[i]) == "--tools" && i + 1 < argc &&
                 (std::string_view(argv[i + 1]) == "core" ||
                  std::string_view(argv[i + 1]) == "all"))
            tools = std::string_view(argv[++i]) == "all" ? mcp::ToolSet::All : mcp::ToolSet::Core;
        else {
            std::fprintf(stderr,
                         "usage: %.*s-mcp [--instance NAME] [--socket PATH] [--tools core|all]\n",
                         static_cast<int>(product::kSlug.size()), product::kSlug.data());
            return 2;
        }
    }
    std::vector<std::string> appArgs;
    if (!path.empty())
        appArgs = {"--socket", pathToUtf8(path)};
    else if (!instance.empty())
        appArgs = {"--instance", instance};
    if (path.empty()) path = rpc::socketPath(instance.empty() ? "default" : instance);
    rpc::Client client;
    // A valid job.wait can consume the whole command wait budget. The wire
    // deadline also needs room for dispatch and delivery of its response.
    client.setTimeout(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::duration<double>{2.0 * cmd::kMaxWaitSeconds}));
    const auto reach = [&](const cmd::Origin& origin) -> Status {
        auto connected = client.connect(path, origin.client.empty() ? "mcp-proxy" : origin.client,
                                        origin.agent, true);
        // Anything but rpc.connect comes from an app that is there.
        if (connected || connected.error().code != "rpc.connect") return connected;
        // Looked for now, not at the start: an update may have moved the app.
        const auto start = mcp::startCommand(paths::executable(), appArgs);
        const std::string name(product::kName);
        Error closed(
            "mcp.app_not_running", name + " is not running", pathToUtf8(path),
            (start.empty() ? "ask the user to open " + name
                           : "ask the user to open " + name + ", or start it with " + start) +
                "; then call again, there is no need to reconnect");
        closed.details.push_back(connected.error());
        return closed;
    };
    const auto server = mcp::Server::proxy(client, reach, tools, knownTools(tools));
    if (auto status = server->serve(fileno(stdin), fileno(stdout)); !status) {
        std::fprintf(stderr, "%s\n", status.error().toString().c_str());
        return 1;
    }
    return 0;
}
