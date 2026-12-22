// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// session.*: settings, chain and instances.
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "command_helpers.h"

namespace supple::sandbox {

namespace {
struct SessionSetArgs {
    std::optional<double> sampleRate;
    std::optional<std::int64_t> blockSize;
    std::optional<double> tempo;
    std::optional<std::string> meter;
    std::optional<double> tailLimitS;
};
struct SettingsResult {
    json::Value settings;
};
struct SessionGetResult {
    json::Value settings, chain, instances, renders;
};
}  // namespace

void registerSessionCommands(cmd::Registry& registry) {
    // session.get / session.set / session.reset
    {
        Command<NoArgs, SessionGetResult> c("session.get", Kind::Query, Exposure::McpTool);
        c.summary = "Show the session: settings, chain, instances and renders.";
        c.tags = {"session"};
        c.result = schema::object<SessionGetResult>("session")
                       .field("settings", &SessionGetResult::settings)
                       .field("chain", &SessionGetResult::chain)
                       .field("instances", &SessionGetResult::instances)
                       .field("renders", &SessionGetResult::renders)
                       .build();
        c.examples = {
            {"An empty session", obj("{}"),
             obj(R"({"settings": {"sample_rate": 48000.0, "block_size": 256, "tempo": 120.0, "meter": "4/4", "tail_limit_s": 5.0}, "chain": [], "instances": {}, "renders": {}})"),
             "empty"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<SessionGetResult> {
            json::Value v = S(ctx).summary();
            return SessionGetResult{*v.find("settings"), *v.find("chain"), *v.find("instances"),
                                    *v.find("renders")};
        };
        registry.add(std::move(c));
    }
    {
        Command<SessionSetArgs, SettingsResult> c("session.set", Kind::Edit, Exposure::McpTool);
        c.summary = "Change session settings (rate, block size, tempo, meter, tail limit).";
        c.description =
            "Only the given fields change. A rate or block size change reactivates plugins at the "
            "next render.";
        c.tags = {"session"};
        c.args =
            schema::object<SessionSetArgs>("session_set_args")
                .field("sample_rate", &SessionSetArgs::sampleRate,
                       schema::number().range(8000, 384000).unit(units::Unit::Hz))
                .field("block_size", &SessionSetArgs::blockSize, schema::integer().range(1, 8192))
                .field("tempo", &SessionSetArgs::tempo,
                       schema::number().range(1, 999).unit(units::Unit::bpm))
                .field("meter", &SessionSetArgs::meter,
                       schema::string().pattern("^[0-9]+/[0-9]+$", "meter like 3/4"))
                .field("tail_limit_s", &SessionSetArgs::tailLimitS, schema::number().range(0, 60))
                .build();
        c.result = schema::object<SettingsResult>("settings")
                       .field("settings", &SettingsResult::settings)
                       .build();
        c.examples = {
            {"Slow down, 3/4", obj(R"({"tempo": "90 bpm", "meter": "3/4"})"),
             obj(R"({"settings": {"sample_rate": 48000.0, "block_size": 256, "tempo": 90.0, "meter": "3/4", "tail_limit_s": 5.0}})"),
             "empty"}};
        c.run = [](const SessionSetArgs& a, Context& ctx) -> Result<SettingsResult> {
            Session& s = S(ctx);
            SessionSettings st = s.settings();
            if (a.sampleRate) st.sampleRate = *a.sampleRate;
            if (a.blockSize) st.blockSize = static_cast<std::uint32_t>(*a.blockSize);
            if (a.tempo) st.tempo = *a.tempo;
            if (a.tailLimitS) st.tailLimitSeconds = *a.tailLimitS;
            if (a.meter) {
                const auto slash = a.meter->find('/');
                int n = 0, d = 0;
                const char* b = a.meter->data();
                const bool okN = std::from_chars(b, b + slash, n).ec == std::errc{};
                const bool okD =
                    std::from_chars(b + slash + 1, b + a.meter->size(), d).ec == std::errc{};
                if (!okN || !okD || n < 1 || n > 64 || d < 1 || d > 64)
                    return Error("sandbox.settings", "invalid meter", "/meter",
                                 "N/D with N 1..64 and D one of 1, 2, 4, 8, 16, 32, 64");
                st.numerator = static_cast<std::uint16_t>(n);
                st.denominator = static_cast<std::uint16_t>(d);
            }
            SUPPLE_TRY(s.setSettings(st));
            return SettingsResult{toJson(s.settings())};
        };
        registry.add(std::move(c));
    }
    {
        Command<NoArgs, Empty> c("session.reset", Kind::Action, Exposure::McpTool);
        c.summary = "Unload every plugin, delete renders and restore default settings.";
        c.description = "Not undoable. Saved presets are kept.";
        c.tags = {"session"};
        c.examples = {{"Start over", obj("{}"), obj("{}"), "synth_loaded"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<Empty> {
            S(ctx).reset();
            return Empty{};
        };
        registry.add(std::move(c));
    }
}

}  // namespace supple::sandbox
