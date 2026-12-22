// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <functional>
#include <memory>
#include <vector>
#include "supple/engine/music_results.h"
#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/ui/node.h"

namespace supple::gui {
namespace music_results = engine::music_results;

// A miniature of the checked score, not of the item after trims, looping or FX.
// Its note numbers are the indices accepted by music.preview.
class MusicPhrase final : public ui::Node {
  public:
    MusicPhrase();
    bool keysOnly() const { return audio_ && instrument_ && notes_.empty(); }
    std::function<void(int event, int line)> onListen;
    // A right-click on an audio note. MIDI and automation have no inside to show.
    std::function<void(int event, int line)> onInspect;
    void setScore(const music_results::Check& check,
                  std::shared_ptr<const model::SessionTimeMap> tempo = {});
    void setMidiLane(const music_results::Check& report, const music_results::MidiLane* lane);
    void setPending(bool waiting);
    void setPlayhead(double beat);
    void setLine(int line);
    // Rings one audio note by its one-based number, 0 for none. Numbers belong
    // to one score, so setScore clears it. Calls nothing back.
    void setSelectedEvent(int event);
    // Every strike affected by the proposed spelling, in event order.
    void setWordEvents(std::vector<int> events, std::string caption = {});
    std::function<bool(int step)> onWord;
    bool onKey(const ui::KeyEvent& e) override;
    void onFocus(bool) override { invalidate(); }
    void paint(ui::Canvas& canvas) override;
    bool onPointer(const ui::PointerEvent& e) override;
    void onHover(bool hovered) override;
    ui::Hint hintAt(ui::Point point) const override;
    std::string valueText() const override;

  private:
    struct Note {
        int number, line, pitch, voice;
        double start, end, heldUntil;
        std::string name;
        float level;
        std::string turns = {};
    };
    struct Point {
        model::EnvPoint value;
        double base;
        int line;
    };
    ui::Point anchor(double beat, double value) const;
    void drawCurve(ui::Canvas& c) const;
    std::string reading(double value) const;
    ui::Rect bar(const Note& note) const;
    int hit(ui::Point point) const;
    std::string caption(int note) const;
    std::vector<Note> notes_;
    std::vector<Point> points_;
    struct ControlPoint {
        double beat;
        int value;
    };
    std::vector<ControlPoint> controller_;
    bool byHand_ = false, bend_ = false, cropped_ = false;
    void drawController(ui::Canvas& c) const;
    std::vector<double> profile_;
    std::string unit_;
    std::shared_ptr<const model::SessionTimeMap> tempo_;
    double floor_ = 0, ceiling_ = 1, origin_ = 0;
    bool waiting_ = false, instrument_ = false, audio_ = false;
    double beats_ = 1, head_ = -1;
    int low_ = 0, high_ = 0, voices_ = 0;
    int hover_ = -1, line_ = -1, selected_ = 0;
    std::vector<int> wordEvents_;
    std::string wordCaption_;
    std::vector<std::size_t> order_;
    bool more_ = false;
};

}  // namespace supple::gui
