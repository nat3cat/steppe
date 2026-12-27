// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-tail-check <plugin.clap> [plugin-id] [--list] [--patient]
//
// A plug-in's tail (clap.tail) is a promise: this long after its input has ended, and its latency
// has run, nothing comes any more that is louder than -120 dBFS. Hosts stop calling it then, or end
// a render there. A tail that is too short cuts sound off, and one too long only costs a little.
//
// Each setting of a plug-in (its defaults, some factory patches, seeded random values and seeded
// extremes) plays a second at full scale, or notes, and then hears nothing. What comes after the
// tail that it reports has to be silence. While it hears nothing, a host may let it rest once its
// answer to a block allows that (host::Instance::restsFor()). Playing again after that, it has to
// sound like an instance that was called throughout; and after some of its parameters were moved
// while it rested, as loud as one that heard them move.
//
// A plug-in that isn't called doesn't empty its delay lines, reverbs and loops either. So a rest is
// also checked for what it leaves in them. At the settings at which the plug-in rests soonest (it
// plays softly, so that its meters are soon down) and at its defaults it plays, rests for half a
// minute, and then hears nothing while its parameters go to their ends in turn (a few at once where
// there are many), and the tempo too. An instance that was called throughout has forgotten what it
// played, so nothing of it may come out of the one that rested.
//
// --list prints every setting: the tail as reported, how long it was heard, and whether it rested.
// --patient tries every factory patch and many more values, waits up to two minutes for a rest, and
// turns every parameter by itself, from each of those settings.
// Without it only the first setting that rings longer than ten seconds is heard to its end.
// Exit 0 = every plug-in in the file passed.
#include <clap/clap.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <utility>

#include "clap_tool.h"
#include "supple/json/json.h"
#include "supple/json/write.h"

using namespace supple;

