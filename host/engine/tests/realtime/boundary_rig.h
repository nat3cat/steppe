// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The song, the device and the stepped engine of test_boundary_pairs.cpp.
//
// The song is made so that whatever goes wrong is a wrong number:
// - "Tape", on outputs 1 and 2, plays a file that rises slowly and never comes back to a level. So
//   a repeat, a gap or a doubled sound is a step or a wrong level, and each frame says where in
//   the song it is from.
// - "Keys", on outputs 3 and 4, has an instrument that sounds what it holds: left its notes, right
//   its controllers. The song holds one note with a pedal, a bend and a pressure over all of it,
//   and somebody plays another key and a wheel.
// - "Voice", on outputs 1 and 2, has nothing but an input on which somebody speaks all the time.
// Tape and Keys are armed together: for an input that is silent, and for the keyboard.
#pragma once

#include <doctest/doctest.h>
#include <supple/base/rt.h>
#include <supple/base/sha256.h>
#include <supple/engine/realtime.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <semaphore>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "playback/playback_fixture.h"

namespace boundary_rig {

using namespace supple;
using namespace supple::engine;
using model::Id;
using model::kMaster;
using Access = EngineTestAccess;

constexpr std::int64_t kRate = 48000;
constexpr double kBeat = 24000;            // frames, at 120 bpm
constexpr std::int64_t kFile = 3 * kRate;  // frames
constexpr std::int64_t kFrom = kRate / 2;  // where the song starts
// What a cut takes out of the items: from what plays shortly after the start on.
constexpr std::int64_t kHole[2] = {kFrom + 480, kRate};
constexpr std::int64_t kLate = 100;  // of the plug-in on the tracks: ends amid a block and a fade
constexpr std::int64_t kLater = 64;  // of an effect that is inserted there
constexpr std::int64_t kCycle = 64;  // frames in a cycle around the boundaries
constexpr std::int64_t kLongest = 256;  // and at most

constexpr float kVoice = 1.f / 256;
constexpr double levelAt(std::int64_t frame) { return 0.25 + 0.25 * double(frame) / double(kFile); }
constexpr float kUnit = 1.f / (1 << 26);                       // of what the instrument sounds
constexpr float kSung = (61 * 100 + 1000) * kUnit;             // the song's note
constexpr float kPlayed = (68 * 80 + 1000) * kUnit;            // the player's
constexpr float kWheel = 2 * 32 * kUnit;                       // the player's wheel
constexpr float kMoved = (13 * 127 + 2000 + 19 * 99) * kUnit;  // the song's pedal, bend, pressure

enum class Kind : std::uint8_t { Elsewhere, Effect, Cut, Seek, Stop, Start, Arm, Disarm };
constexpr std::array kKinds = {Kind::Elsewhere, Kind::Effect, Kind::Cut, Kind::Seek,
                               Kind::Stop,      Kind::Start,  Kind::Arm, Kind::Disarm};
inline const char* name(Kind kind) {
    constexpr std::array names = {"an edit elsewhere",
                                  "an effect inserted",
                                  "an item cut",
                                  "a seek",
                                  "a stop",
                                  "a start",
                                  "arming",
                                  "disarming"};
    return names[std::size_t(kind)];
}
constexpr bool moves(Kind kind) {  // the transport
    return kind == Kind::Seek || kind == Kind::Stop || kind == Kind::Start;
}

// A version of the project, and what is told apart in it.
struct Song {
    model::Session session;
    Id tape, keys, voice;
    std::array<Id, 2> items, takes;  // Tape's and Keys'
    bool late = false;               // both tracks have a plug-in with latency
    bool armed = false;              // Tape and Keys
    bool speaks = false;             // Voice is armed
    int effects = 0;                 // inserted
    bool cut = false;
};

inline model::FxInstance delayOf(model::EditTxn& t, std::int64_t frames) {
    const std::vector<std::uint8_t> state{49, std::uint8_t(frames % 256),
                                          std::uint8_t(frames / 256), 0};
    model::FxInstance fx = engine_fixture::fxOf("com.suppleaudio.test.edge");
    fx.state = "sha256:" + sha256Hex(state);
    t.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
    return fx;
}

inline Song makeSong(const std::filesystem::path& file, bool late, bool armed, bool speaks) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    Song song;
    song.late = late, song.armed = armed, song.speaks = speaks;
    model::Track second;
    second.type = model::StripType::Master;
    second.hwOutput = std::vector<int>{3, 4};
    const Id beside = t.create(second);
    auto project = t.project();
    project.masters.push_back(beside);
    t.setProject(project);
    const auto add = [&](const char* named, Id parent, const model::RouteEnd& from, bool arms) {
        model::Track track;
        track.name = named;
        track.parent = parent;
        const Id id = t.create(track);
        t.modify<model::Track>(parent, [&](model::Track& m) { m.children.push_back(id); });
        model::Route input;
        input.from = from;
        input.to.track = id;
        if (from.midiDevice) input.midi = model::MidiRouting{1, 0};
        const Id in = t.create(input);
        t.modify<model::Track>(id, [&](model::Track& x) {
            x.record.input = in;
            x.record.monitor = model::Monitor::On;
            x.record.armed = arms;
        });
        return id;
    };
    model::RouteEnd silent, spoken, keyboard;
    silent.hwChannels = std::vector<int>{1, 2};
    spoken.hwChannels = std::vector<int>{3, 4};
    keyboard.midiDevice = "key";
    song.tape = add("Tape", kMaster, silent, armed);
    song.keys = add("Keys", beside, keyboard, armed);
    song.voice = add("Voice", kMaster, spoken, speaks);
    engine_fixture::addFx(t, song.keys, engine_fixture::fxOf("com.suppleaudio.test.midi-state"));
    if (late)
        for (const Id track : {song.tape, song.keys})
            engine_fixture::addFx(t, track, delayOf(t, kLate));
    model::Take tape, keys;
    tape.source = t.create(model::MediaSource{file.string(), "", "wav", kRate, 2, kFile});
    model::MidiSource notes;
    notes.sequence.ppq = 960;
    notes.sequence.length = 8 * 960;
    notes.sequence.notes = {{0, 8 * 960, 0, 60, 100, 0}};
    notes.sequence.controls = {{10, midi::ControlKind::CC, 0, 64, 127},
                               {20, midi::ControlKind::PitchBend, 0, 0, 2000},
                               {20, midi::ControlKind::ChannelPressure, 0, 0, 99}};
    keys.source = t.create(notes);
    for (const std::size_t i : {0u, 1u}) {
        song.takes[i] = t.create(i == 0 ? tape : keys);
        model::Item item;
        item.track = i == 0 ? song.tape : song.keys;
        item.length = double(kFile) / kBeat;
        item.takes = {song.takes[i]};
        item.activeTake = song.takes[i];
        song.items[i] = t.create(item);
    }
    song.session = requireValue(t.commit());
    return song;
}

