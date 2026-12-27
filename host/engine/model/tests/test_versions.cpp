// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/sha256.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/model/versions.h>
#include <supple/test/result.h>
#include <algorithm>
#include <random>

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer) && \
    !__has_feature(memory_sanitizer)
#define SUPPLE_MEMORY_LIMIT_TEST 1
#endif
#else
#define SUPPLE_MEMORY_LIMIT_TEST 1
#endif
#endif
#if SUPPLE_MEMORY_LIMIT_TEST
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fstream>
#endif

using namespace supple;
using namespace supple::model;

namespace supple::model {
struct VersionStoreAccountingTest {
    static std::uint64_t recount(const VersionStore& store) {
        VersionStore copy = store;
        copy.retainedSize_.reset();
        return copy.retainedBytes();
    }
    static void reset(VersionStore& store) {
        store.retainedSize_.reset();
        store.collectionNeeded_ = true;
    }
};
}  // namespace supple::model

namespace {

// A toy command language for the replayer: track.add {name}, track.set
// {track, volume_db?, mute?}, track.remove {track}.
Result<Replayed> apply(const Session& base, const RecordedTxn& recorded, std::uint64_t version) {
    EditTxn t(base, version);
    std::vector<Id> created;
    for (std::size_t k = 0; k < recorded.size; ++k) {
        const auto resolved = recorded.at(k, created);
        if (!resolved) return resolved.error();
        const Invocation& i = *resolved;
        if (i.command == "track.add") {
            Track tr;
            tr.name = i.args.find("name")->asString();
            tr.parent = kMaster;
            const Id id = t.create(tr);
            t.modify<Track>(kMaster, [&](Track& m) { m.children.push_back(id); });
            created.push_back(id);
        } else if (i.command == "track.set" || i.command == "track.remove") {
            auto id = Id::parse(i.args.find("track")->asString());
            if (!id || !t.exists<Track>(*id))
                return Error("track.unknown", "no such track", "/track");
            if (i.command == "track.remove") {
                t.modify<Track>(kMaster, [&](Track& m) {
                    m.children.erase(std::find(m.children.begin(), m.children.end(), *id));
                });
                t.remove<Track>(*id);
            } else {
                t.modify<Track>(*id, [&](Track& tr) {
                    if (const auto* n = i.args.find("name")) tr.name = n->asString();
                    if (const auto* v = i.args.find("volume_db")) tr.volumeDb = v->asDouble();
                    if (const auto* m = i.args.find("mute")) tr.mute = m->asBool();
                });
            }
        } else {
            return Error("command.unknown", "unknown command " + i.command);
        }
    }
    auto changes = t.changes();
    auto s = t.commit();
    if (!s) return std::move(s).error();
    return Replayed{std::move(*s), std::move(changes), std::move(created)};
}

// The toy commands' argument schemas: "track" is an ID, "name" is text. track.set sets each of its
// values on its own.
CommandShape schemas(std::string_view command) {
    static const json::Value add =
        json::parse(R"({"type": "object", "properties": {"name": {"type": "string"}}})").value();
    static const json::Value set = json::parse(R"({"type": "object", "properties": {
        "track": {"type": "string", "pattern": "^tr_[0-9]+$"}, "name": {"type": "string"},
        "volume_db": {"type": "number"}, "mute": {"type": "boolean"}}, "required": ["track"]})")
                                       .value();
    if (command == "track.add") return &add;
    if (command == "track.remove") return &set;
    CommandShape shape;
    if (command == "track.set") {
        shape = &set;
        shape.values = {"name", "volume_db", "mute"};
    }
    return shape;
}

Invocation inv(std::string command, std::string_view args) {
    return {std::move(command), json::parse(args).value()};
}

// Runs invocations on the current head and commits them.
std::uint64_t run(VersionStore& vs, std::vector<Invocation> invs, std::string key = {}) {
    auto r = requireValue(apply(*vs.head(), invs, vs.nextVersion()));
    TxnRecord txn{invs.front().command, "test", invs, std::move(key)};
    return requireValue(
        vs.commit(std::move(r.session), txn, std::move(r.changes), std::move(r.created)));
}

const Track* track(const VersionStore& vs, std::string_view branch, std::string_view id) {
    return vs.head(branch)->tracks.find(*Id::parse(id));
}

}  // namespace

TEST_CASE("undo and redo are linear per branch; a new edit clears redo") {
    VersionStore vs(Session::create());
    CHECK_FALSE(vs.canUndo());
    CHECK(vs.undo().error().code == "history.nothing_to_undo");
    run(vs, {inv("track.add", R"({"name": "A"})")});
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -3})")});
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -6})")});
    CHECK(track(vs, "main", "tr_1")->volumeDb == -6.0);
    REQUIRE(vs.undo());
    REQUIRE(vs.undo());
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
    REQUIRE(vs.redo());
    CHECK(track(vs, "main", "tr_1")->volumeDb == -3.0);
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    CHECK_FALSE(vs.canRedo());
    CHECK(vs.redo().error().code == "history.nothing_to_redo");
    CHECK(vs.history().size() == 4);  // mute, -3, add, initial
    REQUIRE(vs.undo());
    REQUIRE(vs.undo());
    REQUIRE(vs.undo());
    CHECK(vs.head()->tracks.size() == 1);
    CHECK(vs.head()->next[Kind::Track] == 2);  // allocated ids survive undo
    run(vs, {inv("track.add", R"({"name":"B"})")});
    CHECK(vs.head()->tracks.contains(*Id::parse("tr_2")));
}

TEST_CASE("coalescing: one gesture is one undo step") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "A"})")});
    for (int i = 1; i <= 5; ++i)
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -)" + std::to_string(i) + "}")},
            "fader:tr_1");
    CHECK(track(vs, "main", "tr_1")->volumeDb == -5.0);
    CHECK(vs.history().size() == 3);  // gesture, add, initial
    CHECK(vs.history().front()->txn.invocations.size() == 5);
    REQUIRE(vs.undo());
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
}

TEST_CASE("branches: isolated heads, fast-forward merge") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "A"})")});
    REQUIRE(vs.createBranch("agent/claude/darker", "main"));
    CHECK(vs.createBranch("agent/claude/darker", "main").error().code == "branch.exists");
    REQUIRE(vs.switchBranch("agent/claude/darker"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);  // main is untouched
    CHECK_FALSE(vs.canRedo());
    REQUIRE(vs.undo());
    CHECK_FALSE(vs.canUndo());  // undo stops where the branch began
    REQUIRE(vs.redo());
    auto m = vs.merge("agent/claude/darker", "main", apply, schemas);
    CHECK(m.conflicts.empty());
    CHECK(m.fastForward);
    CHECK(track(vs, "main", "tr_1")->volumeDb == -9.0);
    CHECK(vs.merge("agent/claude/darker", "main", apply, schemas).upToDate);
    CHECK(vs.deleteBranch("main").error().code == "branch.protected");
    CHECK(vs.deleteBranch("agent/claude/darker").error().code == "branch.current");
    REQUIRE(vs.switchBranch("main"));
    CHECK(vs.deleteBranch("agent/claude/darker"));
    CHECK(vs.switchBranch("nope").error().code == "branch.unknown");
}

TEST_CASE("a merge runs what was one transaction in one again") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main"})")});
    REQUIRE(vs.switchBranch("topic"));
    // A batch that names what it made itself, which is tr_2 on main, and one more step.
    std::vector<Invocation> step{inv("track.add", R"({"name": "Topic"})"),
                                 inv("track.set", R"({"track": "tr_1", "name": "Renamed"})"),
                                 inv("track.set", R"({"track": "tr_1", "mute": true})")};
    step[1].joined = true;
    run(vs, step);
    REQUIRE(vs.switchBranch("main"));

    const auto file = [&](const char* schema) {
        json::Value doc = projectFileToJson(vs);
        json::Value section = *doc.find("branches");
        doc.asObject().erase("branches");
        if (schema) {
            doc["schema"] = schema;
            for (auto& [id, version] : section["versions"].asObject())
                if (auto* made = version.asObject().find("invocations"))
                    for (json::Value& i : made->asArray()) i.asObject().erase("joined");
            section["main_hash"] = "sha256:" + sha256Hex(json::writeCanonical(doc));
        }
        doc["branches"] = std::move(section);
        auto opened = requireValue(projectFileFromJson(doc));
        REQUIRE_FALSE(opened.branchesDropped);
        return std::move(opened.store);
    };
    std::vector<std::size_t> expected{2, 1};
    std::optional<int> minor;
    SUBCASE("as it was recorded") {}
    SUBCASE("as a file has it") { vs = file(nullptr); }
    SUBCASE("as a file of an older build has it, which doesn't tell") {
        vs = file("supple.project/2.31");
        expected = {3};
        minor = 31;
        SUBCASE("") {}
        SUBCASE("and once more from a file of this build") { vs = file(nullptr); }
    }
    std::vector<std::size_t> sizes;
    const auto merged = vs.merge(
        "topic", "main",
        [&](const Session& base, const RecordedTxn& recorded, std::uint64_t version) {
            sizes.push_back(recorded.size);
            CHECK(recorded.minor == minor);
            CHECK(recorded.from->tracks.size() == 1);  // the branch had the master alone
            return apply(base, recorded, version);
        },
        schemas);
    CHECK(merged.conflicts.empty());
    CHECK(sizes == expected);
    CHECK(track(vs, "main", "tr_1")->name == "Main");
    CHECK_FALSE(track(vs, "main", "tr_1")->mute);
    CHECK(track(vs, "main", "tr_2")->name == "Renamed");
    CHECK(track(vs, "main", "tr_2")->mute);
    // The steps that main has now say the same of themselves.
    const auto& steps = vs.history(1).front()->txn.invocations;
    REQUIRE(steps.size() == 3);
    CHECK_FALSE(steps[0].joined);
    CHECK(steps[1].joined);
    CHECK(steps[2].joined == (expected.size() == 1));
    CHECK(steps[2].minor == minor);
}

TEST_CASE("a branch starts at a version of the current or of another branch") {
    VersionStore vs(Session::create());
    const auto first = run(vs, {inv("track.add", R"({"name": "A"})")});
    run(vs, {inv("track.add", R"({"name": "B"})")});
    REQUIRE(vs.createBranch("other", "main"));
    REQUIRE(vs.switchBranch("other"));
    const auto theirs = run(vs, {inv("track.add", R"({"name": "C"})")});
    REQUIRE(vs.switchBranch("main"));
    REQUIRE(vs.createBranchAt("early", first));  // the current branch's history
    CHECK(vs.headVersion("early") == first);
    REQUIRE(vs.createBranchAt("from-other", theirs));  // only in "other"'s history
    CHECK(vs.headVersion("from-other") == theirs);
    REQUIRE(vs.switchBranch("from-other"));
    run(vs, {inv("track.add", R"({"name": "D"})")});  // counters follow "other": no reused id
    CHECK(track(vs, "from-other", "tr_4"));
    CHECK(vs.createBranchAt("nowhere", 999).error().code == "history.version");
}

TEST_CASE("merge by replay remaps IDs created on both sides") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});  // tr_1 on the branch too
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -3})")});
    auto m = vs.merge("topic", "main", apply, schemas);
    REQUIRE_MESSAGE(m.conflicts.empty(), (m.conflicts.empty() ? "" : m.conflicts[0].message));
    CHECK_FALSE(m.fastForward);
    CHECK(m.remap.at(*Id::parse("tr_1")) == *Id::parse("tr_2"));
    CHECK(track(vs, "main", "tr_1")->name == "Main track");
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
    CHECK(track(vs, "main", "tr_2")->name == "Branch track");
    CHECK(track(vs, "main", "tr_2")->volumeDb == -3.0);  // the edit followed the remap
    CHECK(vs.head("main")->tracks.find(kMaster)->children.size() == 2);  // no false conflict
    CHECK(vs.merge("topic", "main", apply, schemas).upToDate);
    REQUIRE(vs.switchBranch("main"));
    REQUIRE(vs.undo());  // undo steps back through the replayed transactions
    CHECK(track(vs, "main", "tr_2")->volumeDb == 0.0);
}

TEST_CASE("a branch merged again keeps the IDs its earlier merge remapped") {
    auto setup = [] {
        VersionStore vs(Session::create());
        REQUIRE(vs.createBranch("topic", "main"));
        run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.add", R"({"name": "Branch track"})")});            // tr_1 on the branch
        REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());  // now tr_2
        return vs;
    };
    {
        VersionStore vs = setup();
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE_MESSAGE(m.conflicts.empty(), (m.conflicts.empty() ? "" : m.conflicts[0].message));
        CHECK(m.remap.at(*Id::parse("tr_1")) == *Id::parse("tr_2"));
        CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
        CHECK(track(vs, "main", "tr_2")->volumeDb == -9.0);
    }
    {
        VersionStore vs = setup();  // the target's own edit to the merged track conflicts
        REQUIRE(vs.switchBranch("main"));
        run(vs, {inv("track.set", R"({"track": "tr_2", "volume_db": -1})")});
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE(m.conflicts.size() == 1);
        CHECK(m.conflicts[0].object == Id::parse("tr_2"));
        CHECK(track(vs, "main", "tr_2")->volumeDb == -1.0);
    }
    {
        VersionStore vs = setup();  // a branch of the branch merged in between
        REQUIRE(vs.createBranch("topic2", "topic"));
        REQUIRE(vs.switchBranch("topic2"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -5})")});
        REQUIRE(vs.merge("topic2", "main", apply, schemas).conflicts.empty());
        CHECK(track(vs, "main", "tr_2")->volumeDb == -5.0);
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -7})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE(m.conflicts.size() == 1);  // both changed the volume since the fork
        CHECK(track(vs, "main", "tr_2")->volumeDb == -5.0);
    }
}

TEST_CASE("a later merge compares against the branch's own fork state") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Shared"})")});
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -1})")});  // main only
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    CHECK(vs.merge("topic", "main", apply, schemas).conflicts.size() == 1);
    CHECK(track(vs, "main", "tr_1")->volumeDb == -1.0);
}

