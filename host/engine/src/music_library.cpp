// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A user library of ordinary, editable Lua files. Listing, fetching and
// saving are inert. There is no path lookup in a score or a saved take.
#include "music_library.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "media_files.h"
#include "music_automation.h"
#include "session_lock.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/json/utf8.h"

namespace supple::engine::music_code {
namespace {
using json::Value;
using Controls = std::map<std::string, double>;
constexpr std::string_view kPrefix = "-- @music ";
constexpr std::size_t kHeaderBytes = 32768;
constexpr std::size_t kSourceBytes = 65536;
constexpr std::size_t kNameBytes = 96;
constexpr std::size_t kAboutBytes = 256;

fs::path directory(const EngineApp& host) {
    const auto& options = host.options();
    return options.musicDir.empty() ? options.workdir / "music-code" : options.musicDir;
}
std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}
fs::path pathFor(const fs::path& dir, const std::string& name) {
    const auto leaf = name + ".lua";
    return dir / std::u8string(leaf.begin(), leaf.end());
}
std::string folded(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}
bool clean(std::string_view text) {
    return json::firstInvalidUtf8(text) == text.npos &&
           std::none_of(text.begin(), text.end(),
                        [](unsigned char c) { return c < 32 || c == 127; });
}
bool reserved(std::string_view name) {
    auto base = folded(std::string(name.substr(0, name.find('.'))));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    if (base == "con" || base == "prn" || base == "nul" || base == "aux" || base == "conin$" ||
        base == "conout$")
        return true;
    if (!base.starts_with("com") && !base.starts_with("lpt")) return false;
    const auto number = base.substr(3);
    return (number.size() == 1 && number.front() >= '0' && number.front() <= '9') ||
           number == "¹" || number == "²" || number == "³";
}
Status validName(const std::string& name) {
    if (name.empty() || name.size() > kNameBytes || !clean(name) || name.front() == '.' ||
        name.front() == ' ' || name.back() == '.' || name.back() == ' ' ||
        name.find_first_of("/\\:*?\"<>|") != name.npos || reserved(name))
        return Error("music.library.name", "choose a portable library name", "/name",
                     "use 1 to 96 UTF-8 bytes without path punctuation, leading or trailing dots "
                     "or spaces, or device names");
    return {};
}
Status valid(const LibraryScore& score) {
    if (score.language != music::kLanguage)
        return Error("music.language", "unsupported library language", "/language",
                     "open the file with a build that understands its score language");
    if (score.source.empty() || score.source.size() > kSourceBytes ||
        score.source.find('\0') != std::string::npos ||
        json::firstInvalidUtf8(score.source) != std::string::npos)
        return Error("music.source", "invalid music source", "/source",
                     "supply 1 to 65536 UTF-8 bytes without NUL");
    if (score.about.size() > kAboutBytes || !clean(score.about))
        return Error("music.library.about", "invalid description", "/about",
                     "use one line up to 256 UTF-8 bytes");
    if (score.controls.size() > 64)
        return Error("music.control", "too many saved controls", "/controls",
                     "use at most 64 names");
    for (const auto& [key, value] : score.controls)
        if (key.empty() || key.size() > 64 || key.find('\0') != key.npos ||
            json::firstInvalidUtf8(key) != key.npos || !std::isfinite(value))
            return Error("music.control", "invalid saved control", "/controls",
                         "use a name of 1 to 64 UTF-8 bytes without NUL and a finite value");
    return {};
}
const auto& headerSchema() {
    static const auto result =
        schema::object<LibraryScore>("music_header")
            .field("schema", &LibraryScore::schema,
                   schema::string().pattern("^supple\\.music-source/1\\.0$",
                                            "supple.music-source/1.0"))
            .field("language", &LibraryScore::language)
            .field("about", &LibraryScore::about)
            .defaultValue("")
            .field("length", &LibraryScore::length, schema::number().exclusiveMin(0).max(4096))
            .defaultValue(4.)
            .field("seed", &LibraryScore::seed, schema::integerOf<int>().min(0))
            .defaultValue(1)
            .field("controls", &LibraryScore::controls, schema::mapOf<double>(schema::number()))
            .defaultValue(Controls{})
            .field("material", &LibraryScore::material)
            .defaultValue(false)
            .build();
    return result;
}
// Stop only at a standalone line comment. A marker in a long string or
// disabled example must not turn an insert into an unterminated comment.
std::size_t functionsEnd(std::string_view s) {
    constexpr std::string_view marker = "-- @example";
    if (s.find(marker) == s.npos) return 0;
    auto longEnd = [&](std::size_t at) {
        if (at >= s.size() || s[at] != '[') return at;
        const auto open = s.find_first_not_of('=', at + 1);
        if (open == s.npos || s[open] != '[') return at;
        const auto width = open - at + 1;
        for (auto pos = s.find(']', open + 1); pos != s.npos; pos = s.find(']', pos + 1)) {
            const auto end = s.find_first_not_of('=', pos + 1);
            if (end == s.npos) break;
            if (s[end] == ']' && end - pos + 1 == width) return end + 1;
        }
        return s.size();
    };
    std::size_t line = 0;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '\n' || s[i] == '\r') {
            line = ++i;
        } else if (s[i] == '\'' || s[i] == '"') {
            const char quote = s[i++];
            while (i < s.size()) {
                const char ch = s[i++];
                if (ch == quote || ch == '\n' || ch == '\r') break;
                if (ch != '\\' || i == s.size()) continue;
                const char escape = s[i++];
                if (escape == 'z') {
                    while (i < s.size() && (s[i] == ' ' || (s[i] >= '\t' && s[i] <= '\r'))) ++i;
                } else if (escape == '\r' && i < s.size() && s[i] == '\n')
                    ++i;
            }
        } else if (s.substr(i, 2) == "--") {
            const auto end = longEnd(i + 2);
            if (end != i + 2) {
                i = end;
                continue;
            }
            const auto eol = std::min(s.size(), s.find_first_of("\r\n", i));
            if (s.substr(i, marker.size()) == marker &&
                s.substr(line, i - line).find_first_not_of(" \t") == s.npos &&
                s.substr(i + marker.size(), eol - i - marker.size()).find_first_not_of(" \t") ==
                    s.npos)
                return s.substr(0, line).find_first_not_of(" \t\r\n") == s.npos ? 0 : line;
            i = eol;
        } else if (const auto end = longEnd(i); end != i)
            i = end;
        else
            ++i;
    }
    return 0;
}
struct Document {
    LibraryScore score;
    Value header = Value::object();
    std::string bytes;
};
Error badHeader() {
    return Error("music.library.header", "unreadable music settings", "/name",
                 "check the first -- @music line, or remove it to use the defaults");
}
Result<Document> decode(std::string bytes) {
    Document d;
    std::string_view body(bytes);
    if (body.starts_with("\xef\xbb\xbf")) body.remove_prefix(3);
    if (body.starts_with(kPrefix)) {
        const auto end = body.find('\n');
        if (end == body.npos || end > kHeaderBytes) return badHeader();
        auto header = json::parse(body.substr(kPrefix.size(), end - kPrefix.size()));
        if (!header) return badHeader();
        schema::DecodeOptions options;
        options.unknownMembers = schema::UnknownMembers::Ignore;
        auto decoded = headerSchema().decode(*header, options);
        if (!decoded) return badHeader();
        d.score = std::move(*decoded);
        d.header = std::move(*header);
        body.remove_prefix(end + 1);
    }
    d.score.source = std::string(body);
    SUPPLE_TRY(valid(d.score));
    d.score.functions = functionsEnd(body);
    d.score.hash = "sha256:" + sha256Hex(bytes);
    d.bytes = std::move(bytes);
    return d;
}

