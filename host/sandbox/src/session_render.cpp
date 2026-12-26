// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A session's renders: what is played through the chain, and the files that come of it.
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include "session_impl.h"
#include "supple/base/files.h"

namespace supple::sandbox {

namespace fs = std::filesystem;

// --- timing ------------------------------------------------------------------------

std::int64_t ticksToSamples(std::int64_t ticks, int ppq, double tempo, double sampleRate) {
    return std::llround(static_cast<double>(ticks) * 60.0 * sampleRate /
                        (tempo * static_cast<double>(ppq)));
}

std::vector<TimedEvent> sequenceEvents(const midi::Sequence& seq, double tempo, double sampleRate) {
    // Order at one sample: note-offs, then controls, then note-ons (so a
    // controller set "at" a note start applies to it).
    struct Item {
        std::int64_t sample;
        int rank;  // 0 off, 1 control, 2 on, 3 key pressure
        TimedEvent ev;
    };
    std::vector<Item> items;
    items.reserve(seq.notes.size() * 2 + seq.controls.size());
    std::int32_t noteId = 0;
    for (const midi::Note& n : seq.notes) {
        const std::int64_t on = ticksToSamples(n.start, seq.ppq, tempo, sampleRate);
        // A zero-length note still sounds for one sample, so its off never
        // precedes its own on.
        const std::int64_t off =
            std::max(on + 1, ticksToSamples(n.start + n.length, seq.ppq, tempo, sampleRate));
        TimedEvent e;
        e.target = 0;
        e.event.channel = n.channel;
        e.event.key = n.pitch;
        e.event.noteId = noteId++;
        e.event.velocity = n.velocity / 127.0;
        e.sample = on;
        e.event.kind = host::Event::Kind::NoteOn;
        items.push_back({on, 2, e});
        e.sample = off;
        e.event.kind = host::Event::Kind::NoteOff;
        e.event.velocity = n.offVelocity / 127.0;
        items.push_back({off, 0, e});
    }
    auto b7 = [](std::int32_t v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 127)); };
    for (const midi::Control& c : seq.controls) {
        TimedEvent e;
        e.target = 0;
        e.sample = ticksToSamples(c.tick, seq.ppq, tempo, sampleRate);
        e.event.kind = host::Event::Kind::Midi;
        const auto ch = static_cast<std::uint8_t>(c.channel & 0x0f);
        switch (c.kind) {
            case midi::ControlKind::CC:
                e.event.midi[0] = static_cast<std::uint8_t>(0xb0 | ch);
                e.event.midi[1] = b7(c.number);
                e.event.midi[2] = b7(c.value);
                break;
            case midi::ControlKind::ProgramChange:
                e.event.midi[0] = static_cast<std::uint8_t>(0xc0 | ch);
                e.event.midi[1] = b7(c.value);
                break;
            case midi::ControlKind::ChannelPressure:
                e.event.midi[0] = static_cast<std::uint8_t>(0xd0 | ch);
                e.event.midi[1] = b7(c.value);
                break;
            case midi::ControlKind::PolyPressure:
                e.event.midi[0] = static_cast<std::uint8_t>(0xa0 | ch);
                e.event.midi[1] = b7(c.number);
                e.event.midi[2] = b7(c.value);
                break;
            case midi::ControlKind::PitchBend: {
                const std::int32_t v = std::clamp(c.value, -8192, 8191) + 8192;
                e.event.midi[0] = static_cast<std::uint8_t>(0xe0 | ch);
                e.event.midi[1] = static_cast<std::uint8_t>(v & 0x7f);
                e.event.midi[2] = static_cast<std::uint8_t>((v >> 7) & 0x7f);
                break;
            }
        }
        items.push_back({e.sample, c.kind == midi::ControlKind::PolyPressure ? 3 : 1, e});
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.sample != b.sample) return a.sample < b.sample;
        return a.rank < b.rank;
    });
    std::vector<TimedEvent> out;
    out.reserve(items.size());
    for (auto& i : items) out.push_back(std::move(i.ev));
    return out;
}

// --- rendering -----------------------------------------------------------------------

