// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// File operations, with every platform's differences in one place (main and
// I/O threads only).
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "supple/base/result.h"

namespace supple {

// Error codes: "file.open" (missing/unreadable), "file.read", "file.too_large"
// (also when there is no memory for it).
Result<std::vector<std::uint8_t>> readFile(const std::filesystem::path& path,
                                           std::size_t maxBytes = std::size_t(1) << 30);
Result<std::string> readTextFile(const std::filesystem::path& path,
                                 std::size_t maxBytes = std::size_t(1) << 30);
// readFile for a folder other programs write to: only a regular file (or a
// link to one) is read, and a named pipe or device put in its place, even
// after the first check, is refused without waiting on it.
// "file.not_regular", else as readFile.
Result<std::vector<std::uint8_t>> readRegularFile(const std::filesystem::path& path,
                                                  std::size_t maxBytes);

// Create and Append make a new file and refuse a taken name.
enum class FileOpen : std::uint8_t { Read, ReadLinked, Update, Create, Append };
// Opens a regular file as a binary stream, never through a link (but for
// ReadLinked, which follows one) and never waiting on a pipe or device. Others
// may rename, replace and delete it while it is open, on every platform. Null on
// failure, with the reason in `error`.
std::FILE* openRegular(const std::filesystem::path& path, FileOpen how, std::error_code& error);

// A new file in `folder` to write and read back, which no one else opens and
// which is gone when the stream closes, however the process ends. Null as above.
std::FILE* openScratch(const std::filesystem::path& folder, std::error_code& error);

// Positions in an open stream past 2 GiB, which `long` does not hold on
// Windows. `origin` is fseek's; -1 is an unknown position or size. The size is
// what reached the file, without the stream's own buffer.
bool seekStream(std::FILE* stream, std::int64_t offset, int origin);
std::int64_t streamPosition(std::FILE* stream);
std::int64_t streamSize(std::FILE* stream);

// "<process id>-<n>", new on every call: names a temporary or staged file
// that no other call and no other running process names.
std::string uniqueFileTag();

// Which file this is and the state it is in, to tell a changed or replaced
// file from the one read before; follows links. `withChange` also notices a
// change that kept size and modification time. None when it cannot be read.
// Not for storage: another start may name the same file differently.
std::optional<std::string> fileIdentity(const std::filesystem::path& path, bool withChange = false);
// The same of a file that is open, whatever its path names by now.
std::optional<std::string> fileIdentity(std::FILE* stream, bool withChange = false);

// Non-RT durable checkpoints. The stream helper flushes buffered bytes first.
bool syncFileStream(std::FILE* stream);
Status syncFile(const std::filesystem::path& path);
// POSIX: parent/ancestor directory barriers, leaf first. Windows validates
// directories; publication relies on write-through renames, without claiming
// POSIX-equivalent namespace durability (ADR-0014). No elevation.
Status syncParentDirectories(const std::filesystem::path& file);

// Writes a uniquely named temporary file in the same directory, fsyncs it,
// renames it over `path` and fsyncs the directory: readers see the old or the
// new file, never a partial one, concurrent writers never share a temp file,
// and a successful return survives a crash. Creates missing parent
// directories. Error code: "file.write" before publication, or
// "file.sync_published" if the new file may already have been published;
// callers must retain anything it references. Windows has the namespace
// durability limit noted above. On Windows a replace blocked by
// another program that holds the destination open retries for about a second
// before failing with an error that names the cause.
Status writeFileAtomic(const std::filesystem::path& path, std::span<const std::uint8_t> bytes);
Status writeFileAtomic(const std::filesystem::path& path, std::string_view text);

// As writeFileAtomic, but never replaces: "file.exists" when `path` is taken,
// at any moment up to the publication; nothing is written then.
Status writeFileNew(const std::filesystem::path& path, std::span<const std::uint8_t> bytes);

// Bytes written in order, and a few of them once more when their value is known
// (the sizes in a header).
class ByteSink {
  public:
    virtual ~ByteSink() = default;
    virtual Status write(std::span<const std::uint8_t> bytes) = 0;
    // Over bytes that were written; what is written next still goes to the end.
    virtual Status patch(std::uint64_t at, std::span<const std::uint8_t> bytes) = 0;
};
class ByteBuffer final : public ByteSink {
  public:
    std::vector<std::uint8_t> bytes;
    Status write(std::span<const std::uint8_t> run) override;
    Status patch(std::uint64_t at, std::span<const std::uint8_t> run) override;
};

// writeFileAtomic for a file whose bytes come a run at a time: nothing has the
// name before finish(), and nothing is left without it.
class FileWriter final : public ByteSink {
  public:
    static Result<FileWriter> create(const std::filesystem::path& path);
    FileWriter(FileWriter&& other) noexcept;
    FileWriter& operator=(FileWriter&&) = delete;
    ~FileWriter() override;
    Status write(std::span<const std::uint8_t> bytes) override;
    Status patch(std::uint64_t at, std::span<const std::uint8_t> bytes) override;
    // Synced, and in place of what had the name. Errors as writeFileAtomic's.
    Status finish() { return finish(true); }
    // Synced, unless something has the name. Errors as writeFileNew's.
    Status finishNew() { return finish(false); }