namespace {

constexpr std::uint32_t kBlock = 512;
constexpr double kQuiet = 1e-6;  // -120 dBFS
constexpr std::int64_t kSecond = 48000;
// Tails longer than this are long.
constexpr std::int64_t kLong = 10 * kSecond;
constexpr std::size_t kPatches = 4;
// A host lets a plug-in rest from multiples of this on, once it has been idle for as long.
constexpr std::int64_t kRestGrid = 1024;
// What is still there at -120 dBFS may come back a little louder, where a parameter raises it.
// Above -100 dBFS it is something that the plug-in had not let go.
constexpr double kOld = 1e-5;
constexpr std::int64_t kAway = 30 * kSecond;  // how long it rests: every line is empty by then
constexpr std::int64_t kSoon = 16 * kSecond;  // the longest wait for a rest, and for old sound
constexpr std::size_t kTurns = 20;            // from one setting, unless it is patient

bool listing = false, patient = false;

struct Setting {
    std::string name;
    std::string patch;                                     // a factory patch, or empty
    std::vector<std::pair<std::uint32_t, double>> values;  // else on top of the defaults
    std::uint32_t seed = 0;
};

std::vector<Setting> settingsOf(host::Instance& in) {
    std::vector<Setting> out{{"defaults", {}, {}, 1}};
    if (in.info().semantic)
        if (const auto patches = in.factoryPatches(); patches && patches->isArray()) {
            const auto& all = patches->asArray();
            const std::size_t step = patient ? 1 : (all.size() + kPatches - 1) / kPatches;
            for (std::size_t i = 0; i < all.size(); i += step)
                out.push_back({"patch " + json::text(all[i], "name"),
                               json::writeCompact(all[i]),
                               {},
                               static_cast<std::uint32_t>(out.size() + 1)});
        }
    const auto params = tool::writableParams(in, false);
    const int random = patient ? in.info().instrument ? 15 : 40 : 3;
    for (int k = 0; k < 2 * random; ++k) {
        const bool extreme = k >= random;
        std::mt19937 rng(0x7a11u + static_cast<std::uint32_t>(k));
        Setting s{(extreme ? "extremes " : "random ") + std::to_string(k % random),
                  {},
                  {},
                  static_cast<std::uint32_t>(out.size() + 1)};
        for (const auto& p : params) {
            if (p.flags & CLAP_PARAM_IS_BYPASS) continue;
            double v = tool::randomValue(p, rng);
            if (extreme && !(p.flags & CLAP_PARAM_IS_STEPPED)) v = rng() & 1 ? p.max : p.min;
            s.values.emplace_back(p.id, v);
        }
        out.push_back(std::move(s));
    }
    return out;
}

// A second at full scale to its last frame, and one at -54 dBFS.
const tool::Stimulus& loud() {
    static const tool::Stimulus sound = [] {
        tool::Stimulus s(kSecond / kBlock * kBlock);
        std::mt19937 rng(0x5011d);
        std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
        for (std::size_t i = 0; i < s.left.size(); ++i) {
            const double t = static_cast<double>(i) / tool::kSampleRate;
            s.left[i] = noise(rng) +
                        static_cast<float>(0.3 * std::sin(251.0 * t) + 0.2 * std::sin(5000.0 * t));
            s.right[i] = noise(rng) +
                         static_cast<float>(0.3 * std::sin(377.0 * t) - 0.2 * std::sin(7000.0 * t));
        }
        s.left.back() = 1.0f;
        s.right.back() = -1.0f;
        return s;
    }();
    return sound;
}

const tool::Stimulus& soft() {
    static const tool::Stimulus sound = [] {
        tool::Stimulus s = loud();
        for (auto* channel : {&s.left, &s.right})
            for (float& x : *channel) x *= 0.002f;
        return s;
    }();
    return sound;
}

std::vector<host::Event> chord(bool on) {
    std::vector<host::Event> events;
    int id = 0;
    for (const int key : {36, 38, 48, 55, 60, 64, 76}) events.push_back(tool::note(on, key, id++));
    for (auto& e : events) e.velocity = on ? 1.0 : 0.0;
    return events;
}

struct Run {
    std::unique_ptr<host::Instance> plugin;
    std::vector<std::vector<float>> in, key, out;
    std::vector<float*> outputs;
    std::vector<const float*> inputs, keys;
    std::int64_t at = 0;
    std::int64_t songFrom = 0;  // the frame at which the song began
    double tempo = 120.0;
    bool asleep = false;
    std::uint64_t leftOut = 0;  // frames since it was last called
    bool processed = true;

    bool start(const host::PluginInfo& info, const Setting& s, std::string& problem) {
        auto created = host::Instance::create(info, {});
        if (!created) return problem = created.error().toString(), false;
        plugin = std::move(*created);
        // Every other setting has its key connected.
        if (plugin->sidechainChannels() && s.seed % 2 == 0)
            if (const auto on = plugin->setSidechainActive(true); !on)
                return problem = on.error().toString(), false;
        if (!s.patch.empty())
            if (const auto set = plugin->setPatch(s.patch, 0); !set)
                return problem = set.error().toString(), false;
        for (const auto& [id, value] : s.values)
            if (const auto set = plugin->setParam(id, value); !set)
                return problem = set.error().toString(), false;
        if (const auto on = plugin->activate(tool::kSampleRate, 1, kBlock); !on)
            return problem = on.error().toString(), false;
        in.assign(plugin->audioInputChannels(), std::vector<float>(kBlock));
        key.assign(plugin->sidechainActive() ? plugin->sidechainChannels() : 0,
                   std::vector<float>(kBlock));
        out.assign(plugin->audioOutputChannels() + plugin->auxOutputChannels(),
                   std::vector<float>(kBlock));
        for (auto& c : in) inputs.push_back(c.data());
        for (auto& c : key) keys.push_back(c.data());
        for (auto& c : out) outputs.push_back(c.data());
        if (!plugin->startProcessing()) return problem = "it would not start", false;
        return true;
    }

