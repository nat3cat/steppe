// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/random_song.h"

#include <clap/clap.h>
#include <supple/audio/audio_file.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace random_song {

namespace {

// Slow waves, so that a step in what is heard is an edit's; and noise, in which every frame is
// another.
float sound(int kind, std::int64_t frame) {
    const double t = double(frame) / kRate;
    switch (kind) {
        case 0:
            return float(0.25 * std::cos(std::numbers::pi * t));
        case 1:
            return float(0.2 * std::sin(1.7 * std::numbers::pi * t) + 0.05);
        case 2:
            return float(frame % (1 << 18) + 1) / float(1 << 20);
        default:
            return float(double(Random{std::uint64_t(frame)}.next() >> 40) / (1 << 24) * 0.2 - 0.1);
    }
}

}  // namespace

// --- a song from its rows ----------------------------------------------------------------------

Stage::Stage(const std::filesystem::path& dir)
    : app_(engine_fixture::createApp(
          {
              .pluginPath = {FIXTURE_CLAP_PATH},
              .workdir = dir,
              .chainDir = dir / "chains",  // never the user's
              .presetDir = dir / "presets",
              .templateDir = dir / "templates",
              .projectTemplateDir = dir / "project-templates",
          },
          model::Project::linear())),
      bus_(registry_, *app_) {}

std::string Stage::file(std::string_view name) const {
    // "@wave<kind>-<frames>"
    const auto path = app_->mediaDir() / (std::string(name.substr(1)) + ".wav");
    if (!std::filesystem::exists(path)) {
        const auto dash = name.find('-');
        const int kind = name[dash - 1] - '0';
        const auto frames = std::stoll(std::string(name.substr(dash + 1)));
        audio::AudioData data;
        data.sampleRate = kRate;
        data.channels.assign(kind % 2 ? 2 : 1, std::vector<float>(std::size_t(frames)));
        for (std::size_t c = 0; c < data.channels.size(); ++c)
            for (std::int64_t i = 0; i < frames; ++i)
                data.channels[c][std::size_t(i)] = sound(kind, i) * (c ? 0.5f : 1.f);
        std::filesystem::create_directories(path.parent_path());
        REQUIRE(audio::writeWav(path, data, {.format = audio::SampleFormat::Float32}));
    }
    return path.string();
}

std::optional<json::Value> Stage::resolved(const json::Value& args) const {
    if (args.isString()) {
        const std::string text = args.asString();
        if (text.starts_with('@')) return json::Value(file(text));
        if (!text.starts_with('$')) return args;
        // "$name", or a port of a module: "$name:port".
        const auto port = text.find(':');
        const auto name = names_.find(text.substr(1, port - (port != text.npos)));
        if (name == names_.end()) return std::nullopt;
        return json::Value(port == text.npos ? name->second
                                             : name->second + "." + text.substr(port + 1));
    }
    if (args.isArray()) {
        auto out = json::Value::array();
        for (const auto& value : args.asArray()) {
            auto as = resolved(value);
            if (!as) return std::nullopt;
            out.asArray().push_back(std::move(*as));
        }
        return out;
    }
    if (!args.isObject()) return args;
    auto out = json::Value::object();
    for (const auto& [key, value] : args.asObject()) {
        auto as = resolved(value);
        if (!as) return std::nullopt;
        out[key] = std::move(*as);
    }
    return out;
}

void Stage::bind(const std::string& as, const json::Value& result) {
    if (result.isString()) names_[as] = result.asString();
    if (result.isObject())
        for (const auto& [key, value] : result.asObject()) bind(as + "." + key, value);
    if (result.isArray())
        for (std::size_t i = 0; i < result.asArray().size(); ++i)
            bind(as + "." + std::to_string(i), result.asArray()[i]);
}

json::Value Stage::midi(const json::Value& args) {
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = std::int64_t(args.find("source")->asDouble() * 960);
    const auto channel = std::uint8_t(args.find("channel")->asInt());
    for (const auto& note : args.find("notes")->asArray()) {
        const auto& n = note.asArray();
        source.sequence.notes.push_back({n[0].asInt(), n[1].asInt(), channel,
                                         std::uint8_t(n[2].asInt()), std::uint8_t(n[3].asInt()),
                                         0});
    }
    for (const auto& control : args.find("controls")->asArray()) {
        const auto& c = control.asArray();
        source.sequence.controls.push_back({c[0].asInt(), midi::ControlKind(c[1].asInt()), channel,
                                            std::uint8_t(c[2].asInt()),
                                            std::int32_t(c[3].asInt())});
    }
    source.sequence.canonicalize();
    auto& txn = app_->txn();
    const Id made = txn.create(source);
    const auto number = [&](const char* key, double otherwise) {
        const auto* value = args.find(key);
        return value ? value->asDouble() : otherwise;
    };
    if (args.find("item") || args.find("clip")) {
        const auto take = [&] {
            if (const auto* item = txn.get<model::Item>(id(args, "item"))) return *item->activeTake;
            return *txn.get<model::Clip>(id(args, "clip"))->activeTake;
        }();
        txn.modify<model::Take>(take, [&](model::Take& t) { t.source = made; });
        return json::Value::object();
    }
    model::Take take;
    take.source = made;
    take.startOffset = number("offset", 0);
    const Id taken = txn.create(take);
    auto out = json::Value::object({{"take", taken.str()}});
    if (args.find("scene")) {
        model::Clip clip;
        clip.track = id(args, "track");
        clip.scene = id(args, "scene");
        clip.length = number("length", 4);
        clip.takes = {taken};
        clip.activeTake = taken;
        out["clip"] = txn.create(clip).str();
        return out;
    }
    model::Item item;
    item.track = id(args, "track");
    item.position = number("position", 0);
    item.length = number("length", 4);
    item.loop = args.find("loop") != nullptr;
    item.takes = {taken};
    item.activeTake = taken;
    out["item"] = txn.create(item).str();
    return out;
}

