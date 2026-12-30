// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/host_modules.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace supple::rack::host {

namespace {

using Kind = sd::ParamModel::Kind;
using Unit = sd::ParamModel::Unit;
using Signal = sd::PortModel::Signal;

sd::ParamModel param(const char* key, const char* name, Kind kind, double min, double max,
                     double def, Unit unit, const char* help) {
    sd::ParamModel p;
    p.key = key;
    p.member = key;
    p.id = sd::keyId(key);
    p.kind = kind;
    p.name = name;
    p.min = min;
    p.max = max;
    p.def = def;
    p.unit = unit;
    p.description = help;
    return p;
}

sd::ParamModel level(const char* help) {
    sd::ParamModel p = param("level", "Level", Kind::Continuous, -60, 12, 0, Unit::Decibels, help);
    p.smoothingMs = 10;
    p.offAtMinimum = true;
    return p;
}

sd::ParamModel choice(const char* key, const char* name, std::vector<std::string> labels,
                      std::vector<std::string> keys, int def, const char* help) {
    sd::ParamModel p = param(key, name, Kind::Choice, 0, static_cast<double>(labels.size() - 1),
                             def, Unit::None, help);
    p.choices = std::move(labels);
    p.choiceKeys = std::move(keys);
    return p;
}

sd::PortModel port(const char* key, const char* name, Signal signal, bool output,
                   const char* help) {
    sd::PortModel p;
    p.key = key;
    p.member = key;
    p.name = name;
    p.signal = signal;
    p.output = output;
    p.description = help;
    return p;
}

sd::InfoModel info(std::string_view id, const char* name, const char* description,
                   std::vector<std::string> tags) {
    sd::InfoModel i;
    i.id = std::string(id);
    i.name = name;
    i.vendor = "Supple Audio";
    i.description = description;
    i.tags = std::move(tags);
    return i;
}

double gainOf(double db) { return db <= -60.0 ? 0.0 : std::pow(10.0, db / 20.0); }

// Divisions of the Transport's clock, in quarter notes.
struct Division {
    const char* label;
    const char* key;
    double beats;
};
constexpr Division kDivisions[] = {
    {"1/1", "whole", 4.0},
    {"1/2", "half", 2.0},
    {"1/4", "quarter", 1.0},
    {"1/8", "eighth", 0.5},
    {"1/16", "sixteenth", 0.25},
    {"1/32", "thirty_second", 0.125},
    {"1/64", "sixty_fourth", 0.0625},
    {"1/2 dotted", "dotted_half", 3.0},
    {"1/4 dotted", "dotted_quarter", 1.5},
    {"1/8 dotted", "dotted_eighth", 0.75},
    {"1/16 dotted", "dotted_sixteenth", 0.375},
    {"1/2 triplet", "half_triplet", 4.0 / 3.0},
    {"1/4 triplet", "quarter_triplet", 2.0 / 3.0},
    {"1/8 triplet", "eighth_triplet", 1.0 / 3.0},
    {"1/16 triplet", "sixteenth_triplet", 1.0 / 6.0},
};

}  // namespace

std::shared_ptr<const ModuleType> outType() {
    static const auto t = ModuleType::host(
        info(kOut, "Out", "The rack's audio to the DAW: a channel takes it as its input.", {"io"}),
        {level("The level the channel receives.")},
        {port("l", "L", Signal::Audio, false, "Left, or both sides while R is not connected."),
         port("r", "R", Signal::Audio, false, "Right.")});
    return t;
}

std::shared_ptr<const ModuleType> inType() {
    static const auto t =
        ModuleType::host(info(kIn, "In", "Audio from the DAW: the tracks that send to it.", {"io"}),
                         {level("The level of what the sends bring.")},
                         {port("l", "L", Signal::Audio, true, "The sends' left side."),
                          port("r", "R", Signal::Audio, true, "The sends' right side.")});
    return t;
}

std::shared_ptr<const ModuleType> notesType() {
    static const auto t = ModuleType::host(
        info(kNotes, "Notes",
             "MIDI to poly pitch, gate, velocity and pressure: the home track's notes, or "
             "another track's.",
             {"io", "midi", "poly"}),
        {param("voices", "Voices", Kind::Integer, 1, 16, 8, Unit::None,
               "How many notes sound at once: the poly outputs' channels."),
         choice("mode", "Mode", {"Rotate", "Reuse", "Reset", "Mono Last", "Mono Low", "Mono High"},
                {"rotate", "reuse", "reset", "mono_last", "mono_low", "mono_high"}, 0,
                "How notes take channels: the next free in turn, the one that last played the key, "
                "the lowest free, or one channel for the latest, lowest or highest key held."),
         param("bend_range", "Bend Range", Kind::Continuous, 0, 24, 2, Unit::Semitones,
               "How far the pitch bend moves the pitch outputs.")},
        {port("pitch", "Pitch", Signal::Pitch, true,
              "Each voice's key, 1 per octave, 0 at C4, with the bend."),
         port("gate", "Gate", Signal::Gate, true,
              "1 while each voice's key is held (or the pedal holds it); drops for a frame when a "
              "voice is retaken."),
         port("velocity", "Velocity", Signal::Unipolar, true, "Each voice's velocity, 0 to 1."),
         port("pressure", "Pressure", Signal::Unipolar, true,
              "Each voice's pressure: poly aftertouch, or channel pressure."),
         port("retrigger", "Retrigger", Signal::Gate, true, "A trigger as each note starts."),
         port("bend", "Bend", Signal::Cv, true, "The pitch bend, -1 to 1."),
         port("modwheel", "Mod Wheel", Signal::Unipolar, true, "The mod wheel (CC 1), 0 to 1.")});
    return t;
}

