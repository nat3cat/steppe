// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

// Runtime products get all capabilities from their script. The framework's
// settings path also needs a name before the catalog is first opened. Each
// module supplies these two strings at link time, keeping Files.cpp common.
namespace product::info {
extern const char* const kName;
extern const char* const kVendor;
}  // namespace product::info