void Stage::onChannel(Id item, std::uint8_t channel) {
    auto& txn = app_->txn();
    const Id take = *txn.get<model::Item>(item)->activeTake;
    const auto played = txn.get<model::Take>(take)->source;
    const auto* source = played ? txn.get<model::MidiSource>(*played) : nullptr;
    if (!source) return;
    auto moved = *source;
    for (auto& note : moved.sequence.notes) note.channel = channel;
    for (auto& control : moved.sequence.controls) control.channel = channel;
    moved.sequence.canonicalize();
    const Id made = txn.create(moved);
    txn.modify<model::Take>(take, [&](model::Take& t) { t.source = made; });
}

std::optional<json::Value> Stage::own(const Row& row, const json::Value& args) {
    if (row.name == "item.move" && args.find("channel")) {
        auto move = args;
        move.asObject().erase("channel");
        auto txn = app_->beginTransaction(kOrigin, row.name);
        REQUIRE(txn);
        const auto ran = bus_.execute({row.name, move, kOrigin});
        if (ran) onChannel(id(args, "item"), std::uint8_t(args.find("channel")->asInt()));
        REQUIRE(app_->commitTransaction(*txn));
        return json::Value::object();
    }
    const bool notes = row.name == "midi.item" || row.name == "midi.clip" || row.name == "notes";
    if (!notes && row.name != "edge") return std::nullopt;
    auto txn = app_->beginTransaction(kOrigin, row.name);
    REQUIRE(txn);
    auto result = json::Value::object();
    const auto gone = [&]<class T>(const char* key, std::type_identity<T>) {
        return args.find(key) && !app_->txn().get<T>(id(args, key));
    };
    if (gone("item", std::type_identity<model::Item>{}) ||
        gone("clip", std::type_identity<model::Clip>{}) ||
        gone("track", std::type_identity<model::Track>{}) ||
        gone("scene", std::type_identity<model::Scene>{}) ||
        gone("fx", std::type_identity<model::FxInstance>{})) {
        REQUIRE(app_->commitTransaction(*txn));
        return result;
    }
    if (notes) {
        result = midi(args);
    } else {
        std::vector<std::uint8_t> state;
        for (const auto& byte : args.find("state")->asArray())
            state.push_back(std::uint8_t(byte.asInt()));
        const auto hash = "sha256:" + sha256Hex(state);
        app_->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
        app_->txn().modify<model::FxInstance>(id(args, "fx"), [&](auto& f) { f.state = hash; });
    }
    const auto committed = app_->commitTransaction(*txn);
    if (!committed) return json::Value::object();
    return result;
}

Song Stage::build(const Rows& rows) {
    Song song;
    bool begun = false;
    const auto begin = [&] {
        if (!begun) song.heads.push_back(app_->head());
        begun = true;
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        if (row.at >= 0) begin();
        auto args = resolved(row.args);
        if (!args) {  // what it names was refused itself
            song.refused[row.name] = "names nothing";
            continue;
        }
        // The plug-in of a rack's module, by the module.
        if (const auto* fx = std::as_const(*args).find("fx"); fx && fx->isString())
            if (const auto of = Id::parse(fx->asString()); of && of->kind == model::Kind::Module) {
                const auto* module = app_->head().modules.find(*of);
                if (!module || !module->fx) continue;
                (*args)["fx"] = module->fx->str();
            }
        Action action{.at = row.at, .row = i};
        const auto act = [&](Action::Do what) {
            action.what = what;
            song.actions.push_back(action);
            ++song.done;
        };
        const auto number = [&](const char* key) { return args->find(key)->asDouble(); };
        if (row.name == "play") {
            act(Action::Do::Play);
        } else if (row.name == "stop") {
            act(Action::Do::Stop);
        } else if (row.name == "seek") {
            action.from = number("seconds");
            act(Action::Do::Seek);
        } else if (row.name == "loop") {
            action.from = number("start");
            action.to = number("end");
            action.on = args->find("on")->asBool();
            act(Action::Do::Loop);
        } else if (row.name == "key") {
            for (std::size_t k = 0; k < 3; ++k)
                action.key[k] = int(args->find("bytes")->asArray()[k].asInt());
            act(Action::Do::Key);
        } else if (row.name == "launch") {
            action.launch.track = id(*args, "track");
            if (args->find("clip"))
                action.launch.clip = id(*args, "clip");
            else
                action.launch.action = args->find("stop") ? LaunchLogEntry::Action::Stop
                                                          : LaunchLogEntry::Action::Arrangement;
            action.quantize =
                args->find("beat") ? model::LaunchQuantize::Beat : model::LaunchQuantize::None;
            act(Action::Do::Launch);
        } else {
            const auto before = app_->head().version;
            if (auto result = own(row, *args)) {
                if (!row.as.empty()) bind(row.as, *result);
            } else {
                auto ran = bus_.execute({row.name, *args, kOrigin});
                if (!ran) {
                    song.refused[row.name + " " + ran.error().code] = ran.error().message;
                    continue;
                }
                if (!row.as.empty()) bind(row.as, *ran);
            }
            ++song.done;
            const auto text = json::writeCompact(row.args);
            song.rings |= row.name == "edge" && text.find("[21,") != text.npos;
            song.runs |= row.name == "edge" && text.find("[26,") != text.npos;
            song.noise |= text.find("@wave3") != text.npos;
            if (!begun || app_->head().version == before) continue;
            song.heads.push_back(app_->head());
            action.head = song.heads.size() - 1;
            act(Action::Do::Load);
        }
    }
    begin();
    song.dir = app_->projectDir();
    return song;
}

// --- random rows -------------------------------------------------------------------------------

