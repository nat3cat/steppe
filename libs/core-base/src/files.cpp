// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/base/files.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#endif
#if defined(__APPLE__)
#include <stdio.h>  // renamex_np
#include <sys/clonefile.h>
#endif
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

namespace supple {

namespace fs = std::filesystem;
namespace {
// Readers permit delete sharing, which an atomic replacement needs on Windows.
Result<std::vector<std::uint8_t>> readWhole(const fs::path& path, std::size_t maxBytes,
                                            bool regularOnly) {
    const auto name = pathToUtf8(path);
    const auto openError = [&] {
        return Error("file.open", "cannot open " + name, {}, "check the path");
    };
    const auto readError = [&](const char* what) {
        return Error("file.read", what + name, {}, "check that the file is readable");
    };
    const auto tooLarge = [&] {
        return Error("file.too_large",
                     name + " is larger than " + std::to_string(maxBytes) + " bytes");
    };
    const auto notRegular = [&] {
        return Error("file.not_regular", name + " is not a regular file", {},
                     "name an ordinary file");
    };
    if (regularOnly) {
        std::error_code ec;
        const auto type = fs::status(path, ec).type();
        if (type == fs::file_type::not_found) return openError();
        if (type != fs::file_type::none && type != fs::file_type::regular) return notRegular();
    }
#ifdef _WIN32
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return openError();
    const auto close = [](void* handle) { ::CloseHandle(handle); };
    const std::unique_ptr<void, decltype(close)> owner(file, close);
    if (regularOnly && ::GetFileType(file) != FILE_TYPE_DISK) return notRegular();
    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(file, &size) || size.QuadPart < 0) return readError("cannot read ");
    if (static_cast<std::uint64_t>(size.QuadPart) > maxBytes) return tooLarge();
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size.QuadPart));
    for (std::size_t at = 0; at < bytes.size();) {
        DWORD read = 0;
        const DWORD count = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - at, 1 << 20));
        if (!::ReadFile(file, bytes.data() + at, count, &read, nullptr) || read == 0)
            return readError("short read from ");
        at += read;
    }
#else
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | (regularOnly ? O_NONBLOCK : 0));
    if (file < 0) return openError();
    struct Close {
        int fd;
        ~Close() { ::close(fd); }
    } closer{file};
    struct stat info{};
    if (::fstat(file, &info) != 0) return readError("cannot read ");
    if (regularOnly && !S_ISREG(info.st_mode)) return notRegular();
    // An empty folder is 0 bytes long on btrfs, so no read below would refuse it.
    if (S_ISDIR(info.st_mode)) return readError("cannot read ");
    const off_t size = ::lseek(file, 0, SEEK_END);
    if (size < 0 || ::lseek(file, 0, SEEK_SET) != 0) return readError("cannot read ");
    if (static_cast<std::uint64_t>(size) > maxBytes) return tooLarge();
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    // macOS refuses to read more than 2 GiB at once.
    constexpr std::size_t kAtOnce = std::size_t{1} << 30;
    for (std::size_t at = 0; at < bytes.size();) {
        const ssize_t got = ::read(file, bytes.data() + at, std::min(bytes.size() - at, kAtOnce));
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return readError("short read from ");
        at += static_cast<std::size_t>(got);
    }
#endif
    return bytes;
}

// What `read` returns, or an error where the memory for it is refused.
template <class Read>
auto whereItFits(const fs::path& path, Read read) -> decltype(read()) {
    try {
        return read();
    } catch (const std::bad_alloc&) {
        return Error("file.too_large", pathToUtf8(path) + " does not fit in memory", {},
                     "close other programs, then retry");
    }
}
}  // namespace

Result<std::vector<std::uint8_t>> readFile(const fs::path& path, std::size_t maxBytes) {
    return whereItFits(path, [&] { return readWhole(path, maxBytes, false); });
}

Result<std::vector<std::uint8_t>> readRegularFile(const fs::path& path, std::size_t maxBytes) {
    return whereItFits(path, [&] { return readWhole(path, maxBytes, true); });
}

Result<std::string> readTextFile(const fs::path& path, std::size_t maxBytes) {
    return whereItFits(path, [&]() -> Result<std::string> {
        auto bytes = readWhole(path, maxBytes, false);
        if (!bytes) return std::move(bytes).error();
        return std::string(bytes->begin(), bytes->end());
    });
}

