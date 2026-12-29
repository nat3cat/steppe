// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_settings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

#include "arrange/typed_values.h"
#include "supple/base/chars.h"
#include "supple/json/get.h"

namespace supple::gui {

// A number typed in a field: where it goes, what it may be, and what an empty
// field stands for (none: the member goes).
struct RenderSettings::NumberField {
    std::string_view id, label;
    std::string_view object, member;  // object "": a member of its own; "output": the shown one
    double least, most;
    std::string_view unit;
    std::optional<double> empty;
    bool whole = false;
};

const RenderSettings::NumberField* RenderSettings::numberField(std::string_view id) {
    static constexpr NumberField kFields[] = {
        {"render.tail", "Tail", "", "tail_s", 0, 600, " s", 0.0},
        {"render.handles", "Handles", "", "handles_s", 0, 60, " s", 0.0},
        {"render.target", "Target", "normalize", "target", -100, 0, "", -14.0},
        {"render.limit", "True peak limit", "", "limit_true_peak_db", -60, 0, " dBTP", {}},
        {"render.threshold", "Trim below", "trim", "threshold_db", -144, 0, " dBFS", -60.0},
        {"render.vorbis_quality", "Quality", "output", "vorbis_quality", -1, 10, "", 6.0},
        {"render.sample_rate", "Sample rate", "", "sample_rate", 8000, 384000, " Hz", {}, true},
        {"render.output_rate",
         "Sample rate",
         "output",
         "sample_rate",
         8000,
         384000,
         " Hz",
         {},
         true},
        {"render.meta.track_number",
         "Track number",
         "metadata",
         "track_number",
         1,
         9999,
         "",
         {},
         true},
    };
    const auto it = std::ranges::find(kFields, id, &NumberField::id);
    return it == std::end(kFields) ? nullptr : it;
}

namespace {

std::optional<std::string> renamed(const std::string& id, const views::Selection::Renamed& now) {
    const auto noted = model::Id::parse(id);
    const auto here = noted ? now(*noted) : std::nullopt;
    return here ? std::optional(here->str()) : std::nullopt;
}

bool same(const json::Value* a, const json::Value* b) { return a && b ? *a == *b : a == b; }

}  // namespace

json::Value renamedTicks(const json::Value& ticks, const views::Selection::Renamed& now) {
    if (ticks.isArray()) {
        json::Value out = json::Value::array();
        for (const auto& id : ticks.asArray())
            if (auto here = renamed(id.asString(), now)) out.push_back(std::move(*here));
        return out;
    }
    if (!ticks.isObject()) return ticks;
    json::Value rows = json::Value::object();
    for (const auto& [region, tracks] : ticks.asObject()) {
        const auto row = region == "project" ? std::optional(region) : renamed(region, now);
        json::Value cells = renamedTicks(tracks, now);
        if (row && cells.size() > 0) rows[*row] = std::move(cells);
    }
    return rows;
}

void RenderSettings::rename(const views::Selection::Renamed& now) {
    for (json::Value* settings : {&all_, &saved_}) {
        for (const char* member : {"masters", "matrix"}) {
            const json::Value* ticks = settings->find(member);
            if (!ticks) continue;
            json::Value here = renamedTicks(*ticks, now);
            if (here.size() > 0)
                (*settings)[member] = std::move(here);
            else
                settings->asObject().erase(member);
        }
        // An empty list of stems stays: none is ticked, where no list is all of them.
        if (json::Value* stems = settings->asObject().find("stems"); stems && stems->find("tracks"))
            (*stems)["tracks"] = renamedTicks(*stems->find("tracks"), now);
    }
}

void RenderSettings::read(const json::Value& answer, std::string_view owner) {
    all_ = *answer.find("effective");
    from_ = *answer.find("from");
    readDefault(answer);
    owned_.clear();
    for (const auto& [member, layer] : from_.asObject())
        if (layer.isString() && layer.asString() == owner) owned_.insert(member);
}

void RenderSettings::readDefault(const json::Value& answer) {
    const json::Value* usual = answer.find("default");
    default_ = usual ? *usual : json::Value();
}

void RenderSettings::usual(const json::Value& answer) {
    readDefault(answer);
    for (const std::string& member : owned_)
        if (!all_.find(member)) leaveOut(member);
}

void RenderSettings::leaveOut(const std::string& member) {
    if (default_.find(member))  // which would be used if this said nothing
        all_[member] = member == "metadata" ? json::Value::object() : json::Value();
    else
        all_.asObject().erase(member);
}

void RenderSettings::load(const json::Value& answer, bool preset) {
    read(answer, preset ? "args" : "project");
    if (!preset) written();
    typed_.clear();
    problems_.clear();
    tab_ = 0;
}

void RenderSettings::written() { saved_ = project(); }

bool RenderSettings::changed() const { return project() != saved_; }

bool RenderSettings::follow(const json::Value& answer) {
    const json::Value mine = project();
    std::set<std::string> changed;
    for (const json::Value* side : {&mine, &std::as_const(saved_)})
        for (const auto& [member, value] : side->asObject())
            if (!same(mine.find(member), saved_.find(member))) changed.insert(member);
    const json::Value all = all_;
    const std::set<std::string> owned = owned_;
    read(answer, "project");
    written();
    for (const std::string& member : changed) {
        if (const json::Value* value = all.find(member))
            all_[member] = *value;
        else
            leaveOut(member);
        if (owned.contains(member))
            owned_.insert(member);
        else
            owned_.erase(member);
    }
    tab_ = std::min(tab_, outputs() - 1);
    if (owned == owned_ && all == all_) return false;
    std::erase_if(typed_, [&](const auto& field) { return !problems_.contains(field.first); });
    return true;
}

json::Value RenderSettings::project() const {
    json::Value out = json::Value::object();
    for (const auto& member : owned_)
        if (const auto* v = all_.find(member)) out[member] = *v;
    return out;
}

bool RenderSettings::fromDefault(const std::string& member) const {
    return !owned_.contains(member) && json::text(from_, member) == "default";
}

std::optional<std::int64_t> RenderSettings::sampleRate() const {
    if (!owned_.contains("sample_rate") && !fromDefault("sample_rate")) return std::nullopt;
    return json::integer(all_, "sample_rate");
}

void RenderSettings::set(const std::string& member, json::Value value) {
    if (!value.isNull())
        all_[member] = std::move(value);
    else
        leaveOut(member);
    owned_.insert(member);
}

void RenderSettings::set(const std::string& object, const std::string& member, json::Value value) {
    const json::Value* now = all_.find(object);
    json::Value next = now && now->isObject() ? *now : json::Value::object();
    if (value.isNull())
        next.asObject().erase(member);
    else
        next[member] = std::move(value);
    set(object, next.size() > 0 ? std::move(next) : json::Value());
}

RenderSettings::Source RenderSettings::source() const {
    const std::string s = json::text(all_, "source");
    return s == "stems" ? Source::Stems : s == "regions" ? Source::Regions : Source::Master;
}

const char* RenderSettings::sourceName() const {
    switch (source()) {
        case Source::Stems:
            return "stems";
        case Source::Regions:
            return "regions";
        case Source::Master:
            break;
    }
    return "mix";
}

void RenderSettings::setSource(Source source) {
    set("source", source == Source::Stems     ? "stems"
                  : source == Source::Regions ? "regions"
                                              : "mix");
}

std::string RenderSettings::pattern() const {
    const json::Value* p = all_.find("pattern");
    if (!p) return {};
    return p->isString() ? p->asString() : json::text(*p, sourceName());
}

void RenderSettings::setPattern(const std::string& pattern) {
    // One pattern for all sources becomes one each, so that the others keep it.
    json::Value p = all_.find("pattern") ? all_["pattern"] : json::Value();
    if (!p.isObject()) {
        const std::string all = p.isString() ? p.asString() : std::string();
        p = json::Value::object({{"mix", all}, {"stems", all}, {"regions", all}});
    }
    p[sourceName()] = pattern;
    set("pattern", std::move(p));
}

std::size_t RenderSettings::outputs() const { return json::items(all_, "outputs").size(); }

void RenderSettings::show(std::size_t tab) { tab_ = std::min(tab, outputs() - 1); }

void RenderSettings::addOutput() {
    json::Value outputs = all_["outputs"];
    outputs.push_back(json::Value::object({{"format", "mp3"}}));
    set("outputs", std::move(outputs));
    tab_ = this->outputs() - 1;
}

void RenderSettings::removeOutput(std::size_t tab) {
    json::Value outputs = all_["outputs"];
    outputs.asArray().erase(outputs.asArray().begin() + static_cast<std::ptrdiff_t>(tab));
    set("outputs", std::move(outputs));
    tab_ = 0;
}

const json::Value& RenderSettings::output(std::size_t tab) const {
    return json::items(all_, "outputs").at(tab);
}

void RenderSettings::setOutput(const std::string& member, json::Value value) {
    json::Value outputs = all_["outputs"];
    json::Value& output = outputs.asArray().at(tab_);
    // Another format has settings of its own.
    if (member == "format") output = json::Value::object();
    if (value.isNull())
        output.asObject().erase(member);
    else
        output[member] = std::move(value);
    set("outputs", std::move(outputs));
}

bool RenderSettings::type(const std::string& id, const std::string& text,
                          const model::Session& session) {
    forget(id);
    if (const NumberField* field = numberField(id)) {
        typeNumber(*field, text, session);
        return false;
    }
    if (id == "render.start" || id == "render.end") return typePosition(id, text, session);
    if (id.starts_with("render.meta.")) {
        typeMetadata(id, text);
        return false;
    }
    if (id == "render.pattern") {
        setPattern(text);
    } else if (id == "render.suffix") {
        setOutput("suffix", text.empty() ? json::Value() : json::Value(text));
    } else if (id == "render.mode" || id == "render.tap") {
        set("stems", id == "render.mode" ? "mode" : "tap", text);
    } else if (id == "render.normalize") {
        set("normalize", "mode", text.empty() ? "none" : text);
        return true;
    } else if (id == "render.format") {
        if (text.empty()) return false;
        setOutput("format", text);
        return true;
    } else if (id == "render.bit_depth") {
        if (text == "16" || text == "24" || text == "32")
            setOutput("bit_depth", static_cast<std::int64_t>(*parseNumber(text)));
        else if (!text.empty())
            problems_[id] = "Bit depth: use 16, 24 or 32";
        return true;  // dither goes with some depths
    } else if (id == "render.channels") {
        if (text == "track")
            set("channels", "track");
        else if (text == "1" || text == "2")
            set("channels", static_cast<std::int64_t>(text[0] - '0'));
        else if (!text.empty())
            problems_[id] = "Channels: use one or two";
    }
    return false;
}

void RenderSettings::typeNumber(const NumberField& field, const std::string& text,
                                const model::Session& session) {
    const std::string id(field.id), object(field.object), member(field.member);
    typed_[id] = text;
    json::Value value;
    if (text.empty()) {
        if (field.empty) value = *field.empty;
        if (id == "render.sample_rate") {  // the project's own rate
            set(member, static_cast<std::int64_t>(session.project->sampleRate));
            // Left out, it would be the default's.
            if (!default_.find(member)) {
                owned_.erase(member);
                from_[member] = "built-in";
            }
            return;
        }
    } else {
        const auto number = parseNumber(text);
        if (!number || !std::isfinite(*number)) {
            problems_[id] = std::string(field.label) + ": enter a number";
            return;
        }
        if (*number < field.least || *number > field.most ||
            (field.whole && *number != std::floor(*number))) {
            char range[80];
            std::snprintf(range, sizeof range, ": use %g to %g", field.least, field.most);
            // %g writes 384000 whole and -14 with a plain hyphen, as it is typed.
            problems_[id] = std::string(field.label) + range + std::string(field.unit);
            return;
        }
        value =
            field.whole ? json::Value(static_cast<std::int64_t>(*number)) : json::Value(*number);
    }
    if (object == "output")
        setOutput(member, std::move(value));
    else if (object.empty())
        set(member, std::move(value));
    else
        set(object, member, std::move(value));
}

// A position as the transport and the inspector write it ("3.1.000"; "3" and
// "3.2" too). The range is a custom one from here on.
bool RenderSettings::typePosition(const std::string& id, const std::string& text,
                                  const model::Session& session) {
    const bool end = id == "render.end";
    const char* label = end ? "End: " : "Start: ";
    typed_[id] = text;
    json::Value beat;
    if (!text.empty()) {
        const auto at = parseBars(text, *session.timeMap);
        if (!at) {
            problems_[id] = label + at.error().message;
            return false;
        }
        if (end && *at <= 0) {
            problems_[id] = "End: use a position after 1.1.000";
            return false;
        }
        beat = *at;
    }
    set(end ? "end_beat" : "start_beat", std::move(beat));
    const bool custom = json::text(all_, "bounds") == "custom";
    set("bounds", "custom");
    return !custom;
}

void RenderSettings::retime(const model::Session& session) {
    for (const char* id : {"render.start", "render.end"}) {
        const auto typed = typed_.find(id);
        if (typed == typed_.end()) continue;
        if (problems_.contains(id))
            (void)type(id, std::string(typed->second), session);
        else
            typed_.erase(typed);
    }
}

void RenderSettings::typeMetadata(const std::string& id, const std::string& text) {
    typed_[id] = text;
    set("metadata", id.substr(std::string_view("render.meta.").size()),
        text.empty() ? json::Value() : json::Value(text));
}

std::string RenderSettings::shown(const std::string& id, std::string value) const {
    const auto it = typed_.find(id);
    return it == typed_.end() ? std::move(value) : it->second;
}

void RenderSettings::forget(const std::string& id) {
    typed_.erase(id);
    problems_.erase(id);
}

std::optional<std::string> RenderSettings::problem() const {
    if (problems_.empty()) return std::nullopt;
    return problems_.begin()->second;
}

}  // namespace supple::gui
