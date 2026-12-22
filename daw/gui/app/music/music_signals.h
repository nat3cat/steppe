// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include "music/music_widgets.h"

#include <optional>
#include <string>
#include <vector>

namespace supple::gui::music_ui {

struct Wire {
    std::string id, port, name, reading, knobs;
    std::vector<std::string> controls;
    int step = 0, line = 0;
    bool control = false;
    std::string description() const;
};
struct Bin {
    double low, high, first;
};
// A C++ component written in the score. `source` is the canonical text the
// trace returns, kept byte for byte. `connections` describes each named input
// in declaration order: its reading and, when known, the stage feeding it.
struct Component {
    std::string name, source;
    std::vector<std::string> inputs, connections;
    int states = 0, instructions = 0, cost = 0;
    std::string summary() const;  // "C++" and stats()
    std::string stats() const;    // states, instructions and cost
};
struct Stage {
    std::string id, name, context, a, b, muteA, muteB, unit, inputs;
    bool sound = false, listen = false, bypass = false, output = false;
    int line = 0, uses = 0;
    double peak = 0, rms = 0, value = 0;
    std::vector<Bin> bins;
    std::vector<double> levels;
    bool weightList = false;
    std::vector<std::string> options;
    int step = 0;
    std::vector<Wire> incoming, outgoing;
    std::vector<std::string> controls;
    std::optional<Component> component;
};

std::string db(double x);
std::string timeLabel(double t);
std::string reading(double value);
std::string operationName(std::string_view op);
Stage readStage(const music_results::TraceStage& row);
void drawWave(ui::Canvas&, const Stage&, ui::Rect, ui::Color, bool close, bool chosen = true,
              float opacity = 1);

struct WireView {
    int picked = -1, hover = -1;
    int offset[2]{};
    int highlighted() const { return hover >= 0 ? hover : picked; }
    static const Wire* wire(const Stage&, int index);
    void paint(ui::Canvas&, ui::Rect bounds, const Stage&, double at, double duration, double head,
               bool close, bool pending);
    void scroll(const Stage&, ui::Rect bounds, ui::Point pt, float distance);
    int hit(const Stage&, ui::Rect bounds, ui::Point pt) const;
    bool navigate(const Stage&, ui::Rect bounds, int key);
};
}  // namespace supple::gui::music_ui