std::FILE* openRegular(const fs::path& path, FileOpen how, std::error_code& error) {
    const bool create = how == FileOpen::Create || how == FileOpen::Append;
    const bool read = how == FileOpen::Read || how == FileOpen::ReadLinked;
    const bool follow = how == FileOpen::ReadLinked;
    const char* mode = read ? "rb" : how == FileOpen::Append ? "ab" : "r+b";
    error.clear();
#ifdef _WIN32
    const auto refuse = [&](DWORD code) {
        error = std::error_code(static_cast<int>(code), std::system_category());
        return nullptr;
    };
    const DWORD access = read                      ? GENERIC_READ
                         : how == FileOpen::Append ? GENERIC_WRITE
                                                   : GENERIC_READ | GENERIC_WRITE;
    const HANDLE handle =
        ::CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      nullptr, create ? CREATE_NEW : OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr);
    if (handle == INVALID_HANDLE_VALUE) return refuse(::GetLastError());
    const DWORD refused = FILE_ATTRIBUTE_DIRECTORY | (follow ? 0 : FILE_ATTRIBUTE_REPARSE_POINT);
    BY_HANDLE_FILE_INFORMATION info{};
    if (::GetFileType(handle) != FILE_TYPE_DISK || !::GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & refused)) {
        ::CloseHandle(handle);
        return refuse(ERROR_BAD_FILE_TYPE);
    }
    const int flags = read ? _O_RDONLY : how == FileOpen::Append ? _O_WRONLY | _O_APPEND : _O_RDWR;
    const int fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | flags);
    if (fd < 0) {
        error = std::error_code(errno, std::generic_category());
        ::CloseHandle(handle);
        return nullptr;
    }
    std::FILE* stream = ::_fdopen(fd, mode);
    if (!stream) {
        error = std::error_code(errno, std::generic_category());
        ::_close(fd);
    }
#else
    const auto refuse = [&](int code) {
        error = std::error_code(code, std::generic_category());
        return nullptr;
    };
    // Opening a device can act on it, so what is there now is checked first;
    // what replaces it meanwhile is opened without waiting, then refused.
    struct stat info{};
    if (!create && (follow ? ::stat(path.c_str(), &info) : ::lstat(path.c_str(), &info)) == 0 &&
        !S_ISREG(info.st_mode))
        return refuse(EINVAL);
    const int access = read ? O_RDONLY : how == FileOpen::Append ? O_WRONLY | O_APPEND : O_RDWR;
    const int fd = ::open(path.c_str(),
                          access | (create ? O_CREAT | O_EXCL : 0) | (follow ? 0 : O_NOFOLLOW) |
                              O_NONBLOCK | O_CLOEXEC,
                          0644);
    if (fd < 0) return refuse(errno);
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK) != 0) {
        ::close(fd);
        return refuse(EINVAL);
    }
    std::FILE* stream = ::fdopen(fd, mode);
    if (!stream) {
        refuse(errno);
        ::close(fd);
    }
#endif
    return stream;
}

std::FILE* openScratch(const fs::path& folder, std::error_code& error) {
    const fs::path path = folder / (".scratch-" + uniqueFileTag());
#ifdef _WIN32
    error.clear();
    const HANDLE handle =
        ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                      FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
        return nullptr;
    }
    const int fd = ::_open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_RDWR);
    std::FILE* stream = fd < 0 ? nullptr : ::_fdopen(fd, "r+b");
    if (!stream) {
        error = std::error_code(errno, std::generic_category());
        if (fd < 0)
            ::CloseHandle(handle);
        else
            ::_close(fd);
    }
    return stream;
#else
    std::FILE* stream = openRegular(path, FileOpen::Create, error);
    // The open file lives on without its name.
    if (stream) ::unlink(path.c_str());
    return stream;
#endif
}

std::string uniqueFileTag() {
    static std::atomic<std::uint64_t> counter{0};
#ifdef _WIN32
    const auto process = ::GetCurrentProcessId();
#else
    const auto process = ::getpid();
#endif
    return std::to_string(process) + "-" + std::to_string(counter.fetch_add(1));
}

namespace {
class IdentityText {
  public:
    template <class T>
    void add(T value) {
        text_ += ":" + std::to_string(value);
    }
    std::string text() const { return text_; }

