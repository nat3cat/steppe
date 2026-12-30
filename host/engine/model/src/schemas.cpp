// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/schemas.h"
#include "schema_parts.h"
#include "supple/model/follow.h"
#include "supple/model/render_settings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <map>

namespace supple::model {

namespace {

Schema<std::vector<Id>> ids() {
    auto array = schema::arrayOf(idSchema());
    return {"ids",
            [array](const json::Value& v, std::vector<Id>& out, schema::DecodeCtx& ctx,
                    const std::string& path) {
                out.clear();  // project.masters has a nonempty default
                return array.decodeInto(v, out, ctx, path);
            },
            [array](const std::vector<Id>& v) { return array.encode(v); }, array.jsonSchema()};
}

// project.render: the typed render settings (render_settings.h), stored as
// their canonical JSON. Members before schema 2.3 migrate first.
Schema<json::Value> renderSettings() {
    auto decode = [](const json::Value& v, json::Value& out, schema::DecodeCtx& c,
                     const std::string& p) {
        if (!schema::anyObject().decodeInto(v, out, c, p)) return false;
        if (auto migrated = render::migrateLegacy(out, p); !migrated) {
            c.error(migrated.error().code, migrated.error().message, migrated.error().path,
                    migrated.error().hint);
            return false;
        }
        render::Settings settings;
        if (!render::settingsSchema().decodeInto(out, settings, c, p)) return false;
        out = render::toJson(settings);
        return true;
    };
    return {"render settings", decode, [](const json::Value& v) { return v; },
            render::settingsSchema().jsonSchema()};
}

auto timebaseS() {
    return schema::enumeration<Timebase>({{Timebase::Time, "time"},
                                          {Timebase::Beats, "beats"},
                                          {Timebase::BeatsPosition, "beats_position"}});
}

constexpr auto kFollowChoices = std::array<std::pair<ClipFollow, std::string_view>, 3>{
    {{ClipFollow::None, "none"}, {ClipFollow::Key, "key"}, {ClipFollow::Chords, "chords"}}};

}  // namespace

// CLAP id -> value, as a JSON object keyed by the decimal id.
Schema<std::map<std::uint32_t, double>> paramValuesSchema() {
    auto inner = schema::mapOf(schema::number());
    auto decode = [inner](const json::Value& v, std::map<std::uint32_t, double>& out,
                          schema::DecodeCtx& c, const std::string& p) {
        std::map<std::string, double> tmp;
        if (!inner.decodeInto(v, tmp, c, p)) return false;
        for (const auto& [k, x] : tmp) {
            std::uint32_t id = 0;
            const auto [end, ec] = std::from_chars(k.data(), k.data() + k.size(), id);
            if (ec != std::errc{} || end != k.data() + k.size()) {
                c.error("schema.key", "parameter keys are unsigned 32-bit decimal ids",
                        json::pointerJoin(p, k), "use decimal digits from 0 to 4294967295");
                return false;
            }
            out[id] = x;
        }
        return true;
    };
    auto encode = [](const std::map<std::uint32_t, double>& m) {
        json::Value v = json::Value::object();
        for (const auto& [k, x] : m) v[std::to_string(k)] = x;
        return v;
    };
    return Schema<std::map<std::uint32_t, double>>("param values", decode, encode,
                                                   inner.jsonSchema());
}

Schema<std::set<std::uint32_t>> paramIdsSchema() {
    auto inner = schema::arrayOf(schema::integer().range(0, 4294967295));
    return {"param ids",
            [inner](const json::Value& v, std::set<std::uint32_t>& out, schema::DecodeCtx& c,
                    const std::string& p) {
                std::vector<std::int64_t> ids;
                if (!inner.decodeInto(v, ids, c, p)) return false;
                for (const std::int64_t id : ids) out.insert(static_cast<std::uint32_t>(id));
                return true;
            },
            [inner](const std::set<std::uint32_t>& ids) {
                return inner.encode({ids.begin(), ids.end()});
            },
            inner.jsonSchema()};
}

template <>
const Schema<Monitor>& schemaOf<Monitor>() {
    static const auto choices = schema::enumeration<Monitor>(
        {{Monitor::Off, "off"}, {Monitor::On, "on"}, {Monitor::Auto, "auto"}});
    return choices;
}

template <>
const Schema<FadeShape>& schemaOf<FadeShape>() {
    static const auto choices = schema::enumeration<FadeShape>({{FadeShape::Linear, "linear"},
                                                                {FadeShape::Slow, "slow"},
                                                                {FadeShape::Fast, "fast"},
                                                                {FadeShape::SlowFast, "slow_fast"},
                                                                {FadeShape::FastSlow, "fast_slow"},
                                                                {FadeShape::Cos, "cos"},
                                                                {FadeShape::Exp, "exp"}});
    return choices;
}

template <>
const Schema<ChannelMode>& schemaOf<ChannelMode>() {
    static const auto choices =
        schema::enumeration<ChannelMode>({{ChannelMode::Normal, "normal"},
                                          {ChannelMode::ReverseStereo, "reverse_stereo"},
                                          {ChannelMode::MonoMix, "mono_mix"},
                                          {ChannelMode::Left, "left"},
                                          {ChannelMode::Right, "right"}});
    return choices;
}

template <>
const Schema<Isolation>& schemaOf<Isolation>() {
    static const auto choices =
        schema::enumeration<Isolation>({{Isolation::Inherit, "inherit"},
                                        {Isolation::InProcess, "in_process"},
                                        {Isolation::SharedBridge, "shared_bridge"},
                                        {Isolation::Dedicated, "dedicated"}});
    return choices;
}

template <>
const Schema<MidiOutputMode>& schemaOf<MidiOutputMode>() {
    static const auto choices = schema::enumeration<MidiOutputMode>(
        {{MidiOutputMode::Replace, "replace"}, {MidiOutputMode::Merge, "merge"}});
    return choices;
}

template <>
const Schema<PdcMode>& schemaOf<PdcMode>() {
    static const auto choices = schema::enumeration<PdcMode>(
        {{PdcMode::Compensate, "compensate"}, {PdcMode::Ignore, "ignore"}});
    return choices;
}

template <>
const Schema<Tap>& schemaOf<Tap>() {
    static const auto choices = schema::enumeration<Tap>(
        {{Tap::PostFader, "post_fader"}, {Tap::PreFader, "pre_fader"}, {Tap::PreFx, "pre_fx"}});
    return choices;
}

template <>
const Schema<PointShape>& schemaOf<PointShape>() {
    static const auto choices =
        schema::enumeration<PointShape>({{PointShape::Linear, "linear"},
                                         {PointShape::Square, "square"},
                                         {PointShape::Slow, "slow"},
                                         {PointShape::FastStart, "fast_start"},
                                         {PointShape::FastEnd, "fast_end"},
                                         {PointShape::Bezier, "bezier"}});
    return choices;
}

template <>
const Schema<EnvMode>& schemaOf<EnvMode>() {
    static const Schema<EnvMode> choices = [] {
        const auto modes = schema::enumeration<EnvMode>({{EnvMode::Read, "read"},
                                                         {EnvMode::Touch, "touch"},
                                                         {EnvMode::Latch, "latch"},
                                                         {EnvMode::Write, "write"}});
        // Projects and saved branch steps up to 2.29 may name two modes that
        // did exactly what read and latch do.
        auto decode = [modes](const json::Value& v, EnvMode& out, schema::DecodeCtx& ctx,
                              const std::string& path) {
            if (v == "trim") {
                out = EnvMode::Read;
                return true;
            }
            if (v == "latch_preview") {
                out = EnvMode::Latch;
                return true;
            }
            return modes.decodeInto(v, out, ctx, path);
        };
        return Schema<EnvMode>{"mode", decode, [modes](EnvMode m) { return modes.encode(m); },
                               modes.jsonSchema()};
    }();
    return choices;
}

template <>
const Schema<ClipMode>& schemaOf<ClipMode>() {
    static const auto choices =
        schema::enumeration<ClipMode>({{ClipMode::Loop, "loop"}, {ClipMode::Once, "once"}});
    return choices;
}

template <>
const Schema<ClipFollow>& schemaOf<ClipFollow>() {
    static const auto choices = schema::enumeration<ClipFollow>(kFollowChoices);
    return choices;
}

Schema<Timebase> timebaseSchema() { return timebaseS(); }

Schema<sync::FrameRate> frameRateSchema() {
    using sync::FrameRate;
    std::vector<std::pair<FrameRate, std::string>> names;
    for (FrameRate r : {FrameRate::Fps23976, FrameRate::Fps24, FrameRate::Fps25,
                        FrameRate::Fps2997Drop, FrameRate::Fps2997, FrameRate::Fps30})
        names.emplace_back(r, std::string(sync::rateName(r)));
    auto spec = json::Value::object({{"type", "string"}, {"enum", json::Value::array()}});
    for (const auto& [rate, name] : names) spec["enum"].asArray().push_back(name);
    return Schema<FrameRate>(
        "frame_rate",
        [names](const json::Value& v, FrameRate& out, schema::DecodeCtx& c, const std::string& p) {
            if (v.isString())
                for (const auto& [rate, name] : names)
                    if (v.asString() == name) {
                        out = rate;
                        return true;
                    }
            c.error("timecode.rate",
                    "a timecode frame rate is one of 23.976, 24, 25, 29.97df, "
                    "29.97 or 30",
                    p, "use \"29.97df\" for drop-frame and \"29.97\" for non-drop, as a string");
            return false;
        },
        [](const FrameRate& r) { return json::Value(std::string(sync::rateName(r))); }, spec);
}

Schema<sync::TimecodeMapping> timecodeSchema() {
    const auto rates = frameRateSchema();
    auto spec = json::Value::object({{"type", "object"}, {"properties", json::Value::object()}});
    spec["properties"]["rate"] = rates.jsonSchema();
    spec["properties"]["start"] = json::Value::object();
    spec["properties"]["start"]["type"] = "string";
    spec["properties"]["start"]["description"] =
        "the timecode at project time 0, HH:MM:SS:FF (\";\" before the frames in drop-frame)";
    spec["additionalProperties"] = false;
    return Schema<sync::TimecodeMapping>(
        "timecode",
        [rates](const json::Value& v, sync::TimecodeMapping& out, schema::DecodeCtx& c,
                const std::string& p) {
            if (!v.isObject()) {
                c.error("schema.type", "timecode must be an object", p,
                        "e.g. {\"rate\": \"25\", \"start\": \"01:00:00:00\"}");
                return false;
            }
            sync::TimecodeMapping m{sync::FrameRate::Fps30, {}};
            for (const auto& entry : v.asObject()) {
                if (entry.key == "rate" || entry.key == "start") continue;
                const auto at = json::pointerJoin(p, entry.key);
                if (c.options.unknownMembers == schema::UnknownMembers::Ignore) {
                    if (c.warnings)
                        c.warnings->push_back(
                            {"schema.unknown_member", "ignored unknown member", at});
                    continue;
                }
                c.error("schema.unknown_member", "unknown member \"" + entry.key + "\"", at,
                        "valid members: rate, start");
                return false;
            }
            if (const auto* r = v.find("rate"))
                if (!rates.decodeInto(*r, m.rate, c, json::pointerJoin(p, "rate"))) return false;
            if (const auto* s = v.find("start")) {
                if (!s->isString()) {
                    c.error("schema.type", "start must be a timecode string",
                            json::pointerJoin(p, "start"), "e.g. \"01:00:00:00\"");
                    return false;
                }
                auto label = sync::parse(s->asString(), m.rate);
                if (!label) {
                    c.error("timecode.start", label.error().message, json::pointerJoin(p, "start"),
                            label.error().hint);
                    return false;
                }
                m.start = *label;
            }
            out = m;
            return true;
        },
        [rates](const sync::TimecodeMapping& m) {
            json::Value o = json::Value::object();
            const sync::TimecodeMapping d{sync::FrameRate::Fps30, {}};
            if (m.rate != d.rate) o["rate"] = rates.encode(m.rate);
            if (!(m.start == d.start)) o["start"] = sync::format(m.start, m.rate);
            return o;
        },
        spec);
}
Schema<TrackTimebase> trackTimebaseSchema() {
    return schema::enumeration<TrackTimebase>({{TrackTimebase::Project, "project"},
                                               {TrackTimebase::Time, "time"},
                                               {TrackTimebase::Beats, "beats"},
                                               {TrackTimebase::BeatsPosition, "beats_position"}});
}
Schema<ChainMidi> chainMidiSchema() {
    return schema::enumeration<ChainMidi>(
        {{ChainMidi::Bus, "bus"}, {ChainMidi::Instrument, "instrument"}});
}
Schema<ItemTimebase> itemTimebaseSchema() {
    return schema::enumeration<ItemTimebase>({{ItemTimebase::Track, "track"},
                                              {ItemTimebase::Time, "time"},
                                              {ItemTimebase::Beats, "beats"},
                                              {ItemTimebase::BeatsPosition, "beats_position"}});
}

Schema<LaunchQuantize> launchQuantizeSchema() {
    return schema::enumeration<LaunchQuantize>({{LaunchQuantize::Bar, "bar"},
                                                {LaunchQuantize::Beat, "beat"},
                                                {LaunchQuantize::Half, "1/2"},
                                                {LaunchQuantize::Quarter, "1/4"},
                                                {LaunchQuantize::Eighth, "1/8"},
                                                {LaunchQuantize::Sixteenth, "1/16"},
                                                {LaunchQuantize::ThirtySecond, "1/32"},
                                                {LaunchQuantize::None, "none"}});
}

Schema<ConsoleAlgorithm> consoleAlgorithmSchema() {
    return schema::enumeration<ConsoleAlgorithm>({{ConsoleAlgorithm::None, "none"},
                                                  {ConsoleAlgorithm::Console9, "console9"},
                                                  {ConsoleAlgorithm::Original, "original"},
                                                  {ConsoleAlgorithm::SinAsin, "sin_asin"},
                                                  {ConsoleAlgorithm::Console6, "console6"},
                                                  {ConsoleAlgorithm::Console7, "console7"},
                                                  {ConsoleAlgorithm::BShifty, "bshifty"},
                                                  {ConsoleAlgorithm::ConsoleZero, "console_zero"}});
}

Schema<Id> idSchema() {
    auto ex = json::Value::object({{"type", "string"}, {"pattern", "^[a-z]{2}_[0-9]+$"}});
    return Schema<Id>(
        "id",
        [](const json::Value& v, Id& out, schema::DecodeCtx& c, const std::string& p) {
            if (!v.isString()) {
                c.error("schema.type", "expected an id string", p, "e.g. \"tr_1\"");
                return false;
            }
            auto id = Id::parse(v.asString());
            if (!id) {
                c.error("schema.id", "\"" + v.asString() + "\" is not an object id", p,
                        "ids look like tr_1, it_4, fx_2");
                return false;
            }
            out = *id;
            return true;
        },
        [](const Id& id) { return json::Value(id.str()); }, ex);
}

// --- per-type schemas -------------------------------------------------------------

template <>
const Schema<Playrate>& schemaOf<Playrate>() {
    static const Schema<Playrate> s = [] {
        ObjectBuilder<Playrate> b = schema::object<Playrate>("playrate");
        b.field("rate", &Playrate::rate, num().range(kMinPlayrate, kMaxPlayrate));
        dflt(b, 1.0);
        b.field("preserve_pitch", &Playrate::preservePitch, boolean());
        dflt(b, false);
        return b.build();
    }();
    return s;
}

// The pre-2.24 `console9` bool (ADR-0019). Read: when neither console_encode
// nor console_decode is present, true is console9 both ways and false none
// both ways; otherwise it is ignored. Written: false only when both stages are
// none, so an older reader keeps linear summing (true, its default, is
// omitted).
constexpr std::string_view kLegacyConsole9 = "console9";
static Schema<Project> legacyConsole9(Schema<Project> base) {
    json::Value ex = base.jsonSchema();
    json::Value legacy = boolean().jsonSchema();
    legacy["description"] =
        "Legacy (before 2.24): true is console9 both ways, false none both ways; ignored when "
        "console_encode or console_decode is present";
    legacy["default"] = true;
    ex["properties"][std::string(kLegacyConsole9)] = std::move(legacy);
    auto shared = std::make_shared<const Schema<Project>>(std::move(base));
    const auto title = shared->title();
    return Schema<Project>(
        title,
        [shared](const json::Value& v, Project& out, schema::DecodeCtx& c, const std::string& p) {
            const json::Value* on = v.isObject() ? v.find(kLegacyConsole9) : nullptr;
            if (!on) return shared->decodeInto(v, out, c, p);
            if (!on->isBool()) {
                c.error("schema.type", "expected a boolean", json::pointerJoin(p, kLegacyConsole9),
                        "use console_encode and console_decode, e.g. \"console_encode\": "
                        "\"console9\"");
                return false;
            }
            json::Value rest = v;
            rest.asObject().erase(std::string(kLegacyConsole9));
            if (!shared->decodeInto(rest, out, c, p)) return false;
            if (!v.find("console_encode") && !v.find("console_decode"))
                out.setConsole9(on->asBool());
            return true;
        },
        [shared](const Project& x) {
            json::Value out = shared->encode(x);
            if (x.consoleEncode == ConsoleAlgorithm::None &&
                x.consoleDecode == ConsoleAlgorithm::None)
                out[std::string(kLegacyConsole9)] = false;
            return out;
        },
        std::move(ex));
}

template <>
const Schema<Project>& schemaOf<Project>() {
    static const Schema<Project> s = [] {
        const Project d;
        ObjectBuilder<Project> b = schema::object<Project>("project");
        b.field("name", &Project::name, str());
        dflt(b, d.name);
        b.field("title", &Project::title, str());
        dflt(b, d.title);
        b.field("author", &Project::author, str());
        dflt(b, d.author);
        b.field("notes", &Project::notes, str());
        dflt(b, d.notes);
        b.field("sample_rate", &Project::sampleRate, num().range(8000, 384000));
        dflt(b, d.sampleRate);
        b.field("ppq", &Project::ppq, intS().range(1, 32767));
        dflt(b, d.ppq);
        b.field("timebase", &Project::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("media_dir", &Project::mediaDir, str());
        dflt(b, d.mediaDir);
        b.field(
            "console_encode", &Project::consoleEncode,
            consoleAlgorithmSchema().doc("Every strip's console encode; none is linear summing"));
        dflt(b, d.consoleEncode);
        b.field("console_decode", &Project::consoleDecode,
                consoleAlgorithmSchema().doc(
                    "Every buss's and master's console decode; none is linear"));
        dflt(b, d.consoleDecode);
        b.field("pan_law", &Project::panLaw, panLawSchema());
        dflt(b, d.panLaw);
        b.field("playrate", &Project::playrate, schemaOf<Playrate>());
        dflt(b, d.playrate);
        b.field("timecode", &Project::timecode, timecodeSchema());
        dflt(b, d.timecode);
        b.field("masters", &Project::masters, ids());
        dflt(b, d.masters);
        b.field("seed", &Project::seed);
        dflt(b, d.seed);
        b.field("history_budget_bytes", &Project::historyBudgetBytes,
                schema::integerOf<std::uint64_t>().min(1));
        dflt(b, d.historyBudgetBytes);
        b.field("render", &Project::render, renderSettings());
        dflt(b, d.render);
        b.field("launch_quantize", &Project::launchQuantize, launchQuantizeSchema());
        dflt(b, d.launchQuantize);
        return legacyConsole9(b.build());
    }();
    return s;
}

template <>
const Schema<TempoPointObj>& schemaOf<TempoPointObj>() {
    static const Schema<TempoPointObj> s = [] {
        ObjectBuilder<TempoPointObj> b = schema::object<TempoPointObj>("tempo_point");
        b.field("beat", &TempoPointObj::beat, num().min(0));
        b.field("bpm", &TempoPointObj::bpm, num().range(1, 1000));
        b.field("ramp", &TempoPointObj::ramp, boolean());
        dflt(b, false);
        return b.build();
    }();
    return s;
}

template <>
const Schema<MeterObj>& schemaOf<MeterObj>() {
    static const Schema<MeterObj> s = [] {
        ObjectBuilder<MeterObj> b = schema::object<MeterObj>("meter_change");
        b.field("bar", &MeterObj::bar, intS().min(1));
        b.field("numerator", &MeterObj::numerator, intS().range(1, 64));
        b.field("denominator", &MeterObj::denominator, intS().range(1, 64));
        return b.build();
    }();
    return s;
}

Schema<TrackFreeze> trackFreezeSchema() {
    return schema::object<TrackFreeze>("track_freeze")
        .field("source", &TrackFreeze::source, idSchema())
        .field("content_frames", &TrackFreeze::contentFrames,
               schema::integer().range(1, kMaxMediaFrames))
        .field("tail_frames", &TrackFreeze::tailFrames, schema::integer().range(0, kMaxMediaFrames))
        .field("latency_frames", &TrackFreeze::latencyFrames,
               schema::integer().range(0, kMaxMediaFrames))
        .field("dependency_hash", &TrackFreeze::dependencyHash,
               str().pattern("^sha256:[0-9a-f]{64}$", "a SHA-256 dependency hash"))
        .build();
}

template <>
const Schema<Vca>& schemaOf<Vca>() {
    static const auto s = [] {
        auto b = schema::object<Vca>("vca");
        b.field("volume_db", &Vca::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, 0.0);
        b.field("mute", &Vca::mute, boolean());
        dflt(b, false);
        b.field("solo", &Vca::solo, boolean());
        dflt(b, false);
        b.field("followers", &Vca::followers, ids());
        dflt(b, std::vector<Id>{});
        b.field("learn", &Vca::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, std::vector<ControlLearn>{});
        return b.build();
    }();
    return s;
}
template <>
const Schema<TrackGroup>& schemaOf<TrackGroup>() {
    static const auto s = [] {
        const TrackGroup d;
        auto b = schema::object<TrackGroup>("track_group");
        b.field("name", &TrackGroup::name, str());
        dflt(b, d.name);
        b.field("color", &TrackGroup::color, str());
        dflt(b, d.color);
        b.field("active", &TrackGroup::active, boolean());
        dflt(b, d.active);
        b.field("members", &TrackGroup::members, ids());
        dflt(b, d.members);
        b.field(
            "links", &TrackGroup::links,
            schema::arrayOf(str().pattern("^(volume|pan|mute|solo|armed|monitor|selection|edit)$",
                                          "a track group link")));
        dflt(b, d.links);
        b.field("vca", &TrackGroup::vca, schemaOf<Vca>());
        return b.build();
    }();
    return s;
}

template <>
const Schema<Track>& schemaOf<Track>() {
    static const Schema<Track> s = [] {
        const Track d;
        auto parentSend = schema::object<ParentSend>("parent_send")
                              .field("enabled", &ParentSend::enabled, boolean())
                              .build();
        auto record =
            schema::object<RecordSettings>("record")
                .field("armed", &RecordSettings::armed, boolean())
                .field("input", &RecordSettings::input, idSchema())
                .field("midi_input", &RecordSettings::midiInput, idSchema())
                .field("monitor", &RecordSettings::monitor, schemaOf<Monitor>())
                .field("mode", &RecordSettings::mode,
                       schema::enumeration<RecordMode>({{RecordMode::Input, "input"},
                                                        {RecordMode::Input, "output"},
                                                        {RecordMode::MidiOverdub, "midi_overdub"},
                                                        {RecordMode::MidiReplace, "midi_replace"}}))
                .build();
        ObjectBuilder<Track> b = schema::object<Track>("track");
        b.field("type", &Track::type, stripTypeSchema());
        dflt(b, d.type);
        b.field("name", &Track::name, str());
        dflt(b, d.name);
        b.field("color", &Track::color, str());
        dflt(b, d.color);
        b.field("notes", &Track::notes, str());
        dflt(b, d.notes);
        b.field("parent", &Track::parent, idSchema());
        b.field("children", &Track::children, ids());
        dflt(b, d.children);
        b.field("channels", &Track::channels, intS().range(1, kMaxTrackChannels));
        dflt(b, d.channels);
        b.field("volume_db", &Track::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, d.volumeDb);
        b.field("pan", &Track::pan, num().range(-100, 100));
        dflt(b, d.pan);
        b.field("pan_mode", &Track::panMode, panModeSchema());
        dflt(b, d.panMode);
        b.field("width", &Track::width, num().range(-100, 100));
        dflt(b, d.width);
        b.field("pan_left", &Track::panLeft, num().range(-100, 100));
        dflt(b, d.panLeft);
        b.field("pan_right", &Track::panRight, num().range(-100, 100));
        dflt(b, d.panRight);
        b.field("pan_law", &Track::panLaw, panLawSchema());
        b.field("mute", &Track::mute, boolean());
        dflt(b, d.mute);
        b.field("phase_invert", &Track::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("mono", &Track::mono, boolean());
        dflt(b, d.mono);
        b.field("solo", &Track::solo,
                schema::enumeration<Solo>({{Solo::Off, "off"},
                                           {Solo::On, "on"},
                                           {Solo::InPlace, "in_place"},
                                           {Solo::Defeat, "defeat"}}));
        dflt(b, d.solo);
        b.field("parent_send", &Track::parentSend, parentSend);
        dflt(b, d.parentSend);
        b.field("hw_output", &Track::hwOutput, schema::arrayOf(intS().range(1, kMaxDeviceOutputs)));
        b.field("lane_mute", &Track::laneMute, boolean());
        dflt(b, d.laneMute);
        b.field("record", &Track::record, record);
        dflt(b, d.record);
        b.field("timebase", &Track::timebase, trackTimebaseSchema());
        dflt(b, d.timebase);
        b.field("chain", &Track::chain, ids());
        dflt(b, d.chain);
        b.field("chain_midi", &Track::chainMidi, chainMidiSchema());
        dflt(b, d.chainMidi);
        b.field("input_chain", &Track::inputChain, ids());
        dflt(b, d.inputChain);
        b.field("locked", &Track::locked, boolean());
        dflt(b, d.locked);
        b.field("hidden_tcp", &Track::hiddenTcp, boolean());
        dflt(b, d.hiddenTcp);
        b.field("hidden_mixer", &Track::hiddenMixer, boolean());
        dflt(b, d.hiddenMixer);
        b.field("freeze", &Track::freeze, trackFreezeSchema());
        b.field("folder_compact", &Track::folderCompact, intS().range(0, 2));
        dflt(b, d.folderCompact);
        b.field("learn", &Track::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

namespace {
Schema<Fade> fadeSchema() {
    return schema::object<Fade>("fade")
        .field("length", &Fade::length, num().min(0))
        .field("shape", &Fade::shape, schemaOf<FadeShape>())
        .defaultValue(FadeShape::Linear)
        .omitIfDefault()
        .field("curve", &Fade::curve, num().range(-100, 100))
        .defaultValue(0.0)
        .omitIfDefault()
        .build();
}
}  // namespace

template <>
const Schema<Item>& schemaOf<Item>() {
    static const Schema<Item> s = [] {
        const Item d;
        ObjectBuilder<Item> b = schema::object<Item>("item");
        b.field("track", &Item::track, idSchema());
        b.field("lane", &Item::lane, idSchema());
        b.field("position", &Item::position, num());
        b.field("length", &Item::length, num().min(0));
        b.field("timebase", &Item::timebase, itemTimebaseSchema());
        dflt(b, d.timebase);
        b.field("loop", &Item::loop, boolean());
        dflt(b, d.loop);
        b.field("mute", &Item::mute, boolean());
        dflt(b, d.mute);
        b.field("locked", &Item::locked, boolean());
        dflt(b, d.locked);
        b.field("gain_db", &Item::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("fade_in", &Item::fadeIn, fadeSchema());
        dflt(b, d.fadeIn);
        b.field("fade_out", &Item::fadeOut, fadeSchema());
        dflt(b, d.fadeOut);
        b.field("takes", &Item::takes, ids());
        dflt(b, d.takes);
        b.field("active_take", &Item::activeTake, idSchema());
        b.field("snap_offset", &Item::snapOffset, num());
        dflt(b, d.snapOffset);
        b.field("group", &Item::group, idSchema());
        b.field("color", &Item::color, str());
        dflt(b, d.color);
        b.field("notes", &Item::notes, str());
        dflt(b, d.notes);
        return b.build();
    }();
    return s;
}

namespace {
// A `follow` member (a clip's, schema 2.20, or a take's, 2.21).
Schema<ClipFollow> followSchema(const char* resetCode, const char* what);
Schema<StretchMarker> stretchMarkerSchema() {
    return schema::object<StretchMarker>("stretch_marker")
        .field("source_pos", &StretchMarker::sourcePos, num())
        .field("item_pos", &StretchMarker::itemPos, num())
        .field("slope", &StretchMarker::slope, num())
        .defaultValue(0.0)
        .omitIfDefault()
        .build();
}
}  // namespace

template <>
const Schema<Take>& schemaOf<Take>() {
    static const Schema<Take> s = [] {
        const Take d;
        auto marker = schema::object<TakeMarker>("take_marker")
                          .field("pos", &TakeMarker::pos, num())
                          .field("name", &TakeMarker::name, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("color", &TakeMarker::color, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .build();
        ObjectBuilder<Take> b = schema::object<Take>("take");
        b.field("name", &Take::name, str());
        dflt(b, d.name);
        b.field("source", &Take::source, idSchema());
        b.field("start_offset", &Take::startOffset, num());
        dflt(b, d.startOffset);
        b.field("playrate", &Take::playrate, num().range(0.01, 100));
        dflt(b, d.playrate);
        b.field("preserve_pitch", &Take::preservePitch, boolean());
        dflt(b, d.preservePitch);
        b.field("pitch", &Take::pitch, num().range(-48, 48));
        dflt(b, d.pitch);
        b.field("pitch_mode", &Take::pitchMode, str());
        dflt(b, d.pitchMode);
        b.field("gain_db", &Take::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("pan", &Take::pan, num().range(-100, 100));
        dflt(b, d.pan);
        b.field("phase_invert", &Take::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("channel_mode", &Take::channelMode, schemaOf<ChannelMode>());
        dflt(b, d.channelMode);
        b.field("stretch_markers", &Take::stretchMarkers,
                schema::arrayOf(stretchMarkerSchema()).maxItems(kMaxAudioMarkers));
        dflt(b, d.stretchMarkers);
        const auto hits = schema::object<Transients>("transients")
                              .field("algorithm", &Transients::algorithm, str())
                              .defaultValue(std::string("flux-v1"))
                              .field("source_hash", &Transients::sourceHash, str())
                              .field("sensitivity", &Transients::sensitivity, num().range(0, 1))
                              .defaultValue(0.5)
                              .field("positions", &Transients::positions,
                                     schema::arrayOf(num().min(0)).maxItems(kMaxAudioMarkers))
                              .build();
        b.field("transients", &Take::transients, hits);
        b.field("warp_peers", &Take::warpPeers, ids().maxItems(128));
        dflt(b, d.warpPeers);
        const auto file = schema::object<StretchedFile>("stretched_file")
                              .field("source", &StretchedFile::source, idSchema())
                              .field("offset", &StretchedFile::offset, num())
                              .defaultValue(0.0)
                              .omitIfDefault()
                              .build();
        b.field("warped_with", &Take::warpedWith, schema::arrayOf(file));
        dflt(b, d.warpedWith);
        b.field("take_markers", &Take::takeMarkers, schema::arrayOf(marker));
        dflt(b, d.takeMarkers);
        b.field("chain", &Take::chain, ids());
        dflt(b, d.chain);
        // Context and follow (2.21, ADR-0098). The values are read as written and made fit
        // after the open (fitTakeContext), so a point or a period against the rules opens
        // with a warning and never fails the file.
        b.field("context", &Take::context, schema::arrayOf(schemaOf<ContextPoint>()));
        dflt(b, d.context);
        b.field("context_period", &Take::contextPeriod, num());
        b.field("context_phase", &Take::contextPhase, num());
        dflt(b, d.contextPhase);
        b.field("follow", &Take::follow, followSchema("take.follow_reset", "take"));
        dflt(b, d.follow);
        b.field("music", &Take::music, schemaOf<MusicRecipe>());               // 2.25
        b.field("rack_capture", &Take::rackCapture, schemaOf<RackCapture>());  // 2.29
        return b.build();
    }();
    return s;
}

template <>
const Schema<MediaSource>& schemaOf<MediaSource>() {
    static const Schema<MediaSource> s = [] {
        ObjectBuilder<MediaSource> b = schema::object<MediaSource>("media");
        b.field("path", &MediaSource::path, str());
        b.field("hash", &MediaSource::hash, str());
        b.field("format", &MediaSource::format, str());
        b.field("sample_rate", &MediaSource::sampleRate, num().min(0));
        b.field("channels", &MediaSource::channels, intS().min(0));
        b.field("frames", &MediaSource::frames, schema::integer().min(0));
        b.field("recording", &MediaSource::recording, str()).defaultValue("").omitIfDefault();
        const PrintedAudio d;
        ObjectBuilder<PrintedAudio> p = schema::object<PrintedAudio>("printed_audio");
        p.field("start", &PrintedAudio::start, num());
        p.field("end", &PrintedAudio::end, num());
        p.field("from", &PrintedAudio::from, num());
        p.field("to", &PrintedAudio::to, num());
        p.field("source", &PrintedAudio::source, idSchema());
        p.field("start_offset", &PrintedAudio::startOffset, num());
        dflt(p, d.startOffset);
        p.field("playrate", &PrintedAudio::playrate, num().range(0.01, 100));
        dflt(p, d.playrate);
        p.field("preserve_pitch", &PrintedAudio::preservePitch, boolean());
        dflt(p, d.preservePitch);
        p.field("pitch", &PrintedAudio::pitch, num().range(-48, 48));
        dflt(p, d.pitch);
        p.field("pitch_mode", &PrintedAudio::pitchMode, str());
        dflt(p, d.pitchMode);
        p.field("loop", &PrintedAudio::loop, boolean());
        dflt(p, d.loop);
        p.field("fades_in", &PrintedAudio::fadesIn, boolean());
        dflt(p, d.fadesIn);
        p.field("fades_out", &PrintedAudio::fadesOut, boolean());
        dflt(p, d.fadesOut);
        p.field("gain_db", &PrintedAudio::gainDb, num());
        dflt(p, d.gainDb);
        p.field("round", &PrintedAudio::round, num());
        p.field("stretch_markers", &PrintedAudio::stretchMarkers,
                schema::arrayOf(stretchMarkerSchema()).maxItems(kMaxAudioMarkers));
        dflt(p, d.stretchMarkers);
        b.field("prints", &MediaSource::prints, schema::arrayOf(p.build()));  // 2.35
        dflt(b, std::vector<PrintedAudio>{});
        return b.build();
    }();
    return s;
}

Schema<int> oversamplingSchema() {
    const auto integer = intS();
    const std::array allowed{1, 2, 4, 8};
    auto spec = integer.jsonSchema();
    spec["enum"] = json::Value::array();
    for (const int factor : allowed) spec["enum"].asArray().push_back(factor);
    return {"oversampling",
            [integer, allowed](const json::Value& v, int& out, schema::DecodeCtx& ctx,
                               const std::string& path) {
                if (!integer.decodeInto(v, out, ctx, path)) return false;
                if (std::find(allowed.begin(), allowed.end(), out) == allowed.end()) {
                    ctx.error("fx.oversampling", "oversampling must be 1, 2, 4 or 8", path,
                              "set oversampling to one of 1, 2, 4 or 8");
                    return false;
                }
                return true;
            },
            [integer](int v) { return integer.encode(v); }, spec};
}

Schema<PinMap> pinMapSchema() {
    const PinMap d;
    auto b = schema::object<PinMap>("pin_map");
    // Past the main pair, 0 leaves a channel of the plug-in unconnected (ADR-0020).
    auto pins = schema::arrayOf(intS().range(0, kMaxTrackChannels));
    b.field("in", &PinMap::in, pins);
    dflt(b, d.in);
    b.field("out", &PinMap::out, pins);
    dflt(b, d.out);
    b.field("key", &PinMap::key, pins);
    dflt(b, d.key);
    return b.build();
}

Schema<MidiControl> midiControlSchema() {
    const MidiControl d;
    auto b = schema::object<MidiControl>("midi_control");
    b.field("kind", &MidiControl::kind,
            schema::enumeration<ControlKind>({{ControlKind::Cc, "cc"},
                                              {ControlKind::Note, "note"},
                                              {ControlKind::PitchBend, "pitch_bend"},
                                              {ControlKind::Program, "program"}}));
    b.field("channel", &MidiControl::channel, intS().range(1, 16));
    b.field("number", &MidiControl::number, intS().range(0, 127));
    dflt(b, d.number);
    b.field("device", &MidiControl::device, str());
    dflt(b, d.device);
    return b.build();
}

Schema<ControlMode> controlModeSchema() {
    return schema::enumeration<ControlMode>({{ControlMode::Absolute, "absolute"},
                                             {ControlMode::Relative1, "relative1"},
                                             {ControlMode::Relative2, "relative2"},
                                             {ControlMode::Relative3, "relative3"},
                                             {ControlMode::Toggle, "toggle"}});
}

Schema<ParamLearn> paramLearnSchema() {
    const ParamLearn d;
    auto b = schema::object<ParamLearn>("param_learn");
    b.field("param", &ParamLearn::param, str());
    controlBindingFields(b);
    b.field("when_selected", &ParamLearn::whenSelected, boolean());
    dflt(b, d.whenSelected);
    b.field("when_focused", &ParamLearn::whenFocused, boolean());
    dflt(b, d.whenFocused);
    b.field("when_visible", &ParamLearn::whenVisible, boolean());
    dflt(b, d.whenVisible);
    return b.build();
}

Schema<ControlLearn> controlLearnSchema() {
    auto b = schema::object<ControlLearn>("control_learn");
    b.field("param", &ControlLearn::param, str());
    controlBindingFields(b);
    return b.build();
}

template <>
const Schema<FxInstance>& schemaOf<FxInstance>() {
    static const Schema<FxInstance> s = [] {
        const FxInstance d;
        auto fields = schema::object<PluginRef>("plugin_ref")
                          .field("format", &PluginRef::format, str())
                          .field("id", &PluginRef::id, str())
                          .field("name", &PluginRef::name, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("vendor", &PluginRef::vendor, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("version", &PluginRef::version, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .build();
        // Rack modules up to schema 2.29 saved every plug-in as a CLAP one.
        const Schema<PluginRef> plugin(
            "plugin_ref",
            [fields](const json::Value& v, PluginRef& out, schema::DecodeCtx& ctx,
                     const std::string& path) {
                if (!fields.decodeInto(v, out, ctx, path)) return false;
                if (out.id.starts_with("vst3:")) out.format = "vst3";
                return true;
            },
            [fields](const PluginRef& ref) { return fields.encode(ref); }, fields.jsonSchema());
        ObjectBuilder<FxInstance> b = schema::object<FxInstance>("fx");
        b.field("plugin", &FxInstance::plugin, plugin);
        b.field("pins", &FxInstance::pins, pinMapSchema());
        dflt(b, d.pins);
        b.field("label", &FxInstance::label, str());
        dflt(b, d.label);
        b.field("bypass", &FxInstance::bypass, boolean());
        dflt(b, d.bypass);
        b.field("offline", &FxInstance::offline, boolean());
        dflt(b, d.offline);
        b.field("wet", &FxInstance::wet, num().range(0, 100));
        dflt(b, d.wet);
        b.field("isolation", &FxInstance::isolation, schemaOf<Isolation>());
        dflt(b, d.isolation);
        b.field("oversampling", &FxInstance::oversampling, oversamplingSchema());
        dflt(b, d.oversampling);
        b.field("parallel", &FxInstance::parallel, boolean());
        dflt(b, d.parallel);
        b.field("pdc", &FxInstance::pdc, schemaOf<PdcMode>());
        dflt(b, d.pdc);
        b.field("auto_bypass_on_silence", &FxInstance::autoBypassOnSilence, boolean());
        dflt(b, d.autoBypassOnSilence);
        b.field("midi_output", &FxInstance::midiOutput, schemaOf<MidiOutputMode>());
        dflt(b, d.midiOutput);
        b.field("patch", &FxInstance::patch, schema::anyObject());
        b.field("state", &FxInstance::state, str());
        b.field("params", &FxInstance::params, paramValuesSchema());
        dflt(b, d.params);
        b.field("displaced", &FxInstance::displaced, paramIdsSchema());
        dflt(b, d.displaced);
        b.field("learn", &FxInstance::learn, schema::arrayOf(paramLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Route>& schemaOf<Route>() {
    static const Schema<Route> s = [] {
        const Route d;
        auto end =
            schema::object<RouteEnd>("route_end")
                .field("track", &RouteEnd::track, idSchema())
                .field("fx", &RouteEnd::fx, idSchema())
                .field("hw_channels", &RouteEnd::hwChannels, schema::arrayOf(intS().range(1, 1024)))
                .field("midi_device", &RouteEnd::midiDevice, str())
                .field("module", &RouteEnd::module, idSchema())
                .build();
        auto channels =
            schema::object<ChannelMap>("channel_map")
                .field("from", &ChannelMap::from,
                       schema::arrayOf(intS().range(1, kMaxTrackChannels)))
                .field("to", &ChannelMap::to, schema::arrayOf(intS().range(1, kMaxTrackChannels)))
                .build();
        auto midiR = schema::object<MidiRouting>("midi_routing")
                         .field("from_channel", &MidiRouting::fromChannel, intS().range(0, 16))
                         .field("to_channel", &MidiRouting::toChannel, intS().range(0, 16))
                         .build();
        ObjectBuilder<Route> b = schema::object<Route>("route");
        b.field("from", &Route::from, end);
        b.field("to", &Route::to, end);
        b.field("tap", &Route::tap, schemaOf<Tap>());
        dflt(b, d.tap);
        b.field("volume_db", &Route::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, d.volumeDb);
        b.field("pan", &Route::pan, routePanSchema());
        dflt(b, d.pan);
        b.field("mute", &Route::mute, boolean());
        dflt(b, d.mute);
        b.field("phase_invert", &Route::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("mono", &Route::mono, boolean());
        dflt(b, d.mono);
        b.field("channels", &Route::channels, channels);
        dflt(b, d.channels);
        b.field("midi", &Route::midi, midiR);
        b.field("learn", &Route::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

namespace {
Schema<EnvPoint> envPointSchema() {
    return schema::object<EnvPoint>("env_point")
        .field("pos", &EnvPoint::pos, num())
        .field("value", &EnvPoint::value, num())
        .field("shape", &EnvPoint::shape, schemaOf<PointShape>())
        .defaultValue(PointShape::Linear)
        .omitIfDefault()
        .field("tension", &EnvPoint::tension, num().range(-1, 1))
        .defaultValue(0.0)
        .omitIfDefault()
        .build();
}
}  // namespace

template <>
const Schema<Envelope>& schemaOf<Envelope>() {
    static const Schema<Envelope> s = [] {
        const Envelope d;
        auto target = schema::object<EnvTarget>("env_target")
                          .field("object", &EnvTarget::object, idSchema())
                          .field("param", &EnvTarget::param, str().minLength(1))
                          .build();
        auto point = envPointSchema();
        ObjectBuilder<Envelope> b = schema::object<Envelope>("envelope");
        b.field("target", &Envelope::target, target);
        b.field("mode", &Envelope::mode, schemaOf<EnvMode>());
        dflt(b, d.mode);
        b.field("active", &Envelope::active, boolean());
        dflt(b, d.active);
        b.field("armed", &Envelope::armed, boolean());
        dflt(b, d.armed);
        b.field("visible", &Envelope::visible, boolean());
        dflt(b, d.visible);
        b.field("timebase", &Envelope::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("points", &Envelope::points, schema::arrayOf(point));
        dflt(b, d.points);
        return b.build();
    }();
    return s;
}

template <>
const Schema<AutomationItem>& schemaOf<AutomationItem>() {
    static const Schema<AutomationItem> s = [] {
        const AutomationItem d;
        ObjectBuilder<AutomationItem> b = schema::object<AutomationItem>("automation_item");
        b.field("envelope", &AutomationItem::envelope, idSchema());
        b.field("position", &AutomationItem::position, num().min(0));
        b.field("length", &AutomationItem::length, num().exclusiveMin(0));
        b.field("source_length", &AutomationItem::sourceLength, num().exclusiveMin(0));
        b.field("loop", &AutomationItem::loop, boolean());
        dflt(b, d.loop);
        b.field("pool", &AutomationItem::pool, intS().min(0));
        dflt(b, d.pool);
        b.field("points", &AutomationItem::points, schema::arrayOf(envPointSchema()));
        dflt(b, d.points);
        b.field("baseline", &AutomationItem::baseline, num());
        dflt(b, d.baseline);
        b.field("amplitude", &AutomationItem::amplitude, num());
        dflt(b, d.amplitude);
        b.field("name", &AutomationItem::name, str());
        dflt(b, d.name);
        b.field("music", &AutomationItem::music, schemaOf<MusicRecipe>());  // 2.25
        return b.build();
    }();
    return s;
}

template <>
const Schema<Scene>& schemaOf<Scene>() {
    static const Schema<Scene> s = [] {
        const Scene d;
        ObjectBuilder<Scene> b = schema::object<Scene>("scene");
        b.field("name", &Scene::name, str());
        dflt(b, d.name);
        b.field("color", &Scene::color, str());
        dflt(b, d.color);
        b.field("order", &Scene::order, intS().min(0));
        return b.build();
    }();
    return s;
}

namespace {

// A `follow` (a clip's, schema 2.20; a take's, 2.21). A name this build does not know reads
// as none with a follow_reset warning, so a file from a later build opens (the open never
// fails for a context).
Schema<ClipFollow> followSchema(const char* resetCode, const char* what) {
    return {std::string(what) + " follow",
            [resetCode](const json::Value& v, ClipFollow& out, schema::DecodeCtx& ctx,
                        const std::string& path) {
                if (!v.isString()) {
                    ctx.error("schema.type", "expected a string", path);
                    return false;
                }
                for (const auto& [value, name] : kFollowChoices)
                    if (name == v.asString()) {
                        out = value;
                        return true;
                    }
                out = ClipFollow::None;
                if (ctx.warnings)
                    ctx.warnings->push_back(
                        {resetCode,
                         "follow \"" + v.asString() + "\" is not none, key or chords: read as none",
                         path});
                return true;
            },
            [](ClipFollow v) {
                for (const auto& [value, name] : kFollowChoices)
                    if (value == v) return json::Value(std::string(name));
                return json::Value("none");
            },
            schemaOf<ClipFollow>().jsonSchema()};
}

}  // namespace

template <>
const Schema<Clip>& schemaOf<Clip>() {
    static const Schema<Clip> s = [] {
        const Clip d;
        auto loop = schema::object<ClipLoop>("clip_loop")
                        .field("on", &ClipLoop::on, boolean())
                        .field("start", &ClipLoop::start, num())
                        .defaultValue(0.0)
                        .omitIfDefault()
                        .field("length", &ClipLoop::length, num())
                        .defaultValue(0.0)
                        .omitIfDefault()
                        .build();
        ObjectBuilder<Clip> b = schema::object<Clip>("clip");
        b.field("track", &Clip::track, idSchema());
        b.field("scene", &Clip::scene, idSchema());
        b.field(
            "kind", &Clip::kind,
            schema::enumeration<ClipKind>({{ClipKind::Midi, "midi"}, {ClipKind::Audio, "audio"}}));
        b.field("takes", &Clip::takes, ids());
        dflt(b, d.takes);
        b.field("active_take", &Clip::activeTake, idSchema());
        b.field("length", &Clip::length, num());
        b.field("loop", &Clip::loop, loop);
        dflt(b, d.loop);
        b.field("mode", &Clip::mode, schemaOf<ClipMode>());
        dflt(b, d.mode);
        b.field("quantize", &Clip::quantize, launchQuantizeSchema());
        b.field("name", &Clip::name, str());
        dflt(b, d.name);
        b.field("color", &Clip::color, str());
        dflt(b, d.color);
        b.field("mute", &Clip::mute, boolean());
        dflt(b, d.mute);
        b.field("gain_db", &Clip::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("fade_in", &Clip::fadeIn, fadeSchema());
        dflt(b, d.fadeIn);
        b.field("fade_out", &Clip::fadeOut, fadeSchema());
        dflt(b, d.fadeOut);
        b.field("context", &Clip::context, schema::arrayOf(schemaOf<ContextPoint>()));
        dflt(b, d.context);
        b.field("follow", &Clip::follow, followSchema("clip.follow_reset", "clip"));
        dflt(b, d.follow);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Marker>& schemaOf<Marker>() {
    static const Schema<Marker> s = [] {
        const Marker d;
        ObjectBuilder<Marker> b = schema::object<Marker>("marker");
        b.field("pos", &Marker::pos, num());
        b.field("timebase", &Marker::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("name", &Marker::name, str());
        dflt(b, d.name);
        b.field("color", &Marker::color, str());
        dflt(b, d.color);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Region>& schemaOf<Region>() {
    static const Schema<Region> s = [] {
        const Region d;
        ObjectBuilder<Region> b = schema::object<Region>("region");
        b.field("start", &Region::start, num());
        b.field("end", &Region::end, num());
        b.field("timebase", &Region::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("name", &Region::name, str());
        dflt(b, d.name);
        b.field("color", &Region::color, str());
        dflt(b, d.color);
        b.field("section", &Region::section, boolean());
        dflt(b, d.section);
        return b.build();
    }();
    return s;
}

}  // namespace supple::model
