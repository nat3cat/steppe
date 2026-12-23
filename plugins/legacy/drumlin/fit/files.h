// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Sound files.
#pragma once

#include "engine.h"

namespace {

struct Sound {
    std::vector<double> l, r;
    int size() const { return static_cast<int>(l.size()); }
};

Sound readWav(const std::string& path) {
    unsigned channels = 0, rate = 0;
    drwav_uint64 frames = 0;
    float* data =
        drwav_open_file_and_read_pcm_frames_f32(path.c_str(), &channels, &rate, &frames, nullptr);
    if (!data) {
        std::fprintf(stderr, "cannot read %s\n", path.c_str());
        std::exit(1);
    }
    if (rate != 48000)
        std::fprintf(stderr, "warning: %s is %u Hz, not 48000\n", path.c_str(), rate);
    Sound x;
    x.l.resize(frames);
    x.r.resize(frames);
    for (drwav_uint64 i = 0; i < frames; ++i) {
        x.l[i] = data[i * channels];
        x.r[i] = data[i * channels + (channels > 1 ? 1 : 0)];
    }
    drwav_free(data, nullptr);
    return x;
}

void writeWav(const std::string& path, const Sound& x) {
    drwav_data_format f{};
    f.container = drwav_container_riff;
    f.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    f.channels = 2;
    f.sampleRate = 48000;
    f.bitsPerSample = 32;
    drwav w;
    if (!drwav_init_file_write(&w, path.c_str(), &f, nullptr)) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return;
    }
    std::vector<float> y(static_cast<size_t>(x.size()) * 2);
    for (int i = 0; i < x.size(); ++i) {
        y[static_cast<size_t>(i) * 2] = static_cast<float>(x.l[i]);
        y[static_cast<size_t>(i) * 2 + 1] = static_cast<float>(x.r[i]);
    }
    drwav_write_pcm_frames(&w, static_cast<drwav_uint64>(x.size()), y.data());
    drwav_uninit(&w);
}

std::vector<double> monoOf(const Sound& x) {
    std::vector<double> m(x.l.size());
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5 * (x.l[i] + x.r[i]);
    return m;
}

}  // namespace
