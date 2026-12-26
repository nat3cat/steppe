// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/test/result.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace supple;

namespace {
std::vector<std::uint8_t> bytesOf(std::string_view s) { return {s.begin(), s.end()}; }
}  // namespace

TEST_CASE("files: durable checkpoints flush streams and report path barrier failures") {
    const auto dir = fs::temp_directory_path() / ("supple-sync-" + std::to_string(getpid()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            setDurabilityHookForTesting({});
            fs::remove_all(path);
        }
    } cleanup{dir};
    const auto file = dir / "data.bin";
#ifdef _WIN32
    auto* stream = _wfopen(file.c_str(), L"w+b");
#else
    auto* stream = std::fopen(file.c_str(), "w+b");
#endif
    REQUIRE(stream);
    REQUIRE(std::fwrite("payload", 1, 7, stream) == 7);
    CHECK(syncFileStream(stream));
    REQUIRE(std::fclose(stream) == 0);
    CHECK(*readTextFile(file) == "payload");
    CHECK_FALSE(syncFileStream(nullptr));
    const auto missing = syncFile(dir / "missing");
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == "file.sync");
    CHECK_FALSE(syncFile(dir));
    std::vector<fs::path> observed;
    setDurabilityHookForTesting([&](const fs::path& path, bool) {
        observed.push_back(path);
        return true;
    });
    REQUIRE(syncFile(file));
    REQUIRE(syncParentDirectories(file));
    REQUIRE(observed.size() >= 2);
    CHECK(observed[0] == file);
    CHECK(observed[1] == fs::canonical(dir));
    setDurabilityHookForTesting([&](const fs::path& path, bool) { return path != file; });
    const auto failed = syncFile(file);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == "file.sync");
    // The checkpoint names the resolved directory; the temp folder is often reached through a link.
    const auto resolvedDir = fs::canonical(dir);
    setDurabilityHookForTesting([&](const fs::path& path, bool) { return path != resolvedDir; });
    const auto failedDirectory = syncParentDirectories(file);
    REQUIRE_FALSE(failedDirectory);
    CHECK(failedDirectory.error().code == "file.sync_directory");
    CHECK_FALSE(failedDirectory.error().hint.empty());
    CHECK(*readTextFile(file) == "payload");
}

TEST_CASE("files: parent checkpoints resolve symlinks before dot segments") {
    const auto root = fs::temp_directory_path() / ("supple-sync-alias-" + std::to_string(getpid()));
    REQUIRE(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            setDurabilityHookForTesting({});
            fs::remove_all(path);
        }
    } cleanup{root};
    fs::create_directories(root / "real" / "child");
    std::error_code ec;
    fs::create_directory_symlink(root / "real" / "child", root / "alias", ec);
    if (ec) {
        MESSAGE("directory symlink unavailable: " << ec.message());
        return;
    }
    const auto file = root / "alias" / ".." / "data.bin";
    std::ofstream(file) << "payload";
    if (!fs::exists(root / "real" / "data.bin")) {
        // Windows removes ".." from a path before it follows the link, so the alias cannot arise.
        REQUIRE(fs::exists(root / "data.bin"));
        MESSAGE("the platform resolves dot segments before symlinks");
        return;
    }
    std::vector<fs::path> directories;
    setDurabilityHookForTesting([&](const fs::path& path, bool directory) {
        if (directory) directories.push_back(path);
        return true;
    });
    REQUIRE(syncParentDirectories(file));
    REQUIRE_FALSE(directories.empty());
    CHECK(directories.front() == fs::canonical(root / "real"));
}

