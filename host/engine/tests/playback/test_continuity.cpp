// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What becomes of a node at a boundary (playback/continuity.h).
#include <doctest/doctest.h>

#include "playback/continuity.h"

using namespace supple::engine::detail;
using At = Boundary::Kind;

namespace {
struct Facts {
    bool elsewhere = false, live = false, ringsOn = false;
};
constexpr Goes at(const Boundary& boundary, const Facts& n) {
    return becomes(boundary, n.elsewhere, n.live, n.ringsOn);
}
template <class F>
void eachNode(F&& f) {
    for (int bits = 0; bits < 8; ++bits) {
        CAPTURE(bits);
        f(Facts{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0});
    }
}
}  // namespace

TEST_CASE("continuity: a cut plays on only in what someone has been heard through") {
    eachNode([](const Facts& n) {
        CHECK(at({.kind = At::Cut, .cut = Cut::RingOn}, n) ==
              (n.ringsOn ? Goes::RingsOn : Goes::Afresh));
        CHECK(at({.kind = At::Cut, .cut = Cut::Afresh}, n) == Goes::Afresh);
        CHECK(at({.kind = At::Cut, .cut = Cut::Hard}, n) == Goes::Afresh);
    });
}

TEST_CASE("continuity: a start leaves the live nodes alone, and begins the others afresh") {
    eachNode([](const Facts& n) {
        CHECK(at({.kind = At::Start}, n) == (n.live ? Goes::On : Goes::Afresh));
    });
}

TEST_CASE("continuity: a plan goes on with all but what another executor ran and keeps") {
    eachNode([](const Facts& n) {
        CHECK(at({.kind = At::Plan}, n) == (n.elsewhere ? Goes::Afresh : Goes::On));
        CHECK(at({.kind = At::Plan, .handedOver = true}, n) == Goes::On);
    });
}

TEST_CASE("continuity: an offer holds for one frame of one epoch, and only where there is one") {
    Handover offer{.at = 640, .epoch = 3, .state = true};
    CHECK(offer.goesOnAt(3, 640));
    CHECK_FALSE(offer.goesOnAt(3, 641));
    CHECK_FALSE(offer.goesOnAt(3, 639));
    CHECK_FALSE(offer.goesOnAt(4, 640));
    CHECK_FALSE(offer.goesOnAt(2, 640));
    offer.state = false;
    CHECK_FALSE(offer.goesOnAt(3, 640));
}
