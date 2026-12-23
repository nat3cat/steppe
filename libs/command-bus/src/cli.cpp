// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/cli.h>
#include <supple/cmd/describe.h>
#include <supple/cmd/reference.h>
#include <cstdio>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

namespace supple::cmd::cli {
int inputDescriptor() {
#if defined(_WIN32)
    return _fileno(stdin);
#else
    return ::fileno(stdin);
#endif
}

int outputDescriptor() {
#if defined(_WIN32)
    return _fileno(stdout);
#else
    return ::fileno(stdout);
#endif
}

std::vector<std::string> arguments(int argc, char** argv) {
#if defined(_WIN32)
    _setmode(inputDescriptor(), _O_BINARY);
    _setmode(outputDescriptor(), _O_BINARY);
#endif
    return {argv + 1, argv + argc};
}

static void writeText(const std::string& text) { std::fwrite(text.data(), 1, text.size(), stdout); }

void print(const json::Value& value) {
    writeText(json::writeCanonical(value));
    std::fputc('\n', stdout);
}

void print(const Error& error) { print(encodeError(error, ErrorFormat::Cli)); }

int showRegistry(const Registry& registry, const std::vector<std::string>& args, int (*usage)()) {
    if (args.size() == 1)
        print(registry.exportJson());
    else if (args[1] == "--markdown")
        writeText(markdownReference(registry));
    else if (args[1] == "--mcp-tools" && (args.size() == 2 || args[2] == "core"))
        print(mcpToolList(registry));
    else if (args[1] == "--mcp-tools" && args[2] == "all")
        print(mcpToolList(registry, true));
    else if (args[1] == "--markdown-dir" && args.size() == 3) {
        if (auto written = writeMarkdownDirectory(registry, args[2]); !written) {
            print(written.error());
            return 1;
        }
    } else if (args[1] == "--groups" && args.size() == 2) {
        print(groupIndex(*registry.groupsResult()));
    } else if (args[1] == "--group" && args.size() == 3) {
        auto listed = registry.listResult("", "", "", args[2]);
        if (!listed) {
            print(listed.error());
            return 1;
        }
        print(rowIndex(*listed));
    } else if (args[1] == "--lua")
        writeText(luaStubs(registry));
    else
        return usage();
    return 0;
}

Result<json::Value> execute(Dispatcher& dispatcher, json::Value request, const char* example) {
    Invocation inv;
    inv.origin = {Origin::Type::Rpc, "cli", ""};
    auto& fields = request.asObject();
    if (auto* batch = fields.find("batch")) {
        inv.command = "batch";
        inv.args = std::move(*batch);
    } else if (auto* command = fields.find("command"); command && command->isString()) {
        inv.command = command->asString();
        if (auto* args = fields.find("args")) inv.args = std::move(*args);
    } else {
        return Error("cli.invocation", "missing \"command\" or \"batch\"", {}, example);
    }
    return dispatcher.execute(inv);
}
}  // namespace supple::cmd::cli
