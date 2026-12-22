// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Exchange a single keyboard voice. Opening changes only a draft. Exporting
// takes a revision of the checked voice, separate from saving a whole program.
#include "music_voice_files.h"

#include "floating_panel.h"
#include "music_editor.h"
#include "music_keyboard.h"
#include "music_widgets.h"

#include <supple/base/paths.h>
#include <supple/ui/dialog.h>
#include <supple/ui/popup.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include <algorithm>

namespace supple::gui {
using namespace music_ui;

void MusicVoiceFiles::choose(const Chooser& chooser, std::string name, Chosen chosen) {
    chooser(std::move(name),
            [this, chosen = std::move(chosen), dialog = ++dialog_](std::string path) {
                if (path.empty() || dialog != dialog_) return;
                ++dialog_;
                chosen(std::move(path));
            });
}

void MusicVoiceFiles::askShare(double seconds, std::function<void()> agreed) {
    auto prompt = std::make_unique<ui::Dialog>(
        "music.share", ui::Icon::Export,
        "Include " + number(seconds, 5) +
            (seconds == 1. ? " second of audio?" : " seconds of audio?"),
        496);
    label(prompt->body(), "music.share.interval",
          "This instrument shares the whole recording selected as Material.");
    label(prompt->body(), "music.share.help",
          "The file also keeps this voice and its current knob settings.");
    auto& buttons = row(prompt->actions(), "music.share.buttons", 28);
    buttons.emplace<ui::Node>();
    auto& cancel =
        button(buttons, "music.share.cancel", "Cancel", [this] { panel_.root().closePopup(); }, 94);
    button(
        buttons, "music.share.choose", "Choose filename…",
        [this, agreed = std::move(agreed)] {
            panel_.root().closePopup();
            agreed();
        },
        166)
        .primary = true;
    panel_.root().openPopup(std::move(prompt), {}, ui::Placement::Center);
    panel_.root().focus(&cancel);
}

// While a standalone file or a live instrument is checked, keep the
// musician's current draft and undo history available, even on a bad read.
Status MusicEditor::prepareOpening() {
    if (!w_.code && !draft_.dirty) {
        Draft blank;
        blank.project = app_.projectGeneration();
        blank.branch = app_.versions().branch();
        load(std::move(blank));
    }
    return show();
}

void MusicEditor::chooseNewInstrument() {
    if (!chooseInstrument || publishing()) {
        actions_.commands().notices().error(
            publishing() ? "Finish writing before opening another instrument."
                         : "There is no file chooser available.");
        return;
    }
    voiceFiles_.choose(chooseInstrument, {},
                       [this, revision = revision_, project = app_.projectGeneration(),
                        branch = app_.versions().branch()](std::string path) {
                           if (revision_ != revision || project != app_.projectGeneration() ||
                               branch != app_.versions().branch()) {
                               actions_.commands().notices().error(
                                   "The song or draft changed. Open the instrument again.");
                               return;
                           }
                           openInstrumentFile(std::move(path));
                       });
}

bool MusicEditor::dropInstrument(const std::vector<std::filesystem::path>& files) {
    if (std::none_of(files.begin(), files.end(),
                     [](const auto& file) { return paths::extensionIs(file, ".instrument"); }))
        return false;
    if (files.size() != 1) {
        actions_.commands().notices().error("Drop one instrument file on its own.");
        return true;
    }
    openInstrumentFile(files.front().string());
    return true;
}

void MusicEditor::openInstrumentFile(std::string path) {
    voiceFiles_.invalidate();
    if (publishing() || (w_.code && w_.code->adjusting())) {
        actions_.commands().notices().error(
            "Finish the current edit before opening an instrument.");
        return;
    }
    if (w_.code) panel_.root().focus(w_.code);
    if (auto ready = prepareOpening(); !ready) {
        actions_.commands().notices().error(ready.error());
        return;
    }
    readVoiceFile(std::move(path), VoiceDialog::NewDraft);
}

void MusicEditor::saveVoiceFile() {
    if (!w_.code || !checked_ || voice_.empty() || !valid() || publishing()) return;
    const auto& names = check_.instrumentMaterial;
    const bool samples = names && std::find(names->begin(), names->end(), voice_) != names->end();
    // A sampling voice reads the selected input, whose length the check gives.
    if (!samples || !check_.input || !check_.input->seconds)
        return chooseVoiceFile(VoiceDialog::Save);

    voiceFiles_.askShare(*check_.input->seconds, [this, checked = checkRevision_,
                                                  revision = revision_, name = voice_] {
        follow();
        if (!checked_ || revision != revision_ || checked != checkRevision_ || voice_ != name)
            return status("The instrument changed. Check it before saving again.");
        chooseVoiceFile(VoiceDialog::Save);
    });
}

void MusicEditor::chooseVoiceFile(VoiceDialog mode) {
    const bool save = mode == VoiceDialog::Save;
    if (!chooseInstrument || !w_.code || !valid() || draft_.env || publishing()) return;
    if (save && (!checked_ || voice_.empty())) return;
    const auto name = save ? voice_ : std::string();
    voiceFiles_.choose(
        chooseInstrument, name,
        [this, name, mode, revision = revision_, checked = checkRevision_](std::string path) {
            if (!w_.code) return;
            if (w_.code->adjusting())
                return status("Finish adjusting the code, then choose the file.");
            panel_.root().focus(w_.code);
            follow();
            if (revision != revision_ || !valid() || publishing())
                return status("The draft changed. Choose the file again.");
            if (name.empty()) return readVoiceFile(std::move(path), mode);
            // The native dialog may outlive a change to the voice or its input.
            // Don't export a recording the musician did not agree to share.
            if (!checked_ || name != voice_ || checked != checkRevision_)
                return status("The instrument changed. Check it before saving again.");
            Request r{Action::SaveFile};
            r.path = std::move(path);
            request(std::move(r));
        });
}

void MusicEditor::readVoiceFile(std::string path, VoiceDialog mode) {
    stop();
    due_.reset();
    alert_.clear();
    const bool locate = mode == VoiceDialog::Locate;
    auto args = Value::object({{"voice_file", path}, {"include_source", true}, {"job", true}});
    if (locate) args["voice_hash"] = draft_.voiceHash;
    Request r{Action::OpenFile};
    r.locate = locate;
    if (mode == VoiceDialog::NewDraft)
        r.opening = Opening{std::nullopt, app_.projectGeneration(), app_.versions().branch()};
    r.path = std::move(path);
    if (auto started = jobs_.start("music.check", std::move(args), {std::move(r), {}, draft_});
        !started)
        return fail(cmd::encodeError(started.error(), cmd::ErrorFormat::Rpc), Action::OpenFile);
    status("Opening instrument…");
}

void MusicEditor::importVoice(const Job& job, const music_results::Check& result) {
    const auto& opening = job.request.opening;
    if (!w_.code || (!opening && !valid()) || w_.code->adjusting()) return;
    if (opening && (opening->project != app_.projectGeneration() ||
                    opening->branch != app_.versions().branch()))
        return status("The song changed. Open the instrument again.");
    panel_.root().focus(w_.code);
    if (!jobs_.current(job)) return status("The draft changed. Open the file again.");
    if (job.request.locate) {
        // This is the same recording in a new folder. Update its location
        // wherever undo could bring the old filename back into the draft.
        history_.apply(
            draft_, [&](Sources& x) { music_draft::relocate(x, job.sources, job.request.path); },
            true);
        schedule(Clock::now());
        return status("Found the instrument. Your code and settings are unchanged.");
    }
    const auto& names = result.instruments;
    if (names.size() != 1) return status("Choose a file holding one instrument.");
    status({});
    replace([this, opening, name = names.front(), source = result.source.value_or(""),
             seed = std::to_string(result.seed), path = job.request.path,
             hash = result.voiceHash.value_or(""), samples = result.input.has_value()] {
        if (!w_.code || (!opening && !valid()) || publishing()) return;
        if (opening || draft_.instrument) {
            // A standalone file has no target in the song. Likewise, opening a
            // different definition on a player must never update it in place.
            Draft next;
            if (opening) {
                if (opening->project != app_.projectGeneration() ||
                    opening->branch != app_.versions().branch())
                    return status("The song changed. Open the instrument again.");
                next.project = opening->project;
                next.branch = opening->branch;
                const auto [position, length] = range ? range() : std::pair{0., 4.};
                next.position = std::max(position, 0.);
                next.length = number(length);
            } else {
                next.project = draft_.project;
                next.branch = draft_.branch;
                next.position = draft_.position;
                next.length = draft_.length;
            }
            next.name = name;
            next.source = source;
            next.seed = seed;
            next.input = samples ? "file" : "none";
            next.voicePath = samples ? path : "";
            next.voiceHash = samples ? hash : "";
            load(std::move(next));
            file_->voiceProgram = source;
            return;
        }
        remember();
        file_ = std::make_shared<LibraryFile>();
        file_->voiceProgram = source;
        draft_.name = name;
        draft_.source = source;
        draft_.values.clear();
        draft_.seed = seed;
        draft_.input = samples ? "file" : "none";
        draft_.voicePath = samples ? path : "";
        draft_.voiceHash = samples ? hash : "";
        followSources();
        showProgram();
    });
}

void MusicEditor::addTestPhrase() {
    if (voice_.empty() || publishing() || !valid() || draft_.source != file_->voiceProgram ||
        checkedSource_ != draft_.source)
        return;
    const int root = w_.keys->selected();
    std::vector<int> keys;
    for (int i = 0; i < 128; ++i)
        if (w_.keys->mapped(i)) keys.push_back(i);
    if (keys.empty() || !w_.keys->mapped(root)) return;
    const auto start =
        static_cast<std::size_t>(std::find(keys.begin(), keys.end(), root) - keys.begin());
    const auto key = [&](int interval, int pad) {
        if (keys.size() == 128) return root + (root > 120 ? -interval : interval);
        return keys[(start + static_cast<std::size_t>(pad)) % keys.size()];
    };
    double lengthBeats = 0;
    if (!parse(draft_.length, lengthBeats)) return status("Set the length in beats first.");
    const auto scale = std::min(1., lengthBeats / 4);
    if (scale < .005) return status("Give the phrase at least 0.02 beats before adding it.");
    std::string phrase = "\n";
    const auto note = [&](double at, int pitch, double length, double accent) {
        phrase += "play(voice, " + number(at * scale, 6) + ", \"" +
                  MusicKeyboard::pitchName(pitch) + "\", " + number(length * scale, 6) + ", " +
                  (word_.empty() ? number(.22 * accent, 3) + ", 0, " + number(accent)
                                 : "{word=\"" + word_ + "\", gain=" + number(.22 * accent, 3) +
                                       ", velocity=" + number(accent) + "}") +
                  ")\n";
    };
    note(0, root, .6, .84);
    note(.75, key(3, 1), .18, .48);
    note(1, key(7, 2), .9, 1);
    note(2.25, key(5, 1), .38, .65);
    note(2.75, root, 1.2, .55);
    if (draft_.source.size() + phrase.size() > 65536)
        return status(
            "There isn't room for a test phrase. Try a key or create an instrument track.");
    remember();
    showCode();
    draft_.source += phrase;
    w_.code->setText(draft_.source);
    w_.code->setCaret(draft_.source.size());
    panel_.root().focus(w_.code);
    changed();
    schedule(Clock::now());
    if (app_.engine()) request({Action::Preview});
}
}  // namespace supple::gui