  private:
    std::string text_ = "file";
};
#ifdef _WIN32
std::optional<std::string> identityOf(HANDLE file, bool withChange) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    if (!::GetFileInformationByHandle(file, &info) ||
        (withChange && !::GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic))))
        return std::nullopt;
    const auto combine = [](DWORD high, DWORD low) { return (std::uint64_t{high} << 32) | low; };
    IdentityText out;
    out.add(info.dwVolumeSerialNumber);
    out.add(combine(info.nFileIndexHigh, info.nFileIndexLow));
    out.add(combine(info.nFileSizeHigh, info.nFileSizeLow));
    out.add(combine(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime));
    if (withChange) out.add(basic.ChangeTime.QuadPart);
    return out.text();
}
#else
std::string identityOf(const struct stat& info, bool withChange) {
#if defined(__APPLE__)
    const auto modified = info.st_mtimespec, changed = info.st_ctimespec;
#else
    const auto modified = info.st_mtim, changed = info.st_ctim;
#endif
    IdentityText out;
    out.add(info.st_dev);
    out.add(info.st_ino);
    out.add(info.st_size);
    out.add(modified.tv_sec);
    out.add(modified.tv_nsec);
    if (withChange) {
        out.add(changed.tv_sec);
        out.add(changed.tv_nsec);
    }
    return out.text();
}
#endif
}  // namespace

std::optional<std::string> fileIdentity(const fs::path& path, bool withChange) {
#ifdef _WIN32
    const HANDLE file = ::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return std::nullopt;
    auto out = identityOf(file, withChange);
    ::CloseHandle(file);
    return out;
#else
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0) return std::nullopt;
    return identityOf(info, withChange);
#endif
}

std::optional<std::string> fileIdentity(std::FILE* stream, bool withChange) {
#ifdef _WIN32
    const auto file = reinterpret_cast<HANDLE>(::_get_osfhandle(::_fileno(stream)));
    if (file == INVALID_HANDLE_VALUE) return std::nullopt;
    return identityOf(file, withChange);
#else
    struct stat info{};
    if (::fstat(::fileno(stream), &info) != 0) return std::nullopt;
    return identityOf(info, withChange);
#endif
}

bool seekStream(std::FILE* stream, std::int64_t offset, int origin) {
#if defined(_WIN32)
    return ::_fseeki64(stream, offset, origin) == 0;
#else
    return ::fseeko(stream, static_cast<off_t>(offset), origin) == 0;
#endif
}
std::int64_t streamPosition(std::FILE* stream) {
#if defined(_WIN32)
    return ::_ftelli64(stream);
#else
    return ::ftello(stream);
#endif
}
std::int64_t streamSize(std::FILE* stream) {
#if defined(_WIN32)
    return ::_filelengthi64(::_fileno(stream));
#else
    struct stat info{};
    return ::fstat(::fileno(stream), &info) == 0 ? info.st_size : -1;
#endif
}

#ifdef _WIN32
namespace {
constexpr DWORD kRetryBudgetMs = 1000;
constexpr DWORD kFirstDelayMs = 2;
constexpr DWORD kMaxDelayMs = 64;

// Sharing and lock violations mean another handle is open. Access denied is
// ambiguous (permissions, a read-only file, a directory in the way), so it
// counts only for an existing regular file.
bool isBusyCode(const fs::path& target, DWORD code) {
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION ||
        code == ERROR_USER_MAPPED_FILE || code == ERROR_DELETE_PENDING)
        return true;
    if (code != ERROR_ACCESS_DENIED) return false;
    std::error_code ec;
    return fs::is_regular_file(target, ec);
}
}  // namespace

bool retryWhileFileBusy(const fs::path& target, const std::function<bool()>& attempt,
                        unsigned long& winError) {
    const ULONGLONG start = ::GetTickCount64();
    DWORD delay = kFirstDelayMs;
    for (;;) {
        if (attempt()) {
            winError = 0;
            return true;
        }
        winError = ::GetLastError();
        if (!isBusyCode(target, static_cast<DWORD>(winError))) return false;
        const ULONGLONG elapsed = ::GetTickCount64() - start;
        if (elapsed >= kRetryBudgetMs) return false;
        ::Sleep(static_cast<DWORD>(std::min<ULONGLONG>(delay, kRetryBudgetMs - elapsed)));
        delay = std::min(delay * 2, kMaxDelayMs);
    }
}
#endif

namespace {
std::function<bool(const fs::path&)>& syncHook() {
    static std::function<bool(const fs::path&)> hook;
    return hook;
}
bool syncAllowed(const fs::path& path) { return !syncHook() || syncHook()(path); }
std::function<bool(const fs::path&, bool)>& durabilityHook() {
    static std::function<bool(const fs::path&, bool)> hook;
    return hook;
}
bool durabilityAllowed(const fs::path& path, bool directory) {
    return !durabilityHook() || durabilityHook()(path, directory);
}
bool gPlainRenames = false;
std::function<std::error_code(const fs::path&)>& folderHook() {
    static std::function<std::error_code(const fs::path&)> hook;
    return hook;
}
}  // namespace