  private:
    FileWriter() = default;
    Status finish(bool replace);
    std::filesystem::path path_, temp_;
    std::FILE* file_ = nullptr;
};

// Gives a finished file its name, in the same volume, unless something has
// that name already: "file.exists", decided in one step wherever the system can.
// Does not sync the directory (syncParentDirectories).
Status moveFileNew(const std::filesystem::path& from, const std::filesystem::path& to);

// Gives a file a second name in the same volume, unless something has that name
// already: "file.exists", decided in one step. The file is there as long as one
// of its names is. "file.link" where the volume cannot (exFAT, FAT, many network
// shares, another volume). Not for a symlink. Does not sync the directory.
Status linkFile(const std::filesystem::path& file, const std::filesystem::path& to);

// Fills the empty file `to` with the bytes of `from` at once, and without using more of
// the disk until one of the two is changed. False where the volume can't (it is not btrfs,
// XFS, APFS or ReFS) or the two are on different ones; `to` is empty then. Follows a link
// at `from`. Close `to` first. Does not sync it.
bool cloneFile(const std::filesystem::path& from, const std::filesystem::path& to);

// The publication step of writeFileAtomic, for a file written by other means:
// `temp`, complete, synced and in the target's folder, replaces `target` and the
// directory is synced. After "file.write" the caller still has `temp` to remove.
Status publishFile(const std::filesystem::path& temp, const std::filesystem::path& target);

// Tests only: called with the destination before each atomic write syncs its
// data; returning false fails that write as a failed sync would. An empty
// function removes the hook. Not for concurrent use with writes.
void setFileSyncHookForTesting(std::function<bool(const std::filesystem::path&)> hook);
// Separate observer/fault hook for path checkpoints (true means directory).
// Kept separate so atomic-write hooks never receive directory paths.
// Not for concurrent reconfiguration while checkpoints are running.
void setDurabilityHookForTesting(std::function<bool(const std::filesystem::path&, bool)> hook);

// Tests only: from now on a file takes a free name as on exFAT, FAT and many
// network shares, which refuse a hard link, a clone and a rename that would not
// replace. On Windows, where a move needs none of them, only linkFile() and
// cloneFile() change. Not for concurrent use with moves.
void setPlainRenamesForTesting(bool plain);

#ifdef _WIN32
// Windows only. Antivirus scanners, indexers, sync clients and viewers often
// hold a just-written file open without FILE_SHARE_DELETE, which fails a
// rename or replace for a moment. `attempt` performs one try and returns true
// on success; on failure it leaves the Win32 error in GetLastError(). While
// the failure is a sharing or lock violation (or access denied on a target
// that is not a directory) the attempt repeats with a short backoff, for about
// one second in all. Returns the last attempt's result; `winError` receives its
// error. Non-RT threads only: it sleeps.
bool retryWhileFileBusy(const std::filesystem::path& target, const std::function<bool()>& attempt,
                        unsigned long& winError);
#endif

// A folder's entries by name. Never throws, as a range-for over a
// directory_iterator can: a listing that fails returns what it read and sets `ec`.
std::vector<std::filesystem::directory_entry> listFolder(const std::filesystem::path& folder,
                                                         std::error_code& ec);

// What walkFolder() does after an entry: go into it if it is a folder, leave it, or end.
enum class Walk : std::uint8_t { On, Past, End };
// Shows `visit` everything below `folder`, with how many folders it is down (0: in `folder`),
// each folder's entries by name. Links are shown, and not gone into. A folder that can't be read
// is passed over, whatever the reason: macOS protects some in everybody's home folder and on
// every disk, and a network folder may be gone. The error is that of `folder` itself.
std::error_code walkFolder(
    const std::filesystem::path& folder,
    const std::function<Walk(const std::filesystem::directory_entry&, int depth)>& visit);

// Tests only: called with each folder before listFolder() reads it, which fails with the error
// that comes back, if any. Not for concurrent use with listings.
void setFolderHookForTesting(std::function<std::error_code(const std::filesystem::path&)> hook);

// A path's UTF-8 text on every platform (path::string() is in the ANSI code
// page on Windows), and the path a UTF-8 text names. Neither checks the text.
std::string pathToUtf8(const std::filesystem::path& path);
std::filesystem::path pathFromUtf8(std::string_view text);

// RFC 4648 base64 (standard alphabet, padded). Decoding rejects anything else
// (no whitespace, no URL alphabet): "base64.invalid".
std::string base64Encode(std::span<const std::uint8_t> bytes);
Result<std::vector<std::uint8_t>> base64Decode(std::string_view text);

}  // namespace supple
