// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.recoverable, project.recover and project.recoverable.delete: what a crash left behind.
#include "commands/command_helpers.h"

namespace supple::engine {
namespace {

struct RecoverableList {
    std::vector<RecoverableInfo> recordings;
    std::vector<RecoverableSession> sessions;
    std::optional<std::vector<RecordingWarning>> warnings;
};

struct RecoverArgs {
    std::optional<std::vector<std::string>> files;
    std::optional<std::string> track;
    std::optional<std::string> session;
    bool autosave = false;
    std::optional<std::string> autosaveFile;
};

struct RecoverResult {
    std::vector<RecordedInfo> recovered;
    std::optional<std::string> autosave;  // the session's autosave opened
    std::optional<std::vector<RecordingWarning>> warnings;
};

struct SessionArgs {
    std::string session;
};

void addProjectRecoverable(cmd::Registry& registry) {
    Command<NoArgs, RecoverableList> c("project.recoverable", Kind::Query);
    c.summary = "List recordings and unsaved projects a crash left behind.";
    c.description =
        "recordings: takes (audio WAVs, and MIDI takes' journals with midi_events) recorded "
        "but never committed (the program stopped "
        "mid-recording) or never saved, found in the media folder's rec/ (file: relative to "
        "the media folder, with / on every platform). start_seconds is "
        "where each was recorded; seconds includes audio written after the file's last "
        "header update. sessions: unsaved projects of earlier runs that ended without "
        "saving or discarding them (a crash), each with its newest autosave's project "
        "name, tracks and branches, its leftover recordings and its size on disk; "
        "project.recover {session} opens one, project.recoverable.delete deletes one.";
    c.tags = {"project", "recording"};
    c.result =
        schema::object<RecoverableList>("recoverable_list")
            .field("warnings", &RecoverableList::warnings,
                   schema::arrayOf(recordingWarningSchema()))
            .field(
                "recordings", &RecoverableList::recordings,
                schema::arrayOf(
                    schema::object<RecoverableInfo>("recoverable_recording")
                        .field("file", &RecoverableInfo::file)
                        .field("track", &RecoverableInfo::track,
                               schema::string().doc(
                                   "As this branch calls it. Empty: it was recorded on "
                                   "a track that only another branch has"))
                        .field("start_seconds", &RecoverableInfo::startSeconds)
                        .field("seconds", &RecoverableInfo::seconds)
                        .field("channels", &RecoverableInfo::channels)
                        .field("midi_events", &RecoverableInfo::midiEvents,
                               schema::integer().doc("A MIDI take's journal: the events it holds"))
                        .build()))
            .field("sessions", &RecoverableList::sessions,
                   schema::arrayOf(
                       schema::object<RecoverableSession>("recoverable_session")
                           .field("session", &RecoverableSession::session)
                           .field("started_ms", &RecoverableSession::startedMs,
                                  schema::integer().doc("When that run started (Unix ms)"))
                           .field("autosaved_ms", &RecoverableSession::autosavedMs,
                                  schema::integer().doc(
                                      "When its newest readable autosave was written "
                                      "(Unix ms); absent: none, only recordings"))
                           .field("name", &RecoverableSession::name)
                           .field("tracks", &RecoverableSession::tracks,
                                  schema::integer().doc("Channels and busses, not masters"))
                           .field("branches", &RecoverableSession::branches)
                           .field("recordings", &RecoverableSession::recordings,
                                  schema::integer().doc("Takes no autosaved version uses"))
                           .field("bytes", &RecoverableSession::bytes,
                                  schema::integer().doc("Its folder's size on disk"))
                           .build()))
            .build();
    c.examples = {
        {"After a crash while recording", j("{}"),
         j(R"({"recordings": [{"file": "rec/Vocal-1.wav", "track": "tr_1",
                          "start_seconds": 1.0, "seconds": 1.0, "channels": 2}],
                          "sessions": []})"),
         "recording_interrupted"},
        {"An unsaved project a crash left behind", j("{}"),
         j(R"({"recordings": [], "sessions": [{"session": "20261114-090000-4242",
                          "started_ms": "<any>", "autosaved_ms": "<any>", "name": "Sketch",
                          "tracks": 1, "branches": ["main"], "recordings": 1,
                          "bytes": "<any>"}]})"),
         "session_left_behind"},
        {"Nothing to recover", j("{}"), j(R"({"recordings": [], "sessions": []})"), "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<RecoverableList> {
        std::vector<RecordingWarning> warnings;
        RecoverableList out;
        out.recordings = app(ctx).recoverable(&warnings);
        out.sessions = app(ctx).recoverableSessions(&warnings);
        if (!warnings.empty()) out.warnings = std::move(warnings);
        return out;
    };
    addChecked(registry, std::move(c));
}