void setFileSyncHookForTesting(std::function<bool(const fs::path&)> hook) {
    syncHook() = std::move(hook);
}
void setDurabilityHookForTesting(std::function<bool(const fs::path&, bool)> hook) {
    durabilityHook() = std::move(hook);
}
void setPlainRenamesForTesting(bool plain) { gPlainRenames = plain; }
void setFolderHookForTesting(std::function<std::error_code(const fs::path&)> hook) {
    folderHook() = std::move(hook);
}

namespace {
#ifndef _WIN32
bool syncDescriptor(int fd) {
#if defined(__APPLE__)
    if (::fcntl(fd, F_FULLFSYNC) == 0) return true;
    if (errno != EINVAL && errno != ENOTSUP && errno != ENOTTY) return false;
#endif
    return ::fsync(fd) == 0;
}
#endif
Error syncError(const fs::path& path, bool directory, const std::string& reason) {
    return Error(directory ? "file.sync_directory" : "file.sync",
                 "cannot sync " + pathToUtf8(path) + ": " + reason, pathToUtf8(path),
                 "check free space, permissions and storage health; keep the original media");
}
}  // namespace

bool syncFileStream(std::FILE* stream) {
    if (!stream || std::fflush(stream) != 0) return false;
#ifdef _WIN32
    return ::FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream)))) != 0;
#else
    return syncDescriptor(::fileno(stream));
#endif
}

Status syncFile(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        return syncError(path, false, ec ? ec.message() : "not a regular file");
    if (!durabilityAllowed(path, false)) return syncError(path, false, "injected sync failure");
#ifdef _WIN32
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return syncError(path, false, std::system_category().message(::GetLastError()));
    const bool synced = ::FlushFileBuffers(file) != 0;
    const auto error = ::GetLastError();
    ::CloseHandle(file);
    if (!synced) return syncError(path, false, std::system_category().message(error));
#else
    const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (file < 0) return syncError(path, false, std::strerror(errno));
    struct stat info{};
    const bool regular = ::fstat(file, &info) == 0 && S_ISREG(info.st_mode);
    const bool synced = regular && syncDescriptor(file);
    const int error = errno;
    ::close(file);
    if (!synced)
        return syncError(path, false, regular ? std::strerror(error) : "not a regular file");
#endif
    return okStatus();
}

Status syncParentDirectories(const fs::path& file) {
    std::error_code ec;
    const auto absolute = fs::absolute(file, ec);
    if (ec) return syncError(file, true, ec.message());
    // Resolve the real parent before processing '..': lexical normalization
    // can select another directory when a preceding component is a symlink.
    auto directory = fs::canonical(absolute.parent_path(), ec);
#ifdef _WIN32
    // Some virtual drives cannot resolve a path; there is no barrier to lose.
    if (ec) {
        directory = absolute.parent_path();
        ec.clear();
    }
#endif
    if (ec) return syncError(file, true, ec.message());
    const auto own = directory;
    for (; !directory.empty();) {
        if (!durabilityAllowed(directory, true))
            return syncError(directory, true, "injected sync failure");
#ifdef _WIN32
        // No documented unprivileged POSIX directory-barrier equivalent.
        // Media publication uses MOVEFILE_WRITE_THROUGH; validate paths here
        // without claiming a namespace power-loss bound or elevating.
        if (!fs::is_directory(directory, ec))
            return syncError(directory, true, ec ? ec.message() : "not a directory");
#else
        const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        // An ancestor the user may not read (a /home of mode 0711) is somebody
        // else's to sync: the file's own folder was, before it.
        if (fd < 0 && errno == EACCES && directory != own) return okStatus();
        if (fd < 0) return syncError(directory, true, std::strerror(errno));
        const bool synced = syncDescriptor(fd);
        const int error = errno;
        ::close(fd);
        // A read-only ancestor has no new writable namespace entries from
        // this operation. Lower writable directories were checkpointed first.
        if (!synced && error == EROFS) return okStatus();
        if (!synced) return syncError(directory, true, std::strerror(error));
#endif
        auto parent = directory.parent_path();
        if (parent == directory) break;
        directory = std::move(parent);
    }
    return okStatus();
}

