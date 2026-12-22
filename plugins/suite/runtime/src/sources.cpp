// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Random numbers, noise, oscillators and envelopes.
#include <cstdint>

#include "dsp/Envelope.h"
#include "dsp/Oscillators.h"
#include "runtime.h"
#include "supple/script.h"

namespace supple::script {

Random::Random() { new (storage_) dsp::Random(); }
void Random::seed(int seed) {
    as<dsp::Random>(storage_).reseed(static_cast<std::uint64_t>(static_cast<unsigned>(seed)));
}
double Random::next() { return as<dsp::Random>(storage_).uniform(); }
double Random::bipolar() { return as<dsp::Random>(storage_).bipolar(); }
double Random::gaussian() { return as<dsp::Random>(storage_).gaussian(); }
int Random::below(int n) {
    return n <= 0
               ? 0
               : static_cast<int>(as<dsp::Random>(storage_).below(static_cast<std::uint32_t>(n)));
}

Noise::Noise() { new (storage_) dsp::Noise(); }
void Noise::seed(int seed) {
    as<dsp::Noise>(storage_).reseed(static_cast<std::uint64_t>(static_cast<unsigned>(seed)));
}
double Noise::white() { return as<dsp::Noise>(storage_).white(); }
double Noise::pink() { return as<dsp::Noise>(storage_).pink(); }
double Noise::brown() { return as<dsp::Noise>(storage_).brown(); }

Oscillator::Oscillator() { new (storage_) dsp::Oscillator(); }
void Oscillator::setShape(Shape shape) {
    as<dsp::Oscillator>(storage_).setShape(
        static_cast<dsp::Oscillator::Shape>(static_cast<int>(shape)));
}
void Oscillator::setFrequency(double hz) {
    as<dsp::Oscillator>(storage_).setFrequency(hz, detail::rate());
}
void Oscillator::setPulseWidth(double width) { as<dsp::Oscillator>(storage_).setPulseWidth(width); }
void Oscillator::setPhase(double phase) { as<dsp::Oscillator>(storage_).setPhase(phase); }
double Oscillator::phase() const { return as<dsp::Oscillator>(storage_).phase(); }
double Oscillator::next() { return as<dsp::Oscillator>(storage_).tick(); }

// Constructors depend on nothing but the type: a new object is the same
// whatever is running (the code generator may copy a constructed one).
Adsr::Adsr() { new (storage_) dsp::Adsr(); }
void Adsr::set(double attackMs, double decayMs, double sustain, double releaseMs) {
    as<dsp::Adsr>(storage_).setTimes(attackMs, decayMs, sustain, releaseMs, detail::rate());
}
void Adsr::setCurves(double attack, double decayRelease) {
    as<dsp::Adsr>(storage_).setCurves(attack, decayRelease);
}
void Adsr::gate(bool on) { as<dsp::Adsr>(storage_).gate(on); }
void Adsr::retrigger() { as<dsp::Adsr>(storage_).retrigger(); }
void Adsr::kill() { as<dsp::Adsr>(storage_).kill(); }
double Adsr::next() { return as<dsp::Adsr>(storage_).tick(); }
double Adsr::level() const { return as<dsp::Adsr>(storage_).level(); }
bool Adsr::active() const { return as<dsp::Adsr>(storage_).active(); }

}  // namespace supple::script
