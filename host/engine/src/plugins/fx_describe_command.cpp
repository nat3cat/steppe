// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// fx.describe: what an effect is, how the instance playing now is doing and, in full, its
// controls.
#include <iterator>
#include <utility>

#include "commands/command_helpers.h"
#include "plugins/plugin_inspect.h"
#include "supple/engine/plugin_layout.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
constexpr std::ptrdiff_t kDescribedLogLines = 20;

struct FxDescribeArgs {
    std::string fx;
    bool full = false;
    std::optional<std::string> filter;
};

struct FxDescription {
    std::string plugin, name, description;
    std::optional<json::Value> params, patch;
    bool statusAvailable = false;
    std::optional<json::Value> problems;
    std::optional<std::vector<std::string>> log;  // the live instance's newest messages
    std::optional<std::int64_t> paramsTotal;
    std::optional<std::int64_t> inputChannels, outputChannels;  // of the main ports, past a pair
    std::optional<std::int64_t> sidechainChannels;              // a key input (ADR-0020)
    std::optional<std::int64_t> latencySamples;                 // the instance's reported latency
    std::optional<bool> outputsNotes;                           // note output ports (ADR-0068)
    std::optional<json::Value> noteNames;           // CLAP_EXT_NOTE_NAME (live MIDI note map)
    std::optional<std::string> isolationEffective;  // where it runs (ADR-0081)
    std::optional<std::string> loadOverride;        // this run's override: bridge or disable
};

// The notes a plug-in names itself (a drum map), by key and as midi.write takes them.
json::Value noteNameList(const std::vector<host::NoteNameInfo>& names) {
    static constexpr const char* kPitch[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                             "F#", "G",  "G#", "A",  "A#", "B"};
    json::Value list = json::Value::array();
    for (const auto& n : names) {
        auto e = json::Value::object({{"key", static_cast<std::int64_t>(n.key)}});
        if (n.key >= 0 && n.key <= 127)
            e["note"] = std::string(kPitch[n.key % 12]) + std::to_string(n.key / 12 - 1);
        e["name"] = n.name;
        if (n.channel >= 0) e["channel"] = static_cast<std::int64_t>(n.channel);
        if (n.port >= 0) e["port"] = static_cast<std::int64_t>(n.port);
        list.push_back(std::move(e));
    }
    return list;
}

class Describer {
  public:
    Describer(EngineApp& app, const model::Session& s, Id id, const FxDescribeArgs& args)
        : app_(app), s_(s), id_(id), fx_(*s.fx.find(id)), args_(args) {
        out_.plugin = fx_.plugin.id;
        out_.name = fx_.plugin.name;
    }

    Result<FxDescription> run() {
        if (frozen() || disabled()) return std::move(out_);
        live_ = app_.instanceOf(id_);
        if (live_) {
            problems();
            log();
        }
        SUPPLE_TRY(description());
        ports();
        if (args_.full) controls();
        return std::move(out_);
    }

  private:
    bool frozen() {
        const auto owner = model::frozenOwner(s_, id_);
        if (!owner) return false;
        out_.description =
            "Frozen on " + owner->str() + "; stored state retained. Use track.unfreeze to edit.";
        out_.patch = fx_.patch;
        out_.params = model::toJson(fx_);
        return true;
    }
    // A disabled plug-in is not loaded to be described: the session and the override are all
    // there is.
    bool disabled() {
        const LoadMode mode = app_.plugins().modeOf(fx_.plugin);
        if (mode != LoadMode::Normal) out_.loadOverride = std::string(loadModeName(mode));
        if (mode != LoadMode::Disable) return false;
        out_.description =
            "Disabled for this run (plugin.override): the plug-in is not loaded, this strip passes "
            "audio through and a rack module of it is silent; the project file keeps it as it is. "
            "plugin.override {mode: normal} loads it again.";
        out_.patch = fx_.patch;
        return true;
    }
    // A failed query (a crashed bridge) is reported, not fatal: the description is what an agent
    // needs to decide what to do next.
    void problems() {
        const auto status = live_->pluginStatus();
        if (!status) {
            out_.problems = host::statusFailure(status.error());
        } else if (!status->isNull()) {
            out_.statusAvailable = true;
            out_.problems = *status->find("problems");
        }
    }
    void log() {
        auto lines = live_->log();
        if (lines.empty()) return;
        if (std::ssize(lines) > kDescribedLogLines)
            lines.erase(lines.begin(), lines.end() - kDescribedLogLines);
        out_.log = std::move(lines);
    }
    // From a scratch instance; a bad saved revision may prevent making one, and then the older
    // version that is loaded describes itself.
    Status description() {
        auto text = app_.fx().describe(fx_, !args_.full);
        if (!text && live_)
            text = live_->info().semantic ? live_->describe(!args_.full)
                                          : Result<std::string>(live_->info().name);
        if (!text) return text.error();
        out_.description = std::move(*text);
        return {};
    }
    void ports() {
        if (const auto ports = app_.fx().ports(id_, fx_)) {
            const auto main = mainChannels(*ports, 0, 0);
            if (main.in > 2) out_.inputChannels = static_cast<std::int64_t>(main.in);
            if (main.out > 2) out_.outputChannels = static_cast<std::int64_t>(main.out);
            if (ports->key > 0) out_.sidechainChannels = ports->key;
        }
        if (const auto latency = app_.fx().latencySamples(id_, fx_)) out_.latencySamples = *latency;
        if (const auto notes = app_.fx().outputsNotes(id_, fx_); notes && *notes)
            out_.outputsNotes = true;
        if (const auto names = app_.fx().noteNames(id_, fx_); names && !names->empty())
            out_.noteNames = noteNameList(*names);
        auto isolation = app_.effectiveIsolation(id_);
        if (isolation == model::Isolation::Inherit) isolation = model::Isolation::InProcess;
        out_.isolationEffective = model::schemaOf<model::Isolation>().encode(isolation).asString();
    }
    void controls() {
        auto schema = app_.fx().schema(fx_);
        if (!schema && live_) schema = live_->semanticSchema();
        if (const auto* params = schema ? schema->find("params") : nullptr) {
            out_.params =
                semanticParams(*params, fx_.plugin.format == "vst3", {}, params->size()).params;
        } else if (const auto list = app_.fx().params(fx_)) {
            auto listing = plainParams(fx_, *list, args_.filter.value_or(""));
            out_.params = std::move(listing.params);
            out_.paramsTotal = listing.total;
        }
        out_.patch = fx_.patch;
    }

