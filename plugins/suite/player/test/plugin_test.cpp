// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The player as a host sees it, in process: scripts listed as plugins, the
// semantic-params extension, the patch in the state, and scripts reloaded
// while they play.
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <clap/clap.h>

#include <supple/json/json.h>
#include "Check.h"
#include "plugin/Entry.h"
#include "supple/clap/editor_picture.h"
#include "supple/clap/plugin_status.h"
#include "supple/clap/semantic_params.h"
#include "supple/clap/trace.h"

namespace json = supple::json;

namespace {
void setLibraryEnvironment(const std::string& value) {
#if defined(_WIN32)
    _putenv_s("SUPPLE_SCRIPT_LIBRARY", value.c_str());
#else
    setenv("SUPPLE_SCRIPT_LIBRARY", value.c_str(), 1);
#endif
}
#if defined(_WIN32)
constexpr char kLibrarySeparator = ';';
#else
constexpr char kLibrarySeparator = ':';
#endif

struct Host {
    clap_host_t clap{};
    int restarts = 0, rescanAll = 0, semanticChanges = 0, noteNameChanges = 0;
    bool callback = false;
    std::vector<clap_id> timers;
    std::vector<std::string> logged;

    Host() {
        clap.clap_version = CLAP_VERSION;
        clap.host_data = this;
        clap.name = "player-tests";
        clap.vendor = clap.url = clap.version = "";
        clap.get_extension = extension;
        clap.request_restart = [](const clap_host_t* h) { self(h).restarts++; };
        clap.request_process = [](const clap_host_t*) {};
        clap.request_callback = [](const clap_host_t* h) { self(h).callback = true; };
    }
    static Host& self(const clap_host_t* h) { return *static_cast<Host*>(h->host_data); }
    static const void* CLAP_ABI extension(const clap_host_t*, const char* id) {
        static const clap_host_params_t params{
            [](const clap_host_t* h, clap_param_rescan_flags flags) {
                if (flags & CLAP_PARAM_RESCAN_ALL) self(h).rescanAll++;
            },
            [](const clap_host_t*, clap_id, clap_param_clear_flags) {}, [](const clap_host_t*) {}};
        static const clap_host_timer_support_t timer{
            [](const clap_host_t* h, uint32_t, clap_id* id) {
                *id = static_cast<clap_id>(self(h).timers.size() + 1);
                self(h).timers.push_back(*id);
                return true;
            },
            [](const clap_host_t*, clap_id) { return true; }};
        static const clap_host_log_t log{
            [](const clap_host_t* h, clap_log_severity, const char* text) {
                self(h).logged.push_back(text ? text : "");
            }};
        static const clap_host_supple_semantic_params_t semantic{
            sizeof(clap_host_supple_semantic_params_t),
            [](const clap_host_t* h, uint32_t) { self(h).semanticChanges++; }};
        static const clap_host_note_name_t names{
            [](const clap_host_t* h) { self(h).noteNameChanges++; }};
        if (!std::strcmp(id, CLAP_EXT_NOTE_NAME)) return &names;
        if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &params;
        if (!std::strcmp(id, CLAP_EXT_TIMER_SUPPORT)) return &timer;
        if (!std::strcmp(id, CLAP_EXT_LOG)) return &log;
        if (!std::strcmp(id, CLAP_EXT_SUPPLE_SEMANTIC_PARAMS)) return &semantic;
        return nullptr;
    }
    bool loggedContaining(const char* text) const {
        for (const std::string& line : logged)
            if (line.find(text) != std::string::npos) return true;
        return false;
    }
};

const clap_plugin_factory_t* factory() {
    return static_cast<const clap_plugin_factory_t*>(
        supple_entry_get_factory(CLAP_PLUGIN_FACTORY_ID));
}

struct Text {
    std::string text;
    clap_ostream_t out{this, [](const clap_ostream_t* s, const void* data, uint64_t n) -> int64_t {
                           static_cast<Text*>(s->ctx)->text.append(static_cast<const char*>(data),
                                                                   n);
                           return static_cast<int64_t>(n);
                       }};
    size_t read = 0;
    clap_istream_t in{this, [](const clap_istream_t* s, void* data, uint64_t n) -> int64_t {
                          auto* t = static_cast<Text*>(s->ctx);
                          const size_t take =
                              std::min<size_t>(static_cast<size_t>(n), t->text.size() - t->read);
                          std::memcpy(data, t->text.data() + t->read, take);
                          t->read += take;
                          return static_cast<int64_t>(take);
                      }};
};

struct Instance {
    Host host;
    const clap_plugin_t* plugin = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const clap_plugin_supple_semantic_params_t* semantic = nullptr;
    bool active = false;