Result<std::string> encode(const LibraryScore& score, Value header) {
    SUPPLE_TRY(valid(score));
    // Carry unrecognised header fields through a guarded replacement.
    for (auto key : {"schema", "language", "about", "length", "seed", "controls", "material"})
        header.asObject().erase(key);
    const auto settings = headerSchema().encode(score);
    for (const auto& field : settings.asObject()) header[field.key] = field.value;
    auto first = std::string(kPrefix) + json::writeCompact(header);
    if (first.size() > kHeaderBytes)
        return Error("music.library.header", "the library header exceeds 32 KiB", "/controls",
                     "use shorter control names or save under a new name");
    return first + "\n" + score.source;
}

Result<fs::file_type> typeOf(const fs::path& path) {
    std::error_code ec;
    const auto st = fs::symlink_status(path, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return Error("music.library.access", ec.message(), "/name",
                     "check access to the music folder");
    return st.type();
}
Status checkFolder(const fs::path& folder, bool create) {
    auto type = typeOf(folder);
    if (!type) return type.error();
    if (*type == fs::file_type::not_found && !create) return {};
    if (*type == fs::file_type::not_found) {
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec)
            return Error("music.library.access", ec.message(), "/name",
                         "choose a writable music folder");
        type = typeOf(folder);
        if (!type) return type.error();
    }
    if (*type != fs::file_type::directory)
        return Error("music.library.access", "the music library needs its own directory", "/name",
                     "use a folder without a link at its location");
    return {};
}
Result<Document> read(const fs::path& dir, const std::string& name) {
    SUPPLE_TRY(validName(name));
    const auto path = pathFor(dir, name);
    auto kind = typeOf(path);
    if (!kind) return kind.error();
    if (*kind == fs::file_type::not_found)
        return Error("music.library.missing", "no such music program", "/name",
                     "choose a name from music.library.list");
    if (*kind != fs::file_type::regular || !detail::resolvedInside(dir, path))
        return Error("music.library.path", "unavailable music file", "/name",
                     "choose a regular .lua file in the music folder");
    auto bytes = readTextFile(path, kHeaderBytes + kSourceBytes + 4);
    if (!bytes) {
        auto error = bytes.error();
        error.path = "/name";
        error.hint = error.code == "file.too_large"
                         ? "keep the program within 64 KiB and the settings header within 32 KiB"
                         : "check the program file and its read permissions";
        return error;
    }
    return decode(std::move(*bytes));
}