namespace {
Error writeError(const std::string& what, const std::string& reason) {
    return Error("file.write", what + ": " + reason, {}, "check free disk space and permissions");
}
Error existsError(const fs::path& path) {
    return Error("file.exists", pathToUtf8(path) + " exists", {}, "choose another name");
}
// The new name is there, but not certain to survive a power cut.
Error uncertainError(const fs::path& target, const std::string& reason) {
    return Error(
        "file.sync_published", reason, pathToUtf8(target),
        "the new file may already exist; keep its media and check storage before retrying");
}

Status syncPublished(const fs::path& target) {
#ifdef _WIN32
    if (!durabilityAllowed(target, false))
        return uncertainError(target, "cannot sync " + pathToUtf8(target));
#endif
    if (auto synced = syncParentDirectories(target); !synced)
        return uncertainError(target, synced.error().message);
    return okStatus();
}

#ifdef _WIN32
Error renameError(const fs::path& target, const std::string& what, unsigned long code) {
    if (!isBusyCode(target, code)) return writeError(what, "Windows error " + std::to_string(code));
    return Error("file.write",
                 "cannot replace " + pathToUtf8(target) +
                     ": another program has the file open (Windows error " + std::to_string(code) +
                     ")",
                 pathToUtf8(target),
                 "close the program using the file (a viewer, sync client, backup or antivirus "
                 "scan), or wait a moment, then save again; the previous file is unchanged");
}

// One try at the replacing rename, with the reason of a failure in
// GetLastError(). NTFS takes POSIX semantics: a name others still have open is
// replaced, so they cannot stop the next writer. FAT, exFAT and many shares
// know only the plain rename. `flushed`: whether the renamed file is on disk.
bool replaceOnce(const fs::path& temp, const fs::path& target, bool& flushed) {
    const auto name = target.native();
    FILE_RENAME_INFO rename{};
    constexpr DWORD kReplaceIfExists = 0x1, kPosixSemantics = 0x2;
    rename.Flags = kReplaceIfExists | kPosixSemantics;
    rename.FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::vector<std::uint8_t> request(sizeof(rename) + rename.FileNameLength + sizeof(wchar_t));
    std::memcpy(request.data(), &rename, sizeof(rename));
    std::memcpy(request.data() + offsetof(FILE_RENAME_INFO, FileName), name.data(),
                rename.FileNameLength);
    const HANDLE file = ::CreateFileW(temp.c_str(), GENERIC_WRITE | DELETE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool renamed = ::SetFileInformationByHandle(file, FileRenameInfoEx, request.data(),
                                                      static_cast<DWORD>(request.size())) != 0;
    const DWORD code = renamed ? ERROR_SUCCESS : ::GetLastError();
    flushed = renamed && ::FlushFileBuffers(file) != 0;
    ::CloseHandle(file);
    if (renamed) return true;
    if (code != ERROR_INVALID_PARAMETER && code != ERROR_INVALID_FUNCTION &&
        code != ERROR_NOT_SUPPORTED) {
        ::SetLastError(code);
        return false;
    }
    flushed = true;  // the write-through rename returns once it is on the disk
    return ::MoveFileExW(temp.c_str(), target.c_str(),
                         MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING) != 0;
}
#else
// `temp` takes the free name `target` in one step: 0 or an errno, EEXIST only
// when it is taken.
int renameToFree(const fs::path& temp, const fs::path& target) {
    if (gPlainRenames) return EPERM;
    int done = -1;
    errno = ENOSYS;
#if defined(__linux__) && defined(SYS_renameat2)
    done = static_cast<int>(::syscall(SYS_renameat2, AT_FDCWD, temp.c_str(), AT_FDCWD,
                                      target.c_str(), 1U /* RENAME_NOREPLACE */));
#elif defined(__APPLE__)
    done = ::renamex_np(temp.c_str(), target.c_str(), RENAME_EXCL);
#endif
    if (done == 0) return 0;
    if (errno == EEXIST) return EEXIST;
    // A hard link refuses a taken name as well.
    if (::link(temp.c_str(), target.c_str()) == 0) {
        ::unlink(temp.c_str());
        return 0;
    }
    return errno;
}
// The same on every disk.
int renameToNew(const fs::path& temp, const fs::path& target) {
    const int refused = renameToFree(temp, target);
    if (refused == 0 || refused == EEXIST) return refused;
    // exFAT, FAT and many network shares have neither: take the name with an
    // empty file, then replace that.
    const int reserved = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (reserved < 0) return errno;
    ::close(reserved);
    if (::rename(temp.c_str(), target.c_str()) == 0) return 0;
    const int error = errno;
    ::unlink(target.c_str());
    return error;
}
#endif
}  // namespace

Status moveFileNew(const fs::path& from, const fs::path& to) {
    const std::string what = "cannot move " + pathToUtf8(from) + " to " + pathToUtf8(to);
#ifdef _WIN32
    unsigned long code = 0;
    if (retryWhileFileBusy(
            to,
            [&] { return ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0; },
            code))
        return {};
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS) return existsError(to);
    return renameError(to, what, code);
#else
    const int error = renameToNew(from, to);
    if (error == EEXIST) return existsError(to);
    if (error) return writeError(what, std::strerror(error));
    return {};
#endif
}

