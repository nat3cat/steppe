// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <array>
#include "supple/base/ascii.h"
#include "supple/base/hash.h"

using namespace supple;

TEST_CASE("ASCII case folding leaves every other byte alone") {
    CHECK(ascii::lower("Kick 01 É@[`{") == "kick 01 É@[`{");
    static_assert(ascii::lower('Z') == 'z' && ascii::upper('z') == 'Z');
    CHECK(ascii::equalsIgnoreCase("ReaPlugs", "rEAPLUGS"));
    CHECK_FALSE(ascii::equalsIgnoreCase("É", "é"));
    CHECK_FALSE(ascii::equalsIgnoreCase("a", "ab"));
    CHECK(ascii::startsWithIgnoreCase("Drum Bus", "drum"));
    CHECK_FALSE(ascii::startsWithIgnoreCase("Dr", "drum"));
}

TEST_CASE("a case-insensitive search finds the needle anywhere") {
    CHECK(ascii::containsIgnoreCase("Parallel Drum Bus", "DRUM b"));
    CHECK(ascii::containsIgnoreCase("Bus", "bus"));
    CHECK(ascii::containsIgnoreCase("Bus", ""));
    CHECK_FALSE(ascii::containsIgnoreCase("Bus", "buss"));
    CHECK_FALSE(ascii::containsIgnoreCase("", "b"));
}

TEST_CASE("trim removes white space at both ends only") {
    CHECK(ascii::trim(" \t\r\n a b \v\f") == "a b");
    CHECK(ascii::trim(" \n") == "");
    CHECK(ascii::trim("") == "");
}

TEST_CASE("a label's key is its words in lower case") {
    CHECK(ascii::labelKey("High Cut (Hz)") == "high_cut_hz");
    CHECK(ascii::labelKey("12 dB/oct") == "p12_db_oct");
    CHECK(ascii::labelKey(" é ") == "");
}

TEST_CASE("FNV-1a gives the published 64-bit values") {
    CHECK(fnv1a("") == 0xcbf29ce484222325u);
    CHECK(fnv1a("a") == 0xaf63dc4c8601ec8cu);
    CHECK(fnv1a("foobar") == 0x85944171f73967e8u);
    constexpr std::array bytes{std::byte{'f'}, std::byte{'o'}, std::byte{'o'}};
    CHECK(Fnv1a().bytes(bytes).text("bar").value() == fnv1a("foobar"));
}
