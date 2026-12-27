// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_words.h"

#include <algorithm>
#include <span>
#include <string_view>
#include <tuple>

namespace supple::gui {
namespace {

enum class When : std::uint8_t { Always, Performance, Regions };

// The first row that matches speaks. `codes` are separated by spaces; a "*" at
// an end of a code or path stands for anything there, and an empty path for
// every path. {clip} and {track} are what the performance plays.
struct Row {
    std::string_view codes, path, words;
    When when = When::Always;
};

// A file's own codes as it is read (readTextFile, json::parse, its schema),
// and as it is written. file.open is both.
constexpr std::string_view kFileRead = "file.open file.read file.too_large json.parse.* schema.*";
constexpr std::string_view kFileWrite =
    "file.write file.open file.sync file.sync_published file.sync_directory";

// The user's render default is read by every render command, so an error under
// its path is about it whatever the action was. Other codes answer there
// without reading it (a delete's render.preset_write): they keep their words.
constexpr Row kDefault[] = {
    {"*", "/args/default/settings*",
     "Your saved render default has a setting that cannot be used. Save your settings as the "
     "default again."},
    {kFileRead, "/args/default",
     "Your saved render default cannot be read. Save your settings as the default again."},
    {kFileRead, "/args/default/*",
     "Your saved render default cannot be read. Save your settings as the default again."},
};

// A preset command reads a file only as the default or as the preset it names;
// what it answers at no path is its write.
constexpr Row kPreset[] = {
    {"*", "/args/name/settings*",
     "That preset has a setting that cannot be used. Delete it, or save a preset under its name "
     "to replace it."},
    {kFileRead, "/args/name",
     "That preset cannot be read. Delete it, or save a preset under its name to replace it."},
    {kFileRead, "/args/name/*",
     "That preset cannot be read. Delete it, or save a preset under its name to replace it."},
    {kFileWrite, "",
     "The preset file could not be written. Check that your presets folder can be written to."},
};

constexpr Row kAddToProject[] = {
    {"file.read file.too_large audio.open audio.read audio.decode audio.format json.parse*", "",
     "The rendered file cannot be read: it may have been moved, deleted or damaged."},
    {kFileWrite, "", "The rendered file could not be copied into the project's media folder."},
    {"media.copy media.write", "",
     "The rendered file could not be copied into the project's media folder."},
};

// Paths here are without the "/args" the bus puts before an argument's.
constexpr Row kRender[] = {
    // What a performance plays.
    {"launch.capture", "", "There is no capture to render."},
    {"render.performance.sample_rate", "",
     "The capture was made at another sample rate than the project's. Commit it in the launcher, "
     "then render the arrangement."},
    {"render.loop", "",
     "A looped capture cannot be rendered under a master playback rate. Commit it in the "
     "launcher, then render the arrangement."},
    {"render.performance.too_many", "",
     "The capture has more than 100,000 launches. Commit it in the launcher, then render the "
     "arrangement."},
    {"render.performance.clip_track", "", "{clip} is not on its track in this version."},
    {"render.performance.launches", "*/clip", "{clip} is not on its track in this version."},
    {"render.performance.no_clip", "", "The capture names no clip for a launch."},
    {"render.performance.launches", "", "The capture's launches are out of order."},
    {"track.unknown", "", "{track} is not in this version.", When::Performance},
    {"track.unknown", "", "A track to render is not in this version."},
    {"track.frozen", "", "{track} is frozen in this version."},
    {"clip.* cl.*", "*/clip", "{clip} is not in this version."},
    {"render.not_as_heard", "", "It would not render as heard."},
    // Nothing to render: one code, several causes.
    {"render.empty", "/performance/end_beat", "End is not after Start."},
    {"render.empty", "/performance/frames", "The capture has no running time."},
    {"render.empty", "/bounds", "No loop is set."},
    {"render.empty", "/tracks", "There is no track to render as a stem."},
    {"render.empty", "", "No checked region has anything to render.", When::Regions},
    {"render.empty", "", "There is nothing to render in this range."},
    // Settings that do not go together.
    {"render.args", "/seamless_loop",
     "A performance plays once: it cannot be folded into a seamless loop.", When::Performance},
    {"render.args", "/seamless_loop", "A seamless loop needs a tail: set Tail above 0."},
    {"render.args", "/trim", "A seamless loop cannot be trimmed: turn the trims off."},
    {"render.args", "/handles_s", "A seamless loop cannot have handles."},
    {"render.args", "/limit_true_peak_db",
     "Stems that share the master's gain cannot be limited one by one."},
    {"render.args", "/performance*", "A performance renders its own range."},
    {"render.args", "/start_beat", "A performance renders its own range."},
    {"render.args", "/end_beat", "A performance renders its own range."},
    {"render.args", "", "These render settings cannot be used together."},
    // The files: one code for a name two of them share, a folder that cannot
    // be made or found, and a name that leaves it.
    {"render.path", "",
     "The file name or the renders folder cannot be used: check the folder, or choose another "
     "name."},
    {"render.pattern", "", "The file name has a token that cannot be read."},
    {"render.exists", "",
     "A file with that name exists. Choose another name, or another way under If the file "
     "exists."},
    {"render.normalize", "/limit_true_peak_db", "The true peak limit must be at or below 0 dBTP."},
    {"render.normalize", "", "Loudness normalization cannot be applied to this audio."},
    {"render.format", "", "This output format is not known."},
    {"render.secondary", "", "The second format is not valid."},
    {"render.budget", "",
     "The range is too long to render at once. Render a shorter range, or at a lower sample "
     "rate."},
    {"render.space", "",
     "There is not enough disk space for this render. Free some space, or render a shorter "
     "range."},
    {"analysis.samples", "",
     "A plug-in makes sound that is not finite. Bypass or replace it, and render again."},
    {"render.source", "", "Choose a branch or a version, not both."},
    {"render.masters", "", "A chosen master is not a master."},
    {"render.stale_target", "",
     "The project or its branch changed before the render finished. Render again."},
    {"region.unknown", "", "A region to render is not in this version."},
    {"track.strip_type", "", "A chosen track cannot be rendered on its own."},
    {"history.version", "", "That version is not in the history."},
    {"branch.unknown", "", "That branch is not in the project."},
    {"engine.unknown_render", "", "That render is no longer available."},
    // Presets, the queue and the job.
    {"render.preset_unknown", "", "That preset is not found."},
    {"render.preset_factory", "", "Factory presets cannot be changed or deleted."},
    {"render.preset_name", "", "That preset name cannot be used."},
    {"render.preset_write", "", "Your presets folder cannot be written to."},
    {"render.queue_unknown", "", "That queued render is gone."},
    {"render.queue_empty", "", "Nothing is queued."},
    {"job.cancelled audio.cancelled", "", "The render was cancelled."},
    // The render itself: what it reads, plays and writes.
    {"engine.media_missing", "", "A file the render plays is missing."},
    {"engine.media_changed", "", "A file the render plays changed on disk."},
    {"freeze.media_missing", "",
     "The recording of a frozen track is missing or cut short. Unfreeze the track and render "
     "again."},
    {"engine.media_too_long", "", "A file the render plays is slowed down too far."},
    {"file.read audio.open audio.read audio.decode", "", "A file the render plays cannot be read."},
    {"file.too_large", "", "A file the render reads is too large to load."},
    {"engine.blob_missing", "", "A piece of the project's data is missing."},
    {"engine.bridge_failed engine.fx_failed engine.patch_unpatchable engine.start_failed "
     "engine.process_error",
     "", "A plug-in failed during the render."},
    {"plugin.unknown", "", "A plug-in the render uses is not installed."},
    {"file.write file.open file.sync file.sync_published file.sync_directory audio.write "
     "audio.encode",
     "",
     "The file could not be written. Check that the renders folder is on a drive with space and "
     "can be written to."},
    {"audio.format", "", "This output format or bit depth is not supported."},
    {"audio.resample", "", "An audio file has no sample rate that can be used. Export it again."},
    {"media.cache", "",
     "The audio the render plays has to be converted first, and there is no room for that. Free "
     "some disk space."},
    {"media.memory", "",
     "There is not enough memory for the audio the render plays. Close other programs and render "
     "again."},
    {"warp.peers", "", "A warped take the render plays is missing a linked take."},
    {"warp.budget", "", "Too many warped takes the render plays are linked together."},
    {"warp.rate", "", "A warped take the render plays has a stretch rate out of range."},
    {"engine.stretch", "", "A file the render plays cannot be stretched."},
    {"engine.block_size", "", "The render's block size is out of range."},
    {"engine.too_long engine.range engine.tail", "", "The range is too long to render."},
};

bool matches(std::string_view pattern, std::string_view text) {
    if (pattern == "*") return true;
    if (pattern.starts_with('*')) return text.ends_with(pattern.substr(1));
    if (pattern.ends_with('*')) return text.starts_with(pattern.substr(0, pattern.size() - 1));
    return text == pattern;
}

bool anyMatches(std::string_view codes, std::string_view code) {
    while (!codes.empty()) {
        const std::size_t end = std::min(codes.find(' '), codes.size());
        if (matches(codes.substr(0, end), code)) return true;
        codes.remove_prefix(std::min(end + 1, codes.size()));
    }
    return false;
}

std::optional<std::string> speak(std::span<const Row> rows, const std::string& code,
                                 std::string_view path, const RenderWording& about) {
    for (const Row& row : rows) {
        if (!anyMatches(row.codes, code) || !(row.path.empty() || matches(row.path, path)))
            continue;
        if (row.when == When::Performance && !about.performance) continue;
        if (row.when == When::Regions && !about.regions) continue;
        std::string words(row.words);
        for (const auto& [name, played, plays] :
             {std::tuple{"{clip}", "A clip the capture played", "A clip the launcher plays"},
              std::tuple{"{track}", "A track the capture played on",
                         "A track the launcher plays on"}})
            if (words.starts_with(name))
                words.replace(0, std::string_view(name).size(), about.captured ? played : plays);
        return words;
    }
    return std::nullopt;
}

struct Reason {
    std::string_view code, words;
};

constexpr Reason kReasons[] = {
    {"given", ""},
    {"from_launcher", ""},
    {"began_mid_run", "the capture began while playing"},
    // Always listed after began_mid_run. Live, a note held over the start was
    // heard; a render that starts inside it never starts it.
    {"began_in_note",
     "a note was already sounding where it began (the render leaves that note out)"},
    // Also a clip that went back to the arrangement: removed, frozen or over
    // the memory budget.
    {"edited_during", "the session or a clip it played changed during it"},
    {"playrate_changed", "the playback rate changed during it"},
    {"live_input", "live input was heard"},
    {"dropout", "audio dropped out during it"},
    {"plugin_failed", "a plug-in failed before or during it"},
    // The log misses a launch that was heard, for this capture and every later
    // one of that engine; any restart of the engine starts clean.
    {"launch_unlogged",
     "a launch was lost from the log before or during it (a new capture after Restart audio in "
     "Edit > Audio device starts clean)"},
    // Its verdict was not in when the capture was read, or came too late to
    // follow. In the first case the line changes once it is in.
    {"launch_unsettled",
     "whether a launch was heard was not known in time (let the transport settle, then capture "
     "again)"},
    {"other_version", "it is rendered on another version than it played on"},
    {"plugin_quality", "plug-ins render at the quality they have for files"},
};

}  // namespace

std::optional<std::string> refusalWords(const Error& refusal, const RenderWording& about) {
    if (auto words = speak(kDefault, refusal.code, refusal.path, about)) return words;
    if (about.action == RenderAction::AddToProject)
        return speak(kAddToProject, refusal.code, refusal.path, about);
    if (about.action == RenderAction::Preset)
        if (auto words = speak(kPreset, refusal.code, refusal.path, about)) return words;
    std::string_view path = refusal.path;
    if (path.starts_with("/args")) path.remove_prefix(5);
    return speak(kRender, refusal.code, path, about);
}

std::string notHeardWords(const std::string& reason, engine::CaptureEnd endedBy) {
    if (reason == "ended_by_engine")
        return endedBy == engine::CaptureEnd::Device ? "the audio device restarted during it"
                                                     : "the engine stopped during it";
    for (const Reason& known : kReasons)
        if (reason == known.code) return std::string(known.words);
    std::string words = reason;
    std::replace(words.begin(), words.end(), '_', ' ');
    return words;
}

}  // namespace supple::gui
