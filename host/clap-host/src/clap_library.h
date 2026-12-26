// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One loaded .clap binary, shared by every instance created from it.
#pragma once

#include <clap/clap.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "supple/base/result.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"

namespace supple::host {

// A library's cell in the execution table (supple/diagctx/table.h): claimed while the library is
// opened, kept for as long as it stays loaded, given back after the library is gone.
class LibraryCell {
  public:
    LibraryCell() : id_(diagctx::acquireCell()) {
        diagctx::announce(id_, diagctx::InstanceKind::ClapLibrary, diagctx::InstanceOrigin::Foreign,
                          diagctx::InstanceMode::InProcess, diagctx::InstanceState::Loading, 0, {});
    }
    LibraryCell(LibraryCell&& other) noexcept : id_(std::exchange(other.id_, diagctx::kNoCell)) {}
    LibraryCell(const LibraryCell&) = delete;
    LibraryCell& operator=(const LibraryCell&) = delete;
    LibraryCell& operator=(LibraryCell&&) = delete;
    ~LibraryCell() {
        diagctx::announceRemove(id_);
        diagctx::releaseCell(id_);
    }
    std::uint32_t id() const noexcept { return id_; }
    // The library is open: `image` is an address inside its binary (inventory.h).
    void opened(std::uint64_t image) const noexcept {
        diagctx::announce(id_, diagctx::InstanceKind::ClapLibrary, diagctx::InstanceOrigin::Foreign,
                          diagctx::InstanceMode::InProcess, diagctx::InstanceState::Active, image,
                          {});
    }

  private:
    std::uint32_t id_;
};

class Library {
  public:
    // The library at `path`, opened now unless an instance already holds it.
    static Result<std::shared_ptr<Library>> open(const std::filesystem::path& path);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    const clap_plugin_factory_t* factory() const { return factory_; }
    // Another of its factories; null when it has none of that name.
    const void* factory(const char* id) const { return entry_->get_factory(id); }
    const std::string& path() const { return path_; }
    // An address in the plug-in's own code, for the crash record (inventory.h).
    std::uint64_t image() const { return image_; }

  private:
    struct Loaded;
    Library(LibraryCell cell, void* h, const clap_plugin_entry_t* e, const clap_plugin_factory_t* f,
            std::string p, std::uint64_t image)
        : cell_(std::move(cell)),
          handle_(h),
          entry_(e),
          factory_(f),
          path_(std::move(p)),
          image_(image) {}
    LibraryCell cell_;  // first: given back last
    void* handle_;
    const clap_plugin_entry_t* entry_;
    const clap_plugin_factory_t* factory_;
    std::string path_;
    std::uint64_t image_;
};

}  // namespace supple::host
