// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <array>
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

// Removes a take with its FX, the envelopes on it and its FX, and its MIDI
// source when nothing else uses it (take.remove, item.remove; take_commands.cpp).
// The item's take list is the caller's to update.
Status removeTakeObjects(model::EditTxn& t, const model::Session& s, model::Id take);

namespace detail {
enum class CycleBy { Wrapper, Own, Nested };
struct CycleRow {
    model::CycleEdgeKind edge;
    std::string_view command;  // the command that makes or redirects it
    std::string_view field;    // the argument; "" for the command whatever it gives
    std::string_view path;     // where the refusal points
    std::string_view message;  // the registry's words for the cause
    std::string_view hint;
    CycleBy by = CycleBy::Wrapper;
};
extern const std::array<CycleRow, 29> kCycleRows;
struct CycleRefusal {
    std::string message, hint;
};
std::string copiedPath(std::string_view command);
std::optional<CycleRefusal> closesCycle(std::string_view command);
void declareEditErrors(std::string_view name, std::vector<cmd::ErrorSpec>& errors);

using Fields = model::EditTxn::EditFields;
Status checkFrozen(std::string_view name, const model::Session& before, const Fields& arguments);
Status checkLinked(std::string_view name, const model::Session& before, const json::Value& fields,
                   std::vector<model::Id>& linked);
void prepareLinked(std::string_view name, json::Value& fields);
Status finishEdit(std::string_view name, bool edit, const model::Session& before,
                  const Fields& fields, cmd::Context& ctx, const Fields* finalArgs);
}  // namespace detail

// Run guards on the typed command after selector resolution. Each step,
// including a linked peer, has one stable snapshot and one set of fields.
template <class Args, class Output>
void addChecked(cmd::Registry& registry, cmd::Command<Args, Output> command) {
    detail::declareEditErrors(command.name, command.errors);
    if (command.kind != cmd::Kind::Query) {
        command.run = [run = std::move(command.run), args = command.args, name = command.name,
                       edit = command.kind == cmd::Kind::Edit](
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
                SUPPLE_TRY(detail::checkFrozen(name, prior, stepFields));
                auto result = run(a, ctx);
                if (!result) return std::move(result).error();
                SUPPLE_TRY(detail::finishEdit(name, edit, prior, stepFields, ctx,
                                              last ? &fields : nullptr));
                return result;
            };
            if constexpr (requires {
                              input.item;
                              input.bypassGroups;
                          }) {
                std::vector<model::Id> linked;
                if (edit && !input.bypassGroups && !before.groups.empty())
                    SUPPLE_TRY(detail::checkLinked(name, before, fields(), linked));
                if (!linked.empty()) {
                    auto result = apply(input, before, fields, false);
                    if (!result) return std::move(result).error();
                    auto peerFields = fields();
                    const detail::Fields peerArgs = [&peerFields]() -> const json::Value& {
                        return peerFields;
                    };
                    detail::prepareLinked(name, peerFields);
                    for (auto peer : linked) {
                        peerFields["item"] = peer.str();
                        auto each = args.decode(peerFields);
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
