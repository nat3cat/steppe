// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_recipe.h"
#include "schema_parts.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"

namespace supple::model {
template <>
const Schema<MusicRecipe>& schemaOf<MusicRecipe>() {
    static const Schema<MusicRecipe> s = [] {
        const MusicControl c;
        const MusicRecipe d;
        ObjectBuilder<MusicControl> control = schema::object<MusicControl>("music_control");
        control.field("name", &MusicControl::name,
                      str().minLength(1).maxLength(detail::kMaxMusicControlName));
        control.field("initial", &MusicControl::initial, num()).defaultValue(c.initial);
        control.field("minimum", &MusicControl::minimum, num()).defaultValue(c.minimum);
        control.field("maximum", &MusicControl::maximum, num()).defaultValue(c.maximum);
        control.field("value", &MusicControl::value, num()).defaultValue(c.value);
        control.field("signal", &MusicControl::signal, boolean());
        dflt(control, c.signal);
        control.field("retained", &MusicControl::retained, boolean());
        dflt(control, c.retained);
        // A record of what was rendered: its values are written even at their defaults, so
        // it reads the same should a default change.
        ObjectBuilder<MusicRecipe> b = schema::object<MusicRecipe>("music_recipe");
        b.field("language", &MusicRecipe::language,
                str().minLength(1).maxLength(detail::kMaxMusicLanguage))
            .defaultValue(d.language);
        b.field("source", &MusicRecipe::source,
                str().minLength(1).maxLength(detail::kMaxMusicSource));
        b.field("seed", &MusicRecipe::seed, intS().range(0, 2147483647)).defaultValue(d.seed);
        b.field("length", &MusicRecipe::length, num().exclusiveMin(0).max(detail::kMaxMusicLength))
            .defaultValue(d.length);
        b.field("controls", &MusicRecipe::controls,
                schema::arrayOf(control.build()).maxItems(detail::kMaxMusicControls));
        dflt(b, d.controls);
        b.field("origin", &MusicRecipe::origin, num().range(0, 1e9));
        dflt(b, d.origin);
        b.field("tempo", &MusicRecipe::tempo,
                schema::arrayOf(schemaOf<TempoPointObj>()).maxItems(detail::kMaxMusicTempoPoints));
        dflt(b, d.tempo);
        b.field(
            "input", &MusicRecipe::input,
            schema::object<MusicInput>("music_input")
                .field("hash", &MusicInput::hash,
                       str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>"))
                .field("first_frame", &MusicInput::firstFrame,
                       schema::integer().range(0, detail::kMaxMusicFirstFrame))
                .field("frames", &MusicInput::frames, intS().range(1, detail::kMaxMusicInputFrames))
                .field("item", &MusicInput::item, idSchema())
                .build());
        // `item` has the ID schema so that a branch replay remaps it, but nothing resolves it.
        ObjectBuilder<MusicPart> part = schema::object<MusicPart>("music_part");
        part.field("item", &MusicPart::item, idSchema());
        part.field("sequence", &MusicPart::sequence, sequenceSchema());
        part.field("ignored_sysex", &MusicPart::ignoredSysex, intS().min(0));
        dflt(part, 0);
        part.field("ignored_turns", &MusicPart::ignoredTurns, intS().min(0));
        dflt(part, 0);
        b.field("part", &MusicRecipe::part, part.build());
        b.retired("profile");  // 2.28: the limits that accepted the score
        b.field("output_hash", &MusicRecipe::outputHash,
                str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>"));
        // The rest: lengths in bytes, NUL, unique names, each control's range and a part's
        // events.
        b.check([](const MusicRecipe& recipe, schema::CheckCtx& ctx) {
            detail::checkMusicRecipe(
                recipe, [&](std::string path, std::string message, std::string hint) {
                    schema::CheckCtx at{ctx.errors, ctx.path + path, ctx.maxErrors};
                    at.error("take.music", std::move(message), std::move(hint));
                });
        });
        return b.build();
    }();
    return s;
}

// A take's rack capture link (2.29, ADR-0156). Written in full, like a music recipe: it records
// what was rendered, so it reads the same should a default change.
template <>
const Schema<RackCapture>& schemaOf<RackCapture>() {
    static const Schema<RackCapture> s = [] {
        const auto hash = [] {
            return str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>");
        };
        auto print = schema::object<RackCaptureFingerprint>("rack_capture_fingerprint")
                         .field("rack", &RackCaptureFingerprint::rack, hash())
                         .field("automation", &RackCaptureFingerprint::automation, hash())
                         .field("timing", &RackCaptureFingerprint::timing, hash())
                         .field("inputs", &RackCaptureFingerprint::inputs, hash())
                         .build();
        ObjectBuilder<RackCapture> b = schema::object<RackCapture>("rack_capture");
        b.field("kind", &RackCapture::kind,
                str().pattern("^[a-z][a-z0-9_]{0,31}$", "a capture kind such as midi"));
        b.field("rack", &RackCapture::rack, idSchema());
        b.field("ports", &RackCapture::ports,
                schema::mapOf(str().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port")));
        b.field("from_beat", &RackCapture::fromBeat, num().min(0));
        b.field("beats", &RackCapture::beats, num().range(0.25, 1024));
        b.field("quantize", &RackCapture::quantize, num().range(1.0 / 64, 4));
        b.field("notes", &RackCapture::notes, str().minLength(1).maxLength(1 << 20));
        b.field("output_hash", &RackCapture::outputHash, hash());
        b.field("fingerprint", &RackCapture::fingerprint, print);
        b.check([](const RackCapture& link, schema::CheckCtx& ctx) {
            if (link.rack.kind != Kind::Rack)
                ctx.error("take.rack_capture", "rack is not a rk_ id", "use the rack's id");
            if (link.ports.size() > 8)
                ctx.error("take.rack_capture", "more than 8 ports",
                          "keep the ports the capture reads");
            for (const auto& [role, port] : link.ports)
                if (role.empty() || role.size() > 32 ||
                    role.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos)
                    ctx.error("take.rack_capture", "port role \"" + role + "\" is not a name",
                              "use lower-case roles such as pitch and gate");
            if (link.kind == "midi" &&
                (!link.ports.contains("pitch") || !link.ports.contains("gate")))
                ctx.error("take.rack_capture", "a midi capture reads a pitch and a gate port",
                          "set ports.pitch and ports.gate");
            // An audio capture (music-racks.md#capture) records one port's samples, of any signal
            // kind.
            if (link.kind == "audio" && (link.ports.size() != 1 || !link.ports.contains("audio")))
                ctx.error("take.rack_capture", "an audio capture reads one port, ports.audio",
                          "set ports.audio alone");
            if (link.kind == "audio" && link.quantize)
                ctx.error("take.rack_capture", "an audio capture is not quantized",
                          "leave quantize out");
        });
        return b.build();
    }();
    return s;
}

template <>
const Schema<ContextPoint>& schemaOf<ContextPoint>() {
    static const Schema<ContextPoint> s = [] {
        const ContextPoint d;
        ObjectBuilder<ContextPoint> b = schema::object<ContextPoint>("context_point");
        b.field("beat", &ContextPoint::beat, num());
        b.field("type", &ContextPoint::type,
                schema::enumeration<ContextType>(
                    {{ContextType::Key, "key"}, {ContextType::Chord, "chord"}}));
        b.field("tonic", &ContextPoint::tonic, str());
        dflt(b, d.tonic);
        b.field("scale", &ContextPoint::scale, str());
        dflt(b, d.scale);
        b.field("symbol", &ContextPoint::symbol, str());
        dflt(b, d.symbol);
        return b.build();
    }();
    return s;
}
}  // namespace supple::model
