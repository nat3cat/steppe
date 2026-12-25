// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The project file's document: every section of a session as JSON, and back.
#include <algorithm>
#include <map>
#include <new>
#include <set>

#include "migration.h"
#include "project_codec.h"
#include "project_repair.h"
#include "project_warnings.h"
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

bool isKnownProjectSection(std::string_view section) {
    return section == "schema" || section == "project" || section == "branches" ||
           objectDepth(section) != 0;
}

Result<Session> projectFromJson(const json::Value& input, std::vector<schema::Warning>* warnings) {
    return detail::ProjectReader(input).decode(warnings);
}

namespace {
// An envelope's items are written for people to read; the automation items say
// which envelope they are on. Takes the lists out of the document.
using ItemLists = std::map<std::string, json::Value>;
Result<ItemLists> takeEnvelopeItems(json::Value& doc) {
    ItemLists lists;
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
                    lists.emplace(entry.key, *items);
                    entry.value.asObject().erase("items");
                }
    return lists;
}

void warnStaleItems(const Session& s, const ItemLists& lists, const ProjectWarnings& warn) {
    const auto items = envelopeItems(s);
    for (const auto& [envelope, given] : lists) {
        const auto it = items.find(envelope);
        if (it == items.end() ? given.size() != 0 : given != it->second)
            warn("project.derived_items",
                 "ignored stale envelope items; derived from automation_items",
                 json::pointerJoin("/envelopes", envelope) + "/items");
    }
}

// The document's minor version.
Result<int> documentMinor(const json::Value& doc, std::vector<schema::Warning>* warnings) {
    const json::Value* schemaId = doc.find("schema");
    if (!schemaId || !schemaId->isString())
        return Error("project.schema", "missing \"schema\"", "/schema",
                     "\"schema\": \"" + std::string(kProjectSchema) + "\"");
    auto version = schema::parseDocumentId(schemaId->asString());
    if (!version || version->ns != "supple" || version->type != "project" || version->major != 2)
        return Error("project.version", "unsupported project format " + schemaId->asString(),
                     "/schema",
                     "this build reads supple.project/2.0 to " + std::string(kProjectSchema));
    if (version->minor > kProjectMinor && warnings)
        warnings->push_back(
            {"project.newer_minor", "loading a newer project minor version", "/schema"});
    return version->minor;
}

// The sections of a document in the current shape. Every problem is reported, not only the first.
class SectionReader {
  public:
    SectionReader(const json::Value& doc, const Session* base,
                  const std::set<std::string_view>& inherited,
                  std::vector<schema::Warning>* warnings)
        : doc_(doc), base_(base), inherited_(inherited), warnings_(warnings), warn_(warnings) {}

    Result<Session> read() {
        keepUnknownSections();
        checkMembers();
        readProject();
        readObjects();
        readBlobs();
        if (errors_.empty()) return std::move(session_);
        if (errors_.size() == 1) return errors_.front();
        Error e("schema.invalid", std::to_string(errors_.size()) + " problems in the project");
        e.details = std::move(errors_);
        return e;
    }

  private:
    void keepUnknownSections() {
        auto extra = json::Value::object();
        for (const auto& section : doc_.asObject()) {
            const auto path = json::pointerJoin("", section.key);
            if (section.key == "ui") {
                warn_("project.ui_sidecar", "ignored UI state; it lives in <name>.ui.json", path);
            } else if (!isKnownProjectSection(section.key)) {
                if (section.key == "extensions" && !section.value.isObject())
                    errors_.emplace_back("schema.type", "expected an extensions object", path);
                else
                    extra[section.key] = section.value;
            }
        }
        if (extra.size())
            session_.extraSections = std::make_shared<const json::Value>(std::move(extra));
    }

    void warnUnknown(const json::Value& value, const std::set<std::string_view>& names,
                     const std::string& path) {
        if (!value.isObject()) return;
        for (const auto& field : value.asObject())
            if (!names.count(field.key))
                warn_("schema.unknown_member", "ignored unknown member",
                      json::pointerJoin(path, field.key));
    }

    void checkMembers() {
        for (const auto& [name, fields] :
             std::vector<std::pair<std::string_view, std::set<std::string_view>>>{
                 {"tempo", {"points", "meters"}},
                 {"rulers", {"markers", "regions"}},
                 {"context", {"points"}},
                 {"sources", {"media", "midi"}}})
            if (const auto* value = doc_.find(name)) {
                if (!value->isObject())
                    errors_.emplace_back("schema.type", "expected an object",
                                         "/" + std::string(name));
                else
                    warnUnknown(*value, fields, "/" + std::string(name));
            }
    }

    void readProject() {
        if (inherited_.contains("project")) {
            session_.project = base_->project;
            session_.next = base_->next;
        } else if (const json::Value* p = doc_.find("project")) {
            json::Value copy = *p;
            const json::Value* next = p->find("next_ids");
            if (copy.isObject()) copy.asObject().erase("next_ids");
            session_.project = readObject<Project>(copy, "/project", errors_, warnings_);
            if (next) {
                if (!next->isObject())
                    errors_.emplace_back("schema.type", "expected next_ids object",
                                         "/project/next_ids");
                else
                    for (const auto& m : next->asObject()) {
                        const auto k = kindFromPrefix(m.key);
                        if (!k) {
                            warn_("schema.unknown_member", "ignored unknown member",
                                  json::pointerJoin("/project/next_ids", m.key));
                            continue;
                        }
                        auto counter = schema::integerOf<std::uint32_t>().decode(m.value);
                        if (!counter) {
                            auto error = std::move(counter).error();
                            error.path = json::pointerJoin("/project/next_ids", m.key) + error.path;
                            errors_.push_back(std::move(error));
                        } else
                            session_.next[*k] = *counter;
                    }
            }
        }
        // The rack kinds' counters are written once used (2.7), as are modulation
        // routes' (2.16), context points' (2.17) and scenes' and clips' (2.18);
        // before, they start where a new session's do.
        for (Kind k : {Kind::Rack, Kind::Module, Kind::Cable, Kind::Modulation, Kind::Context,
                       Kind::Scene, Kind::Clip})
            if (session_.next[k] == 0) session_.next[k] = 1;
    }

