// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <array>
#include <functional>
#include <optional>
#include "supple/engine/music_results.h"
#include "supple/json/value.h"
#include "supple/ui/widgets.h"

namespace supple::ui {
class TextArea;
}

namespace supple::gui {
namespace music_results = engine::music_results;
namespace music_ui {
class HarmonicDrawing;
}

// An inspector for one performance. It reads music.trace, has no graph or
// audio engine of its own and asks the music editor for every audition.
class MusicInside final : public ui::Node {
  public:
    MusicInside();
    enum class Listen { Dry, Tap, Without };
    std::function<void(int line)> onSource;
    std::function<void(Listen how, std::string address)> onListen;
    std::function<void()> onPage, onWindow;
    std::function<void(ui::Node&, const std::vector<std::string>&)> onKnobs;
    std::function<void(std::string stage, std::string op, json::Value levels)> onTry;
    std::function<void()> onLeave;
    std::function<void(const music_results::StageEdit& edit)> onUse;
    bool onKey(const ui::KeyEvent& e) override;
    ui::Node* list() const;
    bool detail() const;
    // The canonical C++ of the selected component, read-only, in place of
    // the list. It closes, or follows the selection, rather than show
    // another stage's text.
    bool readingSource() const;
    int first() const;
    void reset();
    void pending(bool sameStrike = false);
    bool resetWindow();
    void setWindow(json::Value& args) const;
    // The offered edit, to measure the note with it in place.
    const music_results::StageEdit* trial() const;
    void failed(std::string message);
    void display(const music_results::Trace& path);
    // A trace reply. One that does not match the music.trace schema shows
    // as a failed measurement.
    void display(const json::Value& path);
    void playhead(double fraction);

    bool comparing(std::string_view stage) const;
    bool matches(const json::Value& levels) const;
    bool onChoice(const ui::Node* node) const;
    void leave();
    void rendering(std::string_view operation);
    // The edit music.preview offers for the sound just heard, or null.
    void heard(const music_results::StageEdit* edit, bool temporaryWord);
    void measured(const music_results::Trace* path);
    void interrupted(std::string message = {});

  private:
    struct Stages;
    Stages* stages_;
    music_ui::HarmonicDrawing* drawing_;
    ui::Label *title_, *count_, *info_;
    ui::Button *details_, *back_, *next_, *dry_, *tap_, *without_, *second_, *line_;
    ui::Node *controls_, *choices_;
    ui::Button *change_, *use_, *zoom_, *wires_, *previous_, *knobs_, *source_;
    ui::Node* component_;
    ui::Label *componentTitle_, *componentStats_, *componentInputs_;
    ui::TextArea* code_;
    std::string sourceId_, sourceText_;
    std::size_t sourceCaret_ = 0;
    void openSource();
    void closeSource();
    void syncSource();
    bool sourceKey(const ui::KeyEvent& e);
    std::array<ui::Button*, 4> options_{};
    int selected_ = 0;
    std::string comparison_;
    std::optional<music_results::StageEdit> edit_;
    void wiring();
    void showKnobs();
    void zoom(double at = -1);
    void choose();
    void hear(int index);
    void use();
    void update();
    void move(int page);
    void play(Listen how, int slot = 0);
    void jump();
};
}  // namespace supple::gui
