// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/bus.h>

namespace supple::cmd {
json::Value encodeError(const Error& error, ErrorFormat format) {
    auto out = json::Value::object({{"code", error.code}, {"message", error.message}});
    if (format != ErrorFormat::Cli || !error.path.empty()) out["path"] = error.path;
    if (format != ErrorFormat::Cli || !error.hint.empty()) out["hint"] = error.hint;
    if (format != ErrorFormat::Command && error.loc) {
        out["line"] = error.loc->line;
        out["column"] = error.loc->column;
    }
    if (!error.details.empty()) {
        auto details = json::Value::array();
        for (const auto& detail : error.details) details.push_back(encodeError(detail, format));
        out["details"] = std::move(details);
    }
    return out;
}

Result<json::Value> CommandInfo::Prepared::operator()(Context& context) const {
    Context::InvocationScope scope(context);
    for (const auto& w : warnings) context.warn(w.code, w.message, w.path);
    return run(context);
}

Status CommandInfo::validate(const json::Value& input) const {
    auto call = prepare(input);
    if (!call) return std::move(call).error();
    return {};
}

Result<json::Value> CommandInfo::invoke(const json::Value& input, Context& context) const {
    auto call = prepare(input);
    if (!call) return std::move(call).error();
    return (*call)(context);
}

}  // namespace supple::cmd
