// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The DSP of the test plugins (Catalog.h). The effect is a gain, a low cut
// and a ducker keyed by the sidechain, whose extra output carries what was
// taken away; its lookahead delays the sound and is reported as latency. The
// instrument is eight sines with an envelope, and the note effect sends each
// note an octave up and MIDI as it came.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Catalog.h"
#include "core/Dsp.h"
#include "core/ParamValues.h"
#include "core/ProcessorBase.h"
#include "dsp/Envelope.h"
#include "dsp/Filters.h"
#include "dsp/Voices.h"

namespace product {

class Processor : public supple::ProcessorBase<Processor> {
  public:
    static constexpr int kVoices = 8;
    static constexpr bool kOverlappingNotes = true;
    static constexpr bool kOfflineMode = true;

    explicit Processor(const supple::DefinitionPtr& definition)
        : instrument_(definition->info().instrument()), octave_(definition->info().noteEffect()), level_(definition->params().find(kLevel)) {}

    int voiceCount() const { return instrument_ ? voices_.voiceCount() : 0; }

    void prepare(const supple::ProcessSetup& setup, const supple::ParamValues& v) {
        sampleRate_ = setup.sampleRate;
        for (auto* s : {&input_, &output_, &mix_, &gain_}) s->setTime(20.0, sampleRate_);
        voices_.prepare(sampleRate_);
        latency_ = instrument_ || octave_ ? 0 : lookahead(v);
        const auto channels = static_cast<std::size_t>(setup.channels);
        channels_.assign(channels, {});
        for (Channel& c : channels_) {
            c.delay.prepare(latency_);
            c.dry.prepare(latency_);
        }
    }

    int latencySamples() const { return latency_; }
    int maxLatencySamples() const { return static_cast<int>(0.01 * sampleRate_) + 1; }
    std::uint32_t tailSamples() const {
        return static_cast<std::uint32_t>(std::ceil((instrument_ ? release_ : 0.05) * sampleRate_));
    }
    // An effect's ducker is back at 1: it lands there from a billionth away.
    std::uint32_t settleSamples() const {
        return static_cast<std::uint32_t>(std::ceil((instrument_ ? 0.0 : duckSeconds_ * std::log(1e9)) * sampleRate_));
    }
    bool busy() const {
        for (int k = 0; k < kVoices; ++k)
            if (voices_[k].active) return true;
        return false;
    }

    void reset() {
        frame_ = 0;
        duck_ = 1.0;
        for (Channel& c : channels_) {
            c.first = c.second = {};
            c.delay.clear();
            c.dry.clear();
        }
        voices_.reset(*this);
        sound_.fill(Voice{});
    }

    void update(const supple::ParamValues& v) {
        frame_ = 0;
        if (octave_) return;
        const bool snap = v.initial();
        if (instrument_) {
            gain_.set(v.gain(kLevel), snap);
            levelDb_ = v[kLevel];
            release_ = v[kDecay] * 0.001;
            for (Voice& s : sound_) {
                s.envelope.setTimes(v[kAttack], 1.0, 1.0, v[kDecay], sampleRate_);
                s.level = levelOffset(s.modulation);
            }
            if (const auto mode = static_cast<Voices::Mode>(v.choice(kMode)); mode != voices_.mode()) {
                voices_.setMode(mode, *this);
                noteNamesChanged();
            }
            voices_.setGlide(v[kGlide]);
            return;
        }
        input_.set(v.gain(kInput), snap);
        output_.set(v.gain(kOutput), snap);
        mix_.set(v[kMix], snap);
        cutOn_ = v.on(kCutOn);
        steep_ = v.choice(kSlope) == 1;
        passes_ = v.choice(kPasses);
        cut_ = supple::dsp::Biquad::highpass(v[kCut], 0.7071, sampleRate_);
        threshold_ = supple::dsp::dbToGain(v[kThreshold]);
        duckSeconds_ = 0.001 * v[kRelease];
        recover_ = 1.0 - std::exp(-1.0 / (duckSeconds_ * sampleRate_));
    }

    void note(const supple::NoteEvent& e) {
        frame_ = 0;
        if (octave_) {
            supple::NoteEvent up = e;
            if (up.key >= 0) up.key = static_cast<std::int16_t>(up.key + 12);
            sendNote(up);
            if (e.type != supple::NoteEvent::Type::On) noteEnded(e);
            return;
        }
        voices_.note(e, *this);
    }
    void midi(const supple::MidiMessage& m) {
        frame_ = 0;
        if (octave_) return sendMidi(m);
        voices_.midi(m, *this);
    }
    void noteExpression(const supple::NoteExpression& x) {
        using Type = supple::NoteExpression::Type;
        for (int k = 0; k < kVoices; ++k) {
            if (!voices_[k].active || !x.address.matches(voices_[k].note)) continue;
            if (x.type == Type::Tuning) sound_[at(k)].tuning = x.value;
            if (x.type == Type::Volume) sound_[at(k)].volume = std::clamp(x.value, 0.0, 4.0);
        }
    }
    void noteModulation(const supple::NoteModulation& m) {
        if (m.id != kLevel) return;
        for (int k = 0; k < kVoices; ++k) {
            if (!voices_[k].active || !m.address.matches(voices_[k].note)) continue;
            sound_[at(k)].modulation = m.amount;
            sound_[at(k)].level = levelOffset(m.amount);
        }
    }

