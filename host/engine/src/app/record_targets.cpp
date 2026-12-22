// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/record_targets.h"
#include <algorithm>
#include <cctype>
#include <set>
#include <utility>
#include "supple/base/ascii.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {

// Hands out "<track>-<n>" file names.
class FreeNames {
  public:
    explicit FreeNames(const fs::path& folder) : folder_(folder) {}
    fs::path take(std::string_view track, const char* extension) {
        std::string base;
        for (const char c : track) base += std::isalnum(static_cast<unsigned char>(c)) ? c : '-';
        for (int n = 1;; ++n) {
            const std::string stem = base + "-" + std::to_string(n);
            if (!used(stem) && given_.insert(ascii::lower(stem)).second)
                return folder_ / (stem + extension);
        }
    }

  private:
    // By a recording, its sidecar or a journal. A dangling link takes a name too, which
    // fs::exists would follow and deny. The recorder also creates each file exclusively.
    bool used(const std::string& stem) const {
        return std::any_of(std::begin(kExtensions), std::end(kExtensions), [&](const char* ext) {
            std::error_code ec;
            return fs::exists(fs::symlink_status(folder_ / (stem + ext), ec));
        });
    }
    static constexpr const char* kExtensions[] = {".wav", ".rec.json", ".midi.jsonl",
                                                  ".audio.jsonl"};
    const fs::path& folder_;
    std::set<std::string> given_;  // lowercase: some file systems ignore case
};

// Whether another track or a rack sends the track notes to record. It does so in the MIDI record
// modes, whatever input the track has selected.
bool recordsSentNotes(const model::Session& s, model::Id track, model::RecordMode mode) {
    if (mode != model::RecordMode::MidiOverdub && mode != model::RecordMode::MidiReplace)
        return false;
    return std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& route) {
        return route.value->to.track == track && route.value->midi &&
               (route.value->from.module || route.value->from.track);
    });
}
}  // namespace

Result<std::vector<RecordTarget>> recordTargets(const model::Session& s, const fs::path& folder,
                                                const std::vector<std::string>& midiPorts) {
    std::vector<RecordTarget> out;
    FreeNames names(folder);
    for (const auto& e : s.tracks) {
        const model::Track& track = *e.value;
        if (!track.record.armed) continue;
        if (track.record.mode == model::RecordMode::Output)
            return Error("record.output_unsupported", "output recording is not supported yet",
                         "/tracks/" + e.id.str() + "/record/mode",
                         "output recording is not supported yet; use track.set {track: \"" +
                             e.id.str() + "\", record_mode: \"input\"}");
        const std::string name = track.name.empty() ? e.id.str() : track.name;
        RecordTarget target;
        target.track = e.id;
        if (track.type == model::StripType::Master) {  // its output (ADR-0057)
            target.output = true;
            target.file = names.take(name, ".wav");
            out.push_back(std::move(target));
            continue;
        }
        const bool sent = recordsSentNotes(s, e.id, track.record.mode);
        const model::Route* const midi = model::midiInputRoute(s, e.id);
        if (sent || midi) {  // events, with a journal for recovery (ADR-0016, ADR-0080)
            RecordTarget::Midi input;
            input.routed = sent;
            if (midi) input.ports = midiPortMask(midiPorts, *midi->from.midiDevice);
            if (midi && midi->midi) {
                input.fromChannel = midi->midi->fromChannel;
                input.toChannel = midi->midi->toChannel;
            }
            target.midi = input;
            target.file = names.take(name, ".midi.jsonl");
            out.push_back(std::move(target));
            continue;
        }
        const model::Route* const audio =
            track.record.input ? s.routes.find(*track.record.input) : nullptr;
        if (!audio || (!audio->from.hwChannels && !audio->from.module)) continue;
        target.rackInput = audio->from.module.has_value();
        if (audio->from.hwChannels)
            for (const int channel : *audio->from.hwChannels) target.inputs.push_back(channel - 1);
        target.file = names.take(name, ".wav");
        out.push_back(std::move(target));
    }
    return out;
}
}  // namespace supple::engine