std::shared_ptr<const ModuleType> notesOutType() {
    static const auto t = ModuleType::host(
        info(kNotesOut, "Note Out", "Poly pitch and gates play another track's instrument.",
             {"io", "midi", "poly"}),
        {param("channel", "MIDI channel", Kind::Integer, 1, 16, 1, Unit::None,
               "The MIDI channel of new notes, 1 to 16.")},
        {port("pitch", "Pitch", Signal::Pitch, false,
              "Each voice's pitch: 0 is C4, 1 per octave. A mono pitch serves every voice."),
         port("gate", "Gate", Signal::Gate, false,
              "Rising to 0.5 starts a note; falling below 0.25 ends it."),
         port("velocity", "Velocity", Signal::Unipolar, false,
              "Velocity at a gate's rise, 0 to 1; unconnected: MIDI velocity 96."),
         port("pressure", "Pressure", Signal::Unipolar, false,
              "Each held note's pressure, 0 to 1, sent as poly aftertouch; unconnected: none.")});
    return t;
}

int noteKey(double pitch) SUPPLE_RT {
    return static_cast<int>(std::lround(std::clamp(60.0 + 12.0 * pitch, 0.0, 127.0)));
}
int noteVelocity(double value, bool connected) SUPPLE_RT {
    if (!connected) return 96;
    return static_cast<int>(std::lround(std::clamp(127.0 * value, 1.0, 127.0)));
}
void NotesOut::prepare(Instance&) {
    voices_ = {};
    endAll_ = false;
}
void NotesOut::send(std::uint32_t frame, int status, int channel, int key, int value,
                    int voice) SUPPLE_RT {
    if (!count_ || *count_ >= events_.size()) return;
    events_[(*count_)++] = {{frame, static_cast<std::uint8_t>(status | channel),
                             static_cast<std::uint8_t>(key), static_cast<std::uint8_t>(value)},
                            voice};
}
std::array<NotesOut::State, kChannels> NotesOut::held() const SUPPLE_RT {
    std::array<State, kChannels> result{};
    for (int c = 0; c < kChannels; ++c) {
        const auto& v = voices_[static_cast<std::size_t>(c)];
        result[static_cast<std::size_t>(c)] = {v.gate.high, v.key, v.channel, v.velocity,
                                               std::max(0, v.pressure)};
    }
    return result;
}
void NotesOut::process(const HostContext& ctx) SUPPLE_RT {
    const auto& pitch = ctx.instance->inputMember(0);
    const auto& gate = ctx.instance->inputMember(1);
    const auto& velocity = ctx.instance->inputMember(2);
    const auto& pressure = ctx.instance->inputMember(3);
    const bool plays = ctx.transport.playing || heard_;
    if (endAll_ || !plays) {
        for (int c = 0; c < kChannels; ++c) {
            auto& v = voices_[static_cast<std::size_t>(c)];
            if (v.gate.high)
                send(static_cast<std::uint32_t>(ctx.offset), 0x80, v.channel, v.key, 0, c);
            v.gate.high = false;
        }
        endAll_ = false;
    }
    if (!plays) return;
    const int pitches = std::max(1, pitch.channels()),
              velocities = std::max(1, velocity.channels()),
              pressures = std::max(1, pressure.channels());
    const auto sendPressure = [&](Voice& v, int c, int i) SUPPLE_RT {
        const double value = std::clamp(pressure[std::min(c, pressures - 1)][i], 0.0, 1.0);
        const int now = static_cast<int>(std::lround(127.0 * value));
        if (now == v.pressure) return;
        v.pressure = now;
        send(static_cast<std::uint32_t>(ctx.offset + i), 0xa0, v.channel, v.key, now, c);
    };
    for (int i = 0; i < ctx.frames; ++i) {
        const bool onGrid = (((ctx.position + i) % kGrid) + kGrid) % kGrid == 0;
        for (int c = 0; c < kChannels; ++c) {
            auto& v = voices_[static_cast<std::size_t>(c)];
            if (!v.gate.step(c < gate.channels() ? gate[c][i] : 0.0)) {
                // (A cable that is pulled lets go of the key: the input reads 0.)
                if (v.gate.high && (pressure.connected() || v.pressure > 0) &&
                    (onGrid || v.pressure == kUntold))
                    sendPressure(v, c, i);
                continue;
            }
            const bool on = v.gate.high;
            v.pressure = kUntold;
            if (on) {
                v.key = noteKey(pitch[std::min(c, pitches - 1)][i]);
                const double channel = ctx.instance->paramMember(0).at(i, c);
                v.channel = static_cast<int>(std::lround(std::clamp(channel, 1.0, 16.0))) - 1;
            }
            const int vel =
                on ? noteVelocity(velocity[std::min(c, velocities - 1)][i], velocity.connected())
                   : 0;
            if (on) v.velocity = vel;
            send(static_cast<std::uint32_t>(ctx.offset + i), on ? 0x90 : 0x80, v.channel, v.key,
                 vel, c);
        }
    }
}

