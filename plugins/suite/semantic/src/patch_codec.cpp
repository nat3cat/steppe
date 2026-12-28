// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// A state snapshot as a patch document and back.
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>

#include "quantity.h"
#include "supple/base/ascii.h"
#include "supple/suite/semantics.h"

namespace supple::suite {

namespace {

json::Value errorValue(const Error& e) {
    auto v = json::Value::object(
        {{"code", e.code}, {"message", e.message}, {"path", e.path}, {"hint", e.hint}});
    if (!e.details.empty()) {
        json::Value details = json::Value::array();
        for (const Error& d : e.details) details.push_back(errorValue(d));
        v["details"] = std::move(details);
    }
    return v;
}

// "supple.<plugin>-patch/<major>.<minor>": the plugin part and the version.
bool splitType(const std::string& type, std::string& plugin, int& major, int& minor) {
    const auto slash = type.rfind('/');
    if (type.rfind("supple.", 0) != 0 || slash == std::string::npos || slash < 13 ||
        type.compare(slash - 6, 6, "-patch") != 0)
        return false;
    plugin = type.substr(7, slash - 13);
    const auto dot = type.find('.', slash);
    if (dot == std::string::npos) return false;
    const auto a = std::from_chars(type.data() + slash + 1, type.data() + dot, major);
    const auto b = std::from_chars(type.data() + dot + 1, type.data() + type.size(), minor);
    return a.ec == std::errc() && a.ptr == type.data() + dot && b.ec == std::errc() &&
           b.ptr == type.data() + type.size() && major >= 1 && minor >= 0 && !plugin.empty();
}

// What a patch says about itself.
Envelope readEnvelope(const json::Value& doc, std::vector<Error>& errors) {
    Envelope out;
    const auto text = [&](const char* member, std::optional<std::string>& to, size_t limit) {
        const json::Value* v = doc.find(member);
        if (!v) return;
        if (v->isString() && v->asString().size() <= limit)
            to = v->asString();
        else
            errors.push_back({"patch.type",
                              std::string("\"") + member + "\" must be a string of at most " +
                                  std::to_string(limit) + " bytes",
                              std::string("/") + member, "write it as text"});
    };
    text("name", out.name, 128);
    text("author", out.author, 256);
    text("notes", out.notes, 65536);
    const json::Value* tags = doc.find("tags");
    if (tags && !tags->isArray()) {
        errors.push_back({"patch.type", "\"tags\" must be an array of strings", "/tags",
                          "write [\"warm\", \"pad\"]"});
    } else if (tags) {
        for (size_t k = 0; k < tags->size(); ++k)
            if (const json::Value& t = tags->asArray()[k]; t.isString())
                out.tags.push_back(t.asString());
            else
                errors.push_back({"patch.type", "a tag must be a string",
                                  "/tags/" + std::to_string(k), "write it as text"});
    }
    return out;
}

// A path from UTF-8 text, on any system.
std::filesystem::path pathOf(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

// Whether `path` ends in one of `extensions` (space-separated, without dots;
// empty takes anything), ignoring case.
bool hasExtension(const std::string& path, std::string_view extensions) {
    if (extensions.empty()) return true;
    const size_t dot = path.find_last_of('.');
    const size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return false;
    const std::string ext = ascii::lower(path.substr(dot + 1));
    size_t at = 0;
    while (at < extensions.size()) {
        size_t end = extensions.find(' ', at);
        if (end == std::string_view::npos) end = extensions.size();
        if (extensions.substr(at, end - at) == ext) return true;
        at = end + 1;
    }
    return false;
}

}  // namespace

std::string patchErrors(const std::vector<Error>& errors) {
    json::Value list = json::Value::array();
    for (const Error& e : errors) list.push_back(errorValue(e));
    return json::writeCompact(list);
}

PatchCodec::PatchCodec(const Definition& definition)
    : definition_(definition), meaning_(meaningOf(definition)) {}

double PatchCodec::physical(size_t index, double plain) const {
    return plain * physicalUnit(definition_.params().at(index)).scale;
}

double PatchCodec::plain(size_t index, double physical) const {
    return physical / physicalUnit(definition_.params().at(index)).scale;
}

json::Value PatchCodec::valueJson(size_t index, double host) const {
    const ParamDef& p = definition_.params().at(index);
    const double v = toPlain(p, sanitizeHost(p, host));
    switch (p.kind) {
        case ParamKind::Toggle:
            return json::Value(v > 0.5);
        case ParamKind::Choice: {
            const auto& keys = meaning_.params[index].choiceKeys;
            const size_t k = static_cast<size_t>(
                std::clamp(std::lround(v), 0L, static_cast<long>(keys.size()) - 1));
            return json::Value(keys.empty() ? std::string() : keys[k]);
        }
        case ParamKind::Integer:
            return json::Value(static_cast<long long>(std::llround(physical(index, v))));
        default:
            return json::Value(reported(physical(index, v)));
    }
}

std::vector<bool> PatchCodec::activity(const state::Snapshot& s) const {
    return suite::activity(definition_, meaning_, [&](size_t i) { return s.host[i]; });
}

json::Value PatchCodec::patch(const state::Snapshot& s, const Envelope& envelope,
                              bool changedOnly) const {
    auto doc = json::Value::object({{"schema", meaning_.patchType}});
    if (envelope.name) doc["name"] = *envelope.name;
    if (envelope.author) doc["author"] = *envelope.author;
    if (!envelope.tags.empty()) {
        json::Value& tags = doc["tags"] = json::Value::array();
        for (const std::string& t : envelope.tags) tags.push_back(t);
    }
    if (envelope.notes) doc["notes"] = *envelope.notes;
    json::Value params = json::Value::object();
    const ParamTable& table = definition_.params();
    for (size_t i = 0; i < table.count(); ++i) {
        const ParamDef& p = table.at(i);
        if (p.isOutput()) continue;
        const json::Value v = valueJson(i, s.host[i]);
        if (changedOnly && v == valueJson(i, hostDefault(p))) continue;
        params[meaning_.params[i].key] = v;
    }
    doc["params"] = std::move(params);
    if (meaning_.routes >= 0) {
        json::Value routes = routesJson(routesOf(s));
        if (!changedOnly || routes.size() > 0) doc["routes"] = std::move(routes);
    }
    const PropertyList& properties = definition_.properties();
    if (hasProperties()) {
        json::Value texts = json::Value::object();
        for (size_t i = 0; i < properties.count(); ++i) {
            if (static_cast<int>(i) == meaning_.routes) continue;
            const std::string value = s.hasProperty[i] ? s.property[i] : properties.at(i).def;
            if (changedOnly && value == properties.at(i).def) continue;
            texts[meaning_.properties[i].key] = value;
        }
        doc["properties"] = std::move(texts);
    }
    return doc;
}

bool PatchCodec::readValue(size_t index, const json::Value& v, const std::string& path,
                           double& host, std::vector<Error>& errors) const {
    const ParamDef& p = definition_.params().at(index);
    const ParamMeaning& pm = meaning_.params[index];
    auto typeError = [&](const std::string& example) {
        errors.push_back({"params.type",
                          "'" + pm.key + "' cannot be " + std::string(json::typeName(v.type())),
                          path, "write it as " + example});
        return false;
    };
    if (p.kind == ParamKind::Toggle) {
        bool on = false;
        if (v.isBool())
            on = v.asBool();
        else if (v.isNumber() && (v.asDouble() == 0.0 || v.asDouble() == 1.0))
            on = v.asDouble() == 1.0;
        else if (v.isString() && (ascii::equalsIgnoreCase(v.asString(), "on") ||
                                  ascii::equalsIgnoreCase(v.asString(), "off")))
            on = ascii::equalsIgnoreCase(v.asString(), "on");
        else
            return typeError("true or false");
        host = toHost(p, on ? 1.0 : 0.0);
        return true;
    }
    if (p.kind == ParamKind::Choice) {
        int chosen = -1;
        if (v.isString()) {
            const std::string want = ascii::lower(ascii::trim(v.asString()));
            for (size_t k = 0; k < pm.choiceKeys.size(); ++k)
                if (pm.choiceKeys[k] == want || (p.labels && ascii::lower(p.labels[k]) == want))
                    chosen = static_cast<int>(k);
        } else if (v.isInt() && v.asInt() >= 0 &&
                   v.asInt() < static_cast<long long>(pm.choiceKeys.size())) {
            chosen = static_cast<int>(v.asInt());
        } else {
            return typeError("one of its choices, e.g. \"" + pm.choiceKeys.front() + "\"");
        }
        if (chosen < 0) {
            errors.push_back({"params.enum",
                              "'" + v.asString() + "' is not a choice of '" + pm.key + "'", path,
                              "did you mean \"" + closest(v.asString(), pm.choiceKeys) +
                                  "\"? Choices: " + listed(pm.choiceKeys)});
            return false;
        }
        host = toHost(p, chosen);
        return true;
    }
    // A number in the physical unit, or text with a unit or "off".
    const PhysicalUnit unit = physicalUnit(p);
    double physical = 0.0;
    if (v.isNumber()) {
        physical = v.asDouble();
    } else if (v.isString()) {
        const std::string text = ascii::lower(ascii::trim(v.asString()));
        if (p.is(pflag::kOffAtMin) && (text == "off" || text == "-inf" || text == "-inf db")) {
            host = toHost(p, p.min);
            return true;
        }
        Written written;
        if (!readWritten(text, written))
            return typeError(unit.name
                                 ? "a number of " + std::string(unit.name) + ", e.g. " +
                                       quantity(this->physical(index, p.def), p)
                                 : "a number, e.g. " + quantity(this->physical(index, p.def), p));
        if (!inUnit(written, unit.name, false, physical)) {
            errors.push_back(
                {"params.unit", "'" + v.asString() + "' is not in a unit '" + pm.key + "' takes",
                 path,
                 unit.name ? "use a number of " + std::string(unit.name) : "use a plain number"});
            return false;
        }
    } else {
        return typeError("a number, e.g. " + quantity(this->physical(index, p.def), p));
    }
    const double lo = this->physical(index, p.min), hi = this->physical(index, p.max);
    if (physical < lo - 1e-9 * std::max(1.0, std::fabs(lo)) ||
        physical > hi + 1e-9 * std::max(1.0, std::fabs(hi))) {
        errors.push_back({"params.out_of_range",
                          "'" + pm.key + "' is " + quantity(physical, p) + ", outside its range",
                          path, "use a value from " + quantity(lo, p) + " to " + quantity(hi, p)});
        return false;
    }
    physical = std::clamp(physical, lo, hi);
    if (p.kind == ParamKind::Integer && std::fabs(physical - std::round(physical)) > 1e-9) {
        errors.push_back({"params.type", "'" + pm.key + "' takes whole numbers", path,
                          "use " + std::to_string(std::llround(physical))});
        return false;
    }
    host = sanitizeHost(p, toHost(p, plain(index, physical)));
    return true;
}

// A path a file property may take: "" (none), the one it holds (a session's
// reference stays, found or not), one of the plugin's factory files, or an
// existing file of its types that the file check can read.
bool PatchCodec::fileUsable(size_t index, const std::string& path, const state::Snapshot& current,
                            std::string& why) const {
    const PropertyDef& def = definition_.properties().at(index);
    if (!def.isFile() || path.empty()) return true;
    if (path.find('\0') != std::string::npos) {
        why = "the path contains NUL";
        return false;
    }
    const std::string held = current.hasProperty[index] ? current.property[index] : def.def;
    if (path == held) return true;
    if (path.rfind("factory:", 0) == 0) {
        if (std::find(factoryFiles_.begin(), factoryFiles_.end(), path) == factoryFiles_.end()) {
            why = factoryFiles_.empty() ? "this plugin has no factory files"
                                        : "this plugin has no factory file of that name";
            return false;
        }
        if (fileCheck_ && !fileCheck_(index, path, why)) {
            if (why.empty()) why = "the file cannot be read";
            return false;
        }
        return true;
    }
    const std::filesystem::path p = pathOf(path);
    std::error_code ec;
    if (!p.is_absolute())
        why = "the path is not absolute";
    else if (!std::filesystem::is_regular_file(p, ec))
        why = "there is no file there";
    else if (!hasExtension(path, def.extensions ? def.extensions : ""))
        why = "it takes " + std::string(def.extensions) + " files";
    else if (fileCheck_ && !fileCheck_(index, path, why)) {
        if (why.empty()) why = "the file cannot be read";
    } else
        return true;
    return false;
}

// The patch's type: this plug-in's, in a version it reads. `newer` says its
// minor version is newer, whose additions are ignored.
bool PatchCodec::readType(const json::Value& doc, bool& newer, std::vector<Error>& errors) const {
    const auto refuse = [&](const char* code, std::string message, std::string hint) {
        errors.push_back({code, std::move(message), "/schema", std::move(hint)});
        return false;
    };
    const json::Value* type = doc.find("schema");
    if (!type || !type->isString())
        return refuse("patch.missing_schema", "the patch does not say what it is",
                      "add \"schema\": \"" + meaning_.patchType + "\"");
    std::string plugin, ours;
    int major = 0, minor = 0, ourMajor = 0, ourMinor = 0;
    splitType(meaning_.patchType, ours, ourMajor, ourMinor);
    if (!splitType(type->asString(), plugin, major, minor))
        return refuse("patch.bad_schema_id", "'" + type->asString() + "' is not a patch type",
                      "use \"" + meaning_.patchType + "\"");
    if (plugin != ours)
        return refuse("patch.wrong_type",
                      "this is a patch for '" + plugin + "', not '" + ours + "'",
                      "use \"" + meaning_.patchType + "\"");
    if (major != ourMajor)
        return refuse(major > ourMajor ? "patch.too_new" : "patch.too_old",
                      "this is version " + std::to_string(major) + " of the patch, " +
                          (major > ourMajor ? "newer" : "older") + " than version " +
                          std::to_string(ourMajor) + ", which this plugin reads",
                      major > ourMajor ? "open it in a newer version of the plugin"
                                       : "write it again as \"" + meaning_.patchType + "\"");
    newer = minor > ourMinor;
    return true;
}

void PatchCodec::refuseUnknownMembers(const json::Value& doc, std::vector<Error>& errors) const {
    static constexpr std::string_view kMembers[] = {"schema", "name",   "author", "tags",
                                                    "notes",  "params", "routes", "properties"};
    const auto refuse = [&](const std::string& key, std::string message, std::string hint) {
        errors.push_back({"patch.unknown_member", std::move(message), json::pointerJoin("", key),
                          std::move(hint)});
    };
    for (const json::Member& m : doc.asObject()) {
        if (m.key == "properties" && !hasProperties())
            refuse(m.key, "this plugin has no properties", "remove the properties member");
        else if (m.key == "routes" && meaning_.routes < 0)
            refuse(m.key, "this plugin has no routes", "remove the routes member");
        else if (std::ranges::find(kMembers, m.key) == std::end(kMembers))
            refuse(m.key, "\"" + m.key + "\" is not part of this patch",
                   "a patch has schema, name, author, tags, notes, params, routes and properties");
    }
}

bool PatchCodec::readParam(const json::Member& m, const state::Snapshot& current, size_t& index,
                           double& host, std::vector<Error>& errors) const {
    const std::string path = json::pointerJoin("/params", m.key);
    for (index = 0; index < meaning_.params.size() && meaning_.params[index].key != m.key;) ++index;
    if (index == meaning_.params.size()) {
        // Retired keys have no value to set and no place in the next patch.
        if (std::ranges::find(meaning_.retiredKeys, m.key) != meaning_.retiredKeys.end())
            return false;
        std::vector<std::string> keys;
        for (const ParamMeaning& pm : meaning_.params) keys.push_back(pm.key);
        errors.push_back({"params.unknown_key", "this plugin has no parameter '" + m.key + "'",
                          path, "did you mean '" + closest(m.key, keys) + "'?"});
        return false;
    }
    if (definition_.params().at(index).isOutput()) {
        errors.push_back({"params.readonly", "'" + m.key + "' is a meter: the plugin reports it",
                          path, "leave it out of the patch"});
        return false;
    }
    // What it reports now, written back: kept exactly, where the value would
    // go through its unit and back (get, then set, is the identity).
    host = current.host[index];
    return valueJson(index, host) == m.value || readValue(index, m.value, path, host, errors);
}

bool PatchCodec::readProperty(const json::Member& m, const state::Snapshot& current, bool checkFile,
                              size_t& index, std::vector<Error>& errors) const {
    const std::string path = json::pointerJoin("/properties", m.key);
    const auto refuse = [&](const char* code, std::string message, std::string hint) {
        errors.push_back({code, std::move(message), path, std::move(hint)});
        return false;
    };
    const PropertyList& properties = definition_.properties();
    std::vector<std::string> keys;
    index = properties.count();
    for (size_t i = 0; i < properties.count(); ++i) {
        if (static_cast<int>(i) == meaning_.routes) continue;
        keys.push_back(meaning_.properties[i].key);
        if (keys.back() == m.key) index = i;
    }
    if (index == properties.count())
        return refuse("properties.unknown_key", "this plugin has no property '" + m.key + "'",
                      "did you mean '" + closest(m.key, keys) + "'?");
    if (!m.value.isString())
        return refuse("properties.type", "'" + m.key + "' is text", "write it as a string");
    const PropertyDef& def = properties.at(index);
    if (!properties.accepts(index, m.value.asString()))
        return refuse("properties.too_long", "'" + m.key + "' is longer than its limit",
                      "keep it to " + std::to_string(def.limit) + " bytes");
    std::string why;
    if (!checkFile || fileUsable(index, m.value.asString(), current, why)) return true;
    return refuse(
        "properties.file", "'" + m.key + "': " + why,
        "give the absolute path of an existing " +
            (def.extensions && *def.extensions ? std::string(def.extensions) + " "
                                               : std::string()) +
            (factoryFiles_.empty() ? std::string("file, or \"\" for none")
                                   : "file, one of the plugin's own (\"" + factoryFiles_.front() +
                                         "\" and the others the schema lists), or \"\" for none"));
}

bool PatchCodec::apply(const json::Value& document, bool merge, state::Snapshot& snapshot,
                       Envelope& envelope, std::vector<Error>& errors) const {
    errors.clear();
    if (!document.isObject()) {
        errors.push_back({merge ? "patch.merge_not_object" : "patch.not_object",
                          "a patch is a JSON object", "",
                          "send {\"schema\": \"" + meaning_.patchType + "\", \"params\": {...}}"});
        return false;
    }
    const json::Value doc =
        merge ? json::mergePatch(patch(snapshot, envelope, false), document) : document;
    bool newer = false;
    if (!readType(doc, newer, errors)) return false;
    Envelope nextEnvelope = readEnvelope(doc, errors);
    if (!newer) refuseUnknownMembers(doc, errors);

    // Everything starts from its default, then what the document says.
    const ParamTable& table = definition_.params();
    const PropertyList& properties = definition_.properties();
    std::vector<double> host = snapshot.host;
    for (size_t i = 0; i < table.count(); ++i)
        if (!table.at(i).isOutput()) host[i] = hostDefault(table.at(i));
    std::vector<std::string> texts;
    for (size_t i = 0; i < properties.count(); ++i) texts.push_back(properties.at(i).def);
    size_t index = 0;
    double value = 0.0;
    if (const json::Value* params = doc.find("params"); params && !params->isObject()) {
        errors.push_back({"patch.type", "\"params\" must be an object of values by key", "/params",
                          "write \"params\": {\"" +
                              (meaning_.params.empty() ? "key" : meaning_.params[0].key) +
                              "\": ...}"});
    } else if (params) {
        for (const json::Member& m : params->asObject())
            if (readParam(m, snapshot, index, value, errors)) host[index] = value;
    }
    if (const json::Value* routes = doc.find("routes"); routes && meaning_.routes >= 0)
        routeText(*routes, "/routes", texts[static_cast<size_t>(meaning_.routes)], errors);
    if (const json::Value* given = doc.find("properties");
        given && hasProperties() && !given->isObject()) {
        errors.push_back(
            {"patch.type", "\"properties\" must be an object of text by key", "/properties",
             "write \"properties\": {\"" + meaning_.properties[meaning_.routes == 0 ? 1 : 0].key +
                 "\": \"...\"}"});
    } else if (given && hasProperties()) {
        for (const json::Member& m : given->asObject())
            if (readProperty(m, snapshot, true, index, errors)) texts[index] = m.value.asString();
    }
    if (!errors.empty()) return false;
    snapshot.host = std::move(host);
    for (size_t i = 0; i < properties.count(); ++i) {
        snapshot.property[i] = std::move(texts[i]);
        snapshot.hasProperty[i] = true;
    }
    envelope = std::move(nextEnvelope);
    return true;
}

void PatchCodec::restore(const json::Value& doc, state::Snapshot& snapshot,
                         Envelope& envelope) const {
    if (!doc.isObject()) return;
    std::vector<Error> ignored;
    envelope = readEnvelope(doc, ignored);
    size_t index = 0;
    double value = 0.0;
    if (const json::Value* params = doc.find("params"); params && params->isObject())
        for (const json::Member& m : params->asObject())
            if (readParam(m, snapshot, index, value, ignored)) snapshot.host[index] = value;
    // Routes that still name what the plugin has; any other is dropped.
    if (meaning_.routes >= 0) {
        const size_t i = static_cast<size_t>(meaning_.routes);
        json::Value kept = json::Value::object();
        std::string text;
        if (const json::Value* routes = doc.find("routes"); routes && routes->isObject())
            for (const json::Member& m : routes->asObject())
                if (routeText(json::Value::object({{m.key, m.value}}), "", text, ignored))
                    kept[m.key] = m.value;
        text.clear();
        routeText(kept, "", text, ignored);
        snapshot.property[i] = text;
        snapshot.hasProperty[i] = true;
    }
    // A file that is not there now stays named: the session knows it.
    if (const json::Value* given = doc.find("properties"); given && given->isObject())
        for (const json::Member& m : given->asObject())
            if (readProperty(m, snapshot, false, index, ignored)) {
                snapshot.property[index] = m.value.asString();
                snapshot.hasProperty[index] = true;
            }
}

std::string PatchCodec::describe(const state::Snapshot& s, bool changedOnly) const {
    // Groups in the order their first parameter appears; within each, its
    // parameters in table order.
    std::vector<std::pair<std::string, std::string>> groups;  // group, text
    const ParamTable& table = definition_.params();
    const std::vector<bool> applies = activity(s);
    for (size_t i = 0; i < table.count(); ++i) {
        const ParamDef& p = table.at(i);
        if (p.isOutput() || p.is(pflag::kHidden) || !applies[i]) continue;
        if (changedOnly && valueJson(i, s.host[i]) == valueJson(i, hostDefault(p))) continue;
        char value[64];
        formatValue(p, s.host[i], value, sizeof(value));
        const std::string group = p.group ? p.group : "";
        auto it = std::find_if(groups.begin(), groups.end(),
                               [&](const auto& g) { return g.first == group; });
        if (it == groups.end()) {
            groups.emplace_back(group, "");
            it = groups.end() - 1;
        }
        if (!it->second.empty()) it->second += ", ";
        // Under its group's name, a name that repeats it says the rest
        // ("Band 1: Gain -3.0 dB", not "Band 1: Band 1 Gain -3.0 dB"); a
        // switch that is on says its name alone.
        std::string label = p.name;
        if (!group.empty() && label.size() > group.size() + 1 && label.starts_with(group) &&
            label[group.size()] == ' ')
            label = label.substr(group.size() + 1);
        if (p.kind == ParamKind::Toggle)
            it->second += toPlain(p, s.host[i]) >= 0.5 ? label : label + " off";
        else
            it->second += label + " " + value;
    }
    std::string out;
    for (const auto& [group, text] : groups) {
        if (!out.empty()) out += "; ";
        out += group.empty() ? text : group + ": " + text;
    }
    // Routes: "Routes: lfo1>pitch +0.2 st via modwheel, ...".
    std::string routes;
    forEachRoute(routesOf(s), [&](const RouteLine& r) {
        size_t d = 0;
        while (d < meaning_.params.size() && meaning_.params[d].key != r.destination) ++d;
        const char* unit = d < table.count() ? routeAmountUnit(table.at(d)) : nullptr;
        routes += (routes.empty() ? "" : ", ") + std::string(r.source) + ">" +
                  std::string(r.destination) + " " + amountText(r.amount, unit) +
                  (r.via.empty() ? "" : " via " + std::string(r.via));
    });
    if (!routes.empty()) out += (out.empty() ? "Routes: " : "; Routes: ") + routes;
    const PropertyList& properties = definition_.properties();
    for (size_t i = 0; i < properties.count(); ++i) {
        if (static_cast<int>(i) == meaning_.routes) continue;
        const std::string value = s.hasProperty[i] ? s.property[i] : properties.at(i).def;
        if (changedOnly && value == properties.at(i).def) continue;
        if (!out.empty()) out += "; ";
        out += std::string(properties.at(i).name) + " \"" + shortened(value, 40) + "\"";
    }
    if (out.empty()) out = "default settings";
    out = definition_.info().name + ": " + out;
    return changedOnly ? shortened(out, 600) : out;
}

std::vector<uint8_t> frame(const std::string& canonicalJson, uint32_t magic) {
    std::vector<uint8_t> out;
    auto u32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    u32(magic);
    u32(2);
    u32(static_cast<uint32_t>(canonicalJson.size()));
    out.insert(out.end(), canonicalJson.begin(), canonicalJson.end());
    return out;
}

bool unframe(const uint8_t* data, size_t size, uint32_t magic, std::string& json) {
    if (size < 12) return false;
    auto u32 = [&](size_t at) {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= static_cast<uint32_t>(data[at + static_cast<size_t>(i)]) << (8 * i);
        return v;
    };
    const uint32_t length = u32(8);
    if (u32(0) != magic || u32(4) != 2 || length > (16u << 20) || length != size - 12) return false;
    json.assign(reinterpret_cast<const char*>(data + 12), length);
    return true;
}

}  // namespace supple::suite