    void process(supple::Block& b) {
        if (instrument_)
            play(b);
        else if (!octave_)
            shape(b);
    }

    // The mode names the lowest key, so that names follow a parameter.
    static void noteNames(const supple::Definition& d, const supple::ParamValues& v, supple::NoteNames& names) {
        if (!d.info().instrument()) return;
        names.add(0, d.params().find(kMode)->labels[v.choice(kMode)]);
        names.add(127, "Top");
    }

    // --- what the voice manager asks of the sound (dsp/Voices.h) ---------------

    void voiceStart(int k, bool retrigger) {
        Voice& v = sound_[at(k)];
        const auto envelope = v.envelope;
        const double phase = v.phase;
        v = {};
        v.envelope = envelope;
        v.phase = phase;
        v.level = levelOffset(0.0);
        if (retrigger) v.envelope.gate(true);
    }
    void voiceRelease(int k) { sound_[at(k)].envelope.gate(false); }
    void voiceStop(int k) { sound_[at(k)].envelope.kill(); }
    void voiceEnded(const supple::NoteEvent& note) { noteEnded(note, frame_); }

  private:
    using Voices = supple::dsp::Voices<kVoices>;
    struct Voice {
        supple::dsp::Adsr envelope;
        double phase = 0.0, tuning = 0.0, volume = 1.0, modulation = 0.0, level = 1.0;
    };
    struct Channel {
        supple::dsp::Biquad::State first, second;
        supple::dsp::DelayLine delay, dry;
    };

    static std::size_t at(int k) { return static_cast<std::size_t>(k); }

    int lookahead(const supple::ParamValues& v) const {
        constexpr double seconds[] = {0.0, 0.002, 0.01};
        return static_cast<int>(std::lround(seconds[v.choice(kLookahead)] * sampleRate_));
    }

    // The gain a note's own modulation of Level adds to everyone's.
    double levelOffset(double amount) const {
        if (amount == 0.0 || !level_) return 1.0;
        return supple::dsp::dbToGain(supple::modulatedPlain(*level_, levelDb_, amount) - levelDb_);
    }

    void shape(supple::Block& b) {
        const double* tilt = b.smoothed(kTilt);
        for (int i = 0; i < b.frames; ++i) {
            const double in = input_.next(), out = output_.next(), mix = mix_.next();
            double key = 0.0;
            if (b.sidechain)
                for (int c = 0; c < b.channels; ++c) key = std::max(key, std::fabs(b.sidechain[c][i]));
            duck_ = key > threshold_ ? threshold_ / key : duck_ + (1.0 - duck_) * recover_;
            if (1.0 - duck_ < 1e-9) duck_ = 1.0;  // land exactly
            for (int c = 0; c < b.channels; ++c) {
                Channel& ch = channels_[at(c)];
                const double dry = ch.dry.process(b.channel(c)[i], latency_);
                double x = b.channel(c)[i] * in;
                const double once = cut_.tick(ch.first, x), twice = cut_.tick(ch.second, once);
                if (cutOn_) x = steep_ ? twice : once;
                for (int k = 0; k < passes_; ++k) x = std::tanh(x);
                x *= 1.0 + tilt[i] * (c == 0 ? 0.5 : -0.5);
                if (b.auxOutputs > 0) b.aux(0)[c][i] = x * (1.0 - duck_);
                const double wet = ch.delay.process(x * duck_, latency_);
                b.channel(c)[i] = (mix == 1.0 ? wet : dry + (wet - dry) * mix) * out;
            }
        }
        setOutput(kReduction, std::max(-60.0, supple::dsp::gainToDb(duck_, -60.0)));
    }

    void play(supple::Block& b) {
        for (int i = 0; i < b.frames; ++i) {
            frame_ = i;
            voices_.tick();
            double sum = 0.0;
            for (int k = 0; k < kVoices; ++k) {
                if (!voices_[k].active) continue;
                Voice& v = sound_[at(k)];
                const double envelope = v.envelope.tick();
                if (!v.envelope.active()) {
                    voices_.finished(k, *this);
                    continue;
                }
                const double hz = 440.0 * std::exp2((voices_.pitch(k) - 69.0 + v.tuning) / 12.0);
                sum += std::sin(2.0 * supple::dsp::kPi * v.phase) * envelope * voices_[k].velocity * v.volume *
                       v.level;
                v.phase += hz / sampleRate_;
                v.phase -= std::floor(v.phase);
            }
            const double y = 0.3 * sum * gain_.next();
            for (int c = 0; c < b.channels; ++c) b.channel(c)[i] = y;
        }
    }

    const bool instrument_, octave_;
    const supple::ParamDef* const level_;
    double sampleRate_ = 48000.0;
    int frame_ = 0;  // the sample being rendered, for note ends

    supple::dsp::Smoother input_, output_, mix_, gain_;
    supple::dsp::Biquad cut_;
    std::vector<Channel> channels_;
    bool cutOn_ = false, steep_ = false;
    int passes_ = 0, latency_ = 0;
    double threshold_ = 1.0, recover_ = 1.0, duck_ = 1.0, duckSeconds_ = 0.0;

    Voices voices_;
    std::array<Voice, kVoices> sound_{};
    double levelDb_ = 0.0, release_ = 0.1;
};

}  // namespace product
