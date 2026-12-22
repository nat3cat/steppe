// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// What the server and the client both write on the socket.
#include <supple/json/json.h>
#include <string>

namespace supple::rpc::detail {
inline bool validId(const json::Value& id) { return id.isString() || id.isInt() || id.isNull(); }
inline std::string line(const json::Value& value) { return json::writeCompact(value) + "\n"; }
}  // namespace supple::rpc::detail
