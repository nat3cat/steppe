// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The music editor's draft without its window (gui.md §4.7a): the code and
// its sources, local undo and redo, and the rules that keep a draft pinned to
// the song it was opened from. Nothing here touches a widget or the engine.
#pragma once

#include <supple/model/session.h>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace supple::gui::music_draft {

// A selector naming the copy a write kept with its take or drawing.
inline constexpr std::string_view kSaved = "saved:";

// Execution profiles (music-profiles.md, ADR-0154). The engine decides which
// limits accept a score. The editor only names one, and every editor request
// runs as a job, which a larger profile requires.
inline constexpr std::string_view kInteractive = "interactive";
struct ProfileChoice {
    std::string_view name, label, about;
};
inline constexpr std::array<ProfileChoice, 3> kProfiles{{
    {"interactive", "Interactive", "the usual limits"},
    {"background", "Background", "more code and render work"},
    {"extended", "Extended", "Background, with items up to 300 s"},
}};
// A profile this build can run. A take may name a newer one.
bool knownProfile(std::string_view name);
// "Background" for a known profile, the saved name for any other.
std::string profileLabel(std::string_view name);

struct Sources {
    std::string input = "none", part = "none";
    // The "file" selector is draft-local. The take gets a project recording.
    std::string voicePath = {}, voiceHash = {};
    // An installed recording can also be borrowed by a new score.
    std::string sampleInput = {};
    bool sameInput(const Sources& other) const {
        return input == other.input && (input != "installed" || sampleInput == other.sampleInput) &&
               (input != "file" || (voicePath == other.voicePath && voiceHash == other.voiceHash));
    }
    bool operator==(const Sources&) const = default;
};

// Everything local undo restores.
struct Content : Sources {
    std::string source, length = "4", seed = "1", name;
    std::map<std::string, double> values;
    bool operator==(const Content&) const = default;
};

// Editing a program and undoing a keystroke keep its last saved revision.
// Opening another program starts a new association. No take depends on it.
struct LibraryFile {
    std::string name, hash, about, length;
    bool material = false, usesPart = false;
    std::string voiceProgram = {};
};

struct Instrument {
    model::Id fx;
    // Cache the model representation last verified against hash.
    mutable std::shared_ptr<const model::FxInstance> base;
    std::string hash, preferred = {};
};

struct Draft : Content {
    std::uint64_t project = 0;
    std::string branch;
    std::optional<model::Id> track, item, take;
    std::optional<model::Id> env, drawing;
    std::optional<Instrument> instrument;
    std::shared_ptr<const model::AutomationItem> base;
    std::string recipeHash, midiHash;
    std::set<std::string> codeLanes;
    // The limits the next check, preview and write use. An opened take
    // starts from the profile saved with it (savedProfile, empty for a new
    // score). Only the musician's choice changes it. Drawings and installed
    // instruments are always interactive.
    std::string profile = std::string(kInteractive), savedProfile;
    bool canKeep = false, keepEdits = false;
    bool pinned() const { return item || drawing || instrument; }
    double position = 0;
    bool dirty = false, modified = false;
};

// The song as it stands. A reused id in another project or branch may name
// entirely different sound, so every rule checks both.
struct Song {
    const model::Session& session;
    std::uint64_t project = 0;
    std::string_view branch;
    bool holds(const Draft& d) const { return d.project == project && d.branch == branch; }
};

// The saved recipe behind a take or drawing, if it still has one.
const model::MusicRecipe* recipe(const model::Session& s, model::Id id);

// Whether the draft's target still exists unchanged. An instrument is checked
// by the caller, which can compare its sound.
using InstrumentCheck = std::function<bool(const Instrument&)>;
bool valid(const Draft& d, const Song& song, const InstrumentCheck& matches);

// The profile argument a request carries, if any. A check or preview never
// inherits a saved profile, so it names a larger one. A write to an item
// omits the saved profile, which the engine inherits, and names any other
// choice explicitly. A mix preview, drawing or instrument stays interactive.
enum class ProfileUse { Check, Preview, MixPreview, Write };
std::optional<std::string> profileArgument(const Draft& d, ProfileUse use);
// Why the editor will not write this draft as chosen: a take saved under a
// profile this build cannot run, which only an explicit choice can replace.
std::optional<std::string> profileRefusal(const Draft& d);

