// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A portable instrument is music code plus, only for a sampler, the exact
// recording the voice can read. It carries neither plug-in code nor paths.
#include "music/music_voice_file.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/base/sha256.h"
#include "supple/json/utf8.h"

namespace supple::engine::music_code {
namespace {
// The longest recording a voice may read, stereo and in base64, and a megabyte for the rest.
constexpr std::size_t kFileLimit =
    (static_cast<std::size_t>(music::kMaterialFrames) * 2 * sizeof(float) + 4096) * 4 / 3 +
    (std::size_t{1} << 20);
constexpr std::string_view kSchema = "supple.instrument/1.0";

struct Material {
    std::string hash;
    int frames = 0, channels = 0, rate = 0;
    std::string wav;
};
struct Document {
    std::string schema, language, instrument, source;
    int seed = 1;
    std::optional<Material> material;
};

const schema::Schema<Document>& fileSchema() {
    static const auto material =
        schema::object<Material>("instrument_material")
            .field("hash", &Material::hash,
                   schema::string().pattern("^sha256:[a-f0-9]{64}$", "WAV SHA-256"))
            .field("frames", &Material::frames,
                   schema::integerOf<int>().min(1).max(music::kMaterialFrames))
            .field("channels", &Material::channels, schema::integerOf<int>().min(1).max(2))
            .field("sample_rate", &Material::rate, schema::integerOf<int>().min(8000).max(384000))
            .field("wav_base64", &Material::wav,
                   schema::string().minLength(1).maxLength(kFileLimit))
            .build();
    static const auto header =
        schema::object<Document>("instrument_file")
            .field("schema", &Document::schema)
            .field("language", &Document::language)
            .field("instrument", &Document::instrument, schema::string().minLength(1).maxLength(63))
            .field("source", &Document::source,
                   schema::string().minLength(1).maxLength(music::kSourceBytes))
            .field("seed", &Document::seed, schema::integerOf<int>().min(0))
            .field("material", &Document::material, material)
            .build();
    return header;
}

Error damaged(std::string message) {
    return Error("music.voice", std::move(message), "/voice_file",
                 "choose an intact .instrument file or export the voice again");
}
Error tooLarge(const char* path) {
    return Error("music.voice",
                 "the instrument file exceeds " + std::to_string(kFileLimit >> 20) + " MiB", path,
                 "trim the recording and export the voice again");
}
Status stopIfRequested(const std::function<bool()>& cancelled) {
    if (cancelled && cancelled())
        return Error("job.cancelled", "instrument transfer cancelled", {}, "retry when ready");
    return {};
}
Result<fs::path> filename(const std::string& path, bool writing) {
    const auto invalid = [&] {
        return Error("music.voice", "invalid instrument filename",
                     writing ? "/path" : "/voice_file",
                     "use an absolute path ending in .instrument");
    };
    if (path.find('\0') != path.npos || json::firstInvalidUtf8(path) != path.npos) return invalid();
    const fs::path file = std::u8string(path.begin(), path.end());
    if (!file.is_absolute() || !paths::extensionIs(file, ".instrument")) return invalid();
    return file;
}

}  // namespace

// Validate an isolated voice in an empty song. A file cannot smuggle in
// the performance, an analysis or the rest of the donor's program. The
// sandbox and its normal work limits also apply to the initial read.
Result<music::Instrument> validateVoice(VoiceFile& file, const std::function<bool()>& cancelled,
                                        const music::Instrument* original,
                                        const WordLookup* lookup) {
    const time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, file.seed, {}};
    context.allowInstrumentOnly = true;
    context.input = file.sound;
    const bool inferName = file.instrument.empty();
    auto program = music::compile(file.source, context, cancelled);
    if (!program) {
        if (program.error().code == "job.cancelled") return program.error();
        return damaged("cannot read this instrument: " + program.error().message);
    }
    const auto& score = program->score();
    if (inferName && score.instruments.size() == 1) file.instrument = score.instruments.front();
    if (score.instruments.size() != 1 || score.instruments.front() != file.instrument ||
        !score.events.empty() || score.midi || !score.curve.empty() || score.report.size() ||
        score.hitCount || score.master != 1)
        return damaged("expected one independent music voice");
    auto code = music::voiceSource(*program, file.instrument);
    if (!code || (original && *code != file.source))
        return damaged("cannot extract this instrument");
    const auto inspect = [&](const music::Program& p) {
        return lookup ? music::matchInstrument(p, file.instrument, lookup->script)
                      : music::instrument(p, file.instrument);
    };
    auto voice = inspect(*program);
    if (!voice) return voice.error();
    if (inferName) {
        file.panel = instrumentPanel(*voice, score);
        file.mappedKeys = voice->mappedKeys;
    }
    if (score.controls.size() != voice->parameters.size())
        return damaged("the file contains settings outside this instrument");
    // Only the reachable graph enters the receiving song, never the file's
    // unfiltered Lua.
    if (*code != file.source) {
        auto normalized = music::compile(*code, context, cancelled);
        if (!normalized) return normalized.error();
        auto rebuilt = inspect(*normalized);
        if (!rebuilt || rebuilt->source != voice->source)
            return damaged("cannot reproduce this voice");
        file.source = std::move(*code);
    }
    if (voice->material != file.sound) return damaged("the recording does not belong to the voice");
    if (original && voice->source != original->source)
        return Error("music.voice", "the extracted voice would sound different", "/instrument",
                     "keep the original score and simplify the voice before trying again");
    if (lookup) {
        auto& words = lookup->result;
        words.instrument = file.instrument;
        auto found = score.instrumentWords.find(file.instrument);
        if (found != score.instrumentWords.end()) {
            NoteKnobs knobs{*voice, score};
            for (const auto& [name, turns] : found->second) {
                auto& out = words.words[name];
                for (const auto& turn : turns) out.push_back(knobs.copy(turn));
            }
        }
    }
    return voice;
}