Value summary(const std::string& name, const LibraryScore& score) {
    return Value::object({{"name", name},
                          {"about", score.about},
                          {"hash", score.hash},
                          {"language", score.language},
                          {"length", score.length},
                          {"seed", score.seed},
                          {"material", score.material},
                          {"has_functions", score.functions > 0}});
}

struct List {
    std::string after, search;
    int limit = 64;
};
struct Get {
    std::string name, part = "all";
};
struct Save {
    std::string name;
    std::optional<std::string> source, item, automation, expect, about;
    std::optional<double> length;
    std::optional<int> seed;
    std::optional<Controls> controls;
    std::optional<bool> material;
};

// Bound the page and its reads even if a folder holds many large programs.
// Invalid files consume slots too. A bad entry never hides a later page.
Result<std::set<std::string>> names(const fs::path& dir, const List& query) {
    std::set<std::string> result;
    const auto search = folded(query.search);
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    if (ec == std::errc::no_such_file_or_directory) return result;
    for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
        if (it->path().extension() != ".lua") continue;
        const auto name = utf8(it->path().stem());
        if (name <= query.after || json::firstInvalidUtf8(name) != name.npos ||
            folded(name).find(search) == std::string::npos)
            continue;
        result.insert(name);
        if (result.size() > static_cast<std::size_t>(query.limit + 1))
            result.erase(std::prev(result.end()));
    }
    if (ec)
        return Error("music.library.access", ec.message(), "/name",
                     "check access to the music folder");
    return result;
}
Result<Value> list(const List& query, Context& ctx) {
    const auto dir = directory(app(ctx));
    SUPPLE_TRY(checkFolder(dir, false));
    auto page = names(dir, query);
    if (!page) return page.error();
    Value out = Value::object(
        {{"directory", utf8(dir)}, {"entries", Value::array()}, {"skipped", Value::array()}});
    if (page->size() > static_cast<std::size_t>(query.limit)) {
        page->erase(std::prev(page->end()));
        out["next"] = *page->rbegin();
    }
    for (const auto& name : *page) {
        auto d = read(dir, name);
        if (d)
            out["entries"].push_back(summary(name, d->score));
        else
            out["skipped"].push_back(
                Value::object({{"name", name}, {"message", d.error().message}}));
    }
    return out;
}
Result<Value> get(const Get& args, Context& ctx) {
    auto score = readLibraryScore(app(ctx), args.name);
    if (!score) return score.error();
    auto out = summary(args.name, *score);
    if (args.part == "functions") {
        if (!score->functions)
            return Error("music.library.functions", "no reusable section", "/part",
                         "put the functions above a line containing only -- @example");
        score->source.resize(score->functions);
    }
    out["source"] = std::move(score->source);
    out["controls"] = Value::object();
    for (const auto& [name, value] : score->controls) out["controls"][name] = value;
    return out;
}
Result<LibraryScore> capture(const Save& args, EngineApp& host) {
    if (args.source.has_value() + args.item.has_value() + args.automation.has_value() != 1)
        return Error("music.source", "choose one source for the library", "/source",
                     "give source, item for its active take or automation_item for a curve");
    LibraryScore score;
    if (args.item || args.automation) {
        const auto s = host.view();
        const model::MusicRecipe* saved = nullptr;
        if (args.automation) {
            auto id = generatedCurve(s, *args.automation);
            if (!id) return id.error();
            saved = &*s.autoItems.find(*id)->music;
        } else {
            auto id = existing<model::Item>(s, *args.item, "/item");
            if (!id) return id.error();
            const auto& active = s.items.find(*id)->activeTake;
            const auto* take = active ? s.takes.find(*active) : nullptr;
            if (!take || !take->music)
                return Error("music.missing", "this take has no program", "/item",
                             "select a take made with music code");
            saved = &*take->music;
        }
        const auto& recipe = *saved;
        score.source = recipe.source;
        score.language = recipe.language;
        score.seed = recipe.seed;
        score.length = recipe.length;
        score.material = recipe.input.has_value();
        for (const auto& c : recipe.controls)
            if (c.value != c.initial) score.controls[c.name] = c.value;
    } else
        score.source = *args.source;
    if (args.about) score.about = *args.about;
    if (args.seed) score.seed = *args.seed;
    if (args.length) score.length = *args.length;
    if (args.material) score.material = *args.material;
    if (args.controls)
        for (const auto& [name, value] : *args.controls) score.controls[name] = value;
    SUPPLE_TRY(valid(score));
    score.functions = functionsEnd(score.source);
    return score;
}

