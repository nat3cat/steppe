// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// dsp.preview, a plug-in's editor as a picture (ADR-0032): a fresh instance, set by a patch, plays
// a test signal while its editor is watched, so that meters and the script's own displays show
// what played. The editor then takes the pointer actions given and is drawn without a window, with
// what they edited as a merge patch.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "artifact_name.h"
#include "dsp_commands.h"
#include "fresh_instance.h"
#include "script_store.h"
#include "supple/base/files.h"
#include "supple/clap/editor_picture.h"
#include "supple/json/merge.h"
#include "supple/png/encode.h"
#include "supple/script_runtime.h"
#include "test_signals.h"

namespace supple::dsp_commands {
namespace {
using namespace test;
namespace fs = std::filesystem;

// What the pointer does before the picture, in the editor's design units.
enum class Action { Move, Press, Release, Click, DoubleClick, Drag, Wheel, Key };
struct PointerStep {
    Action action = Action::Click;
    std::optional<double> x, y;
    std::optional<std::string> key;
    std::optional<double> toX, toY;  // a drag's end
    double steps = 1.0;              // the wheel's notches, positive up
    bool shift = false, ctrl = false, alt = false;
};
inline constexpr std::size_t kMaxSteps = 64;

struct PreviewArgs {
    std::optional<std::string> plugin, script, audioFile, sidechainFile;
    std::optional<json::Value> patch;
    std::optional<test::Signal> signal;
    double levelDb = -12.0;
    double frequencyHz = 1000.0;
    double seconds = 1.0;
    double scale = 1.0;
    std::optional<std::vector<PointerStep>> pointer;
};
struct PreviewResult {
    std::string plugin;
    std::string path;
    std::int64_t width = 0, height = 0;
    json::Value edits = json::Value::object();
    std::vector<std::string> problems;
    std::vector<std::string> log;
};

// The steps as a mouse would make them: a click is a move there, a press
// and a release; a drag, a press, moves in eight steps, and a release.
std::vector<clap_supple_pointer_input_t> pointerInput(const std::vector<PointerStep>& steps) {
    std::vector<clap_supple_pointer_input_t> out;
    for (const PointerStep& s : steps) {
        const std::uint32_t keys = (s.shift ? std::uint32_t{CLAP_SUPPLE_POINTER_SHIFT} : 0u) |
                                   (s.ctrl ? std::uint32_t{CLAP_SUPPLE_POINTER_CTRL} : 0u) |
                                   (s.alt ? std::uint32_t{CLAP_SUPPLE_POINTER_ALT} : 0u);
        auto add = [&](std::uint32_t kind, double x, double y, std::uint32_t more = 0,
                       double wheel = 0.0) { out.push_back({kind, keys | more, x, y, wheel}); };
        if (s.action == Action::Key) {
            const auto key = static_cast<std::uint32_t>(script::detail::editorKey(*s.key));
            add(CLAP_SUPPLE_POINTER_KEY, 0.0, 0.0, key << CLAP_SUPPLE_POINTER_KEY_SHIFT);
            continue;
        }
        const double x = *s.x, y = *s.y;
        add(CLAP_SUPPLE_POINTER_MOVE, x, y);
        switch (s.action) {
            case Action::Key:
            case Action::Move:
                break;
            case Action::Press:
                add(CLAP_SUPPLE_POINTER_PRESS, x, y);
                break;
            case Action::Release:
                add(CLAP_SUPPLE_POINTER_RELEASE, x, y);
                break;
            case Action::Click:
            case Action::DoubleClick:
                add(CLAP_SUPPLE_POINTER_PRESS, x, y);
                add(CLAP_SUPPLE_POINTER_RELEASE, x, y);
                if (s.action == Action::DoubleClick) {
                    add(CLAP_SUPPLE_POINTER_PRESS, x, y, CLAP_SUPPLE_POINTER_DOUBLE_CLICK);
                    add(CLAP_SUPPLE_POINTER_RELEASE, x, y);
                }
                break;
            case Action::Drag: {
                const double toX = s.toX.value_or(x), toY = s.toY.value_or(y);
                add(CLAP_SUPPLE_POINTER_PRESS, x, y);
                for (int k = 1; k <= 8; ++k)
                    add(CLAP_SUPPLE_POINTER_MOVE, x + (toX - x) * k / 8.0, y + (toY - y) * k / 8.0);
                add(CLAP_SUPPLE_POINTER_RELEASE, toX, toY);
                break;
            }
            case Action::Wheel:
                add(CLAP_SUPPLE_POINTER_WHEEL, x, y, 0, s.steps);
                break;
        }
    }
    return out;
}

Status checkSteps(const std::vector<PointerStep>& steps) {
    if (steps.size() > kMaxSteps)
        return Error(
            "dsp.pointer",
            std::to_string(steps.size()) + " pointer steps; at most " + std::to_string(kMaxSteps),
            "/pointer", "split the actions over more than one call");
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto path = "/pointer/" + std::to_string(i);
        if (steps[i].action == Action::Key) {
            if (!steps[i].key || !script::detail::editorKey(*steps[i].key))
                return Error("dsp.pointer", "a key needs a recognized name", path + "/key",
                             "use a printable character or a name such as Enter, Tab or Left");
        } else if (!steps[i].x || !steps[i].y) {
            return Error("dsp.pointer", "a mouse action needs a position", path,
                         "give x and y in the editor's design units");
        }
        if (steps[i].action == Action::Drag && !(steps[i].toX && steps[i].toY))
            return Error("dsp.pointer", "a drag needs where it ends", path,
                         "give to_x and to_y: the drag goes from (x, y) to there");
    }
    return {};
}

Status playThrough(host::Instance& instance, Signal signal, const PreviewArgs& a,
                   sandbox::RenderSettings settings, std::vector<std::string>& log) {
    if (a.sidechainFile && !instance.sidechainChannels())
        return Error("dsp.sidechain", "the plugin has no sidechain input", "/sidechain_file",
                     "choose a plugin with a key input or omit sidechain_file");
    if (a.seconds <= 0.0 && signal != Signal::File) {
        if (a.sidechainFile)
            return Error("dsp.sidechain", "the preview has no duration for the key input",
                         "/seconds",
                         "choose a positive duration or supply a file for the main signal");
        // A stopped picture still needs the session rate and the
        // requested file contents. Activation prepares both without
        // advancing an envelope or publishing a block of silence.
        if (!instance.active())
            SUPPLE_TRY(instance.activate(settings.sampleRate, 1, settings.blockSize));
        return {};
    }
    const double rate = settings.sampleRate;
    sandbox::RenderRequest request;
    audio::AudioData input;
    if (instance.audioInputChannels() == 0) {
        request.events = noteEvents(signal, rate, a.seconds);
        request.lengthSamples = static_cast<std::int64_t>(std::llround(a.seconds * rate));
    } else {
        if (signal == Signal::File) {
            auto loaded = fileSignal(*a.audioFile, rate, log);
            if (!loaded) return std::move(loaded).error();
            input = std::move(*loaded);
        } else {
            input = stimulus(signal, rate, a.seconds, a.levelDb, a.frequencyHz);
        }
        request.input = &input;
    }
    audio::AudioData key;
    if (a.sidechainFile) {
        auto loaded = fileSignal(*a.sidechainFile, rate, log, "sidechain_file");
        if (!loaded) return std::move(loaded).error();
        key = std::move(*loaded);
        request.sidechain = &key;
    }
    host::Instance* chain[] = {&instance};
    // Shared drawings follow every audio block. Advancing through the
    // release would leave them showing the end of the silence instead.
    settings.tailLimitSeconds = 0.0;
    auto r = sandbox::render(chain, settings, request);
    if (!r) return std::move(r).error();
    log.insert(log.end(), r->log.begin(), r->log.end());
    return {};
}

// An empty document when the plug-in has none.
json::Value patchOf(host::Instance& instance) {
    auto none = json::Value::object();
    if (!instance.info().semantic) return none;
    auto text = instance.getPatch(false);
    if (!text) return none;
    auto parsed = json::parse(*text);
    return parsed ? std::move(*parsed) : none;
}

Status savePicture(const fs::path& file, const host::Instance::Picture& picture) {
    if (picture.width > 16384 || picture.height > 16384)
        return Error("io.png", "the picture exceeds the preview size limit", {},
                     "reduce the preview scale");
    const auto bytes = png::encode(picture.width, picture.height, picture.rgba);
    if (bytes.empty())
        return Error("io.png", "the picture could not be encoded", {},
                     "check the editor dimensions and pixels");
    if (auto written = writeFileAtomic(file, bytes); !written)
        return Error("io.write", written.error().message, {}, written.error().hint);
    return {};
}

// What drawing without a window needs here.
const char* rendererHint() {
#if defined(__APPLE__)
    return "drawing without a window needs an editor build and an available Metal device";
#elif defined(_WIN32)
    return "drawing without a window needs an editor build and an OpenGL driver with "
           "framebuffer objects; Windows' GDI Generic driver is insufficient";
#else
    return "drawing without a window needs an editor build and EGL (Mesa's libEGL), "
           "with or without a GPU";
#endif
}

Result<PreviewResult> draw(const Host& s, const PreviewArgs& a) {
    if (a.plugin.has_value() == a.script.has_value())
        return Error("dsp.args", "give exactly one of plugin and script", "",
                     "plugin is an id from plugin.list; script is a name from dsp.list");
    const char* const which = a.plugin ? "/plugin" : "/script";
    const auto steps = a.pointer.value_or(std::vector<PointerStep>{});
    SUPPLE_TRY(checkSteps(steps));
    auto info = detail::resolvePlugin(
        s, a.plugin, a.script, "the script player must be on the plugin path (--plugin-path)");
    if (!info) return std::move(info).error();
    auto made = freshInstance(s, *info, a.patch);
    if (!made) return std::move(made).error();
    host::Instance& instance = **made;
    if (!instance.drawsEditor())
        return Error("dsp.no_picture", info->name + " cannot draw its editor without a window",
                     which,
                     "scripts can, through the script player; other plugins need "
                     "com.suppleaudio.editor-picture/1");
    const bool instrument = instance.audioInputChannels() == 0;
    const Signal signal = a.signal.value_or(instrument    ? Signal::Notes
                                            : a.audioFile ? Signal::File
                                                          : Signal::Sine);
    SUPPLE_TRY(checkPlayable(signal, instrument, info->name, a.audioFile.has_value(), "/signal"));

    PreviewResult out;
    out.plugin = info->id;
    SUPPLE_TRY(instance.watchEditor(true));
    SUPPLE_TRY(playThrough(instance, signal, a, s.settings, out.log));
    const json::Value before = steps.empty() ? json::Value() : patchOf(instance);
    auto picture = instance.drawEditor(a.scale, pointerInput(steps));
    (void)instance.watchEditor(false);
    if (!picture) return Error("dsp.no_picture", picture.error().message, which, rendererHint());
    if (!steps.empty())
        if (auto edits = json::createMergePatch(before, patchOf(instance)))
            out.edits = std::move(*edits);
    for (auto& line : instance.takeLog()) {
        if (line.find("loop budget") != std::string::npos ||
            line.find("outside an array") != std::string::npos)
            out.problems.push_back(line);
        out.log.push_back(info->name + ": " + line);
    }
    const fs::path file = s.outputDir / ("dsp-preview-" + artifactId(info->id) + ".png");
    SUPPLE_TRY(savePicture(file, *picture));
    out.path = file.string();
    out.width = picture->width;
    out.height = picture->height;
    return out;
}
}  // namespace