Result<RenderResult> Session::renderThrough(std::span<host::Instance* const> chain,
                                            const RenderInput& input,
                                            const SessionSettings& settings) {
    if (chain.empty())
        return Error("render.empty_chain", "nothing to render through", {},
                     "load a plugin first (plugin.load)");
    if (!chain.front()) return Error("render.chain", "chain contains a null instance");
    if (!(settings.sampleRate >= 8000 && settings.sampleRate <= 384000))
        return Error("render.sample_rate", "sample rate out of range", {}, "use 8000 .. 384000 Hz");
    if (input.notes && input.audio)
        return Error("render.input", "give either notes or audio, not both");
    const double tempo = input.tempo.value_or(settings.tempo);
    if (!(tempo >= 1 && tempo <= 999))
        return Error("render.tempo", "tempo out of range", "/tempo", "1 .. 999 BPM");
    if (input.tailSeconds && !(*input.tailSeconds >= 0 && *input.tailSeconds <= 60))
        return Error("render.tail", "tail out of range", "/tail_s", "0 .. 60 seconds");
    if (input.seconds && !(*input.seconds > 0 && *input.seconds <= 600))
        return Error("render.length", "length out of range", "/seconds", "(0, 600] seconds");
    host::Instance& first = *chain.front();

    RenderRequest req;
    std::int64_t length = 0;
    if (input.notes) {
        if (!first.acceptsNotes())
            return Error("render.not_instrument", first.info().name + " does not accept notes", {},
                         "load an instrument first in the chain, or render audio_file input");
        const midi::Sequence& seq = *input.notes;
        if (seq.ppq < 1) return Error("render.input", "ppq must be positive");
        const long double maxTicks = (std::int64_t(1) << 25) * static_cast<long double>(tempo) *
                                     seq.ppq / (60 * static_cast<long double>(settings.sampleRate));
        if (seq.length < 0 || seq.length > maxTicks)
            return Error("render.too_long", "sequence length is negative or too long");
        for (const auto& n : seq.notes) {
            if (n.start < 0 || n.length < 0 || n.start > maxTicks || n.length > maxTicks - n.start)
                return Error("render.event_time", "note time is negative or too long");
        }
        for (const auto& c : seq.controls)
            if (c.tick < 0 || c.tick > maxTicks)
                return Error("render.event_time", "control time is negative or too long");
        req.events = sequenceEvents(seq, tempo, settings.sampleRate);
        std::int64_t endTicks = seq.length;
        for (const auto& n : seq.notes) endTicks = std::max(endTicks, n.start + n.length);
        for (const auto& c : seq.controls) endTicks = std::max(endTicks, c.tick);
        length = ticksToSamples(endTicks, seq.ppq, tempo, settings.sampleRate);
    }
    if (input.audio) {
        if (first.audioInputChannels() == 0)
            return Error("render.no_input",
                         first.info().name + " is an instrument and takes no audio", {},
                         "render notes through it, or remove it to process audio with effects");
        req.input = &*input.audio;
        length = static_cast<std::int64_t>(input.audio->frames());
    }
    if (input.seconds) length = std::llround(*input.seconds * settings.sampleRate);
    if (length <= 0 && !input.notes && !input.audio)
        return Error("render.length", "nothing to render", {},
                     "give notes, audio, or a length in seconds");
    req.lengthSamples = length;

    RenderSettings rs;
    rs.sampleRate = settings.sampleRate;
    rs.blockSize = settings.blockSize;
    rs.tempo = tempo;
    rs.numerator = settings.numerator;
    rs.denominator = settings.denominator;
    if (input.meter) {
        const auto& m = *input.meter;
        if (m.numerator < 1 || m.numerator > 64 || m.denominator < 1 || m.denominator > 64 ||
            !isPowerOfTwo(static_cast<unsigned>(m.denominator)))
            return Error("render.meter", "invalid meter", "/meter", "N/D, N 1..64, D a power of 2");
        rs.numerator = static_cast<std::uint16_t>(m.numerator);
        rs.denominator = static_cast<std::uint16_t>(m.denominator);
    }
    rs.tailLimitSeconds = input.tailSeconds.value_or(settings.tailLimitSeconds);
    return sandbox::render(chain, rs, req);
}

// A render's files: its WAV, its MIDI sidecar and its preview.
void removeRenderFiles(const RenderRecord& r) {
    std::error_code ec;
    fs::remove(r.path, ec);
    auto sidecar = r.path;
    sidecar.replace_extension(".midi.json");
    fs::remove(sidecar, ec);
    if (!r.previewPath.empty()) fs::remove(r.previewPath, ec);
}

