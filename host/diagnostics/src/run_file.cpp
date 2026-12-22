// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "run_file.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <system_error>
#include <utility>

#include "diagnostics_build.h"
#include "private_files.h"
#include "supple/product.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace supple::diagnostics::detail {

namespace fs = std::filesystem;
using diagctx::RunFile;
using diagctx::RunHeader;

namespace {

constexpr RunFile kNoFile = -1;

Error failure() {
    return Error("diagnostics.storage", "local diagnostic storage is unavailable", {},
                 "check permissions and free space in the app local data folder");
}

template <std::size_t N>
void put(char (&to)[N], std::string_view text) {
    std::memcpy(to, text.data(), text.size() < N ? text.size() : N);
}

// The header, and the crash region as zeros: its disk space is asked for now, not when the
// process fails.
bool writeStart(RunFile file, const RunHeader& header) {
    static constexpr char zeros[offsetof(diagctx::RunRecord, plugins) - sizeof(RunHeader)] = {};
    return diagctx::writeRun(file, 0, &header, sizeof(header)) &&
           diagctx::writeRun(file, sizeof(header), zeros, sizeof(zeros));
}

#if defined(_WIN32)
HANDLE handle(RunFile file) { return reinterpret_cast<HANDLE>(file); }
void closeFile(RunFile file) { CloseHandle(handle(file)); }
bool deleteOpen(RunFile file) {
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(handle(file), FileDispositionInfo, &disposition,
                                      sizeof(disposition)) != FALSE;
}
#else
int descriptor(RunFile file) { return static_cast<int>(file); }
void closeFile(RunFile file) { ::close(descriptor(file)); }
#endif

// The first `size` bytes, empty when they cannot be read.
std::string readStart(RunFile file, std::uintmax_t size) {
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::size_t at = 0;
    while (at < bytes.size()) {
#if defined(_WIN32)
        OVERLAPPED where{};
        where.Offset = static_cast<DWORD>(at);
        DWORD n = 0;
        if (!ReadFile(handle(file), bytes.data() + at, static_cast<DWORD>(bytes.size() - at), &n,
                      &where) ||
            n == 0)
            return {};
#else
        const auto n =
            ::pread(descriptor(file), bytes.data() + at, bytes.size() - at, static_cast<off_t>(at));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return {};
#endif
        at += static_cast<std::size_t>(n);
    }
    return bytes;
}

}  // namespace

std::unique_ptr<diagctx::RunRecord> recordIn(const std::string& bytes) {
    auto record = std::make_unique<diagctx::RunRecord>();
    if (bytes.size() < sizeof(record->header)) return nullptr;
    std::memcpy(record.get(), bytes.data(), std::min(bytes.size(), sizeof(*record)));
    if (std::memcmp(record->header.magic, diagctx::kRunMagic, sizeof(record->header.magic)) != 0)
        return nullptr;
    return record;
}

RunHeader runHeader(const std::string& incident, diagctx::RunRole role) {
    RunHeader header{};
    std::memcpy(header.magic, diagctx::kRunMagic, sizeof(header.magic));
    header.version = diagctx::kRunVersion;
    header.role = role;
    header.dirty = kDirty;
    put(header.incident, incident);
    put(header.buildVersion, product::kVersion);
    put(header.commit, kCommit);
#if defined(_WIN32)
    put(header.platform, "windows");
#elif defined(__APPLE__)
    put(header.platform, "macos");
#else
    put(header.platform, "linux");
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    put(header.architecture, "arm64");
#elif defined(__x86_64__) || defined(_M_X64)
    put(header.architecture, "x86_64");
#else
    put(header.architecture, "unknown");
#endif
    return header;
}

Result<OpenRun> OpenRun::create(const fs::path& root, diagctx::RunRole role) {
    auto incident = newIncident();
    if (!incident) return incident.error();
    return create(root, runHeader(*incident, role));
}

