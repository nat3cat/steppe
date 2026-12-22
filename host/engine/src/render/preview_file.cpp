// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/preview_file.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/codecs/codecs.h"

namespace supple::engine {
Result<json::Value> writePreviewFile(const std::filesystem::path& directory, json::Value report,
                                     const audio::AudioData& sound, bool mp3,
                                     const std::function<bool()>& cancelled) {
    const auto stop = [&]() -> Status {
        if (cancelled && cancelled())
            return Error("job.cancelled", "music preview cancelled", {}, "retry when ready");
        return {};
    };
    SUPPLE_TRY(stop());
    const auto encode = [&]() -> Result<std::vector<std::uint8_t>> {
        if (!mp3) return audio::encodeWav(sound);
        codecs::Mp3Options options;
        options.bitrateKbps = 160;
        if (sound.sampleRate == 48000) return codecs::encodeMp3(sound, options);
        auto converted = audio::resample(sound, 48000);
        if (!converted) return converted.error();
        SUPPLE_TRY(stop());
        return codecs::encodeMp3(*converted, options);
    };
    auto bytes = encode();
    if (!bytes) return bytes.error();
    SUPPLE_TRY(stop());
    std::error_code ec;
    const auto file = std::filesystem::absolute(
        directory / ("music-" + sha256Hex(*bytes) + (mp3 ? ".mp3" : ".wav")), ec);
    if (ec) return Error("music.preview", ec.message(), {}, "choose a writable renders folder");
    // The path is owned by this renderer, never taken from the program.
    SUPPLE_TRY(stop());
    SUPPLE_TRY(writeFileAtomic(file, *bytes));
    report["path"] = file.string();
    report["format"] = mp3 ? "mp3" : "wav";
    report["file_sample_rate"] = mp3 ? 48000. : sound.sampleRate;
    return report;
}

}  // namespace supple::engine