// Drop every binding to the old target before using the code elsewhere.
// Leaving the project or branch also forgets selectors that name its items.
// The chosen profile goes with the code unless this build cannot run it.
void moveToProject(Draft& d, std::uint64_t project, std::string_view branch);
// Carry the sources to a reread draft, except saved copies that have gone.
void keepSources(const Draft& from, Draft& next, const model::Session& s);
// "Use this code on the active take": keep the code, settings and the
// sources that still mean the same sound on the reread take.
void adoptCode(const Draft& from, Draft& next, bool sameBranch, const model::Session& s);
// A write finished after newer edits: adopt the target, keep the edits dirty.
void keepNewer(const Draft& from, Draft& next);

// Writing pins the current choices. Undoing a later code edit must not
// reconnect that draft to a piano roll that may have changed since the write.
void pinSources(Sources& x, const Sources& written, const Sources& saved);
// A revision installed the recording it was given. Other recordings stay.
void installSample(Sources& x, const Sources& sent, const std::string& sample);
// The same recording found in a new folder.
void relocate(Sources& x, const Sources& found, const std::string& path);

// Follow the saved item behind the draft. now is a fresh read of it.
struct Followed {
    bool recheck = false;  // the score must be checked again
    bool midi = false;     // the piano-roll notes changed
};
Followed followItem(Draft& d, const Draft& now);
// Follow a drawing replaced in the song. now is a fresh read of it.
void followDrawing(Draft& d, const Draft& now);

// A fader move is no reason to read an entire MIDI sequence. Watch just the
// saved recipe, its original item and the active source, including pool edits.
class SourceWatch {
  public:
    // True when either selected source changed since the last call.
    bool follow(const Sources& d, const model::Session& s);

  private:
    struct Version {
        std::uint64_t binding = 0, item = 0, take = 0, midi = 0;
        bool operator==(const Version&) const = default;
    };
    static Version read(const std::string& selector, bool midi, const model::Session& s);
    Version recording_, part_;
};

// Local undo and redo of the content, and the content last saved. Tune is
// the strike an entry replays when it comes back.
template <class Tune>
class History {
  public:
    static constexpr std::size_t kLimit = 100;
    struct Change {
        Content content;
        std::shared_ptr<LibraryFile> file;
        std::size_t caret = 0;
        std::optional<Tune> tune = {};
    };
    struct Restored {
        std::size_t caret = 0;
        std::optional<Tune> tune;
        bool lengthChanged = false;
    };

    // Start again from d. A dirty draft has no saved content to return to.
    void reset(const Draft& d) {
        undo_.clear();
        redo_.clear();
        clean_.reset();
        if (!d.dirty) clean_ = d;
    }
    void remember(const Content& c, std::shared_ptr<LibraryFile> file, std::size_t caret) {
        undo_.push_back({c, std::move(file), caret});
        if (undo_.size() > kLimit) undo_.erase(undo_.begin());
        redo_.clear();
    }
    // Replay this strike when the latest undo point comes back.
    void tune(Tune t) {
        if (!undo_.empty()) undo_.back().tune = std::move(t);
    }
    const Change* next(bool redo) const {
        const auto& from = redo ? redo_ : undo_;
        return from.empty() ? nullptr : &from.back();
    }
    // A pinned score keeps its item's length. The reverse entry replays the
    // same strike as the one restored.
    std::optional<Restored> restore(bool redo, Draft& d, std::shared_ptr<LibraryFile>& file,
                                    std::size_t caret) {
        auto& from = redo ? redo_ : undo_;
        auto& to = redo ? undo_ : redo_;
        if (from.empty()) return {};
        to.push_back({d, file, caret, from.back().tune});
        auto edit = std::move(from.back());
        from.pop_back();
        Restored r{edit.caret, std::move(edit.tune)};
        if (d.pinned() && !d.instrument)
            edit.content.length = d.length;
        else
            r.lengthChanged = d.length != edit.content.length;
        static_cast<Content&>(d) = std::move(edit.content);
        file = std::move(edit.file);
        return r;
    }

    const std::optional<Content>& clean() const { return clean_; }
    void setClean(const Content& c) { clean_ = c; }
    void forgetClean() { clean_.reset(); }
    bool dirty(const Content& c) const { return !clean_ || *clean_ != c; }

    // Apply f to the draft and every entry undo or redo can bring back, and
    // to the saved content when withClean.
    template <class F>
    void apply(Draft& d, F&& f, bool withClean = false) {
        f(static_cast<Content&>(d));
        for (auto& c : undo_) f(c.content);
        for (auto& c : redo_) f(c.content);
        if (withClean && clean_) f(*clean_);
    }

  private:
    std::optional<Content> clean_;
    std::vector<Change> undo_, redo_;
};

}  // namespace supple::gui::music_draft