std::string Writer::add(const char* prefix, std::string name, Args args) {
    std::string as = prefix + std::to_string(made_++);
    rows_.push_back({at_, std::move(name), std::move(args), as});
    return "$" + as;
}

double Writer::place(double end) {
    if (r.one(3)) return std::floor(r.unit() * end * 1000) / 1000;
    return double(r.pick(std::size_t(std::max(1., end * 4)))) / 4;
}

// No note is longer than half a beat: after that, what an edit was made in is over.
json::Value Writer::notes(double beats) {
    auto out = json::Value::array();
    const auto count = r.from(1, 7);
    for (std::int64_t i = 0; i < count; ++i) {
        auto note = json::Value::array();
        note.asArray() = {std::int64_t(place(beats) * 960),
                          r.one(6) ? r.from(1, 12) : r.from(40, 480),
                          48 + i * 2 + std::int64_t(r.pick(2)), r.from(20, 127)};
        out.asArray().push_back(std::move(note));
    }
    return out;
}

// Those that go back to rest where nothing sets them, but for the rare one of the others.
json::Value Writer::controls(double beats) {
    auto out = json::Value::array();
    if (r.one(3)) return out;
    using Kind = midi::ControlKind;
    const auto count = r.from(1, 6);
    for (std::int64_t i = 0; i < count; ++i) {
        const auto tick = std::int64_t(place(beats) * 960);
        auto control = json::Value::array();
        const auto put = [&](Kind kind, int number, std::int64_t value) {
            control.asArray() = {tick, int(kind), number, value};
        };
        switch (r.pick(7)) {
            case 0:
                put(Kind::CC, 64, r.one(2) ? 127 : 0);
                break;
            case 1:
                put(Kind::CC, 66, r.one(2) ? 127 : 0);
                break;
            case 2:
                put(Kind::CC, 67, r.one(2) ? 127 : 0);
                break;
            case 3:
                put(Kind::CC, 1, r.from(0, 127));
                break;
            case 4:
                put(Kind::PitchBend, 0, r.from(-8192, 8191));
                break;
            case 5:
                put(Kind::ChannelPressure, 0, r.from(0, 127));
                break;
            default:
                put(Kind::PolyPressure, int(48 + 2 * r.pick(5)), r.from(0, 127));
        }
        out.asArray().push_back(std::move(control));
    }
    return out;
}

json::Value Writer::points(double low, double high, bool switched) {
    auto out = json::Value::array();
    double beat = 0;
    for (std::int64_t i = r.from(1, 5); i > 0; --i, beat += 0.05 + 2 * r.unit()) {
        auto point = json::Value::object({{"beat", beat}});
        if (switched)
            point["value"] = r.one(2);
        else
            point["value"] = std::round((low + (high - low) * r.unit()) * 10) / 10;
        if (r.one(3)) point["shape"] = "square";
        out.asArray().push_back(std::move(point));
    }
    return out;
}

// Each track has a channel of its own: whose controller an instrument has that two tracks play on
// one is what came last, and an edit doesn't know what that was. An item that goes to another track
// takes its channel.
std::int64_t Writer::channel(const std::string& track) const {
    return (std::ranges::find(tracks_, track) - tracks_.begin()) % 16;
}

void Writer::midiItem(const std::string& track) {
    auto args = json::Value::object({{"track", track}, {"channel", channel(track)}});
    const double source = r.one(3) ? 1 + double(r.pick(3)) / 2 : 4;
    args["source"] = source;
    args["position"] = place(5);
    args["length"] = r.one(3) ? 0.2 + place(3) : double(1 + r.pick(6));
    if (r.one(3)) args["offset"] = place(source);
    if (r.one(3)) args["loop"] = true;
    args["notes"] = notes(source);
    args["controls"] = controls(source);
    const auto item = add("i", "midi.item", args);
    items_.push_back(item + ".item");
    takes_.push_back(item + ".take");
    midiItems_.push_back({item + ".item", channel(track)});
    if (style.takeEffects && r.one(3)) {
        const std::string take = item + ".take";
        if (r.one(3)) effect("take", take);
        fx_.push_back(
            add("f", "fx.add", {{"take", take}, {"plugin", "com.suppleaudio.test.midi-state"}}) +
            ".fx");
        if (r.one(2)) effect("take", take);
    }
}

void Writer::audioItem(const std::string& track) {
    auto args = json::Value::object({{"track", track}});
    args["position"] = place(5);
    args["length"] = r.one(3) ? 0.2 + place(3) : double(1 + r.pick(6));
    const bool looped = r.one(4);
    args["audio_file"] = "@wave" + std::to_string(r.pick(4)) + "-" +
                         std::to_string(looped ? 6000 + r.pick(20000) : 240000);
    const auto item = add("i", "item.add", args);
    items_.push_back(item + ".item");
    takes_.push_back(item + ".take");
    auto set = json::Value::object({{"item", item + ".item"}});
    if (looped) set["loop"] = true;
    if (r.one(3)) set["fade_in"] = 0.3 * r.unit();
    if (r.one(3)) set["fade_out"] = 0.3 * r.unit();
    if (r.one(4)) set["gain_db"] = -double(r.pick(12));
    if (set.asObject().size() > 1) row("item.set", set);
    if (style.stretched && r.one(4)) {
        auto take = json::Value::object({{"take", item + ".take"}, {"playrate", 0.5 + r.unit()}});
        take["preserve_pitch"] = r.one(3);
        row("take.set", take);
    }
    if (r.one(4)) row("take.set", {{"take", item + ".take"}, {"start_offset", r.unit()}});
    if (style.takeEffects && r.one(3)) effect("take", item + ".take");
}

