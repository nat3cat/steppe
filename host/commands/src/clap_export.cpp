// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "clap_export.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <optional>
#include <system_error>
#include <utility>

#include "supple/base/files.h"
#include "supple/json/json.h"
#include "supple/script_export.hpp"
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include "supple/host/child_process.h"
#endif

namespace supple::dsp_commands::binary_export {

namespace {
// A plugin's name as a file name: what file systems refuse becomes '-'.
std::string fileName(std::string_view name, std::string_view fallback) {
    std::string out;
    for (const char c : name) {
        const bool bad = static_cast<unsigned char>(c) < 0x20 || c == '/' || c == '\\' ||
                         c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
                         c == '|';
        out += bad ? '-' : c;
    }
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    return out.empty() ? std::string(fallback) : out;
}

// The notices to ship with an export of `module`: the player's
// <stem>-LICENSE.txt and <stem>-NOTICES.txt as one text, or, when `module` is
// itself an export, the <stem>-NOTICES.txt that already is that text.
std::optional<std::string> playerNotices(const fs::path& module, bool fromExport) {
    const fs::path dir = module.parent_path();
    const fs::path stem = module.stem();
    auto noticePath = dir / fs::path(stem).concat("-NOTICES.txt");
    auto licensePath = dir / fs::path(stem).concat("-LICENSE.txt");
#if defined(__APPLE__)
    // Installed bundles carry their own notices. A standalone export
    // still needs its combined sidecar, including the author's notice.
    if (!fromExport) {
        const auto resources = module / "Contents/Resources";
        noticePath = resources / "NOTICES.txt";
        licensePath = resources / "LICENSE.txt";
    }
#endif
    auto notices = readTextFile(noticePath, std::size_t(4) << 20);
    if (!notices) return std::nullopt;
    if (fromExport) return std::move(*notices);
    auto license = readTextFile(licensePath, std::size_t(1) << 20);
    if (!license) return std::nullopt;
#if defined(__APPLE__)
    return "This plugin is a copy of the script player with a DSP script embedded. The script "
#else
    return "This plugin is a copy of the script player with a DSP script appended. The script "
#endif
           "is its author's. The player's license and the notices of the software it includes "
           "follow.\n\n"
           "==============================================================================\n" +
           *license + "\n" + *notices;
}

// Respect CFBundleExecutable rather than guessing from the renamed bundle.
Result<fs::path> moduleFile(const fs::path& module) {
#if defined(__APPLE__)
    std::error_code ec;
    if (fs::is_directory(module, ec)) {
        const auto name = pathToUtf8(module);
        auto url = CFURLCreateFromFileSystemRepresentation(
            nullptr, reinterpret_cast<const UInt8*>(name.data()), static_cast<CFIndex>(name.size()),
            true);
        auto bundle = url ? CFBundleCreate(nullptr, url) : nullptr;
        auto executable = bundle ? CFBundleCopyExecutableURL(bundle) : nullptr;
        UInt8 buffer[32768];
        const bool ok =
            executable && CFURLGetFileSystemRepresentation(executable, true, buffer,
                                                           static_cast<CFIndex>(sizeof buffer));
        fs::path file;
        if (ok) file = pathFromUtf8(reinterpret_cast<const char*>(buffer));
        if (executable) CFRelease(executable);
        if (bundle) CFRelease(bundle);
        if (url) CFRelease(url);
        if (!ok)
            return Error("dsp.player", "the player bundle has no executable", "/script",
                         "restore Contents/Info.plist and its CFBundleExecutable");
        return file;
    }
#endif
    return module;
}
}  // namespace

#if defined(__APPLE__)
Result<std::int64_t> writeBundle(const fs::path& module, const fs::path& file,
                                 std::string_view payload) {
    std::error_code ec;
    if (!fs::is_directory(module, ec))
        return Error("dsp.player", "macOS player exports require a CLAP bundle", "/script",
                     "restore the script player's complete .clap bundle");
    fs::create_directories(file.parent_path(), ec);
    auto failure = [&](std::string action) {
        return Error("dsp.path", std::move(action) + ": " + ec.message(), "/folder",
                     "choose a writable export folder");
    };
    if (ec) return failure("cannot create export folder");
    struct Temporary {
        fs::path folder;
        bool owned = false;
        bool preserve = false;
        ~Temporary() {
            std::error_code ignored;
            if (owned && !preserve) fs::remove_all(folder, ignored);
        }
    } temporary;
    static std::atomic<unsigned> serial{0};
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        temporary.folder = file.parent_path() / (".script-export-" + std::to_string(stamp) + "-" +
                                                 std::to_string(serial.fetch_add(1)));
        if (fs::create_directory(temporary.folder, ec)) {
            temporary.owned = true;
            break;
        }
        if (ec) return failure("cannot stage export");
        temporary.folder.clear();
    }
    if (temporary.folder.empty())
        return Error("dsp.path", "cannot reserve an export staging folder", "/folder",
                     "retry exporting to a writable folder");
    const fs::path staged = temporary.folder / file.filename();
    const auto source = fs::canonical(module, ec);
    if (ec) return failure("cannot resolve player bundle");
    fs::copy(source, staged, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) return failure("cannot copy player bundle");
    const auto stagedRoot = fs::canonical(staged, ec);
    if (ec) return failure("cannot resolve staged bundle");
    for (fs::recursive_directory_iterator it(staged, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_symlink(ec)) continue;
        const auto target = fs::canonical(it->path(), ec);
        if (ec) break;
        const auto relative = target.lexically_relative(stagedRoot);
        if (relative.empty() || *relative.begin() == "..")
            return Error("dsp.player", "the player bundle has a link outside its contents",
                         "/script", "restore a self-contained player bundle before exporting");
    }
    if (ec) return failure("cannot inspect bundle links");
    SUPPLE_TRY(writeFileAtomic(staged / "Contents/Resources" / scriptc::kExportResource, payload));