    explicit Instance(const char* id) {
        plugin = factory()->create_plugin(factory(), &host.clap, id);
        if (!plugin) return;
        plugin->init(plugin);
        params = static_cast<const clap_plugin_params_t*>(
            plugin->get_extension(plugin, CLAP_EXT_PARAMS));
        state =
            static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin, CLAP_EXT_STATE));
        semantic = static_cast<const clap_plugin_supple_semantic_params_t*>(
            plugin->get_extension(plugin, CLAP_EXT_SUPPLE_SEMANTIC_PARAMS));
    }
    ~Instance() {
        if (!plugin) return;
        if (active) plugin->deactivate(plugin);
        plugin->destroy(plugin);
    }
    void activate() { active = plugin->activate(plugin, 48000.0, 1, 256); }
    void deactivate() {
        plugin->deactivate(plugin);
        active = false;
    }
    void tick(int n) {
        const auto* timer = static_cast<const clap_plugin_timer_support_t*>(
            plugin->get_extension(plugin, CLAP_EXT_TIMER_SUPPORT));
        for (int i = 0; i < n && timer && !host.timers.empty(); ++i)
            timer->on_timer(plugin, host.timers.back());
    }
    std::string schema() const {
        Text t;
        semantic->get_schema(plugin, &t.out);
        return t.text;
    }
    std::string patch(bool changed = false) const {
        Text t;
        semantic->get_patch(
            plugin, changed ? CLAP_SUPPLE_PATCH_DETAIL_CHANGED : CLAP_SUPPLE_PATCH_DETAIL_FULL,
            &t.out);
        return t.text;
    }
    bool setPatch(uint32_t mode, const std::string& doc, std::string* errors = nullptr) {
        Text e;
        const bool ok = semantic->set_patch(plugin, mode, doc.data(),
                                            static_cast<uint32_t>(doc.size()), &e.out);
        if (errors) *errors = e.text;
        return ok;
    }
    std::string describe() const {
        Text t;
        semantic->describe(plugin, CLAP_SUPPLE_PATCH_DETAIL_CHANGED, &t.out);
        return t.text;
    }
    std::string status() const {
        const auto* ext = static_cast<const clap_plugin_supple_plugin_status_t*>(
            plugin->get_extension(plugin, CLAP_EXT_SUPPLE_PLUGIN_STATUS));
        CHECK(ext != nullptr);
        Text t;
        if (ext) CHECK(ext->get_status(plugin, &t.out));
        return t.text;
    }
    double clapValue(const char* name) const {
        for (uint32_t i = 0; i < params->count(plugin); ++i) {
            clap_param_info_t info{};
            params->get_info(plugin, i, &info);
            if (std::strcmp(info.name, name) != 0) continue;
            double v = 0.0;
            params->get_value(plugin, info.id, &v);
            return v;
        }
        return std::nan("");
    }
    // One stereo block of a constant through process(); the left output's last sample.
    float play(float in = 0.5f) {
        float left[64], right[64];
        std::fill(left, left + 64, in);
        std::fill(right, right + 64, in);
        float* channels[] = {left, right};
        clap_audio_buffer_t buffer{channels, nullptr, 2, 0, 0};
        const clap_input_events_t events{
            nullptr, [](const clap_input_events_t*) -> uint32_t { return 0; },
            [](const clap_input_events_t*, uint32_t) -> const clap_event_header_t* {
                return nullptr;
            }};
        const clap_output_events_t out{
            nullptr, [](const clap_output_events_t*, const clap_event_header_t*) { return true; }};
        clap_process_t p{};
        p.frames_count = 64;
        p.audio_inputs = &buffer;
        p.audio_outputs = &buffer;
        p.audio_inputs_count = p.audio_outputs_count = 1;
        p.in_events = &events;
        p.out_events = &out;
        p.steady_time = -1;
        plugin->process(plugin, &p);
        return left[63];
    }
};