std::shared_ptr<const ModuleType> transportType() {
    static const auto t = [] {
        std::vector<std::string> labels, keys;
        for (const Division& d : kDivisions) {
            labels.emplace_back(d.label);
            keys.emplace_back(d.key);
        }
        sd::ParamModel swing = param("swing", "Swing", Kind::Continuous, 0, 75, 0, Unit::Percent,
                                     "How late every second clock comes, as a share of a step.");
        return ModuleType::host(
            info(kTransport, "Transport",
                 "The DAW's timeline as gates, clocks and phases: a patch in time with the song.",
                 {"io", "clock"}),
            {choice("division", "Division", labels, keys, 4, "How often the clock output fires."),
             swing},
            {port("playing", "Playing", Signal::Gate, true, "1 while the transport plays."),
             port("reset", "Reset", Signal::Gate, true,
                  "A trigger when playback starts or jumps: restart sequences with it."),
             port("bar", "Bar", Signal::Gate, true, "A trigger at each bar."),
             port("beat", "Beat", Signal::Gate, true, "A trigger at each beat of the meter."),
             port("clock", "Clock", Signal::Gate, true, "A trigger at each division, swung."),
             port("bar_phase", "Bar Phase", Signal::Phase, true, "0 to 1 through each bar."),
             port("beat_phase", "Beat Phase", Signal::Phase, true, "0 to 1 through each beat."),
             port("tempo", "Tempo", Signal::Cv, true, "The tempo: BPM / 300.")});
    }();
    return t;
}

std::shared_ptr<const ModuleType> modOutType() {
    static const auto t = [] {
        static const std::array<std::string, kModOutInputs> keys = [] {
            std::array<std::string, kModOutInputs> k;
            for (int i = 0; i < kModOutInputs; ++i)
                k[static_cast<std::size_t>(i)] = "in_" + std::to_string(i + 1);
            return k;
        }();
        static const std::array<std::string, kModOutInputs> names = [] {
            std::array<std::string, kModOutInputs> n;
            for (int i = 0; i < kModOutInputs; ++i)
                n[static_cast<std::size_t>(i)] = "In " + std::to_string(i + 1);
            return n;
        }();
        std::vector<sd::PortModel> ports;
        for (std::size_t i = 0; i < keys.size(); ++i)
            ports.push_back(port(keys[i].c_str(), names[i].c_str(), Signal::Cv, false,
                                 "A control signal, -1 to 1, that modulation routes take to "
                                 "parameters outside the rack."));
        return ModuleType::host(
            info(kModOut, "Mod Out",
                 "The rack's control signals to the DAW: modulation routes move parameters of "
                 "plug-ins and the mixer by them.",
                 {"io", "modulation"}),
            {}, std::move(ports));
    }();
    return t;
}

std::shared_ptr<const ModuleType> alignType() {
    static const auto t = [] {
        sd::InfoModel mod =
            info(kAlign, "Align",
                 "Time-align up to four parallel signals by delaying faster lanes to match the "
                 "slowest connected lane.",
                 {"utility", "timing", "delay"});
        mod.width = 160;
        std::vector<sd::ParamModel> params;
        std::vector<sd::PortModel> ports;
        static const std::array<std::string, kAlignLanes> laneKeys = {"lane_1", "lane_2", "lane_3",
                                                                      "lane_4"};
        static const std::array<std::string, kAlignLanes> laneNames = {"Lane 1", "Lane 2", "Lane 3",
                                                                       "Lane 4"};
        static const std::array<std::string, kAlignLanes> inKeys = {"in_1", "in_2", "in_3", "in_4"};
        static const std::array<std::string, kAlignLanes> inNames = {"In 1", "In 2", "In 3",
                                                                     "In 4"};
        static const std::array<std::string, kAlignLanes> outKeys = {"out_1", "out_2", "out_3",
                                                                     "out_4"};
        static const std::array<std::string, kAlignLanes> outNames = {"Out 1", "Out 2", "Out 3",
                                                                      "Out 4"};
        for (std::size_t k = 0; k < static_cast<std::size_t>(kAlignLanes); ++k) {
            sd::ParamModel p =
                param(laneKeys[k].c_str(), laneNames[k].c_str(), Kind::Continuous, 0.0,
                      static_cast<double>(kMaxAlignDelay), 0.0, Unit::Samples,
                      "Delay applied to this lane in samples to match the slowest connected lane.");
            p.automatable = false;
            p.modulatable = false;
            p.output = true;
            params.push_back(std::move(p));
        }
        for (std::size_t k = 0; k < static_cast<std::size_t>(kAlignLanes); ++k)
            ports.push_back(port(inKeys[k].c_str(), inNames[k].c_str(), Signal::Audio, false,
                                 "Signal to align (audio or control, mono or poly)."));
        for (std::size_t k = 0; k < static_cast<std::size_t>(kAlignLanes); ++k) {
            const std::string help =
                "Time-aligned signal matching lane " + std::to_string(k + 1) + ".";
            ports.push_back(
                port(outKeys[k].c_str(), outNames[k].c_str(), Signal::Audio, true, help.c_str()));
        }
        return ModuleType::host(std::move(mod), std::move(params), std::move(ports));
    }();
    return t;
}