Status publishNew(const fs::path& path, const std::string& text) {
    return writeFileNew(path, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}
// A failed directory checkpoint after the rename is not a failed edit.
// Verify the published bytes before reporting success with a warning.
Status published(Status status, const fs::path& path, const std::string& bytes, bool& uncertain) {
    if (status || status.error().code != "file.sync_published") return status;
    auto type = typeOf(path);
    if (type && *type == fs::file_type::regular) {
        auto actual = readTextFile(path, kHeaderBytes + kSourceBytes + 4);
        if (actual && *actual == bytes) {
            uncertain = true;
            return {};
        }
    }
    return status;
}

Status archive(const fs::path& history, const Document& document, bool& uncertain) {
    const auto dest = history / (document.score.hash.substr(7) + ".lua");
    auto written = published(publishNew(dest, document.bytes), dest, document.bytes, uncertain);
    if (written || written.error().code != "file.exists") return written;
    auto type = typeOf(dest);
    if (type && *type == fs::file_type::regular && detail::resolvedInside(history, dest)) {
        auto saved = readTextFile(dest, kHeaderBytes + kSourceBytes + 4);
        if (saved && *saved == document.bytes) return {};
    }
    return Error("music.library.history", "cannot preserve the previous file", "/name",
                 "check the library's .history folder or use a new name");
}
Error changed() {
    return Error("music.library.changed", "the saved program has changed", "/expect_hash",
                 "read the latest source and compare it with your draft, or save under a new name");
}

Result<Value> save(const Save& args, Context& ctx) {
    SUPPLE_TRY(validName(args.name));
    auto& host = app(ctx);
    auto score = capture(args, host);
    if (!score) return score.error();
    const auto dir = directory(host);
    const auto file = pathFor(dir, args.name);
    const auto history = dir / ".history";
    SUPPLE_TRY(checkFolder(dir, true));
    SUPPLE_TRY(checkFolder(history, true));
    if (!detail::resolvedInside(dir, history) || !detail::resolvedInside(dir, file))
        return Error("music.library.path", "the library path leads outside its folder", "/name",
                     "use a regular file and directory in the music library");
    // Serialise the comparison and publication across local hosts. Leave
    // the lock inode in place when releasing it. External text editors do
    // not take this lock, so preserve the prior file before replacing it.
    auto lock = detail::SessionLock::tryAcquire(history);
    if (!lock)
        return Error("music.library.busy", "cannot lock the music library", "/name",
                     "check write access and retry after the other save finishes");
    const auto wanted = folded(args.name);
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator{};
         it.increment(ec)) {
        const auto leaf = utf8(it->path().filename());
        if (leaf != args.name + ".lua" && folded(leaf) == wanted + ".lua")
            return Error("music.library.name",
                         "another program has this name with different casing", "/name",
                         "use its exact name or a distinct name");
    }
    if (ec)
        return Error("music.library.access", ec.message(), "/name",
                     "check access to the music library");
    auto type = typeOf(file);
    if (!type) return type.error();
    std::optional<Document> old;
    if (*type != fs::file_type::not_found) {
        auto document = read(dir, args.name);
        if (!document) return document.error();
        old = std::move(*document);
    }
    if (args.expect && (!old || *args.expect != old->score.hash)) return changed();
    if (old && args.expect) {
        if (!args.about) score->about = old->score.about;
        if (args.source) {
            if (!args.length) score->length = old->score.length;
            if (!args.seed) score->seed = old->score.seed;
            if (!args.controls) score->controls = old->score.controls;
            if (!args.material) score->material = old->score.material;
        }
    }
    auto bytes = encode(*score, old ? old->header : Value::object());
    if (!bytes) return bytes.error();
    const bool same = old && old->bytes == *bytes;
    bool uncertain = false;
    if (!same && old) {
        if (!args.expect)
            return Error("music.library.exists", "a program already has this name", "/name",
                         "choose a new name or read it with music.library.get before replacing it");
        SUPPLE_TRY(archive(history, *old, uncertain));
        auto latest = read(dir, args.name);
        if (!latest || latest->bytes != old->bytes) return changed();
        SUPPLE_TRY(published(writeFileAtomic(file, *bytes), file, *bytes, uncertain));
    } else if (!old) {
        SUPPLE_TRY(published(publishNew(file, *bytes), file, *bytes, uncertain));
    }
    score->hash = "sha256:" + sha256Hex(*bytes);
    auto out = summary(args.name, *score);
    if (uncertain)
        out["warning"] =
            "The program was saved, but a storage sync failed. Back up the file before shutting "
            "down.";
    out["reused"] = same;
    if (!same && old) out["previous_hash"] = old->score.hash;
    return out;
}
}  // namespace