namespace {
// Branches of tracks with names of their own, by which a branch's tracks are found.
struct Tracks {
    VersionStore vs{Session::create()};
    void on(const std::string& branch, const std::string& command, json::Value args) {
        REQUIRE(vs.switchBranch(branch));
        run(vs, {{command, std::move(args)}});
    }
    void add(const std::string& branch, const std::string& name) {
        on(branch, "track.add", json::Value::object({{"name", name}}));
    }
    std::string id(const std::string& branch, const std::string& name) const {
        std::string found;
        for (const auto& e : vs.head(branch)->tracks)
            if (e.value->name == name) {
                CHECK_MESSAGE(found.empty(), name << " is there twice");
                found = e.id.str();
            }
        REQUIRE_MESSAGE(!found.empty(), branch << " has no " << name);
        return found;
    }
    void set(const std::string& branch, const std::string& name, const char* key, json::Value to) {
        on(branch, "track.set", json::Value::object({{"track", id(branch, name)}, {key, to}}));
    }
    double volume(const std::string& branch, const std::string& name) const {
        return track(vs, branch, id(branch, name))->volumeDb;
    }
    std::set<std::string> names(const std::string& branch) const {
        std::set<std::string> out;
        for (const auto& e : vs.head(branch)->tracks)
            if (e.id != kMaster) CHECK(out.insert(e.value->name).second);
        return out;
    }
    int startedOver = 0;
    MergeOutcome merge(const std::string& from, const std::string& into) {
        return vs.merge(from, into, apply, schemas, 0, {}, [&] { return [&] { ++startedOver; }; });
    }
    void merged(const std::string& from, const std::string& into) {
        const auto out = merge(from, into);
        REQUIRE_MESSAGE(out.conflicts.empty(),
                        (out.conflicts.empty() ? "" : out.conflicts[0].message));
    }
    void reopen() { vs = requireValue(VersionStore::restore(vs.saved(false))); }
    // Saved and opened as by a build that did not say yet which edits a step was.
    void age() {
        auto doc = json::parse(serializeProjectFile(vs)).value();
        std::size_t named = 0;
        for (auto& v : doc["branches"]["versions"].asObject())
            if (v.value.find("invocations"))
                for (auto& call : v.value["invocations"].asArray())
                    named += call.asObject().erase("edit");
        REQUIRE(named > 0);
        auto opened = requireValue(projectFileFromJson(doc));
        REQUIRE_FALSE(opened.branchesDropped);
        vs = std::move(opened.store);
    }
};
}  // namespace

TEST_CASE("a branch that merged main is merged into main when main went on") {
    Tracks t;
    t.add("main", "Shared");
    REQUIRE(t.vs.createBranch("idea", "main"));
    t.add("idea", "Idea 1");
    t.add("main", "Main 1");  // both are tr_2
    t.merged("main", "idea");
    t.set("idea", "Main 1", "volume_db", -3);
    t.set("idea", "Idea 1", "volume_db", -4);
    t.add("idea", "Idea 2");
    t.add("main", "Main 2");
    const std::set<std::string> all{"Shared", "Idea 1", "Idea 2", "Main 1", "Main 2"};
    SUBCASE("") {}
    SUBCASE("in a file") { t.reopen(); }
    const std::string main1 = t.id("main", "Main 1"), main2 = t.id("main", "Main 2");
    const auto before = t.vs.headVersion("main");
    SUBCASE("only what the branch did itself") {
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.empty());
        CHECK_FALSE(out.fastForward);
        CHECK(t.startedOver == 0);
        CHECK(t.names("main") == all);
        // Main's tracks are called what they were, and undo goes back to where it was.
        CHECK(t.id("main", "Main 1") == main1);
        CHECK(t.id("main", "Main 2") == main2);
        CHECK(t.volume("main", "Main 1") == -3);
        CHECK(t.volume("main", "Idea 1") == -4);
        CHECK(out.remap.at(*Id::parse(t.id("idea", "Main 1"))) == *Id::parse(main1));
        CHECK(t.merge("idea", "main").upToDate);
        REQUIRE(t.vs.switchBranch("main"));
        for (int i = 0; i < 4; ++i) REQUIRE(t.vs.undo());
        CHECK(t.vs.headVersion("main") == before);
        for (int i = 0; i < 4; ++i) REQUIRE(t.vs.redo());
        // And on, in both directions.
        t.add("idea", "Idea 3");
        t.set("main", "Idea 2", "volume_db", -5);
        t.merged("main", "idea");
        CHECK(t.volume("idea", "Idea 2") == -5);
        t.add("main", "Main 3");
        t.set("idea", "Main 2", "volume_db", -6);
        t.merged("idea", "main");
        CHECK(t.volume("main", "Main 2") == -6);
        CHECK(t.names("main").size() == 7);
        CHECK(t.id("main", "Main 1") == main1);
    }
    SUBCASE("unless both changed the same since") {
        t.set("main", "Main 1", "volume_db", -1);
        const auto head = t.vs.headVersion("main");
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.size() == 1);
        CHECK(out.conflicts[0].kind == Conflict::Kind::ConcurrentEdit);
        CHECK(out.conflicts[0].object == Id::parse(main1));
        CHECK(out.conflicts[0].message == main1 + ": both branches changed volume_db");
        CHECK(t.vs.headVersion("main") == head);
    }
    SUBCASE("unless main removed what the branch changed") {
        t.on("main", "track.remove", json::Value::object({{"track", main1}}));
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.size() == 1);
        CHECK(out.conflicts[0].message == main1 + " was removed on main since the fork");
    }
}

TEST_CASE("main goes over to a branch that merged it, and learns what is called otherwise there") {
    Tracks t;
    REQUIRE(t.vs.createBranch("idea", "main"));
    t.add("idea", "Idea 1");
    t.add("main", "Main 1");
    t.add("main", "Main 2");
    t.merged("main", "idea");
    std::map<Id, Id> expected;
    for (const char* name : {"Main 1", "Main 2"})
        expected.emplace(*Id::parse(t.id("main", name)), *Id::parse(t.id("idea", name)));
    const auto out = t.merge("idea", "main");
    REQUIRE(out.fastForward);
    CHECK(out.renumbered == expected);
    for (const auto& [was, is] : expected) CHECK(was != is);
    t.add("idea", "Idea 2");
    CHECK(t.merge("idea", "main").renumbered.empty());
}

TEST_CASE("main is merged into a branch that main merged, when both went on") {
    Tracks t;
    REQUIRE(t.vs.createBranch("idea", "main"));
    t.add("main", "Main 1");
    t.add("idea", "Idea 1");
    t.merged("idea", "main");
    t.add("idea", "Idea 2");
    t.set("main", "Idea 1", "volume_db", -3);
    t.add("main", "Main 2");
    const std::string idea1 = t.id("idea", "Idea 1");
    SUBCASE("") {}
    SUBCASE("in a file") { t.reopen(); }
    CHECK_FALSE(t.merge("main", "idea").fastForward);
    CHECK(t.names("idea") == std::set<std::string>{"Idea 1", "Idea 2", "Main 1", "Main 2"});
    CHECK(t.volume("idea", "Idea 1") == -3);
    CHECK(t.id("idea", "Idea 1") == idea1);
}

TEST_CASE("what two branches both merged from a third is no news to either") {
    Tracks t;
    t.add("main", "Shared");
    REQUIRE(t.vs.createBranch("agent", "main"));
    t.add("agent", "Agent 1");
    t.set("agent", "Shared", "volume_db", -2);
    REQUIRE(t.vs.switchBranch("main"));
    t.add("main", "Main 1");
    REQUIRE(t.vs.createBranch("idea", "main"));
    t.add("idea", "Idea 1");
    t.merged("agent", "idea");
    t.merged("agent", "main");
    t.add("main", "Main 2");
    t.set("idea", "Agent 1", "volume_db", -7);
    t.set("idea", "Shared", "volume_db", -8);
    bool conflict = false;
    SUBCASE("") {}
    SUBCASE("in a file") { t.reopen(); }
    SUBCASE("though the third is gone") {
        REQUIRE(t.vs.deleteBranch("agent"));
        t.reopen();
    }
    SUBCASE("but what one of them changed there is") {
        t.set("main", "Agent 1", "volume_db", -9);
        conflict = true;
    }
    const auto out = t.merge("idea", "main");
    REQUIRE(out.conflicts.empty() != conflict);
    if (conflict) return;
    CHECK(t.names("main") ==
          std::set<std::string>{"Shared", "Agent 1", "Main 1", "Main 2", "Idea 1"});
    CHECK(t.volume("main", "Agent 1") == -7);
    CHECK(t.volume("main", "Shared") == -8);
}

TEST_CASE("a step that left a value as it was keeps what the target made of it") {
    Tracks t;
    t.add("main", "Shared");
    REQUIRE(t.vs.createBranch("idea", "main"));
    const auto id = t.id("main", "Shared");
    // As a client does that sends all of a dialog.
    t.on("idea", "track.set",
         json::Value::object({{"track", id}, {"volume_db", 0}, {"mute", true}}));
    t.set("main", "Shared", "volume_db", -6);
    const auto out = t.merge("idea", "main");
    REQUIRE(out.conflicts.empty());
    CHECK(t.volume("main", "Shared") == -6);
    CHECK(track(t.vs, "main", id)->mute);
    const auto& step = *t.vs.version(out.head);
    REQUIRE(step.changes.size() == 1);
    CHECK(step.changes[0].id == *Id::parse(id));
    SUBCASE("also where the merged step is merged on") {
        // This one began when main had its value, and has its own by now.
        REQUIRE(t.vs.createBranchAt("other", step.parents.front()));
        t.set("other", "Shared", "volume_db", -9);
        t.merged("main", "other");
        CHECK(t.volume("other", "Shared") == -9);
        CHECK(track(t.vs, "other", id)->mute);
    }
    SUBCASE("but not where it is the branch's change") {
        t.set("idea", "Shared", "volume_db", -3);
        CHECK(t.merge("idea", "main").conflicts.size() == 1);
    }
}

TEST_CASE("a branch that changed what it then took over from main keeps main's") {
    Tracks t;
    t.add("main", "Shared");
    t.add("main", "Other");
    REQUIRE(t.vs.createBranch("idea", "main"));
    // Tried, and put back: nothing that main's change comes in the way of.
    t.set("idea", "Shared", "volume_db", -3);
    t.set("idea", "Shared", "volume_db", 0);
    t.add("idea", "Idea 1");
    t.set("main", "Shared", "volume_db", -6);
    t.merged("main", "idea");
    REQUIRE(t.volume("idea", "Shared") == -6);
    t.add("main", "Main 1");
    t.set("idea", "Other", "volume_db", -5);
    SUBCASE("in one go") {
        const auto was = *Id::parse(t.id("main", "Main 1"));
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.empty());
        CHECK(out.fastForward);  // main has gone over to the branch's line
        CHECK(out.renumbered == std::map<Id, Id>{{was, *Id::parse(t.id("main", "Main 1"))}});
        CHECK(was == *Id::parse(t.id("main", "Idea 1")));
        CHECK(t.startedOver == 1);
        CHECK(t.volume("main", "Shared") == -6);
        CHECK(t.volume("main", "Other") == -5);
        CHECK(t.names("main") == std::set<std::string>{"Shared", "Other", "Idea 1", "Main 1"});
        CHECK_FALSE(t.names("idea").contains("Main 1"));
        CHECK(t.merge("main", "idea").fastForward);
        CHECK(t.names("idea").contains("Main 1"));
        // Its undo ends where the lines part, and the file can be opened.
        REQUIRE(t.vs.switchBranch("main"));
        while (t.vs.canUndo()) REQUIRE(t.vs.undo());
        CHECK(VersionStore::restore(t.vs.saved(true)));
    }
    SUBCASE("or not at all") {
        t.set("main", "Other", "volume_db", -1);
        const auto before = t.vs.headVersion("main");
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.size() == 1);
        CHECK(out.conflicts[0].message.find("both branches changed volume_db") !=
              std::string::npos);
        CHECK(t.vs.headVersion("main") == before);
    }
    SUBCASE("or not at all, in the words of the merge that was asked for") {
        // Both have it, by another id on each. Main has put it back, which only shows when its
        // steps come last.
        t.merged("main", "idea");
        const auto here = t.id("main", "Main 1");
        REQUIRE(t.id("idea", "Main 1") != here);
        t.add("idea", "Idea 2");
        t.set("idea", "Main 1", "volume_db", -2);
        const auto step = t.vs.headVersion("idea");
        t.set("main", "Main 1", "volume_db", -1);
        t.set("main", "Main 1", "volume_db", 0);
        const auto out = t.merge("idea", "main");
        REQUIRE(out.conflicts.size() == 1);
        CHECK(out.conflicts[0].message == here + ": both branches changed volume_db");
        CHECK(out.conflicts[0].version == step);
        CHECK(out.conflicts[0].step == 5);
        CHECK(out.conflicts[0].object == Id::parse(here));
    }
}

namespace {
// What the branches should have after any mix of edits and merges: every edit once. Each edit has
// a number, which its command carries along.
struct Histories {
    struct State {
        std::map<std::string, std::set<int>> edits;  // of each track, by its name
        std::map<std::string, double> volumes;       // of those that are there
        std::optional<double> volume(const std::string& name) const {
            const auto found = volumes.find(name);
            return found == volumes.end() ? std::nullopt : std::optional(found->second);
        }
        void set(const std::string& name, std::optional<double> to) {
            if (to)
                volumes[name] = *to;
            else
                volumes.erase(name);
        }
    };
    VersionStore vs;
    std::map<std::uint64_t, State> expected;
    std::vector<std::string> branches{"main"};
    std::map<int, std::optional<double>> after;  // the track's volume after each edit
    std::uint64_t random;
    // Whether old steps are joined, by the budget or by a file. Then a merge is undone as a whole:
    // what it ran may be one step by now, of which a part would count as a change of its own.
    // Without, it is also undone in part, but nothing is put back: halfway through a merge that
    // can hide what the other branch did later.
    bool joins;
    std::set<std::uint64_t> within;  // steps of a merge after its first
    int conflicts = 0, merges = 0, tookOver = 0;
    std::string log;

