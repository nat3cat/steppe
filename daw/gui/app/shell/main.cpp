// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// <slug>: the app with a window (docs/specs/gui.md; the command line is in
// options.h).
#include <SDL3/SDL.h>
#if defined(_WIN32)
#include <SDL3/SDL_main.h>
#include <windows.h>
#endif

#include <cstdio>
#include <utility>

#include "shell/application.h"
#include "supple/diagnostics/frontend.h"

namespace {

int runApp(int argc, char** argv) {
    using namespace supple::gui;
    auto options = parseOptions(argc, argv);
    if (!options) {
        std::fputs(usageText().c_str(), stderr);
        return 2;
    }
    auto app = Application::create(std::move(*options));
    if (!app) {
        std::fprintf(stderr, "%s\n", app.error().toString().c_str());
        return 1;
    }
    return (*app)->run();
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    // Preserve redirected handles from CTest/pipes. Only reopen streams with
    // no inherited handle when launched from a terminal without redirection.
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* stream = nullptr;
        if (_fileno(stdout) < 0 && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_CHAR)
            (void)freopen_s(&stream, "CONOUT$", "w", stdout);
        if (_fileno(stderr) < 0 && GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_CHAR)
            (void)freopen_s(&stream, "CONOUT$", "w", stderr);
    }
#endif
    return supple::diagnostics::runFrontend(argc, argv, supple::diagnostics::Role::Gui, runApp);
}
