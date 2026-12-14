// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/base/result.h>
#include <supple/json/value.h>
namespace supple::json {
struct WriteOptions {
    bool pretty = true;
    bool sortKeys = false;
    int indent = 2;
    int maxLineWidth = 100;
};
Result<std::string> write(const Value& value, const WriteOptions& options = {});
std::string writeCompact(const Value& value);
// The first bytes of writeCompact, for logs. Can end inside a UTF-8 sequence.
std::string writeCompactPrefix(const Value& value, std::size_t bytes);
std::string writeCanonical(const Value& value, int maxLineWidth = 100);
std::string formatDouble(double value);
}  // namespace supple::json