Status linkFile(const fs::path& file, const fs::path& to) {
    std::error_code ec;
    if (gPlainRenames)
        ec = std::make_error_code(std::errc::operation_not_permitted);
    else
        fs::create_hard_link(file, to, ec);
    if (!ec) return {};
    if (ec == std::errc::file_exists) return existsError(to);
    return Error("file.link",
                 "cannot link " + pathToUtf8(file) + " as " + pathToUtf8(to) + ": " + ec.message(),
                 pathToUtf8(to), "copy the file instead");
}

#ifdef _WIN32
namespace {
// ReFS shares whole clusters, less than 4 GiB of them in one call. The target has to have its
// size before, and must be as the source is in two things: whether it is sparse, and whether
// it has integrity streams.
bool shareClusters(HANDLE from, HANDLE to) {
    const auto control = [](HANDLE file, DWORD code, void* in, DWORD inBytes, void* out,
                            DWORD outBytes) {
        DWORD got = 0;
        return ::DeviceIoControl(file, code, in, inBytes, out, outBytes, &got, nullptr) != 0;
    };
    DWORD volume = 0;
    if (!::GetVolumeInformationByHandleW(to, nullptr, 0, nullptr, nullptr, &volume, nullptr, 0) ||
        !(volume & FILE_SUPPORTS_BLOCK_REFCOUNTING))
        return false;
    FILE_BASIC_INFO basic{};
    LARGE_INTEGER size{};
    FSCTL_GET_INTEGRITY_INFORMATION_BUFFER source{}, target{};
    if (!::GetFileInformationByHandleEx(from, FileBasicInfo, &basic, sizeof(basic)) ||
        !::GetFileSizeEx(from, &size) ||
        !control(from, FSCTL_GET_INTEGRITY_INFORMATION, nullptr, 0, &source, sizeof(source)) ||
        !control(to, FSCTL_GET_INTEGRITY_INFORMATION, nullptr, 0, &target, sizeof(target)) ||
        source.ClusterSizeInBytes == 0 || source.ClusterSizeInBytes != target.ClusterSizeInBytes)
        return false;
    if (source.ChecksumAlgorithm != target.ChecksumAlgorithm || source.Flags != target.Flags) {
        FSCTL_SET_INTEGRITY_INFORMATION_BUFFER same{};
        same.ChecksumAlgorithm = source.ChecksumAlgorithm;
        same.Flags = source.Flags;
        if (!control(to, FSCTL_SET_INTEGRITY_INFORMATION, &same, sizeof(same), nullptr, 0))
            return false;
    }
    if ((basic.FileAttributes & FILE_ATTRIBUTE_SPARSE_FILE) &&
        !control(to, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0))
        return false;
    FILE_END_OF_FILE_INFO end{};
    end.EndOfFile = size;
    if (!::SetFileInformationByHandle(to, FileEndOfFileInfo, &end, sizeof(end))) return false;
    // The last cluster is shared whole, although the file ends within it.
    const LONGLONG cluster = source.ClusterSizeInBytes;
    const LONGLONG clusters = (size.QuadPart + cluster - 1) / cluster;
    const LONGLONG atOnce = (LONGLONG{1} << 31) / cluster;
    for (LONGLONG at = 0; at < clusters; at += atOnce) {
        DUPLICATE_EXTENTS_DATA extent{};
        extent.FileHandle = from;
        extent.SourceFileOffset.QuadPart = extent.TargetFileOffset.QuadPart = at * cluster;
        extent.ByteCount.QuadPart = std::min(atOnce, clusters - at) * cluster;
        if (!control(to, FSCTL_DUPLICATE_EXTENTS_TO_FILE, &extent, sizeof(extent), nullptr, 0))
            return false;
    }
    return true;
}
}  // namespace
#endif

