// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How much a project's racks hold (rack.md#in-the-project), and what a command says past it.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "rack/rack_app.h"
#include "supple/base/files.h"
#include "supple/model/schemas.h"

using namespace app_test;

TEST_CASE("rack.add: a project holds a rack for every track, up to the model's limit") {
    constexpr std::size_t kMost = 1024;
    RackApp f;
    f.run("track.add");
    auto s = f.app->head();
    model::EditTxn t(s, s.version + 1);
    for (std::size_t k = 0; k < kMost - 1; ++k) t.create(model::Rack{{model::Kind::Track, 1}, ""});
    const auto path = f.dir / "racks.json";
    REQUIRE(writeFileAtomic(path, model::serializeProject(requireValue(t.commit()))));
    REQUIRE(f.app->open(path));

    f.run("rack.add", R"({"track":"tr_1"})");
    CHECK(f.app->head().racks.size() == kMost);
    const auto version = f.app->head().version;
    const auto refused = requireError(f.call("rack.add", j(R"({"track":"tr_1"})")));
    CHECK(refused.code == "rack.limit");
    CHECK(refused.message == "a project holds at most 1024 racks");
    CHECK(f.app->head().version == version);

    REQUIRE(f.app->save(path));
    RackApp reopened;
    REQUIRE(reopened.app->open(path));
    CHECK(reopened.app->head().racks.size() == kMost);
}