    // Sign the entire copied bundle after adding its resource. Never append to
    // the Mach-O: arm64 checks its signature before the player can read anything.
    const std::string arguments[] = {"--force", "--sign", "-", "--timestamp=none",
                                     pathToUtf8(staged)};
    auto signer = host::ChildProcess::spawn("/usr/bin/codesign", arguments);
    if (!signer)
        return Error("dsp.sign", "cannot start /usr/bin/codesign", "/folder",
                     "restore the system codesign tool, or use format source");
    auto signedBundle =
        (*signer)->collect(std::chrono::steady_clock::now() + std::chrono::seconds(30), 65536);
    if (!signedBundle || signedBundle->crashed || signedBundle->exitCode != 0)
        return Error("dsp.sign", "ad-hoc signing the exported bundle failed", "/folder",
                     "check /usr/bin/codesign --force --sign - on a copy of the player; "
                     "restore the player bundle or use format source");

    std::int64_t bytes = 0;
    for (fs::recursive_directory_iterator it(staged, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) bytes += static_cast<std::int64_t>(it->file_size(ec));
    }
    if (ec) return failure("cannot measure exported bundle");
    const fs::path previous = temporary.folder / "previous";
    const bool replacing = fs::exists(file, ec);
    if (ec) return failure("cannot inspect export destination");
    if (replacing) {
        fs::rename(file, previous, ec);
        if (ec) return failure("cannot replace previous export");
    }
    fs::rename(staged, file, ec);
    if (ec) {
        const auto publishError = failure("cannot publish exported bundle");
        if (replacing) {
            std::error_code restore;
            fs::rename(previous, file, restore);
            if (restore) {
                temporary.preserve = true;
                return Error("dsp.path", "cannot publish export or restore its previous bundle",
                             "/folder", "recover the previous export from " + pathToUtf8(previous));
            }
        }
        return publishError;
    }
    return bytes;
}
#endif

Result<Exported> writeClap(const fs::path& player, const std::string& id, const fs::path& folder,
                           const std::string& name, const std::string& script,
                           const std::string& source) {
    auto binary = moduleFile(player);
    if (!binary) return std::move(binary).error();
    auto module = readTextFile(*binary);
    if (!module) return std::move(module).error();
    // An export of an export starts again from the player, which keeps
    // its mark in its file.
    const std::string_view original = scriptc::exportPlayer(*module);
    if (original.find(scriptc::kPlayerMark) == std::string_view::npos)
        return Error("dsp.player",
                     id + " belongs to " + pathToUtf8(player) + ", which is not the script player",
                     "/script", "give the script an id no other plugin has");
#if defined(__APPLE__)
    std::error_code ignored;
    const bool fromExport =
        fs::exists(player / "Contents/Resources" / scriptc::kExportResource, ignored);
#else
    const bool fromExport = original.size() != module->size();
#endif
    auto notices = playerNotices(player, fromExport);
    if (!notices)
        return Error("dsp.notices", "cannot read the licenses for " + pathToUtf8(player), "/script",
                     "restore the player with its license and notices. "
                     "An existing export needs its -NOTICES.txt file");

    const std::string payload = json::writeCompact(json::Value::object(
        {{"schema", std::string(scriptc::kExportSchema)}, {"name", script}, {"source", source}}));
    Exported out;
    out.file = folder / pathFromUtf8(fileName(name, script) + ".clap");
#if defined(__APPLE__)
    auto written = writeBundle(player, out.file, payload);
    if (!written) return std::move(written).error();
    out.bytes = *written;
#else
    std::string bytes(original);
    bytes += scriptc::exportTrailer(payload);
    SUPPLE_TRY(writeFileAtomic(out.file, bytes));
    std::error_code ec;
    fs::permissions(out.file,
                    fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                    fs::perm_options::add, ec);
    out.bytes = static_cast<std::int64_t>(bytes.size());
#endif
    out.notices = folder / fs::path(out.file.stem()).concat("-NOTICES.txt");
    SUPPLE_TRY(writeFileAtomic(out.notices, *notices));
    return out;
}

}  // namespace supple::dsp_commands::binary_export
