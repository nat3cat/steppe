// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What generate_scripts.py gives test_fuzz.cpp: each random script's text,
// and the same script compiled as C++.
#pragma once

#include <string>
#include <vector>

#include "runner.h"

namespace supple::scripttest {

struct Fuzzed {
    int seed;
    std::string source;
    Audio (*native)(Audio);
};

const std::vector<Fuzzed>& fuzzed();

template <class Runner>
Audio played(Runner& run, Audio audio) {
    run.prepare();
    run.update();
    run.process(audio, 3);  // blocks of 3, 3 and 2 frames
    return audio;
}

template <class T>
Audio native(Audio audio) {
    NativeRunner<T> run;
    return played(run, std::move(audio));
}

}  // namespace supple::scripttest
