// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "plan.h"

namespace supple::music::detail {
// The live script and the editable music program have the same bounds.
Result<int> liveVoice(const Plan& plan, std::string_view& name);
// Stable declaration shared by editable code and the installed identity.
std::string wordTable(const Score& score, std::string_view name);
}  // namespace supple::music::detail