std::unique_ptr<Instance> make(std::shared_ptr<const ModuleType> type,
                               const Instance::Setup& setup) {
    if (!type) return nullptr;
    std::unique_ptr<HostModule> host;
    if (type->id() == kOut)
        host = std::make_unique<Out>();
    else if (type->id() == kIn)
        host = std::make_unique<In>();
    else if (type->id() == kNotes)
        host = std::make_unique<Notes>();
    else if (type->id() == kNotesOut)
        host = std::make_unique<NotesOut>();
    else if (type->id() == kTransport)
        host = std::make_unique<Transport>();
    else if (type->id() == kModOut)
        host = std::make_unique<ModOut>();
    else if (type->id() == kAlign)
        host = std::make_unique<Align>();
    else
        return nullptr;
    return Instance::make(std::move(type), std::move(host), setup);
}

// --- Out and In -------------------------------------------------------------------

void Out::process(const HostContext& ctx) SUPPLE_RT {
    if (!left_ || !right_) return;
    Instance& in = *ctx.instance;
    const script::Input& l = in.inputMember(0);
    const script::Input& r = in.inputMember(1);
    const script::Param& lv = in.paramMember(0);
    const bool stereo = r.connected();
    for (int i = 0; i < ctx.frames; ++i) {
        double a = 0.0, b = 0.0;
        for (int c = 0; c < l.channels(); ++c) a += l[c][i];
        if (stereo)
            for (int c = 0; c < r.channels(); ++c) b += r[c][i];
        else
            b = a;
        const double g = gainOf(lv.at(i));
        left_[ctx.offset + i] += static_cast<float>(a * g);
        right_[ctx.offset + i] += static_cast<float>(b * g);
    }
}

// --- Mod Out -------------------------------------------------------------------------

void ModOut::restart(Instance&) SUPPLE_RT {
    held_.fill(0.0);
    waits_.fill(0);
}

void ModOut::process(const HostContext& ctx) SUPPLE_RT {
    Instance& in = *ctx.instance;
    // A call starts on a grid point whatever the host's block size; one
    // that does not continues the interval, holding its value.
    const bool onGrid = ((ctx.position % kGrid) + kGrid) % kGrid == 0;
    for (int k = 0; k < kModOutInputs; ++k) {
        double& held = held_[static_cast<std::size_t>(k)];
        std::int64_t& waits = waits_[static_cast<std::size_t>(k)];
        double* const out = values_[static_cast<std::size_t>(k)];
        const auto take = [&](int frame) SUPPLE_RT {
            held = std::clamp(in.inputMember(k)[0][frame], -1.0, 1.0);
        };
        if (onGrid) take(0);
        int first = 0;
        if (waits >= 0 && waits < ctx.frames) {
            first = static_cast<int>(waits);
            if (out) std::fill_n(out + ctx.offset, first, held);
            take(first);
            waits = -1;
        } else if (waits >= 0) {
            waits -= ctx.frames;
        }
        if (out) std::fill_n(out + ctx.offset + first, ctx.frames - first, held);
    }
}

// --- Align ---------------------------------------------------------------------------

void Align::restart(Instance&) SUPPLE_RT { owned_.clear(); }

void Align::Lane::glide(script::Output& out, int width, int frame) SUPPLE_RT {
    const auto now = [&](std::size_t c) SUPPLE_RT {
        return static_cast<int>(c) < width ? out[static_cast<int>(c)][frame] : 0.0;
    };
    if (std::exchange(breaks, false)) {
        for (std::size_t c = 0; c < last.size(); ++c) step[c] = last[c] - now(c);
        gliding = glideFrames;
    }
    const double left = gliding > 0 ? static_cast<double>(--gliding) / glideFrames : 0.0;
    for (std::size_t c = 0; c < last.size(); ++c) {
        last[c] = now(c) + step[c] * left;
        if (static_cast<int>(c) < width) out[static_cast<int>(c)][frame] = last[c];
    }
    if (gliding == 0 && priming == 0) glideFrames = 0;
}

void Align::Lane::played(const script::Output& out, int width, int frames) SUPPLE_RT {
    if (frames <= 0) return;
    for (std::size_t c = 0; c < last.size(); ++c)
        last[c] = static_cast<int>(c) < width ? out[static_cast<int>(c)][frames - 1] : 0.0;
}