Result<OpenRun> OpenRun::create(const fs::path& root, const RunHeader& header) {
    std::string incident(header.incident, sizeof(header.incident));
    if (!isIncident(incident)) return failure();
    const fs::path path = root / (incident + ".run");
#if defined(_WIN32)
    // Others may read it. Whoever wants to take it asks to delete it, and that is refused while
    // this handle, or the copy a bridge has, is open.
    const RunFile file =
        createPrivateFile(path, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ);
    if (file == kNoFile) return failure();
    if (!writeStart(file, header)) {
        (void)deleteOpen(file);
        closeFile(file);
        return failure();
    }
#else
    // Locked before it has its name.
    const fs::path temporary = root / (".tmp-" + incident);
    const int fd =
        ::open(temporary.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return failure();
    const RunFile file = fd;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0 || !writeStart(file, header) ||
        ::rename(temporary.c_str(), path.c_str()) != 0) {
        (void)::unlink(temporary.c_str());
        closeFile(file);
        return failure();
    }
#endif
    return OpenRun(file, path, std::move(incident));
}

OpenRun::OpenRun(OpenRun&& other) noexcept
    : file_(std::exchange(other.file_, kNoFile)),
      path_(std::move(other.path_)),
      incident_(std::move(other.incident_)) {}

OpenRun::~OpenRun() {
    if (file_ != kNoFile) closeFile(file_);
}

std::unique_ptr<diagctx::RunRecord> OpenRun::record() const {
    std::error_code ec;
    const auto size = fs::file_size(path_, ec);
    if (ec) return nullptr;
    return recordIn(readStart(file_, std::min<std::uintmax_t>(size, sizeof(diagctx::RunRecord))));
}

void OpenRun::remove() {
    if (file_ == kNoFile) return;
#if defined(_WIN32)
    (void)deleteOpen(file_);
#else
    (void)::unlink(path_.c_str());
#endif
    closeFile(std::exchange(file_, kNoFile));
}

std::optional<EndedRun> EndedRun::take(const fs::path& path, Refused* why) {
    const auto refused = [&](Refused reason) {
        if (why) *why = reason;
        return std::nullopt;
    };
#if defined(_WIN32)
    HANDLE opened = CreateFileW(path.c_str(), GENERIC_READ | DELETE, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (opened == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return refused(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
                           ? Refused::Gone
                       : error == ERROR_SHARING_VIOLATION ? Refused::Live
                                                          : Refused::NotOurs);
    }
    EndedRun run(reinterpret_cast<RunFile>(opened), path);
    if (!ownedFile(run.file_)) return refused(Refused::NotOurs);
    // A build before 0.8 shares its marker and holds a lock on the first byte.
    OVERLAPPED first{};
    if (!LockFileEx(opened, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &first))
        return refused(Refused::Live);
    (void)UnlockFileEx(opened, 0, 1, 0, &first);
#else
    const int fd = ::open(path.c_str(), O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return refused(errno == ENOENT ? Refused::Gone : Refused::NotOurs);
    EndedRun run(fd, path);
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0)
        return refused(errno == EWOULDBLOCK ? Refused::Live : Refused::NotOurs);
    // Another reader may have made its report and removed it since it was opened.
    struct stat info{};
    if (::fstat(fd, &info) == 0 && info.st_nlink == 0) return refused(Refused::Gone);
    if (!ownedFile(run.file_)) return refused(Refused::NotOurs);
#endif
    return run;
}

EndedRun::EndedRun(EndedRun&& other) noexcept
    : file_(std::exchange(other.file_, kNoFile)), path_(std::move(other.path_)) {}

EndedRun::~EndedRun() {
    if (file_ != kNoFile) closeFile(file_);
}

std::string EndedRun::read() const {
    // ownedFile bounded its size, and nobody writes to it now.
    std::error_code ec;
    const auto size = fs::file_size(path_, ec);
    return ec ? std::string() : readStart(file_, size);
}

bool EndedRun::remove() {
#if defined(_WIN32)
    const bool removed = deleteOpen(file_);
#else
    const bool removed = ::unlink(path_.c_str()) == 0 || errno == ENOENT;
#endif
    if (removed) closeFile(std::exchange(file_, kNoFile));
    return removed;
}

}  // namespace supple::diagnostics::detail
