// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_requests.h"

#include <utility>
#include "music/music_text.h"

namespace supple::gui::music_requests {
using json::Value;
using namespace music_ui;
namespace {

constexpr double kMaxLength = 4096;  // quarter beats, as the engine accepts

// The score, its sources and its settings, as every score command takes them.
Value arguments(const Page& page) {
    const auto& d = page.draft;
    double length = 0;
    int seed = 0;
    parse(d.seed, seed);
    parse(d.length, length);
    auto args = Value::object({{"source", d.source}, {"seed", seed}, {"job", true}});
    if (d.item)
        args["item"] = d.item->str();
    else if (d.drawing)
        args["automation_item"] = d.drawing->str();
    else {
        if (d.env) args["env"] = d.env->str();
        args["position"] = d.position;
        args["length"] = length;
    }
    if (d.instrument) {
        args["fx"] = d.instrument->fx.str();
        args["fx_hash"] = d.instrument->hash;
    }
    if (d.input == "installed") {
        args["input"] = d.sampleInput;
    } else if (d.input == "file") {
        args["voice_file"] = d.voicePath;
        args["voice_hash"] = d.voiceHash;
    } else
        args["input"] = d.input;
    args["part"] = d.part;
    // Guard an audition or write against a change since the displayed check.
    if (page.check && page.check->part) args["expect_part_hash"] = page.check->part->hash;
    args["recall"] = true;
    if (!d.values.empty()) {
        args["controls"] = Value::object();
        for (const auto& [name, value] : d.values) args["controls"][name] = value;
    }
    return args;
}

void addStrike(Value& args, const Page& page, const Request& r) {
    if (r.key >= 0) {
        args["instrument"] = page.voice;
        args["key"] = r.key;
        args["velocity"] = r.velocity;
        args["hold"] = page.holdSeconds;
        if (page.pressure) args["pressure"] = *page.pressure;
        if (!page.word.empty()) args["word"] = page.word;
    }
    if (r.event > 0) {
        args["event"] = r.event;
        if (r.noteWord) args["word"] = *r.noteWord;
    }
}

// The piano-roll notes the draft was read with, and which of them stay.
void addEdits(Value& args, const music_draft::Draft& d) {
    if (d.midiHash.empty()) return;
    args["expect_midi_hash"] = d.midiHash;
    if (!d.keepEdits) return;
    args["edits"] = "keep";
    if (d.codeLanes.empty()) return;
    auto lanes = Value::array();
    for (const auto& lane : d.codeLanes) lanes.push_back(lane);
    args["code_lanes"] = std::move(lanes);
}

// Where a new item goes, for a write and for the mix that previews it.
void addDestination(Value& args, const Page& page, bool write) {
    const auto& d = page.draft;
    if (d.env || d.item) return;
    auto track = d.track;
    if (const auto* notes = music_draft::notesModule(page.song, d, page.rackNotes)) {
        if (write) {
            args["rack"] = page.rackNotes->module.str();
            if (page.rackNotes->newTrack) args["new_track"] = true;
            return;
        }
        // The mix hears the rack only on the channel it already plays.
        track =
            page.rackNotes->newTrack ? std::nullopt : music_draft::notesChannel(page.song, *notes);
    }
    if (track)
        args["track"] = track->str();
    else
        args["new_track"] = true;
}

Command check(const Page& page) {
    const auto& d = page.draft;
    auto args = arguments(page);
    addEdits(args, d);
    args["outline"] = true;
    if (page.playhead) {
        const auto beat = *page.playhead - d.position;
        const auto length = d.item
                                ? model::itemLengthBeats(page.song, *page.song.items.find(*d.item))
                            : d.drawing ? page.song.autoItems.find(*d.drawing)->length
                                        : 0.;
        if (beat >= 0 && beat < length) args["at"] = beat;
    }
    return {"music.check", std::move(args)};
}

Command preview(const Page& page, const Request& r) {
    auto args = arguments(page);
    addEdits(args, page.draft);
    const bool score = !r.event && r.key < 0;
    const bool mix = score && page.mix;
    if (mix) addDestination(args, page, false);
    args["play"] = true;
    args["loop"] = page.loop && score;
    addStrike(args, page, r);
    if (!r.tap.empty()) args["tap"] = r.tap;
    if (!r.without.empty()) args["without"] = r.without;
    if (!r.stage.empty() && !r.operation.empty()) {
        args["swap"] = Value::object({{"stage", r.stage}, {"op", r.operation}});
        if (r.levels.isArray()) args["swap"]["levels"] = r.levels;
    }
    if (mix) args["mix"] = true;
    return {"music.preview", std::move(args),
            mix ? "Rendering the arrangement…" : "Rendering preview…"};
}

Command write(const Page& page) {
    const auto& d = page.draft;
    auto args = arguments(page);
    addEdits(args, d);
    addDestination(args, page, true);
    if (d.drawing) args["expect_hash"] = d.recipeHash;
    if (d.env && page.cover && !d.drawing) args["cover"] = true;
    if (!d.pinned() && !d.name.empty()) args["name"] = d.name;
    if (d.env) return {"music.automate", std::move(args), "Drawing points…"};
    const bool rack = args.find("rack") != nullptr;
    return {"music.write", std::move(args),
            rack ? "Writing notes for the rack…" : "Writing a performance…"};
}

Command instrument(const Page& page, const Request& r) {
    auto args = arguments(page);
    switch (r.action) {
        case Action::Revise:
            args["target"] = "fx";
            break;
        case Action::SaveFile:
            args["target"] = "file";
            args["path"] = r.path;
            break;
        case Action::Rack:
            args["target"] = "rack";
            args["rack"] = r.rack ? r.rack->str() : std::string();
            break;
        case Action::Library:
            args["target"] = "library";
            break;
        default:
            args["target"] = "track";
    }
    args["instrument"] = page.voice;
    args["copy_notes"] = r.action == Action::Phrase;
    return {"music.instrument", std::move(args),
            (r.action == Action::SaveFile ? "Saving " : "Building ") + page.voice + "…"};
}

// Reading an instrument is independent of the draft it opens beside.
Command open(const Page& page, const Request& r) {
    auto args = Value::object({{"include_source", true}, {"job", true}});
    if (r.action == Action::OpenFile) {
        args["voice_file"] = r.path;
        if (r.locate) args["voice_hash"] = page.draft.voiceHash;
        return {"music.check", std::move(args), "Opening instrument…"};
    }
    const auto fx = r.opening->target->fx;
    args["fx"] = fx.str();
    return {"music.check", std::move(args),
            model::moduleOfFx(page.song, fx) ? "Opening the voice in the rack…"
                                             : "Opening the voice on the track…"};
}
}  // namespace

bool publishes(Action action) {
    return action != Action::Check && action != Action::Preview && action != Action::OpenFile &&
           action != Action::OpenFx;
}

const FieldError* fieldError(const music_draft::Draft& d) {
    static constexpr FieldError kSeed{"Invalid seed", "Enter a valid seed",
                                      "Enter a whole seed between 0 and 2147483647."};
    static constexpr FieldError kLength{"Invalid length", "Enter a valid length",
                                        "Choose a length above zero, up to 4096 quarter beats."};
    int seed = 0;
    if (!parse(d.seed, seed) || seed < 0) return &kSeed;
    double length = 0;
    if (!parse(d.length, length) || length <= 0 || length > kMaxLength) return &kLength;
    return nullptr;
}

Command command(const Page& page, const Request& r) {
    switch (r.action) {
        case Action::Check:
            return check(page);
        case Action::Preview:
            return preview(page, r);
        case Action::Write:
            return write(page);
        case Action::OpenFile:
        case Action::OpenFx:
            return open(page, r);
        default:
            return instrument(page, r);
    }
}

Command trace(const Page& page, const Request& strike) {
    auto args = arguments(page);
    addStrike(args, page, strike);
    return {"music.trace", std::move(args)};
}

}  // namespace supple::gui::music_requests