    Histories(std::uint64_t seed, const Project& project, bool joined)
        : vs(Session::create(project)),
          expected{{vs.headVersion("main"), {}}},
          random(seed * 7919),
          joins(joined) {}
    std::uint64_t pick(std::uint64_t below) {
        random = random * 6364136223846793005u + 1442695040888963407u;
        return (random >> 33) % below;
    }
    const State& at(const std::string& branch) const { return expected.at(vs.headVersion(branch)); }
    std::map<std::string, double> volumes(const std::string& branch) const {
        std::map<std::string, double> out;
        for (const auto& e : vs.head(branch)->tracks)
            if (e.id != kMaster)
                CHECK_MESSAGE(out.emplace(e.value->name, e.value->volumeDb).second,
                              e.value->name << " is there twice");
        return out;
    }
    void edit(const std::string& branch) {
        REQUIRE(vs.switchBranch(branch));
        State next = at(branch);
        const int number = static_cast<int>(after.size()) + 1;
        auto args = json::Value::object({{"edit", number}});
        const auto what = pick(9);
        std::string name = "T" + std::to_string(number), command = "track.add";
        if (next.volumes.empty() || what < 5) {
            args["name"] = name;
            next.volumes[name] = 0;
        } else {
            name = std::next(next.volumes.begin(),
                             static_cast<std::ptrdiff_t>(pick(next.volumes.size())))
                       ->first;
            for (const auto& e : vs.head()->tracks)
                if (e.value->name == name) args["track"] = e.id.str();
            // Sometimes back to what it was, as if nothing had been.
            const bool back = what == 7 && joins;
            command = what == 8 ? "track.remove" : "track.set";
            if (what != 8) args["volume_db"] = back ? 0 : -number;
            next.set(name, what == 8 ? std::nullopt : std::optional<double>(back ? 0 : -number));
        }
        log += branch + ": " + command + " " + name + " (" + std::to_string(number) + ")\n";
        run(vs, {{command, args}});
        next.edits[name].insert(number);
        after[number] = next.volume(name);
        expected[vs.headVersion(branch)] = std::move(next);
        CHECK(volumes(branch) == at(branch).volumes);
    }
    void merge(const std::string& from, const std::string& into) {
        log += from + " into " + into + "\n";
        const State mine = at(from), theirs = at(into);
        State want = theirs;
        std::vector<std::string> both;  // tracks that both have changed since
        for (const auto& [name, edits] : mine.edits) {
            auto& there = want.edits[name];
            if (std::ranges::includes(there, edits)) continue;
            if (!std::ranges::includes(edits, there)) both.push_back(name);
            there.insert(edits.begin(), edits.end());
            want.set(name, mine.volume(name));
        }
        const auto before = vs.headVersion(into);
        const auto own = vs.version(before);
        const bool ahead = !vs.ancestors(vs.headVersion(from)).contains(own->id);
        const auto out = vs.merge(from, into, apply, schemas);
        if (!out.conflicts.empty()) {
            INFO(out.conflicts[0].message);
            CHECK_FALSE(both.empty());
            CHECK(vs.headVersion(into) == before);
            ++conflicts;
            return;
        }
        ++merges;
        tookOver += ahead && out.fastForward;
        const auto result = volumes(into);
        for (const auto& name : both) {
            // One of the two has put it back.
            std::vector<int> common;
            std::ranges::set_intersection(mine.edits.at(name), theirs.edits.at(name),
                                          std::back_inserter(common));
            const auto here = mine.volume(name), there = theirs.volume(name),
                       was = common.empty() ? std::nullopt : after.at(common.back());
            CAPTURE(name);
            CHECK((here == there || here == was || there == was));
            want.set(name, here == was ? there : here);
        }
        CHECK(result == want.volumes);
        // The steps on the way to it.
        std::vector<const Version*> steps;
        for (const Version* v = vs.version(vs.headVersion(into)); !expected.contains(v->id);
             v = vs.version(v->parents.front()))
            steps.push_back(v);
        for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
            State next = expected.at((*it)->parents.front());
            next.volumes.clear();
            for (const auto& e : (*it)->session->tracks)
                if (e.id != kMaster) next.volumes[e.value->name] = e.value->volumeDb;
            for (const auto& call : (*it)->txn.invocations) {
                const int number = static_cast<int>(call.args.find("edit")->asInt());
                for (const auto& [name, edits] : want.edits)
                    if (edits.contains(number)) next.edits[name].insert(number);
            }
            expected[(*it)->id] = std::move(next);
            if (it != steps.rbegin()) within.insert((*it)->id);
        }
        CHECK(at(into).edits == want.edits);
    }
    void step() {
        const std::string branch = branches[pick(branches.size())];
        const auto what = pick(20);
        if (what == 0 && branches.size() < 4) {
            branches.push_back("b" + std::to_string(branches.size()));
            log += branches.back() + " from " + branch + "\n";
            REQUIRE(vs.createBranch(branches.back(), branch));
        } else if (what == 1) {
            log += branch + ": undo\n";
            REQUIRE(vs.switchBranch(branch));
            for (bool more = true; more && vs.canUndo();) {
                more = joins && within.contains(vs.headVersion(branch));
                REQUIRE(vs.undo());
            }
        } else if (what == 2) {
            const bool history = !joins || pick(2) == 0;
            log += history ? "reopened with its history\n" : "reopened\n";
            auto opened = requireValue(parseProjectFile(serializeProjectFile(vs, history)));
            REQUIRE_FALSE(opened.branchesDropped);
            const State head = at("main");
            vs = std::move(opened.store);
            if (branches.size() == 1 && !history)  // main alone is a state without a past
                expected = {{vs.headVersion("main"), head}};
        } else if (what < 10) {
            const std::string into = branches[pick(branches.size())];
            if (into != branch) merge(branch, into);
        } else {
            edit(branch);
        }
    }
};
}  // namespace

TEST_CASE("branches merged in any order have every edit once") {
    int conflicts = 0, merges = 0, tookOver = 0;
    for (std::uint64_t seed = 1; seed <= 120; ++seed) {
        Project project;
        if (seed % 3 == 0) project.historyBudgetBytes = 1;  // joins steps all the time
        Histories h(seed, project, seed % 3 != 1);
        INFO("seed " << seed << "\n" << h.log);
        for (int k = 0; k < 60; ++k) h.step();
        conflicts += h.conflicts;
        merges += h.merges;
        tookOver += h.tookOver;
    }
    // It meets all three.
    CHECK(conflicts > 100);
    CHECK(merges > 500);
    CHECK(tookOver > 0);
}

TEST_CASE("merging a branch into a branch that merged it through another keeps identities") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    REQUIRE(vs.createBranch("target", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});  // tr_1 here, tr_2 on main
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    REQUIRE(vs.switchBranch("target"));
    run(vs, {inv("track.set", R"({"track": "tr_0", "mute": true})")});
    REQUIRE(vs.merge("main", "target", apply, schemas).conflicts.empty());
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -7})")});
    REQUIRE(vs.merge("topic", "target", apply, schemas).conflicts.empty());
    CHECK(track(vs, "target", "tr_1")->volumeDb == 0.0);
    CHECK(track(vs, "target", "tr_2")->volumeDb == -7.0);
}

TEST_CASE("a merge continues after replayed steps that survived an undo") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -3})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    REQUIRE(vs.switchBranch("main"));
    REQUIRE(vs.undo());  // the volume step only: the replayed track stays
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    CHECK(vs.head("main")->tracks.size() == 3);  // no second copy of the track
    CHECK(track(vs, "main", "tr_2")->volumeDb == -3.0);
}

TEST_CASE("a merge finds the IDs of replayed steps that budget squashing combined") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});
    REQUIRE(vs.switchBranch("topic"));
    const auto created = run(vs, {inv("track.add", R"({"name": "Branch track"})")});
    const auto kept = vs.pin(created);
    const auto lease = vs.pin(run(vs, {inv("track.set", R"({"track": "tr_1", "name": "B"})")}));
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    REQUIRE(vs.createBranchAt("leaf", created));
    bool combined = true;  // the replayed creation step is gone, its effect is not
    vs.forEachVersion([&](const Version& v) { combined = combined && v.replayOf != created; });
    CHECK(combined);
    REQUIRE(vs.switchBranch("main"));
    REQUIRE(vs.undo());  // the merge node: the leaf's fork is now held only as squashed
    REQUIRE(vs.switchBranch("leaf"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    const auto later = vs.merge("leaf", "main", apply, schemas);
    REQUIRE_MESSAGE(later.conflicts.empty(),
                    (later.conflicts.empty() ? "" : later.conflicts[0].message));
    CHECK(vs.head("main")->tracks.size() == 3);  // no second copy of the branch track
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
    CHECK(track(vs, "main", "tr_2")->volumeDb == -9.0);
}

TEST_CASE("steps are not joined where another branch ends between them") {
    // Of a joined step a merge can only tell that the other has all of it or nothing.
    for (const bool file : {false, true}) {
        CAPTURE(file);
        Project project;
        if (!file) project.historyBudgetBytes = 1;
        Tracks t{VersionStore(Session::create(project))};
        t.add("main", "Shared");
        REQUIRE(t.vs.createBranch("idea", "main"));
        t.set("idea", "Shared", "volume_db", -3);
        REQUIRE(t.vs.createBranch("early", "idea"));
        t.add("idea", "Idea 1");
        REQUIRE(t.vs.createBranch("later", "idea"));
        t.add("idea", "Idea 2");
        REQUIRE(t.vs.createBranch("other", "main"));
        t.add("other", "Other");
        t.add("main", "Main");
        for (const char* from : {"other", "idea"}) t.merged(from, "main");
        t.merged("other", "early");
        if (file) t.reopen();
        t.set("early", "Shared", "volume_db", -6);
        t.merged("main", "early");
        CHECK(t.names("early") ==
              std::set<std::string>{"Shared", "Idea 1", "Idea 2", "Other", "Main"});
        CHECK(t.volume("early", "Shared") == -6);
    }
}

TEST_CASE("a squashed step reached through a merge of a merge keeps the branch's IDs") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    REQUIRE(vs.createBranch("topic", "main"));
    REQUIRE(vs.createBranch("target", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});
    REQUIRE(vs.createBranch("leaf", "topic"));
    const auto lease = vs.pin(run(vs, {inv("track.set", R"({"track": "tr_1", "name": "B"})")}));
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());  // tr_1 -> tr_2
    REQUIRE(vs.switchBranch("target"));
    run(vs, {inv("track.set", R"({"track": "tr_0", "volume_db": -1})")});
    REQUIRE(vs.merge("main", "target", apply, schemas).conflicts.empty());
    REQUIRE(vs.switchBranch("leaf"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    const auto later = vs.merge("leaf", "target", apply, schemas);
    REQUIRE_MESSAGE(later.conflicts.empty(),
                    (later.conflicts.empty() ? "" : later.conflicts[0].message));
    CHECK(track(vs, "target", "tr_1")->volumeDb == 0.0);
    CHECK(track(vs, "target", "tr_2")->volumeDb == -9.0);
}

TEST_CASE("an older branch still finds the target ID of an object removed since") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    REQUIRE(vs.createBranch("topic", "main"));
    const auto mainLease = vs.pin(run(vs, {inv("track.add", R"({"name": "Main track"})")}));
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});
    REQUIRE(vs.createBranch("leaf", "topic"));
    const auto lease = vs.pin(run(vs, {inv("track.set", R"({"track": "tr_1", "name": "B"})")}));
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());  // tr_1 -> tr_2
    run(vs, {inv("track.remove", R"({"track": "tr_1"})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    run(vs, {inv("track.set", R"({"track": "tr_0", "volume_db": -2})")});
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
    REQUIRE(vs.switchBranch("leaf"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    CHECK(vs.merge("leaf", "main", apply, schemas).conflicts.size() == 1);  // removed on main
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0.0);
}

TEST_CASE("merges compare names as text and remove unchanged remapped objects") {
    auto setup = [] {
        VersionStore vs(Session::create());
        REQUIRE(vs.createBranch("topic", "main"));
        run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.add", R"({"name": "tr_1"})")});  // tr_2 on main, named tr_1
        REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());
        return vs;
    };
    {
        VersionStore vs = setup();
        REQUIRE(vs.switchBranch("main"));
        run(vs, {inv("track.set", R"({"track": "tr_2", "name": "tr_2"})")});
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "name": "Renamed"})")});
        CHECK(vs.merge("topic", "main", apply, schemas).conflicts.size() == 1);
        CHECK(track(vs, "main", "tr_2")->name == "tr_2");
    }
    {
        VersionStore vs = setup();
        run(vs, {inv("track.remove", R"({"track": "tr_1"})")});
        const auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE_MESSAGE(m.conflicts.empty(), (m.conflicts.empty() ? "" : m.conflicts[0].message));
        CHECK(track(vs, "main", "tr_1"));
        CHECK_FALSE(track(vs, "main", "tr_2"));
    }
}