// `song` after the edit `kind`. A second one of a kind goes further, or takes the first back; one
// that arms or disarms goes to Voice where Tape and Keys are so already. None: nothing to do.
inline std::optional<Song> edited(const Song& song, Kind kind) {
    Song next = song;
    model::EditTxn t(song.session, song.session.version + 1);
    const std::array tracks{song.tape, song.keys};
    if (kind == Kind::Elsewhere) {
        engine_fixture::addChannel(t);
    } else if (kind == Kind::Effect) {
        // Half the level on Tape. On Keys nothing but, with latency, a delay.
        model::FxInstance half = engine_fixture::fxOf("com.suppleaudio.test.gain");
        half.patch = json::parse(std::string(R"({"schema":"supple.test-gain-patch/1.0",
                                                 "params":{"gain":-6,"latency":")") +
                                 (song.late ? "short" : "none") + R"("}})")
                         .value();
        engine_fixture::addFx(t, song.tape, half);
        engine_fixture::addFx(t, song.keys, delayOf(t, song.late ? kLater : 0));
        ++next.effects;
    } else if (kind == Kind::Cut) {
        const double from = double(kHole[0]) / kBeat, to = double(kHole[1]) / kBeat;
        const double end = double(kFile) / kBeat;
        for (const std::size_t i : {0u, 1u}) {
            t.modify<model::Item>(song.items[i],
                                  [&](model::Item& x) { x.length = song.cut ? end : from; });
            if (song.cut) {
                for (const auto& e : song.session.items)
                    if (e.value->track == tracks[i] && e.id != song.items[i]) {
                        t.remove<model::Take>(e.value->takes.front());
                        t.remove<model::Item>(e.id);
                    }
                continue;
            }
            model::Take rest = *song.session.takes.find(song.takes[i]);
            rest.startOffset = i == 0 ? double(kHole[1]) / double(kRate) : to;  // seconds, beats
            model::Item item = *song.session.items.find(song.items[i]);
            item.takes = {t.create(rest)};
            item.activeTake = item.takes.front();
            item.position = to;
            item.length = end - to;
            t.create(item);
        }
        next.cut = !song.cut;
    } else {
        const bool arms = kind == Kind::Arm;
        const auto set = [&](Id track) {
            t.modify<model::Track>(track, [&](model::Track& x) { x.record.armed = arms; });
        };
        if (song.armed != arms) {
            for (const Id track : tracks) set(track);
            next.armed = arms;
        } else if (song.speaks != arms) {
            set(song.voice);
            next.speaks = arms;
        } else {
            return std::nullopt;
        }
    }
    next.session = requireValue(t.commit());
    return next;
}

