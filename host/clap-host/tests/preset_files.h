// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Preset files for the tests: a .vstpreset as other hosts write one, and the environment
// through which the CLAP preset fixture (fixture_presets.cpp) learns its folder.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace preset_files {

inline std::string number(std::uint64_t value, int bytes) {
    std::string out;
    for (int i = 0; i < bytes; ++i) out += static_cast<char>(value >> (8 * i));
    return out;
}

struct Chunk {
    std::string name, bytes;
};
// A .vstpreset file, as the SDK's PresetFile writes one.
inline std::string vstPreset(const std::string& classId, const std::vector<Chunk>& chunks) {
    std::string body, list = "List" + number(chunks.size(), 4);
    for (const Chunk& chunk : chunks) {
        list += chunk.name + number(48 + body.size(), 8) + number(chunk.bytes.size(), 8);
        body += chunk.bytes;
    }
    return "VST3" + number(1, 4) + classId + number(48 + body.size(), 8) + body + list;
}

// An environment variable while this lives, empty afterwards. A child process gets it too.
struct Variable {
    std::string name;
    Variable(std::string n, const std::string& value) : name(std::move(n)) { set(value.c_str()); }
    ~Variable() { set(""); }
    Variable(const Variable&) = delete;
    Variable& operator=(const Variable&) = delete;
    void set(const char* value) const {
#if defined(_WIN32)
        _putenv_s(name.c_str(), value);
#else
        ::setenv(name.c_str(), value, 1);
#endif
    }
};

}  // namespace preset_files
