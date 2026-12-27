// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Random histories on several branches, merged in every direction, against what a merge promises.
#include <doctest/doctest.h>
#include <supple/model/groups.h>
#include <supple/model/project_file.h>
#include <supple/model/session_edits.h>
#include <supple/model/versions.h>
#include <supple/test/result.h>
#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

using namespace supple;
using namespace supple::model;

namespace {

// Small commands that do beside what they name what the app's do: a linked fader takes its peers
// along, an item its automation, a module goes where there is room. Each has the number of its
// edit in it.
class Commands {
  public:
    Commands(EditTxn& t, const json::Value& args) : t_(t), args_(args) {}

    Status run(std::string_view command) {
        if (command == "track.add") {
            addStrip(text("name"));
        } else if (command == "pair.add") {
            TrackGroup pair;
            pair.name = text("name");
            pair.links = {"volume"};
            for (const char* half : {"a", "b"})
                pair.members.push_back(addStrip(text("name") + half));
            t_.create(std::move(pair));
        } else if (command == "rack.add") {
            SUPPLE_TRY(there<Track>("track"));
            Rack rack;
            rack.track = id("track");
            rack.name = text("name");
            t_.create(std::move(rack));
        } else if (command == "track.remove") {
            SUPPLE_TRY(there<Track>("track"));
            removeStrip();
        } else if (command == "track.set") {
            SUPPLE_TRY(there<Track>("track"));
            setTrack();
        } else if (command == "fx.add") {
            SUPPLE_TRY(there<Track>("track"));
            FxInstance fx;
            fx.plugin.id = fx.plugin.name = text("name");
            SUPPLE_TRY(insertFx(t_, {id("track")}, t_.create(std::move(fx))));
        } else if (command == "fx.move") {
            SUPPLE_TRY(moveFx());
        } else if (command == "fx.remove") {
            SUPPLE_TRY(there<FxInstance>("fx"));
            removeFx(t_, id("fx"));
        } else if (command == "item.add") {
            SUPPLE_TRY(there<Track>("track"));
            addItem();
        } else if (command == "item.set") {
            SUPPLE_TRY(there<Item>("item"));
            SUPPLE_TRY(setItem());
        } else if (command == "item.remove") {
            SUPPLE_TRY(there<Item>("item"));
            const auto levels = t_.all<AutomationItem>();
            const auto level = std::ranges::find_if(levels, [&](const auto& one) {
                return one.value->name == t_.get<Item>(id("item"))->notes;
            });
            if (level != levels.end()) t_.remove<AutomationItem>(level->id);
            removeItem(t_, id("item"));
        } else if (command == "item.split") {
            SUPPLE_TRY(there<Item>("item"));
            SUPPLE_TRY(splitInTwo());
        } else if (command == "take.add") {
            SUPPLE_TRY(there<Item>("item"));
            Take take;
            take.name = text("name");
            const Id added = t_.create(std::move(take));
            t_.modify<Item>(id("item"), [&](Item& item) {
                item.takes.push_back(added);
                if (!item.activeTake) item.activeTake = added;
            });
        } else if (command == "take.set") {
            SUPPLE_TRY(there<Take>("take"));
            t_.modify<Take>(id("take"), [&](Take& take) { take.gainDb = number("gain"); });
        } else if (command == "take.remove") {
            SUPPLE_TRY(there<Take>("take"));
            removeTake();
        } else if (command == "module.add" || command == "module.paste") {
            SUPPLE_TRY(addModule());
        } else if (command == "module.remove") {
            SUPPLE_TRY(there<RackModule>("module"));
            t_.remove<RackModule>(id("module"));
        } else if (command == "module.set") {
            SUPPLE_TRY(there<RackModule>("module"));
            t_.modify<RackModule>(id("module"), [&](RackModule& m) {
                if (args_.find("x")) m.x = number("x");
                if (args_.find("y")) m.y = number("y");
                if (args_.find("gain")) m.params["gain"] = number("gain");
            });
        } else {
            return Error("command.unknown", "unknown command " + std::string(command));
        }
        return okStatus();
    }

