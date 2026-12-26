// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "arrange/import_question.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include "shell/quantities.h"
#include "supple/engine/importable.h"
#include "supple/json/get.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"

namespace supple::gui {
namespace {

constexpr std::size_t kListed = 16;  // parts named of one file

struct MidiFile {
    std::string name;
    json::Value about;  // midi.file's answer
    std::size_t parts() const { return json::items(about, "parts").size(); }
};

std::string partNames(const MidiFile& file) {
    std::string out;
    std::size_t n = 0;
    for (const json::Value& part : json::items(file.about, "parts")) {
        if (++n > kListed) return out + " and " + std::to_string(file.parts() - kListed) + " more";
        out += (out.empty() ? "" : ", ") + json::text(part, "name");
    }
    return out;
}

struct Pace {
    double bpm = 120;
    std::string meter = "4/4";
    bool changes = false;
    bool operator==(const Pace&) const = default;
    std::string text() const {
        char beat[32];
        std::snprintf(beat, sizeof beat, "%g", bpm);
        return std::string(beat) + " BPM in " + meter + (changes ? ", with changes" : "");
    }
};

// Compared as shown: a file rounds a beat to microseconds.
double shown(double bpm) { return std::round(bpm * 100) / 100; }

Pace paceOf(const json::Value& about) {
    Pace out;
    const auto& tempos = json::items(about, "tempos");
    const auto& meters = json::items(about, "meters");
    if (!tempos.empty()) out.bpm = shown(json::number(tempos.front(), "bpm"));
    if (!meters.empty()) out.meter = json::text(meters.front(), "meter");
    out.changes = tempos.size() > 1 || meters.size() > 1;
    return out;
}

Pace paceOf(const model::Session& song) {
    const auto meter = song.timeMap->meterAt(1);
    return {shown(song.timeMap->bpmAt(0)),
            std::to_string(meter.numerator) + "/" + std::to_string(meter.denominator),
            song.tempo.size() > 1 || song.meters.size() > 1};
}

}  // namespace

void askImport(ui::Root& root, UiCommands& commands,
               const std::vector<std::filesystem::path>& files, ImportPlace place,
               std::function<void(std::optional<ImportChoice>)> then) {
    std::vector<MidiFile> midi;
    for (const auto& file : files)
        if (const auto* type = engine::importType(file); type && type->midi)
            // One that cannot be read is for the import to refuse.
            if (auto about =
                    commands.tryRun("midi.file", json::Value::object({{"path", file.string()}})))
                midi.push_back({file.filename().string(), std::move(*about)});
    std::string text;
    bool parts = false;
    for (const MidiFile& file : midi) {
        if (file.parts() < 2) continue;
        parts = true;
        text += (text.empty() ? "" : "\n") + (files.size() == 1 ? "It" : file.name) + " holds " +
                std::to_string(file.parts()) + " parts: " + partNames(file) + ".";
    }
    const model::Session& song = commands.app().head();
    const bool offerTempo = place == ImportPlace::Start && song.items.empty() &&
                            song.clips.empty() && !midi.empty() &&
                            paceOf(midi.front().about) != paceOf(song);
    if (!parts && !offerTempo) return then(ImportChoice{});

    const std::string its = files.size() == 1 ? "Its" : midi.front().name + "'s";
    if (offerTempo)
        text += (text.empty() ? "" : "\n") + its + " tempo is " +
                paceOf(midi.front().about).text() + ". The project's is " + paceOf(song).text() +
                ".";
    const std::string title =
        "Import " + (files.size() == 1 ? "\"" + files.front().filename().string() + "\""
                                       : counted(files.size(), "file", "files"));

    // What was chosen, for the one place that hears of every way it closes.
    struct Answer {
        std::optional<ImportChoice> choice;
        bool tempo = false;
    };
    const auto answer = std::make_shared<Answer>();
    // A tempo somebody has set stays unless they say otherwise.
    answer->tempo = offerTempo && paceOf(song) == Pace{};
    if (root.popupOpen()) root.closePopups();
    auto form = std::make_unique<ui::Dialog>("file.import", ui::Icon::Midi, title, 520);
    form->bodyLimit = 280;
    form->body().emplace<ui::TextBlock>("file.import.text", text, ui::Font::Ui, "small", "ink");
    if (offerTempo)
        form->body()
            .emplace<ui::Checkbox>("file.import.tempo", "Use the file's tempo and metre",
                                   answer->tempo)
            .onToggle = [answer](bool on) { answer->tempo = on; };
    auto& row = form->actions();
    row.emplace<ui::Node>("file.import.space");
    const auto button = [&](const char* id, const char* label, std::optional<bool> asParts) {
        return &row.emplace<ui::Button>(id, label, [&root, answer, asParts] {
            if (asParts) answer->choice = ImportChoice{*asParts, answer->tempo};
            root.closePopup();
        });
    };
    button("file.import.cancel", "Cancel", std::nullopt);
    ui::Button* go = nullptr;
    if (parts) {
        button("file.import.one", place == ImportPlace::Launcher ? "One clip" : "One track", false);
        go = button("file.import.parts", "A track for each part", true);
    } else {
        go = button("file.import.go", "Import", false);
    }
    go->primary = true;
    const std::uint64_t generation = commands.app().projectGeneration();
    root.openPopup(std::move(form), {}, ui::Placement::Center,
                   [answer, then = std::move(then), generation, &app = commands.app()] {
                       // Another project was opened under the question: not into that one.
                       then(app.projectGeneration() == generation ? answer->choice : std::nullopt);
                   });
    root.focus(go);
}

}  // namespace supple::gui
