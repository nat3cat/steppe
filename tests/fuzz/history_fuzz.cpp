// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "history_sequence.h"

#include <dlfcn.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>

namespace {
struct Workdir {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("supple-history-fuzz-" + std::to_string(::getpid()));
    ~Workdir() { std::filesystem::remove_all(path); }
};
}  // namespace

// libFuzzer reads the coverage counters of every library it has seen, so the fixture stays
// loaded after the engine lets go of it.
extern "C" int LLVMFuzzerInitialize(int*, char***) {
    if (!::dlopen(FIXTURE_CLAP_PATH, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE)) std::abort();
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > 512) return 0;
    static Workdir workdir;
    supple::engine::AppOptions options;
    options.workdir = workdir.path;
    options.pluginPath = {FIXTURE_CLAP_PATH};
    auto app = supple::engine::EngineApp::create(std::move(options));
    if (!app) std::abort();
    supple::cmd::Dispatcher bus(supple::engine::engineCommands(), **app);
    auto result = supple::test::historySequence(**app, bus, std::span(data, size));
    if (!result) std::abort();
    return 0;
}