void Align::process(const HostContext& ctx) SUPPLE_RT {
    Instance& inst = *ctx.instance;
    State& st = state_ ? *state_ : owned_;
    for (int k = 0; k < kAlignLanes; ++k) {
        const script::Input& in = inst.inputMember(k);
        script::Output& out = inst.outputMember(k);
        Lane& lane = st.lanes[static_cast<std::size_t>(k)];
        const std::size_t delay = static_cast<std::size_t>(lane.delay);
        sd::ParamBinding::setReported(inst.paramMember(k), static_cast<double>(lane.delay));
        const int inCh = in.connected() ? std::clamp(in.channels(), 1, kChannels) : 1;
        if (delay == 0) {
            out.setChannels(inCh);
            for (int c = 0; c < inCh; ++c) {
                script::Channel dst = out[c];
                const script::InputChannel src = in[c];
                for (int i = 0; i < ctx.frames; ++i) dst[i] = src[i];
            }
            for (int i = 0; lane.glideFrames > 0 && i < ctx.frames; ++i) lane.glide(out, inCh, i);
            if (lane.glideFrames == 0) lane.played(out, inCh, ctx.frames);
            continue;
        }
        // A port has one width for a whole call. Choose it for the song grid,
        // including any change still in the line, so shorter calls agree.
        if (ctx.grid.offset == 0 || lane.gridWidth == 0) {
            const auto remaining = static_cast<std::size_t>(kGrid - ctx.grid.offset);
            lane.gridWidth = delay < remaining ? inCh : 1;
            auto pos = lane.write + lane.priming;
            if (pos >= delay) pos -= delay;
            for (auto j = lane.priming; j < std::min(delay, remaining); ++j) {
                lane.gridWidth = std::max<int>(lane.gridWidth, lane.widths[pos]);
                if (++pos == delay) pos = 0;
            }
        }
        out.setChannels(lane.gridWidth);
        for (int i = 0; i < ctx.frames; ++i) {
            const auto pos = lane.write;
            double* slot = lane.samples.data() + pos * kChannels;
            const int width = lane.priming ? 0 : lane.widths[pos];
            // Mono broadcasts across a polyphonic cable. Missing voices of a
            // polyphonic frame, and frames before the first write, are silent.
            for (int c = 0; c < lane.gridWidth; ++c)
                out[c][i] = width == 1 ? slot[0] : c < width ? slot[c] : 0.0;
            for (int c = 0; c < inCh; ++c) slot[c] = in[c][i];
            lane.widths[pos] = static_cast<std::uint8_t>(inCh);
            if (lane.glideFrames > 0) lane.glide(out, lane.gridWidth, i);
            if (lane.priming && --lane.priming == 0) lane.breaks = lane.glideFrames > 0;
            lane.write = pos + 1 == delay ? 0 : pos + 1;
        }
        if (lane.glideFrames == 0) lane.played(out, lane.gridWidth, ctx.frames);
    }
}

void In::process(const HostContext& ctx) SUPPLE_RT {
    Instance& in = *ctx.instance;
    script::Output& l = in.outputMember(0);
    script::Output& r = in.outputMember(1);
    l.setChannels(1);
    r.setChannels(1);
    if (!left_ || !right_) return;
    const script::Param& lv = in.paramMember(0);
    for (int i = 0; i < ctx.frames; ++i) {
        const double g = gainOf(lv.at(i));
        l[0][i] = static_cast<double>(left_[ctx.offset + i]) * g;
        r[0][i] = static_cast<double>(right_[ctx.offset + i]) * g;
    }
}

// --- Notes --------------------------------------------------------------------------

void Notes::prepare(Instance& instance) {
    restart(instance);
    triggerFrames_ =
        std::max(1, static_cast<int>(std::lround(instance.setup().sampleRate * 0.001)));
}

void Notes::restart(Instance&) SUPPLE_RT {
    // As new: no voices, controllers at rest. The live generation stays, as
    // the host's count of its input changes.
    voice_ = {};
    stacked_ = 0;
    bend_ = modwheel_ = channelPressure_ = 0;
    sustain_ = endAll_ = endLive_ = false;
    bendLive_ = modwheelLive_ = pressureLive_ = sustainLive_ = false;
    lastMode_ = 0;
    trackSource_ = 0;
    endTrack_ = false;
    rotate_ = 0;
    clock_ = 0;
}

void Notes::endVoices() {
    for (Voice& v : voice_) v.held = v.sustained = false;
    stacked_ = 0;
    endAll_ = false;
}

void Notes::release(Voice& v) {
    if (sustain_ && v.held) v.sustained = true;
    v.held = false;
}

// The mono modes keep every held key, and voice 0 plays one of them.
void Notes::playStacked(int mode) {
    const Voice& chosen = stack_[static_cast<std::size_t>(monoChoice(mode))];
    Voice& v = voice_[0];
    v.key = chosen.key;
    v.live = chosen.live;
    v.source = chosen.source;
    v.noteId = chosen.noteId;
}

// Lets go of a held key; without a note id, of its first note. An id alone names a note: an edit of
// the harmony may have moved its note-off to another key.
bool Notes::unstack(int key, std::uint64_t source, std::optional<int> noteId) {
    const auto end = stack_.begin() + stacked_;
    const bool named = noteId && *noteId >= 0;
    const auto at = std::find_if(stack_.begin(), end, [&](const Voice& v) {
        return (named || v.key == key) && v.source == source && (!noteId || v.noteId == *noteId);
    });
    if (at == end) return false;
    std::copy(at + 1, end, at);
    --stacked_;
    return true;
}

void Notes::onMono(const Voice& note, int mode) {
    unstack(note.key, note.source, note.noteId);
    if (stacked_ == static_cast<int>(stack_.size())) return;
    stack_[static_cast<std::size_t>(stacked_++)] = note;
    const Voice& chosen = stack_[static_cast<std::size_t>(monoChoice(mode))];
    Voice& v = voice_[0];
    const bool legato = v.held || v.sustained;
    if (chosen.key != v.key || !legato) {
        v.velocity = chosen.velocity;
        v.trigger = triggerFrames_;
        if (!legato) v.pressure = 0;
    }
    playStacked(mode);
    v.held = true;
    v.sustained = false;
    v.age = ++clock_;
}