void Writer::effect(const char* on, const std::string& owner) {
    auto args = json::Value::object({{on, owner}});
    const auto kind = r.pick(style.resting ? 7 : 4);
    if (kind == 3 && style.keyed && on == std::string_view("track")) {
        args["plugin"] = "com.suppleaudio.test.keymix";
        const auto fx = add("f", "fx.add", args) + ".fx";
        fx_.push_back(fx);
        keyed_.push_back(fx);
        return;
    }
    if (kind <= 2) {
        args["plugin"] = "com.suppleaudio.test.gain";
        auto params = json::Value::object({{"gain", -double(r.pick(9))}});
        if (r.one(2)) params["latency"] = "short";
        args["patch"] = json::Value::object(
            {{"schema", "supple.test-gain-patch/1.0"}, {"params", std::move(params)}});
        const auto fx = add("f", "fx.add", args) + ".fx";
        fx_.push_back(fx);
        gains_.push_back(fx);
        if (r.one(6)) row("fx.set", {{"fx", fx}, {"oversampling", r.one(2) ? 2 : 4}});
        return;
    }
    // A delay of any length that it reports, or an effect that may rest.
    args["plugin"] = "com.suppleaudio.test.edge";
    const auto fx = add("f", "fx.add", args) + ".fx";
    fx_.push_back(fx);
    echoes_.push_back(fx);
    auto state = json::Value::array();
    if (kind <= 3) {
        const auto latency = r.one(2) ? r.from(1, 40) : r.from(1, 1500);
        state.asArray() = {49, latency % 256, latency / 256, 0};
    } else if (kind == 6) {
        state.asArray() = {26, CLAP_PROCESS_CONTINUE, 0, 0};
    } else {
        // What it plays while it rests is what it would play if it didn't.
        state.asArray() = {21, r.from(0, 255), r.from(0, 3), 0};
    }
    row("edge", {{"fx", fx}, {"state", state}});
    if (kind > 3) row("fx.set", {{"fx", fx}, {"auto_bypass_on_silence", true}});
}

void Writer::track() {
    const auto track =
        add("t", "track.add", json::Value::object({{"name", "T" + std::to_string(made_)}})) +
        ".track";
    tracks_.push_back(track);
    const bool synth = style.midi && (!style.audio || r.one(2));
    if (synth) {
        synths_.push_back(track);
        fx_.push_back(
            add("f", "fx.add", {{"track", track}, {"plugin", "com.suppleaudio.test.midi-state"}}) +
            ".fx");
        for (auto n = r.from(1, 2); n > 0; --n) midiItem(track);
    }
    if (style.audio && (!synth || r.one(3)))
        for (auto n = r.from(1, 3); n > 0; --n) audioItem(track);
    if (style.effects)
        for (auto n = r.pick(3); n > 0; --n) effect("track", track);
    if (r.one(3)) row("track.set", {{"track", track}, {"volume_db", -double(r.pick(12))}});
    if (r.one(4)) row("track.set", {{"track", track}, {"pan", double(r.from(-100, 100))}});
    if (style.clips)
        for (auto n = r.pick(3); n > 0; --n) clip(track);
}

// What sends play into, and what other tracks may be moved under.
void Writer::buss() {
    const auto buss = add("b", "track.add", {{"name", "B"}, {"type", "buss"}}) + ".track";
    busses_.push_back(buss);
    tracks_.push_back(buss);
    if (style.effects)
        for (auto n = r.pick(3); n > 0; --n) effect("track", buss);
}

void Writer::clip(const std::string& track) {
    if (scenes_.size() < 2)
        scenes_.push_back(add("s", "scene.add", json::Value::object({{"name", "S"}})) + ".id");
    auto args = json::Value::object({{"track", track}, {"scene", r.of(scenes_)}});
    std::string clip;
    if (style.midi && (!style.audio || r.one(2))) {
        const double length = r.one(3) ? 0.5 + place(2) : double(1 + r.pick(3));
        args["length"] = length;
        args["source"] = length;
        args["channel"] = channel(track);
        args["notes"] = notes(length);
        args["controls"] = controls(length);
        clip = add("c", "midi.clip", args);
        if (r.one(3) || std::ranges::count(synths_, track) == 0)
            fx_.push_back(
                add("f", "fx.add",
                    {{"take", clip + ".take"}, {"plugin", "com.suppleaudio.test.midi-state"}}) +
                ".fx");
    } else {
        args["audio_file"] =
            "@wave" + std::to_string(r.pick(4)) + "-" + std::to_string(20000 + r.pick(60000));
        clip = add("c", "clip.add", args);
        if (r.one(3)) effect("take", clip + ".take");
    }
    clips_.push_back(clip + ".clip");
    launchable_.push_back({track, clip + ".clip"});
    if (r.one(4)) row("clip.set", {{"clip", clip + ".clip"}, {"mode", "once"}});
}

void Writer::send() {
    const auto from = r.of(tracks_);
    auto args = json::Value::object({{"from", from}});
    const bool midi = style.midi && !synths_.empty() && r.one(2);
    if (midi) {
        args["to"] = r.of(synths_);
        args["midi"] = json::Value::object();
    } else if (!keyed_.empty() && r.one(2)) {
        args["fx"] = r.of(keyed_);
    } else {
        if (busses_.empty() || r.one(4)) buss();
        args["to"] = r.of(busses_);
        args["volume_db"] = -double(r.pick(12));
    }
    const char* taps[] = {"post_fader", "pre_fader", "pre_fx"};
    if (r.one(2)) args["tap"] = taps[r.pick(3)];
    if (r.one(4)) args["mute"] = true;
    sends_.push_back(add("d", "route.add", args) + ".id");
}

