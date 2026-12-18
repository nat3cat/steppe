// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_draft.h"

namespace supple::gui::music_draft {
namespace {
using model::Id;
using model::Kind;

std::optional<Id> savedId(std::string_view selector) {
    if (!selector.starts_with(kSaved)) return {};
    return Id::parse(selector.substr(kSaved.size()));
}
}  // namespace

const model::MusicRecipe* recipe(const model::Session& s, Id id) {
    if (id.kind == Kind::Take) {
        const auto* take = s.takes.find(id);
        return take && take->music ? &*take->music : nullptr;
    }
    const auto* drawing = id.kind == Kind::AutoItem ? s.autoItems.find(id) : nullptr;
    return drawing && drawing->music ? &*drawing->music : nullptr;
}

bool knownProfile(std::string_view name) {
    for (const auto& p : kProfiles)
        if (p.name == name) return true;
    return false;
}

std::string profileLabel(std::string_view name) {
    for (const auto& p : kProfiles)
        if (p.name == name) return std::string(p.label);
    return std::string(name);
}

std::optional<std::string> profileArgument(const Draft& d, ProfileUse use) {
    if (d.env || d.instrument || use == ProfileUse::MixPreview) return {};
    if (use == ProfileUse::Write) {
        if (d.item && d.profile == d.savedProfile) return {};
        if (!d.item && d.profile == kInteractive) return {};
        return d.profile;
    }
    // An unknown saved profile cannot be named; profileRefusal stops its write.
    if (d.profile == kInteractive || !knownProfile(d.profile)) return {};
    return d.profile;
}

std::optional<std::string> profileRefusal(const Draft& d) {
    if (d.env || d.instrument || knownProfile(d.profile)) return {};
    return "This take was written under the " + d.profile +
           " profile, which this build cannot run. It still plays. Choose limits in Draft… to "
           "write a new take.";
}

bool valid(const Draft& d, const Song& song, const InstrumentCheck& matches) {
    if (!song.holds(d)) return false;
    const auto& s = song.session;
    if (d.env) {
        if (!s.envelopes.contains(*d.env)) return false;
        if (!d.drawing) return true;
        const auto* ai = s.autoItems.find(*d.drawing);
        return ai && ai->envelope == d.env && ai->music && d.base &&
               (ai == d.base.get() || ai->music == d.base->music);
    }
    if (d.instrument) return matches && matches(*d.instrument);
    if (!d.item) return !d.track || s.tracks.contains(*d.track);
    const auto* item = s.items.find(*d.item);
    const auto* take = d.take ? s.takes.find(*d.take) : nullptr;
    return item && item->activeTake == d.take && take && take->music;
}

void moveToProject(Draft& d, std::uint64_t project, std::string_view branch) {
    // A reused it_1 or tk_1 may refer to entirely different sound here.
    if (d.project != project || d.branch != branch) {
        d.part = "none";
        if (d.input != "file" && d.input != "installed") d.input = "none";
    }
    d.project = project;
    d.branch = branch;
    d.item.reset();
    d.take.reset();
    d.instrument.reset();
    d.drawing.reset();
    d.env.reset();
    d.base.reset();
    d.recipeHash.clear();
    d.midiHash.clear();
    d.codeLanes.clear();
    d.canKeep = d.keepEdits = false;
    d.modified = false;
    d.savedProfile.clear();
    if (!knownProfile(d.profile)) d.profile = std::string(kInteractive);
}

void keepSources(const Draft& from, Draft& next, const model::Session& s) {
    auto keep = [&](const std::string& source, std::string& dest) {
        if (source.starts_with(kSaved)) {
            auto id = savedId(source);
            if (!id || !recipe(s, *id)) return;
        }
        dest = source;
    };
    next.sampleInput = from.sampleInput;
    next.voicePath = from.voicePath;
    next.voiceHash = from.voiceHash;
    keep(from.input, next.input);
    keep(from.part, next.part);
}

void adoptCode(const Draft& from, Draft& next, bool sameBranch, const model::Session& s) {
    next.values = from.values;
    if (sameBranch)
        keepSources(from, next, s);
    else if (from.input == "installed") {
        next.input = "installed";
        next.sampleInput = from.sampleInput;
    } else if (from.input == "file") {
        next.input = "file";
        next.voicePath = from.voicePath;
        next.voiceHash = from.voiceHash;
    }
    next.source = from.source;
    next.seed = from.seed;
    next.dirty = true;
}

void keepNewer(const Draft& from, Draft& next) {
    next.source = from.source;
    static_cast<Sources&>(next) = from;
    next.values = from.values;
    next.seed = from.seed;
    // The musician chose these limits after the write began.
    next.profile = from.profile;
    next.dirty = true;
}

void pinSources(Sources& x, const Sources& written, const Sources& saved) {
    if (x.sameInput(written)) {
        x.input = saved.input;
        x.voicePath.clear();
        x.voiceHash.clear();
        x.sampleInput.clear();
    }
    if (x.part == written.part) x.part = saved.part;
}

void installSample(Sources& x, const Sources& sent, const std::string& sample) {
    if (!x.sameInput(sent)) return;
    x.input = "installed";
    x.sampleInput = sample;
}

void relocate(Sources& x, const Sources& found, const std::string& path) {
    if (x.voiceHash == found.voiceHash && x.voicePath == found.voicePath) x.voicePath = path;
}

Followed followItem(Draft& d, const Draft& now) {
    Followed f;
    f.recheck = d.position != now.position;
    d.position = now.position;
    d.track = now.track;
    if (d.midiHash != now.midiHash) {
        f.recheck = f.midi = true;
        // Keep the musician's choice unless the edits it kept are gone.
        if (!d.modified || !now.modified || !now.canKeep) d.keepEdits = now.keepEdits;
        d.canKeep = now.canKeep;
        d.midiHash = now.midiHash;
        // A new edit in the piano roll gets heard before we ever
        // offer to replace it with this program's controller lane.
        d.codeLanes.clear();
    }
    d.modified = now.modified;
    return f;
}

void followDrawing(Draft& d, const Draft& now) {
    d.modified = now.modified;
    d.position = now.position;
    d.base = now.base;
}

SourceWatch::Version SourceWatch::read(const std::string& selector, bool midi,
                                       const model::Session& s) {
    Version v;
    const bool saved = selector.starts_with(kSaved);
    auto id = Id::parse(std::string_view(selector).substr(saved ? kSaved.size() : 0));
    if (saved && id) {
        if (id->kind == Kind::Take) {
            if (const auto* t = s.takes.entry(*id)) v.binding = t->rev;
        } else if (const auto* a = s.autoItems.entry(*id))
            v.binding = a->rev;
        const auto* r = recipe(s, *id);
        id = midi && r && r->part ? r->part->item : std::nullopt;
    }
    const auto* item = id ? s.items.entry(*id) : nullptr;
    if (item) {
        v.item = item->rev;
        const auto* take =
            item->value->activeTake ? s.takes.entry(*item->value->activeTake) : nullptr;
        if (take) {
            v.take = take->rev;
            if (midi && take->value->source)
                if (const auto* source = s.midi.entry(*take->value->source)) v.midi = source->rev;
        }
    }
    return v;
}

bool SourceWatch::follow(const Sources& d, const model::Session& s) {
    auto update = [](Version& last, Version now) { return std::exchange(last, now) != now; };
    bool changed = update(recording_, read(d.input, false, s));
    changed |= update(part_, read(d.part, true, s));
    return changed;
}

}  // namespace supple::gui::music_draft