Result<const RenderRecord*> Session::render(const RenderInput& input) {
    if (chain_.empty())
        return Error("render.empty_chain", "nothing to render through", {},
                     "load a plugin first (plugin.load)");
    std::vector<host::Instance*> chain;
    for (const auto& id : chain_) chain.push_back(instances_.at(id)->instance.get());
    auto result = renderThrough(chain, input, settings_);
    if (!result) return std::move(result).error();

    RenderRecord rec;
    rec.id = "rd_" + std::to_string(nextRender_++);
    rec.name = input.name;
    rec.path = options_.workdir / "renders" / (rec.id + ".wav");
    rec.sampleRate = result->audio.sampleRate;
    rec.frames = static_cast<std::int64_t>(result->audio.frames());
    rec.seconds = result->audio.seconds();
    rec.peakDbfs = result->peakDbfs;
    rec.latency = result->latency;
    rec.tailSeconds = static_cast<double>(result->tailSamples) / settings_.sampleRate;
    rec.tailCapped = result->tailCapped;
    rec.chain = chain_;
    rec.log = std::move(result->log);
    audio::WavOptions wav;
    wav.format = audio::SampleFormat::Float32;
    SUPPLE_TRY(audio::writeWav(rec.path, result->audio, wav));
    if (input.preview) {
        audio::WavOptions pcm;
        pcm.format = audio::SampleFormat::Pcm16;
        pcm.dither = true;
        pcm.ditherSeed = 1;  // deterministic: the same render gives the same bytes
        rec.previewPath = options_.workdir / "renders" / (rec.id + ".preview.wav");
        if (auto written = audio::writeWav(rec.previewPath, result->audio, pcm); !written) {
            std::error_code ec;
            fs::remove(rec.path, ec);
            return std::move(written).error();
        }
    }
    if (options_.recordMidi && input.notes) {
        json::Value midi = json::Value::object();
        midi["schema"] = "supple.render-midi/1.0";
        midi["ppq"] = input.notes->ppq;
        midi["length_ticks"] = input.notes->length;
        const auto meter =
            input.meter.value_or(midi::Meter{settings_.numerator, settings_.denominator});
        midi["meter"] = std::to_string(meter.numerator) + "/" + std::to_string(meter.denominator);
        midi["bar_meters"] = json::Value::array();
        for (const auto& m : input.barMeters)
            midi["bar_meters"].push_back(std::to_string(m.numerator) + "/" +
                                         std::to_string(m.denominator));
        midi["notes"] = json::Value::array();
        for (const auto& note : input.notes->notes) {
            auto n = json::Value::object({{"start", note.start},
                                          {"length", note.length},
                                          {"pitch", static_cast<int>(note.pitch)},
                                          {"velocity", static_cast<int>(note.velocity)},
                                          {"channel", static_cast<int>(note.channel)}});
            midi["notes"].push_back(std::move(n));
        }
        auto sidecar = rec.path;
        sidecar.replace_extension(".midi.json");
        auto saved = writeFileAtomic(sidecar, json::writeCanonical(midi));
        if (!saved) {
            removeRenderFiles(rec);
            return std::move(saved).error();
        }
    }
    const std::string id = rec.id;
    auto [it, inserted] = renders_.emplace(id, std::move(rec));
    (void)inserted;
    return &it->second;
}

Result<const RenderRecord*> Session::findRender(std::string_view id) const {
    auto it = renders_.find(std::string(id));
    if (it != renders_.end()) return &it->second;
    std::vector<std::string> ids;
    for (const auto& [rid, r] : renders_) ids.push_back(rid);
    return Error("sandbox.unknown_render", "no render '" + std::string(id) + "'", {},
                 ids.empty() ? "nothing has been rendered yet; use render"
                             : closestHint(id, ids, "session.get"));
}

RenderRecord* Session::mutableRender(std::string_view id) {
    auto it = renders_.find(std::string(id));
    return it == renders_.end() ? nullptr : &it->second;
}

// --- background renders ---------------------------------------------------------------

RenderRecord Session::reserveRender(std::string name) {
    RenderRecord rec;
    rec.id = "rd_" + std::to_string(nextRender_++);
    rec.name = std::move(name);
    rec.path = options_.workdir / "renders" / (rec.id + ".wav");
    return rec;
}

void Session::submitRender(RenderRecord record) {
    std::lock_guard lock(backgroundMutex_);
    backgroundRenders_.push_back(std::move(record));
}

void Session::adoptBackgroundRenders() {
    std::vector<RenderRecord> ready;
    {
        std::lock_guard lock(backgroundMutex_);
        ready.swap(backgroundRenders_);
    }
    for (auto& r : ready) {
        const std::string id = r.id;
        renders_[id] = std::move(r);
    }
}

}  // namespace supple::sandbox
