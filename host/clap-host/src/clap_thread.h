// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: which thread a CLAP plug-in is told it is on (clap.thread-check).
#pragma once

#include "supple/base/rt.h"

namespace supple::host {

inline constinit thread_local bool tClapAudioThread = false;

// The calling thread acts as the audio thread until the end of the scope. Scopes nest: a rack
// that hosts a plug-in is itself inside one.
class ClapAudioThread {
  public:
    ClapAudioThread() SUPPLE_RT : previous_(tClapAudioThread) { tClapAudioThread = true; }
    ~ClapAudioThread() SUPPLE_RT { tClapAudioThread = previous_; }
    ClapAudioThread(const ClapAudioThread&) = delete;
    ClapAudioThread& operator=(const ClapAudioThread&) = delete;

  private:
    bool previous_;
};

}  // namespace supple::host