TEST_CASE("a step that can't be run again is merged with what it left, as if it had been run") {
    const auto takes = [](const Session&, const RecordedTxn&, std::uint64_t) -> Result<Replayed> {
        return Error(std::string(kTakeResult), "what it used is not there");
    };
    int merged = 0;
    for (std::uint32_t seed = 0; seed < 200; ++seed) {
        CAPTURE(seed);
        std::mt19937 draw(seed);
        VersionStore vs(Session::create());
        const auto one = [&] {
            std::vector<std::string> ids;
            for (const auto& t : vs.head()->tracks)
                if (t.id != kMaster) ids.push_back(t.id.str());
            const auto n = std::to_string(draw() % 100);
            if (ids.empty() || draw() % 3 == 0)
                return inv("track.add", R"({"name": ")" + n + "\"}");
            const std::string to = R"({"track": ")" + ids[draw() % ids.size()] + "\"";
            if (draw() % 5 == 0) return inv("track.remove", to + "}");
            return inv("track.set", to + (draw() % 2 ? R"(, "volume_db": -)" + n + "}"
                                                     : R"(, "name": ")" + n + "\"}"));
        };
        const auto steps = [&](std::size_t count) {
            while (count-- > 0) run(vs, {one()});
        };
        steps(3);
        REQUIRE(vs.createBranch("topic", "main"));
        steps(2);
        REQUIRE(vs.switchBranch("topic"));
        steps(5);
        run(vs, {inv("track.add", R"({"name": "Both"})"), one()});
        REQUIRE(vs.switchBranch("main"));
        VersionStore taken = vs;
        const auto again = vs.merge("topic", "main", apply, schemas),
                   result = taken.merge("topic", "main", takes, schemas);
        CHECK(result.conflicts.size() == again.conflicts.size());
        CHECK(result.remap == again.remap);
        CHECK(serializeProject(*taken.head()) == serializeProject(*vs.head()));
        merged += again.conflicts.empty();
        if (!again.conflicts.empty()) continue;
        CHECK(taken.version(taken.head()->version)->changes.size() ==
              vs.version(vs.head()->version)->changes.size());
        CHECK(taken.merge("topic", "main", takes, schemas).upToDate);
    }
    CHECK(merged > 50);
}

TEST_CASE("merge conflicts: same field, removed object, failed replay; target untouched") {
    auto setup = [] {
        VersionStore vs(Session::create());
        run(vs, {inv("track.add", R"({"name": "A"})")});
        REQUIRE(vs.createBranch("topic", "main"));
        return vs;
    };
    {
        VersionStore vs = setup();
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -1})")});
        const auto headBefore = vs.headVersion("main");
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -2})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE(m.conflicts.size() == 1);
        CHECK(m.conflicts[0].kind == Conflict::Kind::ConcurrentEdit);
        CHECK(m.conflicts[0].object == Id::parse("tr_1"));
        CHECK(m.conflicts[0].message.find("volume_db") != std::string::npos);
        CHECK(vs.headVersion("main") == headBefore);
    }
    {
        VersionStore vs = setup();  // different fields of one object merge cleanly
        run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -2})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        CHECK(m.conflicts.empty());
        CHECK(track(vs, "main", "tr_1")->mute);
        CHECK(track(vs, "main", "tr_1")->volumeDb == -2.0);
    }
    {
        VersionStore vs = setup();
        run(vs, {inv("track.remove", R"({"track": "tr_1"})")});
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -2})")});
        auto m = vs.merge("topic", "main", apply, schemas);
        REQUIRE(m.conflicts.size() == 1);
        CHECK(m.conflicts[0].message.find("removed") != std::string::npos);
    }
    {
        VersionStore vs = setup();
        run(vs, {inv("track.add", R"({"name": "B"})")});
        REQUIRE(vs.switchBranch("topic"));
        run(vs, {inv("track.add", R"({"name": "C"})")});
        auto failing = [](const Session&, const RecordedTxn&, std::uint64_t) -> Result<Replayed> {
            return Error("render.failed", "replay refused");
        };
        auto m = vs.merge("topic", "main", failing, schemas);
        REQUIRE(m.conflicts.size() == 1);
        CHECK(m.conflicts[0].kind == Conflict::Kind::Invalid);
        CHECK(track(vs, "main", "tr_2")->name == "B");
    }
}

TEST_CASE("remapIds rewrites exact IDs in ID-typed fields") {
    const std::map<Id, Id> remap{{*Id::parse("tr_1"), *Id::parse("tr_7")}};
    const json::Value schema = json::parse(R"({"type": "object", "properties": {
        "track": {"type": "string", "pattern": "^tr_[0-9]+$"},
        "list": {"type": "array", "items": {"type": "string", "pattern": "^[a-z]{2}_[0-9]+$"}},
        "n": {"type": "integer"}}})")
                                   .value();
    auto v =
        json::parse(R"({"track": "tr_1", "list": ["tr_1", "tr_10", "x tr_1"], "n": 1})").value();
    CHECK(json::writeCompact(remapIds(v, schema, remap)) ==
          R"({"track":"tr_7","list":["tr_7","tr_10","x tr_1"],"n":1})");
}

TEST_CASE("coalescing never erases a version another branch references") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "A"})")});
    const auto v1 =
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -1})")}, "fader:tr_1");
    REQUIRE(vs.createBranch("topic", "main"));
    const auto v2 =
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -2})")}, "fader:tr_1");
    CHECK(v2 != v1);  // not coalesced: topic's head is v1
    REQUIRE(vs.version(vs.headVersion("topic")) != nullptr);
    CHECK(track(vs, "topic", "tr_1")->volumeDb == -1.0);
    CHECK(track(vs, "main", "tr_1")->volumeDb == -2.0);
    // Later gestures on main coalesce again (nothing else points at v2).
    const auto v3 =
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -3})")}, "fader:tr_1");
    CHECK(vs.version(v2) == nullptr);
    CHECK(track(vs, "main", "tr_1")->volumeDb == -3.0);
    REQUIRE(vs.undo());
    CHECK(track(vs, "main", "tr_1")->volumeDb == -1.0);
    (void)v3;
}

TEST_CASE("merge remaps only schema-declared IDs") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});           // tr_1 on the branch
    run(vs, {inv("track.set", R"({"track": "tr_1", "name": "tr_1"})")});  // literal text
    auto m = vs.merge("topic", "main", apply, schemas);
    REQUIRE(m.conflicts.empty());
    CHECK(track(vs, "main", "tr_2")->name == "tr_1");  // the name is text, not a reference
    CHECK(track(vs, "main", "tr_1")->name == "Main track");

    const json::Value schema =
        json::parse(
            R"({"type": "object", "$defs": {"id": {"type": "string", "pattern": "^tr_[0-9]+$"}},
        "properties": {"targets": {"type": "array", "items": {"$ref": "#/$defs/id"}},
                       "note": {"type": "string"},
                       "gains": {"type": "object", "propertyNames": {"pattern": "^tr_[0-9]+$"},
                                 "additionalProperties": {"type": "number"}},
                       "item": {"oneOf": [
                           {"type": "object", "properties": {"kind": {"const": "text"}, "value": {"type": "string"}}},
                           {"type": "object", "properties": {"kind": {"const": "ref"}, "value": {"type": "string", "pattern": "^[a-z]{2}_[0-9]+$"}}}]}}})")
            .value();
    const json::Value args =
        json::parse(R"({"targets": ["tr_1", "tr_3"], "note": "tr_1", "gains": {"tr_1": -3},
        "item": {"kind": "ref", "value": "tr_1"}})")
            .value();
    const json::Value text = json::parse(R"({"item": {"kind": "text", "value": "tr_1"}})").value();
    const std::map<Id, Id> remap{{*Id::parse("tr_1"), *Id::parse("tr_2")}};
    json::Value out = remapIds(args, schema, remap);
    CHECK(out["targets"].asArray()[0].asString() == "tr_2");
    CHECK(out["targets"].asArray()[1].asString() == "tr_3");
    CHECK(out["note"].asString() == "tr_1");
    CHECK(out.find("gains")->find("tr_2") != nullptr);
    CHECK(out["item"]["value"].asString() == "tr_2");
    CHECK(remapIds(text, schema, remap)["item"]["value"].asString() == "tr_1");
}

TEST_CASE("unreachable redo and deleted branch versions release storage, leases keep them live") {
    VersionStore vs(Session::create());
    const auto a = run(vs, {inv("track.add", R"({"name":"A"})")});
    const auto abandoned = run(vs, {inv("track.set", R"({"track":"tr_1","name":"discarded"})")});
    std::weak_ptr<const Session> weak = vs.pin(abandoned);
    REQUIRE(vs.undo());
    run(vs, {inv("track.set", R"({"track":"tr_1","name":"new"})")});
    CHECK_FALSE(vs.version(abandoned));
    CHECK(weak.expired());
    REQUIRE(vs.version(a));
    REQUIRE(vs.createBranch("scratch", "main"));
    REQUIRE(vs.switchBranch("scratch"));
    const auto branchVersion = run(vs, {inv("track.set", R"({"track":"tr_1","name":"pinned"})")});
    auto lease = vs.pin(branchVersion);
    weak = lease;
    REQUIRE(vs.switchBranch("main"));
    REQUIRE(vs.deleteBranch("scratch"));
    REQUIRE(vs.version(branchVersion));
    CHECK_FALSE(weak.expired());
    lease.reset();
    vs.collectUnused();
    CHECK_FALSE(vs.version(branchVersion));
    CHECK(weak.expired());
    CHECK_FALSE(vs.pin(branchVersion));
}

TEST_CASE("an open branch retains its fork history after another branch discards redo") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name":"A"})")});
    const auto fork = run(vs, {inv("track.set", R"({"track":"tr_1","name":"fork"})")});
    REQUIRE(vs.createBranch("open", "main"));
    REQUIRE(vs.undo());
    run(vs, {inv("track.set", R"({"track":"tr_1","name":"other"})")});
    REQUIRE(vs.version(fork));
    REQUIRE(vs.deleteBranch("open"));
    CHECK_FALSE(vs.version(fork));
}

TEST_CASE("coalescing retains leased old versions without adding an undo step") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name":"A"})")});
    const auto old = run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-3})")}, "gesture");
    const auto* first = vs.version(old)->txn.invocations.at(0).args.find("track");
    auto lease = vs.pin(old);
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-6})")}, "gesture");
    REQUIRE(vs.version(old));
    // The earlier moves are handed on in place, or a long gesture would copy them at every move.
    const auto& moves = vs.version(vs.headVersion("main"))->txn.invocations;
    REQUIRE(moves.size() == 2);
    CHECK(moves[0].args.find("track") == first);
    CHECK(vs.history().size() == 3);
    REQUIRE(vs.undo());
    CHECK(track(vs, "main", "tr_1")->volumeDb == 0);
    lease.reset();
    vs.collectUnused();
    CHECK_FALSE(vs.version(old));
}

TEST_CASE("history budget squashes oldest steps, retains leases and round-trips undo redo") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    const auto first = run(vs, {inv("track.add", R"({"name":"A"})")});
    std::weak_ptr<const Session> old = vs.pin(first);
    const auto second = run(vs, {inv("track.set", R"({"track":"tr_1","name":"B"})")});
    CHECK(old.expired());
    CHECK_FALSE(vs.version(first));
    CHECK(vs.historyTruncated());
    REQUIRE(vs.history().size() == 2);
    CHECK(vs.history().front()->txn.label == "earlier history");
    CHECK(vs.history().front()->squashedSteps == 1);
    CHECK(vs.history().front()->txn.invocations.size() == 2);
    auto lease = vs.pin(second);
    run(vs, {inv("track.set", R"({"track":"tr_1","name":"C"})")});
    REQUIRE(vs.version(second));
    CHECK(lease->tracks.find(Id{Kind::Track, 1})->name == "B");
    REQUIRE(vs.undo());
    CHECK(vs.headVersion("main") == second);
    CHECK(track(vs, "main", "tr_1")->name == "B");
    REQUIRE(vs.redo());
    CHECK(track(vs, "main", "tr_1")->name == "C");
    lease.reset();
    vs.enforceBudget();
    CHECK_FALSE(vs.version(second));
    REQUIRE(vs.undo());
    CHECK_FALSE(track(vs, "main", "tr_1"));
    CHECK(vs.historyTruncated());  // the combined step is now a redo target
    REQUIRE(vs.redo());
    CHECK(track(vs, "main", "tr_1")->name == "C");
    CHECK(vs.head()->next[Kind::Track] > 1);
}

TEST_CASE(
    "history payload estimate deduplicates large shared sources and squashing releases them") {
    VersionStore vs(Session::create());
    auto commitBlob = [&](const std::string& key) {
        auto state = *vs.head();
        state.version = vs.nextVersion();
        state.blobs = {};
        auto source = std::make_shared<MidiSource>();
        source->sequence.length = 960;
        source->sequence.notes.resize(8000);
        state.midi = IdMap<MidiSource>().with(Id{Kind::Midi, 1}, state.version, source);
        state.next[Kind::Midi] = 2;
        auto data = std::make_shared<Blob>();
        data->data.resize(128 * 1024);
        state.blobs.put(key, data);
        REQUIRE(vs.commit(std::move(state), {key, "test", {}, {}}, {}, {}));
        return std::weak_ptr<const Blob>(data);
    };
    auto a = commitBlob("a");
    const auto one = vs.retainedBytes();
    for (int i = 0; i < 3; ++i) {
        auto state = *vs.head();
        state.version = vs.nextVersion();
        REQUIRE(vs.commit(std::move(state), {"shared", "test", {}, {}}, {}, {}));
    }
    CHECK(vs.retainedBytes() < one + 16 * 1024);  // shared blob and MIDI payload counted once
    auto b = commitBlob("b");
    auto state = *vs.head();
    auto project = *state.project;
    project.historyBudgetBytes = one + 16 * 1024;
    state.project = std::make_shared<const Project>(project);
    state.version = vs.nextVersion();
    REQUIRE(vs.commit(std::move(state), {"budget", "test", {}, {}}, {}, {}));
    CHECK(a.expired());
    CHECK_FALSE(b.expired());
    CHECK(vs.retainedBytes() <= project.historyBudgetBytes);
}

TEST_CASE("budgeted branches retain fork boundaries and combined replay preserves merges") {
    Project p;
    p.historyBudgetBytes = 1;
    VersionStore vs(Session::create(p));
    run(vs, {inv("track.add", R"({"name":"A"})")});
    REQUIRE(vs.createBranch("other", "main"));
    const auto fork = vs.headVersion("main");
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-3})")});
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-6})")});
    REQUIRE(vs.switchBranch("other"));
    run(vs, {inv("track.set", R"({"track":"tr_1","mute":true})")});
    run(vs, {inv("track.set", R"({"track":"tr_1","name":"branch"})")});
    REQUIRE(vs.version(fork));
    auto merged = vs.merge("other", "main", apply, {});
    REQUIRE(merged.conflicts.empty());
    CHECK(track(vs, "main", "tr_1")->volumeDb == -6);
    CHECK(track(vs, "main", "tr_1")->mute);
    CHECK(track(vs, "main", "tr_1")->name == "branch");
    REQUIRE(vs.switchBranch("other"));
    REQUIRE(vs.undo());
    CHECK(vs.headVersion("other") == fork);
    REQUIRE(vs.redo());
    CHECK(track(vs, "other", "tr_1")->name == "branch");
}

