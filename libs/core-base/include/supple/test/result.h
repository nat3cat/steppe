// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <doctest/doctest.h>
#include <supple/base/result.h>
#include <source_location>
#include <utility>

namespace supple {

// Report at the call site, as REQUIRE would. Keep the full error including
// the command path and hint when an operation unexpectedly fails.
template <class T>
T requireValue(Result<T> result, std::source_location at = std::source_location::current()) {
    if (!result) DOCTEST_ADD_FAIL_AT(at.file_name(), static_cast<int>(at.line()), result.error());
    return std::move(result).value();
}

template <class T>
Error requireError(Result<T> result, std::source_location at = std::source_location::current()) {
    if (result)
        DOCTEST_ADD_FAIL_AT(at.file_name(), static_cast<int>(at.line()), "expected an error");
    return std::move(result).error();
}

}  // namespace supple