    // What a merge knows of them, as cmd::CommandInfo says it of the app's.
    static CommandShape shape(std::string_view command) {
        static const json::Value args = json::parse(R"({"type": "object", "properties": {
            "track": {"type": "string", "pattern": "^tr_[0-9]+$"},
            "fx": {"type": "string", "pattern": "^fx_[0-9]+$"},
            "item": {"type": "string", "pattern": "^it_[0-9]+$"},
            "take": {"type": "string", "pattern": "^tk_[0-9]+$"},
            "rack": {"type": "string", "pattern": "^rk_[0-9]+$"},
            "module": {"type": "string", "pattern": "^mo_[0-9]+$"},
            "name": {"type": "string"}}})")
                                            .value();
        static const auto needs = [](const char* object) {
            json::Value out = args;
            out["required"] = json::Value::array();
            out["required"].push_back(object);
            return out;
        };
        static const json::Value track = needs("track"), item = needs("item"),
                                 module = needs("module"), fx = needs("fx");
        CommandShape shape(&args);
        if (command == "track.set") {
            shape = &track;
            shape.values = {"volume_db", "mute"};
        } else if (command == "item.set") {
            shape = &item;
            shape.values = {"position", "track"};
        } else if (command == "module.set") {
            shape = &module;
            shape.values = {"x", "y", "gain"};
        } else if (command == "fx.move") {
            shape = &fx;
            shape.whole = true;
        }
        return shape;
    }

    static Result<Replayed> replay(const Session& base, const RecordedTxn& recorded,
                                   std::uint64_t version) {
        EditTxn t(base, version);
        for (std::size_t k = 0; k < recorded.size; ++k) {
            const auto call = recorded.at(k, t.created());
            if (!call) return call.error();
            SUPPLE_TRY(Commands(t, call->args).run(call->command));
        }
        auto changes = t.changes();
        auto created = t.created();
        auto after = t.commit();
        if (!after) return std::move(after).error();
        return Replayed{std::move(*after), std::move(changes), std::move(created)};
    }

  private:
    std::string text(const char* name) const { return args_.find(name)->asString(); }
    double number(const char* name) const { return args_.find(name)->asDouble(); }
    Id id(const char* name) const { return *Id::parse(text(name)); }
    template <class T>
    Status there(const char* name) const {
        if (t_.exists<T>(id(name))) return okStatus();
        return Error("unknown", "no such " + std::string(name), "/" + std::string(name));
    }

    Id addStrip(const std::string& name) {
        Track track;
        track.name = name;
        track.parent = kMaster;
        const Id strip = addTrack(t_, std::move(track));
        Envelope level;
        level.target = {strip, "volume"};
        t_.create(std::move(level));
        return strip;
    }
    void removeStrip() {
        std::vector<Id> racks;
        for (const auto& rack : t_.all<Rack>())
            if (rack.value->track == id("track")) racks.push_back(rack.id);
        for (const Id rack : racks) removeRack(t_, rack);
        removeTrack(t_, id("track"));
    }
    void setTrack() {
        const Id track = id("track");
        if (args_.find("mute"))
            t_.modify<Track>(track, [&](Track& to) { to.mute = args_.find("mute")->asBool(); });
        if (!args_.find("volume_db")) return;
        const double by = number("volume_db") - t_.get<Track>(track)->volumeDb;
        for (const Id linked : linkedTracks(t_.preview(), track, "volume"))
            t_.modify<Track>(linked, [&](Track& to) { to.volumeDb += by; });
    }
    Status moveFx() {
        SUPPLE_TRY(there<FxInstance>("fx"));
        const auto chain = chainOf(t_, id("fx"));
        takeOutFx(t_, id("fx"));
        const auto last = static_cast<std::int64_t>(chainFx(t_, *chain).size());
        return insertFx(t_, *chain, id("fx"), std::min(last, args_.find("index")->asInt()));
    }
    Id levelOf(Id track) const {
        for (const auto& envelope : t_.all<Envelope>())
            if (envelope.value->target.object == track) return envelope.id;
        return {Kind::Envelope, 0};
    }
    void addItem() {
        Item item;
        item.track = id("track");
        item.position = number("position");
        item.length = 4;
        item.notes = text("name");
        AutomationItem level;
        level.envelope = levelOf(item.track);
        level.position = item.position;
        level.name = item.notes;
        t_.create(std::move(item));
        t_.create(std::move(level));
    }
    // The right half and its takes are named after their originals and the edit.
    Status splitInTwo() {
        auto halves = splitItem(t_, id("item"), number("at"));
        if (!halves) return std::move(halves).error();
        const std::string by = "/" + std::to_string(args_.find("edit")->asInt());
        t_.modify<Item>(halves->second, [&](Item& item) { item.notes += by; });
        for (const Id take : std::vector(t_.get<Item>(halves->second)->takes))
            t_.modify<Take>(take, [&](Take& copy) { copy.name += by; });
        return okStatus();
    }
    void removeTake() {
        const Id take = id("take");
        for (const auto& item : t_.all<Item>()) {
            if (std::ranges::find(item.value->takes, take) == item.value->takes.end()) continue;
            Item without = *item.value;
            std::erase(without.takes, take);
            if (without.activeTake == take) {
                without.activeTake.reset();
                if (!without.takes.empty()) without.activeTake = without.takes.front();
            }
            t_.put(item.id, std::move(without));
            break;
        }
        removeTakes(t_, {&take, 1});
    }
    Status setItem() {
        Item to = *t_.get<Item>(id("item"));
        const double from = to.position;
        if (args_.find("position")) to.position = number("position");
        if (args_.find("track")) {
            SUPPLE_TRY(there<Track>("track"));
            to.track = id("track");
        }
        for (const auto& level : t_.all<AutomationItem>()) {
            if (level.value->name != to.notes) continue;
            AutomationItem along = *level.value;
            along.position += to.position - from;
            along.envelope = levelOf(to.track);
            t_.put(level.id, std::move(along));
            break;
        }
        t_.put(id("item"), std::move(to));
        return okStatus();
    }
    Status addModule() {
        RackModule module;
        if (args_.find("rack")) {
            SUPPLE_TRY(there<Rack>("rack"));
            module.rack = id("rack");
        } else {  // what was copied
            SUPPLE_TRY(there<RackModule>("module"));
            module.rack = t_.get<RackModule>(id("module"))->rack;
            module.params["gain"] = number("gain");
        }
        module.type = "test.module";
        module.label = text("name");
        std::set<double> occupied;
        for (const auto& other : t_.all<RackModule>())
            if (other.value->rack == module.rack) occupied.insert(other.value->x);
        for (module.x = module.y = 0; occupied.contains(module.x);) module.x += 10;
        t_.create(std::move(module));
        return okStatus();
    }

    EditTxn& t_;
    const json::Value& args_;
};

// What a song has to say, by the names that its things keep wherever they are: "T3.volume" and,
// for one that is there, "T3".
using Facts = std::map<std::string, std::string>;

std::string nameOf(const Session& s, Id id) {
    if (const auto* track = s.tracks.find(id)) return track->name;
    if (const auto* item = s.items.find(id)) return item->notes;
    if (const auto* take = s.takes.find(id)) return take->name;
    if (const auto* fx = s.fx.find(id)) return fx->plugin.name;
    if (const auto* rack = s.racks.find(id)) return rack->name;
    return s.modules.find(id)->label;
}