#if !defined(_WIN32)
TEST_CASE("files: a save below a folder that may not be read succeeds") {
    const auto root = fs::temp_directory_path() /
                      ("supple-unreadable-parent-" + std::to_string(std::random_device{}()));
    const auto above = root / "above", folder = above / "folder";
    fs::create_directories(folder);
    struct Cleanup {
        fs::path root, above;
        ~Cleanup() {
            std::error_code ec;
            fs::permissions(above, fs::perms::owner_all, ec);
            fs::remove_all(root, ec);
        }
    } cleanup{root, above};
    constexpr auto kEnterOnly = fs::perms::owner_exec | fs::perms::owner_write;
    fs::permissions(above, kEnterOnly);
    const auto saved = writeFileAtomic(folder / "project.json", "{}");
    CHECK_MESSAGE(saved, (saved ? "" : saved.error().toString()));
    CHECK(readTextFile(folder / "project.json").value() == "{}");
}
#endif

TEST_CASE("base64: RFC 4648 test vectors round-trip") {
    const std::pair<const char*, const char*> vectors[] = {
        {"", ""},
        {"f", "Zg=="},
        {"fo", "Zm8="},
        {"foo", "Zm9v"},
        {"foob", "Zm9vYg=="},
        {"fooba", "Zm9vYmE="},
        {"foobar", "Zm9vYmFy"},
    };
    for (const auto& [plain, encoded] : vectors) {
        const auto b = bytesOf(plain);
        CHECK(base64Encode(b) == encoded);
        auto d = requireValue(base64Decode(encoded));
        CHECK(d == b);
    }
    std::vector<std::uint8_t> all(256);
    for (int i = 0; i < 256; ++i) all[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    auto d = requireValue(base64Decode(base64Encode(all)));
    CHECK(d == all);
}

TEST_CASE("base64: rejects malformed input") {
    for (const char* bad : {"Zg=", "Zg=a", "Z===", "Zm9v\n", "Zm-v", "Zh==", "Zm9=Zm9v"}) {
        INFO(bad);
        auto d = base64Decode(bad);
        REQUIRE(!d.ok());
        CHECK(d.error().code == "base64.invalid");
    }
}

TEST_CASE("files: atomic write, read back, errors") {
    const fs::path dir =
        fs::temp_directory_path() / ("supple-files-test-" + std::to_string(::getpid()));
    fs::remove_all(dir);
    const fs::path p = dir / "sub" / "a.txt";
    REQUIRE(writeFileAtomic(p, std::string_view("hello")));
    CHECK(!fs::exists(p.string() + ".tmp"));
    auto t = requireValue(readTextFile(p));
    CHECK(t == "hello");
    REQUIRE(writeFileAtomic(p, std::string_view("")));
    CHECK(readTextFile(p).value() == "");
    CHECK(readFile(p, 0));
    REQUIRE(writeFileAtomic(p, std::string_view("12345")));
    CHECK(readFile(p, 4).error().code == "file.too_large");
    CHECK(readFile(dir / "missing").error().code == "file.open");
    // An empty folder is not an empty file, whatever size its file system gives it.
    REQUIRE(fs::create_directory(dir / "folder"));
    CHECK_FALSE(readFile(dir / "folder"));
    // Concurrent writers of one target: every write succeeds, the result is
    // one writer's complete content, and no temporary files are left.
    {
        std::vector<std::thread> ts;
        std::atomic<int> failures{0};
        for (int w = 0; w < 4; ++w)
            ts.emplace_back([&, w] {
                const std::string body(1000, static_cast<char>('a' + w));
                for (int i = 0; i < 50; ++i)
                    if (!writeFileAtomic(p, std::string_view(body)).ok()) ++failures;
            });
        for (auto& th : ts) th.join();
        CHECK(failures == 0);
        const std::string got = readTextFile(p).value();
        REQUIRE(got.size() == 1000);
        CHECK(got == std::string(1000, got[0]));
        int files = 0;
        for (const auto& e : fs::directory_iterator(p.parent_path())) {
            (void)e;
            ++files;
        }
        CHECK(files == 1);
    }
    CHECK(
        writeFileAtomic(dir / "sub" / "a.txt" / "not-a-dir", std::string_view("x")).error().code ==
        "file.write");
    fs::remove_all(dir);
}

TEST_CASE("files: native Unicode paths and binary bytes survive replacement") {
    const fs::path dir =
        fs::temp_directory_path() / ("supple-native-" + std::to_string(::getpid()));
    const fs::path path = dir / fs::path(std::u8string(u8"音声.wav"));
    const std::vector<std::uint8_t> first{0, 10, 13, 26, 255};
    const std::vector<std::uint8_t> second{26, 13, 10, 0};
    REQUIRE(writeFileAtomic(path, first));
    REQUIRE(readFile(path));
    CHECK(*readFile(path) == first);
    REQUIRE(writeFileAtomic(path, second));
    REQUIRE(readFile(path));
    CHECK(*readFile(path) == second);
    fs::remove_all(dir);
}

TEST_CASE("files: atomic replacement preserves an existing reader") {
    const fs::path dir =
        fs::temp_directory_path() / ("supple-reader-" + std::to_string(::getpid()));
    const fs::path path = dir / "data";
    REQUIRE(writeFileAtomic(path, std::string_view("old")));
    {
#ifdef _WIN32
        struct Reader {
            HANDLE handle;
            ~Reader() { ::CloseHandle(handle); }
        } reader{::CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
        REQUIRE(reader.handle != INVALID_HANDLE_VALUE);
        const auto replaced = writeFileAtomic(path, std::string_view("new"));
        INFO((replaced ? "ok" : replaced.error().message));
        REQUIRE(replaced);
        char old[3];
        DWORD count = 0;
        REQUIRE(::ReadFile(reader.handle, old, sizeof(old), &count, nullptr));
        const std::string previous(old, count);
#else
        std::ifstream reader(path, std::ios::binary);
        REQUIRE(reader.good());
        REQUIRE(writeFileAtomic(path, std::string_view("new")));
        const std::string previous((std::istreambuf_iterator<char>(reader)),
                                   std::istreambuf_iterator<char>());
#endif
        CHECK(previous == "old");
        CHECK(readTextFile(path).value() == "new");
    }
    fs::remove_all(dir);
}

TEST_CASE("files: Unicode failure paths stay structured") {
    const fs::path dir =
        fs::temp_directory_path() / ("supple-unicode-errors-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{dir};
    const auto name = std::u8string(u8"missing-音");
    const fs::path missing = dir / fs::path(name);
    auto read = requireError(readFile(missing));
    CHECK(read.code == "file.open");
    CHECK(read.message.find(std::string(name.begin(), name.end())) != std::string::npos);
    fs::create_directory(missing);
    auto written = writeFileAtomic(missing, "cannot replace a directory");
    REQUIRE_FALSE(written);
    CHECK(written.error().code == "file.write");
    CHECK(written.error().message.find(std::string(name.begin(), name.end())) != std::string::npos);
}

TEST_CASE("files: paths convert to and from UTF-8 text on every platform") {
    const std::string text = "voices/\xc3\xa9t\xc3\xa9-\xe9\x9f\xb3.lua";  // "voices/été-音.lua"
    const fs::path path = pathFromUtf8(text);
    CHECK(path == fs::path(u8"voices") / fs::path(u8"été-音.lua"));
    CHECK(path.filename().u8string() == u8"été-音.lua");
    CHECK(pathToUtf8(path) == text);
    CHECK(pathToUtf8(pathFromUtf8("")).empty());
    CHECK(pathFromUtf8("").empty());
}

#ifdef _WIN32
namespace {
// A handle that denies delete sharing, as a viewer, indexer or scanner might
// hold the file.
struct DenyDeleteHolder {
    HANDLE handle;
    explicit DenyDeleteHolder(const fs::path& path)
        : handle(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    void release() {
        if (handle != INVALID_HANDLE_VALUE) ::CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    ~DenyDeleteHolder() { release(); }
};
}  // namespace

TEST_CASE("files: a brief hold without delete sharing delays the replace, then it succeeds") {
    const fs::path dir = fs::temp_directory_path() / ("supple-busy-" + std::to_string(::getpid()));
    const fs::path path = dir / "data";
    REQUIRE(writeFileAtomic(path, std::string_view("old")));
    DenyDeleteHolder holder(path);
    REQUIRE(holder.handle != INVALID_HANDLE_VALUE);
    std::thread releaser([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        holder.release();
    });
    const auto replaced = writeFileAtomic(path, std::string_view("new"));
    releaser.join();
    INFO((replaced ? "ok" : replaced.error().message));
    REQUIRE(replaced);
    CHECK(readTextFile(path).value() == "new");
    std::error_code ec;
    int files = 0;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        (void)e;
        ++files;
    }
    CHECK(files == 1);
    fs::remove_all(dir, ec);
}

TEST_CASE("files: a lasting hold without delete sharing is a structured error") {
    const fs::path dir = fs::temp_directory_path() / ("supple-held-" + std::to_string(::getpid()));
    const fs::path path = dir / "data";
    REQUIRE(writeFileAtomic(path, std::string_view("old")));
    {
        DenyDeleteHolder holder(path);
        REQUIRE(holder.handle != INVALID_HANDLE_VALUE);
        const auto replaced = writeFileAtomic(path, std::string_view("new"));
        REQUIRE_FALSE(replaced);
        const Error& e = replaced.error();
        CHECK(e.code == "file.write");
        CHECK(e.message.find("another program has the file open") != std::string::npos);
        CHECK(e.path.find("data") != std::string::npos);
        CHECK(e.hint.find("close the program") != std::string::npos);
        // The previous content stays and no temporary file is left behind.
        holder.release();
        CHECK(readTextFile(path).value() == "old");
        int files = 0;
        for (const auto& entry : fs::directory_iterator(dir)) {
            (void)entry;
            ++files;
        }
        CHECK(files == 1);
    }
    // Once released the same save works.
    CHECK(writeFileAtomic(path, std::string_view("new")));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("files: retryWhileFileBusy gives up at once on other errors") {
    unsigned long error = 0;
    int attempts = 0;
    const bool ok = retryWhileFileBusy(
        fs::temp_directory_path(),
        [&] {
            ++attempts;
            ::SetLastError(ERROR_DISK_FULL);
            return false;
        },
        error);
    CHECK_FALSE(ok);
    CHECK(attempts == 1);
    CHECK(error == ERROR_DISK_FULL);
    // Access denied on a directory is not a sharing problem either.
    attempts = 0;
    CHECK_FALSE(retryWhileFileBusy(
        fs::temp_directory_path(),
        [&] {
            ++attempts;
            ::SetLastError(ERROR_ACCESS_DENIED);
            return false;
        },
        error));
    CHECK(attempts == 1);
}
#endif

TEST_CASE("writeFileNew publishes only under a free name, synced, never replacing") {
    const fs::path dir = fs::temp_directory_path() / ("supple-new-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path file = dir / "copy.bak";
    REQUIRE(writeFileNew(file, bytesOf("first")));
    CHECK(*readTextFile(file) == "first");
    auto again = writeFileNew(file, bytesOf("second"));
    REQUIRE_FALSE(again);
    CHECK(again.error().code == "file.exists");
    CHECK(*readTextFile(file) == "first");

    // Taken between the sync and the publication (another writer chose the
    // same free name): still refused, the other writer's file kept.
    const fs::path raced = dir / "raced.bak";
    std::vector<fs::path> synced;
    setFileSyncHookForTesting([&](const fs::path& p) {
        synced.push_back(p);
        if (p == raced) std::ofstream(raced) << "other";
        return true;
    });
    auto lost = writeFileNew(raced, bytesOf("mine"));
    setFileSyncHookForTesting({});
    REQUIRE_FALSE(lost);
    CHECK(lost.error().code == "file.exists");
    CHECK(*readTextFile(raced) == "other");
    CHECK(synced == std::vector<fs::path>{raced});

    // A failed sync publishes nothing.
    setFileSyncHookForTesting([](const fs::path&) { return false; });
    auto unsynced = writeFileNew(dir / "never.bak", bytesOf("x"));
    setFileSyncHookForTesting({});
    REQUIRE_FALSE(unsynced);
    CHECK_FALSE(fs::exists(dir / "never.bak"));
    std::size_t files = 0;
    for ([[maybe_unused]] const auto& e : fs::directory_iterator(dir)) ++files;
    CHECK(files == 2);  // no temporary file left behind
    fs::remove_all(dir);
}

TEST_CASE("a folder lists by name, and a missing one reports why") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-list-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir / "b");
    REQUIRE(supple::writeFileAtomic(dir / "c.txt", "c"));
    REQUIRE(supple::writeFileAtomic(dir / "a.txt", "a"));
    std::error_code ec;
    const auto entries = supple::listFolder(dir, ec);
    CHECK_FALSE(ec);
    REQUIRE(entries.size() == 3);
    CHECK(entries[0].path().filename() == "a.txt");
    CHECK(entries[1].is_directory());
    CHECK(entries[2].path().filename() == "c.txt");
    std::filesystem::remove_all(dir);
    CHECK(supple::listFolder(dir, ec).empty());
    CHECK(ec);
}

TEST_CASE("a walk shows everything below a folder and passes over what can't be read") {
    const auto dir = fs::temp_directory_path() / ("supple-walk-" + uniqueFileTag());
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            setFolderHookForTesting({});
            fs::remove_all(path);
        }
    } cleanup{dir};
    fs::create_directories(dir / "b" / "deep");
    fs::create_directories(dir / "protected");
    for (const char* name : {"a", "b/deep/d", "b/e", "protected/p", "z"})
        REQUIRE(writeFileAtomic(dir / name, "x"));
#ifndef _WIN32  // there a link needs a right that not everybody has
    fs::create_directory_symlink(dir / "b", dir / "link");
#endif
    std::vector<std::string> seen;
    const auto walk = [&](const std::function<Walk(const std::string&)>& next) {
        seen.clear();
        return walkFolder(dir, [&](const fs::directory_entry& entry, int depth) {
            const auto name = entry.path().filename().string();
            if (name != "link") seen.push_back(std::to_string(depth) + name);
            return next(name);
        });
    };
    using Names = std::vector<std::string>;
    const auto on = [](const std::string&) { return Walk::On; };
    CHECK_FALSE(walk(on));
    CHECK(seen == Names{"0a", "0b", "0protected", "0z", "1p", "1deep", "1e", "2d"});
    CHECK_FALSE(walk([](const std::string& name) { return name == "b" ? Walk::Past : Walk::On; }));
    CHECK(seen == Names{"0a", "0b", "0protected", "0z", "1p"});
    CHECK_FALSE(walk([](const std::string& name) { return name == "b" ? Walk::End : Walk::On; }));
    CHECK(seen == Names{"0a", "0b"});

    fs::path closed = dir / "protected";
    setFolderHookForTesting([&](const fs::path& folder) {
        return folder == closed ? std::make_error_code(std::errc::operation_not_permitted)
                                : std::error_code{};
    });
    CHECK_FALSE(walk(on));
    CHECK(seen == Names{"0a", "0b", "0protected", "0z", "1deep", "1e", "2d"});
    closed = dir;
    CHECK(walk(on) == std::errc::operation_not_permitted);
    CHECK(seen.empty());
}

TEST_CASE("a finished file takes a free name only") {
    struct PlainRenames {
        explicit PlainRenames(bool plain) { setPlainRenamesForTesting(plain); }
        ~PlainRenames() { setPlainRenamesForTesting(false); }
    };
    bool plain = false;
    SUBCASE("in one step") {}
    SUBCASE("where the disk knows only a rename that replaces") { plain = true; }
    const PlainRenames renames(plain);
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-move-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    REQUIRE(supple::writeFileAtomic(dir / "one", "1"));
    REQUIRE(supple::writeFileAtomic(dir / "two", "2"));
    CHECK(supple::moveFileNew(dir / "one", dir / "a"));
    CHECK_FALSE(std::filesystem::exists(dir / "one"));
    const auto taken = supple::moveFileNew(dir / "two", dir / "a");
    REQUIRE_FALSE(taken);
    CHECK(taken.error().code == "file.exists");
    CHECK(supple::readTextFile(dir / "a").value() == "1");
    CHECK(supple::readTextFile(dir / "two").value() == "2");
    CHECK(supple::moveFileNew(dir / "none", dir / "b").error().code == "file.write");
    CHECK_FALSE(std::filesystem::exists(dir / "b"));  // nor is the name left taken
    std::filesystem::remove_all(dir);
}

TEST_CASE("a finished file replaces another only through publishFile") {
    const fs::path dir =
        fs::temp_directory_path() /
        fs::path(u8"supple-publish-音-" + fs::path(std::to_string(getpid())).u8string());
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path temp = dir / "render.tmp", target = dir / "render.wav";
    std::ofstream(target, std::ios::binary) << "first";
    std::ofstream(temp, std::ios::binary) << "second";
    REQUIRE(publishFile(temp, target));
    CHECK_FALSE(fs::exists(temp));
    CHECK(*readTextFile(target) == "second");

    const auto missing = publishFile(temp, target);
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == "file.write");
    CHECK(*readTextFile(target) == "second");
    fs::remove_all(dir);
}

TEST_CASE("openRegular creates, appends and refuses links, folders and taken names") {
    const fs::path dir = fs::temp_directory_path() / ("supple-open-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path file = dir / "a.bin", link = dir / "link.bin";
    std::error_code error;
    std::FILE* made = openRegular(file, FileOpen::Create, error);
    REQUIRE(made);
    CHECK_FALSE(error);
    CHECK(std::fwrite("abcd", 1, 4, made) == 4);
    CHECK(std::fclose(made) == 0);
    CHECK_FALSE(openRegular(file, FileOpen::Create, error));
    CHECK(error == std::errc::file_exists);
    CHECK_FALSE(openRegular(file, FileOpen::Append, error));
    CHECK(error == std::errc::file_exists);

    std::FILE* update = openRegular(file, FileOpen::Update, error);
    REQUIRE(update);
    CHECK(std::fwrite("X", 1, 1, update) == 1);
    CHECK(std::fclose(update) == 0);
    CHECK(*readTextFile(file) == "Xbcd");

    std::FILE* journal = openRegular(dir / "journal", FileOpen::Append, error);
    REQUIRE(journal);
    CHECK(std::fputs("one", journal) >= 0);
    std::fseek(journal, 0, SEEK_SET);
    CHECK(std::fputs("two", journal) >= 0);
    CHECK(std::fclose(journal) == 0);
    CHECK(*readTextFile(dir / "journal") == "onetwo");

    CHECK_FALSE(openRegular(dir, FileOpen::Read, error));
    CHECK(error);
    CHECK_FALSE(openRegular(dir, FileOpen::ReadLinked, error));
    CHECK(error);
    CHECK_FALSE(openRegular(dir / "missing", FileOpen::Read, error));
    CHECK(error == std::errc::no_such_file_or_directory);
    fs::create_symlink(file, link, error);
    if (!error) {
        CHECK_FALSE(openRegular(link, FileOpen::Read, error));
        CHECK(error);
        std::FILE* linked = openRegular(link, FileOpen::ReadLinked, error);
        REQUIRE(linked);
        char text[4]{};
        CHECK(std::fread(text, 1, 4, linked) == 4);
        CHECK(std::string(text, 4) == "Xbcd");
        CHECK(std::fclose(linked) == 0);
        CHECK(readRegularFile(link, 100)->size() == 4);
    }
    const auto folder = readRegularFile(dir, 100);
    REQUIRE_FALSE(folder);
    CHECK(folder.error().code == "file.not_regular");
    const auto large = readRegularFile(file, 3);
    REQUIRE_FALSE(large);
    CHECK(large.error().code == "file.too_large");
    fs::remove_all(dir);
}

TEST_CASE("a file's identity follows links and changes with its contents") {
    const fs::path dir = fs::temp_directory_path() / ("supple-id-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path a = dir / "a", b = dir / "b";
    std::ofstream(a) << "same";
    std::ofstream(b) << "same";
    const auto first = fileIdentity(a, true);
    REQUIRE(first);
    CHECK(fileIdentity(a, true) == first);
    CHECK(fileIdentity(b, true) != first);
    CHECK_FALSE(fileIdentity(dir / "missing"));
    // An open file is known by what it is, whatever has its name.
    std::error_code error;
    std::FILE* open = openRegular(a, FileOpen::Read, error);
    REQUIRE(open);
    CHECK(fileIdentity(open) == fileIdentity(a));
    CHECK(fileIdentity(open, true) == first);
    CHECK(streamSize(open) == 4);
    CHECK(seekStream(open, 1, SEEK_SET));
    CHECK(streamPosition(open) == 1);
    const auto was = fileIdentity(a);
    fs::rename(a, dir / "c");
    std::ofstream(a) << "same";
    CHECK(fileIdentity(open) == was);
    CHECK(fileIdentity(open) != fileIdentity(a));
    CHECK(std::fclose(open) == 0);
    std::ofstream(a) << "longer";
    CHECK(fileIdentity(a) != fileIdentity(b));
    CHECK(fileIdentity(a, true) != first);
    fs::remove_all(dir);
}

TEST_CASE("a file gets a second name, and never one that is taken") {
    const fs::path dir = fs::temp_directory_path() / ("supple-link-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::ofstream(dir / "a") << "one file";
    std::ofstream(dir / "b") << "another";
    if (const auto linked = linkFile(dir / "a", dir / "c"); linked) {
        CHECK(fileIdentity(dir / "a") == fileIdentity(dir / "c"));
        CHECK(linkFile(dir / "a", dir / "b").error().code == "file.exists");
        CHECK(linkFile(dir / "missing", dir / "d").error().code == "file.link");
        fs::remove(dir / "a");
        CHECK(*readTextFile(dir / "c") == "one file");
    } else {
        CHECK(linked.error().code == "file.link");  // a disk without links
    }
    CHECK(*readTextFile(dir / "b") == "another");
    setPlainRenamesForTesting(true);
    CHECK(linkFile(dir / "b", dir / "e").error().code == "file.link");
    setPlainRenamesForTesting(false);
    CHECK_FALSE(fs::exists(dir / "e"));
    fs::remove_all(dir);
}

TEST_CASE("a cloned file is a copy of its own, and a volume that can't clone leaves it empty") {
    const fs::path dir = fs::temp_directory_path() / ("supple-clone-" + std::to_string(getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string text(300'001, 'x');  // ends within a cluster
    REQUIRE(writeFileAtomic(dir / "from", text));
    std::ofstream(dir / "to").flush();
    const bool cloned = cloneFile(dir / "from", dir / "to");
    MESSAGE(std::string(cloned ? "this volume clones" : "this volume does not clone"));
    CHECK(*readTextFile(dir / "to") == (cloned ? text : std::string()));
    std::ofstream(dir / "to", std::ios::app) << "more";
    CHECK(*readTextFile(dir / "from") == text);
    std::ofstream(dir / "other").flush();
    CHECK_FALSE(cloneFile(dir / "missing", dir / "other"));
    CHECK_FALSE(cloneFile(dir / "from", dir / "missing"));
    setPlainRenamesForTesting(true);
    CHECK_FALSE(cloneFile(dir / "from", dir / "other"));
    setPlainRenamesForTesting(false);
    CHECK(fs::file_size(dir / "other") == 0);
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 3);
    fs::remove_all(dir);
}

TEST_CASE("file tags never repeat") {
    const auto first = uniqueFileTag(), second = uniqueFileTag();
    CHECK(first != second);
    CHECK(first.starts_with(std::to_string(getpid()) + "-"));
}

TEST_CASE("a file written a run at a time appears whole or not at all") {
    const fs::path dir = fs::temp_directory_path() / ("supple-runs-" + std::to_string(getpid()));
    fs::remove_all(dir);
    const fs::path file = dir / "new" / "a.bin";
    const auto bytes = [](std::string_view text) {
        return std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    };
    {
        auto writer = FileWriter::create(file);
        REQUIRE(writer);
        REQUIRE(writer->write(bytes("size")));
        REQUIRE(writer->write(bytes("body")));
        REQUIRE(writer->patch(1, bytes("IZ")));
        REQUIRE(writer->write(bytes("end")));
        CHECK_FALSE(fs::exists(file));
        FileWriter moved = std::move(*writer);
        REQUIRE(moved.finish());
    }
    CHECK(*readTextFile(file) == "sIZebodyend");
    {
        auto writer = FileWriter::create(file);
        REQUIRE(writer);
        REQUIRE(writer->write(bytes("given up")));
    }
    CHECK(*readTextFile(file) == "sIZebodyend");
    {
        auto writer = FileWriter::create(file);
        REQUIRE(writer);
        REQUIRE(writer->write(bytes("not in its place")));
        CHECK(writer->finishNew().error().code == "file.exists");
    }
    CHECK(*readTextFile(file) == "sIZebodyend");
    // A failed sync leaves neither the file nor its beginnings.
    setFileSyncHookForTesting([](const fs::path&) { return false; });
    auto refused = FileWriter::create(file);
    REQUIRE(refused);
    REQUIRE(refused->write(bytes("lost")));
    CHECK(refused->finish().error().code == "file.write");
    setFileSyncHookForTesting({});
    CHECK(*readTextFile(file) == "sIZebodyend");
    std::error_code error;
    CHECK(listFolder(dir / "new", error).size() == 1);
    ByteBuffer buffer;
    REQUIRE(buffer.write(bytes("abc")));
    REQUIRE(buffer.patch(0, bytes("X")));
    REQUIRE(buffer.write(bytes("d")));
    CHECK(std::string(buffer.bytes.begin(), buffer.bytes.end()) == "Xbcd");
    // A file where a folder has to be.
    CHECK(FileWriter::create(file / "b.bin").error().code == "file.write");
    fs::remove_all(dir);
}

TEST_CASE("a scratch file is read back, and nothing of it stays") {
    const fs::path dir = fs::temp_directory_path() / ("supple-scratch-" + std::to_string(getpid()));
    fs::remove_all(dir);
    std::error_code error;
    CHECK_FALSE(openScratch(dir / "missing", error));
    CHECK(error);
    fs::create_directories(dir);
    std::FILE* scratch = openScratch(dir, error);
    REQUIRE(scratch);
    CHECK_FALSE(error);
    CHECK(std::fwrite("abcd", 1, 4, scratch) == 4);
    REQUIRE(seekStream(scratch, 1, SEEK_SET));
    char text[2]{};
    CHECK(std::fread(text, 1, 2, scratch) == 2);
    CHECK(std::string(text, 2) == "bc");
#ifndef _WIN32
    // Not even a process that is killed leaves it.
    CHECK(listFolder(dir, error).empty());
#endif
    CHECK(std::fclose(scratch) == 0);
    CHECK(listFolder(dir, error).empty());
    fs::remove_all(dir);
}