void Writer::envelope() {
    auto args = json::Value::object();
    switch (r.pick(7)) {
        case 6: {
            if (takes_.empty()) return;
            args["take"] = r.of(takes_);
            const char* params[] = {"volume", "pan", "mute"};
            const auto param = r.pick(3);
            args["param"] = params[param];
            args["points"] = param ? points(-100, 100, param == 2) : points(-30, 0);
            break;
        }
        case 0:
            args["track"] = r.one(4) ? std::string("tr_0") : r.of(tracks_);
            args["param"] = "volume";
            args["points"] = points(-30, 0);
            break;
        case 1:
            args["track"] = r.of(tracks_);
            args["param"] = r.one(2) ? "pan" : "mute";
            args["points"] = points(-100, 100, args["param"].asString() == "mute");
            break;
        case 2:
            if (gains_.empty()) return;
            args["fx"] = r.of(gains_);
            args["param"] = "gain";
            args["points"] = points(-20, -6);
            break;
        case 3: {
            if (fx_.empty()) return;
            args["fx"] = r.of(fx_);
            const bool wet = r.one(2);
            args["param"] = wet ? "host.wet" : "host.bypass";
            args["points"] = points(0, 100, !wet);
            break;
        }
        default: {
            if (sends_.empty()) return;
            args["route"] = r.of(sends_);
            const bool mute = r.one(2);
            args["param"] = mute ? "mute" : "volume";
            args["points"] = points(-30, 0, mute);
        }
    }
    envelopes_.push_back(add("e", "env.add", args) + ".env");
}

void Writer::rack() {
    // On a track of its own, which one of the others may feed.
    const auto rack = add("r", "rack.add", json::Value::object({{"name", "Rack"}}));
    tracks_.push_back(rack + ".track");
    racks_.push_back(rack + ".rack");
    auto modules = json::Value::object();
    auto cables = json::Value::array();
    const auto cable = [&](std::string from, std::string to) {
        auto ends = json::Value::array();
        ends.asArray() = {json::Value(std::move(from)), json::Value(std::move(to))};
        cables.asArray().push_back(std::move(ends));
    };
    const bool notes = !synths_.empty() && r.one(2);
    if (notes) {
        // One voice for each note, which are the same whichever notes were there before.
        modules["notes"] = json::Value::object(
            {{"type", "notes"},
             {"source", json::Value::object({{"track", r.of(synths_)}})},
             {"params", json::Value::object({{"mode", "reset"}, {"voices", 16}})}});
        if (r.one(2)) {
            modules["player"] = json::Value::object({{"type", "notes-out"}});
            cable("notes.pitch", "player.pitch");
            cable("notes.gate", "player.gate");
            cable("notes.velocity", "player.velocity");
        } else {
            modules["synth"] = json::Value::object({{"plugin", "com.suppleaudio.test.midi-state"}});
            cable("notes.pitch", "synth.pitch");
            cable("notes.gate", "synth.gate");
            cable("notes.velocity", "synth.velocity");
            cable("synth.out_l", rack + ".out:l");
        }
    } else {
        modules["in"] = json::Value::object({{"type", "in"}});
        modules["gain"] = json::Value::object({{"plugin", "com.suppleaudio.test.gain"}});
        modules["echo"] = json::Value::object({{"plugin", "com.suppleaudio.test.edge"}});
        cable("in.l", "gain.in_l");
        cable("in.r", "gain.in_r");
        cable("gain.out_l", "echo.in_l");
        // One side comes later than the other.
        modules["align"] = json::Value::object({{"type", "align"}});
        cable("gain.out_l", "align.in_1");
        cable(r.one(2) ? "in.r" : "echo.out_l", "align.in_2");
        cable("align.out_1", rack + ".out:l");
        cable("align.out_2", rack + ".out:r");
    }
    const bool moved = r.one(2);
    if (moved) {
        modules["clock"] = json::Value::object({{"type", "transport"}});
        modules["mod"] = json::Value::object({{"type", "mod-out"}});
        cable(r.one(2) ? "clock.beat_phase" : "clock.playing", "mod.in_1");
        if (notes) cable("notes.velocity", "mod.in_2");
    }
    const auto patch = add("p", "rack.patch",
                           {{"rack", rack + ".rack"}, {"modules", modules}, {"cables", cables}});
    if (!notes) {
        const auto gain = patch + ".modules.gain", echo = patch + ".modules.echo";
        const auto settings = json::Value::object(
            {{"gain", -double(6 + r.pick(9))}, {"latency", r.one(2) ? "short" : "none"}});
        row("fx.patch.merge",
            {{"fx", gain}, {"patch", json::Value::object({{"params", settings}})}});
        auto state = json::Value::array();
        if (style.resting && r.one(2))
            state.asArray() = {21, r.from(0, 255), r.from(0, 3), 0};
        else
            state.asArray() = {49, r.from(1, 255), r.one(3) ? r.from(0, 5) : 0, 0};
        row("edge", {{"fx", echo}, {"state", state}});
        // What it plays comes back to it.
        if (r.one(3))
            row("cable.add",
                {{"from", gain + ":out_l"}, {"to", gain + (r.one(2) ? ":in_l" : ":in_r")}});
        rackGains_.push_back(gain);
        gains_.push_back(gain);
        fx_.push_back(echo);
        echoes_.push_back(echo);
    }
    if (notes) rackNotes_.push_back(patch + ".modules.notes");
    if (notes && modules.find("player")) {
        // What it plays is another track's instrument.
        const auto heard =
            add("t", "track.add", json::Value::object({{"name", "Heard"}})) + ".track";
        tracks_.push_back(heard);
        fx_.push_back(
            add("f", "fx.add", {{"track", heard}, {"plugin", "com.suppleaudio.test.midi-state"}}) +
            ".fx");
        row("route.add", {{"from", json::Value::object({{"module", patch + ".modules.player"}})},
                          {"to", heard},
                          {"midi", json::Value::object()}});
    }
    if (!notes)
        sends_.push_back(add("d", "route.add",
                             {{"from", r.of(tracks_)},
                              {"to", json::Value::object({{"module", patch + ".modules.in"}})}}) +
                         ".id");
    if (moved) {
        auto args = json::Value::object();
        args["source"] = json::Value::object(
            {{"module", patch + ".modules.mod"}, {"input", notes && r.one(2) ? "in_2" : "in_1"}});
        if (!gains_.empty() && r.one(2)) {
            args["target"] = json::Value::object({{"fx", r.of(gains_)}, {"param", "gain"}});
            args["depth"] = 0.25;
        } else {
            args["target"] = json::Value::object({{"track", r.of(tracks_)}, {"param", "volume"}});
            args["depth"] = -6;
        }
        modulations_.push_back(add("m", "modulation.add", args) + ".modulation");
    }
}