Facts factsOf(const Session& s) {
    Facts out;
    const auto put = [&](const std::string& fact, std::string is) {
        CHECK_MESSAGE(out.emplace(fact, std::move(is)).second, fact << " is there twice");
    };
    const auto text = [](double number) { return std::to_string(static_cast<int>(number)); };
    for (const auto& [id, rev, track] : s.tracks) {
        if (id == kMaster) continue;
        put(track->name, "");
        put(track->name + ".volume", text(track->volumeDb));
        put(track->name + ".mute", track->mute ? "on" : "off");
        std::string chain;
        for (const Id fx : track->chain) {
            const std::string name = nameOf(s, fx);
            put(name, "");
            chain += name + " ";
        }
        put(track->name + ".chain", std::move(chain));
    }
    for (const auto& [id, rev, pair] : s.groups) {
        std::string members;
        for (const Id track : pair->members) members += nameOf(s, track) + " ";
        put(pair->name, "");
        put(pair->name + ".members", std::move(members));
    }
    for (const auto& [id, rev, item] : s.items) {
        put(item->notes, "");
        put(item->notes + ".position", text(item->position));
        put(item->notes + ".length", text(16 * item->length));
        put(item->notes + ".track", nameOf(s, item->track));
        put(item->notes + ".active", item->activeTake ? nameOf(s, *item->activeTake) : "");
        for (const Id played : item->takes) {
            const Take& take = *s.takes.find(played);
            put(take.name, "");
            put(take.name + ".item", item->notes);
            put(take.name + ".gain", text(take.gainDb));
        }
    }
    for (const auto& [id, rev, level] : s.autoItems) {
        put(level->name + ".level.position", text(level->position));
        put(level->name + ".level.track",
            nameOf(s, s.envelopes.find(level->envelope)->target.object));
    }
    std::set<std::pair<Id, double>> places;
    for (const auto& [id, rev, rack] : s.racks) put(rack->name, "");
    for (const auto& [id, rev, module] : s.modules) {
        put(module->label, "");
        put(module->label + ".rack", nameOf(s, module->rack));
        put(module->label + ".gain", json::writeCompact(module->params));
        put(module->label + ".place", text(module->x) + " " + text(module->y));
        CHECK_MESSAGE(places.emplace(module->rack, module->x).second,
                      module->label << " is on top of another");
    }
    return out;
}

// What the branches should have after any mix of edits and merges: every edit once, and each
// fact as the last of the edits left it that changed it.
struct Histories {
    struct Edit {
        std::set<std::string> changed, used;  // facts; what is gone was changed
        Facts after;                          // those it changed, but for what went
        std::string moved;                    // a plug-in in its chain
        std::string split;                    // an item
        bool removes = false;
    };
    VersionStore vs;
    std::map<int, Edit> edits;
    std::map<std::uint64_t, std::set<int>> has;  // the edits of each version
    std::vector<std::string> branches{"main"};
    std::uint64_t random;
    // Whether old steps are joined, by the budget or by a file. Then a merge is undone as a whole:
    // what it ran may be one step by now, of which a part would count as a change of its own.
    // Without, it is also undone in part, but nothing is put back: halfway through a merge that
    // can hide what the other branch did later.
    bool joins;
    bool takes;                      // whether most edits are of items and their takes
    std::set<std::uint64_t> within;  // steps of a merge after its first
    int conflicts = 0, merges = 0, tookOver = 0, both = 0;
    int beside = 0, lacking = 0;  // copies that a step made on one side only
    std::string log;

    Histories(std::uint64_t seed, const Project& project, bool joined)
        : vs(Session::create(project)),
          has{{vs.headVersion("main"), {}}},
          random(seed * 7919),
          joins(joined),
          takes(seed % 2 == 0) {}
    std::uint64_t pick(std::uint64_t below) {
        random = random * 6364136223846793005u + 1442695040888963407u;
        return (random >> 33) % below;
    }
    template <class T>
    const typename IdMap<T>::Entry* any(const IdMap<T>& all, std::size_t from = 0) {
        if (all.size() <= from) return nullptr;
        auto it = all.begin();
        std::advance(it, static_cast<std::ptrdiff_t>(from + pick(all.size() - from)));
        return &*it;
    }

    // Something that another branch has removed, by the name that all of them have for it.
    template <class T>
    const typename IdMap<T>::Entry* removedElsewhere(const Session& s, const IdMap<T>& all,
                                                     std::size_t from = 0) {
        const std::string& other = branches[pick(branches.size())];
        const Facts there = factsOf(*vs.head(other));
        const std::set<int>& known = has.at(vs.headVersion(other));
        std::vector<const typename IdMap<T>::Entry*> out;
        auto it = all.begin();
        std::advance(it, static_cast<std::ptrdiff_t>(std::min(from, all.size())));
        for (; it != all.end(); ++it) {
            const std::string name = nameOf(s, it->id);
            bool had = !there.contains(name);
            for (std::size_t at = 1; had && at < name.size(); ++at)
                if (std::isdigit(name[at]) && !std::isdigit(name[at - 1]))
                    had = known.contains(std::stoi(name.substr(at)));
            if (had) out.push_back(&*it);
        }
        return out.empty() ? nullptr : out[pick(out.size())];
    }
    std::optional<std::pair<std::string, json::Value>> sameRemoval(const Session& s,
                                                                   json::Value args) {
        const auto removal = [&](const char* arg, const auto* found) {
            args[arg] = found->id.str();
            return std::pair{std::string(arg) + ".remove", args};
        };
        if (const auto* track = removedElsewhere(s, s.tracks, 1)) return removal("track", track);
        if (const auto* item = removedElsewhere(s, s.items)) return removal("item", item);
        if (const auto* take = removedElsewhere(s, s.takes)) return removal("take", take);
        if (const auto* fx = removedElsewhere(s, s.fx)) return removal("fx", fx);
        if (const auto* module = removedElsewhere(s, s.modules)) return removal("module", module);
        return {};
    }