// A device whose cycles are as long as the test says, with a silent input, one on which somebody
// speaks, and a keyboard.
class SteppedDevice final : public Backend {
  public:
    struct Key {
        std::int64_t at;
        std::array<std::uint8_t, 3> bytes;
    };
    ~SteppedDevice() override { dismissUsers(); }
    Status start(const BackendConfig& config, Callback callback) override {
        config_ = config;
        callback_ = std::move(callback);
        in_.assign(config.inputs, std::vector<float>(config.blockSize));
        for (std::size_t c = 2; c < in_.size(); ++c) std::ranges::fill(in_[c], kVoice);
        block_.assign(config.outputs, std::vector<float>(config.blockSize));
        for (auto& c : in_) ins_.push_back(c.data());
        for (auto& c : block_) outs_.push_back(c.data());
        out.assign(config.outputs, {});
        midi().open();
        midi().publish({.names = {"Keyboard"}, .warnings = {}}, {});
        return okStatus();
    }
    void stop() override {
        if (callback_) call(0);
        callback_ = nullptr;
    }
    BackendConfig config() const override { return config_; }
    std::string name() const override { return "stepped"; }
    bool ownsThread() const override { return false; }

    void call(std::uint32_t frames) {
        midi().begin(std::max(frames, 1u));
        for (const Key& key : keys)
            if (key.at >= at() && key.at < at() + frames)
                midi().accept(0, std::uint32_t(key.at - at()), key.bytes.data(), key.bytes.size());
        midi().block(0, std::max(frames, 1u));
        callback_(ins_.data(), outs_.data(), frames);
        (void)midi().end();
        for (std::size_t c = 0; c < out.size(); ++c)
            out[c].insert(out[c].end(), block_[c].begin(), block_[c].begin() + frames);
    }
    std::int64_t at() const { return std::int64_t(out.front().size()); }

    std::vector<Key> keys;
    std::vector<std::vector<float>> out;  // what was heard

  private:
    BackendConfig config_;
    Callback callback_;
    std::vector<std::vector<float>> in_, block_;
    std::vector<float*> ins_, outs_;
};

// An engine that plays on that device. Its renderer, if it has one, stands still but where the test
// lets it go on, so that nothing depends on which thread is quicker.
struct Rig {
    using Step = Access::PassStep;
    SteppedDevice device;
    InstancePool pool = engine_fixture::makePool();
    Engine engine;
    const bool ahead;
    bool within = false;  // the renderer goes on in the callback's cycle, as that has its plans