void Writer::edit() {
    const auto item = [&]() -> const std::string* {
        return items_.empty() ? nullptr : &r.of(items_);
    };
    const auto fx = [&]() -> const std::string* { return fx_.empty() ? nullptr : &r.of(fx_); };
    switch (r.pick(50)) {
        case 0:
        case 1:
            if (const auto* it = item()) {
                auto args = json::Value::object({{"item", *it}, {"position", place(5)}});
                if (r.one(4)) {
                    const auto& track = r.of(tracks_);
                    args["track"] = track;
                    args["channel"] = channel(track);
                    for (auto& [moved, on] : midiItems_)
                        if (moved == *it) on = channel(track);
                }
                row("item.move", args);
            }
            break;
        case 2:
        case 3:
            if (const auto* it = item())
                items_.push_back(add("i", "item.split", {{"item", *it}, {"at", place(6)}}) +
                                 ".right");
            break;
        case 4:
            if (const auto* it = item()) row("item.set", {{"item", *it}, {"mute", !r.one(3)}});
            break;
        case 5:
            if (const auto* it = item())
                row("item.set", {{"item", *it}, {"gain_db", -double(r.pick(15))}});
            break;
        case 6:
            if (const auto* it = item())
                row("item.set", {{"item", *it}, {"length", 0.2 + place(5)}});
            break;
        case 7:
            if (const auto* it = item())
                row("item.set",
                    {{"item", *it}, {r.one(2) ? "fade_in" : "fade_out", 0.4 * r.unit()}});
            break;
        case 8:
            if (const auto* it = item()) row("item.remove", json::Value::object({{"item", *it}}));
            break;
        case 9:
            if (const auto* it = item())
                items_.push_back(add("i", "item.duplicate", {{"item", *it}, {"to", place(5)}}) +
                                 ".item");
            break;
        case 10:
        case 11:
        case 12:
            if (!midiItems_.empty()) {
                const auto& [it, on] = r.of(midiItems_);
                row("notes", {{"item", it},
                              {"channel", on},
                              {"source", 4},
                              {"notes", notes(4)},
                              {"controls", controls(4)}});
            }
            break;
        case 13:
            if (style.midi && !synths_.empty())
                midiItem(r.of(synths_));
            else
                audioItem(r.of(tracks_));
            break;
        case 14:
            if (style.audio) audioItem(r.of(tracks_));
            break;
        case 15:
        case 16:
            if (style.effects) effect("track", r.of(tracks_));
            break;
        case 17:
            if (const auto* f = fx()) row("fx.remove", json::Value::object({{"fx", *f}}));
            break;
        case 18:
            if (const auto* f = fx()) row("fx.set", {{"fx", *f}, {"bypass", !r.one(3)}});
            break;
        case 19:
            if (const auto* f = fx()) row("fx.set", {{"fx", *f}, {"wet", double(r.pick(5) * 25)}});
            break;
        case 20:
            if (const auto* f = fx()) {
                auto args = json::Value::object({{"fx", *f}});
                if (r.one(2))
                    args["parallel"] = r.one(2);
                else
                    args["oversampling"] = r.one(2) ? 2 : 1;
                row("fx.set", args);
            }
            break;
        case 21:
            if (!gains_.empty()) {
                auto params = json::Value::object();
                const auto& gain = r.of(gains_);
                const bool inside = std::ranges::count(rackGains_, gain) != 0;
                if (r.one(2))
                    params["latency"] = r.one(2) ? "short" : "none";
                else  // less than what comes back to it in a rack
                    params["gain"] = -double((inside ? 6 : 0) + r.pick(12));
                row("fx.patch.merge",
                    {{"fx", gain}, {"patch", json::Value::object({{"params", params}})}});
            }
            break;
        case 22:
        case 23:
            if (style.sends) send();
            break;
        case 24:
            if (!sends_.empty()) {
                if (r.one(2))
                    row("route.remove", json::Value::object({{"route", r.of(sends_)}}));
                else
                    row("route.set", {{"route", r.of(sends_)}, {"mute", r.one(2)}});
            }
            break;
        case 25:
            if (style.envelopes) envelope();
            break;
        case 26:
            if (!envelopes_.empty())
                row("env.remove", json::Value::object({{"env", r.of(envelopes_)}}));
            break;
        case 27:
            row("track.set", {{"track", r.of(tracks_)}, {"mute", !r.one(3)}});
            break;
        case 28:
            if (r.one(2))
                row("track.set", {{"track", r.of(tracks_)}, {"volume_db", -double(r.pick(12))}});
            else
                row("track.set", {{"track", r.of(tracks_)}, {"solo", r.one(2) ? "on" : "off"}});
            break;
        case 29:
            if (r.one(3)) {
                row("track.remove", json::Value::object({{"track", r.of(tracks_)}}));
            } else {
                track();
            }
            break;
        case 30:
            if (style.tempo) {
                auto points = json::Value::array();
                points.asArray() = {json::Value::object(
                    {{"beat", 0}, {"bpm", double(r.from(95, 170))}, {"ramp", r.one(2)}})};
                if (r.one(2))
                    points.asArray().push_back(
                        json::Value::object({{"beat", 3}, {"bpm", double(r.from(95, 170))}}));
                row("tempo.set", json::Value::object({{"points", points}}));
            }
            break;
        case 31:
            if (style.frozen)
                row(r.one(3) ? "track.unfreeze" : "track.freeze",
                    json::Value::object({{"track", r.of(tracks_)}}));
            break;
        case 32:
            if (style.playrate == 3)
                row("transport.playrate.set", {{"rate", std::round((0.5 + r.unit()) * 100) / 100},
                                               {"preserve_pitch", r.one(2)}});
            break;
        case 34:
            if (!takes_.empty()) {
                auto args = json::Value::object({{"take", r.of(takes_)}});
                switch (r.pick(4)) {
                    case 0:
                        args["gain_db"] = -double(r.pick(12));
                        break;
                    case 1:
                        args["pan"] = double(r.from(-100, 100));
                        break;
                    case 2:
                        args["channel_mode"] = r.one(2) ? "reverse_stereo" : "mono_mix";
                        break;
                    default:
                        args["start_offset"] = r.unit();
                }
                row("take.set", args);
            }
            break;
        case 35:
            if (!sends_.empty()) {
                auto args = json::Value::object({{"route", r.of(sends_)}});
                const char* taps[] = {"post_fader", "pre_fader", "pre_fx"};
                if (r.one(2))
                    args["tap"] = taps[r.pick(3)];
                else
                    args["volume_db"] = -double(r.pick(12));
                row("route.set", args);
            }
            break;
        case 36:
            if (const auto* f = fx()) {
                auto args = json::Value::object({{"fx", *f}});
                if (r.one(2))
                    args["index"] = std::int64_t(r.pick(3));
                else  // to another track or the master: another executor may play it from then on
                    args["track"] = r.one(5) ? std::string("tr_0") : r.of(tracks_);
                row("fx.move", args);
            }
            break;
        case 37:
        case 38:
            // Who plays it changes: the renderer or the device's callback.
            if (!synths_.empty()) arm(r.of(synths_));
            break;
        case 39:
            if (const auto* it = item()) row("item.apply-fx", json::Value::object({{"item", *it}}));
            break;
        case 40:
            if (!rackGains_.empty()) {
                const auto& gain = r.of(rackGains_);
                if (r.one(3)) {
                    row(r.one(2) ? "cable.add" : "cable.remove",
                        {{"from", gain + ":out_l"}, {"to", gain + (r.one(2) ? ":in_l" : ":in_r")}});
                    break;
                }
            }
            break;
        case 48:
            // Another latency, or none.
            if (!echoes_.empty()) {
                auto state = json::Value::array();
                state.asArray() = {49, r.from(0, 255), r.one(2) ? r.from(0, 5) : 0, 0};
                row("edge", {{"fx", r.of(echoes_)}, {"state", state}});
            }
            break;
        case 41:
            if (!rackNotes_.empty() && !synths_.empty())
                row("module.set", {{"module", r.of(rackNotes_)},
                                   {"source", json::Value::object({{"track", r.of(synths_)}})}});
            break;
        case 42:
            if (!modulations_.empty()) {
                const auto& route = r.of(modulations_);
                if (r.one(3))
                    row("modulation.remove", json::Value::object({{"modulation", route}}));
                else
                    row("modulation.set", {{"modulation", route}, {"enabled", !r.one(3)}});
            }
            break;
        case 43:
            if (!envelopes_.empty())
                row("env.points.set", {{"env", r.of(envelopes_)}, {"points", points(-20, 0)}});
            break;
        case 44:
            if (!clips_.empty()) {
                auto args = json::Value::object({{"clip", r.of(clips_)}});
                switch (r.pick(4)) {
                    case 0:
                        args["gain_db"] = -double(r.pick(12));
                        break;
                    case 1:
                        args["length"] = 0.25 + place(3);
                        break;
                    case 2:
                        args["mute"] = r.one(2);
                        break;
                    default:
                        args["mode"] = r.one(2) ? "once" : "loop";
                }
                row("clip.set", args);
            }
            break;
        case 45:
            // A folder: what is in it is heard through it.
            if (busses_.empty())
                buss();
            else
                row("track.move", {{"track", r.of(tracks_)}, {"parent", r.of(busses_)}});
            break;
        case 46:
            if (!vcas_.empty()) {
                auto args = json::Value::object({{"group", r.of(vcas_)}});
                if (r.one(2))
                    args["volume_db"] = -double(r.pick(12));
                else
                    args["mute"] = r.one(2);
                row("vca.set", args);
            }
            break;
        case 47: {
            // One thing that is taken back at once, or once it is heard.
            const auto before = rows_.size();
            edit();
            const auto edits = rows_.size() - before;
            if (r.one(2)) at_ += r.from(1, 12000);
            for (std::size_t i = 0; i < edits; ++i) row("history.undo", json::Value::object());
            break;
        }
        default:
            row(r.one(3) ? "history.redo" : "history.undo", json::Value::object());
    }
}

