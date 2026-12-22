// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "supple/engine/app.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
// Omission leaves a field unchanged; explicit null clears it. Preserve null
// inside the optional rather than letting the normal optional decoder erase it.
// A value that is not null is checked against `inner`.
template <class T>
schema::Schema<std::optional<json::Value>> clearable(std::string name, schema::Schema<T> inner) {
    auto ex = json::Value::object();
    ex["anyOf"] = json::Value::array();
    ex["anyOf"].push_back(inner.jsonSchema());
    auto null = json::Value::object();
    null["type"] = "null";
    ex["anyOf"].push_back(std::move(null));
    return {std::move(name),
            [inner](const json::Value& v, std::optional<json::Value>& out, schema::DecodeCtx& ctx,
                    const std::string& path) {
                if (!v.isNull()) {
                    T value{};
                    if (!inner.decodeInto(v, value, ctx, path)) return false;
                }
                out = v;
                return true;
            },
            [](const std::optional<json::Value>& v) { return v.value_or(json::Value()); }, ex};
}
inline schema::Schema<std::optional<json::Value>> clearableString(
    schema::Schema<std::string> inner) {
    return clearable("clearable_string", std::move(inner));
}

Status checkUnlocked(const model::Session& s, model::Id item, std::string path = "/item");
Status checkUnlockedTake(const model::Session& s, model::Id take, std::string path);
Status checkItemTrack(const model::Session& s, model::Id track, const std::vector<model::Id>& takes,
                      std::string path, const model::Session* from = nullptr);

// Whether takes may leave: the other takes of their warp bundles change with
// them, so those must not be locked or frozen.
Status checkTakesLeave(const model::Session& s, std::span<const model::Id> takes,
                       const std::string& path);

// What an edit reaches beyond the object it names, given to addChecked with the
// command. The defaults suit an edit of one object.
struct EditPolicy {
    enum class Frozen {
        Refuse,  // nothing on a frozen track changes
        Strip,   // `track` names its strip (its place, fader, sends): that may change
        Allow,   // the command answers for frozen tracks itself, or works outside their prints
    };
    Frozen frozen = Frozen::Refuse;
    // With Strip: the arguments that leave the print as it is; none given, all do.
    std::vector<std::string_view> stripArgs = {};

    // The argument that names what the edit copies: a copy that would pass the
    // project's route limit is refused there (ADR-0096).
    std::string_view copies = {};

    // An edit of one item that the items linked to it follow (unless
    // bypass_groups is set).
    struct Linked {
        std::vector<std::string_view> when = {};  // the arguments they follow; none given, all
        std::vector<std::string_view> own = {};   // the arguments they keep their own value of
        bool changes = true;                      // a locked linked item refuses the edit
    };
    std::optional<Linked> linked = {};

    // A modulation command refuses what its route cannot do; for any other edit
    // a route whose end went away goes with it, named in a warning.
    bool editsRoutes = false;
};

namespace detail {
using Fields = model::EditTxn::EditFields;
void declareEditErrors(std::string_view name, const EditPolicy& policy,
                       std::vector<cmd::ErrorSpec>& errors);
Status checkFrozen(const EditPolicy& policy, const model::Session& before, const Fields& fields);
// The items that follow this edit, each checked before the first is touched.
Result<std::vector<model::Id>> linkedPeers(const EditPolicy& policy, const model::Session& before,
                                           const json::Value& fields);
json::Value peerFields(const EditPolicy& policy, json::Value fields);
struct EditStep {
    std::string_view command;
    const EditPolicy& policy;
    bool edit = false;
};
Status finishEdit(const EditStep& step, const model::Session& before, const Fields& fields,
                  cmd::Context& ctx, const Fields* finalArgs);
}  // namespace detail

// Run guards on the typed command after selector resolution. Each step,
// including a linked peer, has one stable snapshot and one set of fields.
template <class Args, class Output>
void addChecked(cmd::Registry& registry, cmd::Command<Args, Output> command,
                EditPolicy policy = {}) {
    detail::declareEditErrors(command.name, policy, command.errors);
    if (command.kind != cmd::Kind::Query) {
        command.run = [run = std::move(command.run), args = command.args, name = command.name,
                       policy = std::move(policy), edit = command.kind == cmd::Kind::Edit](
                          const Args& input, cmd::Context& ctx) -> Result<Output> {
            auto& app = ctx.service<EngineApp>();
            const auto before = app.view();
            // Most edits never inspect the JSON form. In particular, a big MIDI
            // edit should not rebuild its entire note list just to check a key.
            std::optional<json::Value> cache;
            const auto encoded = [&]() -> const json::Value& {
                if (!cache) cache = args.encode(input);
                return *cache;
            };
            const detail::Fields fields = std::cref(encoded);
            const auto apply = [&](const Args& a, const model::Session& prior,
                                   const detail::Fields& stepFields, bool last) -> Result<Output> {
                SUPPLE_TRY(detail::checkFrozen(policy, prior, stepFields));
                auto result = run(a, ctx);
                if (!result) return std::move(result).error();
                SUPPLE_TRY(detail::finishEdit({name, policy, edit}, prior, stepFields, ctx,
                                              last ? &fields : nullptr));
                return result;
            };
            if constexpr (requires {
                              input.item;
                              input.bypassGroups;
                          }) {
                std::vector<model::Id> linked;
                if (edit && policy.linked && !input.bypassGroups && !before.groups.empty()) {
                    auto peers = detail::linkedPeers(policy, before, fields());
                    if (!peers) return std::move(peers).error();
                    linked = std::move(*peers);
                }
                if (!linked.empty()) {
                    auto result = apply(input, before, fields, false);
                    if (!result) return std::move(result).error();
                    auto theirs = detail::peerFields(policy, fields());
                    const detail::Fields peerArgs = [&theirs]() -> const json::Value& {
                        return theirs;
                    };
                    for (auto peer : linked) {
                        theirs["item"] = peer.str();
                        auto each = args.decode(theirs);
                        if (!each) return std::move(each).error();
                        auto changed = apply(*each, app.view(), peerArgs, peer == linked.back());
                        if (!changed) return std::move(changed).error();
                        if constexpr (requires {
                                          result->linkedLeft;
                                          result->linkedRight;
                                      }) {
                            result->linkedLeft.push_back(changed->left);
                            result->linkedRight.push_back(changed->right);
                        }
                        if constexpr (requires {
                                          result->linked;
                                          changed->id;
                                      })
                            result->linked.push_back(changed->id);
                    }
                    return result;
                }
            }
            return apply(input, before, fields, true);
        };
    }
    registry.add(std::move(command));
}
}  // namespace supple::engine
