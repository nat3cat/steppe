// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A notation text after parsing: its header, bars and voices, still as
// tokens. parse.cpp fills it in and compile.cpp turns it into MIDI.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "internal.h"

namespace supple::notation::internal {

struct Token {
    std::string text;
    int line;
    int column;
};
using Tokens = std::vector<Token>;

// Problems found so far. A phrase inside a program also has a budget here:
// running out of it, or a cancellation, stops the compilation at once, while
// ordinary problems are collected and reported together.
class Issues {
  public:
    explicit Issues(PhraseBudget* budget) : budget_(budget) {}

    // The text is a phrase in a program: notes only, each with an origin.
    bool phrase() const { return budget_ != nullptr; }
    void add(std::string code, std::string message, const Token& at, std::string hint);
    // Charge work before doing it. Always succeeds outside a phrase.
    bool spend(std::size_t work, const Token& at);
    bool spendNote(const Token& at);
    bool halted() const { return halt_.has_value(); }
    bool any() const { return halted() || !errors_.empty(); }
    Error take();

  private:
    void halt(const char* code, const char* message, const Token& at, const char* hint);

    PhraseBudget* budget_;
    std::optional<Error> halt_;
    std::vector<Error> errors_;
};

// The meter of every bar and where each one starts. Bar 0 is the pickup.
class Bars {
  public:
    explicit Bars(const CompileContext& context) : host_(context.meterAt) {}

    int ppq = 960;
    std::int64_t pickup = 0;

    midi::Meter meter(int bar) const;
    void change(int bar, midi::Meter meter) { changes_[bar] = meter; }
    std::int64_t ticks(int bar) const { return bar == 0 ? pickup : barTicks(meter(bar), ppq); }
    std::int64_t start(int bar, Issues& issues);

  private:
    const std::function<midi::Meter(int bar)>& host_;
    std::map<int, midi::Meter> changes_;
    std::vector<std::int64_t> starts_;
};

struct Bar {
    std::vector<Tokens> rows;
    int line = 0;
};
struct Voice {
    std::string name;
    int channel = 0, velocity = 96, accent = 127, ghost = 40, octave = 3;
    bool grid = false;
    std::int64_t step = 0, hitLength = 0;
    int lastBar = 0;
    std::map<int, Bar> bars;
};
struct Lane {
    midi::ControlKind kind = midi::ControlKind::CC;
    int channel = 0, number = 0;
    double range = 2.0;
    std::vector<Tokens> points;
};
struct Events {
    int channel = 0;
    std::vector<Tokens> points;
};

struct Document {
    explicit Document(const CompileContext& context) : bars(context) {}

    Bars bars;
    std::optional<double> tempo;
    std::optional<std::pair<int, std::int64_t>> length;  // whole bars, then ticks
    int lastBar = 0;
    Token lengthToken{"length", 1, 1}, lastBarToken{"", 1, 1};
    std::vector<Voice> voices;
    std::vector<Lane> lanes;
    std::vector<Events> events;
};

Document parse(std::string_view text, const CompileContext& context, Issues& issues);

// Read one token, adding an issue when it is not what its place calls for.
std::optional<int> readChannel(const Token& token, Issues& issues);
std::optional<int> readVelocity(const Token& token, Issues& issues);
std::optional<int> readPitch(const Token& token, Issues& issues);
std::optional<std::int64_t> readDuration(const Token& token, int ppq, Issues& issues,
                                         bool allowZero = false);

// The likeliest intended spelling. Ties keep the order of the choices.
std::string closest(std::string_view input, const std::vector<std::string>& choices);

}  // namespace supple::notation::internal