    // One command on things of the song: what it names and what it is to be.
    std::pair<std::string, json::Value> command(const Session& s, int number) {
        json::Value args = json::Value::object({{"edit", number}});
        const auto of = [&](const char* arg, Id id) { args[arg] = id.str(); };
        const std::string n = std::to_string(number);
        if (branches.size() > 1 && pick(8) == 0)
            if (auto removal = sameRemoval(s, args)) return *std::move(removal);
        const auto kind = takes && pick(4) != 0 ? 20 + pick(6) : pick(26);
        const auto* track = any(s.tracks, 1);  // after the master
        if (!track || kind < 3) return {"track.add", (args["name"] = "T" + n, args)};
        if (kind == 3) return {"pair.add", (args["name"] = "P" + n, args)};
        if (kind == 4 && s.tracks.size() > 3) {
            of("track", track->id);
            return {"track.remove", args};
        }
        const auto* item = any(s.items);
        if (takes && item && pick(2) == 0) item = &*s.items.begin();  // which all branches have
        const auto* module = any(s.modules);
        const auto* fx = any(s.fx);
        const auto* take = any(s.takes);
        if (kind == 20 && item && item->value->length > 0.5) {
            of("item", item->id);
            args["at"] = item->value->position + item->value->length / 2;
            return {"item.split", args};
        }
        if (kind < 23 && kind > 20 && item) {
            of("item", item->id);
            return {"take.add", (args["name"] = "K" + n, args)};
        }
        if (kind == 23 && take) {
            of("take", take->id);
            args["gain"] = -number;
            return {"take.set", args};
        }
        if (kind == 24 && take) {
            of("take", take->id);
            return {"take.remove", args};
        }
        if (kind == 25 && item && pick(2) == 0) {
            of("item", item->id);
            return {"item.remove", args};
        }
        if (kind < 8 && kind > 5 && item) {
            // Both, as a drag does that went to one side only.
            of("item", item->id);
            args["position"] = item->value->position;
            if (kind == 6) args["position"] = 8 * number;
            const auto* to = kind == 7 || pick(2) == 0 ? track : nullptr;
            const Id on = to ? to->id : item->value->track;
            of("track", on);
            return {"item.set", args};
        }
        if (kind == 8 || kind > 19) {
            of("track", track->id);
            args["name"] = "I" + n;
            args["position"] = 8 * number;
            return {"item.add", args};
        }
        if (kind < 11 && kind > 8 && fx) {
            of("fx", fx->id);
            if (kind == 10 && pick(3) == 0) return {"fx.remove", args};
            const auto& chain = s.tracks.find(chainOf(s, fx->id)->owner)->chain;
            args["index"] = pick(chain.size());
            return {"fx.move", args};
        }
        if (kind < 13 && kind > 10) {
            of("track", track->id);
            return {"fx.add", (args["name"] = "F" + n, args)};
        }
        if (kind < 17 && kind > 12) {
            if (!module || kind == 13) {
                const auto* rack = any(s.racks);
                if (rack && pick(3) != 0) {
                    of("rack", rack->id);
                    return {"module.add", (args["name"] = "M" + n, args)};
                }
                of("track", track->id);
                return {"rack.add", (args["name"] = "R" + n, args)};
            }
            of("module", module->id);
            if (kind == 14 && pick(4) == 0) return {"module.remove", args};
            if (kind == 14) {
                const auto gain = module->value->params.find("gain");
                args["gain"] = gain ? gain->asDouble() : 0;
                return {"module.paste", (args["name"] = "M" + n, args)};
            }
            // All that its panel shows, of which one is new.
            args["x"] = kind == 15 ? 1000 + 10.0 * number : module->value->x;
            args["y"] = module->value->y;
            if (kind == 16) args["gain"] = number;
            return {"module.set", args};
        }
        of("track", track->id);
        // Sometimes back to what it was, as if nothing had been.
        args["volume_db"] = track->value->volumeDb;
        if (kind != 19) args["volume_db"] = joins && pick(4) == 0 ? 0 : -number;
        args["mute"] = track->value->mute;
        if (kind == 19) args["mute"] = joins ? !track->value->mute : true;
        return {"track.set", args};
    }

    void edit(const std::string& branch) {
        REQUIRE(vs.switchBranch(branch));
        const auto head = vs.head();
        const int number = static_cast<int>(edits.size()) + 1;
        const auto [name, args] = command(*head, number);
        run(branch, number, name, args);
    }
    void run(const std::string& branch, int number, const std::string& name,
             const json::Value& args) {
        const auto head = vs.head();
        const auto was = vs.headVersion(branch);
        Edit& edit = edits[number];
        json::Value said = args;
        for (auto& [arg, value] : said.asObject())
            if (const auto id = value.isString() ? Id::parse(value.asString()) : std::nullopt) {
                value = nameOf(*head, *id);
                // A copy is there where its original was.
                for (std::string used = value.asString();; used.erase(used.rfind('/'))) {
                    edit.used.insert(used);
                    if (used.find('/') == std::string::npos) break;
                }
            }
        edit.removes = name.ends_with(".remove");
        if (name == "item.split") {
            edit.split = said.find("item")->asString();
            edit.used.insert({edit.split + ".position", edit.split + ".length"});
        }
        log += branch + ": " + name + " " + json::writeCompact(said) + "\n";
        const std::vector<Invocation> calls{{name, args}};
        auto made = requireValue(Commands::replay(*head, calls, vs.nextVersion()));
        const auto version =
            requireValue(vs.commit(std::move(made.session), {name, "test", calls, {}},
                                   std::move(made.changes), std::move(made.created)));
        const Facts before = factsOf(*head), after = factsOf(*vs.head());
        if (!edit.split.empty()) edit.used.insert(before.at(edit.split + ".track"));
        for (const auto& [fact, is] : after)
            if (in(before, fact) != is) {
                edit.changed.insert(fact);
                edit.after.emplace(fact, is);
            }
        for (const auto& [fact, is] : before)
            if (!after.contains(fact)) edit.changed.insert(fact);
        if (name == "fx.move" && !edit.changed.empty()) edit.moved = said.find("fx")->asString();
        auto all = has.at(was);  // its parent may be an older one, joined with what was before it
        all.insert(number);
        has[version] = std::move(all);
    }

