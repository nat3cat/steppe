// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Random songs and what is done to them while they play, as rows of commands. A row names what
// earlier rows made ("$t1", "$r0.modules.notes"), so that any row can be left out: those that need
// it are then left out too.
#pragma once

#include <supple/base/sha256.h>
#include <supple/engine/app.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine_fixture.h"

namespace random_song {

using namespace supple;
using namespace supple::engine;
using model::Id;

inline constexpr double kRate = 48000;
inline const cmd::Origin kOrigin{cmd::Origin::Type::Test, "random songs", ""};

struct Random {
    std::uint64_t state;
    std::uint64_t next() {
        // SplitMix64: the same numbers with every standard library.
        auto x = (state += 0x9e3779b97f4a7c15ULL);
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    }
    std::size_t pick(std::size_t n) { return std::size_t(next() % n); }
    std::int64_t from(std::int64_t low, std::int64_t high) {
        return low + std::int64_t(pick(std::size_t(high - low + 1)));
    }
    bool one(std::size_t in) { return pick(in) == 0; }
    double unit() { return double(next() >> 11) / double(std::uint64_t{1} << 53); }
    template <class T>
    const T& of(const std::vector<T>& values) {
        return values[pick(values.size())];
    }
};

struct Row {
    std::int64_t at = -1;  // the device frame; before the engine starts: -1
    std::string name;
    json::Value args = json::Value::object();
    std::string as = {};  // what later rows call its result
    json::Value write() const {
        auto row = json::Value::object({{"at", at}, {"do", name}, {"args", args}});
        if (!as.empty()) row["as"] = as;
        return row;
    }
    static Row read(const json::Value& from) {
        Row row{.at = from.find("at")->asInt(),
                .name = from.find("do")->asString(),
                .args = *from.find("args")};
        if (const auto* as = from.find("as")) row.as = as->asString();
        return row;
    }
};
using Rows = std::vector<Row>;

// What the player does at a frame. `row` is the one it comes from.
struct Action {
    enum class Do : std::uint8_t { Load, Play, Stop, Seek, Loop, Launch, Key };
    std::int64_t at = 0;
    Do what = Do::Load;
    std::size_t head = 0;       // the session from here on
    double from = 0, to = 0;    // seconds
    bool on = false;            // the loop
    LaunchRequest launch = {};  // with `quantize`
    model::LaunchQuantize quantize = model::LaunchQuantize::None;
    std::array<int, 3> key{};  // MIDI
    std::size_t row = 0;
};

struct Song {
    std::vector<model::Session> heads;  // the first is what the engine starts with
    std::vector<Action> actions;
    std::filesystem::path dir;
    std::map<std::string, std::string> refused;  // a command and why, for the generator's sake
    std::size_t done = 0;                        // rows
    bool rings = false;  // an effect's own memory: its last bits are of all it heard
    bool runs = false;   // an effect that keeps time by itself: it knows how long it has played
    bool noise = false;  // a file in which every frame is another
};

// Runs the rows on an app of its own.
class Stage {
  public:
    explicit Stage(const std::filesystem::path& dir);
    Song build(const Rows& rows);

  private:
    std::optional<json::Value> resolved(const json::Value& args) const;
    std::string file(std::string_view name) const;
    void bind(const std::string& as, const json::Value& result);
    std::optional<json::Value> own(const Row& row, const json::Value& args);
    // All of a MIDI item plays on this channel.
    void onChannel(Id item, std::uint8_t channel);
    json::Value midi(const json::Value& args);
    Id id(const json::Value& args, const char* key) const {
        const auto* value = args.find(key);
        return value ? *Id::parse(value->asString()) : Id{};
    }

    std::unique_ptr<EngineApp> app_;
    engine_fixture::EngineRegistry registry_;
    cmd::Dispatcher bus_;
    std::map<std::string, std::string> names_;
};

// What a random song may have. Each is drawn, so that they come alone and together.
struct Style {
    bool audio = true, midi = true, effects = true, takeEffects = true, sends = true, keyed = true,
         envelopes = true, racks = true, clips = true, frozen = true, tempo = true, loop = true,
         live = true, resting = true, stretched = true, vca = true;
    int playrate = 0;  // none, a rate, a curve, moved while it plays
};

class Writer {
  public:
    explicit Writer(std::uint64_t seed) : r{seed}, crowded_(Random{~seed}.one(3)) {}
    Rows write();
    Style style;

  private:
    using Args = json::Value;
    // `as` begins the name of what the row makes.
    std::string add(const char* as, std::string name, Args args);
    void row(std::string name, Args args) {
        rows_.push_back({at_, std::move(name), std::move(args), {}});
    }
    template <std::size_t N>
    std::string add(const char* as, std::string name, json::Member (&&args)[N]) {
        return add(as, std::move(name), json::Value::object(std::move(args)));
    }
    template <std::size_t N>
    void row(std::string name, json::Member (&&args)[N]) {
        row(std::move(name), json::Value::object(std::move(args)));
    }
    double place(double end);  // a beat before `end`
    std::int64_t channel(const std::string& track) const;
    Args notes(double beats);
    Args controls(double beats);
    Args points(double low, double high, bool switched = false);
    void track();
    void midiItem(const std::string& track);
    void audioItem(const std::string& track);
    void effect(const char* on, const std::string& owner);
    void buss();
    void send();
    void envelope();
    void rack();
    void clip(const std::string& track);
    void edit();
    void arm(const std::string& track);
    void transport();
    void crowd();

    Random r;
    bool crowded_;  // jumps, edits and arms come before what the last one changed has faded
    Rows rows_;
    std::int64_t at_ = -1;
    int made_ = 0;
    std::vector<std::string> tracks_, busses_, synths_, items_, takes_, fx_, gains_, echoes_,
        keyed_, sends_, envelopes_, racks_, rackGains_, rackNotes_, modulations_, clips_, scenes_,
        vcas_;
    std::vector<std::pair<std::string, std::int64_t>> midiItems_;  // and their channel
    std::vector<std::pair<std::string, std::string>> launchable_;  // a track and a clip of it
};

}  // namespace random_song
