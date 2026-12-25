// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Ogg Vorbis through libvorbis 1.3.7 and libogg 1.3.6 (BSD-3-Clause).
#include "supple/codecs/codecs.h"

#include <algorithm>
#include <cmath>

#include "supple/audio/audio_store.h"
#include "supple/base/files.h"
#include "vorbis/codec.h"
#include "vorbis/vorbisenc.h"

namespace supple::codecs {
namespace {

Error encodeError(std::string what) {
    return Error("audio.encode", "Ogg Vorbis encoder: " + std::move(what), {},
                 "use 1 or 2 channels at 8000-192000 Hz and a quality from -1 to 10");
}

// Every libvorbis/libogg object of one encode, released together.
struct Encoder {
    vorbis_info info{};
    vorbis_comment comment{};
    vorbis_dsp_state dsp{};
    vorbis_block block{};
    ogg_stream_state stream{};
    bool dspReady = false, streamReady = false;
    Encoder() {
        vorbis_info_init(&info);
        vorbis_comment_init(&comment);
    }
    ~Encoder() {
        if (streamReady) ogg_stream_clear(&stream);
        if (dspReady) {
            vorbis_block_clear(&block);
            vorbis_dsp_clear(&dsp);
        }
        vorbis_comment_clear(&comment);
        vorbis_info_clear(&info);
    }
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
};

}  // namespace

Status encodeVorbis(FrameSource& source, ByteSink& to, const VorbisOptions& options) {
    const std::size_t channels = source.channels();
    if (channels != 1 && channels != 2) return encodeError("1 or 2 channels");
    if (!(source.sampleRate() >= 8000 && source.sampleRate() <= 192000))
        return encodeError("unsupported sample rate");
    if (!(options.quality >= -1 && options.quality <= 10)) return encodeError("quality");
    Encoder e;
    if (vorbis_encode_init_vbr(&e.info, static_cast<long>(channels),
                               static_cast<long>(std::lround(source.sampleRate())),
                               static_cast<float>(options.quality / 10.0)) != 0)
        return encodeError("this rate and quality are not supported");
    for (const auto& [key, value] : audio::vorbisComments(options.tags))
        vorbis_comment_add_tag(&e.comment, key.c_str(), value.c_str());
    if (!options.tags.picture.empty()) {
        const std::string picture = base64Encode(audio::pictureBlock(options.tags));
        vorbis_comment_add_tag(&e.comment, "METADATA_BLOCK_PICTURE", picture.c_str());
    }
    if (vorbis_analysis_init(&e.dsp, &e.info) != 0) return encodeError("could not start");
    vorbis_block_init(&e.dsp, &e.block);
    e.dspReady = true;
    ogg_stream_init(&e.stream, static_cast<int>(options.serial));
    e.streamReady = true;
    const auto give = [&](const ogg_page& page) -> Status {
        SUPPLE_TRY(to.write({page.header, static_cast<std::size_t>(page.header_len)}));
        return to.write({page.body, static_cast<std::size_t>(page.body_len)});
    };
    ogg_packet identification, comments, codebooks;
    vorbis_analysis_headerout(&e.dsp, &e.comment, &identification, &comments, &codebooks);
    ogg_stream_packetin(&e.stream, &identification);
    ogg_stream_packetin(&e.stream, &comments);
    ogg_stream_packetin(&e.stream, &codebooks);
    ogg_page page;
    while (ogg_stream_flush(&e.stream, &page) != 0) SUPPLE_TRY(give(page));  // audio starts a page
    auto drain = [&]() -> Status {
        ogg_packet packet;
        while (vorbis_analysis_blockout(&e.dsp, &e.block) == 1) {
            vorbis_analysis(&e.block, nullptr);
            vorbis_bitrate_addblock(&e.block);
            while (vorbis_bitrate_flushpacket(&e.dsp, &packet) == 1) {
                ogg_stream_packetin(&e.stream, &packet);
                while (ogg_stream_pageout(&e.stream, &page) != 0) SUPPLE_TRY(give(page));
            }
        }
        return okStatus();
    };
    SUPPLE_TRY(forEachRun(
        source,
        [&](float* const* in, std::size_t count) {
            float** buffer = vorbis_analysis_buffer(&e.dsp, static_cast<int>(count));
            for (std::size_t c = 0; c < channels; ++c) std::copy_n(in[c], count, buffer[c]);
            vorbis_analysis_wrote(&e.dsp, static_cast<int>(count));
            return drain();
        },
        4096));
    vorbis_analysis_wrote(&e.dsp, 0);  // end of stream
    SUPPLE_TRY(drain());
    while (ogg_stream_flush(&e.stream, &page) != 0) SUPPLE_TRY(give(page));
    return okStatus();
}

Result<std::vector<std::uint8_t>> encodeVorbis(const audio::AudioData& data,
                                               const VorbisOptions& options) {
    audio::HeldAudio source(data);
    ByteBuffer out;
    SUPPLE_TRY(encodeVorbis(source, out, options));
    return std::move(out.bytes);
}

}  // namespace supple::codecs
