// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/importable.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace supple::engine {
namespace {
constexpr std::array<ImportType, 9> kTypes{{{"wav", "WAV"},
                                            {"aif", "AIFF"},
                                            {"aiff", "AIFF"},
                                            {"aifc", "AIFF"},
                                            {"flac", "FLAC"},
                                            {"mp3", "MP3"},
                                            {"ogg", "Ogg"},
                                            {"mid", "MIDI", true},
                                            {"midi", "MIDI", true}}};
}  // namespace

std::span<const ImportType> importTypes() { return kTypes; }

const ImportType* importType(const std::filesystem::path& file) {
    std::string extension = file.extension().string();
    if (extension.empty()) return nullptr;
    extension.erase(0, 1);
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = std::ranges::find(kTypes, extension, &ImportType::extension);
    return it == kTypes.end() ? nullptr : &*it;
}

}  // namespace supple::engine