    Rig(bool rendersAhead, MediaCache& media, const Song& song)
        : engine(pool, media,
                 {.anticipative = rendersAhead,
                  .renderBlock = std::uint32_t(kLongest),
                  .renderAheadMs = 20,
                  .workers = 0}),
          ahead(rendersAhead) {
        Access::whileItMoves(
            engine, [](void* self, Step at) { static_cast<Rig*>(self)->step(at); },
            [](void* self) {
                Rig& rig = *static_cast<Rig*>(self);
                if (!rig.within) return;
                const rt::ScopedSanctionedSyscall waits;  // for the renderer, which no device does
                rig.render();
            },
            this);
        REQUIRE(engine.start(device, {.sampleRate = double(kRate),
                                      .blockSize = std::uint32_t(kLongest),
                                      .inputs = 4,
                                      .outputs = 4,
                                      .midiInputs = true}));
        REQUIRE(engine.load(song.session));
        render();
    }
    ~Rig() {
        release();
        let(Goes::Freely);
        engine.stop();
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    std::int64_t at() const { return device.at(); }
    // The renderer does all it can for now. (While the song plays it would sleep until the engine
    // wakes it, so it is left alone until then: each time it is let go on costs two changes of
    // thread, which are most of what these tests take on a busy machine.)
    void render() {
        if (!ahead) return;
        if (!holds_ && Access::rendererEvent(engine) == did_ && engine.transport().playing &&
            !Access::rendererWaitsForLive(engine))
            return;
        release();
        asks_.fetch_add(1);
        let(Goes::On);
        Access::wakeRenderer(engine);
        goes_.wait(Goes::On);
        did_ = Access::rendererEvent(engine);
    }
    // It goes on until it is there in a pass, and waits (release).
    void renderTo(Step at) {
        if (!ahead) return;
        release();
        holdsAt_ = at;
        let(Goes::On);
        Access::wakeRenderer(engine);
        held_.acquire();
        holds_ = true;
        let(Goes::Not);
    }
    void release() {
        if (std::exchange(holds_, false)) goOn_.release();
    }
    void cycle(std::int64_t frames = kCycle) { device.call(std::uint32_t(frames)); }
    // As in the app: between the cycles the main thread looks after the engine, and the renderer
    // gets as far as it can.
    void run(std::int64_t frames, std::int64_t longest = kCycle) {
        for (std::int64_t k = 0; frames > 0; frames -= k) {
            k = std::min(frames, longest);
            cycle(k);
            engine.service();
            render();
        }
    }

  private:
    enum class Goes { Freely, On, Not };

    void let(Goes goes) {
        goes_ = goes;
        goes_.notify_all();
    }
    // (On the renderer.)
    void step(Step at) {
        if (at == Step::Begins && goes_.load() != Goes::Freely) {
            if (didAll()) let(Goes::Not);
            goes_.wait(Goes::Not);
            ask_ = asks_.load();
            // Woken ahead of its waits, it sleeps in none of them: the pass after one that waited
            // stops here.
            event_ = Access::rendererEvent(engine);
            Access::wakeRenderer(engine);
        }
        if (holdsAt_.load() != at) return;
        holdsAt_ = std::nullopt;
        held_.release();
        goOn_.acquire();
    }
    // The last pass, begun since the test asked, waited for room or for something to do; or two in
    // a row did for what the live region lets go of in the callback's next cycle (one that places
    // an epoch ends before it looks for that).
    bool didAll() {
        const bool asked = goes_.load() == Goes::On && asks_.load() == ask_ && !holdsAt_.load();
        const bool before = std::exchange(live_, asked && Access::rendererWaitsForLive(engine));
        return asked && (Access::rendererHeldAt(engine) == event_ || (before && live_));
    }

    std::atomic<Goes> goes_{Goes::Freely};
    std::atomic<std::uint64_t> asks_{0};
    std::atomic<std::optional<Step>> holdsAt_{};
    std::binary_semaphore held_{0}, goOn_{0};
    // The renderer's own, as its last pass began.
    std::uint64_t ask_ = 0;
    std::uint32_t event_ = 0;
    bool live_ = false;
    // The test's: that it holds the renderer, and how often that was woken as it had done all.
    bool holds_ = false;
    std::uint32_t did_ = 0;
};

}  // namespace boundary_rig