TEST_CASE("squashed edits that return to the fork value still conflict with target edits") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    run(vs, {inv("track.add", R"({"name":"A"})")});
    REQUIRE(vs.createBranch("agent", "main"));
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-6})")});
    REQUIRE(vs.switchBranch("agent"));
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":-3})")});
    run(vs, {inv("track.set", R"({"track":"tr_1","volume_db":0})")});
    const auto target = vs.headVersion("main");
    auto result = vs.merge("agent", "main", apply, schemas);
    CHECK_FALSE(result.conflicts.empty());
    CHECK(vs.headVersion("main") == target);
    CHECK(track(vs, "main", "tr_1")->volumeDb == -6);
}

TEST_CASE("media hash completion preserves snapshots, revisions, caches and open transactions") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name":"Recorded"})")});
    REQUIRE(vs.createBranch("unrelated", "main"));
    EditTxn recording(*vs.head(), vs.nextVersion());
    MediaSource media{"rec/take.wav", "", "wav", 48000, 1, 48000};
    const Id source = recording.create(media);
    Take take;
    take.source = source;
    const Id takeId = recording.create(take);
    Item item;
    item.track = *Id::parse("tr_1");
    item.takes = {takeId};
    item.activeTake = takeId;
    item.length = 1;
    recording.create(item);
    const auto recordVersion = vs.nextVersion();
    auto recorded = requireValue(recording.commit());
    REQUIRE(vs.commit(std::move(recorded), {"record", "test", {}, {}}, recording.changes(),
                      recording.created()));
    const auto snapshot = vs.pin(recordVersion);
    const auto revision = snapshot->media.entry(source)->rev;
    REQUIRE(vs.createBranch("copy", "main"));
    REQUIRE(vs.createBranch("temporary", "main"));
    REQUIRE(vs.switchBranch("temporary"));
    const auto leasedVersion = run(vs, {inv("track.set", R"({"track":"tr_1","mute":true})")});
    auto lease = vs.pin(leasedVersion);
    // An unrelated lineage can reuse md_1 for a different file.
    REQUIRE(vs.switchBranch("unrelated"));
    EditTxn other(*vs.head(), vs.nextVersion());
    MediaSource different = media;
    different.path = "rec/other.wav";
    CHECK(other.create(different) == source);
    auto otherSession = requireValue(other.commit());
    REQUIRE(vs.commit(std::move(otherSession), {"other", "test", {}, {}}, other.changes(),
                      other.created()));
    REQUIRE(vs.switchBranch("main"));
    // Force a cached head view: undo retains the allocator high-water marks.
    run(vs, {inv("track.add", R"({"name":"Temporary"})")});
    REQUIRE(vs.undo());
    const auto cached = vs.head();
    CHECK(cached != snapshot);
    EditTxn pending(*cached, vs.nextVersion());
    pending.modify<Track>(*Id::parse("tr_1"), [](Track& track) { track.mute = true; });
    const auto next = vs.nextVersion();
    const auto history = vs.history().size();
    const std::string hash = "sha256:" + std::string(64, 'a');
    CHECK(vs.retainedBytes() == VersionStoreAccountingTest::recount(vs));
    CHECK(vs.updateMediaHash(source, media, hash, "main"));
    CHECK(vs.nextVersion() == next);
    CHECK(vs.history().size() == history);
    CHECK(vs.canRedo());
    CHECK(vs.head()->media.find(source)->hash == hash);
    CHECK(vs.head("copy")->media.find(source)->hash == hash);
    CHECK(vs.head("unrelated")->media.find(source)->hash.empty());
    CHECK(vs.head()->media.entry(source)->rev == revision);
    REQUIRE(vs.deleteBranch("temporary"));
    CHECK(vs.version(leasedVersion));  // old snapshot still leases the rewritten version
    CHECK(lease->media.find(source)->hash.empty());
    lease.reset();
    vs.collectUnused();
    CHECK_FALSE(vs.version(leasedVersion));

    CHECK(snapshot->media.find(source)->hash.empty());
    CHECK(cached->media.find(source)->hash.empty());
    auto committed = requireValue(pending.commit());
    REQUIRE(vs.commit(std::move(committed), {"mute", "test", {}, {}}, pending.changes(), {}));
    CHECK(vs.head()->media.find(source)->hash == hash);
    REQUIRE(vs.undo());
    CHECK(vs.head()->media.find(source)->hash == hash);
    REQUIRE(vs.undo());  // remove the record step
    CHECK(vs.retainedBytes() == VersionStoreAccountingTest::recount(vs));
    CHECK_FALSE(vs.updateMediaHash(source, media, hash, "main"));
    // An import can have already populated the head while the recording job
    // was pending. Its older stored version still needs the same completion.
    VersionStore imported(*snapshot);
    EditTxn known(*imported.head(), imported.nextVersion());
    known.modify<MediaSource>(source, [&](auto& value) { value.hash = hash; });
    auto knownSession = requireValue(known.commit());
    REQUIRE(
        imported.commit(std::move(knownSession), {"import", "test", {}, {}}, known.changes(), {}));
    CHECK(imported.updateMediaHash(source, media, hash, "main"));
    CHECK(imported.version(recordVersion)->session->media.find(source)->hash == hash);
}

TEST_CASE("history budget preserves leases of snapshots replaced by media hash completion") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    EditTxn recording(*vs.head(), vs.nextVersion());
    Track track;
    track.parent = kMaster;
    const Id channel = recording.create(track);
    recording.modify<Track>(kMaster, [&](Track& master) { master.children.push_back(channel); });
    const MediaSource media{"rec/take.wav", "", "wav", 48000, 1, 48000};
    const Id source = recording.create(media);
    Take take;
    take.source = source;
    const Id takeId = recording.create(take);
    Item item;
    item.track = channel;
    item.takes = {takeId};
    item.activeTake = takeId;
    item.length = 1;
    recording.create(item);
    auto session = requireValue(recording.commit());
    const auto recorded = requireValue(vs.commit(std::move(session), {"record", "test", {}, {}},
                                                 recording.changes(), recording.created()));
    auto lease = vs.pin(recorded);
    REQUIRE(vs.updateMediaHash(source, media, "sha256:" + std::string(64, 'a'), "main"));
    run(vs, {inv("track.set", R"({"track":"tr_1","name":"renamed"})")});
    REQUIRE(vs.version(recorded));
    CHECK(lease->media.find(source)->hash.empty());
    REQUIRE(vs.undo());
    CHECK(vs.headVersion("main") == recorded);
    REQUIRE(vs.redo());
    lease.reset();
    vs.enforceBudget();
    CHECK_FALSE(vs.version(recorded));
}

// --- project files keep branches ------------------------------------------------------------

namespace {

VersionStore reopen(const VersionStore& vs, bool history = false) {
    auto opened = requireValue(parseProjectFile(serializeProjectFile(vs, history)));
    REQUIRE_MESSAGE(!opened.branchesDropped,
                    (opened.branchesDropped ? opened.branchesDropped->toString() : std::string()));
    return std::move(opened.store);
}

std::string headText(const VersionStore& vs, std::string_view branch) {
    return serializeProject(*vs.head(branch));
}

// Drums on main; an agent branch adds a bass (tr_2 there) and sets its level
// in two steps; main meanwhile adds keys (also tr_2) and mutes the drums.
VersionStore diverged() {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Drums"})")});
    REQUIRE(vs.createBranch("agent/claude/bass", "main"));
    REQUIRE(vs.switchBranch("agent/claude/bass"));
    run(vs, {inv("track.add", R"({"name": "Bass"})")});
    run(vs, {inv("track.set", R"({"track": "tr_2", "volume_db": -4})")});
    REQUIRE(vs.switchBranch("main"));
    run(vs, {inv("track.add", R"({"name": "Keys"})")});
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    return vs;
}

}  // namespace

TEST_CASE("reopening history keeps the source maps of tempo and harmony views in sync") {
    Session session = Session::create();
    EditTxn song(session, 0);
    song.create(ContextPoint{4., ContextType::Chord, {}, {}, "Dm"});
    song.create(TempoPointObj{8., 90., false});
    VersionStore vs(requireValue(song.commit()));
    run(vs, {inv("track.add", R"({"name":"Kit"})")});
    auto restored = reopen(vs, true);
    const auto initial = restored.head();
    do {
        const auto here = restored.head();
        CHECK(here->timeMap == initial->timeMap);
        CHECK(here->contextView == initial->contextView);
        CHECK(here->tempo.sameStorage(here->timeMap->sourceTempo));
        CHECK(here->meters.sameStorage(here->timeMap->sourceMeters));
        CHECK(here->context.sameStorage(here->contextView->source));
        const auto next = EditTxn(*here, here->version + 1).preview();
        CHECK(here->timeMap == next.timeMap);
        CHECK(here->contextView == next.contextView);
    } while (restored.undo());
    CHECK(restored.head() != initial);
}

TEST_CASE("a project file keeps every branch head, its unmerged steps and the current branch") {
    VersionStore vs = diverged();
    REQUIRE(vs.switchBranch("agent/claude/bass"));
    const std::string text = serializeProjectFile(vs);
    // The document is main's head whichever branch is current.
    auto document = requireValue(parseProject(text));
    CHECK(serializeProject(document) == headText(vs, "main"));

    VersionStore back = reopen(vs);
    CHECK(back.branches() == vs.branches());
    CHECK(back.branch() == "agent/claude/bass");
    for (const auto& name : vs.branches()) CHECK(headText(back, name) == headText(vs, name));
    CHECK(back.nextVersion() == vs.nextVersion());
    CHECK(serializeProjectFile(back) == text);  // saving again changes nothing

    // The branch's own steps are exact and undoable; main's history is not kept.
    const auto steps = back.history();
    REQUIRE(steps.size() == 3);  // both steps and the fork they start from
    CHECK(steps[0]->txn.label == "track.set");
    CHECK(steps[1]->txn.label == "track.add");
    REQUIRE(back.undo());
    REQUIRE(back.undo());
    CHECK(back.head()->tracks.size() == 2);  // the master and the drums: the fork
    CHECK_FALSE(back.undo());
    REQUIRE(back.redo());
    REQUIRE(back.redo());
    REQUIRE(back.switchBranch("main"));
    CHECK_FALSE(back.canUndo());

    // Merging after reopening does what merging before the save did.
    auto before = vs.merge("agent/claude/bass", "main", apply, schemas);
    auto after = back.merge("agent/claude/bass", "main", apply, schemas);
    REQUIRE(before.conflicts.empty());
    REQUIRE_MESSAGE(after.conflicts.empty(),
                    (after.conflicts.empty() ? "" : after.conflicts[0].message));
    CHECK(after.remap == before.remap);
    CHECK(after.remap.at(*Id::parse("tr_2")) == *Id::parse("tr_3"));
    CHECK(track(back, "main", "tr_3")->name == "Bass");
    CHECK(track(back, "main", "tr_3")->volumeDb == -4.0);
    CHECK(track(back, "main", "tr_1")->mute);
    CHECK(headText(back, "main") == headText(vs, "main"));
}

TEST_CASE("a file from before steps said which edits they are is merged all the same") {
    Tracks t;
    t.add("main", "Shared");
    REQUIRE(t.vs.createBranch("idea", "main"));
    t.add("idea", "Idea 1");
    for (const char* name : {"Main 1", "Main 2", "Main 3"}) t.add("main", name);  // joined there
    t.merged("main", "idea");
    t.add("main", "Main 4");
    t.set("idea", "Main 1", "volume_db", -3);
    t.age();
    t.merged("idea", "main");
    CHECK(t.names("main") ==
          std::set<std::string>{"Shared", "Idea 1", "Main 1", "Main 2", "Main 3", "Main 4"});
    CHECK(t.volume("main", "Main 1") == -3);
}

TEST_CASE("a branch of such a file that merged another is merged into main, which did not") {
    Tracks t;
    t.add("main", "Shared");
    for (const char* branch : {"agent", "idea"}) REQUIRE(t.vs.createBranch(branch, "main"));
    t.add("agent", "Agent 1");
    t.set("agent", "Agent 1", "volume_db", -2);
    t.add("idea", "Idea 1");
    t.merged("agent", "idea");
    for (const char* name : {"Main 1", "Main 2"}) t.add("main", name);  // joined in the file
    bool there = false;
    SUBCASE("") {}
    SUBCASE("unless it may have, before they were joined") {
        t.add("main", "Agent 1");
        t.set("main", "Agent 1", "volume_db", -2);
        t.add("main", "Main 3");
        there = true;
    }
    t.age();
    REQUIRE(t.vs.version(t.vs.headVersion("main"))->squashedSteps > 0);
    const auto out = t.merge("idea", "main");
    REQUIRE(out.conflicts.empty() == !there);
    if (there) {
        CHECK(out.conflicts[0].message ==
              "cannot tell which steps of idea are on main already: an older build joined some; "
              "continue on a new branch from main");
        return;
    }
    CHECK(t.names("main") ==
          std::set<std::string>{"Shared", "Agent 1", "Idea 1", "Main 1", "Main 2"});
    CHECK(t.volume("main", "Agent 1") == -2);
}