    // What `fact` was after the last of `some` that changed it.
    std::optional<std::string> asLeft(const std::set<int>& some, const std::string& fact) const {
        for (auto it = some.rbegin(); it != some.rend(); ++it) {
            const Edit& edit = edits.at(*it);
            if (!edit.changed.contains(fact)) continue;
            const auto found = edit.after.find(fact);
            return found == edit.after.end() ? std::nullopt : std::optional(found->second);
        }
        return std::nullopt;
    }
    static std::optional<std::string> in(const Facts& facts, const std::string& fact) {
        const auto found = facts.find(fact);
        return found == facts.end() ? std::nullopt : std::optional(found->second);
    }
    static std::vector<std::string> names(const std::string& chain) {
        std::vector<std::string> out;
        for (std::size_t from = 0, to; (to = chain.find(' ', from)) != std::string::npos;
             from = to + 1)
            out.push_back(chain.substr(from, to - from));
        return out;
    }

    // The edits of a branch, as they follow each other there.
    std::vector<int> line(const std::string& branch) const {
        std::vector<int> out;
        for (const Version* v = vs.version(vs.headVersion(branch)); v;
             v = v->parents.empty() ? nullptr : vs.version(v->parents.front())) {
            const auto& calls = v->txn.invocations;
            for (auto it = calls.rbegin(); it != calls.rend(); ++it)
                out.push_back(static_cast<int>(it->args.find("edit")->asInt()));
        }
        std::ranges::reverse(out);
        return out;
    }

    // What one side has that the other hasn't.
    struct Side {
        std::set<int> own;
        std::set<std::string> changed, used;
        std::set<std::string> moved;  // plug-ins
    };
    Side sideOf(const std::set<int>& all, const std::set<int>& other) const {
        Side out;
        std::ranges::set_difference(all, other, std::inserter(out.own, out.own.end()));
        for (const int number : out.own) {
            const Edit& edit = edits.at(number);
            out.changed.insert(edit.changed.begin(), edit.changed.end());
            out.used.insert(edit.used.begin(), edit.used.end());
            if (!edit.moved.empty()) out.moved.insert(edit.moved);
        }
        return out;
    }

    // The song after `some` edits of a branch in their order. The right half of an item is what
    // its left one is by then, with a copy of each take.
    Facts after(Facts song, const std::vector<int>& line, const std::set<int>& some) const {
        for (const int number : line) {
            if (!some.contains(number)) continue;
            const Edit& edit = edits.at(number);
            const std::string by = "/" + std::to_string(number);
            const auto isCopy = [&](const std::string& fact) {
                return !edit.split.empty() && fact.substr(0, fact.find('.')).ends_with(by);
            };
            if (const Facts was = song; !edit.split.empty() && was.contains(edit.split)) {
                const std::string right = edit.split + by;
                song[right] = "";
                song[right + ".track"] = was.at(edit.split + ".track");
                for (const char* placed : {".position", ".length"})
                    song[right + placed] = edit.after.at(right + placed);
                for (const auto& [fact, is] : was) {
                    if (is != edit.split || !fact.ends_with(".item")) continue;
                    const std::string take = fact.substr(0, fact.size() - 5);
                    song[take + by] = "";
                    song[take + by + ".item"] = right;
                    song[take + by + ".gain"] = was.at(take + ".gain");
                }
            }
            for (const auto& fact : edit.changed) {
                if (isCopy(fact)) continue;
                if (const auto is = in(edit.after, fact))
                    song[fact] = *is;
                else
                    song.erase(fact);
            }
        }
        return song;
    }

    // Whether the two sides may stand in each other's way: if not, they have to be merged.
    bool clash(const Side& came, const Side& own, const Facts& source, const Facts& target,
               const std::set<int>& common) const {
        const auto gone = [&](const std::string& fact) {
            return !source.contains(fact) && !target.contains(fact);
        };
        // Both changed it. One may have removed what it is about if the other only took something
        // out as well.
        for (const auto& fact : came.changed) {
            if (!own.changed.contains(fact) || gone(fact)) continue;
            if (source.contains(fact) && target.contains(fact)) return true;
            for (const int number : (source.contains(fact) ? came : own).own)
                if (edits.at(number).changed.contains(fact) && !edits.at(number).removes)
                    return true;
        }
        // One used what the other changed. If both have removed it, that is over, but for what
        // became of it.
        const auto uses = [&](const Side& side, const Side& other) {
            return std::ranges::any_of(side.own, [&](int number) {
                const Edit& edit = edits.at(number);
                return std::ranges::any_of(edit.used, [&](const std::string& used) {
                    return other.changed.contains(used) &&
                           (!gone(used) || !std::ranges::all_of(edit.changed, gone));
                });
            });
        };
        // Or a copy that the other did not get from the same edit.
        const auto lacks = [&](const Side& side, const Facts& there) {
            return std::ranges::any_of(side.used, [&](const std::string& used) {
                const auto by = used.rfind('/');
                return by != std::string::npos && common.contains(std::stoi(used.substr(by + 1))) &&
                       !there.contains(used);
            });
        };
        // Or one edit made something else of it on each: a copy of what was changed, or not yet.
        const bool apart = std::ranges::any_of(source, [&](const auto& fact) {
            return in(target, fact.first).value_or(fact.second) != fact.second &&
                   (fact.first.find('/') != std::string::npos || fact.first.ends_with(".active"));
        });
        // Or an item had a copy of a take on one side only when the other removed it.
        const auto takesAlong = [&](const Side& side, const Facts& there) {
            return std::ranges::any_of(there, [&](const auto& fact) {
                return fact.first.ends_with(".item") && side.changed.contains(fact.second) &&
                       !side.changed.contains(fact.first);
            });
        };
        return apart || uses(came, own) || uses(own, came) || lacks(came, target) ||
               lacks(own, source) || takesAlong(came, target) || takesAlong(own, source);
    }

