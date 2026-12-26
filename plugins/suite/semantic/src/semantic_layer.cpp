// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/suite/semantic_layer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "core/Files.h"
#include "supple/clap/editor_keys.h"
#include "supple/clap/editor_picture.h"

namespace supple::suite {

bool writeAll(const clap_ostream_t* out, const std::string& text) {
    if (!out || !out->write) return false;
    size_t done = 0;
    while (done < text.size()) {
        const int64_t n = out->write(out, text.data() + done, text.size() - done);
        if (n <= 0 || static_cast<uint64_t>(n) > text.size() - done) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

namespace {

SemanticLayer* layerOf(const clap_plugin_t* plugin) {
    return dynamic_cast<SemanticLayer*>(plugin::Layer::of(plugin));
}

const clap_plugin_supple_semantic_params_t kExtension = {
    sizeof(clap_plugin_supple_semantic_params_t),
    [](const clap_plugin_t* p, const clap_ostream_t* out) {
        const SemanticLayer* l = layerOf(p);
        return l && l->getSchema(out);
    },
    [](const clap_plugin_t* p, uint32_t detail, const clap_ostream_t* out) {
        const SemanticLayer* l = layerOf(p);
        return l && l->getPatch(detail, out);
    },
    [](const clap_plugin_t* p, uint32_t mode, const char* json, uint32_t size,
       const clap_ostream_t* errors) {
        SemanticLayer* l = layerOf(p);
        return l && l->setPatch(mode, json, size, errors);
    },
    [](const clap_plugin_t* p, uint32_t detail, const clap_ostream_t* out) {
        const SemanticLayer* l = layerOf(p);
        return l && l->describe(detail, out);
    },
    [](const clap_plugin_t* p, const clap_ostream_t* out) {
        const SemanticLayer* l = layerOf(p);
        return l && l->getFactoryPatches(out);
    },
};

static_assert(static_cast<int>(PointerInput::Kind::Key) == CLAP_SUPPLE_POINTER_KEY &&
              static_cast<int>(PointerInput::Kind::Leave) == CLAP_SUPPLE_POINTER_LEAVE &&
              static_cast<int>(PointerInput::Kind::Wheel) == CLAP_SUPPLE_POINTER_WHEEL &&
              static_cast<int>(PointerInput::Kind::Release) == CLAP_SUPPLE_POINTER_RELEASE &&
              static_cast<int>(PointerInput::Kind::Press) == CLAP_SUPPLE_POINTER_PRESS);

// The editor drawn without a window (plugin/Layer.h's drawEditor), after
// the pointer input: its size, then its pixels.
const clap_plugin_supple_editor_picture_t kPicture = {
    sizeof(clap_plugin_supple_editor_picture_t),
    [](const clap_plugin_t* p, bool on) {
        if (SemanticLayer* l = layerOf(p)) l->watchEditor(on);
    },
    [](const clap_plugin_t* p, double scale, const clap_supple_pointer_input_t* input,
       uint32_t count, const clap_ostream_t* out, const clap_ostream_t* why) {
        SemanticLayer* l = layerOf(p);
        return l && l->drawEditor(scale, input, count, out, why);
    },
};

// A framework key code (gui/Ui.h) as the editor-keys extension has it: a character, or a
// key's USB usage. 0: a key that is nobody's shortcut, as a modifier alone.
uint32_t hostKey(uint32_t code) {
    if (code < 0xE000 || code > 0xF8FF) return code;
    constexpr struct {
        uint32_t first, last, usage;
    } kKeys[] = {
        {0xE000, 0xE00B, 0x3A},                          // F1 to F12
        {0xE031, 0xE031, 0x4B}, {0xE032, 0xE032, 0x4E},  // Page Up, Page Down
        {0xE033, 0xE033, 0x4D}, {0xE034, 0xE034, 0x4A},  // End, Home
        {0xE035, 0xE035, 0x50}, {0xE036, 0xE036, 0x52},  // Left, Up
        {0xE037, 0xE037, 0x4F}, {0xE038, 0xE038, 0x51},  // Right, Down
        {0xE042, 0xE042, 0x49},                          // Insert
        {0xE060, 0xE060, 0x62}, {0xE061, 0xE069, 0x59},  // the keypad's digits
        {0xE070, 0xE070, 0x58}, {0xE0AA, 0xE0AA, 0x55},  // its Enter, *
        {0xE0AB, 0xE0AB, 0x57}, {0xE0AD, 0xE0AD, 0x56},  // its +, -
        {0xE0AE, 0xE0AE, 0x63}, {0xE0AF, 0xE0AF, 0x54},  // its ., /
    };
    for (const auto& k : kKeys)
        if (code >= k.first && code <= k.last)
            return CLAP_SUPPLE_KEY_USAGE | (k.usage + code - k.first);
    return 0;
}

}  // namespace

SemanticLayer::SemanticLayer(plugin::Instance& instance) : instance_(instance) { rebuild(); }

void SemanticLayer::rebuild() {
    const Definition& d = *instance_.currentDefinition();
    auto codec = std::make_unique<PatchCodec>(d);
    if (const std::string problems = meaningProblems(d, codec->meaning()); !problems.empty()) {
        instance_.log(CLAP_LOG_WARNING, "no semantic view: " + problems);
        codec_.reset();
        return;
    }
    codec->setFileCheck([this](size_t index, const std::string& path, std::string& why) {
        return fileReadable(index, path, why);
    });
    // The product's audio among its assets: the factory files a patch may name.
    std::vector<std::string> factory;
    for (size_t i = 0; i < assets::count(); ++i) {
        const std::string reference =
            std::string(files::kFactoryPrefix) + std::string(assets::at(i).name);
        if (files::hasExtension(reference, kAudioFileTypes)) factory.push_back(reference);
    }
    codec->setFactoryFiles(std::move(factory));
    codec_ = std::move(codec);
}

const void* SemanticLayer::extension(const char* id) {
    if (std::strcmp(id, CLAP_EXT_SUPPLE_EDITOR_PICTURE) == 0) return &kPicture;
    return codec_ && std::strcmp(id, CLAP_EXT_SUPPLE_SEMANTIC_PARAMS) == 0 ? &kExtension : nullptr;
}

void SemanticLayer::watchEditor(bool on) { instance_.watch(on); }

bool SemanticLayer::drawEditor(double scale, const clap_supple_pointer_input_t* input,
                               uint32_t count, const clap_ostream_t* out,
                               const clap_ostream_t* why) {
    std::vector<PointerInput> pointer;
    if (input)
        for (uint32_t i = 0; i < count; ++i) {
            const clap_supple_pointer_input_t& in = input[i];
            if (in.kind > CLAP_SUPPLE_POINTER_KEY) continue;
            auto place = [](double v) {
                return static_cast<float>(std::isfinite(v) ? std::clamp(v, -1e5, 1e5) : 0.0);
            };
            PointerInput p;
            p.kind = static_cast<PointerInput::Kind>(in.kind);
            p.key = in.flags >> CLAP_SUPPLE_POINTER_KEY_SHIFT;
            p.x = place(in.x);
            p.y = place(in.y);
            p.wheel = static_cast<float>(
                std::isfinite(in.wheel) ? std::clamp(in.wheel, -100.0, 100.0) : 0.0);
            p.doubleClick = (in.flags & CLAP_SUPPLE_POINTER_DOUBLE_CLICK) != 0;
            p.shift = (in.flags & CLAP_SUPPLE_POINTER_SHIFT) != 0;
            p.ctrl = (in.flags & CLAP_SUPPLE_POINTER_CTRL) != 0;
            p.alt = (in.flags & CLAP_SUPPLE_POINTER_ALT) != 0;
            pointer.push_back(p);
        }
    Picture picture;
    std::string problem;
    if (!instance_.drawEditor(scale, pointer, picture, problem)) {
        if (why) writeAll(why, problem);
        return false;
    }
    std::string bytes(8, '\0');
    for (int k = 0; k < 4; ++k) {
        bytes[static_cast<size_t>(k)] =
            static_cast<char>((static_cast<uint32_t>(picture.width) >> (8 * k)) & 0xFF);
        bytes[static_cast<size_t>(4 + k)] =
            static_cast<char>((static_cast<uint32_t>(picture.height) >> (8 * k)) & 0xFF);
    }
    bytes.append(reinterpret_cast<const char*>(picture.rgba.data()), picture.rgba.size());
    return writeAll(out, bytes);
}

void SemanticLayer::changed(uint32_t flags) {
    const auto* host = static_cast<const clap_host_supple_semantic_params_t*>(
        instance_.hostExtension(CLAP_EXT_SUPPLE_SEMANTIC_PARAMS));
    if (host && host->struct_size >= sizeof(clap_host_supple_semantic_params_t) && host->changed)
        host->changed(instance_.clapHost(), flags);
}

void SemanticLayer::unusedKey(uint32_t code, uint32_t mods) {
    const auto* host = static_cast<const clap_host_supple_editor_keys_t*>(
        instance_.hostExtension(CLAP_EXT_SUPPLE_EDITOR_KEYS));
    const uint32_t key = hostKey(code);
    if (key && host && host->struct_size >= sizeof(clap_host_supple_editor_keys_t) && host->unused)
        host->unused(instance_.clapHost(), key, mods);
}

void SemanticLayer::redefined() {
    rebuild();
    changed(CLAP_SUPPLE_CHANGED_SCHEMA | CLAP_SUPPLE_CHANGED_PATCH);
}

bool SemanticLayer::getSchema(const clap_ostream_t* out) const {
    if (!codec_) return false;
    const state::Snapshot current = instance_.snapshot();
    return writeAll(out, json::writeCompact(codec_->schemaDocument(&current)));
}

bool SemanticLayer::getPatch(uint32_t detail, const clap_ostream_t* out) const {
    if (!codec_) return false;
    const json::Value doc =
        codec_->patch(instance_.snapshot(), envelope_, detail == CLAP_SUPPLE_PATCH_DETAIL_CHANGED);
    return writeAll(out, patchText(doc));
}

bool SemanticLayer::setPatch(uint32_t mode, const char* text, uint32_t size,
                             const clap_ostream_t* errors) {
    std::vector<Error> found;
    auto fail = [&] {
        if (errors) writeAll(errors, patchErrors(found));
        return false;
    };
    if (!codec_) return false;
    if (mode > CLAP_SUPPLE_SET_VALIDATE_ONLY) {
        found.emplace_back("patch.mode",
                           "set_patch mode " + std::to_string(mode) + " is not one there is", "",
                           "use REPLACE (0), MERGE (1) or VALIDATE_ONLY (2)");
        return fail();
    }
    if (!text && size) {
        found.emplace_back("patch.input", "the patch text is null", "", "send the text");
        return fail();
    }
    auto doc = json::parse(std::string_view(text ? text : "", size));
    if (!doc) {
        found.push_back(std::move(doc).error());
        return fail();
    }
    state::Snapshot snapshot = instance_.snapshot();
    Envelope envelope = envelope_;
    if (!codec_->apply(*doc, mode != CLAP_SUPPLE_SET_REPLACE, snapshot, envelope, found))
        return fail();
    if (mode == CLAP_SUPPLE_SET_VALIDATE_ONLY) return true;
    envelope_ = std::move(envelope);
    // The schema says which parameters apply: a patch can change that.
    const bool schema = codec_->activity(instance_.snapshot()) != codec_->activity(snapshot);
    // Everything the patch holds, its session properties included; the
    // preset it came from and the editor's size stay as they were.
    instance_.applyValues(snapshot);
    instance_.markDirty();
    changed(CLAP_SUPPLE_CHANGED_PATCH |
            (schema ? static_cast<uint32_t>(CLAP_SUPPLE_CHANGED_SCHEMA) : 0u));
    return true;
}

bool SemanticLayer::describe(uint32_t detail, const clap_ostream_t* out) const {
    return codec_ && writeAll(out, codec_->describe(instance_.snapshot(),
                                                    detail == CLAP_SUPPLE_PATCH_DETAIL_CHANGED));
}

bool SemanticLayer::getFactoryPatches(const clap_ostream_t* out) const {
    if (!codec_) return false;
    auto doc = json::Value::object({{"schema", "supple.factory-patches/1.0"}});
    json::Value patches = json::Value::array();
    const Definition& d = *instance_.currentDefinition();
    for (const auto& preset : d.presets()) {
        state::Snapshot s(d);
        s.defaultProperties();
        for (const auto& [id, plain] : preset.values) {
            const int i = d.params().indexOf(id);
            if (i >= 0)
                s.host[static_cast<size_t>(i)] =
                    toHost(d.params().at(static_cast<size_t>(i)), plain);
        }
        for (const auto& [id, text] : preset.texts) {
            const int i = d.properties().indexOf(id);
            if (i >= 0) s.property[static_cast<size_t>(i)] = text;
        }
        Envelope envelope;
        envelope.name = preset.name;
        patches.push_back(codec_->patch(s, envelope, false));
    }
    doc["patches"] = std::move(patches);
    return writeAll(out, patchText(doc));
}

std::vector<uint8_t> SemanticLayer::saveChunk(const state::Snapshot& snapshot, state::Context) {
    if (!codec_) return {};
    const uint32_t magic = state::fourcc(snapshot.definition->info().stateTag.c_str());
    PatchCodec codec(
        *snapshot.definition);  // the snapshot's, which a redefinition may have left behind
    return frame(patchText(codec.patch(snapshot, envelope_, false)), magic);
}

bool SemanticLayer::loadChunk(const uint8_t* data, size_t size, state::Snapshot& snapshot,
                              state::Context) {
    if (!codec_) return true;
    if (size == 0) {
        // A state without a patch: the framework's values stand, unnamed.
        envelope_ = {};
        return true;
    }
    std::string text;
    if (!unframe(data, size, state::fourcc(snapshot.definition->info().stateTag.c_str()), text))
        return false;
    auto doc = json::parse(text);
    if (!doc || !doc->isObject()) return false;
    PatchCodec codec(*snapshot.definition);
    codec.restore(*doc, snapshot, envelope_);
    return true;
}

}  // namespace supple::suite