Status loadVoiceAudio(VoiceFile& file, std::vector<std::uint8_t> wav,
                      const model::MediaSource& media, const std::function<bool()>& cancelled) {
    auto bad = [] { return damaged("the embedded recording is damaged or incomplete"); };
    if (media.frames < 1 || media.frames > music::kMaterialFrames || media.channels < 1 ||
        media.channels > 2 || !(media.sampleRate >= 8000 && media.sampleRate <= 384000) ||
        static_cast<double>(media.frames) > 600 * media.sampleRate)
        return bad();
    auto header =
        audio::wavHeader(media.frames, media.channels, static_cast<std::uint32_t>(media.sampleRate),
                         audio::SampleFormat::Float32);
    if (!header || wav.size() != header->size() + 4u * media.frames * media.channels ||
        !std::equal(header->begin(), header->end(), wav.begin()))
        return bad();
    SUPPLE_TRY(stopIfRequested(cancelled));
    if ("sha256:" + sha256Hex(wav) != media.hash) return bad();
    SUPPLE_TRY(stopIfRequested(cancelled));
    auto audio = audio::readAudio(wav);
    if (!audio || audio->truncated || audio->frames() != static_cast<std::size_t>(media.frames) ||
        audio->channelCount() != static_cast<std::size_t>(media.channels) ||
        audio->sampleRate != media.sampleRate)
        return bad();
    for (const auto& channel : audio->channels)
        if (!std::all_of(channel.begin(), channel.end(),
                         [](float value) { return std::isfinite(value); }))
            return bad();
    file.media = media;
    file.sound = std::make_shared<const audio::AudioData>(std::move(*audio));
    file.wav = std::move(wav);
    return {};
}

namespace {
Status decodeAudio(VoiceFile& file, const Material& material,
                   const std::function<bool()>& cancelled) {
    const auto bad = [] { return damaged("the embedded recording is damaged or incomplete"); };
    const auto frames = material.frames;
    if (frames > 600 * material.rate) return bad();
    auto header =
        audio::wavHeader(frames, material.channels, material.rate, audio::SampleFormat::Float32);
    if (!header) return bad();
    const auto bytes = header->size() + 4u * frames * material.channels;
    if (material.wav.size() != ((bytes + 2) / 3) * 4) return bad();
    auto decoded = base64Decode(material.wav);
    if (!decoded) return bad();
    return loadVoiceAudio(file, std::move(*decoded),
                          {"music-" + material.hash.substr(7) + ".wav", material.hash, "wav",
                           static_cast<double>(material.rate), material.channels, frames},
                          cancelled);
}

Result<Document> decode(std::string_view bytes) {
    auto parsed = json::parse(bytes, {.maxDepth = 8, .maxBytes = kFileLimit, .maxValues = 256});
    if (!parsed) return damaged("invalid instrument JSON");
    auto doc = fileSchema().decode(*parsed);
    if (!doc) return damaged("invalid instrument settings: " + doc.error().message);
    if (doc->schema != kSchema || doc->language != music::kLanguage)
        return damaged("unsupported instrument file or music language");
    if (doc->instrument.size() > 63 || doc->source.size() > music::kSourceBytes)
        return damaged("the instrument name or voice is too long");
    return doc;
}
}  // namespace

// Cache one validated keyboard voice per registry. Hash the bytes that we
// actually read so replacing a file cannot silently reuse the previous sound.
struct VoiceCache {
    std::mutex mutex;
    std::shared_ptr<const VoiceFile> last;
};
std::shared_ptr<VoiceCache> makeVoiceCache() { return std::make_shared<VoiceCache>(); }

