// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The command examples' fixtures (cmd::Host::setupFixture).
#include "app_internal.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "file_platform.h"
#include "launch_commit.h"
#include "media_files.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "suspects.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

#include "supple/audio/audio_file.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/closest.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/diagnostics/reports.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/jack.h"
#include "supple/model/env_shape.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/product.h"

#include "../../dsp-commands/script_library.h"
#include "meters.h"
#include "recording.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

void EngineApp::setupFixture(cmd::Dispatcher& d, std::string_view fixture) {
    if (fixture == "empty") return;
    if (fixture == "midi_ports") {
        (void)setMidiPreferences({{"Test port", json::Value::object()}},
                                 {{"Test port", json::Value::object()}}, false);
        return;
    }
    if (fixture == "engine_running") {  // the dummy backend: no device
        auto st = startEngine("dummy", 256);
        assert(st && "fixture engine failed");
        (void)st;
        return;
    }
    if (fixture == "song_with_clip_running") {  // song_with_clip, then the engine (dummy)
        setupFixture(d, "song_with_clip");
        auto st = startEngine("dummy", 256);
        assert(st && "fixture engine failed");
        (void)st;
        return;
    }
    if (fixture == "audition_file") {  // + media/tone.wav: two seconds of stereo at 48 kHz
        auto st = startEngine("dummy", 256);
        assert(st && "fixture engine failed");
        (void)st;
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(2, std::vector<float>(96000));
        for (std::size_t i = 0; i < tone.frames(); ++i)
            tone.channels[0][i] = tone.channels[1][i] =
                static_cast<float>(0.25 * std::sin(2 * std::numbers::pi * 440.0 *
                                                   static_cast<double>(i) / tone.sampleRate));
        std::error_code ec;
        fs::create_directories(mediaDir(), ec);
        const Status written = audio::writeWav(mediaDir() / "tone.wav", tone);
        assert(written && "fixture audio failed");
        (void)written;
        return;
    }
    if (fixture == "job_running") {
        (void)d.jobs().create();
        return;
    }
    auto run = [&](const char* command, std::string_view args) {
        auto r = d.execute(
            {command, json::parse(args).value(), {cmd::Origin::Type::Test, "fixture", ""}});
        assert(r && "fixture command failed");
        (void)r;
    };
    if (fixture == "engine_armed") {  // + tr_1 armed on inputs 1-2
        run("track.add", R"({"name": "Vocal"})");
        run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1, 2]})");
        auto st = startEngine("dummy", 256);
        assert(st && "fixture engine failed");
        (void)st;
        return;
    }
    // Beside this run's unsaved folder, one a crashed run left: project
    // "Sketch" autosaved with tr_1 "Vocal", then rec/Vocal-1.wav recorded and
    // never committed (ADR-0078).
    if (fixture == "session_left_behind") {
        const fs::path unsaved = options_.workdir / "unsaved";
        options_.scratchDir = unsaved / "20261114-090000-4242";
        model::Project sketch;
        sketch.name = "Sketch";
        auto st = newProject(std::move(sketch));
        assert(st && "fixture project failed");
        run("track.add", R"({"name": "Vocal"})");
        autosave();
        setupFixture(d, "recording_take_file");
        scratchLock_.reset();  // the run ends without discarding its folder
        options_.scratchDir = unsaved / "20261114-100000-1";
        st = newProject(model::Project{});
        assert(st && "fixture project failed");
        (void)st;
        return;
    }
    if (fixture == "recording_interrupted" || fixture == "recording_take_file") {
        // tr_1 "Vocal" + rec/Vocal-1.wav, never committed
        if (fixture == "recording_interrupted") run("track.add", R"({"name": "Vocal"})");
        // One second of stereo from 1 s on; the recording stopped (crashed)
        // half a second after its last header rewrite.
        const fs::path file = recordDir() / "Vocal-1.wav";
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        const double rate = head().project->sampleRate;
        const auto half = static_cast<std::size_t>(rate / 2);
        std::vector<float> frames(2 * half, 0.25f);
        audio::WavStreamWriter w;
        auto st = w.open(file, rate, 2);
        st = st ? w.append(frames.data(), half) : st;
        st = st ? w.updateHeader() : st;
        st = st ? w.append(frames.data(), half) : st;
        st = st ? w.flush() : st;
        w.abandon();
        st = st ? detail::writeSidecar(
                      file,
                      {Id{model::Kind::Track, 1}, static_cast<std::int64_t>(rate), rate, {}, 0, 0})
                : st;
        assert(st && "fixture recording failed");
        (void)st;
        return;
    }
    if (fixture == "song_with_audio" || fixture == "song_split_audio" ||
        fixture == "song_with_prepared_audio" || fixture == "song_with_hits" ||
        fixture == "song_with_warp") {  // tr_1 "Audio" + it_1/tk_1: four beats of a 0.5 tone
        run("track.add", R"({"name": "Audio"})");
        const fs::path file = mediaDir() / "tone.wav";
        audio::AudioData tone;
        tone.sampleRate = head().project->sampleRate;
        tone.channels.assign(2, std::vector<float>(static_cast<std::size_t>(2 * tone.sampleRate)));
        for (std::size_t i = 0; i < tone.frames(); ++i)
            tone.channels[0][i] = tone.channels[1][i] =
                static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 440.0 *
                                                  static_cast<double>(i) / tone.sampleRate));
        const Status st = audio::writeWav(file, tone);
        assert(st && "fixture audio failed");
        (void)st;
        auto add = *json::parse(R"({"track": "tr_1", "position": 0})");
        add["audio_file"] = file.string();  // a Windows path's backslashes need JSON escapes
        run("item.add", json::writeCompact(add));
        if (fixture == "song_with_hits")
            run("take.hits.set", R"({"take":"tk_1","positions":[0.3,0.8]})");
        if (fixture == "song_split_audio") run("item.split", R"({"item":"it_1","at":2})");
        if (fixture == "song_with_warp")
            run("take.stretch.add", R"({"take":"tk_1","source_pos":0.3,"item_pos":0.25})");
        if (fixture == "song_with_prepared_audio") {
            auto prepared = media_.prepareSources(head(), projectDir(), head().project->sampleRate);
            assert(prepared && "fixture source preparation failed");
            (void)prepared;
        }
        return;
    }
    // gain/gain.cpp in the DSP script library; dsp_player: and the script
    // player on the plugin path (the harness gives it); dsp_player_editor:
    // a player built with its editor.
    if (fixture == "dsp_script" || fixture.starts_with("dsp_player")) {
        const Status st =
            writeFileAtomic(scriptDir() / "gain" / "gain.cpp", R"(#include <supple/script.h>

struct Gain : Effect {
    static constexpr Info info = {.name = "Gain", .id = "com.example.gain"};
    Param gain = decibels("Gain", -24, 24, 0);

    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= gain.gain();
    }
};
)");
        assert(st && "fixture script failed");
        (void)st;
        return;
    }
    if (fixture == "meter_change") {  // 3/4 from bar 9
        run("timesig.set", R"({"bar": 9, "meter": "3/4"})");
        return;
    }
    if (fixture == "render_preset") {  // a user render preset, "Archive"
        run("render.preset.save",
            R"({"name": "Archive", "settings": {"outputs": [{"format": "flac"}]}})");
        return;
    }
    if (fixture == "saved") {
        run("project.set", R"({"name": "Saved"})");
        (void)save("example-project.json");
        return;
    }
    run("track.add", R"({"name": "Bass"})");
    if (fixture == "song") return;
    if (fixture == "song_with_rack" || fixture == "song_with_rack_preset" ||
        fixture == "song_with_rack_learn" || fixture == "song_with_rack_clip" ||
        fixture == "song_with_note_out" || fixture == "song_with_rack_buss") {
        // + rk_1 on tr_1: mo_1 Out (tr_1's input), mo_2 Notes, mo_3 VCA; cb_1 mo_3.out -> mo_1.l
        run("rack.add", R"({"track": "tr_1"})");
        run("module.add", R"({"rack": "rk_1", "type": "notes", "x": 40, "y": 40})");
        run("module.add", R"({"rack": "rk_1", "type": "vca", "x": 300, "y": 40})");
        run("cable.add", R"({"from": "mo_3.out", "to": "mo_1.l"})");
        if (fixture == "song_with_rack") return;
        if (fixture == "song_with_rack_buss") {  // + tr_2 "Verb", a buss (ADR-0075)
            run("track.add", R"({"name":"Verb","type":"buss"})");
            return;
        }
        if (fixture == "song_with_note_out") {
            run("module.add", R"({"rack":"rk_1","type":"notes_out"})");
            run("track.add", R"({"name":"Note destination"})");
            return;
        }
        if (fixture == "song_with_rack_clip") {
            run("module.copy", R"({"modules": ["mo_3", "mo_1"]})");
            return;
        }
        if (fixture == "song_with_rack_learn") {  // + mo_3's level on CC 21, channel 1
            run("module.learn.set",
                R"({"module": "mo_3", "param": "level", "midi": {"kind": "cc", "channel": 1, "number": 21}})");
            return;
        }
        // + the rack saved as the preset "Gated VCA"; tr_2 "Lead" with rk_2 (mo_4 its Out)
        run("rack.preset.save", R"({"rack": "rk_1", "name": "Gated VCA"})");
        run("track.add", R"({"name": "Lead"})");
        run("rack.add", R"({"track": "tr_2"})");
        return;
    }
    if (fixture == "song_with_mod_out" || fixture == "song_with_modulation") {
        // + rk_1 on tr_1: mo_1 Out, mo_2 a Mod Out; fx_1 a gain in tr_1's chain;
        // with modulation, mr_1 takes mo_2.in_1 to fx_1's gain at depth 0.25
        run("rack.add", R"({"track": "tr_1"})");
        run("module.add", R"({"rack": "rk_1", "type": "mod_out", "x": 300, "y": 40})");
        run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
        if (fixture == "song_with_modulation")
            run("modulation.add",
                R"({"source": {"module": "mo_2", "input": "in_1"}, "target": {"fx": "fx_1", "param": "gain"}, "depth": 0.25})");
        return;
    }
    if (fixture == "song_with_module") {  // + wobble in the module library
        run("rack.add", R"({"track": "tr_1"})");
        json::Value args = json::Value::object();
        args["name"] = "wobble";
        args["source"] = std::string(detail::kExampleModule);
        auto r =
            d.execute({"module.write", std::move(args), {cmd::Origin::Type::Test, "fixture", ""}});
        assert(r && "fixture command failed");
        (void)r;
        return;
    }
    if (fixture == "song_with_group" || fixture == "song_with_vca") {
        run("group.add", R"({"name":"Drums","members":["tr_1"]})");
        if (fixture == "song_with_vca") run("vca.add", R"({"group":"gr_1"})");
        return;
    }
    if (fixture == "song_with_project_template") {
        run("project.template.save", R"({"name":"Band"})");
        return;
    }
    if (fixture == "song_with_chain" || fixture == "song_with_saved_chain" ||
        fixture == "song_with_saved_template") {
        run("fx.add",
            R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":-6}}})");
        run("fx.add",
            R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","patch":{"params":{"gain":-12}}})");
        if (fixture == "song_with_saved_chain")
            run("fx.chain.save", R"({"track":"tr_1","name":"Bass"})");
        if (fixture == "song_with_saved_template")
            run("track.template.save", R"({"track":"tr_1","name":"Bass"})");
        return;
    }
    if (fixture == "song_with_keymix" || fixture == "song_with_keymix_4ch") {
        // + tr_2 "Keyed" with fx_1, a key mix (ADR-0018); 4ch: tr_2 has channels 3/4 (ADR-0020)
        run("track.add", R"({"name": "Keyed"})");
        run("fx.add", R"({"track": "tr_2", "plugin": "com.suppleaudio.test.keymix"})");
        if (fixture == "song_with_keymix_4ch")
            run("track.set", R"({"track": "tr_2", "channels": 4})");
        return;
    }
    if (fixture == "song_with_route" || fixture == "song_with_mix_learn") {
        run("route.add", R"({"from":"tr_1","to":"tr_0"})");
        // + tr_1 volume on CC 7, sd_1 volume on CC 12, gr_1's VCA volume on CC 9
        if (fixture == "song_with_mix_learn") {
            run("track.learn.set",
                R"({"track": "tr_1", "param": "volume", "midi": {"kind": "cc", "channel": 1, "number": 7}})");
            run("route.learn.set",
                R"({"route": "sd_1", "param": "volume", "midi": {"kind": "cc", "channel": 1, "number": 12}})");
            run("group.add", R"({"name": "Drums", "members": ["tr_1"]})");
            run("vca.add", R"({"group": "gr_1"})");
            run("vca.learn.set",
                R"({"group": "gr_1", "param": "volume", "midi": {"kind": "cc", "channel": 1, "number": 9}})");
        }
        return;
    }
    if (fixture == "song_with_marker") {
        run("marker.add", R"({"pos":4,"name":"Verse"})");
        return;
    }
    if (fixture == "song_with_crash_report") {  // + one earlier run's report, 0123…cdef
        const auto st =
            diagnostics::writeSampleReport("0123456789abcdef0123456789abcdef", diagnosticsDir());
        assert(st && "fixture crash report failed");
        (void)st;
        return;
    }
    if (fixture == "branch_ahead") {  // an agent branch one edit ahead of main, main current
        run("branch.create", R"({"name": "agent/claude/darker"})");
        run("track.set", R"({"track": "tr_1", "volume_db": -3})");
        run("branch.switch", R"({"name": "main"})");
        return;
    }
    if (fixture == "song_undone") {
        run("track.set", R"({"track": "tr_1", "volume_db": -3})");
        (void)versions_->undo();
        return;
    }
    run("item.add",
        R"({"track": "tr_1", "bar": 1, "notation": "voice bass; 1: C2:q r:q C2:q r:q"})");
    if (fixture == "song_with_item") return;
    if (fixture == "song_with_section") {  // it_1 on tr_1 over bar 1, and rg_1 Verse over it
        run("region.add", R"({"start":0,"end":4,"name":"Verse"})");
        return;
    }
    if (fixture == "song_with_takes") {  // it_1 with three takes, tk_1..tk_3 (tk_3 heard)
        run("take.add", R"({"item":"it_1","from":"tk_1"})");
        run("take.add", R"({"item":"it_1","from":"tk_1"})");
        run("take.activate", R"({"item":"it_1","take":"tk_3"})");
        return;
    }
    if (fixture == "song_with_clip") {  // + sc_1 Verse, sc_2 Chorus; cl_1 on tr_1 in sc_1
        run("scene.add", R"({"name": "Verse"})");
        run("scene.add", R"({"name": "Chorus"})");
        run("clip.add",
            R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C2:q E2:q G2:q C3:q", "name": "Bass line"})");
        return;
    }
    if (fixture == "song_with_region") {
        run("region.add", R"({"start":0,"end":4,"name":"Verse"})");
        return;
    }
    if (fixture ==
        "song_with_context") {  // cx_1 Eb major, cx_2 Ebmaj7 and cx_3 Cm7 (bar 2), rg_1 Verse
        run("key.set", R"({"at":0,"tonic":"Eb","scale":"major"})");
        run("chord.set", R"({"at":0,"symbol":"Ebmaj7"})");
        run("chord.set", R"({"at":4,"symbol":"Cm7"})");
        run("region.add", R"({"start":0,"end":8,"name":"Verse"})");
        return;
    }
    if (fixture == "song_following") {  // it_1's take follows its C major by key; the project is Eb
        run("key.set", R"({"at":0,"tonic":"Eb","scale":"major"})");
        run("take.set", R"({"take":"tk_1","context":"1: key C major ~:w","follow":"key"})");
        return;
    }
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    if (fixture == "song_with_learn")  // + fx_2 gain on CC 21, channel 1
        run("fx.learn.set",
            R"({"fx": "fx_2", "param": "gain", "midi": {"kind": "cc", "channel": 1, "number": 21}})");
    if (fixture == "song_with_env" || fixture == "song_with_autoitem")  // + en_1: fx_2 gain
        run("env.add",
            R"({"fx": "fx_2", "param": "gain", "points": [{"beat": 0, "value": -12}, {"beat": 4, "value": 0}]})");
    if (fixture == "song_with_autoitem")  // + ai_1 on en_1: beats 4-8, a two-beat ramp, looped
        run("autoitem.add",
            R"({"env": "en_1", "position": 4, "length": 4, "source_length": 2, "points": [{"beat": 0, "value": -6}, {"beat": 2, "value": 0}]})");
    if (fixture == "song_with_preset") {  // + the user preset "Quiet" for the gain, at -12 dB
        run("fx.patch.merge", R"({"fx": "fx_2", "patch": {"params": {"gain": -12}}})");
        run("fx.preset.save", R"({"fx": "fx_2", "name": "Quiet"})");
    }
    if (fixture == "song_frozen") run("track.freeze", R"({"track":"tr_1"})");
    if (fixture == "song_with_render") run("render.mix", R"({"name":"example"})");
    if (fixture == "render_queued")  // + q1: the mix of the first beat
        run("render.queue.add",
            R"({"command": "render.mix", "args": {"end_beat": 1, "name": "queued"}})");
}

}  // namespace supple::engine
