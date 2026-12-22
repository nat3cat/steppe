// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/page_fault_watch.h"
#include <algorithm>

namespace supple::engine::detail {

void PageFaultWatch::start(Engine& engine) {
    threads_.clear();
    processBase_ = processPageFaults();
    note(engine);
}

void PageFaultWatch::stop() {
    threads_.clear();
    processBase_.reset();
}

void PageFaultWatch::note(Engine& engine) {
    if (!processBase_) return;
    for (const auto thread : engine.deadlineThreads()) {
        const std::int64_t id = kernelThreadId(thread);
        if (id == 0 || std::any_of(threads_.begin(), threads_.end(),
                                   [&](const Thread& t) { return t.id == id; }))
            continue;
        if (const auto now = threadPageFaults(id)) threads_.push_back({id, *now, *now});
    }
}

EngineStatus::AudioPageFaults PageFaultWatch::read() {
    EngineStatus::AudioPageFaults faults;
    if (!processBase_) return faults;
#if defined(__linux__)
    faults.scope = "audio_threads";
    for (Thread& t : threads_) {
        // Gone keeps its last count; an id reused by a later thread, whose
        // count starts again, is not taken for it.
        if (const auto now = threadPageFaults(t.id); now && now->minor >= t.last.minor)
            t.last = *now;
        faults.minor += t.last.minor - t.base.minor;
        *faults.major += t.last.major - t.base.major;
    }
    faults.threads = static_cast<std::int64_t>(threads_.size());
#else
    faults.scope = "process";
    const PageFaults now = processPageFaults();
    faults.minor = now.minor - processBase_->minor;
    if (now.saturated || processBase_->saturated) {
        // A counter stopped at its limit: no delta is a count.
        faults.saturated = true;
        faults.minor = 0;
        faults.major.reset();
    } else if (now.major < 0)
        faults.major.reset();
    else
        faults.major = now.major - processBase_->major;
#endif
    return faults;
}

}  // namespace supple::engine::detail
