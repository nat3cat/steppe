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
// --list prints every setting: the tail as reported, how long it was heard, and whether it rested.
// --patient tries every factory patch and many more values, and waits up to two minutes for a rest.
// Without it only the first setting that rings longer than ten seconds is heard to its end.
// Exit 0 = every plug-in in the file passed.
#include <clap/clap.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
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

struct Run {
    std::unique_ptr<host::Instance> plugin;
    std::vector<std::vector<float>> in, key, out;
    std::vector<float*> outputs;
    std::vector<const float*> inputs, keys;
    std::int64_t at = 0;
    std::int64_t unheard = 0;  // frames since anything came in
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
        unheard = silent ? unheard + kBlock : 0;
        host::Transport song;
        song.playing = playing;
        song.seconds = playing ? static_cast<double>(at) / tool::kSampleRate : 0.0;
        song.beat = song.seconds * 2.0;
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

struct Counts {
    int settings = 0, endless = 0, rested = 0, longs = 0;
};

// The problems with one setting, or nothing.
std::string trySetting(const host::PluginInfo& info, const Setting& s, Counts& counts) {
    Run always, resting;
    std::string problem;
    if (!always.start(info, s, problem) || !resting.start(info, s, problem)) return problem;

    static const tool::Stimulus loud = [] {
        tool::Stimulus sound(kSecond / kBlock * kBlock);
        // At full scale to its last frame.
        std::mt19937 rng(0x5011d);
        std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
        for (std::size_t i = 0; i < sound.left.size(); ++i) {
            const double t = static_cast<double>(i) / tool::kSampleRate;
            sound.left[i] = noise(rng) + static_cast<float>(0.3 * std::sin(251.0 * t) +
                                                            0.2 * std::sin(5000.0 * t));
            sound.right[i] = noise(rng) + static_cast<float>(0.3 * std::sin(377.0 * t) -
                                                             0.2 * std::sin(7000.0 * t));
        }
        sound.left.back() = 1.0f;
        sound.right.back() = -1.0f;
        return sound;
    }();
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
            for (std::int64_t from = 0; from < frames; from += kBlock) step(&loud, from, {});
            return;
        }
        std::vector<host::Event> on, off;
        int id = 0;
        for (const int key : {36, 38, 48, 55, 60, 64, 76}) {
            on.push_back(tool::note(true, key, id, 1.0));
            off.push_back(tool::note(false, key, id++));
        }
        // No sound and no events, but keys are down: its input has not ended.
        held = true;
        step(nullptr, 0, on);
        for (std::int64_t from = kBlock; from < frames; from += kBlock) {
            step(nullptr, 0, {});
            over = false;
        }
        held = false;
        step(nullptr, 0, off);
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

    play(loud.frames());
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
        rested = !step(nullptr, 0, {}) || rested;
        if (over) beyond += kBlock;
        if (always.endless() ? n >= forEver : beyond >= (rested ? listen : patience)) break;
    }
    const double declared = always.endless() ? std::numeric_limits<double>::infinity()
                                             : static_cast<double>(always.plugin->tail());
    const double heard = heardFor;
    counts.endless += always.endless();
    counts.rested += rested;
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
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    listing = std::erase(args, "--list") > 0;
    patient = std::erase(args, "--patient") > 0;
    return tool::checkPlugins("clap-tail-check", args, testPlugin);
}
