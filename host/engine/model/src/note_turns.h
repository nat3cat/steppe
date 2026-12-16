// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/midi/midi.h>
#include <string_view>

namespace supple::model::detail {
// One check for project loading, in-memory transactions and the command bus.
Status checkKnob(const midi::Knob& knob);
Status checkTurns(std::span<const midi::Turn> turns, std::string_view path);
}  // namespace supple::model::detail