std::optional<std::vector<RecordingWarning>> unlessEmpty(std::vector<RecordingWarning> warnings) {
    if (warnings.empty()) return std::nullopt;
    return warnings;
}

Result<RecoverResult> openAutosave(EngineApp& app, const RecoverArgs& a) {
    if (a.session || a.files || a.track)
        return Error("recover.autosave_args",
                     "autosave cannot be combined with session, files or track", "/autosave",
                     "recover the autosave, then the recordings");
    auto r = app.recoverAutosave(a.autosaveFile.value_or(""));
    if (!r) return std::move(r).error();
    return RecoverResult{{}, std::move(r->autosave), unlessEmpty(std::move(r->warnings))};
}

Result<RecoverResult> openSession(EngineApp& app, const RecoverArgs& a) {
    if (a.files || a.track)
        return Error("recover.session_args", "session cannot be combined with files or track",
                     a.files ? "/files" : "/track",
                     "recover the session first, then its recordings");
    auto r = app.recoverSession(*a.session);
    if (!r) return std::move(r).error();
    RecoverResult out{std::move(r->recovered), {}, unlessEmpty(std::move(r->warnings))};
    if (!r->autosave.empty()) out.autosave = std::move(r->autosave);
    return out;
}

Result<RecoverResult> putBackRecordings(EngineApp& app, const RecoverArgs& a) {
    std::optional<Id> track;
    if (a.track) {
        auto id = existing<model::Track>(app.view(), *a.track, "/track");
        if (!id) return std::move(id).error();
        track = *id;
    }
    std::vector<RecordingWarning> warnings;
    auto r = app.recover(a.files.value_or(std::vector<std::string>{}), track, &warnings);
    if (!r) return std::move(r).error();
    return RecoverResult{std::move(*r), {}, unlessEmpty(std::move(warnings))};
}

Result<RecoverResult> recover(const RecoverArgs& a, Context& ctx) {
    if (a.autosave) return openAutosave(app(ctx), a);
    if (a.autosaveFile)
        return Error("recover.autosave_args", "autosave_file needs autosave: true",
                     "/autosave_file", "add autosave: true");
    return a.session ? openSession(app(ctx), a) : putBackRecordings(app(ctx), a);
}

