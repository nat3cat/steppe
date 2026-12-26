// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// .vstpreset files, as the VST 3 SDK's documentation lays them out ("Preset Format"): a header
// with the class they are for, chunks, and a list of the chunks. All numbers are little-endian.
#include <algorithm>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>

#include "platform.h"
#include "preset_reading.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"

namespace supple::host {
namespace fs = std::filesystem;

namespace {

constexpr std::size_t kHeader = 48;      // "VST3", version, class id, where the list is
constexpr std::size_t kClassId = 32;     // hexadecimal digits
constexpr std::size_t kEntry = 20;       // name, offset, size
constexpr std::size_t kMaxChunks = 128;  // as many as the SDK reads
constexpr std::size_t kMaxFile = std::size_t{256} << 20;

using Bytes = std::span<const std::uint8_t>;

std::string_view textAt(Bytes b, std::size_t at, std::size_t size) {
    return {reinterpret_cast<const char*>(b.data()) + at, size};
}
std::uint64_t numberAt(Bytes b, std::size_t at, unsigned bytes) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < bytes; ++i) value |= std::uint64_t{b[at + i]} << (8 * i);
    return value;
}

// The class a header is for; none if it is no such header.
std::optional<std::string_view> classOf(Bytes header) {
    if (header.size() < kHeader || textAt(header, 0, 4) != "VST3") return std::nullopt;
    return textAt(header, 8, kClassId);
}

bool isFor(std::string_view classId, const PluginInfo& info) {
    constexpr std::string_view kPrefix = "vst3:";
    return info.id.starts_with(kPrefix) &&
           ascii::equalsIgnoreCase(classId, std::string_view(info.id).substr(kPrefix.size()));
}

}  // namespace

bool vstPresetIsFor(const fs::path& file, const PluginInfo& info) {
    std::error_code ec;
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> in(
        openRegular(file, FileOpen::ReadLinked, ec), std::fclose);
    if (!in) return false;
    std::uint8_t header[kHeader];
    if (std::fread(header, 1, kHeader, in.get()) != kHeader) return false;
    const auto classId = classOf(header);
    return classId && isFor(*classId, info);
}

Result<std::vector<std::uint8_t>> readVstPreset(const fs::path& file, const PluginInfo& info) {
    const auto wrong = [&](const std::string& why) {
        return Error("host.preset_file", platform::pathText(file) + ": " + why, {},
                     "save the preset again in the plug-in or the program it comes from");
    };
    auto bytes = readRegularFile(file, kMaxFile);
    if (!bytes) return std::move(bytes).error();
    const Bytes all(*bytes);
    const auto classId = classOf(all);
    if (!classId) return wrong("this is not a VST3 preset");
    if (!isFor(*classId, info))
        return Error(
            "host.preset_file",
            platform::pathText(file) + " is a preset of another plug-in, not of " + info.name, {},
            "choose one saved with this plug-in");
    const std::uint64_t list = numberAt(all, 40, 8);
    if (list > all.size() || all.size() - list < 8 || textAt(all, list, 4) != "List")
        return wrong("its list of contents is missing");
    const std::uint64_t count = numberAt(all, list + 4, 4);
    if (count > kMaxChunks || (all.size() - list - 8) / kEntry < count)
        return wrong("its list of contents is cut off");
    std::optional<Bytes> component, controller;
    bool program = false;
    for (std::size_t k = 0; k < count; ++k) {
        const std::size_t entry = list + 8 + k * kEntry;
        const std::string_view name = textAt(all, entry, 4);
        const std::uint64_t at = numberAt(all, entry + 4, 8), size = numberAt(all, entry + 12, 8);
        if (at > all.size() || size > all.size() - at) return wrong("a part of it is cut off");
        const Bytes chunk = all.subspan(at, size);
        if (name == "Comp") component = chunk;
        if (name == "Cont") controller = chunk;
        program = program || name == "Prog";
    }
    if (!component)
        return wrong(program ? "it holds one program of a bank, not the plug-in's settings"
                             : "it holds no settings");
    return encodeVst3State(*component, controller.value_or(Bytes{}));
}

std::vector<std::uint8_t> encodeVst3State(Bytes component, Bytes controller) {
    std::vector<std::uint8_t> out;
    out.reserve(16 + component.size() + controller.size());
    const auto u32 = [&](std::size_t value) {
        for (unsigned i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(value >> (i * 8)));
    };
    u32(0x33545356);
    u32(1);
    u32(component.size());
    u32(controller.size());
    out.insert(out.end(), component.begin(), component.end());
    out.insert(out.end(), controller.begin(), controller.end());
    return out;
}

}  // namespace supple::host