    template <class T>
    void read(std::string_view section, std::string_view child = {}) {
        IdMap<T>& map = Traits<T>::map(session_);
        if (inherited_.contains(section)) {
            map = Traits<T>::map(*base_);
            return;
        }
        const auto* data = doc_.find(section);
        if (data && !child.empty()) data = data->find(child);
        if (!data) return;
        auto path = json::pointerJoin("", section);
        if (!child.empty()) path = json::pointerJoin(path, child);
        mapFromJson(map, *data, path, errors_, warnings_);
    }

    void readObjects() {
        read<TempoPointObj>("tempo", "points");
        read<MeterObj>("tempo", "meters");
        read<Marker>("rulers", "markers");
        read<Region>("rulers", "regions");
        read<Track>("tracks");
        read<TrackGroup>("groups");
        read<Item>("items");
        read<Take>("takes");
        read<MediaSource>("sources", "media");
        read<MidiSource>("sources", "midi");
        read<Route>("routes");
        read<Envelope>("envelopes");
        read<AutomationItem>("automation_items");
        read<Rack>("racks");
        read<RackModule>("modules");
        read<Cable>("cables");
        read<Modulation>("modulations");
        read<ContextPoint>("context", "points");
        read<Scene>("scenes");
        read<Clip>("clips");
        read<FxInstance>("fx");
    }

    void readBlobs() {
        if (inherited_.contains("blobs")) {
            session_.blobs = base_->blobs;
        } else if (const json::Value* blobs = doc_.find("blobs"); blobs && blobs->isObject()) {
            for (const auto& m : blobs->asObject()) {
                const auto path = json::pointerJoin("/blobs", m.key);
                if (!m.value.isObject()) {
                    errors_.emplace_back("schema.type", "expected a blob object", path);
                    continue;
                }
                warnUnknown(m.value, {"size", "encoding", "data"}, path);
                if (const auto* encoding = m.value.find("encoding");
                    !encoding || !encoding->isString() || *encoding != "base64") {
                    errors_.emplace_back("project.blob", "encoding must be base64",
                                         path + "/encoding");
                    continue;
                }
                const json::Value* data = m.value.find("data");
                auto bytes = data && data->isString() ? base64Decode(data->asString())
                                                      : Result<std::vector<std::uint8_t>>(Error(
                                                            "base64.invalid", "missing data"));
                if (!bytes) {
                    errors_.emplace_back("project.blob", "blob " + m.key + " is not valid base64",
                                         json::pointerJoin("/blobs", m.key) + "/data");
                    continue;
                }
                auto blob = std::make_shared<Blob>();
                blob->data = std::move(*bytes);
                const auto* size = m.value.find("size");
                auto count = size ? schema::integerOf<std::uint64_t>().decode(*size)
                                  : Result<std::uint64_t>(Error("schema.required", "missing size"));
                if (!count || *count != blob->data.size()) {
                    errors_.emplace_back("project.blob", "size must match decoded blob bytes",
                                         path + "/size");
                    continue;
                }
                session_.blobs.put(m.key, std::move(blob));
            }
        } else if (doc_.find("blobs")) {
            errors_.emplace_back("schema.type", "expected a blobs object", "/blobs");
        }
    }

    const json::Value& doc_;
    const Session* base_;
    const std::set<std::string_view>& inherited_;
    std::vector<schema::Warning>* warnings_;
    ProjectWarnings warn_;
    std::vector<Error> errors_;
    Session session_;
};
}  // namespace

Result<Session> detail::ProjectReader::decode(std::vector<schema::Warning>* warnings,
                                              Session* raw) {
    if (!doc.isObject()) return Error("project.type", "a project is a JSON object");
    auto lists = takeEnvelopeItems(doc);
    if (!lists) return std::move(lists).error();
    const auto minor = documentMinor(doc, warnings);
    if (!minor) return minor.error();
    SUPPLE_TRY(migrateDocument(doc, *minor, warnings));
    auto s = SectionReader(doc, base, inherited, warnings).read();
    if (!s) return s;
    if (raw) *raw = *s;
    SUPPLE_TRY(repairSession(*s, warnings));
    if (warnings) warnStaleItems(*s, *lists, ProjectWarnings(warnings));
    s = migrateSession(std::move(*s), *minor, warnings);
    if (!s) return s;
    // Derive the time map and validate everything through a no-op transaction.
    EditTxn txn(*s, 0);
    return txn.commit();
}

Result<Session> parseProject(std::string_view text, std::vector<schema::Warning>* warnings) {
    try {
        auto doc = json::parse(text, {.maxBytes = kMaxProjectBytes});
        if (!doc) return std::move(doc).error();
        return detail::ProjectReader(std::move(*doc)).decode(warnings);
    } catch (const std::bad_alloc&) {
        return detail::outOfMemory();
    }
}

}  // namespace supple::model
