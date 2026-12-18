// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_recipe.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string_view>
#include <tuple>

#include "supple/json/utf8.h"
#include "supple/time/timeline.h"

namespace supple::model::detail {
namespace {

bool validHash(std::string_view hash) {
    constexpr std::string_view kPrefix = "sha256:";
    if (hash.size() != kPrefix.size() + 64 || hash.substr(0, kPrefix.size()) != kPrefix)
        return false;
    hash.remove_prefix(kPrefix.size());
    return std::all_of(hash.begin(), hash.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// Only the form: a name this build does not know is kept (ADR-0154).
bool validProfile(std::string_view name) {
    if (name.empty() || name.size() > kMaxMusicProfile || name[0] < 'a' || name[0] > 'z')
        return false;
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

void checkText(std::string_view text, std::size_t most, const std::string& path,
               const std::string& what, const MusicFault& fault) {
    if (text.empty() || text.size() > most)
        fault(path, what + " must be 1 to " + std::to_string(most) + " bytes",
              "it is " + std::to_string(text.size()) + " bytes");
    // The JSON writer replaces invalid bytes, so such text would not reopen as it was.
    else if (json::firstInvalidUtf8(text) != std::string_view::npos)
        fault(path, what + " is not valid UTF-8", "encode the text as UTF-8");
}

void checkNoNul(std::string_view text, const std::string& path, const std::string& what,
                const MusicFault& fault) {
    if (text.find('\0') != std::string_view::npos)
        fault(path, what + " contains a NUL character", "remove the NUL character");
}

// The orders of midi::Sequence::canonicalize. Controls at one tick and address keep the
// order they were played in, so only an exact repeat is out of place there.
bool inOrder(const midi::Note& a, const midi::Note& b) { return midi::NoteLess{}(a, b); }
bool inOrder(const midi::Control& a, const midi::Control& b) {
    const auto x = std::tie(a.tick, a.kind, a.channel, a.number);
    const auto y = std::tie(b.tick, b.kind, b.channel, b.number);
    return x < y || (x == y && a.value != b.value);
}

struct EventFault {
    const char* message = nullptr;  // null when the event is valid
    const char* hint = nullptr;
};

EventFault noteFault(const midi::Note& n, std::int64_t length) {
    if (!n.turns.empty())
        return {"a captured MIDI performance cannot include instrument knob turns",
                "leave the turns out and count their notes in ignored_turns"};
    if (n.start < 0 || n.start >= length)
        return {"a note starts outside the part", "use a tick from 0 to length - 1"};
    if (n.length < 1 || n.length > length - n.start)
        return {"a note must last at least one tick and end within the part",
                "cut the note at the part's length"};
    if (n.channel > 15 || n.pitch > 127 || n.velocity < 1 || n.velocity > 127 ||
        n.offVelocity > 127)
        return {"a note's MIDI values are out of range",
                "use channel 1..16, pitch and off velocity 0..127, velocity 1..127"};
    return {};
}

EventFault controlFault(const midi::Control& c, std::int64_t length) {
    if (c.tick < 0 || c.tick >= length)
        return {"a control lies outside the part", "use a tick from 0 to length - 1"};
    if (c.channel > 15) return {"a control's channel is out of range", "use channel 1..16"};
    bool numbered = false;  // whether `number` means anything for this kind
    std::int32_t low = 0, high = 127;
    switch (c.kind) {
        case midi::ControlKind::CC:
        case midi::ControlKind::PolyPressure:
            numbered = true;
            break;
        case midi::ControlKind::ProgramChange:
        case midi::ControlKind::ChannelPressure:
            break;
        case midi::ControlKind::PitchBend:
            low = -8192;
            high = 8191;
            break;
        default:
            return {"unknown control kind", "use cc, program, pressure, poly or bend"};
    }
    if (c.number > (numbered ? 127 : 0))
        return {"a control's number is out of range",
                "use 0..127 for cc and poly, and 0 for program, pressure and bend"};
    if (c.value < low || c.value > high)
        return {"a control's value is out of range", "use 0..127, or -8192..8191 for bend"};
    return {};
}

template <class Event, class Check>
void checkEvents(const std::vector<Event>& events, std::size_t most, const std::string& path,
                 const Check& check, const MusicFault& fault) {
    if (events.size() > most) {
        fault(path, "the part holds too many events", "use at most " + std::to_string(most));
        return;
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        EventFault bad = check(events[i]);
        if (!bad.message && i > 0 && !inOrder(events[i - 1], events[i]))
            bad = {"the part's events are out of order or repeated",
                   "write the events in canonical order, each once"};
        if (!bad.message) continue;
        fault(path + "/" + std::to_string(i), bad.message, bad.hint);
        return;
    }
}

void checkPart(const MusicPart& part, const MusicFault& fault) {
    // Only the form of the ID: the item may be gone.
    if (part.item && (part.item->kind != Kind::Item || part.item->n == 0))
        fault("/part/item", "the part's origin is not an item id", "ids look like it_4");
    if (part.ignoredSysex < 0)
        fault("/part/ignored_sysex", "the count of ignored sysex must be 0 or more",
              "use 0 when none was left out");
    if (part.ignoredTurns < 0)
        fault("/part/ignored_turns", "the count of notes with ignored turns must be 0 or more",
              "use 0 when no note had turns");
    const midi::Sequence& q = part.sequence;
    if (q.ppq != kMusicPartPpq)
        fault("/part/sequence/ppq", "a part runs at 960 ticks per quarter beat",
              "convert the ticks to 960 PPQ");
    if (!q.sysex.empty())
        fault("/part/sequence/sysex", "a part holds no sysex",
              "leave the messages out and count them in ignored_sysex");
    if (q.length < 1 || q.length > kMaxMusicPartTicks) {
        fault("/part/sequence/length", "the part's length is out of range",
              "use 1 to " + std::to_string(kMaxMusicPartTicks) + " ticks");
        return;  // no event can be placed in it
    }
    checkEvents(
        q.notes, kMaxMusicPartNotes, "/part/sequence/notes",
        [&](const midi::Note& n) { return noteFault(n, q.length); }, fault);
    checkEvents(
        q.controls, kMaxMusicPartControls, "/part/sequence/controls",
        [&](const midi::Control& c) { return controlFault(c, q.length); }, fault);
}

}  // namespace

void checkMusicRecipe(const MusicRecipe& recipe, const MusicFault& fault) {
    checkText(recipe.language, kMaxMusicLanguage, "/language", "the language", fault);
    checkText(recipe.source, kMaxMusicSource, "/source", "the source", fault);
    checkNoNul(recipe.source, "/source", "the source", fault);
    if (recipe.seed < 0)
        fault("/seed", "the seed must be 0 or more", "use a seed from 0 to 2147483647");
    if (!(recipe.length > 0 && recipe.length <= kMaxMusicLength))
        fault("/length", "the length must be above 0 and at most 4096 quarter beats",
              "use the rendered length, its tail included");
    if (!(recipe.origin >= 0 && recipe.origin <= 1e9))
        fault("/origin", "invalid music source origin", "use a beat in 0..1000000000");
    if (recipe.tempo.size() > kMaxMusicTempoPoints)
        fault("/tempo", "too many tempo points", "use at most 4096 points");
    else
        for (size_t i = 0; i < recipe.tempo.size(); ++i) {
            const auto& point = recipe.tempo[i];
            const auto path = "/tempo/" + std::to_string(i);
            if (!(point.bpm >= 1 && point.bpm <= 1000))
                fault(path + "/bpm", "invalid tempo", "use 1..1000 BPM");
            if (!std::isfinite(point.beat) ||
                (i == 0 ? point.beat != 0
                        : point.beat - recipe.tempo[i - 1].beat < time::TimeMap::kMinTempoSpacing))
                fault(path + "/beat", "invalid tempo map",
                      "start at zero and use increasing beats");
        }
    if (const auto& in = recipe.input) {
        if (in->item && (in->item->kind != Kind::Item || in->item->n == 0))
            fault("/input/item", "the recording's origin is not an item id", "use an id like it_4");
        if (!validHash(in->hash))
            fault("/input/hash", "invalid media hash", "use sha256: and 64 lower-case hex digits");
        if (in->firstFrame < 0 || in->firstFrame > kMaxMusicFirstFrame)
            fault("/input/first_frame", "invalid source frame",
                  "use a nonnegative frame within the recording");
        if (in->frames <= 0 || in->frames > kMaxMusicInputFrames)
            fault("/input/frames", "invalid input length", "use a range of 1 to 12000000 frames");
    }
    if (recipe.part) checkPart(*recipe.part, fault);
    if (!validProfile(recipe.profile))
        fault("/profile", "the profile must be 1 to 32 lower-case letters, digits, - or _",
              "use interactive, background or extended");
    if (!validHash(recipe.outputHash))
        fault("/output_hash", "the output hash must be sha256: and 64 lower-case hex digits",
              "write the rendered output's SHA-256 as sha256:<hex>");
    if (recipe.controls.size() > kMaxMusicControls) {
        fault("/controls", "a recipe holds at most 64 controls", "remove some controls");
        return;
    }
    std::set<std::string_view> names;
    for (std::size_t i = 0; i < recipe.controls.size(); ++i) {
        const MusicControl& c = recipe.controls[i];
        const std::string path = "/controls/" + std::to_string(i);
        checkText(c.name, kMaxMusicControlName, path + "/name", "a control's name", fault);
        checkNoNul(c.name, path + "/name", "a control's name", fault);
        if (!names.insert(c.name).second)
            fault(path + "/name", "another control has this name",
                  "give each control its own name");
        if (!std::isfinite(c.minimum) || !std::isfinite(c.maximum) || !(c.minimum < c.maximum)) {
            fault(path, "a control's minimum must be below its maximum, both finite",
                  "set minimum below maximum");
            continue;
        }
        const auto inRange = [&](double v) { return v >= c.minimum && v <= c.maximum; };
        if (!inRange(c.initial))
            fault(path + "/initial", "a control's initial value lies outside its range",
                  "use a value from minimum to maximum");
        if (!inRange(c.value))
            fault(path + "/value", "a control's value lies outside its range",
                  "use a value from minimum to maximum");
    }
}

}  // namespace supple::model::detail