    // Whether a song has what both sides made of it. `mine` came to `theirs`.
    void compare(const Facts& result, const Facts& mine, const Facts& theirs, const Side& came,
                 const Side& own, const std::set<int>& common, bool ahead, const Facts& copies) {
        std::set<std::string> all;
        for (const Facts* facts : {&result, &mine, &theirs})
            for (const auto& [fact, is] : *facts) all.insert(fact);
        for (const std::string& fact : all) {
            const auto here = in(mine, fact), there = in(theirs, fact), is = in(result, fact);
            if (fact.ends_with(".active")) {  // which one is, follows from the takes that are left
                CHECK((!is || is->empty() ||
                       in(result, *is + ".item") == fact.substr(0, fact.size() - 7)));
                continue;
            }
            const bool cameIn = came.changed.contains(fact), stood = own.changed.contains(fact);
            CAPTURE(fact);
            if (fact.find('/') != std::string::npos && !(cameIn && stood && here && there)) {
                CHECK(is == in(copies, fact));
                continue;
            }
            if (fact.ends_with(".chain") && here && there && is) {
                compareChains(names(*is), names(*here), names(*there), came, own, ahead);
                continue;
            }
            // Where a new module found room says nothing until it is put somewhere.
            if (fact.ends_with(".place") && is && (here || there)) {
                const auto placed = [&](const std::set<int>& some) {
                    return std::ranges::any_of(some, [&](int number) {
                        const Edit& edit = edits.at(number);
                        return edit.changed.contains(fact) &&
                               !edit.changed.contains(fact.substr(0, fact.size() - 6));
                    });
                };
                if (!placed(common) && !placed(came.own) && !placed(own.own)) continue;
                if (!placed(came.own) && !placed(own.own)) {
                    CHECK((is == here || is == there));
                    continue;
                }
            }
            if (cameIn && stood && (!here || !there)) {  // one took away what the other took from
                CHECK(!is);
                continue;
            }
            if (cameIn && stood) {  // one of the two has put it back
                const auto was = asLeft(common, fact);
                CHECK((here == there || here == was || there == was));
                CHECK(is == (here == was ? there : here));
                continue;
            }
            // A take that both had goes with its item, also where that was removed before the take
            // came there.
            const std::string object = fact.substr(0, fact.find('.'));
            const auto item = in(theirs, object + ".item");
            if (!cameIn && !stood && !here && item && came.changed.contains(*item) &&
                !in(mine, *item) && common.contains(std::stoi(object.substr(1)))) {
                CHECK(!is);
                continue;
            }
            CHECK(is == (cameIn ? here : there));
        }
    }
    // The plug-ins of a chain play as on the target, and what is new there between the same others
    // as on its branch.
    static void compareChains(const std::vector<std::string>& result,
                              const std::vector<std::string>& mine,
                              const std::vector<std::string>& theirs, const Side& came,
                              const Side& own, bool ahead) {
        using Chain = std::vector<std::string>;
        const auto place = [](const Chain& chain, const std::string& name) {
            return std::ranges::find(chain, name) - chain.begin();
        };
        const auto both = [&](const Chain& chain, const std::string& a, const std::string& b) {
            return std::max(place(chain, a), place(chain, b)) < std::ssize(chain);
        };
        const auto moved = [](const Side& side, const std::string& a, const std::string& b) {
            return side.moved.contains(a) || side.moved.contains(b);
        };
        // Merges in other orders may have left the two with another order of what both have.
        bool agree = !ahead || came.moved.empty();
        for (const std::string& a : mine)
            for (const std::string& b : mine)
                if (both(theirs, a, b) && !moved(came, a, b))
                    agree &=
                        (place(mine, a) < place(mine, b)) == (place(theirs, a) < place(theirs, b));
        for (const std::string& a : result)
            for (const std::string& b : result) {
                const bool there = both(theirs, a, b);
                if (moved(came, a, b) ? moved(own, a, b) || !agree : !agree && (!there || ahead))
                    continue;
                const Chain& as = there && !moved(came, a, b) ? theirs : mine;
                if (!both(as, a, b)) continue;
                CAPTURE(a);
                CAPTURE(b);
                CHECK((place(result, a) < place(result, b)) == (place(as, a) < place(as, b)));
            }
    }