void addProjectRecover(cmd::Registry& registry) {
    Command<RecoverArgs, RecoverResult> c("project.recover", Kind::Action);
    c.summary = "Put back what a crash left behind: recordings, or an unsaved project.";
    c.description =
        "files: as project.recoverable lists them (omit for all). Each becomes an item on "
        "the track it was recorded on (or track) at the position it was recorded, in one "
        "undo step. session: instead opens that unsaved project from its newest readable "
        "autosave in place of the current one (unsaved changes are lost: save first), "
        "still unsaved, and puts back its leftover recordings as one more undo step. "
        "autosave: instead opens the saved project's autosave newer than its file "
        "(project.get autosave_available) in place of what is open, keeping its path: it "
        "is unsaved until saved over the file. autosave_file names the autosave to open "
        "(as project.recover returned or a client offered it); it must be newer than the "
        "file as this project was opened. A plug-in an earlier crash report points at raises "
        "project.suspect_plugin among the result's warnings (project.plugins session or "
        "autosave says so before the call), and loads normally.";
    c.tags = {"project", "recording"};
    c.args =
        schema::object<RecoverArgs>("recover_args")
            .field("files", &RecoverArgs::files)
            .field("track", &RecoverArgs::track, idArg("tr", "Track"))
            .field("session", &RecoverArgs::session,
                   schema::string().doc("A session project.recoverable lists"))
            .field("autosave", &RecoverArgs::autosave,
                   schema::boolean().doc("The saved project's newer autosave"))
            .defaultValue(false)
            .field(
                "autosave_file", &RecoverArgs::autosaveFile,
                schema::string().doc("With autosave: which one, e.g. autosave-3.json, as offered"))
            .build();
    c.result =
        schema::object<RecoverResult>("recover_result")
            .field("recovered", &RecoverResult::recovered, schema::arrayOf(recordedSchema()))
            .field("autosave", &RecoverResult::autosave,
                   schema::string().doc("The autosave it opened"))
            .field("warnings", &RecoverResult::warnings, schema::arrayOf(recordingWarningSchema()))
            .build();
    c.errors = {
        {"recover.nothing", "there is nothing to recover", "project.recoverable"},
        {"recover.unknown_file", "a file is not a recording to recover",
         "project.recoverable lists them"},
        {"recover.duplicate_file", "a file is listed twice", "list each once"},
        {"recover.no_track", "the track it was recorded on is gone", "give track"},
        {"recover.unknown_session", "no unsaved project of that name was left behind",
         "project.recoverable lists them"},
        {"recover.busy", "the session belongs to an app that is running", "recover it in that app"},
        {"recover.damaged", "nothing in the session can be opened", "project.recoverable.delete"},
        {"recover.session_args", "session cannot be combined with files or track",
         "recover the session, then its recordings"},
        {"recover.no_autosave", "no autosave is newer than the saved file",
         "open the project as saved"},
        {"recover.keep", "a copy recovery must keep could not be made; nothing changed",
         "make the folder writable and retry"},
        {"recover.autosave_args", "autosave cannot be combined with session, files or track",
         "recover the autosave, then the recordings"}};
    c.examples = {{"Recover everything", j("{}"),
                   j(R"({"recovered": [{"track": "tr_1", "item": "it_1", "take": "tk_1",
                          "file": "<any>", "seconds": 1.0, "lost_frames": 0,
                          "takes": ["tk_1"], "stacked": false}]})"),
                   "recording_interrupted"},
                  {"Recover an unsaved project", j(R"({"session": "20261114-090000-4242"})"),
                   j(R"({"recovered": [{"track": "tr_1", "item": "<any>", "take": "<any>",
                          "file": "<any>", "seconds": 1.0, "lost_frames": 0,
                          "takes": "<any>", "stacked": false}], "autosave": "autosave-1.json"})"),
                   "session_left_behind"}};
    c.run = recover;
    addChecked(registry, std::move(c));
}

void addProjectRecoverableDelete(cmd::Registry& registry) {
    Command<SessionArgs, SessionArgs> c("project.recoverable.delete", Kind::Action);
    c.summary = "Delete an unsaved project a crash left behind, with its recordings.";
    c.description =
        "session: as project.recoverable lists it. Its folder and everything in it are "
        "deleted for good (this is not an undo step).";
    c.tags = {"project", "recording"};
    c.args =
        schema::object<SessionArgs>("session_args").field("session", &SessionArgs::session).build();
    c.result = schema::object<SessionArgs>("session_deleted")
                   .field("session", &SessionArgs::session)
                   .build();
    c.errors = {{"recover.unknown_session", "no unsaved project of that name was left behind",
                 "project.recoverable lists them"},
                {"recover.busy", "the session belongs to an app that is running", "quit that app"},
                {"recover.delete", "the folder could not be deleted", "make it writable"}};
    c.examples = {{"Delete one", j(R"({"session": "20261114-090000-4242"})"),
                   j(R"({"session": "20261114-090000-4242"})"), "session_left_behind"}};
    c.run = [](const SessionArgs& a, Context& ctx) -> Result<SessionArgs> {
        SUPPLE_TRY(app(ctx).deleteSession(a.session));
        return a;
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerProjectRecoverCommands(cmd::Registry& registry) {
    addProjectRecoverable(registry);
    addProjectRecover(registry);
    addProjectRecoverableDelete(registry);
}

}  // namespace supple::engine