TEST_CASE("after reopening, a merge still finds both sides' edits of one object") {
    VersionStore vs = diverged();
    REQUIRE(vs.switchBranch("agent/claude/bass"));
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -2})")});  // the drums
    REQUIRE(vs.switchBranch("main"));
    SUBCASE("the same field: a conflict") {
        run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -6})")});
        VersionStore back = reopen(vs);
        const auto head = back.headVersion("main");
        auto m = back.merge("agent/claude/bass", "main", apply, schemas);
        REQUIRE(m.conflicts.size() == 1);
        CHECK(m.conflicts[0].kind == Conflict::Kind::ConcurrentEdit);
        CHECK(m.conflicts[0].step == 2);  // the third step of the branch, as before the save
        CHECK(m.conflicts[0].message.find("volume_db") != std::string::npos);
        CHECK(back.headVersion("main") == head);
    }
    SUBCASE("another field of an object main changed: no conflict") {
        VersionStore back = reopen(vs);  // main muted the drums, the branch set their level
        auto m = back.merge("agent/claude/bass", "main", apply, schemas);
        REQUIRE_MESSAGE(m.conflicts.empty(), (m.conflicts.empty() ? "" : m.conflicts[0].message));
        CHECK(track(back, "main", "tr_1")->mute);
        CHECK(track(back, "main", "tr_1")->volumeDb == -2.0);
    }
}

TEST_CASE("a branch merged, continued and reopened merges only its new steps") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("topic", "main"));
    run(vs, {inv("track.add", R"({"name": "Main track"})")});  // tr_1 on main
    REQUIRE(vs.switchBranch("topic"));
    run(vs, {inv("track.add", R"({"name": "Branch track"})")});            // tr_1 on the branch
    REQUIRE(vs.merge("topic", "main", apply, schemas).conflicts.empty());  // tr_2 on main
    run(vs, {inv("track.set", R"({"track": "tr_1", "volume_db": -9})")});
    VersionStore back = reopen(vs);
    REQUIRE(back.history().size() == 2);  // the new step and where it continues from
    auto m = back.merge("topic", "main", apply, schemas);
    REQUIRE_MESSAGE(m.conflicts.empty(), (m.conflicts.empty() ? "" : m.conflicts[0].message));
    CHECK(m.remap.at(*Id::parse("tr_1")) == *Id::parse("tr_2"));
    CHECK(back.head("main")->tracks.size() == 3);  // no second copy of the branch track
    CHECK(track(back, "main", "tr_1")->volumeDb == 0.0);
    CHECK(track(back, "main", "tr_2")->volumeDb == -9.0);
    CHECK(back.merge("topic", "main", apply, schemas).upToDate);
}

TEST_CASE("a merged and deleted branch leaves nothing behind in the file") {
    VersionStore vs = diverged();
    REQUIRE(vs.merge("agent/claude/bass", "main", apply, schemas).conflicts.empty());
    REQUIRE(vs.deleteBranch("agent/claude/bass"));
    const std::string text = serializeProjectFile(vs);
    CHECK(text.find("\"branches\"") == std::string::npos);
    CHECK(text == serializeProject(*vs.head()));
}

TEST_CASE("a snapshot writes the same file, and what it holds is not leased") {
    const auto undone = [] {  // the id of "Two" stays given out
        VersionStore vs(Session::create());
        run(vs, {inv("track.add", R"({"name": "One"})")});
        run(vs, {inv("track.add", R"({"name": "Two"})")});
        REQUIRE(vs.undo());
        return vs;
    };
    const auto merged = [] {
        VersionStore vs = diverged();
        REQUIRE(vs.merge("agent/claude/bass", "main", apply, schemas).conflicts.empty());
        REQUIRE(vs.switchBranch("agent/claude/bass"));
        run(vs, {inv("track.set", R"({"track": "tr_2", "mute": true})")});
        return vs;
    };
    for (const VersionStore& vs : {undone(), diverged(), merged()})
        for (const bool history : {false, true})
            CHECK(serializeProjectFile(vs.snapshot(history), history, 7) ==
                  serializeProjectFile(vs, history, 7));

    // Which steps the budget joins must not depend on whether a file is being written.
    const auto edited = [](bool writing) {
        Project project;
        project.historyBudgetBytes = 1;
        VersionStore vs(Session::create(project));
        REQUIRE(vs.createBranch("other", "main"));
        std::vector<VersionStore> written;
        for (const char* name : {"A", "B", "C"}) {
            run(vs, {{"track.add", json::Value::object({{"name", name}})}});
            if (writing) written.push_back(vs.snapshot(false));
        }
        return serializeProjectFile(vs, true);
    };
    CHECK(edited(true) == edited(false));
}

namespace {

// The toy commands, with a paste: a track of the name that tr_1 had in the version it copied from.
Replayer pasting(const VersionStore& vs) {
    return [&vs](const Session& base, const RecordedTxn& recorded,
                 std::uint64_t version) -> Result<Replayed> {
        std::vector<Invocation> plain;
        for (std::size_t k = 0; k < recorded.size; ++k) {
            const Invocation i = requireValue(recorded.at(k, {}));
            if (i.command != kPasteStep) {
                plain.push_back(i);
                continue;
            }
            const Version* from =
                vs.version(static_cast<std::uint64_t>(i.args.find("version")->asInt()));
            if (!from) return Error("history.version", "the version is gone");
            const Track* copied = from->session->tracks.find(*Id::parse("tr_1"));
            plain.push_back({"track.add", json::Value::object({{"name", copied->name}})});
        }
        return apply(base, plain, version);
    };
}

std::uint64_t paste(VersionStore& vs, std::uint64_t from) {
    const std::vector<Invocation> step{
        {std::string(kPasteStep),
         json::Value::object({{"version", static_cast<std::int64_t>(from)}})}};
    auto made = requireValue(pasting(vs)(*vs.head(), step, vs.nextVersion()));
    return requireValue(vs.commit(std::move(made.session), {"paste", "test", step, {}},
                                  std::move(made.changes), std::move(made.created)));
}

bool pasted(const VersionStore& vs, std::string_view branch = "main") {
    const auto& tracks = vs.head(branch)->tracks;
    return std::any_of(tracks.begin(), tracks.end(),
                       [](const auto& e) { return e.value->name == "Copied"; });
}

// Merges "idea" into main, or another two; the target has moved on, and so the steps run again.
void replay(VersionStore& vs, std::string_view from = "idea", std::string_view into = "main") {
    const auto merged = vs.merge(from, into, pasting(vs), schemas);
    REQUIRE_MESSAGE(merged.conflicts.empty(), merged.conflicts.front().message);
    CHECK_FALSE(merged.fastForward);
    CHECK(pasted(vs, into));
}

}  // namespace

TEST_CASE("a file keeps the version a branch pasted from until the paste is merged") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Copied"})")});
    std::uint64_t copied = 0;
    SUBCASE("it is behind main's head") {
        copied = vs.headVersion("main");
        run(vs, {inv("track.set", R"({"track": "tr_1", "name": "Changed"})")});
        REQUIRE(vs.createBranch("idea", "main"));
    }
    SUBCASE("main reached it after the branch left") {
        REQUIRE(vs.createBranch("idea", "main"));
        copied = run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
        run(vs, {inv("track.set", R"({"track": "tr_1", "name": "Changed"})")});
    }
    SUBCASE("main undid it and went another way") {
        REQUIRE(vs.createBranch("idea", "main"));
        copied = run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
        const auto clipboard = vs.pin(copied);
        REQUIRE(vs.undo());
        run(vs, {inv("track.set", R"({"track": "tr_1", "name": "Changed"})")});
    }
    REQUIRE(vs.switchBranch("idea"));
    paste(vs, copied);
    REQUIRE(vs.switchBranch("main"));
    run(vs, {inv("track.add", R"({"name": "Later"})")});
    REQUIRE_FALSE(pasted(vs));

    for (const bool history : {false, true}) {
        CAPTURE(history);
        VersionStore back = reopen(vs, history);
        REQUIRE(back.version(copied));
        CHECK(back.version(copied)->session->tracks.find(*Id::parse("tr_1"))->name == "Copied");
        CHECK(back.canUndo() == history);  // it brings no undo on main back
        CHECK(serializeProjectFile(back, history) == serializeProjectFile(vs, history));
        // It is there however often the project is saved before the merge, and not after it.
        VersionStore again = reopen(back);
        replay(again);
        CHECK_FALSE(reopen(again).version(copied));
    }
    replay(vs);
    REQUIRE(vs.undo());
    replay(vs);
    CHECK_FALSE(reopen(vs).version(copied));
}

TEST_CASE("a file keeps the version a branch pasted from though the branch merged main since") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Copied"})")});
    REQUIRE(vs.createBranch("idea", "main"));
    const auto copied = run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    const auto clipboard = vs.pin(copied);
    REQUIRE(vs.undo());
    REQUIRE(vs.switchBranch("idea"));
    paste(vs, copied);
    REQUIRE(vs.switchBranch("main"));
    run(vs, {inv("track.add", R"({"name": "Later"})")});
    replay(vs, "main", "idea");
    run(vs, {inv("track.add", R"({"name": "Later still"})")});
    VersionStore back = reopen(vs);
    REQUIRE(back.version(copied));
    replay(back);
    CHECK_FALSE(reopen(back).version(copied));
}

TEST_CASE("a file keeps the version main pasted from until no branch lacks the paste") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Copied"})")});
    const auto rename = [&](const char* name) {
        return run(vs, {{"track.set", json::Value::object({{"track", "tr_1"}, {"name", name}})}});
    };
    const auto idea = [&](const char* name) {
        REQUIRE(vs.switchBranch("idea"));
        run(vs, {{"track.add", json::Value::object({{"name", name}})}});
        REQUIRE(vs.switchBranch("main"));
    };
    std::uint64_t copied = 0;
    std::shared_ptr<const Session> clipboard;
    SUBCASE("main reached it after the branch left") {
        REQUIRE(vs.createBranch("idea", "main"));
        copied = run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
        rename("Changed");
    }
    SUBCASE("main undid it and went another way") {
        REQUIRE(vs.createBranch("idea", "main"));
        copied = run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
        clipboard = vs.pin(copied);
        REQUIRE(vs.undo());
        rename("Changed");
    }
    if (!copied) {  // it is behind where the branch left
        copied = vs.headVersion("main");
        rename("Changed");
        REQUIRE(vs.createBranch("idea", "main"));
    }
    idea("Own");
    paste(vs, copied);
    clipboard.reset();
    run(vs, {inv("track.add", R"({"name": "Later"})")});

    for (const bool history : {false, true}) {
        CAPTURE(history);
        VersionStore back = reopen(vs, history);
        REQUIRE(back.version(copied));
        CHECK(back.canUndo() == history);  // it brings no undo on main back
        CHECK(serializeProjectFile(back, history) == serializeProjectFile(vs, history));
        VersionStore again = reopen(back);
        replay(again, "main", "idea");
        CHECK_FALSE(reopen(again).version(copied));
    }
    SUBCASE("a merge that was undone is made again") {
        replay(vs, "main", "idea");
        REQUIRE(vs.switchBranch("idea"));
        REQUIRE(vs.undo());
        REQUIRE(vs.undo());
        replay(vs, "main", "idea");
        CHECK_FALSE(reopen(vs).version(copied));
    }
    SUBCASE("a branch that has no steps of its own yet gets some after the project was opened") {
        REQUIRE(vs.createBranch("waiting", "main"));
        const auto later = paste(vs, copied);
        VersionStore back = reopen(vs);
        REQUIRE(back.switchBranch("waiting"));
        run(back, {inv("track.add", R"({"name": "At last"})")});
        replay(back, "main", "waiting");
        CHECK(back.version(later));
    }
    SUBCASE("the branch is merged into main, and goes on") {
        replay(vs);
        idea("Own again");
        VersionStore back = reopen(vs);
        REQUIRE(back.version(copied));
        replay(back, "main", "idea");
        CHECK_FALSE(reopen(back).version(copied));
    }
    SUBCASE("the branch is deleted") {
        REQUIRE(vs.deleteBranch("idea"));
        CHECK_FALSE(reopen(vs).version(copied));
    }
}

TEST_CASE("what a branch pasted from outlives its clipboard, and no more than that") {
    Project project;
    project.historyBudgetBytes = 1;
    VersionStore vs(Session::create(project));
    run(vs, {inv("track.add", R"({"name": "Copied"})")});
    REQUIRE(vs.createBranch("idea", "main"));
    const auto rename = [&](const char* name) {
        return run(vs, {{"track.set", json::Value::object({{"track", "tr_1"}, {"name", name}})}});
    };
    run(vs, {inv("track.set", R"({"track": "tr_1", "mute": true})")});
    const auto copied = vs.headVersion("main");
    auto clipboard = vs.pin(copied);
    rename("Changed");
    REQUIRE(vs.switchBranch("idea"));
    paste(vs, copied);
    clipboard.reset();
    REQUIRE(vs.switchBranch("main"));
    const auto other = rename("Again");
    rename("And again");
    CHECK_FALSE(vs.version(other));  // the budget joins what nothing needs
    REQUIRE(vs.version(copied));
    SUBCASE("the branch is deleted") { REQUIRE(vs.deleteBranch("idea")); }
    SUBCASE("the branch is merged, which can be undone, and then deleted") {
        replay(vs);
        REQUIRE(vs.version(copied));
        REQUIRE(vs.deleteBranch("idea"));
    }
    SUBCASE("the paste is undone, and something else done instead") {
        REQUIRE(vs.switchBranch("idea"));
        REQUIRE(vs.undo());
        vs.enforceBudget();
        REQUIRE(vs.version(copied));              // it can be redone
        CHECK_FALSE(reopen(vs).version(copied));  // not from a file, which has no redo
        rename("Instead");
    }
    rename("At last");
    CHECK_FALSE(vs.version(copied));
}

