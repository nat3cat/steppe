// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/native_dialogs.h"

#include <SDL3/SDL.h>

#include <mutex>
#include <utility>

#include "supple/base/paths.h"
#include "supple/product.h"

namespace supple::gui {
namespace {

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// Where the dialog begins, as SDL wants it: a folder ends in a separator.
std::string startText(const NativeDialogs::Request& request) {
    if (request.start.empty()) return {};
    std::error_code ec;
    if (std::filesystem::is_directory(request.start, ec)) return utf8(request.start / "");
    if (request.kind != NativeDialogs::Request::Kind::Save) return {};
    const auto folder = request.start.parent_path();
    const bool usable = folder.empty() || std::filesystem::is_directory(folder, ec);
    return utf8(usable ? request.start : request.start.filename());
}

}  // namespace

// Shared with the dialogs still open, which can outlive the app's windows.
struct NativeDialogs::State {
    // Recursive: a post that runs the work at once comes back in here.
    std::recursive_mutex mutex;
    bool active = true;
    Post post;
    const Notices& notices;

    State(Post p, const Notices& n) : post(std::move(p)), notices(n) {}

    // Held while posting, so the app cannot go away under a system callback.
    static void deliver(const std::shared_ptr<State>& state, std::function<void()> work) {
        std::lock_guard lock(state->mutex);
        if (!state->active) return;
        state->post([state, work = std::move(work)] {
            // Destruction is on this thread too: no lock while `work` runs.
            if (std::unique_lock again(state->mutex); !state->active) return;
            work();
        });
    }
};

// What SDL reads until it answers: the filters' text included.
struct NativeDialogs::Pending {
    Answer answer;
    std::vector<Filter> filters;
    std::vector<SDL_DialogFileFilter> native;
    std::string start;
};

NativeDialogs::NativeDialogs(SDL_Window* window, Post post, const Notices& notices)
    : window_(window), state_(std::make_shared<State>(std::move(post), notices)) {}

NativeDialogs::~NativeDialogs() {
    std::lock_guard lock(state_->mutex);
    state_->active = false;
}

void NativeDialogs::answered(void* pending, const char* const* files, int) {
    const std::unique_ptr<Pending> p(static_cast<Pending*>(pending));
    if (!files) return p->answer(Error("dialog.native", SDL_GetError()));
    Paths paths;
    for (const char* const* f = files; *f; ++f)
        paths.emplace_back(std::u8string_view(reinterpret_cast<const char8_t*>(*f)));
    p->answer(std::move(paths));
}

void NativeDialogs::show(Request request, std::function<void(Paths)> done) {
    auto answer = [state = state_, done = std::move(done)](Result<Paths> paths) {
        if (paths && paths->empty()) return;  // cancelled
        State::deliver(state, [state, done, paths = std::move(paths)] {
            if (paths)
                done(*paths);
            else
                state->notices.error(paths.error(), "The file dialog could not be shown");
        });
    };
    if (onShow) return onShow(request, std::move(answer));
    auto pending = std::make_unique<Pending>();
    pending->answer = std::move(answer);
    pending->start = startText(request);
    pending->filters = std::move(request.filters);
    for (const Filter& f : pending->filters)
        pending->native.push_back({f.name.c_str(), f.extensions.c_str()});
    pending->native.push_back({"All files", "*"});
    const char* const start = pending->start.empty() ? nullptr : pending->start.c_str();
    const SDL_DialogFileFilter* const filters = pending->native.data();
    const int count = static_cast<int>(pending->native.size());
    void* const user = pending.release();  // answered() takes it
    switch (request.kind) {
        case Request::Kind::Open:
        case Request::Kind::OpenSeveral:
            return SDL_ShowOpenFileDialog(answered, user, window_, filters, count, start,
                                          request.kind == Request::Kind::OpenSeveral);
        case Request::Kind::Save:
            return SDL_ShowSaveFileDialog(answered, user, window_, filters, count, start);
        case Request::Kind::Folder:
            return SDL_ShowOpenFolderDialog(answered, user, window_, start, false);
    }
}

void NativeDialogs::reveal(const std::filesystem::path& folder) {
    if (onReveal) return onReveal(folder);
    const auto generic = folder.generic_u8string();
    const std::string url = fileUrl(std::string(generic.begin(), generic.end()));
    if (!SDL_OpenURL(url.c_str()))
        state_->notices.error("The folder could not be shown: " + std::string(SDL_GetError()));
}

std::filesystem::path mediaHome() {
    const auto home = paths::home();
    if (home.empty()) return {};
    return home / "Documents" / (std::string(product::kSlug) + "-media");
}

std::string fileUrl(std::string_view path) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out = "file://";
    std::size_t from = 0;
    const auto drive = [&](std::string_view p) {
        return p.size() >= 2 && p[1] == ':' &&
               ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'));
    };
    if (path.starts_with("//")) {  // UNC: the server is the URL's host
        from = 2;
    } else if (drive(path)) {
        out += '/';
        out += path.substr(0, 2);  // "C:"
        from = 2;
    }
    for (std::size_t i = from; i < path.size(); ++i) {
        const auto c = static_cast<unsigned char>(path[i]);
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~' ||
                           c == '/';
        if (plain) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

}  // namespace supple::gui