// The voice a note plays: with reuse (mode 1) the one that played its key,
// else a free one, else the oldest.
int Notes::voiceFor(const Voice& note, int voices, int mode) const {
    const auto at = [&](int c) -> const Voice& { return voice_[static_cast<std::size_t>(c)]; };
    if (mode == 1)
        for (int c = voices - 1; c >= 0; --c)
            if (at(c).key == note.key &&
                (!at(c).held || (at(c).source == note.source && at(c).noteId == note.noteId)))
                return c;
    const int start = mode == 0 ? rotate_ % voices : 0;
    for (int k = 0; k < voices; ++k) {
        const int c = (start + k) % voices;
        if (!at(c).held && !at(c).sustained) return c;
    }
    int oldest = 0;
    for (int c = 1; c < voices; ++c)
        if (at(c).age < at(oldest).age) oldest = c;
    return oldest;
}

void Notes::on(const Voice& note, int voices, int mode) {
    if (mode >= 3) return onMono(note, mode);
    const int chosen = voiceFor(note, voices, mode);
    rotate_ = (chosen + 1) % voices;
    Voice& v = voice_[static_cast<std::size_t>(chosen)];
    const int gap = v.held || v.sustained ? 1 : v.gap;  // retaken: the gate drops for a frame
    v = note;
    v.held = true;
    v.gap = gap;
    v.age = ++clock_;
    v.trigger = triggerFrames_;
}

void Notes::off(int key, int mode, std::uint64_t source, int noteId) {
    if (mode >= 3) {
        if (!unstack(key, source, noteId < 0 ? std::nullopt : std::optional(noteId))) return;
        if (stacked_ == 0)
            release(voice_[0]);
        else
            playStacked(mode);
        return;
    }
    for (Voice& v : voice_)
        if (v.held && v.source == source && (noteId < 0 ? v.key == key : v.noteId == noteId))
            release(v);
}

void Notes::endOthers(std::span<const int> notes) SUPPLE_RT {
    const auto gone = [&](const Voice& v) SUPPLE_RT {
        return v.source == 0 && std::find(notes.begin(), notes.end(), v.noteId) == notes.end();
    };
    if (lastMode_ >= 3) {
        for (int i = stacked_; i-- > 0;)
            if (const Voice v = stack_[static_cast<std::size_t>(i)]; gone(v))
                off(v.key, lastMode_, v.source, v.noteId);
        return;
    }
    for (Voice& v : voice_)
        if (v.held && gone(v)) release(v);
}

void Notes::handle(const MidiEvent& e, int voices, int mode) {
    const int type = e.status & 0xF0;
    const int key = e.data1 & 0x7F;
    if (type == 0x90 && e.data2 > 0) {
        Voice note;
        note.key = key;
        note.velocity = (e.data2 & 0x7F) / 127.0;
        note.live = e.live;
        note.source = e.source;
        note.noteId = e.noteId;
        on(note, voices, mode);
    } else if (type == 0x80 || type == 0x90) {
        off(key, mode, e.source, e.noteId);
    } else if (type == 0xA0) {
        // By its key, or where its note has kept another through an edit, by its id.
        const auto holds = [&](const Voice& v) {
            return v.source == e.source && (v.held || v.sustained);
        };
        const bool named =
            e.noteId >= 0 && std::any_of(voice_.begin(), voice_.end(), [&](const Voice& v) {
                return holds(v) && v.noteId == e.noteId && v.key != key;
            });
        for (Voice& v : voice_)
            if (holds(v) && (named ? v.noteId == e.noteId : v.key == key))
                v.pressure = (e.data2 & 0x7F) / 127.0;
    } else if (type == 0xB0) {
        if (key == 1) {
            modwheel_ = (e.data2 & 0x7F) / 127.0;
            modwheelLive_ = e.live;
        }
        if (key == 64) {
            sustain_ = e.data2 >= 64;
            sustainLive_ = e.live;
            if (!sustain_)
                for (Voice& v : voice_) v.sustained = false;
        }
        if (key == 121) {  // all controllers go back to rest
            bend_ = modwheel_ = channelPressure_ = 0;
            sustain_ = false;
            bendLive_ = modwheelLive_ = pressureLive_ = sustainLive_ = e.live;
            for (Voice& v : voice_) {
                v.sustained = false;
                v.pressure = 0;
            }
        }
        // At once: a note of the same frame after it plays.
        if (key == 120 || key == 123) endVoices();
    } else if (type == 0xD0) {
        channelPressure_ = (e.data1 & 0x7F) / 127.0;
        pressureLive_ = e.live;
    } else if (type == 0xE0) {
        const int value = ((e.data2 & 0x7F) << 7) | (e.data1 & 0x7F);
        bend_ = std::clamp((value - 8192) / 8192.0, -1.0, 1.0);
        bendLive_ = e.live;
    }
}

