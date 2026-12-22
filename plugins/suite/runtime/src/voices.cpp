// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// An instrument's voices, through the bank its instance has.
#include <algorithm>
#include <cmath>

#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

namespace {
// The bank that has voice v, or null (and the index reported when it is out
// of range).
detail::VoiceBank* bankFor(detail::Instance* in, int v) {
    detail::VoiceBank* bank = in ? in->voices : nullptr;
    if (!bank) return nullptr;
    if (v < 0 || v >= bank->count()) {
        detail::outOfRange(0);
        return nullptr;
    }
    return bank;
}
}  // namespace

int Instrument::voiceCount() const {
    const detail::VoiceBank* bank = instance_ ? instance_->voices : nullptr;
    return bank ? bank->count() : 0;
}
bool Instrument::voicePlaying(int v) const {
    const detail::VoiceBank* bank = bankFor(instance_, v);
    return bank && bank->playing(v);
}
int Instrument::voiceKey(int v) const {
    const detail::VoiceBank* bank = bankFor(instance_, v);
    return bank ? bank->key(v) : 0;
}
int Instrument::voiceChannel(int v) const {
    const detail::VoiceBank* bank = bankFor(instance_, v);
    return bank ? bank->channel(v) : 0;
}
double Instrument::voiceVelocity(int v) const {
    const detail::VoiceBank* bank = bankFor(instance_, v);
    return bank ? bank->velocity(v) : 0.0;
}
double Instrument::voicePitch(int v, int i) const {
    const detail::VoiceBank* bank = bankFor(instance_, v);
    return bank ? bank->pitch(v, i) : 0.0;
}
double Instrument::voiceHz(int v, int i) const { return mtof(voicePitch(v, i)); }
namespace {
double expressionOf(detail::Instance* instance, int v, int which, double neutral) {
    const detail::VoiceBank* bank = bankFor(instance, v);
    return bank ? bank->expression(v, which) : neutral;
}
}  // namespace
double Instrument::voiceVolume(int v) const { return expressionOf(instance_, v, 0, 1.0); }
double Instrument::voicePan(int v) const { return expressionOf(instance_, v, 1, 0.5); }
double Instrument::voiceVibrato(int v) const { return expressionOf(instance_, v, 3, 0.0); }
double Instrument::voiceExpression(int v) const { return expressionOf(instance_, v, 4, 0.0); }
double Instrument::voiceBrightness(int v) const { return expressionOf(instance_, v, 5, 0.0); }
double Instrument::voicePressure(int v) const { return expressionOf(instance_, v, 6, 0.0); }

// An instrument's voices, through the instance whose hook is running.
double Param::forVoice(int v) const {
    const detail::VoiceBank* bank = bankFor(detail::current(), v);
    return bank && slot_ >= 0 ? bank->modulated(slot_, v, value_) : value_;
}
double Param::routed(int i) const {
    const double base = at(i);
    const detail::Instance* in = slot_ >= 0 ? detail::current() : nullptr;
    return in && in->routes ? in->routes->routed(slot_, -1, base) : base;
}
void Instrument::voiceFinished(int v) {
    if (detail::VoiceBank* bank = bankFor(instance_, v)) bank->finished(v);
}
void Instrument::setVoiceMode(VoiceMode mode) {
    if (detail::VoiceBank* bank = instance_ ? instance_->voices : nullptr) bank->setMode(mode);
}
void Instrument::setGlide(double ms) {
    if (detail::VoiceBank* bank = instance_ ? instance_->voices : nullptr)
        bank->setGlide(std::isfinite(ms) ? std::max(0.0, ms) : 0.0);
}
void Instrument::setBendRange(double semitones) {
    if (detail::VoiceBank* bank = instance_ ? instance_->voices : nullptr)
        bank->setBendRange(std::isfinite(semitones) ? std::clamp(semitones, 0.0, 96.0) : 2.0);
}
void Instrument::setVoiceLimit(int voices) {
    if (detail::VoiceBank* bank = instance_ ? instance_->voices : nullptr)
        bank->setVoiceLimit(std::clamp(voices, 1, bank->count()));
}

}  // namespace supple::script