bool cloneFile(const fs::path& from, const fs::path& to) {
    if (gPlainRenames) return false;
    std::error_code ec;
    if (!fs::is_regular_file(from, ec) || !fs::is_regular_file(to, ec)) return false;
#if defined(_WIN32)
    const auto open = [](const fs::path& path, DWORD access, DWORD flags) {
        return ::CreateFileW(path.c_str(), access,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | flags, nullptr);
    };
    const HANDLE in = open(from, GENERIC_READ, 0);
    if (in == INVALID_HANDLE_VALUE) return false;
    const HANDLE out = open(to, GENERIC_READ | GENERIC_WRITE, FILE_FLAG_OPEN_REPARSE_POINT);
    if (out == INVALID_HANDLE_VALUE) {
        ::CloseHandle(in);
        return false;
    }
    const bool cloned = shareClusters(in, out);
    if (!cloned) {
        FILE_END_OF_FILE_INFO empty{};
        (void)::SetFileInformationByHandle(out, FileEndOfFileInfo, &empty, sizeof(empty));
    }
    ::CloseHandle(out);
    ::CloseHandle(in);
    return cloned;
#elif defined(__APPLE__)
    // APFS makes a clone as a new file only, which then takes the place of the empty one. It
    // brings the source's attributes: one that is locked or read-only could not be renamed,
    // or not be written later.
    fs::path made = to;
    made += "." + uniqueFileTag();
    if (::clonefile(from.c_str(), made.c_str(), 0) != 0) return false;
    struct stat info{};
    constexpr unsigned kLocked = UF_IMMUTABLE | UF_APPEND;
    if (::stat(made.c_str(), &info) == 0 &&
        (!(info.st_flags & kLocked) || ::chflags(made.c_str(), info.st_flags & ~kLocked) == 0) &&
        ((info.st_mode & S_IWUSR) ||
         ::chmod(made.c_str(), (info.st_mode & 07777) | S_IWUSR) == 0) &&
        ::rename(made.c_str(), to.c_str()) == 0)
        return true;
    ::unlink(made.c_str());
    return false;
#elif defined(__linux__)
    const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (in < 0) return false;
    const int out = ::open(to.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    const bool cloned = out >= 0 && ::ioctl(out, FICLONE, in) == 0;
    if (out >= 0) ::close(out);
    ::close(in);
    return cloned;
#else
    return false;
#endif
}

Status publishFile(const fs::path& temp, const fs::path& target) {
    const std::string what = "cannot move " + pathToUtf8(temp) + " into place";
#ifdef _WIN32
    std::error_code ec;
    const auto destination = fs::absolute(target, ec);
    if (ec) return writeError(what, ec.message());
    bool flushed = false;
    unsigned long code = 0;
    if (!retryWhileFileBusy(
            destination, [&] { return replaceOnce(temp, destination, flushed); }, code))
        return renameError(destination, what, code);
    if (!flushed) return uncertainError(target, "cannot sync " + pathToUtf8(target));
#else
    if (::rename(temp.c_str(), target.c_str()) != 0) return writeError(what, std::strerror(errno));
#endif
    return syncPublished(target);
}

Status ByteBuffer::write(std::span<const std::uint8_t> run) {
    bytes.insert(bytes.end(), run.begin(), run.end());
    return {};
}
Status ByteBuffer::patch(std::uint64_t at, std::span<const std::uint8_t> run) {
    std::copy(run.begin(), run.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at));
    return {};
}

Result<FileWriter> FileWriter::create(const fs::path& path) {
    std::error_code ec;
    fs::create_directories(path.has_parent_path() ? path.parent_path() : fs::path("."), ec);
    FileWriter writer;
    writer.path_ = path;
    writer.temp_ = path;
    writer.temp_ += "." + uniqueFileTag() + ".tmp";
    writer.file_ = openRegular(writer.temp_, FileOpen::Create, ec);
    if (!writer.file_)
        return Error("file.write",
                     "cannot create " + pathToUtf8(writer.temp_) + ": " + ec.message(), {},
                     "check that the directory exists and is writable");
    return writer;
}
FileWriter::FileWriter(FileWriter&& other) noexcept
    : path_(std::move(other.path_)),
      temp_(std::move(other.temp_)),
      file_(std::exchange(other.file_, nullptr)) {}
FileWriter::~FileWriter() {
    if (!file_) return;
    std::fclose(file_);
    std::error_code ec;
    fs::remove(temp_, ec);
}

Status FileWriter::write(std::span<const std::uint8_t> bytes) {
    errno = 0;
    if (bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file_) == bytes.size())
        return {};
    return writeError("cannot write " + pathToUtf8(temp_), std::strerror(errno ? errno : EIO));
}
Status FileWriter::patch(std::uint64_t at, std::span<const std::uint8_t> bytes) {
    errno = 0;
    if (!seekStream(file_, static_cast<std::int64_t>(at), SEEK_SET))
        return writeError("cannot write " + pathToUtf8(temp_), std::strerror(errno ? errno : EIO));
    SUPPLE_TRY(write(bytes));
    if (seekStream(file_, 0, SEEK_END)) return {};
    return writeError("cannot write " + pathToUtf8(temp_), std::strerror(errno ? errno : EIO));
}
Status FileWriter::finish(bool replace) {
    std::string failed;
    errno = 0;
    if (!syncAllowed(path_) || !syncFileStream(file_)) failed = "cannot sync ";
    const int reason = errno ? errno : EIO;
    if (std::fclose(std::exchange(file_, nullptr)) != 0 && failed.empty()) failed = "cannot close ";
    Status done = okStatus();
    if (!failed.empty())
        done = writeError(failed + pathToUtf8(temp_), std::strerror(reason));
    else if (replace)
        done = publishFile(temp_, path_);
    else if (done = moveFileNew(temp_, path_); done)
        done = syncPublished(path_);
    std::error_code ec;
    if (!done) fs::remove(temp_, ec);
    return done;
}