    // One block. `sound` is what it hears, or null for nothing. False: it rested.
    bool block(const tool::Stimulus* sound, std::int64_t from, std::span<const host::Event> events,
               bool playing, bool mayRest) {
        for (std::size_t c = 0; c < in.size(); ++c) {
            if (sound)
                std::copy_n((c % 2 ? sound->right : sound->left).begin() + from, kBlock,
                            in[c].begin());
            else
                std::ranges::fill(in[c], 0.0f);
        }
        for (std::size_t c = 0; c < key.size(); ++c) {
            if (sound)
                std::copy_n((c % 2 ? sound->left : sound->right).begin() + from, kBlock,
                            key[c].begin());
            else
                std::ranges::fill(key[c], 0.0f);
        }
        const bool silent = !sound && events.empty();
        host::Transport song;
        song.playing = playing;
        song.tempo = tempo;
        song.seconds = playing ? static_cast<double>(at - songFrom) / tool::kSampleRate : 0.0;
        song.beat = song.seconds * tempo / 60.0;
        song.bar = static_cast<std::int32_t>(song.beat / 4.0);
        song.barStartBeat = song.bar * 4.0;
        const bool rests = mayRest && silent && asleep && !plugin->takeProcessRequest() &&
                           !plugin->needsAudioFlush();
        if (rests) {
            for (auto& c : out) std::ranges::fill(c, 0.0f);
            leftOut += kBlock;
        } else {
            host::ProcessBlock call;
            call.inputs = inputs.empty() ? nullptr : inputs.data();
            call.inputChannels = static_cast<std::uint32_t>(inputs.size());
            call.sidechain = keys.empty() ? nullptr : keys.data();
            call.sidechainChannels = static_cast<std::uint32_t>(keys.size());
            const auto mains = plugin->audioOutputChannels();
            call.outputs = outputs.data();
            call.outputChannels = mains;
            call.auxOutputs = out.size() > mains ? outputs.data() + mains : nullptr;
            call.auxOutputChannels = static_cast<std::uint32_t>(out.size()) - mains;
            call.frames = kBlock;
            call.events = events;
            call.transport = &song;
            call.steadyTime = at;
            call.askRest = true;
            call.leftOut = std::exchange(leftOut, 0);
            processed = plugin->process(call) && processed;
            asleep = (at + kBlock) % kRestGrid == 0 && plugin->restsFor() >= kRestGrid;
        }
        at += kBlock;
        return !rests;
    }

    bool endless() const { return plugin->tail() == UINT32_MAX; }
    // The frames after the end of its input at which it says that it is silent.
    std::int64_t silentAfter() const {
        return static_cast<std::int64_t>(plugin->latency()) + plugin->tail();
    }
};

std::string seconds(double frames) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.3f s", frames / tool::kSampleRate);
    return text;
}

using Values = std::map<std::uint32_t, double>;

// Settings, and how long after its input it rested at them.
struct Rest {
    Values values;
    std::int64_t after = 0;
    const tool::Stimulus* sound = &loud();  // what it hears before
};

struct Counts {
    int settings = 0, endless = 0, rested = 0, longs = 0;
    std::vector<Rest> rests;
};