TEST_CASE("history: true keeps undo and redo; the default keeps neither on main") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "One"})")});
    run(vs, {inv("track.add", R"({"name": "Two"})")});
    run(vs, {inv("track.add", R"({"name": "Three"})")});
    REQUIRE(vs.undo());
    const std::string plain = serializeProjectFile(vs);
    CHECK(plain.find("\"branches\"") == std::string::npos);  // main alone: just the document
    VersionStore flat = reopen(vs);
    CHECK_FALSE(flat.canUndo());
    CHECK_FALSE(flat.canRedo());

    VersionStore back = reopen(vs, true);
    CHECK(headText(back, "main") == headText(vs, "main"));
    REQUIRE(back.canRedo());
    REQUIRE(back.redo());
    CHECK(back.head()->tracks.size() == 4);
    REQUIRE(back.undo());
    REQUIRE(back.undo());
    REQUIRE(back.undo());
    CHECK(back.head()->tracks.size() == 1);
    CHECK_FALSE(back.undo());
    CHECK(serializeProjectFile(reopen(vs, true), true) == serializeProjectFile(vs, true));
}

TEST_CASE("a file has what a plug-in holds beside the versions, and none of them is edited") {
    const auto bytes = [](std::uint8_t b) {
        return std::make_shared<const Blob>(Blob{.data = {b}});
    };
    const auto hash = [](const Blob& blob) { return "sha256:" + sha256Hex(blob.data); };
    const auto as = [&](FxInstance fx, std::uint8_t b) {
        fx.state = hash(*bytes(b));
        fx.params = {{7, b}};
        return fx;
    };
    Id fx, other;
    // Two plug-ins, first with the states 0 and then 1.
    const auto project = [&] {
        EditTxn first(Session::create(), 1);
        FxInstance made;
        made.plugin = {.format = "clap", .id = "x.plugin"};
        fx = first.create(as(made, 0));
        other = first.create(as(made, 0));
        first.modify<Track>(kMaster, [&](Track& t) { t.chain = {fx, other}; });
        first.putBlob(hash(*bytes(0)), bytes(0));
        VersionStore vs(requireValue(first.commit()));
        EditTxn second(*vs.head(), vs.nextVersion());
        second.modify<FxInstance>(fx, [&](FxInstance& f) { f = as(f, 1); });
        second.putBlob(hash(*bytes(1)), bytes(1));
        auto next = requireValue(second.commit());
        REQUIRE(vs.commit(std::move(next), {.label = "state"}, second.changes(), {}));
        return vs;
    };
    const auto held = [&](const VersionStore& vs, bool edited) {
        const FxInstance& now = *vs.head()->fx.find(fx);
        FxInstance holds = as(now, 9);
        holds.displaced = {7};
        return std::vector<HeldSettings>{{fx, now, holds, bytes(9), edited}};
    };
    const auto holds = [&](const VersionStore& vs, std::string_view branch) {
        const auto s = vs.head(branch);
        const FxInstance& f = *s->fx.find(fx);
        const auto last = s->blobs.at(*f.state)->data.front();
        CHECK(f.params.at(7) == last);
        CHECK(f.displaced.size() == (last == 9 ? 1 : 0));
        CHECK(s->fx.find(other)->params.at(7) == 0);
        return last;
    };
    for (const bool edited : {false, true}) {
        CAPTURE(edited);
        VersionStore vs = project();
        run(vs, {inv("track.add", R"({"name": "One"})")});
        REQUIRE(vs.createBranch("idea", "main"));
        REQUIRE(vs.switchBranch("idea"));
        run(vs, {inv("track.add", R"({"name": "Two"})")});
        REQUIRE(vs.switchBranch("main"));
        run(vs, {inv("track.add", R"({"name": "Three"})")});
        run(vs, {inv("track.add", R"({"name": "Four"})")});
        REQUIRE(vs.undo());
        const std::string before = serializeProjectFile(vs, true);
        const std::string text = serializeProjectFile(vs, true, {}, held(vs, edited));
        CHECK(serializeProjectFile(vs, true) == before);
        auto opened = requireValue(parseProjectFile(text));
        REQUIRE_FALSE(opened.branchesDropped);
        VersionStore& back = opened.store;
        CHECK(holds(back, "main") == 9);
        CHECK(holds(back, "idea") == (edited ? 1 : 9));
        if (edited) continue;  // the edit is in no other version
        // The plug-in is as it was wherever history goes, until its own edit is undone.
        REQUIRE(back.redo());
        CHECK(holds(back, "main") == 9);
        auto merged = back.merge("idea", "main", apply, schemas);
        CHECK(merged.conflicts.empty());
        CHECK(holds(back, "main") == 9);
        for (const int expected : {9, 9, 9, 9, 0}) {
            REQUIRE(back.undo());
            CHECK(holds(back, "main") == expected);
        }
    }
    // Settings that the plug-in no longer has in the project stay.
    VersionStore vs = project();
    const auto now = held(vs, false);
    REQUIRE(vs.undo());
    CHECK(serializeProject(withHeld(*vs.head(), now)) == headText(vs, "main"));
}

TEST_CASE("history saves an envelope's derived item list even when only the items changed") {
    EditTxn init(Session::create(), 1);
    Envelope envelope;
    envelope.target = {kMaster, "volume"};
    envelope.points = {{0.0, 0.0}, {8.0, -1.0}};
    const Id lane = init.create(envelope);
    auto initial = requireValue(init.commit());
    VersionStore vs(std::move(initial));
    EditTxn edit(*vs.head(), vs.nextVersion());
    AutomationItem item;
    item.envelope = lane;
    item.position = 2;
    item.length = item.sourceLength = 1;
    const Id id = edit.create(item);
    auto changed = requireValue(edit.commit());
    REQUIRE(vs.commit(std::move(changed), {.label = "add item"}, edit.changes(), edit.created()));

    auto doc = projectFileToJson(vs, true);
    auto& state = doc["branches"]["versions"]["1"]["state"];
    CHECK(state["set"]["/envelopes/" + lane.str()]["items"] == json::Value::array());
    REQUIRE(state["remove"].size() == 1);
    CHECK(state["remove"].at(0) == "/automation_items");
    VersionStore back = reopen(vs, true);
    CHECK(serializeProjectFile(back, true) == serializeProjectFile(vs, true));
    REQUIRE(back.undo());
    CHECK(back.head()->autoItems.empty());
    // Saving with the item undone also persists its allocated ID.
    back = reopen(back, true);
    CHECK(back.head()->next[Kind::AutoItem] > id.n);
    REQUIRE(back.redo());
    CHECK(back.head()->autoItems.contains(id));
    CHECK(headText(back, "main") == headText(vs, "main"));
}

TEST_CASE("a branch that took over a line beside the one it began on opens again") {
    VersionStore vs(Session::create());
    REQUIRE(vs.createBranch("idea", "main"));
    run(vs, {inv("track.add", R"({"name": "Main"})")});
    REQUIRE(vs.createBranch("late", "main"));  // it begins where main is now
    const auto began = vs.headVersion("late");
    REQUIRE(vs.switchBranch("idea"));
    run(vs, {inv("track.add", R"({"name": "Idea"})")});
    REQUIRE(vs.merge("late", "idea", apply, schemas).conflicts.empty());
    REQUIRE(vs.merge("idea", "late", apply, schemas).fastForward);
    const VersionStore back = reopen(vs, true);
    CHECK(headText(back, "late") == headText(vs, "late"));
    SUBCASE("its undo ends where the two lines part") {
        REQUIRE(vs.switchBranch("late"));
        REQUIRE(vs.undo());
        REQUIRE(vs.undo());
        CHECK_FALSE(vs.canUndo());
        CHECK(vs.head()->tracks.size() == 1);
    }
    SUBCASE("a file of an older build, which has it begin beside its line") {
        auto doc = json::parse(serializeProjectFile(vs, true)).value();
        doc["branches"]["refs"]["late"]["base"] = began;
        auto opened = requireValue(projectFileFromJson(doc));
        REQUIRE_FALSE(opened.branchesDropped);
        CHECK(headText(opened.store, "late") == headText(vs, "late"));
    }
}

TEST_CASE("a damaged or stale branches section opens main alone") {
    const VersionStore vs = diverged();
    auto doc = json::parse(serializeProjectFile(vs)).value();
    REQUIRE(doc.find("branches"));
    auto open = [](const json::Value& d) {
        auto opened = requireValue(projectFileFromJson(d));
        REQUIRE(opened.branchesDropped);
        CHECK(opened.store.branches() == std::vector<std::string>{"main"});
        return opened.branchesDropped->code;
    };
    SUBCASE("main edited by a program that does not keep branches") {
        auto edited = doc;
        edited["project"]["name"] = "Renamed elsewhere";
        CHECK(open(edited) == "history.stale");
    }
    SUBCASE("a version missing its parent") {
        auto damaged = doc;
        auto& versions = damaged["branches"]["versions"];
        for (auto& v : versions.asObject())
            if (v.value.find("parents")->size()) {
                v.value["parents"] = json::parse("[999999]").value();
                break;
            }
        CHECK(open(damaged) == "history.saved");
    }
    SUBCASE("a logged step the program may not replay") {
        auto crafted = doc;
        bool replaced = false;
        for (auto& v : crafted["branches"]["versions"].asObject())
            if (const auto* list = v.value.find("invocations"); list && list->size() && !replaced) {
                v.value["invocations"] =
                    json::parse(R"([{"command": "project.save", "args": {"path": "x.json"}}])")
                        .value();
                replaced = true;
            }
        REQUIRE(replaced);
        CHECK(projectFileFromJson(crafted)->branchesDropped == std::nullopt);  // no rule given
        const InvocationCheck edits = [](const Invocation& i) -> Status {
            if (i.command.rfind("track.", 0) == 0) return okStatus();
            return Error("history.command", i.command + " is not an edit");
        };
        auto opened = requireValue(projectFileFromJson(crafted, nullptr, edits));
        REQUIRE(opened.branchesDropped);
        CHECK(opened.branchesDropped->code == "history.command");
        CHECK(opened.branchesDropped->path.find("/invocations/0") != std::string::npos);
        CHECK(opened.store.branches() == std::vector<std::string>{"main"});
        CHECK_FALSE(projectFileFromJson(doc, nullptr, edits)->branchesDropped);  // the real one
    }
    SUBCASE("a version that is a replay of itself") {
        auto damaged = doc;
        auto& versions = damaged["branches"]["versions"].asObject();
        REQUIRE(versions.begin() != versions.end());
        auto& first = *versions.begin();
        first.value["replay_of"] = json::parse(first.key).value();  // a cycle a merge would loop on
        CHECK(open(damaged) == "history.saved");
    }
    SUBCASE("a later version named as what a version replays") {
        auto damaged = doc;
        auto& versions = damaged["branches"]["versions"].asObject();
        std::string newest;
        for (const auto& v : versions)
            newest = std::max(newest, v.key, [](auto& a, auto& b) {
                return a.size() != b.size() ? a.size() < b.size() : a < b;
            });
        versions.begin()->value["replay_of"] = json::parse(newest).value();
        CHECK(open(damaged) == "history.saved");
    }
    SUBCASE("a command that names no edit where it says which it is") {
        auto damaged = doc;
        for (auto& v : damaged["branches"]["versions"].asObject())
            if (auto* list = v.value.find("invocations"); list && list->size()) {
                v.value["invocations"].asArray()[0]["edit"] = json::parse("[3]").value();
                break;
            }
        CHECK(open(damaged) == "history.saved");
    }
    SUBCASE("a redo step that does not continue the head") {
        auto damaged = doc;
        auto& main = damaged["branches"]["refs"]["main"];
        REQUIRE(main.find("head")->asDouble() == main.find("base")->asDouble());
        // Any other saved version: redo would jump there and undo then walk
        // off its parents.
        for (const auto& v : damaged["branches"]["versions"].asObject())
            if (v.key !=
                std::to_string(static_cast<std::uint64_t>(main.find("head")->asDouble()))) {
                main["redo"] = json::Value::array();
                main["redo"].push_back(json::parse(v.key).value());
                break;
            }
        REQUIRE(main.find("redo"));
        CHECK(open(damaged) == "history.saved");
    }
    SUBCASE("a state that does not load") {
        auto damaged = doc;
        for (auto& v : damaged["branches"]["versions"].asObject())
            if (v.value.find("state")) {
                v.value["state"]["set"]["/tracks/tr_9"] = json::parse(R"({"type": 4})").value();
                break;
            }
        CHECK(open(damaged) == "history.saved");
    }
}

#if SUPPLE_MEMORY_LIMIT_TEST
TEST_CASE("many saved versions of a large document open in bounded memory") {
    // 2,005 versions of a project with 128 KiB of notes, each decoded in full before any sharing,
    // need well over 256 MiB. Rebuilt oldest first, each shares its parent's objects as it is
    // decoded.
    Project project;
    project.notes = std::string(128 * 1024, 'n');
    VersionStore vs(Session::create(std::move(project)));
    run(vs, {inv("track.add", R"({"name": "One"})")});
    auto doc = json::parse(serializeProjectFile(vs, true)).value();
    auto& section = doc["branches"];
    auto& versions = section["versions"].asObject();
    REQUIRE(versions.size() == 2);
    json::Value root = versions.begin()->value, head = std::next(versions.begin())->value;
    REQUIRE(root.find("state"));
    REQUIRE_FALSE(head.find("state"));
    constexpr std::uint64_t n = 2005;
    json::Value chain = json::Value::object();
    for (std::uint64_t id = 1; id <= n; ++id) {
        json::Value v = id == n ? head : root;
        // Each earlier version equals the document: a full decode each.
        if (id != n) v["state"] = json::Value::object();
        v["parents"] = json::Value::array();
        if (id > 1) v["parents"].push_back(id - 1);
        chain[std::to_string(id)] = std::move(v);
    }
    section["versions"] = std::move(chain);
    section["next_version"] = n + 1;
    section["refs"]["main"]["head"] = n;
    section["refs"]["main"]["base"] = 1;
    section["refs"]["main"].asObject().erase("redo");
    const std::string text = json::writeCanonical(doc);
    REQUIRE(text.size() < 1024 * 1024);  // a small file

    // A child process gets 160 MiB more address space than it has now.
    std::size_t pages = 0;
    std::ifstream("/proc/self/statm") >> pages;
    const auto limit = static_cast<rlim_t>(pages) * static_cast<rlim_t>(sysconf(_SC_PAGESIZE)) +
                       (rlim_t{160} << 20);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        rlimit cap{limit, limit};
        if (setrlimit(RLIMIT_AS, &cap) != 0) _exit(9);
        try {
            auto opened = parseProjectFile(text);
            if (!opened) _exit(4);
            if (opened->branchesDropped) _exit(2);
            _exit(opened->store.canUndo() ? 0 : 5);
        } catch (const std::bad_alloc&) {
            _exit(3);  // escaped the loader
        }
    }
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);  // 3: bad_alloc escaped; 2: refused as too large
}
#endif