// The live input went away or changed: end what it opened, as if every
// held key were let go and its controllers returned to rest. The
// timeline's voices and controllers keep their state.
void Notes::releaseLive(int mode) {
    if (sustainLive_ && sustain_) {
        sustain_ = false;
        for (Voice& v : voice_) v.sustained = false;
    }
    if (bendLive_) bend_ = 0;
    if (modwheelLive_) modwheel_ = 0;
    if (pressureLive_) channelPressure_ = 0;
    bendLive_ = modwheelLive_ = pressureLive_ = sustainLive_ = false;
    if (mode >= 3) {
        int kept = 0;
        for (int i = 0; i < stacked_; ++i)
            if (!stack_[static_cast<std::size_t>(i)].live)
                stack_[static_cast<std::size_t>(kept++)] = stack_[static_cast<std::size_t>(i)];
        stacked_ = kept;
        Voice& v = voice_[0];
        if (!v.live) return;
        if (stacked_ == 0) {
            v.held = v.sustained = v.live = false;
            return;
        }
        playStacked(mode);
        return;
    }
    for (Voice& v : voice_)
        if (v.live) v.held = v.sustained = v.live = false;
}

int Notes::monoChoice(int mode) const SUPPLE_RT {
    int chosen = stacked_ - 1;
    for (int i = 0; i < stacked_; ++i) {
        const int key = stack_[static_cast<std::size_t>(i)].key;
        const int current = stack_[static_cast<std::size_t>(chosen)].key;
        if ((mode == 4 && key <= current) || (mode == 5 && key >= current)) chosen = i;
    }
    return chosen;
}
void Notes::endSource(std::uint64_t source) SUPPLE_RT { retainSource(source, {}); }
void Notes::cutSource(std::uint64_t source) SUPPLE_RT {
    Voice& mono = voice_[0];
    for (Voice& v : voice_)
        if (v.source == source && (v.held || v.sustained)) v.gap = 1;
    const bool leaves = mono.gap > 0;
    endSource(source);
    if (lastMode_ < 3 || !leaves || !mono.held) return;
    mono.velocity = stack_[static_cast<std::size_t>(monoChoice(lastMode_))].velocity;
    mono.trigger = triggerFrames_;
}
bool Notes::holds(std::uint64_t source) const SUPPLE_RT {
    for (const Voice& v : voice_)
        if (v.source == source && (v.held || v.sustained)) return true;
    for (int i = 0; i < stacked_; ++i)
        if (stack_[static_cast<std::size_t>(i)].source == source) return true;
    return false;
}
void Notes::retainSource(std::uint64_t source, std::span<const int> notes) SUPPLE_RT {
    prune(source, notes, {});
}
void Notes::retainRoutes(std::span<const std::uint64_t> routes) SUPPLE_RT {
    prune(UINT64_MAX, {}, routes);
}
void Notes::prune(std::uint64_t source, std::span<const int> notes,
                  std::span<const std::uint64_t> routes) SUPPLE_RT {
    const auto keep = [&](const Voice& voice) {
        if (source == UINT64_MAX)
            return voice.source < 2 ||
                   std::find(routes.begin(), routes.end(), voice.source) != routes.end();
        return voice.source != source ||
               std::find(notes.begin(), notes.end(), voice.noteId) != notes.end();
    };
    const bool replace = !keep(voice_[0]);
    int kept = 0;
    for (int i = 0; i < stacked_; ++i)
        if (keep(stack_[static_cast<std::size_t>(i)]))
            stack_[static_cast<std::size_t>(kept++)] = stack_[static_cast<std::size_t>(i)];
    stacked_ = kept;
    for (auto& voice : voice_)
        if (!keep(voice)) voice.held = voice.sustained = false;
    if (lastMode_ >= 3 && stacked_ && replace) {
        playStacked(lastMode_);
        voice_[0].held = true;
    }
}

void Notes::process(const HostContext& ctx) SUPPLE_RT {
    Instance& in = *ctx.instance;
    const int voices = std::clamp(in.paramMember(0).index(), 1, kChannels);
    const int mode = std::clamp(in.paramMember(1).index(), 0, 5);
    lastMode_ = mode;
    const double range = in.paramMember(2).value();
    const int poly = mode >= 3 ? 1 : voices;
    script::Output& pitch = in.outputMember(0);
    script::Output& gate = in.outputMember(1);
    script::Output& velocity = in.outputMember(2);
    script::Output& pressure = in.outputMember(3);
    script::Output& retrigger = in.outputMember(4);
    script::Output& bend = in.outputMember(5);
    script::Output& modwheel = in.outputMember(6);
    for (script::Output* o : {&pitch, &gate, &velocity, &pressure, &retrigger})
        o->setChannels(poly);
    bend.setChannels(1);
    modwheel.setChannels(1);
    std::size_t next = 0;
    while (next < events_.size() && events_[next].frame < static_cast<std::uint32_t>(ctx.offset))
        ++next;
    for (int i = 0; i < ctx.frames; ++i) {
        if (endTrack_) {
            endSource(0);
            endTrack_ = false;
        }
        if (endAll_) endVoices();
        if (endLive_) {
            releaseLive(mode);
            endLive_ = false;
        }
        while (next < events_.size() &&
               events_[next].frame <= static_cast<std::uint32_t>(ctx.offset + i))
            handle(events_[next++], voices, mode);
        for (int c = 0; c < poly; ++c) {
            Voice& v = voice_[static_cast<std::size_t>(c)];
            const double key = v.key < 0 ? 60.0 : static_cast<double>(v.key);
            pitch[c][i] = (key - 60.0) / 12.0 + bend_ * range / 12.0;
            gate[c][i] = (v.held || v.sustained) && v.gap == 0 ? 1.0 : 0.0;
            if (v.gap > 0) --v.gap;
            velocity[c][i] = v.velocity;
            pressure[c][i] = std::max(v.pressure, channelPressure_);
            retrigger[c][i] = v.trigger > 0 ? 1.0 : 0.0;
            if (v.trigger > 0) --v.trigger;
        }
        bend[0][i] = bend_;
        modwheel[0][i] = modwheel_;
    }
}