// The problems with one setting, or nothing.
std::string trySetting(const host::PluginInfo& info, const Setting& s, Counts& counts) {
    Run always, resting;
    std::string problem;
    if (!always.start(info, s, problem) || !resting.start(info, s, problem)) return problem;

    const bool notes = tool::wantsNotes(info, *always.plugin);
    const bool playing = s.seed % 3 != 0;
    std::mt19937 rng(s.seed);
    const auto params = tool::writableParams(*always.plugin, true);
    std::vector<host::Event> changes;
    for (int k = 0; k < 3 && !params.empty(); ++k) {
        const auto& p = params[rng() % params.size()];
        if (p.flags & CLAP_PARAM_IS_BYPASS) continue;
        host::Event e;
        e.kind = host::Event::Kind::Param;
        e.paramId = p.id;
        e.value = tool::randomValue(p, rng);
        changes.push_back(e);
    }

    double heardFor = 0;
    double loudest = 0;  // of what comes after the tail
    double worst = 0;    // difference, and the loudest played, whose rounding is no difference
    double peak = 1;
    double* loudness = nullptr;  // of both, while it is measured
    double moved = 0;
    std::int64_t loudestAt = 0, worstAt = 0, silence = 0, silentFrom = 0;
    bool over = false, held = false, compared = true;
    const auto step = [&](const tool::Stimulus* sound, std::int64_t from,
                          std::span<const host::Event> events) {
        always.block(sound, from, events, playing, false);
        const bool called = resting.block(sound, from, events, playing, true);
        if (sound || !events.empty()) {
            over = false;
            silence = 0;
            silentFrom = always.at;
        }
        for (std::uint32_t i = 0; i < kBlock; ++i) {
            for (std::size_t c = 0; c < always.out.size(); ++c) {
                const double x = std::abs(static_cast<double>(always.out[c][i]));
                const double y = static_cast<double>(resting.out[c][i]);
                peak = std::max(peak, x);
                if (!sound && events.empty() && x > kQuiet) {
                    const auto at = always.at - kBlock + i - silentFrom - always.plugin->latency();
                    heardFor = std::max(heardFor, static_cast<double>(at));
                    const bool late = !always.endless() && at > always.plugin->tail();
                    if (late && !held && x > loudest) {
                        loudest = x;
                        loudestAt = at;
                    }
                }
                if (loudness) {
                    loudness[0] += x * x;
                    loudness[1] += y * y;
                }
                const double off = std::abs(static_cast<double>(always.out[c][i]) - y);
                if (!(off <= worst)) {
                    worst = off;
                    worstAt = always.at - kBlock + i;
                }
            }
        }
        if (!sound && events.empty()) {
            silence += kBlock;
            over = over || (!always.endless() && silence >= always.silentAfter());
        }
        return called;
    };
    const auto play = [&](std::int64_t frames) {
        if (!notes) {
            for (std::int64_t from = 0; from < frames; from += kBlock) step(&loud(), from, {});
            return;
        }
        // No sound and no events, but keys are down: its input has not ended.
        held = true;
        step(nullptr, 0, chord(true));
        for (std::int64_t from = kBlock; from < frames; from += kBlock) {
            step(nullptr, 0, {});
            over = false;
        }
        held = false;
        step(nullptr, 0, chord(false));
        heardFor = 0;
    };

    // The levels of what was played last, called throughout and rested.
    const auto again = [&] {
        double level[2] = {0, 0};
        loudness = level;
        play(kSecond / 4 / kBlock * kBlock);
        for (std::int64_t n = 0; n < kSecond / 2; n += kBlock) step(nullptr, 0, {});
        loudness = nullptr;
        return 10 * std::log10((level[1] + 1e-9) / (level[0] + 1e-9));
    };

    Rest rest;
    for (const auto& p : params)
        if (const auto value = always.plugin->paramValue(p.id)) rest.values[p.id] = *value;
    play(loud().frames());
    heardFor = 0;
    if (!patient && !always.endless() && always.plugin->tail() > kLong && counts.longs++ > 0) {
        always.plugin->stopProcessing();
        resting.plugin->stopProcessing();
        return problem;
    }
    ++counts.settings;
    // Until it rests, and its tail has been over for as long as an echo may be away. An instrument
    // may know the end of its tail only once its last string is still.
    const std::int64_t patience = (patient ? 120 : 11) * kSecond;
    const std::int64_t listen = (patient ? 2 : 1) * kSecond;
    const std::int64_t forEver = (patient ? 240 : notes ? 40 : 2) * kSecond;
    bool rested = false;
    for (std::int64_t n = 0, beyond = 0;; n += kBlock) {
        if (!step(nullptr, 0, {}) && !std::exchange(rested, true)) rest.after = n;
        if (over) beyond += kBlock;
        if (always.endless() ? n >= forEver : beyond >= (rested ? listen : patience)) break;
    }
    const double declared = always.endless() ? std::numeric_limits<double>::infinity()
                                             : static_cast<double>(always.plugin->tail());
    const double heard = heardFor;
    counts.endless += always.endless();
    counts.rested += rested;
    if (rested) counts.rests.push_back(std::move(rest));
    double change = 0;  // in level, of one that slept through a move of its parameters
    if (rested) {
        again();
        const double exact = worst;
        // Moved as it falls asleep once more, or as soon as it plays.
        for (std::int64_t n = 0; step(nullptr, 0, {}) && n < patience; n += kBlock) {
        }
        step(nullptr, 0, changes);
        change = again();
        moved = worst;
        worst = exact;
    }
    compared = always.processed && resting.processed;
    always.plugin->stopProcessing();
    resting.plugin->stopProcessing();

    if (listing)
        std::printf(
            "     %-34s tail %-12s heard for %-12s %s, differs by %.1f dB, moved %.1f dB "
            "(%+.2f dB louder)\n",
            s.name.c_str(), std::isinf(declared) ? "endless" : seconds(declared).c_str(),
            seconds(heard).c_str(), rested ? "rested" : "called throughout",
            20 * std::log10(std::max(worst, 1e-10)), 20 * std::log10(std::max(moved, 1e-10)),
            change);
    if (!compared) problem = "a block reported a processing error";
    if (loudest > 0) {
        char text[160];
        std::snprintf(text, sizeof(text), "%.1f dBFS %s after its input, with a tail of %s",
                      20 * std::log10(loudest), seconds(static_cast<double>(loudestAt)).c_str(),
                      seconds(declared).c_str());
        problem += (problem.empty() ? "" : "; ") + std::string(text);
    }
    if (!(worst <= kQuiet * peak)) {
        char text[160];
        std::snprintf(text, sizeof(text), "rested, it plays something else (%.1f dBFS at %s)",
                      20 * std::log10(worst), seconds(static_cast<double>(worstAt)).c_str());
        problem += (problem.empty() ? "" : "; ") + std::string(text);
    }
    if (std::abs(change) > 2.0) {
        char text[160];
        std::snprintf(text, sizeof(text), "changed while it rests, it plays %+.1f dB louder",
                      change);
        problem += (problem.empty() ? "" : "; ") + std::string(text);
    }
    return problem;
}