json::Value parsed(const std::string& text) {
    auto value = json::parse(text);
    CHECK_MSG(value, "%s", value.error().message.c_str());
    return std::move(*value);
}

// A copy of a library script in a folder of its own, set as the library
// while it lives.
struct Library {
    std::filesystem::path root;
    std::string previous;
    explicit Library(const char* script) {
        const char* given = std::getenv("SUPPLE_SCRIPT_LIBRARY");
        previous = given ? given : "";
        root = std::filesystem::temp_directory_path() /
               ("player-library-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root / script);
        // The script from whichever folder of the library has it.
        std::string_view rest = previous;
        while (!rest.empty()) {
            const size_t end = std::min(rest.find(kLibrarySeparator), rest.size());
            const auto file = std::filesystem::path(rest.substr(0, end)) / script /
                              (std::string(script) + ".cpp");
            if (std::filesystem::exists(file)) {
                std::filesystem::copy_file(file, root / script / (std::string(script) + ".cpp"));
                break;
            }
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
        setLibraryEnvironment(root.string());
    }
    ~Library() {
        setLibraryEnvironment(previous);
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    // Rewrites the script with `from` replaced by `to`, stamped `later` seconds on.
    void edit(const char* script, const std::string& from, const std::string& to, int later) const {
        const auto file = root / script / (std::string(script) + ".cpp");
        std::ifstream in(file);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        const size_t at = text.find(from);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) text.replace(at, from.size(), to);
        std::ofstream(file) << text;
        std::filesystem::last_write_time(
            file, std::filesystem::last_write_time(file) + std::chrono::seconds(later));
    }
};

}  // namespace

TEST(each_script_in_the_library_is_a_plugin) {
    CHECK(factory()->get_plugin_count(factory()) == 3);
    Instance tilt("com.example.tilt");
    CHECK(tilt.plugin != nullptr && tilt.semantic != nullptr);
    CHECK(tilt.params->count(tilt.plugin) == 3);
    CHECK(std::string(tilt.plugin->desc->name) == "Tilt");
    // The main category, then the script's own features.
    CHECK(std::string(tilt.plugin->desc->features[0]) == "audio-effect");
    CHECK(std::string(tilt.plugin->desc->features[1]) == "equalizer");
    CHECK(tilt.plugin->desc->features[2] == nullptr);
    Instance pluck("com.example.pluck");
    CHECK(pluck.plugin != nullptr && std::string(pluck.plugin->desc->features[0]) == "instrument");
}

TEST(the_schema_names_every_clap_parameter_by_key) {
    Instance tilt("com.example.tilt");
    const json::Value schema = parsed(tilt.schema());
    CHECK(schema.find("patch_type")->asString() == "supple.tilt-patch/1.0");
    const json::Value& params = *schema.find("params");
    CHECK(params.size() == 3);
    for (uint32_t i = 0; i < tilt.params->count(tilt.plugin); ++i) {
        clap_param_info_t info{};
        tilt.params->get_info(tilt.plugin, i, &info);
        bool found = false;
        for (const json::Member& m : params.asObject())
            found = found || m.value.find("id")->asInt() == static_cast<long long>(info.id);
        CHECK(found);
        // ADR-0010: a float's CLAP value is its 0..1 position.
        CHECK(info.min_value == 0.0 && info.max_value == 1.0);
    }
    CHECK(params.find("pivot")->find("curve")->asString() == "log");
}

TEST(patches_set_merge_validate_and_describe_through_the_extension) {
    Instance tilt("com.example.tilt");
    std::string errors;
    CHECK(tilt.setPatch(CLAP_SUPPLE_SET_MERGE, R"({"params": {"tilt": 3, "pivot": "2 kHz"}})",
                        &errors));
    CHECK(std::fabs(tilt.clapValue("Tilt") - 0.75) < 1e-12);
    const json::Value patch = parsed(tilt.patch(true));
    CHECK(patch.find("params")->find("tilt")->asDouble() == 3.0);
    CHECK(std::fabs(patch.find("params")->find("pivot")->asDouble() - 2000.0) < 1e-6);
    CHECK(patch.find("params")->find("output") == nullptr);  // unchanged
    CHECK(tilt.describe().find("Tilt +3.0 dB") != std::string::npos);
    CHECK(tilt.host.semanticChanges >= 1);
    // A bad value changes nothing, and says where and how.
    const std::string before = tilt.patch();
    CHECK(!tilt.setPatch(CLAP_SUPPLE_SET_MERGE, R"({"params": {"tilt": 30}})", &errors));
    CHECK(tilt.patch() == before);
    const json::Value list = parsed(errors);
    CHECK(list.asArray().at(0).find("path")->asString() == "/params/tilt");
    CHECK(!list.asArray().at(0).find("hint")->asString().empty());
    CHECK(tilt.setPatch(CLAP_SUPPLE_SET_VALIDATE_ONLY, R"({"params": {"tilt": -6}})"));
    CHECK(tilt.patch() == before);
    // A replacing patch defaults what it leaves out.
    CHECK(tilt.setPatch(CLAP_SUPPLE_SET_REPLACE,
                        R"({"schema": "supple.tilt-patch/1.0", "name": "Flat"})"));
    CHECK(parsed(tilt.patch()).find("name")->asString() == "Flat");
    CHECK(std::fabs(tilt.clapValue("Tilt") - 0.5) < 1e-12);
}

TEST(the_state_carries_the_patch_and_restores_it) {
    Text saved;
    {
        Instance a("com.example.tilt");
        CHECK(a.setPatch(CLAP_SUPPLE_SET_MERGE,
                         R"({"name": "Warm", "params": {"tilt": -2.5, "output": -1}})"));
        CHECK(a.state->save(a.plugin, &saved.out));
    }
    Instance b("com.example.tilt");
    CHECK(b.state->load(b.plugin, &saved.in));
    const json::Value patch = parsed(b.patch(true));
    CHECK(patch.find("name")->asString() == "Warm");
    CHECK(patch.find("params")->find("tilt")->asDouble() == -2.5);
    CHECK(patch.find("params")->find("output")->asDouble() == -1.0);
}

TEST(factory_patches_populate_framework_presets_and_the_semantic_list) {
    Instance tilt("com.example.tilt");
    CHECK(tilt.semantic->get_factory_patches != nullptr);
    Text text;
    CHECK(tilt.semantic->get_factory_patches(tilt.plugin, &text.out));
    const auto doc = parsed(text.text);
    CHECK(doc.find("schema")->asString() == "supple.factory-patches/1.0");
    CHECK(doc.find("patches")->size() == 3);
    CHECK(doc.find("patches")->asArray()[1].find("name")->asString() == "Warm");
    const auto* presets = static_cast<const clap_plugin_preset_load_t*>(
        tilt.plugin->get_extension(tilt.plugin, CLAP_EXT_PRESET_LOAD));
    CHECK(presets != nullptr);
    if (presets)
        CHECK(presets->from_location(tilt.plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr,
                                     "Warm"));
    CHECK(parsed(tilt.patch()).find("params")->find("tilt")->asDouble() == -3.0);
    CHECK(std::fabs(parsed(tilt.patch()).find("params")->find("pivot")->asDouble() - 800.0) < 1e-8);
}

TEST(a_changed_script_replaces_the_playing_one_in_place) {
    Library library("smoke");
    Instance a("com.suppleaudio.script-player");
    a.activate();
    for (int i = 0; i < 4; ++i) a.play();
    CHECK(std::fabs(a.play() - 0.5f) < 1e-6f);
    library.edit("smoke", "io[c][i] *= dbToGain(gain.at(i));",
                 "io[c][i] *= 0.5 * dbToGain(gain.at(i));", 2);
    a.tick(15);
    CHECK(a.host.restarts == 0);
    for (int i = 0; i < 20; ++i) a.play();  // past the crossfade
    CHECK(std::fabs(a.play() - 0.25f) < 1e-6f);
    // One that does not compile leaves the new one playing, and says why.
    library.edit("smoke", "0.5 * dbToGain", "0.5 * undefinedThing", 4);
    a.tick(15);
    CHECK(a.host.loggedContaining("not reloaded"));
    CHECK(std::fabs(a.play() - 0.25f) < 1e-6f);
    const json::Value failed = parsed(a.status());
    CHECK(failed.find("problems")->size() == 1);
    const auto& problem = failed.find("problems")->asArray().at(0);
    CHECK(problem.find("code")->asString() == "script.reload.failed");
    CHECK(problem.find("scope")->asString() == "reload");
    CHECK(problem.find("line")->asInt() == 16);
    CHECK(!problem.find("silent")->asBool());
    CHECK(!problem.find("hint")->asString().empty());
    library.edit("smoke", "0.5 * undefinedThing", "0.75 * dbToGain", 6);
    a.tick(15);
    for (int i = 0; i < 20; ++i) a.play();
    CHECK(std::fabs(a.play() - 0.375f) < 1e-6f);
    CHECK(parsed(a.status()).find("problems")->size() == 0);
}

TEST(runtime_problems_have_lines_and_reload_clears_them) {
    for (const bool budget : {true, false}) {
        Library library("smoke");
        const std::string good = "io[c][i] *= dbToGain(gain.at(i));";
        const std::string bad = budget ? "while (true) {}" : "io[c][io.frames] = 1.0;";
        library.edit("smoke", good, bad, 2);
        Instance a("com.suppleaudio.script-player");
        CHECK(a.plugin != nullptr);
        a.activate();
        const float output = a.play();
        if (budget) CHECK(output == 0.0f);
        const json::Value status = parsed(a.status());
        CHECK(status.find("problems")->size() == 1);
        const auto& p = status.find("problems")->asArray().at(0);
        CHECK(p.find("code")->asString() ==
              (budget ? "script.runtime.budget" : "script.runtime.index"));
        CHECK(p.find("scope")->asString() == "audio");
        CHECK(p.find("line")->asInt() == 16);
        CHECK(p.find("silent")->asBool() == budget);
        CHECK(!p.find("hint")->asString().empty());
        CHECK(a.status() == a.status());  // reading does not consume problems
        library.edit("smoke", bad, good, 4);
        a.tick(15);
        for (int i = 0; i < 20; ++i) a.play();
        CHECK(std::fabs(a.play() - 0.5f) < 1e-6f);
        CHECK(parsed(a.status()).find("problems")->size() == 0);
    }
}

TEST(a_script_refused_memory_says_so_and_a_reload_refused_it_keeps_the_last) {
    const std::string process = "    void process(Block& io) {";
    const std::string huge =
        "    DelayLine line;\n    void prepare() { line.prepare(2147483647); }\n" + process;
    {
        Library library("smoke");
        library.edit("smoke", process, huge, 2);
        Instance a("com.suppleaudio.script-player");
        CHECK(a.plugin != nullptr);
        a.activate();
        CHECK(a.play() == 0.0f);
        const json::Value status = parsed(a.status());
        CHECK(status.find("problems")->size() == 1);
        const auto& p = status.find("problems")->asArray().at(0);
        CHECK(p.find("code")->asString() == "script.runtime.memory");
        CHECK(p.find("scope")->asString() == "prepare");
        CHECK(p.find("silent")->asBool());
        CHECK(!p.find("hint")->asString().empty());
    }
    Library library("smoke");
    Instance a("com.suppleaudio.script-player");
    a.activate();
    for (int i = 0; i < 4; ++i) a.play();
    CHECK(std::fabs(a.play() - 0.5f) < 1e-6f);
    library.edit("smoke", process, huge, 2);
    a.tick(15);
    CHECK(a.host.restarts == 0);
    CHECK(a.host.loggedContaining("not reloaded"));
    CHECK(std::fabs(a.play() - 0.5f) < 1e-6f);
    const json::Value status = parsed(a.status());
    CHECK(status.find("problems")->size() == 1);
    const auto& p = status.find("problems")->asArray().at(0);
    CHECK(p.find("code")->asString() == "script.reload.failed");
    CHECK(p.find("message")->asString().find("GiB") != std::string::npos);
}

TEST(a_trace_starts_and_is_read_only_while_the_plugin_is_inactive) {
    Library library("smoke");
    const std::string good = "io[c][i] *= dbToGain(gain.at(i));";
    library.edit("smoke", good, good + " trace(\"out\", io[c][i], i);", 2);
    Instance a("com.suppleaudio.script-player");
    CHECK(a.plugin != nullptr);
    const auto* trace = static_cast<const clap_plugin_supple_trace_t*>(
        a.plugin->get_extension(a.plugin, CLAP_EXT_SUPPLE_TRACE));
    CHECK(trace != nullptr);
    if (!trace) return;
    Text none;
    CHECK(!trace->read(a.plugin, &none.out));  // nothing started
    CHECK(!trace->start(a.plugin, 0, 4));      // no interval
    CHECK(trace->start(a.plugin, 64, 4));
    a.activate();
    CHECK(!trace->start(a.plugin, 64, 4));
    CHECK(!trace->read(a.plugin, &none.out));
    for (int i = 0; i < 3; ++i) a.play();  // three blocks of 64
    a.deactivate();
    Text t;
    CHECK(trace->read(a.plugin, &t.out));
    const json::Value doc = parsed(t.text);
    CHECK(doc.find("schema")->asString() == "supple.trace/1.0");
    const auto& out = doc.find("traces")->asArray().at(0);
    CHECK(out.find("name")->asString() == "out");
    const auto& last = out.find("last")->asArray();
    CHECK(last.size() == 4);
    CHECK(std::fabs(last.at(0).asDouble() - 0.5) < 1e-6);
    CHECK(last.at(3).isNull());  // a fourth block never played
}

TEST(a_script_whose_parameters_change_redefines_the_plugin) {
    Library library("smoke");
    Instance a("com.suppleaudio.script-player");
    a.activate();
    CHECK(a.setPatch(CLAP_SUPPLE_SET_MERGE, R"({"params": {"gain": -6}})"));
    library.edit("smoke", "Param peak",
                 "Param trim = decibels(\"Trim\", -6, 6, 0);\n    Param peak", 2);
    a.tick(15);
    CHECK(a.host.restarts == 1);
    a.deactivate();
    CHECK(a.host.rescanAll == 1);
    CHECK(a.params->count(a.plugin) == 3);
    const json::Value patch = parsed(a.patch());
    CHECK(patch.find("params")->find("gain")->asDouble() == -6.0);  // by key
    CHECK(patch.find("params")->find("trim")->asDouble() == 0.0);
    CHECK(a.host.semanticChanges >= 2);
}

TEST(an_instruments_keys_have_the_names_its_script_gives_them) {
    {
        Instance effect("com.example.tilt");  // which has no keys
        CHECK(effect.plugin != nullptr);
        if (effect.plugin)
            CHECK(effect.plugin->get_extension(effect.plugin, CLAP_EXT_NOTE_NAME) == nullptr);
    }
    Library library("pluck");
    library.edit("pluck", "    void process(Block& io) {",
                 "    void noteNames(NoteNames& names) {\n"
                 "        names.add(62, format(\"%.0f ms\", decay.value()));\n"
                 "        names.add(60, \"Low\");\n"
                 "    }\n"
                 "    void process(Block& io) {",
                 0);
    Instance a("com.example.pluck");
    const auto* names = static_cast<const clap_plugin_note_name_t*>(
        a.plugin->get_extension(a.plugin, CLAP_EXT_NOTE_NAME));
    CHECK(names != nullptr);
    if (!names) return;
    const auto read = [&] {
        std::string all;
        const uint32_t count = names->count(a.plugin);
        for (uint32_t i = 0; i < count; ++i) {
            clap_note_name_t n{};
            CHECK(names->get(a.plugin, i, &n));
            CHECK(n.port == -1 && n.channel == -1);
            all += std::to_string(n.key) + " " + n.name + "; ";
        }
        clap_note_name_t none{};
        CHECK(!names->get(a.plugin, count, &none));
        return all;
    };
    CHECK(read() == "60 Low; 62 200 ms; ");
    a.tick(1);
    CHECK(a.host.noteNameChanges == 0);
    // They follow a parameter, and the host hears of each change once.
    CHECK(a.setPatch(CLAP_SUPPLE_SET_MERGE, R"({"params": {"level": -12}})"));
    a.tick(1);
    CHECK(a.host.noteNameChanges == 0);
    CHECK(a.setPatch(CLAP_SUPPLE_SET_MERGE, R"({"params": {"decay": 500}})"));
    a.tick(2);
    CHECK(a.host.noteNameChanges == 1);
    CHECK(read() == "60 Low; 62 500 ms; ");
    // And the script, saved again while it plays.
    a.activate();
    library.edit("pluck", "\"Low\"", "\"Middle\"", 2);
    a.tick(16);
    CHECK(a.host.restarts == 0);
    CHECK(a.host.noteNameChanges == 2);
    CHECK(read() == "60 Middle; 62 500 ms; ");
}

TEST(a_scripts_pointer_edits_its_parameters_in_a_picture) {
    Library library("smoke");
    library.edit("smoke", "    void process(Block& io) {",
                 "    void draw(Canvas& g) {}\n"
                 "    void pointer(const Pointer& p) {\n"
                 "        if (p.action() == PointerAction::Drag) gain.edit(gain - p.dy() / 4);\n"
                 "    }\n"
                 "    void process(Block& io) {",
                 0);
    Instance a("com.suppleaudio.script-player");
    const auto* picture = static_cast<const clap_plugin_supple_editor_picture_t*>(
        a.plugin->get_extension(a.plugin, CLAP_EXT_SUPPLE_EDITOR_PICTURE));
    CHECK(picture != nullptr);
    if (!picture) return;
    // Dragged up 40 units: two moves of +5 dB each.
    const clap_supple_pointer_input_t drag[] = {{CLAP_SUPPLE_POINTER_PRESS, 0, 200, 200, 0},
                                                {CLAP_SUPPLE_POINTER_MOVE, 0, 200, 180, 0},
                                                {CLAP_SUPPLE_POINTER_MOVE, 0, 200, 160, 0},
                                                {CLAP_SUPPLE_POINTER_RELEASE, 0, 200, 160, 0}};
    Text out, why;
    if (!picture->draw(a.plugin, 1.0, drag, 4, &out.out, &why.out)) {
        CHECK_MSG(!std::getenv("SUPPLE_REQUIRE_OFFSCREEN"), "%s", why.text.c_str());
        std::printf("    (%s: skipped)\n", why.text.c_str());
        return;
    }
    const json::Value patch = parsed(a.patch());
    CHECK_NEAR(patch.find("params")->find("gain")->asDouble(), 10.0, 1e-9);
}

TEST(reopening_an_editor_sees_the_same_last_frame_without_more_audio) {
    Library library("smoke");
    library.edit("smoke", "    void process(Block& io) {", R"(
    Shared<double> last;
    void draw(Canvas& g) {
        g.fillStyle(last.get() > 0.1 ? 0xff0000 : 0x000000);
        g.fillRect(0, 0, 480, 320);
    }
    void process(Block& io) {
        last.set(io[0][0]);)",
                 0);
    Instance a("com.suppleaudio.script-player");
    const auto* picture = static_cast<const clap_plugin_supple_editor_picture_t*>(
        a.plugin->get_extension(a.plugin, CLAP_EXT_SUPPLE_EDITOR_PICTURE));
    CHECK(picture != nullptr);
    if (!picture) return;
    a.activate();
    picture->watch(a.plugin, true);
    const auto play = [&](float level) {
        CHECK(a.plugin->start_processing(a.plugin));
        for (int i = 0; i < 16; ++i) a.play(level);
        a.plugin->stop_processing(a.plugin);
    };
    Text first, second, quiet, why;
    const auto draw = [&](Text& result) {
        return picture->draw(a.plugin, .5, nullptr, 0, &result.out, &why.out);
    };
    play(.5f);
    if (!draw(first)) {
        picture->watch(a.plugin, false);
        CHECK_MSG(!std::getenv("SUPPLE_REQUIRE_OFFSCREEN"), "%s", why.text.c_str());
        std::printf("    (%s: skipped)\n", why.text.c_str());
        return;
    }
    CHECK(draw(second));
    CHECK(first.text == second.text);
    play(0.f);
    CHECK(draw(quiet));
    CHECK(first.text != quiet.text);
    picture->watch(a.plugin, false);
}

TEST(an_instruments_pointer_plays_a_note_in_a_picture) {
    Library library("pluck");
    library.edit("pluck", "    void process(Block& io) {",
                 "    void draw(Canvas& g) {}\n"
                 "    void pointer(const Pointer& p) {\n"
                 "        if (p.action() == PointerAction::Press) playNote(69, 1.0, true);\n"
                 "    }\n"
                 "    void process(Block& io) {",
                 0);
    // It rings on past its key: the picture's editor ends the press's note
    // as it goes, before the block that plays it.
    library.edit("pluck", "void releaseVoice(int v) { voice[v].env.gate(false); }",
                 "void releaseVoice(int v) {}", 0);
    Instance a("com.example.pluck");
    a.activate();
    CHECK(a.active);
    CHECK(a.plugin->start_processing(a.plugin));
    CHECK(a.play(0.0f) == 0.0f);
    const auto* picture = static_cast<const clap_plugin_supple_editor_picture_t*>(
        a.plugin->get_extension(a.plugin, CLAP_EXT_SUPPLE_EDITOR_PICTURE));
    CHECK(picture != nullptr);
    if (!picture) return;
    // A press over no control plays the note.
    const clap_supple_pointer_input_t press[] = {{CLAP_SUPPLE_POINTER_PRESS, 0, 200, 200, 0}};
    Text out, why;
    if (!picture->draw(a.plugin, 1.0, press, 1, &out.out, &why.out)) {
        CHECK_MSG(!std::getenv("SUPPLE_REQUIRE_OFFSCREEN"), "%s", why.text.c_str());
        std::printf("    (%s: skipped)\n", why.text.c_str());
        return;
    }
    CHECK(std::abs(a.play(0.0f)) > 1e-4f);
    a.plugin->stop_processing(a.plugin);
}

SUPPLE_TEST_MAIN