    EngineApp& app_;
    const model::Session& s_;
    const Id id_;
    const model::FxInstance& fx_;
    const FxDescribeArgs& args_;
    host::Instance* live_ = nullptr;  // the one playing; a scratch one cannot know its problems
    FxDescription out_;
};

Result<FxDescription> fxDescribe(const FxDescribeArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    const auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    return Describer(app(ctx), s, *id, a).run();
}
}  // namespace

void registerFxDescribeCommand(cmd::Registry& registry) {
    Command<FxDescribeArgs, FxDescription> c("fx.describe", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Describe an FX and its live status. Set full:true for controls and patch.";
    c.tags = {"fx"};
    c.args = schema::object<FxDescribeArgs>("fx_describe_args")
                 .elsewhere("detail", "use full:true for controls and patch")
                 .field("fx", &FxDescribeArgs::fx, idArg("fx", "Plugin instance"))
                 .field("full", &FxDescribeArgs::full)
                 .defaultValue(false)
                 .field("filter", &FxDescribeArgs::filter,
                        schema::string().doc(
                            "Plain parameters only: list those whose name contains this "
                            "text (case-insensitive)."))
                 .build();
    c.result =
        schema::object<FxDescription>("fx_description")
            .field("plugin", &FxDescription::plugin)
            .field("name", &FxDescription::name)
            .field("description", &FxDescription::description)
            .field("params", &FxDescription::params,
                   schema::any().doc("With full: each parameter; modulatable_by_envelope: "
                                     "true when a route reaches it through its envelope; "
                                     "modulatable: true when a "
                                     "modulation route can take it (modulation.add)"))
            .field("patch", &FxDescription::patch)
            .field("status_available", &FxDescription::statusAvailable,
                   schema::boolean().doc("A live instance supplied its current problems"))
            .field("problems", &FxDescription::problems,
                   schema::any().doc("Current plugin problems: code, message, scope, line when "
                                     "known, hint, silent; scope host when unreadable"))
            .field("log", &FxDescription::log,
                   schema::arrayOf(schema::string())
                       .doc("The newest " + std::to_string(kDescribedLogLines) +
                            " messages the live instance logged, oldest first"))
            .field("input_channels", &FxDescription::inputChannels,
                   schema::integer().doc("The width of a main input wider than a pair (surround): "
                                         "fx.set pins.in names a track channel for each"))
            .field("output_channels", &FxDescription::outputChannels,
                   schema::integer().doc("The same of its main output and pins.out"))
            .field("sidechain_channels", &FxDescription::sidechainChannels,
                   schema::integer().doc("The plug-in's key input: route.add {fx} feeds it"))
            .field("latency_samples", &FxDescription::latencySamples,
                   schema::integer().doc("The instance's reported latency, in samples"))
            .field("isolation_effective", &FxDescription::isolationEffective,
                   schema::string().doc(
                       "Where the instance runs: in_process, shared_bridge or dedicated; "
                       "inherit resolves to the plug-in isolation preference (stock plug-ins "
                       "in process), as the instance is made"))
            .field("override", &FxDescription::loadOverride,
                   schema::string().doc(
                       "This run's plugin.override for the plug-in, when it is not normal: "
                       "bridge (it runs on a dedicated bridge) or disable (it is not loaded: "
                       "the strip passes audio through, a rack module is silent, and there is "
                       "no isolation_effective or parameter section)"))
            .field("outputs_notes", &FxDescription::outputsNotes,
                   schema::boolean().doc("The loaded plug-in sends notes or MIDI: fx.set "
                                         "midi_output chooses replace or merge"))
            .field("note_names", &FxDescription::noteNames,
                   schema::any().doc(
                       "Active MIDI note map (CLAP note-name), when the plugin declares one: "
                       "array of {key (0-127), note (C4=60, usable in midi.write as n<key> "
                       "or <note>), name, and optional channel/port}."))
            .field("params_total", &FxDescription::paramsTotal,
                   schema::integer().doc("Plain parameters matching; at most " +
                                         std::to_string(kMaxListedParams) + " are listed."))
            .build();
    c.examples = {
        {"Describe", j(R"({"fx": "fx_2"})"),
         j(R"({"plugin": "com.suppleaudio.test.gain", "name": "<any>", "description": "<any>", "latency_samples": "<any>", "isolation_effective": "in_process", "status_available": false})"),
         "song_with_fx"}};
    c.run = fxDescribe;
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