// --- what a rest leaves behind -----------------------------------------------------------

// What is turned while the plug-in rests: parameters, and the song's tempo.
struct Turn {
    std::string name;
    Values values;
    double tempo = 120.0;
};

double loudest(std::span<const float> sound) {
    double most = 0;
    for (const float x : sound) most = std::max(most, std::abs(static_cast<double>(x)));
    return most;
}

// One instance that plays again and again, each time as if it were new.
struct Player {
    Run run;
    Values set;  // as it has them
    bool notes = false;
    double heard = 0;  // the loudest while it last played

    bool start(const host::PluginInfo& info, std::string& problem) {
        if (!run.start(info, {"", {}, {}, 1}, problem)) return false;
        notes = tool::wantsNotes(info, *run.plugin);
        return true;
    }

    // Plays for a second as `rest` says, then hears nothing. The frames until it rests, or -1 where
    // it is still called after `patience`.
    std::int64_t playAndRest(const Rest& rest, std::int64_t patience, bool mayRest) {
        run.plugin->stopProcessing();
        run.plugin->reset();
        for (const auto& [id, value] : rest.values)
            if (const auto [had, isNew] = set.try_emplace(id, value); isNew || had->second != value)
                (void)run.plugin->setParam(id, had->second = value);
        run.plugin->flushParams();
        run.processed = run.plugin->startProcessing() && run.processed;
        run.asleep = false;
        run.leftOut = 0;
        run.songFrom = run.at;
        run.tempo = 120.0;
        heard = 0;
        for (std::int64_t from = 0; from < rest.sound->frames(); from += kBlock) {
            run.block(notes ? nullptr : rest.sound, from,
                      notes && from == 0 ? chord(true) : std::vector<host::Event>{}, true, false);
            for (const auto& channel : run.out) heard = std::max(heard, loudest(channel));
        }
        if (notes) run.block(nullptr, 0, chord(false), true, false);
        for (std::int64_t n = 0; n < patience; n += kBlock)
            if (!run.block(nullptr, 0, {}, true, mayRest)) return n;
        return -1;
    }

