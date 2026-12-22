// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/edit_runner.h"

#include <algorithm>
#include <charconv>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

#include "supple/model/groups.h"

namespace supple::gui {
namespace {

// "$step2.item": step 2's "item".
struct StepRef {
    std::size_t step = 0;
    std::string member;
};

std::optional<StepRef> stepRef(const json::Value& value) {
    constexpr std::string_view prefix = "$step";
    if (!value.isString() || !value.asString().starts_with(prefix)) return std::nullopt;
    const std::string_view rest = std::string_view(value.asString()).substr(prefix.size());
    StepRef ref;
    const auto parsed = std::from_chars(rest.data(), rest.data() + rest.size(), ref.step);
    if (parsed.ec != std::errc{}) return std::nullopt;
    if (parsed.ptr != rest.data() + rest.size()) ref.member = parsed.ptr + 1;  // past the dot
    return ref;
}

std::optional<model::Id> itemOf(const views::EditStep& step) {
    const json::Value* item = step.args.find("item");
    return item && item->isString() ? model::Id::parse(item->asString()) : std::nullopt;
}

bool editsLinkedItems(std::string_view command) {
    return command == "item.set" || command == "item.move" || command == "item.split" ||
           command == "item.duplicate" || command == "item.remove";
}

}  // namespace

Result<json::Value> runEditSteps(UiCommands& commands, const std::string& label,
                                 const std::vector<views::EditStep>& steps) {
    const model::Session before = commands.app().view();
    std::map<std::string, std::set<model::Id>, std::less<>> named;  // by command
    for (const views::EditStep& step : steps)
        if (const auto item = itemOf(step)) named[step.command].insert(*item);
    auto namesWholeGroup = [&](const std::string& command, model::Id item) {
        const auto peers = model::linkedItems(before, item);
        return peers.size() > 1 && std::ranges::all_of(peers, [&](model::Id peer) {
                   return named[command].contains(peer);
               });
    };

    std::vector<json::Value> results;
    std::vector<bool> alone;  // which steps were told to leave the group
    SUPPLE_TRY(commands.tryTransact(label, [&]() -> Status {
        for (views::EditStep step : steps) {
            bool bypass = false;
            if (const auto item = itemOf(step)) {
                bypass = namesWholeGroup(step.command, *item);
            } else if (const json::Value* made = step.args.find("item")) {
                // What an earlier step made belongs to the group as its source did.
                const auto ref = stepRef(*made);
                bypass = ref && ref->step < alone.size() && alone[ref->step];
            }
            alone.push_back(bypass);
            if (bypass && editsLinkedItems(step.command)) step.args["bypass_groups"] = true;
            if (step.args.isObject())
                for (auto& [key, value] : step.args.asObject())
                    if (const auto ref = stepRef(value); ref && ref->step < results.size())
                        if (const json::Value* result = results[ref->step].find(ref->member))
                            value = *result;
            auto result = commands.tryRun(step.command, std::move(step.args));
            if (!result) return std::move(result).error();
            results.push_back(std::move(*result));
        }
        return {};
    }));
    return results.empty() ? json::Value::object() : std::move(results.back());
}

}  // namespace supple::gui
