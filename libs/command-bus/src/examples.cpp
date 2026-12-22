// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/cmd/examples.h>

namespace supple::cmd {
namespace {
// "<any>" in the expected result stands for any value.
bool matches(const json::Value& expected, const json::Value& actual) {
    if (expected.isString() && expected.asString() == "<any>") return true;
    if (expected.isArray() && actual.isArray() && expected.size() == actual.size()) {
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (!matches(expected.at(i), actual.at(i))) return false;
        return true;
    }
    if (expected.isObject() && actual.isObject() && expected.size() == actual.size()) {
        for (const auto& member : expected.asObject()) {
            const auto* value = actual.find(member.key);
            if (!value || !matches(member.value, *value)) return false;
        }
        return true;
    }
    return expected == actual;
}
}  // namespace

Status runExamples(const Registry& registry, const FixtureFactory& factory,
                   const FixtureSetup& setup, const FixtureAvailable& available) {
    for (auto* info : registry.all()) {
        if (info->exposure == Exposure::Internal) continue;
        for (const auto& example : info->examples) {
            if (available && !available(example.fixture)) continue;
            auto host = factory(example.fixture);
            if (!host)
                return Error("command.example", "unknown example fixture", "",
                             "provide fixture \"" + example.fixture + "\"");
            Dispatcher dispatcher(registry, *host);
            if (example.fixture == "job_running")
                (void)dispatcher.jobs().create();
            else if (setup)
                setup(*host, dispatcher, example.fixture);
            auto output = dispatcher.execute({info->name + "@" + std::to_string(info->version),
                                              example.args,
                                              {Origin::Type::Test, "examples", {}}});
            if (!output)
                return Error("command.example",
                             "example failed: " + info->name + ": " + output.error().toString(), "",
                             "update the example or handler");
            if (!matches(example.result, *output))
                return Error("command.example",
                             "example result differs: " + info->name + ": expected " +
                                 json::writeCompact(example.result) + ", got " +
                                 json::writeCompact(*output),
                             "", "update the expected result or handler");
        }
    }
    return {};
}

}  // namespace supple::cmd
