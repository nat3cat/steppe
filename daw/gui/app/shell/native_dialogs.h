// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The system's file dialogs and file manager (SDL3: the desktop portal or a
// native dialog). A dialog answers later, from whichever thread the system
// uses: the UI thread never waits for one, and an answer that arrives once
// this object is gone is dropped.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "shell/ui_commands.h"

struct SDL_Window;

namespace supple::gui {

class NativeDialogs {
  public:
    using Paths = std::vector<std::filesystem::path>;
    // Queues work for the UI thread; callable from any thread.
    using Post = std::function<void(std::function<void()>)>;
    struct Filter {
        std::string name, extensions;  // "Audio", "wav;flac;mp3"
    };
    struct Request {
        enum class Kind { Open, OpenSeveral, Save, Folder } kind = Kind::Open;
        std::vector<Filter> filters{};  // "All files" is offered as well
        // The folder to begin in, or for Save the suggested file. A folder
        // that does not exist is left out.
        std::filesystem::path start{};
    };

    NativeDialogs(SDL_Window* window, Post post, const Notices& notices);
    ~NativeDialogs();
    NativeDialogs(const NativeDialogs&) = delete;
    NativeDialogs& operator=(const NativeDialogs&) = delete;

    // `done` runs on the UI thread with at least one path; not at all when the
    // dialog is cancelled. One the system cannot show is a notice.
    void show(Request request, std::function<void(Paths)> done);
    // Shows a folder in the file manager.
    void reveal(const std::filesystem::path& folder);

    // Stand-ins for the system in tests. `answer` takes what the system's
    // callback would get: the chosen paths, none (cancelled) or why there is
    // no dialog.
    using Answer = std::function<void(Result<Paths>)>;
    std::function<void(const Request&, Answer answer)> onShow;
    std::function<void(const std::filesystem::path&)> onReveal;

  private:
    struct State;
    struct Pending;
    static void answered(void* pending, const char* const* files, int filter);
    SDL_Window* window_;
    std::shared_ptr<State> state_;
};

// Where projects, renders and exports go unless the user picks another folder:
// ~/Documents/<slug>-media (empty without HOME).
std::filesystem::path mediaHome();

// A file URL for a path in generic form (forward slashes): "file:///home/a"
// on POSIX, "file:///C:/Users/a" for a drive path, "file://server/share/a"
// for a UNC path. Every byte but unreserved characters and "/" (the drive's
// colon too) is percent-encoded, UTF-8 included.
std::string fileUrl(std::string_view genericPath);

}  // namespace supple::gui