Status writeFileAtomic(const fs::path& path, std::span<const std::uint8_t> bytes) {
    auto file = FileWriter::create(path);
    if (!file) return std::move(file).error();
    SUPPLE_TRY(file->write(bytes));
    return file->finish();
}

Status writeFileNew(const fs::path& path, std::span<const std::uint8_t> bytes) {
    auto file = FileWriter::create(path);
    if (!file) return std::move(file).error();
    SUPPLE_TRY(file->write(bytes));
    return file->finishNew();
}

Status writeFileAtomic(const fs::path& path, std::string_view text) {
    return writeFileAtomic(
        path, std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

namespace {
constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int decodeChar(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
}  // namespace

std::vector<std::filesystem::directory_entry> listFolder(const std::filesystem::path& folder,
                                                         std::error_code& ec) {
    std::vector<std::filesystem::directory_entry> entries;
    if (folderHook())
        if ((ec = folderHook()(folder))) return entries;
    std::filesystem::directory_iterator it(folder, ec);
    for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
        entries.push_back(*it);
    std::sort(entries.begin(), entries.end(),
              [](const auto& a, const auto& b) { return a.path() < b.path(); });
    return entries;
}

std::error_code walkFolder(const fs::path& folder,
                           const std::function<Walk(const fs::directory_entry&, int)>& visit) {
    std::vector<std::pair<fs::path, int>> ahead{{folder, 0}};
    std::error_code failed;
    for (bool first = true; !ahead.empty(); first = false) {
        const auto [at, depth] = std::move(ahead.back());
        ahead.pop_back();
        std::error_code ec;
        const auto entries = listFolder(at, ec);
        if (first && ec) return ec;
        for (const fs::directory_entry& entry : entries) {
            const Walk next = visit(entry, depth);
            if (next == Walk::End) return {};
            if (next == Walk::On && entry.symlink_status(failed).type() == fs::file_type::directory)
                ahead.emplace_back(entry.path(), depth + 1);
        }
    }
    return {};
}

std::string pathToUtf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path pathFromUtf8(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string base64Encode(std::span<const std::uint8_t> bytes) {
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const std::uint32_t v =
            (std::uint32_t(bytes[i]) << 16) | (std::uint32_t(bytes[i + 1]) << 8) | bytes[i + 2];
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    const std::size_t rest = bytes.size() - i;
    if (rest) {
        std::uint32_t v = std::uint32_t(bytes[i]) << 16;
        if (rest == 2) v |= std::uint32_t(bytes[i + 1]) << 8;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += rest == 2 ? kAlphabet[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

Result<std::vector<std::uint8_t>> base64Decode(std::string_view text) {
    auto bad = [&](std::size_t at) {
        return Error("base64.invalid", "invalid base64 at offset " + std::to_string(at), {},
                     "standard alphabet (A-Z a-z 0-9 + /), '=' padding, no whitespace");
    };
    if (text.size() % 4 != 0) return bad(text.size());
    std::vector<std::uint8_t> out;
    out.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        std::array<int, 4> d{};
        int pad = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = text[i + static_cast<std::size_t>(k)];
            if (c == '=' && last && k >= 2) {
                d[static_cast<std::size_t>(k)] = 0;
                ++pad;
                continue;
            }
            if (pad) return bad(i + static_cast<std::size_t>(k));  // data after padding
            d[static_cast<std::size_t>(k)] = decodeChar(c);
            if (d[static_cast<std::size_t>(k)] < 0) return bad(i + static_cast<std::size_t>(k));
        }
        const std::uint32_t v = (std::uint32_t(d[0]) << 18) | (std::uint32_t(d[1]) << 12) |
                                (std::uint32_t(d[2]) << 6) | std::uint32_t(d[3]);
        // Non-canonical encodings (unused bits set) are rejected too.
        if ((pad == 1 && (v & 0xff)) || (pad == 2 && (v & 0xffff))) return bad(i + 2);
        out.push_back(static_cast<std::uint8_t>(v >> 16));
        if (pad < 2) out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xff));
        if (pad < 1) out.push_back(static_cast<std::uint8_t>(v & 0xff));
    }
    return out;
}

}  // namespace supple