TEST_CASE("a project saved before branches were kept opens as main") {
    VersionStore vs(Session::create());
    run(vs, {inv("track.add", R"({"name": "Old"})")});
    auto doc = projectToJson(*vs.head());
    doc["schema"] = "supple.project/2.13";
    auto opened = requireValue(projectFileFromJson(doc));
    CHECK_FALSE(opened.branchesDropped);
    CHECK(opened.store.branches() == std::vector<std::string>{"main"});
    CHECK(opened.store.head()->tracks.find(*Id::parse("tr_1"))->name == "Old");
}

TEST_CASE("a project file carries the autosave number it holds, beside its branches") {
    // Autosaves are compared by number, not file time. The count reads back, with or without a
    // branches section, and leaves main's document and its hash alone.
    for (bool branches : {false, true}) {
        CAPTURE(branches);
        VersionStore vs = branches ? diverged() : VersionStore(Session::create());
        const std::string plain = serializeProjectFile(vs);
        const std::string text = serializeProjectFile(vs, false, 7);
        CHECK(text.find("\"autosaved_through\": 7") != std::string::npos);
        auto opened = requireValue(parseProjectFile(text));
        CHECK_FALSE(opened.branchesDropped);
        REQUIRE(opened.autosavedThrough);
        CHECK(*opened.autosavedThrough == 7);
        CHECK(serializeProjectFile(opened.store, false, 7) == text);
        auto without = requireValue(parseProjectFile(plain));
        CHECK_FALSE(without.autosavedThrough);
        auto doc = json::parse(text).value();
        doc["autosaved_through"] = "seven";
        std::vector<schema::Warning> warnings;
        auto bad = requireValue(
            parseProjectFile(json::writeCanonical(doc), &warnings));  // the project still opens
        CHECK_FALSE(bad.autosavedThrough);
        CHECK(std::any_of(warnings.begin(), warnings.end(), [](const schema::Warning& w) {
            return w.code == "project.autosaved_through";
        }));
    }
}

TEST_CASE("history accounting measures only the new snapshot on an ordinary commit") {
    VersionStore store(Session::create());
    run(store, {inv("track.add", R"({"name":"A"})")});
    // Warm any lazy cache; measure work, never elapsed time.
    (void)store.retainedBytes();
    const auto start = store.accountingVisits();
    for (unsigned i = 0; i < 128; ++i) {
        auto args =
            json::Value::object({{"track", "tr_1"}, {"volume_db", -static_cast<double>(i % 64)}});
        run(store, {{"track.set", std::move(args)}});
        (void)store.retainedBytes();
        store.enforceBudget();
    }
    CHECK(store.accountingVisits() - start == 128);
}

TEST_CASE("incremental history bytes and retention match a full recount across mutations") {
    VersionStore fast(Session::create()), slow(Session::create());
    auto check = [&] {
        CHECK(fast.retainedBytes() == VersionStoreAccountingTest::recount(fast));
        CHECK(slow.retainedBytes() == fast.retainedBytes());
        CHECK(serializeProjectFile(fast, true) == serializeProjectFile(slow, true));
    };
    auto edit = [&](std::vector<Invocation> commands, const std::string& key = "") {
        VersionStoreAccountingTest::reset(slow);
        run(fast, commands, key);
        run(slow, commands, key);
        check();
    };
    edit({inv("track.add", R"({"name":"A"})")});
    for (int i = 0; i < 80; ++i) {
        if (i == 4) {
            REQUIRE(fast.createBranch("keep", "main"));
            REQUIRE(slow.createBranch("keep", "main"));
        }
        if (i > 0 && i < 30 && i % 11 == 0) {
            REQUIRE(fast.undo());
            REQUIRE(slow.undo());
        }
        auto args =
            json::Value::object({{"track", "tr_1"}, {"name", "change " + std::to_string(i)}});
        edit({{"track.set", std::move(args)}}, i % 4 ? "gesture" : "");
        if (i == 20) {
            REQUIRE(fast.deleteBranch("keep"));
            REQUIRE(slow.deleteBranch("keep"));
            check();
        }
        if (i == 30 || i == 60) {
            for (auto* store : {&fast, &slow}) {
                EditTxn txn(*store->head(), store->nextVersion());
                auto project = txn.project();
                project.historyBudgetBytes = i == 30 ? 24000 : 1;
                txn.setProject(std::move(project));
                auto changes = txn.changes();
                auto result = requireValue(txn.commit());
                REQUIRE(store->commit(std::move(result), {"budget", "test", {}, {}},
                                      std::move(changes), {}));
            }
            check();
        }
    }
    // Copy survives destruction of its source, then coalesces and drops nodes.
    VersionStore copy = [&] {
        VersionStore temporary = fast;
        return temporary;
    }();
    const auto bytes = fast.retainedBytes();
    CHECK(copy.retainedBytes() == bytes);
    run(copy, {inv("track.set", R"({"track":"tr_1","name":"copy only"})")}, "gesture");
    CHECK(copy.retainedBytes() == VersionStoreAccountingTest::recount(copy));
    CHECK(fast.retainedBytes() == bytes);
}

TEST_CASE("a project keeps the states its plug-ins have and those its steps name, no others") {
    std::size_t size = 1;
    const auto bytes = [&](std::uint8_t b) { return std::vector<std::uint8_t>(size, b); };
    const auto text = [&](std::uint8_t b) { return "sha256:" + sha256Hex(bytes(b)); };
    Id fx;
    // A step gives the plug-in these states one after the other, and names each of them.
    const auto step = [&](VersionStore& vs, const std::vector<std::uint8_t>& states,
                          std::string key = {}) {
        EditTxn t(*vs.head(), vs.nextVersion());
        TxnRecord record{"fx.state", "test", {}, std::move(key)};
        for (const auto b : states) {
            t.putBlob(text(b), std::make_shared<const Blob>(Blob{.data = bytes(b)}));
            t.modify<FxInstance>(fx, [&](FxInstance& f) { f.state = text(b); });
            record.invocations.push_back(inv("fx.state", R"({"state":")" + text(b) + "\"}"));
        }
        auto next = requireValue(t.commit(EditTxn::Source::Command));
        REQUIRE(vs.commit(std::move(next), record, t.changes(), {}));
    };
    const auto project = [&](std::uint64_t budget) {
        Project p;
        p.historyBudgetBytes = budget;
        EditTxn first(Session::create(p), 1);
        FxInstance made;
        made.plugin = {.format = "clap", .id = "x.plugin"};
        fx = first.create(made);
        first.modify<Track>(kMaster, [&](Track& t) { t.chain = {fx}; });
        return VersionStore(requireValue(first.commit()));
    };
    const auto states = [&](const Session& s) {
        std::set<std::string> out;
        for (const auto& [hash, blob] : s.blobs) out.insert(hash);
        return out;
    };
    const auto inFile = [&](const VersionStore& vs) {
        return states(*requireValue(parseProjectFile(serializeProjectFile(vs))).store.head());
    };
    using States = std::set<std::string>;

    VersionStore vs = project(1ULL << 30);
    for (std::uint8_t b = 0; b < 10; ++b) step(vs, {b});
    CHECK(states(*vs.head()) == States{text(9)});
    CHECK(inFile(vs) == States{text(9)});
    REQUIRE(vs.undo());
    CHECK(states(*vs.head()) == States{text(8)});
    // A step that brought two holds both. Alone in a file, nothing runs it again.
    step(vs, {20, 21});
    CHECK(states(*vs.head()) == States{text(20), text(21)});
    CHECK(inFile(vs) == States{text(21)});
    // One gesture, one step.
    step(vs, {30}, "gesture");
    step(vs, {31}, "gesture");
    CHECK(states(*vs.head()) == States{text(30), text(31)});
    step(vs, {40});
    CHECK(states(*vs.head()) == States{text(40)});
    // The one that was there, named again and replaced.
    step(vs, {40, 41});
    CHECK(states(*vs.head()) == States{text(40), text(41)});

    // A step that takes over earlier ones, in the history and in a file with a branch, has the
    // states that a merge of it will ask for.
    for (const std::uint64_t budget : {std::uint64_t{1}, std::uint64_t{1} << 30}) {
        CAPTURE(budget);
        VersionStore branched = project(budget);
        REQUIRE(branched.createBranch("idea", "main"));
        REQUIRE(branched.switchBranch("idea"));
        for (std::uint8_t b = 0; b < 5; ++b) step(branched, {b});
        step(branched, {6, 7});
        const auto named = [&](const VersionStore& store) {
            std::size_t checked = 0;
            store.forEachVersion([&](const Version& v) {
                for (const auto& call : v.txn.invocations) {
                    CHECK(v.session->blobs.contains(call.args.find("state")->asString()));
                    ++checked;
                }
            });
            return checked;
        };
        CHECK(named(branched) == 7);
        CHECK(named(requireValue(parseProjectFile(serializeProjectFile(branched))).store) == 7);
        // Main's steps too, which can be merged into the other branch: a file has them in one.
        REQUIRE(branched.switchBranch("main"));
        for (std::uint8_t b = 10; b < 15; ++b) step(branched, {b});
        CHECK(named(branched) == 12);
        CHECK(named(requireValue(parseProjectFile(serializeProjectFile(branched))).store) == 12);
    }

    // Of main alone no step runs again, and the budget is for what can be undone.
    size = 16 * 1024;
    VersionStore full = project(20 * size);
    for (std::uint8_t b = 0; b < 60; ++b) step(full, {b});
    CHECK(full.retainedBytes() <= 20 * size);
    CHECK(full.history(100).size() > 10);
    CHECK(full.historyTruncated());
}

TEST_CASE("a merged step keeps the states it names, and can be merged on") {
    // Commands that give a plug-in a state, by its hash, or set a track. A state is looked for in
    // every version there is.
    const std::vector<std::uint8_t> bytes[] = {{0}, {1}, {2}};
    const auto text = [&](std::size_t k) { return "sha256:" + sha256Hex(bytes[k]); };
    const Id fx{Kind::Fx, 1};
    Project small;
    small.historyBudgetBytes = 1;  // earlier steps go into one
    EditTxn first(Session::create(small), 1);
    FxInstance made;
    made.plugin = {.format = "clap", .id = "x.plugin"};
    REQUIRE(first.create(made) == fx);
    first.modify<Track>(kMaster, [&](Track& t) { t.chain = {fx}; });
    VersionStore vs(requireValue(first.commit()));
    const auto replay = [&](const Session& base, const RecordedTxn& recorded,
                            std::uint64_t version) -> Result<Replayed> {
        EditTxn t(base, version);
        for (std::size_t k = 0; k < recorded.size; ++k) {
            const auto step = recorded.at(k, {});
            if (!step) return step.error();
            const auto* state = step->args.find("state");
            if (!state) {
                t.modify<Track>(kMaster, [&](Track& tr) {
                    if (const auto* name = step->args.find("name")) tr.name = name->asString();
                    if (const auto* mute = step->args.find("mute")) tr.mute = mute->asBool();
                });
                continue;
            }
            const std::string hash = state->asString();
            std::shared_ptr<const Blob> blob;
            vs.forEachVersion([&](const Version& v) {
                if (v.session->blobs.contains(hash)) blob = v.session->blobs.at(hash);
            });
            if (!blob) return Error("fx.state_missing", "no version holds " + hash);
            t.putBlob(hash, blob);
            t.modify<FxInstance>(fx, [&](FxInstance& f) { f.state = hash; });
        }
        auto changes = t.changes();
        auto s = t.commit(EditTxn::Source::Command);
        if (!s) return std::move(s).error();
        return Replayed{std::move(*s), std::move(changes), {}};
    };
    const auto edit = [&](Invocation step) {
        auto r = requireValue(replay(*vs.head(), RecordedTxn({step}), vs.nextVersion()));
        requireValue(vs.commit(std::move(r.session), {step.command, "test", {step}, {}},
                               std::move(r.changes), {}));
    };
    const auto give = [&](std::size_t k) {
        EditTxn t(*vs.head(), vs.nextVersion());
        t.putBlob(text(k), std::make_shared<const Blob>(Blob{.data = bytes[k]}));
        t.modify<FxInstance>(fx, [&](FxInstance& f) { f.state = text(k); });
        auto changes = t.changes();
        auto s = requireValue(t.commit(EditTxn::Source::Command));
        requireValue(vs.commit(
            std::move(s),
            {"fx.state", "test", {inv("fx.state", R"({"state":")" + text(k) + "\"}")}, {}},
            std::move(changes), {}));
    };
    REQUIRE(vs.createBranch("idea", "main"));
    REQUIRE(vs.createBranch("third", "main"));
    REQUIRE(vs.switchBranch("idea"));
    for (const std::size_t k : {0u, 1u, 2u}) give(k);
    REQUIRE(vs.switchBranch("main"));
    edit(inv("track.set", R"({"name":"Main went on"})"));
    REQUIRE(vs.merge("idea", "main", replay, schemas).conflicts.empty());
    CHECK(vs.head()->fx.find(fx)->state == text(2));
    REQUIRE(vs.deleteBranch("idea"));
    // What a file keeps of it does too.
    vs = requireValue(parseProjectFile(serializeProjectFile(vs))).store;
    REQUIRE(vs.switchBranch("third"));
    edit(inv("track.set", R"({"mute":true})"));
    const auto merged = vs.merge("main", "third", replay, schemas);
    for (const auto& c : merged.conflicts) CHECK_MESSAGE(false, c.message);
    CHECK(vs.head()->fx.find(fx)->state == text(2));
}