// --- Transport ------------------------------------------------------------------------

void Transport::restart(Instance&) SUPPLE_RT {
    expected_ = 0;
    wasPlaying_ = false;
    lastTicks_ = -1;
    barAt_ = beatAt_ = kNoneYet;
    reset_ = bar_ = beat_ = clock_ = 0;
    low_ = false;
}

void Transport::rewind() SUPPLE_RT {
    low_ = reset_ > 0 || bar_ > 0 || beat_ > 0 || clock_ > 0;
    reset_ = bar_ = beat_ = clock_ = 0;
}

void Transport::prepare(Instance& instance) {
    restart(instance);
    triggerFrames_ =
        std::max(1, static_cast<int>(std::lround(instance.setup().sampleRate * 0.001)));
}

void Transport::process(const HostContext& ctx) SUPPLE_RT {
    Instance& in = *ctx.instance;
    const script::Transport& t = ctx.grid;
    const int division =
        std::clamp(in.paramMember(0).index(), 0, static_cast<int>(std::size(kDivisions)) - 1);
    const double step = kDivisions[division].beats;
    const double swing = std::clamp(in.paramMember(1).value(), 0.0, 0.75);
    const double rate = in.setup().sampleRate;
    const double perFrame = t.playing ? t.tempo / 60.0 / rate : 0.0;
    const double beatLen = 4.0 / std::max(1, t.timeSigDenominator);
    const double barLen = std::max(1, t.timeSigNumerator) * beatLen;
    script::Output* outs[8];
    for (int k = 0; k < 8; ++k) {
        outs[k] = &in.outputMember(k);
        outs[k]->setChannels(1);
    }
    const double startBeat = t.beats + t.offset * perFrame;  // where this block starts
    const bool jumped = t.playing && wasPlaying_ &&
                        std::abs(startBeat - expected_) > 1e-9 * (1 + std::abs(startBeat));
    if (t.playing && (!wasPlaying_ || jumped)) {
        reset_ = triggerFrames_;
        lastTicks_ = -1;
        barAt_ = beatAt_ = kNoneYet;
    }
    for (int i = 0; i < ctx.frames; ++i) {
        const double beat = t.beats + (t.offset + i) * perFrame;
        const double inBar = beat - t.barStart;
        double barPhase = std::fmod(inBar, barLen) / barLen;
        if (barPhase < 0) barPhase += 1.0;
        double beatPhase = std::fmod(inBar, beatLen) / beatLen;
        if (beatPhase < 0) beatPhase += 1.0;
        if (t.playing) {
            // Fire when a new bar, beat or division begins, or on the first
            // frame when playback starts on one. Bars and beats are told
            // apart by the song position they begin at: t.barStart moves
            // when a bar line falls on the grid, so a count from it does
            // not. The timeline may place a bar line a rounding error after
            // the frame it is on.
            const double since = std::max(0.0, inBar);
            const double barAt = t.barStart + std::floor(since / barLen) * barLen;
            const double beatAt = t.barStart + std::floor(since / beatLen) * beatLen;
            const double k = std::floor(beat / step);
            const double frac = beat / step - k;
            const bool odd = std::fmod(k, 2.0) != 0.0;
            const double ticks = k + (frac >= (odd ? swing : 0.0) ? 1.0 : 0.0);
            const double eps = perFrame * 0.5;
            if (barAt_ == kNoneYet ? beat < barAt + eps : barAt > barAt_ + eps)
                bar_ = triggerFrames_;
            if (beatAt_ == kNoneYet ? beat < beatAt + eps : beatAt > beatAt_ + eps)
                beat_ = triggerFrames_;
            if (lastTicks_ < 0 ? (!odd && frac * step < eps) : ticks != lastTicks_)
                clock_ = triggerFrames_;
            barAt_ = barAt;
            beatAt_ = beatAt;
            lastTicks_ = ticks;
        }
        (*outs[0])[0][i] = t.playing ? 1.0 : 0.0;
        const bool low = std::exchange(low_, false);
        int* const left[4] = {&reset_, &bar_, &beat_, &clock_};
        for (int k = 0; k < 4; ++k) {
            const bool high = *left[k] > 0 && !low;
            (*outs[k + 1])[0][i] = high ? 1.0 : 0.0;
            if (high) --*left[k];
        }
        (*outs[5])[0][i] = barPhase;
        (*outs[6])[0][i] = beatPhase;
        (*outs[7])[0][i] = t.tempo / 300.0;
    }
    expected_ = t.beats + (t.offset + ctx.frames) * perFrame;
    wasPlaying_ = t.playing;
}

}  // namespace supple::rack::host
