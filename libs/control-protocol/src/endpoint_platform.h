// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/result.h>
#include <cerrno>
#include <cstring>
#include <filesystem>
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

namespace supple::rpc::net {
struct Identity {
    std::uint64_t device = 0, inode = 0;
    bool socket = false;
    bool operator==(const Identity&) const = default;
};
inline bool identity(const std::filesystem::path& path, Identity& result) {
#if defined(_WIN32)
    HANDLE file = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_ATTRIBUTE_TAG_INFO tag{};
    const bool found = GetFileInformationByHandle(file, &info) &&
                       GetFileInformationByHandleEx(file, FileAttributeTagInfo, &tag, sizeof(tag));
    CloseHandle(file);
    if (found)
        result = {info.dwVolumeSerialNumber,
                  (std::uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow,
                  tag.ReparseTag == 0x80000023UL};  // IO_REPARSE_TAG_AF_UNIX (Windows 10 1803)
    return found;
#else
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0) return false;
    result = {static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino),
              S_ISSOCK(info.st_mode)};
    return true;
#endif
}
inline int remove(const std::filesystem::path& path) {
#if defined(_WIN32)
    if (DeleteFileW(path.c_str())) return 0;
    errno = GetLastError() == ERROR_FILE_NOT_FOUND ? ENOENT : EACCES;
    return -1;
#else
    return ::unlink(path.c_str());
#endif
}
inline int privatePermissions(const std::filesystem::path& path, bool directory) {
#if defined(_WIN32)
    // The user's profile directories supply the inherited Windows ACL.
    if (!directory) return 0;
    const auto handle = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        errno = EACCES;
        return -1;
    }
    FILE_ATTRIBUTE_TAG_INFO info{};
    const bool valid =
        GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info)) &&
        (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(handle);
    if (!valid) errno = EACCES;
    return valid ? 0 : -1;
#else
    if (!directory) return ::chmod(path.c_str(), 0600);
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat info{};
    int result = ::fstat(fd, &info);
    if (result == 0 && (!S_ISDIR(info.st_mode) || info.st_uid != ::geteuid())) {
        errno = EACCES;
        result = -1;
    }
    if (result == 0) result = ::fchmod(fd, 0700);
    const int error = errno;
    ::close(fd);
    errno = error;
    return result;
#endif
}
// The exclusive lock a server takes on `<socket>.lock` before it inspects the
// socket path and keeps until it has stopped. It never waits. The lock, not the
// connect probe, is what proves a live owner: a full backlog is refused like a
// dead socket on macOS. The kernel releases it when the owner dies.
//
// Its owner removes the file while it still holds it, so whoever opened it before
// that gets a lock on a file that is gone, beside the one that the next server
// makes. Only a lock on the file that has the name counts.
class EndpointLock {
  public:
    explicit EndpointLock(const std::filesystem::path& path) : path_(path) {
        // Another round means that an owner stopped in the middle of this one.
        for (int round = 0; round < 100; ++round) {
            lock();
            if (!valid_ || named()) return;
            release();
        }
        errno = EAGAIN;
    }
    ~EndpointLock() {
        if (valid_ && named()) removeName();
        release();
    }
    EndpointLock(const EndpointLock&) = delete;
    EndpointLock& operator=(const EndpointLock&) = delete;
    bool valid() const { return valid_; }
    // Another server holds the lock: it owns the endpoint or is starting on it.
    bool heldElsewhere() const { return held_; }

  private:
#if defined(_WIN32)
    void lock() {
        file_ =
            CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        OVERLAPPED overlapped{};
        if (file_ == INVALID_HANDLE_VALUE) {
            errno = EACCES;
        } else if (LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0,
                              &overlapped)) {
            valid_ = true;
        } else {
            const DWORD error = GetLastError();
            held_ = error == ERROR_LOCK_VIOLATION || error == ERROR_IO_PENDING;
            errno = EACCES;
        }
    }
    bool named() const {
        BY_HANDLE_FILE_INFORMATION own{};
        Identity now;
        return GetFileInformationByHandle(file_, &own) && identity(path_, now) &&
               now.device == own.dwVolumeSerialNumber &&
               now.inode == ((std::uint64_t{own.nFileIndexHigh} << 32) | own.nFileIndexLow);
    }
    // The name goes at once, whoever has the file open. Where the file system can only remove it
    // when all have closed it, nobody could take the lock until then: there it stays.
    void removeName() const {
        const HANDLE file = CreateFileW(
            path_.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        FILE_DISPOSITION_INFO_EX gone{FILE_DISPOSITION_FLAG_DELETE |
                                      FILE_DISPOSITION_FLAG_POSIX_SEMANTICS};
        (void)SetFileInformationByHandle(file, FileDispositionInfoEx, &gone, sizeof(gone));
        CloseHandle(file);
    }
    void release() {
        if (file_ != INVALID_HANDLE_VALUE) {
            // Closing alone releases the lock at a time the system chooses; a
            // successor that never waits must find it free at once.
            OVERLAPPED overlapped{};
            if (valid_) UnlockFileEx(file_, 0, 1, 0, &overlapped);
            CloseHandle(file_);
        }
        file_ = INVALID_HANDLE_VALUE;
        valid_ = false;
    }
    HANDLE file_ = INVALID_HANDLE_VALUE;
#else
    void lock() {
        fd_ = ::open(path_.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd_ < 0) return;
        int result;
        do result = ::flock(fd_, LOCK_EX | LOCK_NB);
        while (result != 0 && errno == EINTR);
        valid_ = result == 0;
        held_ = !valid_ && errno == EWOULDBLOCK;
    }
    bool named() const {
        struct stat own{};
        Identity now;
        return ::fstat(fd_, &own) == 0 && identity(path_, now) &&
               now.device == static_cast<std::uint64_t>(own.st_dev) &&
               now.inode == static_cast<std::uint64_t>(own.st_ino);
    }
    void removeName() const { (void)::unlink(path_.c_str()); }
    void release() {
        if (fd_ >= 0) {
            if (valid_) ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
        fd_ = -1;
        valid_ = false;
    }
    int fd_ = -1;
#endif
    std::filesystem::path path_;
    bool valid_ = false, held_ = false;
};
}  // namespace supple::rpc::net
