// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The instance whose hook a thread is running, and what a script asks of it.
//
// These files are the script runtime's one implementation: a source export
// compiles them, and the script compiler calls the same functions through the
// thunks in compiler/src/builtins.cpp. The DSP itself is the plugin framework's
// (framework/dsp); they give it script-facing names and find the sample rate.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "runtime.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

namespace detail {

namespace {
// Which instance each thread is running a hook of: a fixed table of
// (thread, instance) pairs, not thread_local storage, which a dynamically
// loaded module gets on a thread's first touch -- an allocation on the
// audio thread's first block. A thread holds a slot only while it is inside
// a hook (CurrentScope), so the table stays small; it is scanned up to the
// highest slot ever taken. There is room for far more threads inside hooks
// at once than any host's pool has; past it, built-ins would fall back to
// the default instance (48 kHz, no status).
constexpr int kSlots = 1024;
struct Slot {
    std::atomic<std::uintptr_t> thread{0};
    Instance* instance = nullptr;  // only its thread reads or writes it
};
Slot gSlots[kSlots];
std::atomic<int> gHighest{0};

std::uintptr_t thisThread() {
#ifdef _WIN32
    return static_cast<std::uintptr_t>(GetCurrentThreadId()) + 1;
#else
    return std::bit_cast<std::uintptr_t>(pthread_self()) | 1;  // never 0, the free mark
#endif
}

Slot* slotOf(std::uintptr_t me) {
    const int highest = gHighest.load(std::memory_order_acquire);
    for (int i = 0; i < highest; ++i)
        if (gSlots[i].thread.load(std::memory_order_relaxed) == me) return &gSlots[i];
    return nullptr;
}

thread_local ParamRegistrar* tRegistrar = nullptr;  // construction: never the audio thread
}  // namespace

Instance* current() {
    const Slot* slot = slotOf(thisThread());
    return slot ? slot->instance : nullptr;
}

void setCurrent(Instance* instance) {
    const std::uintptr_t me = thisThread();
    if (Slot* slot = slotOf(me)) {
        slot->instance = instance;
        if (!instance) slot->thread.store(0, std::memory_order_release);
        return;
    }
    if (!instance) return;
    for (int i = 0; i < kSlots; ++i) {
        std::uintptr_t unused = 0;
        if (gSlots[i].thread.compare_exchange_strong(unused, me, std::memory_order_acq_rel)) {
            gSlots[i].instance = instance;
            int highest = gHighest.load(std::memory_order_relaxed);
            while (highest < i + 1 &&
                   !gHighest.compare_exchange_weak(highest, i + 1, std::memory_order_release));
            return;
        }
    }
    // More threads inside hooks at once than slots: the built-ins fall back
    // to the default instance's rate.
}

ParamRegistrar* registrar() { return tRegistrar; }
void setRegistrar(ParamRegistrar* registrar) { tRegistrar = registrar; }

void declareShared(void* member, int bytes) {
    if (auto* r = registrar()) r->declareShared(member, bytes);
}

void outOfRange(int line) {
    Instance* in = current();
    if (!in) return;
    if (in->status.outOfRange.fetch_add(1, std::memory_order_relaxed) == 0)
        in->status.outOfRangeLine.store(static_cast<std::uint32_t>(line),
                                        std::memory_order_relaxed);
}

bool reserve(std::int64_t bytes) {
    Instance* in = current();
    if (!in || in->memory < 0) return true;
    if (bytes > Instance::kMemoryLimit - in->memory) {
        in->status.memoryRefused.store(true, std::memory_order_relaxed);
        return false;
    }
    in->memory += bytes;
    return true;
}

double rate() {
    const Instance* in = current();
    return in ? in->sampleRate : 48000.0;
}

}  // namespace detail

namespace {
const detail::Instance& instanceOf(detail::Instance* in) {
    static const detail::Instance none;
    return in ? *in : none;
}
}  // namespace

double Plugin::sampleRate() const { return instanceOf(instance_).sampleRate; }
int Plugin::maxBlockSize() const { return instanceOf(instance_).maxBlockSize; }
int Plugin::channels() const { return instanceOf(instance_).channels; }
bool Plugin::offline() const { return instanceOf(instance_).offline; }
void Plugin::setLatency(int samples) {
    if (instance_) instance_->latency = samples < 0 ? 0 : samples;
}
void Plugin::setTail(int samples) {
    if (instance_) instance_->tail = samples < 0 ? -1 : samples;
}
void Plugin::setSettling(int samples) {
    if (instance_) instance_->settling = samples < 0 ? -1 : samples;
}
void restoreShared() {
    if (const auto* in = detail::current(); in && in->shared) in->shared->restore();
}
void Plugin::trace(const char* name, double value) const { trace(name, value, 0); }
void Plugin::trace(const char* name, double value, int i) const {
    if (!instance_ || !name) return;
    if (detail::TraceLog* log = instance_->trace.load(std::memory_order_acquire))
        log->record(name, value, log->at + (i > 0 ? i : 0));
}

Transport Module::transport() const { return instanceOf(instance_).transport; }
Transport Module::gridTransport() const { return instanceOf(instance_).gridTransport; }
int Module::seed() const { return instanceOf(instance_).seed; }

namespace detail {

TraceLog::TraceLog(int interval_, int bins_)
    : interval(std::max(1, interval_)),
      bins(std::clamp(bins_, 1, kMaxBins)),
      last(static_cast<std::size_t>(kNames * bins), std::nan("")),
      low(last),
      high(last) {}

void TraceLog::record(const char* text, double value, std::int64_t frame) {
    const std::int64_t bin = frame / interval;
    if (bin >= bins) return;
    // The name by what it says (not where its text lies: a script reloaded
    // since may hold another name there).
    const int count = names.load(std::memory_order_relaxed);
    int k = 0;
    while (k < count && std::strncmp(name[k], text, kNameBytes - 1) != 0) ++k;
    if (k == count) {
        if (count == kNames) {
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        int n = 0;
        for (; n < kNameBytes - 1 && text[n]; ++n) name[k][n] = text[n];
        name[k][n] = '\0';
        names.store(count + 1, std::memory_order_release);
    }
    if (!std::isfinite(value)) {
        nonFinite[k].fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const auto cell = static_cast<std::size_t>(k * bins + bin);
    if (std::isnan(last[cell])) {
        low[cell] = value;
        high[cell] = value;
    } else {
        low[cell] = std::min(low[cell], value);
        high[cell] = std::max(high[cell], value);
    }
    last[cell] = value;
}

}  // namespace detail

}  // namespace supple::script