    // Nothing happens for this long.
    void wait(std::int64_t frames, bool mayRest) {
        for (std::int64_t n = 0; n < frames; n += kBlock) run.block(nullptr, 0, {}, true, mayRest);
    }

    // What it plays while it hears nothing but that change, until it rests again or for `frames`:
    // every channel, block after block.
    std::vector<float> turn(const Turn& t, std::int64_t frames, bool mayRest) {
        std::vector<host::Event> events;
        for (const auto& [id, value] : t.values) {
            host::Event e;
            e.kind = host::Event::Kind::Param;
            e.paramId = id;
            e.value = set[id] = value;
            events.push_back(e);
        }
        if (t.tempo != std::exchange(run.tempo, t.tempo))
            run.asleep = false;  // a host calls it then
        std::vector<float> plays;
        for (std::int64_t n = 0; n < frames; n += kBlock) {
            const std::span<const host::Event> now = n ? std::span<const host::Event>{} : events;
            if (!run.block(nullptr, 0, now, true, mayRest)) break;
            for (const auto& channel : run.out)
                plays.insert(plays.end(), channel.begin(), channel.end());
        }
        return plays;
    }
};

// The settings to turn it from. It may leave the most behind where it rests soonest: everything at
// its default but for what keeps it awake, and the same with its choices elsewhere, each after
// `sound`. At its very defaults an echo or a reverb may have faded out and still be loud further
// back in its lines, so there it plays at full scale. None where it doesn't rest.
std::vector<Rest> settingsToRestAt(Player& player, const std::vector<host::ParamInfo>& params,
                                   const std::vector<Rest>& tried, const tool::Stimulus& sound) {
    std::vector<Rest> candidates;
    for (const int kind : {0, 1, 2}) {
        // All at their least, or all but the choices, or as near to nothing as they go.
        Rest c;
        for (const auto& p : params)
            c.values[p.id] = kind > 0 && (p.flags & CLAP_PARAM_IS_STEPPED) ? p.def
                             : kind == 2 ? std::clamp(0.0, p.min, p.max)
                                         : p.min;
        candidates.push_back(std::move(c));
    }
    candidates.insert(candidates.end(), tried.begin(), tried.end());
    Rest best{{}, kSoon};
    for (Rest& c : candidates) {
        c.sound = &sound;
        if (c.after >= best.after) continue;
        c.after = player.playAndRest(c, best.after, true);
        if (c.after >= 0) best = std::move(c);
    }
    if (best.values.empty()) return {};
    const std::int64_t within = best.after + best.after / 4 + kRestGrid;
    // Each parameter where `to` says, as long as it rests about as soon.
    const auto move = [&](const auto& self, Rest& rest, std::span<const host::ParamInfo> some,
                          const auto& to) -> void {
        Rest r = rest;
        for (const auto& p : some) r.values[p.id] = to(p);
        if (r.values == rest.values) return;
        r.after = player.playAndRest(r, within, true);
        if (r.after >= 0) {
            rest = std::move(r);
        } else if (some.size() > 1) {
            self(self, rest, some.first(some.size() / 2), to);
            self(self, rest, some.subspan(some.size() / 2), to);
        }
    };
    const std::span<const host::ParamInfo> all = params;
    move(move, best, all, [](const auto& p) { return p.def; });
    Rest elsewhere = best;
    for (const bool up : {true, false})
        move(move, elsewhere, all, [&](const auto& p) {
            const double now = elsewhere.values.at(p.id);
            const bool moves = (p.flags & CLAP_PARAM_IS_STEPPED) && now == best.values.at(p.id);
            return !moves ? now : up ? p.max : p.min;
        });
    std::vector<Rest> rests{best};
    if (elsewhere.values != best.values) rests.push_back(std::move(elsewhere));
    // What it holds is easier to tell after a loud sound, where that keeps it awake no longer.
    for (Rest& r : rests) {
        Rest louder{r.values, 0, &loud()};
        louder.after = player.playAndRest(louder, within, true);
        if (louder.after >= 0) r = std::move(louder);
    }
    Rest plain;
    for (const auto& p : params) plain.values[p.id] = p.def;
    if (plain.values != best.values || rests[0].sound != plain.sound)
        plain.after = player.playAndRest(plain, kSoon, true);
    if (plain.after > 0) rests.push_back(std::move(plain));
    if (patient) rests.insert(rests.end(), tried.begin(), tried.end());
    return rests;
}