void Writer::arm(const std::string& track) {
    const bool on = r.one(2);
    const char* monitor = !on ? "off" : r.one(4) ? "auto" : "on";
    auto args = json::Value::object({{"track", track}, {"armed", on}, {"monitor", monitor}});
    if (on) args["record_midi"] = "key";
    row("track.set", args);
}

// At one frame, within a fade of 3 ms or its latency, or a few blocks apart.
void Writer::crowd() {
    for (auto n = r.from(2, 6); n > 0; --n) {
        switch (r.pick(5)) {
            case 0:
            case 1:
                transport();
                break;
            case 2:
                arm(r.of(tracks_));
                break;
            default:
                edit();
        }
        const std::int64_t furthest[] = {0, 144, 600, 4000};
        at_ += r.from(0, furthest[r.pick(4)]);
    }
}

void Writer::transport() {
    switch (r.pick(5)) {
        case 0:
            row("seek",
                json::Value::object({{"seconds", std::round(r.unit() * 2.5 * 1000) / 1000}}));
            break;
        case 1:
            row("stop", json::Value::object());
            at_ += crowded_ && r.one(2) ? r.from(0, 600) : r.from(1, 30) * 480;
            row("play", json::Value::object());
            break;
        case 2:
            if (style.loop) {
                const double start = r.unit() * 2;
                const double length = r.one(3) ? 0.02 + 0.1 * r.unit() : 0.2 + 0.8 * r.unit();
                row("loop", {{"start", std::round(start * 1e4) / 1e4},
                             {"end", std::round((start + length) * 1e4) / 1e4},
                             {"on", !r.one(4)}});
            }
            break;
        default:
            if (!launchable_.empty()) {
                const auto& [track, clip] = r.of(launchable_);
                auto args = json::Value::object({{"track", track}});
                if (r.one(4))
                    args[r.one(3) ? "stop" : "arrangement"] = true;
                else
                    args["clip"] = clip;
                if (r.one(2)) args["beat"] = true;
                row("launch", args);
            }
    }
}