std::shared_ptr<const VoiceFile> cachedVoice(VoiceCache& cache, std::string_view key) {
    std::lock_guard lock(cache.mutex);
    if (cache.last && cache.last->hash == key) return cache.last;
    return {};
}
std::shared_ptr<const VoiceFile> rememberVoice(VoiceCache& cache, VoiceFile&& file) {
    auto ready = std::make_shared<const VoiceFile>(std::move(file));
    std::shared_ptr<const VoiceFile> previous;
    {
        std::lock_guard lock(cache.mutex);
        previous = std::exchange(cache.last, ready);
    }
    return ready;
}

Result<std::shared_ptr<const VoiceFile>> readVoiceFile(VoiceCache& cache, const std::string& path,
                                                       const std::optional<std::string>& expected,
                                                       const std::function<bool()>& cancelled) {
    auto native = filename(path, false);
    if (!native) return native.error();
    std::error_code ec;
    if (!fs::is_regular_file(*native, ec)) return damaged("cannot find that instrument file");
    VoiceFile file;
    Document doc;
    {
        auto bytes = readFile(*native, kFileLimit);
        if (!bytes) {
            if (bytes.error().code == "file.too_large") return tooLarge("/voice_file");
            return damaged("cannot read the instrument file");
        }
        SUPPLE_TRY(stopIfRequested(cancelled));
        file.hash = "sha256:" + sha256Hex(*bytes);
        if (expected && *expected != file.hash)
            return Error("music.stale", "the instrument file has changed", "/voice_hash",
                         "check the new file before using it");
        if (auto saved = cachedVoice(cache, file.hash)) return saved;
        SUPPLE_TRY(stopIfRequested(cancelled));
        if (bytes->empty()) return damaged("the instrument file is empty");
        auto decoded =
            decode(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
        if (!decoded) return decoded.error();
        doc = std::move(*decoded);
    }
    SUPPLE_TRY(stopIfRequested(cancelled));
    file.source = std::move(doc.source);
    file.instrument = std::move(doc.instrument);
    file.seed = doc.seed;
    if (doc.material) SUPPLE_TRY(decodeAudio(file, *doc.material, cancelled));
    SUPPLE_TRY(validateVoice(file, cancelled));
    return rememberVoice(cache, std::move(file));
}

Result<Export> encodeVoiceFile(const std::string& path, const music::Instrument& voice,
                               std::string source, int seed, std::span<const std::uint8_t> wav,
                               const std::function<bool()>& cancelled) {
    auto native = filename(path, true);
    if (!native) return native.error();
    if (((wav.size() + 2) / 3) * 4 > kFileLimit) return tooLarge("/path");
    VoiceFile file;
    file.instrument = voice.name;
    file.source = std::move(source);
    file.seed = seed;
    file.sound = voice.material;
    SUPPLE_TRY(validateVoice(file, cancelled, &voice));
    Document doc{std::string(kSchema),
                 std::string(music::kLanguage),
                 file.instrument,
                 std::move(file.source),
                 seed,
                 {}};
    if (voice.material) {
        const auto& audio = *voice.material;
        doc.material = Material{"sha256:" + sha256Hex(wav), static_cast<int>(audio.frames()),
                                static_cast<int>(audio.channelCount()),
                                static_cast<int>(audio.sampleRate), base64Encode(wav)};
    }
    SUPPLE_TRY(stopIfRequested(cancelled));
    auto text = json::writeCanonical(fileSchema().encode(doc));
    if (text.size() > kFileLimit) return tooLarge("/path");
    const auto digest = "sha256:" + sha256Hex(text);
    return Export{
        path, std::move(text), digest, voice.name, voice.material ? voice.material->seconds() : 0.0,
        {}};
}

namespace {
Error fileError(Error error) {
    error.path = "/path";
    if (error.code == "file.exists")
        error.hint = "choose a new instrument filename";
    else if (error.hint.empty())
        error.hint = "check the destination folder and available space";
    return error;
}
}  // namespace

Status stageVoiceFile(Export& file, std::shared_ptr<PendingFolder> folder) {
    auto path = filename(file.path, true);
    if (!path) return path.error();
    const std::span bytes(reinterpret_cast<const std::uint8_t*>(file.bytes.data()),
                          file.bytes.size());
    fs::path temp = *path;
    temp += "." + uniqueFileTag() + ".tmp";
    auto staged = folder ? StagedFile::write(*path, std::move(folder), bytes)
                         : StagedFile::write(*path, temp, bytes);
    if (!staged) return fileError(std::move(staged).error());
    file.staged = std::move(*staged);
    return {};
}

Status publishVoiceFile(const Export& file) {
    if (auto placed = file.staged->place(); !placed) return fileError(std::move(placed).error());
    return {};
}
}  // namespace supple::engine::music_code