    void merge(const std::string& from, const std::string& into) {
        log += from + " into " + into + "\n";
        const auto before = vs.headVersion(into);
        const std::set<int> mine = has.at(vs.headVersion(from)), theirs = has.at(before);
        const Side came = sideOf(mine, theirs), own = sideOf(theirs, mine);
        std::set<int> common, want = theirs;
        std::ranges::set_intersection(mine, theirs, std::inserter(common, common.end()));
        want.insert(mine.begin(), mine.end());
        const Facts source = factsOf(*vs.head(from)), target = factsOf(*vs.head(into));
        const bool ahead = !vs.ancestors(vs.headVersion(from)).contains(before);
        const bool meets = clash(came, own, source, target, common);
        const Facts here = after(target, line(from), came.own),
                    there = after(source, line(into), own.own);
        std::optional<VersionStore> other;  // to merge the other way
        if (ahead && pick(4) == 0) other = vs;
        const auto out = vs.merge(from, into, Commands::replay, Commands::shape);
        if (!out.conflicts.empty()) {
            INFO(out.conflicts[0].message);
            CHECK(meets);
            CHECK(vs.headVersion(into) == before);
            ++conflicts;
            return;
        }
        ++merges;
        tookOver += ahead && out.fastForward;
        const Facts result = factsOf(*vs.head(into));
        compare(result, source, target, came, own, common, out.fastForward,
                out.fastForward ? there : here);
        // The steps on the way to it.
        std::vector<const Version*> steps;
        for (const Version* v = vs.version(vs.headVersion(into)); !has.contains(v->id);
             v = vs.version(v->parents.front()))
            steps.push_back(v);
        for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
            for (const auto& call : (*it)->txn.invocations)
                for (const auto& [copy, of] : call.extra) beside += !isAbsent(copy);
            lacking += static_cast<int>(std::ranges::count_if((*it)->created, isAbsent));
            std::set<int> next = has.at((*it)->parents.front());
            for (const auto& call : (*it)->txn.invocations)
                CHECK(next.insert(static_cast<int>(call.args.find("edit")->asInt())).second);
            has[(*it)->id] = std::move(next);
            if (it != steps.rbegin()) within.insert((*it)->id);
        }
        CHECK(has.at(vs.headVersion(into)) == want);
        if (!other) return;
        const auto back = other->merge(into, from, Commands::replay, Commands::shape);
        if (!back.conflicts.empty()) {
            INFO("the other way: " << back.conflicts[0].message);
            CHECK(meets);
            return;
        }
        ++both;
        INFO("the other way");
        compare(factsOf(*other->head(from)), target, source, own, came, common, back.fastForward,
                back.fastForward ? here : there);
    }

    void fork(const std::string& name, const std::string& from) {
        branches.push_back(name);
        log += name + " from " + from + "\n";
        REQUIRE(vs.createBranch(name, from));
    }
    void undo(const std::string& branch) {
        log += branch + ": undo\n";
        REQUIRE(vs.switchBranch(branch));
        for (bool more = true; more && vs.canUndo();) {
            more = joins && within.contains(vs.headVersion(branch));
            REQUIRE(vs.undo());
        }
    }
    void reopen(bool history) {
        log += history ? "reopened with its history\n" : "reopened\n";
        auto opened = requireValue(parseProjectFile(serializeProjectFile(vs, history)));
        REQUIRE_FALSE(opened.branchesDropped);
        const std::set<int> head = has.at(vs.headVersion("main"));
        vs = std::move(opened.store);
        if (branches.size() == 1 && !history)  // main alone is a state without a past
            has = {{vs.headVersion("main"), head}};
    }

    void step() {
        const std::string branch = branches[pick(branches.size())];
        const auto what = pick(20);
        if (what == 0 && branches.size() < 4) {
            fork("b" + std::to_string(branches.size()), branch);
        } else if (what == 1) {
            undo(branch);
        } else if (what == 2) {
            reopen(!joins || pick(2) == 0);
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
    int conflicts = 0, merges = 0, tookOver = 0, both = 0;
    int beside = 0, lacking = 0;
    for (std::uint64_t seed = 1; seed <= 100; ++seed) {
        Project project;
        if (seed % 3 == 0) project.historyBudgetBytes = 1;  // joins steps all the time
        Histories h(seed, project, seed % 3 != 1);
        INFO("seed " << seed << "\n" << h.log);
        for (int k = 0; k < 60; ++k) h.step();
        conflicts += h.conflicts;
        merges += h.merges;
        tookOver += h.tookOver;
        both += h.both;
        beside += h.beside;
        lacking += h.lacking;
    }
    // It meets all of them.
    CHECK(conflicts > 100);
    CHECK(merges > 500);
    CHECK(tookOver > 0);
    CHECK(both > 50);
    CHECK(beside > 0);
    CHECK(lacking > 0);
}

TEST_CASE("a plug-in that one step has moved and put back stays between the same others") {
    // The budget has joined the two moves. With another in between they end somewhere else.
    Project project;
    project.historyBudgetBytes = 1;
    Histories h(1, project, true);
    INFO(h.log);
    int number = 0;
    const auto run = [&](const char* branch, const char* command, const char* args) {
        REQUIRE(h.vs.switchBranch(branch));
        json::Value all = requireValue(json::parse(args));
        all["edit"] = ++number;
        h.run(branch, number, command, all);
    };
    run("main", "track.add", R"({"name":"T"})");
    h.fork("b1", "main");
    run("main", "fx.add", R"({"name":"First","track":"tr_1"})");
    run("main", "fx.add", R"({"name":"Last","track":"tr_1"})");
    run("b1", "fx.add", R"({"name":"New","track":"tr_1"})");
    h.merge("main", "b1");
    run("main", "fx.move", R"({"fx":"fx_1","index":1})");
    run("main", "fx.move", R"({"fx":"fx_1","index":0})");
    h.merge("b1", "main");
    run("b1", "track.set", R"({"track":"tr_1","mute":true})");
    h.merge("main", "b1");
    CHECK(h.conflicts == 0);
    const auto heard = factsOf(*h.vs.head("main")).at("T.chain");
    CHECK(factsOf(*h.vs.head("b1")).at("T.chain") == heard);
}

TEST_CASE("a plug-in that one step put behind a new one stays between the others") {
    // The budget has joined the two: what they came to is that the new one is before it.
    Project project;
    project.historyBudgetBytes = 1;
    Histories h(1, project, true);
    INFO(h.log);
    int number = 0;
    const auto run = [&](const char* branch, const char* command, const char* args) {
        REQUIRE(h.vs.switchBranch(branch));
        json::Value all = requireValue(json::parse(args));
        all["edit"] = ++number;
        h.run(branch, number, command, all);
    };
    run("main", "track.add", R"({"name":"T"})");
    run("main", "fx.add", R"({"name":"First","track":"tr_1"})");
    h.fork("b1", "main");
    run("b1", "fx.add", R"({"name":"Second","track":"tr_1"})");
    run("b1", "fx.add", R"({"name":"Third","track":"tr_1"})");
    run("main", "fx.add", R"({"name":"New","track":"tr_1"})");
    run("main", "fx.move", R"({"fx":"fx_1","index":1})");
    h.merge("b1", "main");
    run("b1", "track.set", R"({"track":"tr_1","mute":true})");
    h.merge("main", "b1");
    CHECK(h.conflicts == 0);
    for (const char* branch : {"main", "b1"})
        CHECK(factsOf(*h.vs.head(branch)).at("T.chain") == "New First Second Third ");
}

TEST_CASE("a module that lies elsewhere on each branch since an earlier merge stays there") {
    Histories h(1, {}, false);
    INFO(h.log);
    int number = 0;
    const auto run = [&](const char* branch, const char* command, const char* args) {
        REQUIRE(h.vs.switchBranch(branch));
        json::Value all = requireValue(json::parse(args));
        all["edit"] = ++number;
        h.run(branch, number, command, all);
    };
    run("main", "track.add", R"({"name":"T"})");
    run("main", "rack.add", R"({"name":"R","track":"tr_1"})");
    h.fork("b1", "main");
    run("b1", "module.add", R"({"name":"A","rack":"rk_1"})");
    run("main", "module.add", R"({"name":"B","rack":"rk_1"})");
    h.merge("b1", "main");
    run("b1", "track.set", R"({"track":"tr_1","mute":true})");
    h.merge("main", "b1");
    // It names the place that it has there, and so moves nothing on main.
    run("b1", "module.set", R"({"module":"mo_1","x":0,"y":0,"gain":-3})");
    run("main", "track.add", R"({"name":"Later"})");
    h.merge("b1", "main");
    run("b1", "track.set", R"({"track":"tr_1","mute":false})");
    const auto place = [&](const char* branch) {
        return factsOf(*h.vs.head(branch)).at("A.place");
    };
    const auto before = place("b1");
    CHECK(place("main") != before);
    h.merge("main", "b1");
    CHECK(h.conflicts == 0);
    CHECK(factsOf(*h.vs.head("b1")).contains("Later"));
    CHECK(place("b1") == before);
}

TEST_CASE("a plug-in that was moved to where one branch has it already is moved on the next") {
    // First and Second came to b1 and b3 in either order. On b1 the move leaves all as it is.
    Histories h(1, {}, false);
    INFO(h.log);
    int number = 0;
    const auto run = [&](const char* branch, const char* command, const char* args) {
        REQUIRE(h.vs.switchBranch(branch));
        json::Value all = requireValue(json::parse(args));
        all["edit"] = ++number;
        h.run(branch, number, command, all);
    };
    const auto chain = [&](const char* branch) {
        return factsOf(*h.vs.head(branch)).at("T.chain");
    };
    run("main", "track.add", R"({"name":"T"})");
    h.fork("b1", "main");
    run("main", "fx.add", R"({"name":"First","track":"tr_1"})");
    h.fork("b2", "main");
    run("b1", "fx.add", R"({"name":"Second","track":"tr_1"})");
    h.merge("b1", "main");
    h.merge("b2", "b1");
    CHECK(chain("main") == "First Second ");
    CHECK(chain("b1") == "Second First ");
    h.fork("b3", "main");
    run("b3", "track.set", R"({"track":"tr_1","mute":true})");
    SUBCASE("as one step") { run("main", "fx.move", R"({"fx":"fx_1","index":1})"); }
    SUBCASE("in a chain that has more by then") {
        run("main", "fx.move", R"({"fx":"fx_1","index":1})");
        run("b3", "fx.add", R"({"name":"Third","track":"tr_1"})");
        run("b3", "fx.move", R"({"fx":"fx_3","index":0})");
    }
    run("b1", "track.set", R"({"track":"tr_1","volume_db":-3})");
    h.merge("main", "b1");
    CHECK(chain("b1") == "Second First ");
    h.reopen(true);
    const bool more = chain("b3") != "First Second ";
    h.merge("b1", "b3");
    CHECK(h.conflicts == 0);
    CHECK(chain("b3") == (more ? "Third Second First " : "Second First "));
}

TEST_CASE("an object that has other names on each of three branches is one object") {
    // T is the third track on b1, the second on b2 and the third again on b3.
    Histories h(1, {}, false);
    INFO(h.log);
    int number = 0;
    const auto run = [&](const char* branch, const char* command, const char* args) {
        REQUIRE(h.vs.switchBranch(branch));
        json::Value all = requireValue(json::parse(args));
        all["edit"] = ++number;
        h.run(branch, number, command, all);
    };
    run("main", "track.add", R"({"name":"First"})");
    for (const char* branch : {"b1", "b2", "b3"}) h.fork(branch, "main");
    run("b2", "track.set", R"({"track":"tr_1","mute":true})");
    for (const char* branch : {"b1", "b3"}) {
        run(branch, "track.add", R"({"name":"Undone"})");
        h.undo(branch);
    }
    run("b1", "track.add", R"({"name":"T"})");
    run("b3", "track.set", R"({"track":"tr_1","volume_db":-3})");
    h.merge("b1", "b2");
    h.merge("b2", "b3");
    run("b1", "track.remove", R"({"track":"tr_3"})");
    h.merge("b1", "b3");
    CHECK(h.conflicts == 0);
    CHECK_FALSE(factsOf(*h.vs.head("b3")).contains("T"));
}
