// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "supple/engine/app.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"

using namespace supple;
using namespace supple::engine;

TEST_CASE("copying a take from history retains its opaque FX state after save and reopen") {
    model::EditTxn base(model::Session::create(), 1);
    model::Track channel;
    channel.parent = model::kMaster;
    const auto track = base.create(channel);
    base.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(track); });
    auto empty = requireValue(base.commit());

    model::EditTxn saved(empty, 2);
    model::FxInstance fx;
    fx.plugin.id = "test.opaque";
    fx.state = "sha256:clipboard";
    const auto blob = std::make_shared<const model::Blob>(model::Blob{{1, 2, 3, 4}});
    saved.putBlob(*fx.state, blob);
    model::Take take;
    take.chain.push_back(saved.create(fx));
    const auto original = saved.create(take);
    model::Item item;
    item.track = track;
    item.takes = {original};
    item.activeTake = original;
    saved.create(item);
    auto source = requireValue(saved.commit());

    // Copy, undo to before the take/state existed, then paste the retained version.
    model::EditTxn pasted(empty, 3);
    auto copy = requireValue(copyTake(source, pasted, original, take));
    item.takes = {copy};
    item.activeTake = copy;
    pasted.create(item);
    auto result = requireValue(pasted.commit());
    CHECK(result.blobs.contains(*fx.state));
    auto reopened = requireValue(model::parseProject(model::serializeProject(result)));
    const auto& copied = *reopened.takes.find(copy);
    REQUIRE(copied.chain.size() == 1);
    CHECK(reopened.fx.find(copied.chain.front())->state == fx.state);
    const auto state = reopened.blobs.find(*fx.state);
    REQUIRE(state != reopened.blobs.end());
    CHECK(state->second->data == blob->data);
}