std::vector<Turn> turnsFrom(host::Instance& in, const std::vector<host::ParamInfo>& params,
                            const Values& values) {
    // Every choice of a short list, else the two ends.
    constexpr double kChoices = 6;
    std::vector<Turn> turns{{"the tempo at 30", {}, 30.0}, {"the tempo at 240", {}, 240.0}};
    for (const auto& p : params) {
        std::vector<double> to{p.min, p.max};
        if ((p.flags & CLAP_PARAM_IS_STEPPED) && p.max - p.min < kChoices)
            for (double v = p.min + 1; v < p.max; ++v) to.push_back(v);
        for (const double v : to) {
            if (v == values.at(p.id)) continue;
            const auto shown = in.paramText(p.id, v);
            turns.push_back(
                {p.name + " at " + (shown ? *shown : std::to_string(v)), {{p.id, v}}, 120.0});
        }
    }
    if (patient || turns.size() <= kTurns) return turns;
    // Several at once: few parameters silence what another brings back. Those of one parameter are
    // close together here, and so not in one turn.
    for (std::size_t i = kTurns; i < turns.size(); ++i) {
        Turn& with = turns[i % kTurns];
        with.name += ", " + turns[i].name;
        with.values.insert(turns[i].values.begin(), turns[i].values.end());
    }
    turns.resize(kTurns);
    return turns;
}

// The problems with rests at these settings.
std::vector<std::string> tryRests(Player& resting, Player& always, const Rest& rest,
                                  const std::vector<Turn>& turns) {
    std::vector<std::string> problems;
    for (const Turn& t : turns) {
        const std::int64_t after = resting.playAndRest(rest, 2 * kSoon, true);
        if (after < 0) return {"it does not rest a second time"};
        resting.wait(kAway, true);
        const auto heard = resting.turn(t, kSoon, true);
        if (loudest(heard) <= kOld) continue;
        // Something sounds. It may be what the turn brings: a hiss, a tone.
        always.playAndRest(rest, after, false);
        always.wait(kAway + kBlock, false);
        const auto expected =
            always.turn(t,
                        static_cast<std::int64_t>(heard.size() /
                                                  std::max<std::size_t>(always.run.out.size(), 1)),
                        false);
        double off = 0;
        for (std::size_t i = 0; i < heard.size(); ++i)
            off = std::max(off, static_cast<double>(std::abs(heard[i] - expected[i])));
        // A noise is another one after a rest, but no louder.
        if (off <= kOld || loudest(heard) <= 1.5 * loudest(expected) + kOld) continue;
        char text[96];
        std::snprintf(text, sizeof(text), "%.1f dBFS of what it heard before, instead of %.1f",
                      20 * std::log10(loudest(heard)),
                      20 * std::log10(std::max(loudest(expected), 1e-10)));
        problems.push_back("rested after " + seconds(static_cast<double>(after)) + ", with " +
                           t.name + " it plays " + text);
    }
    return problems;
}