Rows Writer::write() {
    const auto drawn = [&](std::size_t in) { return !r.one(in); };
    style.midi = drawn(4);
    style.audio = !style.midi || drawn(3);
    style.effects = drawn(4);
    style.takeEffects = r.one(2);
    style.sends = r.one(2);
    style.keyed = r.one(2);
    style.envelopes = r.one(2);
    style.racks = r.one(4);
    style.clips = r.one(3);
    style.frozen = r.one(5);
    style.tempo = r.one(3);
    style.loop = drawn(3);
    style.live = r.one(2);
    style.resting = r.one(3);
    style.stretched = r.one(4);
    style.vca = r.one(5);
    style.playrate = r.one(3) ? int(1 + r.pick(3)) : 0;

    if (style.tempo) {
        auto points = json::Value::array();
        points.asArray() = {json::Value::object(
            {{"beat", 0}, {"bpm", double(r.from(95, 170))}, {"ramp", r.one(2)}})};
        if (r.one(2))
            points.asArray().push_back(
                json::Value::object({{"beat", 4}, {"bpm", double(r.from(95, 170))}}));
        row("tempo.set", json::Value::object({{"points", points}}));
    }
    for (auto n = r.from(1, 3); n > 0; --n) track();
    if (style.racks) rack();
    if (style.sends)
        for (auto n = r.from(1, 3); n > 0; --n) send();
    if (style.envelopes)
        for (auto n = r.from(1, 3); n > 0; --n) envelope();
    if (style.vca) {
        auto members = json::Value::array();
        for (const auto& track : tracks_)
            if (r.one(2)) members.asArray().push_back(track);
        const auto group =
            add("v", "group.add", {{"name", "V"}, {"members", std::move(members)}}) + ".group";
        row("vca.add", {{"group", group}, {"volume_db", -double(r.pick(9))}});
        vcas_.push_back(group);
    }
    if (style.frozen) row("track.freeze", json::Value::object({{"track", r.of(tracks_)}}));
    if (style.live && !synths_.empty()) {
        const auto keys = r.of(synths_);
        row("track.set", {{"track", keys},
                          {"record_midi", "key"},
                          {"armed", true},
                          {"monitor", r.one(3) ? "auto" : "on"}});
    }
    if (style.playrate == 1)
        row("transport.playrate.set",
            {{"rate", std::round((0.5 + r.unit()) * 100) / 100}, {"preserve_pitch", r.one(3)}});
    if (style.playrate == 2) {
        row("env.add", {{"track", "tr_0"}, {"param", "playrate"}, {"points", points(0.6, 1.6)}});
        if (r.one(2)) row("transport.playrate.set", {{"rate", 1}, {"preserve_pitch", false}});
    }

    at_ = 0;
    if (style.loop) {
        const double start = r.one(3) ? 0. : r.unit();
        const double length = r.one(4) ? 0.02 + 0.1 * r.unit() : 0.2 + r.unit();
        row("loop", {{"start", std::round(start * 1e4) / 1e4},
                     {"end", std::round((start + length) * 1e4) / 1e4},
                     {"on", true}});
        if (r.one(2)) row("seek", json::Value::object({{"seconds", start}}));
    }
    if (!launchable_.empty() && r.one(2)) transport();
    row("play", json::Value::object());
    for (auto phrase = r.from(2, 5); phrase > 0; --phrase) {
        // What is played long enough to be compared, then a few things at once.
        at_ += r.from(18000, 52000);
        if (crowded_) crowd();
        for (auto n = r.one(5) ? 0 : r.from(1, 4); n > 0; --n) {
            edit();
            if (r.one(3)) at_ += r.from(1, r.one(2) ? 200 : 4000);
        }
        if (r.one(3)) transport();
        if (style.live) {
            const auto key = r.from(80, 90);
            const auto press = [&](std::int64_t at, std::int64_t velocity) {
                auto bytes = json::Value::array();
                bytes.asArray() = {velocity ? 0x90 : 0x80, key, velocity};
                rows_.push_back({at, "key", json::Value::object({{"bytes", bytes}}), {}});
            };
            const auto down = at_ + r.from(0, 9000);
            press(down, r.from(30, 100));
            press(down + r.from(100, 20000), 0);
        }
    }
    at_ += r.from(40000, 52000);
    row("stop", json::Value::object());
    std::ranges::stable_sort(rows_, {}, &Row::at);
    return std::move(rows_);
}

}  // namespace random_song
