// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "Check.h"
#include "supple/script_files.h"

using namespace supple;

TEST(file_rate_conversion_matches_the_framework_sample_for_sample) {
    dsp::AudioData input;
    input.channel.assign(2, std::vector<float>(4093));
    for (size_t i = 0; i < input.frames(); ++i) {
        input.channel[0][i] = float(std::sin(0.731 * double(i)));
        input.channel[1][i] = float(std::cos(0.013 * double(i)));
    }
    const auto check = [&](double from, double to) {
        input.sampleRate = from;
        const auto actual = script::detail::resampleFile(input, to);
        const auto expected = dsp::resample(input, to);
        CHECK(actual.sampleRate == expected.sampleRate);
        CHECK(actual.channel == expected.channel);
    };
    check(44100, 48000);
    check(48000, 44100);
    check(48000, 96000);
    check(96000, 32000);
    check(48000, 44100.5);
    input.channel.resize(1);
    input.channel[0].resize(5);
    check(44100, 48000);
    check(44100, 88200);
}

SUPPLE_TEST_MAIN
