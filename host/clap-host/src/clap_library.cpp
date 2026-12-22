// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "clap_library.h"

#include <condition_variable>
#include <map>
#include <mutex>

#include "platform.h"

namespace supple::host {

namespace fs = std::filesystem;

// Every library from its opening until its unloading has finished, by path.
struct Library::Loaded {
    std::mutex mutex;
    std::condition_variable closed;
    std::map<std::string, std::weak_ptr<Library>> libraries;
    static Loaded& get() {
        // Never destroyed: an instance in static storage may be the last to go.
        static Loaded& loaded = *new Loaded;
        return loaded;
    }
};

Result<std::shared_ptr<Library>> Library::open(const fs::path& path) {
    Loaded& loaded = Loaded::get();
    std::unique_lock lock(loaded.mutex);
    std::error_code ec;
    const auto canonical = fs::weakly_canonical(path, ec);
    if (ec)
        return Error("host.load", "cannot resolve " + path.string() + ": " + ec.message(), {},
                     "check the plugin path and its symlinks");
    const std::string key = platform::pathText(canonical);
    // One whose last instance is going away on another thread is let finish:
    // clap_entry.init never runs beside, or before, that deinit.
    for (auto it = loaded.libraries.find(key); it != loaded.libraries.end();
         it = loaded.libraries.find(key)) {
        if (auto existing = it->second.lock()) return existing;
        loaded.closed.wait(lock);
    }

    // Loading runs the plug-in's own code (static initializers, clap_entry.init).
    LibraryCell cell;
    diagctx::MainScope opening(cell.id(), diagctx::Entry::LibraryOpen);
    auto opened = platform::openLibrary(canonical);
    if (!opened) return opened.error();
    void* handle = *opened;
    auto* entry = static_cast<const clap_plugin_entry_t*>(platform::symbol(handle, "clap_entry"));
    if (!entry) {
        platform::closeLibrary(handle);
        return Error("host.load", key + " has no clap_entry symbol", {},
                     "this is not a CLAP plugin");
    }
    if (!clap_version_is_compatible(entry->clap_version)) {
        platform::closeLibrary(handle);
        return Error("host.load", key + " uses an incompatible CLAP version");
    }
    if (!entry->init(key.c_str())) {
        platform::closeLibrary(handle);
        return Error("host.load", key + ": clap_entry.init failed");
    }
    auto* factory =
        static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory) {
        entry->deinit();
        platform::closeLibrary(handle);
        return Error("host.load", key + " provides no plugin factory");
    }
    // An address in the plug-in's own code, so a crash record can say which module this is.
    const auto image = reinterpret_cast<std::uintptr_t>(entry->init);
    cell.opened(image);
    auto lib =
        std::shared_ptr<Library>(new Library(std::move(cell), handle, entry, factory, key, image));
    loaded.libraries.emplace(key, lib);
    return lib;
}

Library::~Library() {
    diagctx::MainScope closing(cell_.id(), diagctx::Entry::LibraryClose);
    entry_->deinit();
    platform::closeLibrary(handle_);
    Loaded& loaded = Loaded::get();
    {
        std::lock_guard lock(loaded.mutex);
        loaded.libraries.erase(path_);
    }
    loaded.closed.notify_all();
}

}  // namespace supple::host
