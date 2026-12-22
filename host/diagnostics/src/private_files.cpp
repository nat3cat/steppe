// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "private_files.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <aclapi.h>
#include <bcrypt.h>
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/random.h>
#endif
#endif
namespace supple::diagnostics::detail {
namespace fs = std::filesystem;
namespace {
Error failure() {
    return Error("diagnostics.storage", "local diagnostic storage is unavailable", {},
                 "check permissions and free space in the app local data folder");
}
constexpr std::size_t kLimit = 4 * 1024 * 1024;
#if defined(_WIN32)
struct Security {
    std::vector<std::byte> token;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    bool ready = false;
    Security() {
        HANDLE process = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &process)) return;
        DWORD size = 0;
        GetTokenInformation(process, TokenUser, nullptr, 0, &size);
        token.resize(size);
        const bool ok = GetTokenInformation(process, TokenUser, token.data(), size, &size) != FALSE;
        CloseHandle(process);
        if (!ok) return;
        LPWSTR sid = nullptr;
        if (!ConvertSidToStringSidW(user(), &sid)) return;
        const std::wstring sddl =
            L"O:" + std::wstring(sid) + L"D:P(A;;FA;;;SY)(A;;FA;;;" + std::wstring(sid) + L")";
        LocalFree(sid);
        ready = ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                                     &descriptor, nullptr) != FALSE;
    }
    ~Security() {
        if (descriptor) LocalFree(descriptor);
    }
    PSID user() { return reinterpret_cast<TOKEN_USER*>(token.data())->User.Sid; }
};
bool owned(HANDLE file, bool directory = false, bool removing = false) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory ||
        (!directory && info.nNumberOfLinks != 1 && !(removing && info.nNumberOfLinks == 0)))
        return false;
    Security security;
    if (!security.ready) return false;
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(file, SE_FILE_OBJECT,
                        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                        &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    bool ok = owner && EqualSid(owner, security.user()) && acl;
    BYTE system[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(system);
    ok = ok && CreateWellKnownSid(WinLocalSystemSid, nullptr, system, &size);
    for (DWORD i = 0; ok && i < acl->AceCount; ++i) {
        void* raw = nullptr;
        if (!GetAce(acl, i, &raw)) {
            ok = false;
            break;
        }
        const auto* header = static_cast<ACE_HEADER*>(raw);
        if (header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            ok = false;
            break;
        }
        const auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        auto sid = const_cast<DWORD*>(&ace->SidStart);
        if (ace->Mask && !EqualSid(sid, security.user()) && !EqualSid(sid, system)) ok = false;
    }
    LocalFree(descriptor);
    return ok;
}
#else
bool owned(int fd, struct stat& info, bool removing = false) {
    return ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == ::geteuid() &&
           (info.st_nlink == 1 || (removing && info.st_nlink == 0)) && !(info.st_mode & 0077) &&
           info.st_size >= 0 && static_cast<std::uint64_t>(info.st_size) <= kLimit;
}
#endif
#if defined(_WIN32)
bool privateDirectory(const fs::path& path, bool strict = true) {
    Security security;
    if (!security.ready) return false;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security.descriptor, FALSE};
    if (!CreateDirectoryW(path.c_str(), &attributes) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    const DWORD flags = GetFileAttributesW(path.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES || !(flags & FILE_ATTRIBUTE_DIRECTORY) ||
        (flags & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR current = nullptr;
    auto name = path.wstring();
    const DWORD status =
        GetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                              nullptr, nullptr, nullptr, &current);
    const bool ok = status == ERROR_SUCCESS && owner && EqualSid(owner, security.user());
    if (current) LocalFree(current);
    return ok && (!strict || privateDirectoryAcl(path));
}
#else
bool privateDirectory(const fs::path& path, bool strict = true) {
    if (::mkdir(path.c_str(), 0700) != 0 && errno != EEXIST) return false;
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat info{};
    const bool ok = ::fstat(fd, &info) == 0 && info.st_uid == ::geteuid() &&
                    !(info.st_mode & (strict ? 0077 : 0022));
    ::close(fd);
    return ok;
}
#endif
}  // namespace
#if defined(_WIN32)
bool privateDirectoryAcl(const fs::path& path) {
    HANDLE file =
        CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool ok = owned(file, true);
    CloseHandle(file);
    return ok;
}
#endif
Status prepareDirectory(const fs::path& root) {
    if (root.empty() || !root.is_absolute()) return failure();
    // The caller's application-local parent must already exist, or be created
    // using ordinary directory creation. The two owned levels are private.
    std::error_code ec;
    fs::create_directories(root.parent_path().parent_path(), ec);
    if (ec || !privateDirectory(root.parent_path(), false) || !privateDirectory(root))
        return failure();
    return okStatus();
}
Status checkDirectory(const fs::path& root) {
    std::error_code ec;
    const auto status = fs::symlink_status(root, ec);
    if (status.type() == fs::file_type::not_found) return okStatus();
    if (ec) return failure();
    if (!privateDirectory(root.parent_path(), false) || !privateDirectory(root)) return failure();
    return okStatus();
}
Result<std::string> newIncident() {
    std::array<unsigned char, 16> random{};
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return failure();
#else
    if (::getentropy(random.data(), random.size()) != 0) return failure();
#endif
    std::string id;
    for (const auto byte : random) {
        id += "0123456789abcdef"[byte >> 4];
        id += "0123456789abcdef"[byte & 15];
    }
    return id;
}
bool isIncident(std::string_view text) {
    return text.size() == 32 && std::all_of(text.begin(), text.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
bool ownedFile(std::intptr_t file) {
#if defined(_WIN32)
    return owned(reinterpret_cast<HANDLE>(file));
#else
    struct stat info{};
    return owned(static_cast<int>(file), info);
#endif
}
#if defined(_WIN32)
std::intptr_t createPrivateFile(const fs::path& path, std::uint32_t access, std::uint32_t share) {
    Security security;
    if (!security.ready) return -1;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security.descriptor, FALSE};
    // INVALID_HANDLE_VALUE is -1.
    return reinterpret_cast<std::intptr_t>(CreateFileW(path.c_str(), access, share, &attributes,
                                                       CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
}
#endif
Status privatePublish(const fs::path& path, const std::string& text,
                      std::optional<fs::file_time_type> written) {
    if (text.size() > kLimit) return failure();
    auto id = newIncident();
    if (!id) return id.error();
    const auto temporary = path.parent_path() / (".tmp-" + *id);
#if defined(_WIN32)
    const auto created = createPrivateFile(temporary, GENERIC_WRITE, 0);
    if (created == -1) return failure();
    const auto file = reinterpret_cast<HANDLE>(created);
    DWORD bytes = 0;
    const bool complete =
        WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &bytes, nullptr) &&
        bytes == text.size() && FlushFileBuffers(file);
    CloseHandle(file);
    std::error_code ec;
    if (written) fs::last_write_time(temporary, *written, ec);
    if (!complete || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return failure();
    }
#else
    const int fd =
        ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return failure();
    std::size_t at = 0;
    while (at < text.size()) {
        const auto n = ::write(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += static_cast<std::size_t>(n);
    }
    const bool complete = at == text.size() && ::fsync(fd) == 0;
    ::close(fd);
    std::error_code ec;
    if (written) fs::last_write_time(temporary, *written, ec);
    const bool linked = complete && ::link(temporary.c_str(), path.c_str()) == 0;
    (void)::unlink(temporary.c_str());
    if (!linked) return failure();
    const int directory =
        ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0) return failure();
    const int sync = ::fsync(directory);
    ::close(directory);
    if (sync != 0) return failure();
#endif
    return okStatus();
}
Result<std::string> privateRead(const fs::path& path) {
#if defined(_WIN32)
    HANDLE file =
        CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return failure();
    LARGE_INTEGER size{};
    if (!owned(file) || !GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
        size.QuadPart > static_cast<LONGLONG>(kLimit)) {
        CloseHandle(file);
        return failure();
    }
    std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const bool ok = ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr) &&
                    read == text.size();
    CloseHandle(file);
    if (!ok) return failure();
    return text;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return failure();
    struct stat info{};
    if (!owned(fd, info)) {
        ::close(fd);
        return failure();
    }
    std::string text(static_cast<std::size_t>(info.st_size), '\0');
    std::size_t at = 0;
    while (at < text.size()) {
        const auto n = ::read(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += static_cast<std::size_t>(n);
    }
    char extra;
    const auto tail = ::read(fd, &extra, 1);
    ::close(fd);
    if (at != text.size() || tail != 0) return failure();
    return text;
#endif
}
bool removalTargetGone(std::uint32_t win32Error, std::optional<std::uint32_t> ntStatus) {
    constexpr std::uint32_t kFileNotFound = 2, kPathNotFound = 3, kAccessDenied = 5;
    constexpr std::uint32_t kDeletePending = 0xC0000056u;  // STATUS_DELETE_PENDING
    if (win32Error == kFileNotFound || win32Error == kPathNotFound) return true;
    return win32Error == kAccessDenied && ntStatus && *ntStatus == kDeletePending;
}
bool privateRemove(const fs::path& path) {
#if defined(_WIN32)
    // ntdll's RtlGetLastNtStatus returns the NT status behind GetLastError(); both are
    // per-thread values the failed call just set. Resolve it first: later calls may
    // overwrite either value.
    using LastNtStatus = LONG(NTAPI*)();
    static const LastNtStatus lastNtStatus = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto proc = ntdll ? GetProcAddress(ntdll, "RtlGetLastNtStatus") : nullptr;
        return reinterpret_cast<LastNtStatus>(reinterpret_cast<void*>(proc));
    }();
    auto missing = [] {
        const DWORD error = GetLastError();
        std::optional<std::uint32_t> status;
        if (lastNtStatus) status = static_cast<std::uint32_t>(lastNtStatus());
        return removalTargetGone(error, status);
    };
    HANDLE file = CreateFileW(path.c_str(), DELETE | READ_CONTROL | FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return missing();
    FILE_DISPOSITION_INFO disposition{TRUE};
    bool ok = false;
    if (owned(file, false, true)) {
        ok = SetFileInformationByHandle(file, FileDispositionInfo, &disposition,
                                        sizeof(disposition)) != FALSE;
        if (!ok) ok = missing();
    }
    CloseHandle(file);
    return ok;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT;
    struct stat opened{}, named{};
    bool ok = false;
    // Another pruner may unlink after open, leaving this valid descriptor with
    // zero links. It must still pass every other private-file check.
    if (owned(fd, opened, true)) {
        if (::lstat(path.c_str(), &named) != 0) {
            ok = errno == ENOENT;
        } else if (opened.st_dev == named.st_dev && opened.st_ino == named.st_ino) {
            ok = ::unlink(path.c_str()) == 0;
            if (!ok) ok = errno == ENOENT;
        }
    }
    ::close(fd);
    return ok;
#endif
}
}  // namespace supple::diagnostics::detail