Result<LibraryScore> readLibraryScore(const EngineApp& host, const std::string& name) {
    const auto dir = directory(host);
    SUPPLE_TRY(checkFolder(dir, false));
    auto doc = read(dir, name);
    if (!doc) return doc.error();
    return std::move(doc->score);
}

void registerLibrary(cmd::Registry& registry) {
    const auto title =
        schema::string().minLength(1).maxLength(96).doc("Program name without .lua.");
    {
        Command<List, Value> cmd("music.library.list", Kind::Query);
        cmd.args =
            schema::object<List>("music_library_list")
                .field("search", &List::search,
                       schema::string().maxLength(96).doc("Part of a name, ignoring ASCII case."))
                .defaultValue("")
                .field("after", &List::after,
                       schema::string().doc("Continue after the previous next value."))
                .defaultValue("")
                .field("limit", &List::limit, schema::integerOf<int>().min(1).max(128))
                .defaultValue(64)
                .build();
        cmd.summary = "Browse saved music programs without running them.";
        cmd.description =
            "Each entry gives its name, hash, length, seed, description and whether it has "
            "functions or used material. Check skipped for invalid files and pass next as after "
            "for another page.";
        cmd.tags = {"music", "library"};
        cmd.examples = {{"Find glass sounds", j(R"({"search":"glass"})"), Value("<any>"), "empty"}};
        cmd.run = list;
        registry.add(std::move(cmd));
    }
    {
        Command<Get, Value> cmd("music.library.get", Kind::Query);
        cmd.args = schema::object<Get>("music_library_get")
                       .field("name", &Get::name, title)
                       .field("part", &Get::part,
                              schema::string().pattern("^(all|functions)$", "all or functions"))
                       .defaultValue("all")
                       .build();
        cmd.summary = "Read editable music source and settings, or just its functions.";
        cmd.description =
            "The full score excludes the settings header. part functions returns the text before "
            "-- @example. The file hash guards a subsequent save. No music runs.";
        cmd.tags = {"music", "library"};
        cmd.errors = {
            {"music.library.missing", "no such program", "choose a name from music.library.list"}};
        cmd.examples = {{"Read a saved phrase", j(R"({"name":"First motif"})"), Value("<any>"),
                         "music_library"}};
        cmd.run = get;
        registry.add(std::move(cmd));
    }
    {
        Command<Save, Value> cmd("music.library.save", Kind::Action);
        cmd.args =
            schema::object<Save>("music_library_save")
                .field("name", &Save::name, title)
                .field("source", &Save::source, schema::string().minLength(1).maxLength(65536))
                .field("item", &Save::item,
                       idArg("it", "copy this take's program and settings without the recording"))
                .field("automation_item", &Save::automation,
                       idArg("ai", "Copy a drawing's program and settings."))
                .field("about", &Save::about, schema::string().maxLength(256))
                .field("length", &Save::length, schema::number().exclusiveMin(0).max(4096))
                .field("seed", &Save::seed, schema::integerOf<int>().min(0))
                .field("controls", &Save::controls, schema::mapOf<double>(schema::number()))
                .field("material", &Save::material,
                       schema::boolean().doc("Suggest choosing a recording. No binding is saved."))
                .field("expect_hash", &Save::expect,
                       schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                                "a program hash from music.library.get"))
                .build();
        cmd.summary = "Save a reusable Lua score or an active take’s program to the library.";
        cmd.description =
            "Give source, item or automation_item. No execution or project edit. The library "
            "stores source, length, "
            "seed and controls, never a recording or project reference. Replacing different "
            "contents requires expect_hash from music.library.get. Project undo does not change "
            "library files.";
        cmd.tags = {"music", "library"};
        cmd.errors = {{"music.library.exists", "a different program uses this name",
                       "choose a new name or inspect it before replacing"},
                      {"music.library.changed", "the name no longer holds the expected file",
                       "read the new source or save a copy"}};
        cmd.examples = {{"Keep a simple motif",
                         j(R"json({"name":"First motif","source":"note(0,'D4',1)"})json"),
                         Value("<any>"), "empty"}};
        cmd.run = save;
        registry.add(std::move(cmd));
    }
}
}  // namespace supple::engine::music_code
