// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/paths.h>
#include <supple/product.h>
#include <supple/rpc/protocol.h>
#include <climits>
#include <optional>
#include <string>
#include <string_view>
#include "wire.h"

namespace supple::rpc {
bool requestIdFits(const json::Value& id) {
    if (!detail::validId(id)) return false;
    if (id.isString() && id.asString().size() > kMaxRequestIdBytes - 2) return false;
    return json::writeCompact(id).size() <= kMaxRequestIdBytes;
}
json::Value reply(const json::Value& id, json::Value result) {
    return json::Value::object({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
}
json::Value errorReply(const json::Value& id, int code, std::string message,
                       const std::optional<Error>& data) {
    auto error = json::Value::object({{"code", code}, {"message", std::move(message)}});
    if (data) error["data"] = errorJson(*data);
    return json::Value::object({{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}});
}
json::Value errorJson(const Error& error) { return cmd::encodeError(error, cmd::ErrorFormat::Rpc); }
Error errorFromJson(const json::Value& value) {
    if (!value.isObject()) return Error("rpc.remote", "remote error has no structured data");
    auto get = [&](std::string_view key) {
        auto* part = value.find(key);
        return part && part->isString() ? part->asString() : std::string{};
    };
    Error error(get("code"), get("message"), get("path"), get("hint"));
    auto position = [&](std::string_view key) -> std::optional<int> {
        auto* part = value.find(key);
        if (!part || !part->isInt() || part->asInt() < 0 || part->asInt() > INT_MAX)
            return std::nullopt;
        return static_cast<int>(part->asInt());
    };
    if (auto line = position("line"), column = position("column"); line && column)
        error.loc = SourceLoc{*line, *column};
    if (auto* details = value.find("details"); details && details->isArray())
        for (const auto& detail : details->asArray())
            error.details.push_back(errorFromJson(detail));
    return error;
}
std::filesystem::path socketPath(std::string_view instance) {
    const auto root = paths::runtime();
    return root / std::string(product::kSlug) / (std::string(instance) + ".sock");
}
}  // namespace supple::rpc