void registerDspPreview(cmd::Registry& registry, Access app, cmd::Exposure exposure) {
    using namespace test;
    using cmd::Command;
    using cmd::Context;
    using cmd::Kind;
    Command<PreviewArgs, PreviewResult> c("dsp.preview", Kind::Action, exposure);
    c.summary = "Draw a plugin's editor to a PNG, after a test signal plays through it.";
    c.description =
        "Give plugin (an id) or script (a name in the library). A fresh instance, set by patch (a "
        "merge patch) when given, plays signal -- an effect: sine (the default, at frequency_hz), "
        "sweep, impulse, noise or silence, peaking at level_db, for seconds, or file (the "
        "default with audio_file), the file played whole as dsp.test plays it; an instrument: "
        "notes (the default), note or silence, for seconds -- while its editor watches, so "
        "meters and the script's draw() show the end of the signal before its tail. "
        "At zero seconds a generated signal prepares files without playing audio. "
        "An optional sidechain_file feeds the key input from the same start, with silence "
        "after the file ends. Then the editor is drawn without a window, scale "
        "times its design size, and saved as a PNG (path; width and height in pixels): read the "
        "file to see it. A script with neither editor() nor draw() shows the automatic editor. "
        "pointer, if given, acts on the editor first, in its design units (the picture's pixels "
        "at scale 1): move (a hover; a drag after a press), press, release, click, double_click, "
        "drag (from x, y to to_x, to_y), wheel (steps notches, up positive) or key (key name "
        "in place of x and y). Click the drawing or a control to focus it before sending keys. "
        "Each step can hold shift, ctrl or alt. Edits is a merge patch of what changed. "
        "problems says what went wrong in the editor's code (a loop stopped by its budget, an "
        "index out of range), with the line. Headless pictures use EGL on Linux, Metal on "
        "macOS and WGL on Windows; an unavailable renderer returns dsp.no_picture.";
    c.tags = {"dsp", "editor"};
    const auto place = [] {
        return schema::number()
            .range(-1000, 5000)
            .doc(
                "design units: the picture's pixels at "
                "scale 1");
    };
    auto step =
        schema::object<PointerStep>("dsp_pointer_step")
            .field("action", &PointerStep::action,
                   schema::enumeration<Action>({{Action::Move, "move"},
                                                {Action::Press, "press"},
                                                {Action::Release, "release"},
                                                {Action::Click, "click"},
                                                {Action::DoubleClick, "double_click"},
                                                {Action::Drag, "drag"},
                                                {Action::Wheel, "wheel"},
                                                {Action::Key, "key"}}))
            .field("key", &PointerStep::key,
                   schema::string().minLength(1).doc(
                       "A printable ASCII character, Backspace, Delete, Enter, Escape, Tab, Space, "
                       "Left, Right, Up, Down, PageUp, PageDown, Home or End"))
            .field("x", &PointerStep::x, place())
            .field("y", &PointerStep::y, place())
            .field("to_x", &PointerStep::toX, place().doc("drag: where it ends"))
            .field("to_y", &PointerStep::toY, place().doc("drag: where it ends"))
            .field("steps", &PointerStep::steps,
                   schema::number().range(-20, 20).doc("wheel: notches turned, up positive"))
            .defaultValue(1.0)
            .field("shift", &PointerStep::shift)
            .defaultValue(false)
            .field("ctrl", &PointerStep::ctrl)
            .defaultValue(false)
            .field("alt", &PointerStep::alt)
            .defaultValue(false)
            .build();
    c.args =
        schema::object<PreviewArgs>("dsp_preview_args")
            .field("plugin", &PreviewArgs::plugin, schema::string().minLength(1))
            .field("script", &PreviewArgs::script, schema::string().minLength(1))
            .field("patch", &PreviewArgs::patch)
            .field("signal", &PreviewArgs::signal, signalSchema())
            .field("audio_file", &PreviewArgs::audioFile,
                   schema::string().minLength(1).doc("the absolute path of a WAV, AIFF, FLAC, MP3 "
                                                     "or Ogg (10 minutes at most) the file "
                                                     "signal plays through an effect"))
            .field("sidechain_file", &PreviewArgs::sidechainFile,
                   schema::string().minLength(1).doc("absolute path to a WAV, AIFF, FLAC, MP3 or "
                                                     "Ogg for the key input, up to 10 minutes"))
            .field("level_db", &PreviewArgs::levelDb,
                   schema::number().range(-60, 0).unit(units::Unit::dB))
            .defaultValue(-12.0)
            .field("frequency_hz", &PreviewArgs::frequencyHz,
                   schema::number().range(10, 20000).unit(units::Unit::Hz))
            .defaultValue(1000.0)
            .field("seconds", &PreviewArgs::seconds, schema::number().range(0, 10))
            .defaultValue(1.0)
            .field("scale", &PreviewArgs::scale, schema::number().range(0.5, 3))
            .defaultValue(1.0)
            .field("pointer", &PreviewArgs::pointer, schema::arrayOf(step))
            .build();
    c.result = schema::object<PreviewResult>("dsp_preview_result")
                   .field("plugin", &PreviewResult::plugin)
                   .field("path", &PreviewResult::path, schema::string().doc("the PNG"))
                   .field("width", &PreviewResult::width, schema::integer().doc("pixels"))
                   .field("height", &PreviewResult::height, schema::integer().doc("pixels"))
                   .field("edits", &PreviewResult::edits,
                          schema::any().doc("what pointer changed, as a merge patch"))
                   .field("problems", &PreviewResult::problems)
                   .field("log", &PreviewResult::log)
                   .build();
    c.errors = {{"dsp.args", "neither or both of plugin and script", "give exactly one"},
                {"dsp.id_taken", "another script in the library has the script's id",
                 "give each script its own Info.id"},
                {"dsp.not_listed", "the script compiles but no plugin has its id",
                 "put the script player on the plugin path"},
                {"dsp.signal", "a signal the plugin cannot play",
                 "an effect plays audio signals, an instrument notes"},
                {"dsp.file",
                 "the file signal without audio_file, or a file that is not absolute, is over 10 "
                 "minutes or holds no audio",
                 "choose a WAV, AIFF, FLAC, MP3 or Ogg for the indicated input"},
                {"dsp.sidechain", "a key file without a key input or a signal to play",
                 "choose a plugin with a key input and play a signal of positive duration"},
                {"dsp.pointer", "a missing position, unknown key or too many steps",
                 "give a key name or mouse coordinates and a drag's end, in at most 64 steps"},
                {"dsp.no_picture", "the plugin cannot draw its editor without a window",
                 "scripts can, through the script player; other plugins need the editor-picture "
                 "extension"}};
    {
        auto args = json::Value::object({{"script", "gain"}});
        json::Value drag = json::Value::object();
        drag["script"] = "gain";
        drag["pointer"] = detail::j(R"([{"action":"drag","x":86,"y":132,"to_x":86,"to_y":92}])");
        c.examples = {{"See a script's editor", std::move(args),
                       detail::j(R"({"plugin":"com.example.gain","path":"<any>","width":"<any>",
                                     "height":"<any>","edits":{},"problems":[],"log":"<any>"})"),
                       "dsp_player_editor"},
                      {"Drag a knob, then see the editor", std::move(drag),
                       detail::j(R"({"plugin":"com.example.gain","path":"<any>","width":"<any>",
                                     "height":"<any>","edits":{"params":{"gain":"<any>"}},"problems":[],
                                     "log":"<any>"})"),
                       "dsp_player_editor"}};
    }
    c.run = [app](const PreviewArgs& a, Context& ctx) { return draw(app(ctx), a); };
    registry.add(std::move(c));
}

}  // namespace supple::dsp_commands
