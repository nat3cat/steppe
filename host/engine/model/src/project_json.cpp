// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The project file's document: every section of a session as JSON, and back.
#include <algorithm>
#include <map>
#include <set>

#include "project_codec.h"
#include "supple/base/files.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/project_file.h"
#include "supple/model/take_owner.h"
#include "supple/schema/document.h"

namespace supple::model {

using schema::Schema;

namespace {

// An envelope's file representation includes the IDs of its automation items.
auto envelopeItems(const Session& s) {
    std::map<std::string, json::Value> items;
    for (const auto& item : s.autoItems) items[item.value->envelope.str()].push_back(item.id.str());
    return items;
}

// The project and its ID-keyed objects each have a schema rooted at "".
// Keep paths relative to the file, including nested errors and warnings.
template <class T>
std::shared_ptr<const T> readObject(const json::Value& value, const std::string& path,
                                    std::vector<Error>& errors,
                                    std::vector<schema::Warning>* warnings) {
    std::vector<schema::Warning> local;
    auto decoded = schemaOf<T>().decode(value, {.unknownMembers = schema::UnknownMembers::Ignore},
                                        warnings ? &local : nullptr);
    for (auto& w : local) {
        w.path = path + w.path;
        warnings->push_back(std::move(w));
    }
    if (decoded) return std::make_shared<const T>(std::move(*decoded));
    auto& error = errors.emplace_back(std::move(decoded).error());
    error.path = path + error.path;
    for (auto& d : error.details) d.path = path + d.path;
    return {};
}

template <class T>
void mapFromJson(IdMap<T>& map, const json::Value& value, const std::string& path,
                 std::vector<Error>& errors, std::vector<schema::Warning>* warnings) {
    constexpr auto kind = Traits<T>::kind;
    if (!value.isObject()) {
        errors.emplace_back("schema.type", "expected an object keyed by id", path);
        return;
    }
    typename IdMap<T>::Builder out(map);
    for (const auto& m : value.asObject()) {
        const std::string at = json::pointerJoin(path, m.key);
        auto id = Id::parse(m.key);
        if (!id || id->kind != kind) {
            errors.emplace_back("project.id",
                                "\"" + m.key + "\" is not a " + std::string(prefix(kind)) + "_ id",
                                at, "keys here look like " + std::string(prefix(kind)) + "_1");
            continue;
        }
        if (auto obj = readObject<T>(m.value, at, errors, warnings))
            out.put(*id, 0, std::move(obj));
    }
    map = out.build();
}

// The context points as loaded, made fit to open (ADR-0095, amendment G-c): of two
// points of a type at one beat the lowest id stays, and a counter the points have
// outgrown (a file an older build wrote back without it) is raised past them.
// Neither fails the open. An unknown scale or chord symbol is data and stays.
void repairContext(Session& s, IdMap<ContextPoint>::Builder& points,
                   std::vector<schema::Warning>* warnings) {
    auto warn = [&](std::string code, std::string message, std::string path) {
        if (warnings) warnings->push_back({std::move(code), std::move(message), std::move(path)});
    };
    std::map<std::pair<ContextType, double>, Id> kept;  // entries come in id order
    std::vector<std::pair<Id, Id>> dropped;             // {dropped, kept}
    for (const auto& e : points.entries()) {
        const auto [it, added] = kept.emplace(std::pair{e.value->type, e.value->beat}, e.id);
        if (!added) dropped.push_back({e.id, it->second});
    }
    for (const auto& [id, keep] : dropped) {
        const ContextPoint* p = points.find(id);
        warn("project.context_duplicate",
             "dropped " + id.str() + ": " + keep.str() + " is already the " +
                 (p->type == ContextType::Key ? "key" : "chord") + " at beat " +
                 std::to_string(p->beat),
             json::pointerJoin("/context/points", id.str()));
        points.erase(id);
    }
    s.context = points.build();
    std::uint32_t highest = 0;
    for (const auto& e : s.context) highest = std::max(highest, e.id.n);
    if (!s.context.empty() && s.next[Kind::Context] <= highest) {
        s.next[Kind::Context] = highest + 1;
        warn("project.counter_derived",
             "raised the cx counter to " + std::to_string(highest + 1) + ", past the highest cx id",
             "/project/next_ids/cx");
    }
}

}  // namespace

json::Value detail::projectDocument(const Session& s, const Session* shared) {
    json::Value doc = json::Value::object();
    if (!shared) doc["schema"] = std::string(kProjectSchema);
    if (!shared || s.project != shared->project || s.next != shared->next) {
        json::Value project = schemaOf<Project>().encode(*s.project);
        json::Value next = json::Value::object();
        for (std::size_t k = 0; k < kKindCount; ++k) {
            const auto kind = static_cast<Kind>(k);
            // The rack kinds (2.7), modulation routes (2.16), context points (2.17,
            // ADR-0095) and scenes and clips (2.18, ADR-0097) are written once used:
            // older projects stay byte-identical but for the schema.
            const bool once = kind == Kind::Rack || kind == Kind::Module || kind == Kind::Cable ||
                              kind == Kind::Modulation || kind == Kind::Context ||
                              kind == Kind::Scene || kind == Kind::Clip;
            if (once && s.next.next[k] <= 1) continue;
            next[std::string(prefix(kind))] = s.next.next[k];
        }
        project["next_ids"] = std::move(next);
        doc["project"] = std::move(project);
    }

    // Keep empty containers when only the other side has added entries:
    // the delta must address those IDs, not replace their whole section.
    auto write = [&]<class T>(const IdMap<T>& entries, std::string_view section,
                              std::string_view child = {}) {
        const auto* other = shared ? &Traits<T>::map(*shared) : nullptr;
        if constexpr (std::is_same_v<T, Envelope>)
            if (shared && !s.autoItems.sameStorage(shared->autoItems)) other = nullptr;
        if (other && other->sameStorage(entries)) return;
        auto& table = child.empty() ? doc[section] : doc[section][child];
        table = json::Value::object();
        for (const auto& e : entries) {
            if (other && other->find(e.id) == e.value.get()) continue;
            table[e.id.str()] = schemaOf<T>().encode(*e.value);
        }
    };
    write(s.tempo, "tempo", "points");
    write(s.meters, "tempo", "meters");
    write(s.markers, "rulers", "markers");
    write(s.regions, "rulers", "regions");
    if (!s.context.empty()) write(s.context, "context", "points");
    write(s.tracks, "tracks");
    write(s.items, "items");
    write(s.takes, "takes");
    write(s.fx, "fx");
    write(s.media, "sources", "media");
    write(s.midi, "sources", "midi");
    write(s.routes, "routes");
    write(s.envelopes, "envelopes");
    if (auto* envelopes = doc.asObject().find("envelopes"); envelopes && envelopes->size()) {
        auto items = envelopeItems(s);
        for (auto& e : envelopes->asObject()) {
            const auto it = items.find(e.key);
            e.value["items"] = it == items.end() ? json::Value::array() : std::move(it->second);
        }
    }
    // Optional collections stay absent until first used.
    if (!s.autoItems.empty()) write(s.autoItems, "automation_items");
    if (!s.groups.empty()) write(s.groups, "groups");
    if (!s.racks.empty()) write(s.racks, "racks");
    if (!s.modules.empty()) write(s.modules, "modules");
    if (!s.cables.empty()) write(s.cables, "cables");
    if (!s.modulations.empty()) write(s.modulations, "modulations");
    if (!s.scenes.empty()) write(s.scenes, "scenes");
    if (!s.clips.empty()) write(s.clips, "clips");
    if (!shared || !(s.blobs == shared->blobs)) {
        json::Value blobs = json::Value::object();
        for (const auto& [hash, blob] : s.blobs) {
            if (shared && shared->blobs.contains(hash) && shared->blobs.at(hash) == blob) continue;
            auto b = json::Value::object({{"size", blob->data.size()},
                                          {"encoding", "base64"},
                                          {"data", base64Encode(blob->data)}});
            blobs[hash] = std::move(b);
        }
        doc["blobs"] = std::move(blobs);
    }
    if (s.extraSections && (!shared || s.extraSections != shared->extraSections))
        for (const auto& section : s.extraSections->asObject()) doc[section.key] = section.value;
    return doc;
}

json::Value projectToJson(const Session& s) { return detail::projectDocument(s); }

std::string serializeProject(const Session& s) {
    return json::writeCanonical(projectToJson(s)) + "\n";
}

namespace {
// Sets source_sends false on each Notes module whose source track (its
// `source`, else its rack's home track) receives a MIDI route from a track or
// module. Malformed entries are left to schema validation.
void migrateNotesSends(json::Value& doc) {
    auto* modules = doc.asObject().find("modules");
    const auto* routes = doc.find("routes");
    const auto* racks = doc.find("racks");
    if (!modules || !modules->isObject() || !routes || !routes->isObject()) return;
    auto text = [](const json::Value* v) { return v && v->isString() ? v->asString() : ""; };
    std::set<std::string> fed;
    for (const auto& r : routes->asObject()) {
        const auto* midi = r.value.find("midi");
        const auto* from = r.value.find("from");
        const auto* to = r.value.find("to");
        if (!midi || midi->isNull() || !from || !to) continue;
        if (from->find("module") || from->find("track"))
            if (const std::string track = text(to->find("track")); !track.empty())
                fed.insert(track);
    }
    for (auto& m : modules->asObject()) {
        if (!m.value.isObject() || text(m.value.find("type")) != kNotesModule) continue;
        std::string track = text(m.value.find("source"));
        if (track.empty() && racks && racks->isObject())
            if (const auto* rack = racks->find(text(m.value.find("rack"))))
                track = text(rack->find("track"));
        if (fed.contains(track)) m.value["source_sends"] = false;
    }
}

// Before 2.10 only a chain's first plug-in with a note input heard the
// track's MIDI, and plug-ins' note output went nowhere. A chain of one
// plug-in sounds the same on the bus; a longer one keeps the old behaviour.
void migrateChainMidi(json::Value& doc) {
    auto* tracks = doc.asObject().find("tracks");
    if (!tracks || !tracks->isObject()) return;
    for (auto& t : tracks->asObject())
        if (const auto* chain = t.value.find("chain");
            t.value.isObject() && chain && chain->isArray() && chain->size() >= 2)
            t.value["chain_midi"] = "instrument";
}
}  // namespace

bool isKnownProjectSection(std::string_view section) {
    return section == "schema" || section == "project" || section == "branches" ||
           objectDepth(section) != 0;
}

Result<Session> projectFromJson(const json::Value& input, std::vector<schema::Warning>* warnings) {
    return detail::ProjectReader(input).decode(warnings);
}

Result<Session> detail::ProjectReader::decode(std::vector<schema::Warning>* warnings,
                                              Session* raw) {
    if (!doc.isObject()) return Error("project.type", "a project is a JSON object");
    std::map<std::string, json::Value> derivedItems;
    if (auto* envs = doc.asObject().find("envelopes"); envs && envs->isObject())
        for (auto& entry : envs->asObject())
            if (entry.value.isObject())
                if (auto* items = entry.value.find("items")) {
                    const auto path = json::pointerJoin("/envelopes", entry.key) + "/items";
                    if (!items->isArray()) return Error("schema.type", "expected an array", path);
                    for (std::size_t i = 0; i < items->size(); ++i)
                        if (!items->at(i).isString())
                            return Error("schema.type", "expected an item id string",
                                         path + "/" + std::to_string(i));
                    if (warnings) derivedItems.emplace(entry.key, *items);
                    entry.value.asObject().erase("items");
                }
    const json::Value* schemaId = doc.find("schema");
    if (!schemaId || !schemaId->isString())
        return Error("project.schema", "missing \"schema\"", "/schema",
                     "\"schema\": \"" + std::string(kProjectSchema) + "\"");
    auto version = schema::parseDocumentId(schemaId->asString());
    if (!version || version->ns != "supple" || version->type != "project" || version->major != 2)
        return Error("project.version", "unsupported project format " + schemaId->asString(),
                     "/schema",
                     "this build reads supple.project/2.0 to " + std::string(kProjectSchema));
    if (version->minor > 29 && warnings)  // 2.14: branches; 2.15: autosaved_through;
                                          // 2.16: modulation; 2.17: context;
                                          // 2.18: scenes, clips; 2.19: clip take FX
                                          // envelopes in clip time; 2.20: clip context;
                                          // 2.21: take context and follow;
                                          // 2.22: clip fades; 2.23: take FX
                                          // modulation targets (ADR-0096 M5);
                                          // 2.24: console_encode/_decode;
                                          // 2.25: take and automation item
                                          // music recipes, MIDI music_base
                                          // 2.26: optional MIDI knob turns
                                          // 2.27: origin of a recorded input
                                          // 2.28: a music recipe's profile, now ignored
                                          // 2.29: a take's rack capture link
        warnings->push_back(
            {"project.newer_minor", "loading a newer project minor version", "/schema"});
    // Before 2.10 a Notes module heard only its source track's own MIDI, never
    // the MIDI routed into that track (Note Out routes, the only kind then).
    // Where such a route exists, the module keeps that sound (ADR-0067).
    if (version->minor < 10) migrateNotesSends(doc);
    // Before 2.10 a chain did not carry MIDI past its instrument (ADR-0068).
    if (version->minor < 10) migrateChainMidi(doc);
    // Before 2.4 a master's hardware output could be written as a route to
    // hw_channels, which nothing played (ADR-0056): it becomes the master's
    // hw_output (its first such route), and the route goes.
    if (version->minor < 4)
        if (auto* routes = doc.asObject().find("routes"); routes && routes->isObject()) {
            auto* tracks = doc.asObject().find("tracks");
            std::vector<std::string> moved;
            for (const auto& entry : routes->asObject()) {
                const json::Value* from = entry.value.find("from");
                const json::Value* to = entry.value.find("to");
                const json::Value* channels = to ? to->find("hw_channels") : nullptr;
                const json::Value* source = from ? from->find("track") : nullptr;
                if (!channels || !channels->isArray() || !source || !source->isString() ||
                    !tracks || !tracks->isObject())
                    continue;
                json::Value* track = tracks->asObject().find(source->asString());
                const json::Value* type = track ? track->find("type") : nullptr;
                if (!track || !track->isObject() || !type || !type->isString() ||
                    type->asString() != "master")
                    continue;
                if (!track->find("hw_output")) {
                    json::Value out = json::Value::array();
                    for (std::size_t i = 0; i < channels->size() && i < 2; ++i)
                        out.push_back(channels->at(i));
                    (*track)["hw_output"] = std::move(out);
                }
                moved.push_back(entry.key);
            }
            for (const auto& id : moved) {
                routes->asObject().erase(id);
                if (warnings)
                    warnings->push_back({"project.hw_output_route",
                                         "moved a master's hardware-output route into its "
                                         "hw_output",
                                         json::pointerJoin("/routes", id)});
            }
        }
    std::uint32_t legacyGroupNext = 1;
    // Previously opaque groups never become active merely by opening an old file.
    if (version->minor < 2 && doc.find("groups")) {
        auto legacy = doc["groups"];
        if (legacy.isObject())
            for (const auto& entry : legacy.asObject())
                if (auto id = Id::parse(entry.key); id && id->kind == Kind::Group) {
                    if (id->n == UINT32_MAX)
                        return Error("project.id", "legacy group id exhausted",
                                     "/groups/" + entry.key, "use a smaller group token");
                    legacyGroupNext = std::max(legacyGroupNext, id->n + 1);
                }
        if (auto* ext = doc.find("extensions"); ext && !ext->isObject())
            return Error("schema.type", "expected an extensions object", "/extensions",
                         "keep extensions as an object");
        std::string key = "legacy_track_groups";
        for (int suffix = 1; doc["extensions"].find(key); ++suffix)
            key = "legacy_track_groups_" + std::to_string(suffix);
        doc["extensions"][key] = std::move(legacy);
        doc.asObject().erase("groups");
        if (warnings)
            warnings->push_back({"project.groups_legacy",
                                 "preserved inactive legacy groups in extensions." + key,
                                 "/groups"});
    }
    std::vector<Error> errors;
    Session s;
    auto extra = json::Value::object();
    s.version = 0;
    auto warn = [&](std::string code, std::string message, std::string path) {
        if (warnings) warnings->push_back({std::move(code), std::move(message), std::move(path)});
    };
    for (const auto& section : doc.asObject()) {
        const auto path = json::pointerJoin("", section.key);
        if (section.key == "ui") {
            warn("project.ui_sidecar", "ignored UI state; it lives in <name>.ui.json", path);
        } else if (!isKnownProjectSection(section.key)) {
            if (section.key == "extensions" && !section.value.isObject())
                errors.emplace_back("schema.type", "expected an extensions object", path);
            else
                extra[section.key] = section.value;
        }
    }
    if (extra.size()) s.extraSections = std::make_shared<const json::Value>(std::move(extra));
    auto unknown = [&](const json::Value& value, const std::set<std::string_view>& names,
                       const std::string& path) {
        if (value.isObject())
            for (const auto& field : value.asObject())
                if (!names.count(field.key))
                    warn("schema.unknown_member", "ignored unknown member",
                         json::pointerJoin(path, field.key));
    };
    for (const auto& [name, fields] :
         std::vector<std::pair<std::string_view, std::set<std::string_view>>>{
             {"tempo", {"points", "meters"}},
             {"rulers", {"markers", "regions"}},
             {"context", {"points"}},
             {"sources", {"media", "midi"}}})
        if (const auto* value = doc.find(name)) {
            if (!value->isObject())
                errors.emplace_back("schema.type", "expected an object", "/" + std::string(name));
            else
                unknown(*value, fields, "/" + std::string(name));
        }
    if (inherited.contains("project")) {
        s.project = base->project;
        s.next = base->next;
    } else if (const json::Value* p = doc.find("project")) {
        json::Value copy = *p;
        const json::Value* next = p->find("next_ids");
        if (copy.isObject()) copy.asObject().erase("next_ids");
        s.project = readObject<Project>(copy, "/project", errors, warnings);
        if (next) {
            if (!next->isObject())
                errors.emplace_back("schema.type", "expected next_ids object", "/project/next_ids");
            else
                for (const auto& m : next->asObject()) {
                    const auto k = kindFromPrefix(m.key);
                    if (!k) {
                        warn("schema.unknown_member", "ignored unknown member",
                             json::pointerJoin("/project/next_ids", m.key));
                        continue;
                    }
                    auto counter = schema::integerOf<std::uint32_t>().decode(m.value);
                    if (!counter) {
                        auto error = std::move(counter).error();
                        error.path = json::pointerJoin("/project/next_ids", m.key) + error.path;
                        errors.push_back(std::move(error));
                    } else
                        s.next[*k] = *counter;
                }
        }
    }
    // The rack kinds' counters are written once used (2.7), as are modulation
    // routes' (2.16), context points' (2.17) and scenes' and clips' (2.18);
    // before, they start where a new session's do.
    for (Kind k : {Kind::Rack, Kind::Module, Kind::Cable, Kind::Modulation, Kind::Context,
                   Kind::Scene, Kind::Clip})
        if (s.next[k] == 0) s.next[k] = 1;
    auto read = [&]<class T>(IdMap<T>& map, std::string_view section, std::string_view child = {}) {
        if (inherited.contains(section)) {
            map = Traits<T>::map(*base);
            return;
        }
        const auto* data = doc.find(section);
        if (data && !child.empty()) data = data->find(child);
        if (!data) return;
        auto path = json::pointerJoin("", section);
        if (!child.empty()) path = json::pointerJoin(path, child);
        mapFromJson(map, *data, path, errors, warnings);
    };
    read(s.tempo, "tempo", "points");
    read(s.meters, "tempo", "meters");
    read(s.markers, "rulers", "markers");
    read(s.regions, "rulers", "regions");
    read(s.tracks, "tracks");
    read(s.groups, "groups");
    read(s.items, "items");
    read(s.takes, "takes");
    read(s.media, "sources", "media");
    read(s.midi, "sources", "midi");
    read(s.routes, "routes");
    read(s.envelopes, "envelopes");
    read(s.autoItems, "automation_items");
    read(s.racks, "racks");
    read(s.modules, "modules");
    read(s.cables, "cables");
    read(s.modulations, "modulations");
    read(s.context, "context", "points");
    read(s.scenes, "scenes");
    read(s.clips, "clips");
    read(s.fx, "fx");
    if (inherited.contains("blobs")) {
        s.blobs = base->blobs;
    } else if (const json::Value* blobs = doc.find("blobs"); blobs && blobs->isObject()) {
        for (const auto& m : blobs->asObject()) {
            const auto path = json::pointerJoin("/blobs", m.key);
            if (!m.value.isObject()) {
                errors.emplace_back("schema.type", "expected a blob object", path);
                continue;
            }
            unknown(m.value, {"size", "encoding", "data"}, path);
            if (const auto* encoding = m.value.find("encoding");
                !encoding || !encoding->isString() || *encoding != "base64") {
                errors.emplace_back("project.blob", "encoding must be base64", path + "/encoding");
                continue;
            }
            const json::Value* data = m.value.find("data");
            auto bytes =
                data && data->isString()
                    ? base64Decode(data->asString())
                    : Result<std::vector<std::uint8_t>>(Error("base64.invalid", "missing data"));
            if (!bytes) {
                errors.emplace_back("project.blob", "blob " + m.key + " is not valid base64",
                                    json::pointerJoin("/blobs", m.key) + "/data");
                continue;
            }
            auto blob = std::make_shared<Blob>();
            blob->data = std::move(*bytes);
            const auto* size = m.value.find("size");
            auto count = size ? schema::integerOf<std::uint64_t>().decode(*size)
                              : Result<std::uint64_t>(Error("schema.required", "missing size"));
            if (!count || *count != blob->data.size()) {
                errors.emplace_back("project.blob", "size must match decoded blob bytes",
                                    path + "/size");
                continue;
            }
            s.blobs.put(m.key, std::move(blob));
        }
    } else if (doc.find("blobs")) {
        errors.emplace_back("schema.type", "expected a blobs object", "/blobs");
    }
    if (!errors.empty()) {
        if (errors.size() == 1) return errors.front();
        Error e("schema.invalid", std::to_string(errors.size()) + " problems in the project");
        e.details = std::move(errors);
        return e;
    }
    if (raw) *raw = s;
    // A file that went through an older build (amendment G-c): it kept the
    // routes as an unknown section but not their counter, and may have
    // deleted what they point at. Never fail the open for that.
    {
        const auto saved = s.next[Kind::Modulation];
        for (const auto& e : s.modulations)
            s.next[Kind::Modulation] = std::max(s.next[Kind::Modulation], e.id.n + 1);
        if (s.next[Kind::Modulation] != saved)
            warn("project.counter_derived",
                 "next_ids.mr was " + std::to_string(saved) + "; raised to " +
                     std::to_string(s.next[Kind::Modulation]) + ", past the highest mr id",
                 "/project/next_ids/mr");
    }
    for (const auto& [id, why] : dropUnplayableModulations(s))
        warn("project.modulation_dropped", "dropped modulation " + id.str() + ": " + why,
             "/modulations/" + id.str());
    IdMap<ContextPoint>::Builder context(s.context);
    repairContext(s, context, warnings);
    // Scenes and clips likewise (ADR-0097, G-c): counters past the highest
    // id, and clips whose track, scene or takes went are dropped.
    auto derive = [&](const auto& map, Kind kind) {
        const auto saved = s.next[kind];
        for (const auto& e : map) s.next[kind] = std::max(s.next[kind], e.id.n + 1);
        if (s.next[kind] != saved)
            warn("project.counter_derived",
                 "next_ids." + std::string(prefix(kind)) + " was " + std::to_string(saved) +
                     "; raised to " + std::to_string(s.next[kind]) + ", past the highest " +
                     std::string(prefix(kind)) + " id",
                 "/project/next_ids/" + std::string(prefix(kind)));
    };
    derive(s.scenes, Kind::Scene);
    derive(s.clips, Kind::Clip);
    for (const auto& [id, why] : dropStrayClips(s))
        warn("project.clip_dropped", "dropped clip " + id.str() + ": " + why, "/clips/" + id.str());
    // Clip context (2.20, ADR-0098): points against the rules are dropped and a
    // follow without a readable key reads as none, each with a warning. The open
    // never fails for either.
    {
        IdMap<Clip>::Builder fitted(s.clips);
        bool changed = false;
        for (const auto& e : s.clips) {
            Clip c = *e.value;
            const auto notes = fitClipContext(c);
            if (c == *e.value) continue;
            changed = true;
            for (const auto& n : notes)
                warn(n.code, "clip " + e.id.str() + ": " + n.message,
                     "/clips/" + e.id.str() +
                         (n.code == "clip.follow_reset" ? "/follow" : "/context"));
            fitted.put(e.id, 0, std::make_shared<const Clip>(std::move(c)));
        }
        if (changed) s.clips = fitted.build();
    }
    // Take context (2.21, ADR-0098 amended): the same, for the takes. A take a clip holds,
    // or that is not MIDI, holds none of the four; any other is made fit. The open never
    // fails for any of it.
    {
        std::set<Id> clipTakes;
        for (const auto& e : s.clips)
            for (Id t : e.value->takes) clipTakes.insert(t);
        IdMap<Take>::Builder fitted(s.takes);
        bool changed = false;
        for (const auto& e : s.takes) {
            Take t = *e.value;
            const auto notes =
                fitTakeContext(t, clipTakes.contains(e.id) ? TakeHome::Clip : TakeHome::Item);
            // Anything the fit changed is kept, a silent rounding of the period included (the
            // open never fails: a period off the 1/960 grid is rounded onto it).
            if (notes.empty() && t.context == e.value->context &&
                t.contextPeriod == e.value->contextPeriod &&
                t.contextPhase == e.value->contextPhase && t.follow == e.value->follow)
                continue;
            changed = true;
            for (const auto& n : notes)
                warn(n.code, "take " + e.id.str() + ": " + n.message,
                     "/takes/" + e.id.str() +
                         (n.code == "take.follow_reset" ? "/follow" : "/context"));
            fitted.put(e.id, 0, std::make_shared<const Take>(std::move(t)));
        }
        if (changed) s.takes = fitted.build();
    }
    if (warnings && !derivedItems.empty()) {
        const auto items = envelopeItems(s);
        for (const auto& [envelope, given] : derivedItems) {
            const auto it = items.find(envelope);
            if (it == items.end() ? given.size() != 0 : given != it->second)
                warnings->push_back({"project.derived_items",
                                     "ignored stale envelope items; derived from automation_items",
                                     json::pointerJoin("/envelopes", envelope) + "/items"});
        }
    }
    for (const auto& e : s.items)
        if (e.value->group && e.value->group->kind == Kind::Group) {
            if (e.value->group->n == UINT32_MAX)
                return Error("project.id", "legacy group id exhausted",
                             "/items/" + e.id.str() + "/group", "use a smaller group token");
            s.next[Kind::Group] = std::max(s.next[Kind::Group], e.value->group->n + 1);
        }
    s.next[Kind::Group] = std::max(s.next[Kind::Group], legacyGroupNext);
    for (const auto& entry : s.takes) {
        if (auto map = validateWarpMap(*entry.value); !map)
            warn("warp.inactive", "preserved malformed stretch map; warping is inactive",
                 "/takes/" + entry.id.str() + "/stretch_markers");
        for (const auto& marker : entry.value->stretchMarkers)
            if (marker.slope != 0) {
                warn("warp.slope", "preserved slope; only linear interpolation is supported",
                     "/takes/" + entry.id.str() + "/stretch_markers");
                break;
            }
    }
    auto inputText = [&](Id id) {
        const auto* r = s.routes.find(id);
        std::string text = "input";
        if (r && r->from.midiDevice)
            text = "MIDI input " + (r->from.midiDevice->empty() ? "*" : *r->from.midiDevice);
        else if (r && r->from.module)
            text = "rack input " + r->from.module->str();
        else if (r && r->from.hwChannels) {
            text = "audio input";
            for (int channel : *r->from.hwChannels) text += " " + std::to_string(channel);
        }
        return text + " (" + id.str() + ")";
    };
    auto removeInput = [&](EditTxn& tx, Id id) {
        for (const auto& env : s.envelopes)
            if (env.value->target.object == id) {
                for (const auto& item : s.autoItems)
                    if (item.value->envelope == env.id) tx.remove<AutomationItem>(item.id);
                tx.remove<Envelope>(env.id);
            }
        tx.remove<Route>(id);
    };
    auto inputWarning = [&](Id track, const std::string& kept, const std::string& dropped) {
        const auto* t = s.tracks.find(track);
        warn("project.input_conflict",
             "track " + (t ? t->name : "") + " (" + track.str() + "): kept " + kept + "; dropped " +
                 dropped +
                 ". Use another channel for the dropped input; send MIDI to the rack's Notes.",
             "/tracks/" + track.str() + "/record");
    };
    // Schema 2.12 restores one input per track (ADR-0074). A MIDI-only
    // record.input alias is one input; distinct references must be resolved.
    if (version->minor < 12) {
        EditTxn migrated(s, 0);
        bool changed = false;
        for (const auto& entry : s.tracks) {
            const auto& track = *entry.value;
            if (!track.record.input || !track.record.midiInput ||
                track.record.input == track.record.midiInput)
                continue;
            const auto* audio = s.routes.find(*track.record.input);
            const auto* midi = s.routes.find(*track.record.midiInput);
            if (!audio || !midi) continue;  // retain reference errors for validation
            const bool keepMidi = !audio->from.module && !track.chain.empty();
            const Id keep = keepMidi ? *track.record.midiInput : *track.record.input;
            const Id drop = keepMidi ? *track.record.input : *track.record.midiInput;
            migrated.modify<Track>(entry.id, [&](Track& t) {
                t.record.input = keep;
                t.record.midiInput = keepMidi ? std::optional<Id>(keep) : std::nullopt;
            });
            const auto dropped = inputText(drop);
            removeInput(migrated, drop);
            inputWarning(entry.id,
                         keepMidi             ? "MIDI input"
                         : audio->from.module ? "rack input"
                                              : "audio input",
                         dropped);
            changed = true;
        }
        if (changed) {
            auto normalized = migrated.commit();
            if (!normalized) return std::move(normalized).error();
            s = std::move(*normalized);
        }
    }
    // Schema 2.19 (ADR-0097, amended 2026-11-20, C2): an envelope on a clip
    // take's FX is in clip time, from the clip's start: beats on a MIDI clip,
    // seconds on an audio clip. Before, its points were timeline positions;
    // they convert with the clip's anchor at 0.
    if (version->minor < 19) {
        EditTxn migrated(s, 0);
        bool changed = false;
        for (const auto& take : s.takes) {
            const auto owner = takeOwner(s, take.id);
            const Clip* clip = owner && owner->kind == Kind::Clip ? s.clips.find(*owner) : nullptr;
            if (!clip || take.value->chain.empty()) continue;
            for (const auto& e : s.envelopes) {
                const auto& chain = take.value->chain;
                if (std::find(chain.begin(), chain.end(), e.value->target.object) == chain.end())
                    continue;
                migrated.modify<Envelope>(e.id, [&](Envelope& env) {
                    const bool time = env.timebase == Timebase::Time;
                    for (auto& p : env.points)
                        p.pos = clip->kind == ClipKind::Midi
                                    ? (time ? s.timeMap->beatAt(p.pos) : p.pos)
                                    : (time ? p.pos : s.timeMap->secondsAt(p.pos));
                    env.timebase = clip->kind == ClipKind::Midi ? Timebase::Beats : Timebase::Time;
                });
                changed = true;
            }
        }
        if (changed) {
            auto normalized = migrated.commit();
            if (!normalized) return std::move(normalized).error();
            s = std::move(*normalized);
        }
    }
    // Before ADR-0065, selecting a keyboard could replace the rack Out's
    // route. Keep the <=2.8 detector, but restore only the rack input so
    // loading directly agrees with loading a 2.10 resave of that repair.
    if (version->minor <= 8) {
        struct Repair {
            Id track, midi, out;
        };
        std::map<Id, std::vector<Repair>> candidates;
        for (const auto& rk : s.racks) {
            const auto* home = s.tracks.find(rk.value->track);
            if (!home || home->type != StripType::Channel || home->record.midiInput ||
                !home->record.input)
                continue;
            const auto* midi = s.routes.find(*home->record.input);
            if (!midi || !midi->from.midiDevice || midi->to.track != rk.value->track) continue;
            std::vector<Id> outs;
            for (const auto& m : s.modules)
                if (m.value->rack == rk.id && m.value->type == kOutModule) outs.push_back(m.id);
            if (outs.size() != 1) {
                const auto unrouted = std::count_if(outs.begin(), outs.end(), [&](Id out) {
                    return std::none_of(s.routes.begin(), s.routes.end(),
                                        [&](const auto& r) { return r.value->from.module == out; });
                });
                if (unrouted >= 2)
                    warn("project.rack_input_unrepaired",
                         "track " + home->name + " (" + rk.value->track.str() + "): rack " +
                             rk.id.str() + " has multiple unrouted Outs; kept " +
                             inputText(*home->record.input) +
                             ". Choose the intended Out in the channel's input menu to reconnect "
                             "the rack.",
                         "/tracks/" + rk.value->track.str() + "/record");
                continue;
            }
            const bool routed = std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& r) {
                return r.value->from.module == outs.front();
            });
            if (!routed)
                candidates[rk.value->track].push_back(
                    {rk.value->track, *home->record.input, outs.front()});
        }
        for (const auto& [track, repairs] : candidates) {
            if (repairs.size() != 1) continue;
            const auto& r = repairs.front();
            const auto dropped = inputText(r.midi);
            EditTxn tx(s, 0);
            Route out;
            out.from.module = r.out;
            out.to.track = track;
            const Id route = tx.create(out);
            tx.modify<Track>(track, [&](auto& t) {
                t.record.input = route;
                t.record.midiInput.reset();
            });
            removeInput(tx, r.midi);
            auto restored = tx.commit();
            if (restored) {
                s = std::move(*restored);
                inputWarning(track, "rack input " + r.out.str(), dropped);
            } else
                warn("project.rack_input_unrepaired",
                     "track " + track.str() + ": could not reconnect " + r.out.str() + "; kept " +
                         dropped + ". Choose another rack Out or remove the feedback path.",
                     "/tracks/" + track.str() + "/record");
        }
    }
    // Derive the time map and validate everything through a no-op transaction.
    EditTxn txn(s, 0);
    return txn.commit();
}

Result<Session> parseProject(std::string_view text, std::vector<schema::Warning>* warnings) {
    auto doc = json::parse(text);
    if (!doc) return std::move(doc).error();
    return detail::ProjectReader(std::move(*doc)).decode(warnings);
}

}  // namespace supple::model
