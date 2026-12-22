// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the bus's own files share.
#pragma once

#include <supple/cmd/bus.h>
#include <string>
#include <string_view>

namespace supple::cmd::detail {

std::string kindName(Kind);
std::string exposureName(Exposure);
std::string stringField(const json::Value&, std::string_view key);  // empty unless a string

}  // namespace supple::cmd::detail