void testRests(const host::PluginInfo& info, const std::vector<Rest>& tried) {
    Player resting, always;
    std::string problem;
    if (!resting.start(info, problem) || !always.start(info, problem))
        return tool::check(false, problem);
    auto params = tool::writableParams(*resting.run.plugin, true);
    std::erase_if(params, [](const auto& p) { return (p.flags & CLAP_PARAM_IS_BYPASS) != 0; });
    std::size_t made = 0;
    std::vector<std::string> problems;
    auto rests = settingsToRestAt(resting, params, tried, soft());
    if (!rests.empty()) resting.playAndRest(rests[0], kBlock, true);
    // Too soft for a gate, or it speaks to nobody.
    if (resting.heard < 10 * kOld) rests = settingsToRestAt(resting, params, tried, loud());
    for (const Rest& rest : rests) {
        if (listing) {
            std::string text;
            for (const auto& p : params)
                if (const double v = rest.values.at(p.id); v != p.def) {
                    const auto shown = resting.run.plugin->paramText(p.id, v);
                    text += (text.empty() ? " but " : ", ") + p.name + " " +
                            (shown ? *shown : std::to_string(v));
                }
            std::printf("     rests after %s, having heard %s, at the defaults%s\n",
                        seconds(static_cast<double>(rest.after)).c_str(),
                        resting.notes           ? "notes"
                        : rest.sound == &soft() ? "little"
                                                : "much",
                        text.c_str());
        }
        const auto turns = turnsFrom(*resting.run.plugin, params, rest.values);
        made += turns.size();
        for (auto& found : tryRests(resting, always, rest, turns))
            problems.push_back(std::move(found));
    }
    if (!resting.run.processed || !always.run.processed)
        problems.push_back("a block reported a processing error");
    constexpr std::size_t kShown = 8;
    for (std::size_t i = 0; i < problems.size() && (listing || i < kShown); ++i)
        tool::check(false, problems[i]);
    if (!listing && problems.size() > kShown)
        tool::check(false, std::to_string(problems.size() - kShown) + " more like these");
    if (problems.empty())
        tool::check(true, rests.empty()
                              ? "it does not rest soon, and leaves nothing behind"
                              : "nothing old comes back after a rest: " + std::to_string(made) +
                                    " changes at " + std::to_string(rests.size()) + " settings");
}

void testPlugin(const host::PluginInfo& info) {
    auto in = host::Instance::create(info, {});
    if (!in) return tool::check(false, in.error().toString());
    if ((*in)->audioOutputChannels() < 1) return tool::check(true, "no audio output");
    Counts counts;
    bool ok = true;
    for (const Setting& s : settingsOf(**in)) {
        const std::string problem = trySetting(info, s, counts);
        if (problem.empty()) continue;
        ok = false;
        tool::check(false, s.name + ": " + problem);
        if (!listing || s.values.empty()) continue;
        std::string values;
        for (const auto& p : tool::writableParams(**in, false))
            for (const auto& [id, value] : s.values) {
                if (id != p.id || value == p.def) continue;
                const auto shown = (*in)->paramText(id, value);
                values += (values.empty() ? "       " : ", ") + p.name + " " +
                          (shown ? *shown : std::to_string(value));
            }
        std::printf("%s\n", values.c_str());
    }
    if (ok)
        tool::check(true, "silent after its tail, and resting changes nothing: " +
                              std::to_string(counts.settings) + " settings, " +
                              std::to_string(counts.rested) + " rested, " +
                              std::to_string(counts.endless) + " endless");
    testRests(info, counts.rests);
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    listing = std::erase(args, "--list") > 0;
    patient = std::erase(args, "--patient") > 0;
    return tool::checkPlugins("clap-tail-check", args, testPlugin);
}
