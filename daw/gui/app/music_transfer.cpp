// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_transfer.h"

#include <SDL3/SDL_keycode.h>
#include <supple/model/freeze.h>
#include <supple/ui/controls.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

#include "music_editor.h"
#include "music_list_widgets.h"
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;
namespace {
std::size_t count(const Value& report, std::string_view field) {
    const auto* value = report.find(field);
    return value && value->isNumber() ? static_cast<std::size_t>(value->asInt()) : 0;
}
std::string quantity(std::size_t n, const std::string& one, const std::string& many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
std::string duration(double seconds) {
    if (seconds < .01) return "under 0.01 s";
    if (seconds < 60) return number(std::round(seconds * 100.) / 100.) + " s";
    auto rounded = static_cast<std::size_t>(std::ceil(seconds));
    return std::to_string(rounded / 60) + " min " + std::to_string(rounded % 60) + " s";
}
std::string location(const model::Session& song, model::Id fx) {
    auto track = model::trackOfChainFx(song, fx);
    if (track) return model::trackLabel(song, *track);
    if (auto owner = model::takeFxOwner(song, fx))
        return model::trackLabel(song, owner->track) + " · Take";
    if (auto module = model::moduleOfFx(song, fx))
        if (const auto* rack = song.racks.find(song.modules.find(*module)->rack))
            return model::trackLabel(song, rack->track) + " · Rack";
    return "Project";
}
std::string join(const std::set<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
        if (!text.empty()) text += ", ";
        text += name;
    }
    return text;
}
}  // namespace

MusicTransfer::MusicTransfer(MusicEditor& editor) : editor_(editor) {
    editor.actions_.addUi("ui.music.instruments", "File: project instruments…",
                          [this] { open(Mode::Auto); });
    editor.actions_.addUi("ui.music.collect", "Music: collect project instruments…",
                          [this] { open(Mode::Collect); });
    editor.actions_.addUi("ui.music.bring", "Music: bring instruments into this studio…",
                          [this] { open(Mode::Bring); });
}

void MusicTransfer::mount(ui::Node& pages, ui::Node& draft) {
    auto& page = pages.emplace<ui::Node>("music.transfer.page");
    w_.page = &page;
    w_.draft = &draft;
    page.visible = writing_;
    if (writing_) draft.visible = false;
    page.layout.dir = Dir::Column;
    auto& header = page.emplace<ui::PanelBar>("music.transfer.header", 50);
    header.layout.padding = ui::Insets::xy(15, 8);
    auto& body = page.emplace<ui::Node>("music.transfer.body");
    body.layout.dir = Dir::Column;
    body.layout.padding = ui::Insets::xy(16, 10);
    body.layout.gap = 6;
    auto& title =
        header.emplace<ui::Heading>("music.transfer.title", ui::Icon::Piano, "Project instruments");
    title.layout.width = SizeRule::fraction();
    w_.collect = &header.emplace<ui::TabButton>(
        "music.transfer.collect", ui::Icon::Export, "Collect for sharing",
        [this] { read(Mode::Collect); }, [this] { return collecting(); });
    w_.bring = &header.emplace<ui::TabButton>(
        "music.transfer.bring", ui::Icon::Import, "Bring into this studio",
        [this] { read(Mode::Bring); }, [this] { return mode_ == Mode::Bring; });
    w_.refresh = &button(header, "music.transfer.refresh", "Refresh", [this] { read(mode_); }, 84);
    w_.back = &button(header, "music.transfer.back", "Back to draft", [this] { back(); }, 117);
    w_.back->icon = ui::Icon::Previous;
    w_.refresh->symbol(ui::Icon::Refresh);
    w_.refresh->layout.width = SizeRule::fixed(32);
    w_.summary = &label(body, "music.transfer.summary", "");
    w_.summary->layout.height = SizeRule::fixed(22);

    w_.empty = &body.emplace<ui::Label>("music.transfer.empty", "", ui::Font::UiBold);
    w_.empty->layout.height = SizeRule::fraction();
    w_.empty->align = ui::kCenter | ui::kMiddle;
    w_.empty->visible = false;
    auto& list = body.emplace<CheckedList>("music.transfer.list", 52);
    w_.list = &list;
    list.layout.height = SizeRule::fraction();
    list.checkboxes = true;
    list.paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool chosen) {
        paint(c, i, r, chosen);
    };
    list.tick = [this](std::size_t i) { toggle(i); };
    list.onActivate = list.tick;
    list.onSelect = [this](std::size_t) { display(); };
    w_.detail = &label(body, "music.transfer.detail", "", true);
    w_.detail->layout.height = SizeRule::fixed(21);
    w_.folder = &label(body, "music.transfer.folder", "");
    w_.folder->layout.height = SizeRule::fixed(20);
    w_.additional = &label(body, "music.transfer.additional", "");
    w_.additional->layout.height = SizeRule::fixed(20);
    w_.notice = &label(body, "music.transfer.notice", "");
    w_.notice->layout.height = SizeRule::fixed(21);

    auto& actions = page.emplace<ui::PanelBar>("music.transfer.actions", 50);
    w_.all = &button(actions, "music.transfer.all", "Select all", [this] { select(true); }, 90);
    w_.clear = &button(actions, "music.transfer.clear", "Clear", [this] { select(false); }, 64);
    actions.emplace<ui::Node>("music.transfer.gap").layout.width = SizeRule::fraction();
    w_.recordings =
        &actions.emplace<ui::Toggle>("music.transfer.recordings", "Include whole recordings",
                                     "track-orange", [this](bool) { display(); });
    w_.recordings->layout.width = SizeRule::fixed(225);
    w_.recordings->layout.height = SizeRule::fixed(28);
    w_.recordings->offInk = "ink";
    w_.recordings->textSize = "small";
    w_.cancel = &button(actions, "music.transfer.cancel", "Cancel", [this] { cancel(); }, 110);
    w_.write = &button(actions, "music.transfer.write", "Collect", [this] { write(); }, 168);
    w_.write->primary = true;
    w_.write->icon = ui::Icon::Check;
    if (writing_) {
        list.setCount(rows_.size());
        if (!rows_.empty()) list.select(0);
        display();
    }
}

bool MusicTransfer::visible() const { return w_.page && w_.page->visible; }

void MusicTransfer::open(Mode mode) {
    const bool busy = editor_.publishing();
    if (!visible()) {
        if (auto ok = editor_.show(); !ok) {
            if (editor_.actions_.onError) editor_.actions_.onError(ok.error().message);
            return;
        }
    } else
        editor_.panel_.raise();
    if (busy) return;
    editor_.enterSheet(*w_.page, *w_.draft, *w_.list);
    read(mode);
}

void MusicTransfer::closed() {
    stopChecking();
    w_ = {};
    if (!writing_) rows_.clear();
}
void MusicTransfer::showEditor() {
    stopChecking();
    rows_.clear();
    editor_.leaveSheet(*w_.page, *w_.draft);
}
void MusicTransfer::back() {
    if (!visible() || writing_) return;
    if (!editor_.history_.clean() && !editor_.draft_.dirty) return editor_.panel_.close();
    showEditor();
}
bool MusicTransfer::key(const ui::KeyEvent& e) {
    if (e.key == SDLK_ESCAPE) {
        if (!e.repeat) back();
        return true;
    }
    if (e.key == SDLK_SPACE && w_.list->focused()) {
        if (auto i = w_.list->selected(); i && !e.repeat) toggle(*i);
        return true;
    }
    if ((e.mods & ui::kCtrl) && e.key == SDLK_A && w_.list->focused()) {
        if (!e.repeat) select(true);
        return true;
    }
    return false;
}

bool MusicTransfer::current() const {
    return !stale_ && project_ == editor_.app_.projectGeneration() &&
           version_ == editor_.app_.head().version && branch_ == editor_.app_.versions().branch() &&
           projectPath_ == editor_.app_.projectPath();
}
bool MusicTransfer::consent() const { return collecting() && count(plan_, "new_recordings") > 0; }
// A second window may already have restored the missing recording.
// Let the player load it again even when there are no files to install.
bool MusicTransfer::reload(const Value& entry) const {
    auto& app = editor_.app_;
    if (!app.engine() || app.preparingAudio() || str(entry, "status") != "installed") return false;
    const auto& song = app.head();
    for (const auto& use : entry.find("uses")->asArray()) {
        if (str(use, "branch") != branch_) continue;
        auto id = model::Id::parse(str(use, "fx"));
        const auto* fx = id ? song.fx.find(*id) : nullptr;
        if (!fx || fx->offline || app.instanceOf(*id) || model::frozenOwner(song, *id)) continue;
        if (auto take = model::takeFxOwner(song, *id); take && !model::takeFxPlays(song, *take))
            continue;
        return true;
    }
    return false;
}

bool MusicTransfer::canWrite() const {
    return !writing_ && job_.empty() && !written_ && current() && plan_.find("ready") &&
           *plan_.find("ready") == true &&
           std::any_of(rows_.begin(), rows_.end(),
                       [](const auto& row) { return row.ticked && row.available(); }) &&
           (!consent() || w_.recordings->on());
}

void MusicTransfer::read(Mode mode) {
    if (writing_) return;
    stopChecking();
    mode_ = mode;
    project_ = editor_.app_.projectGeneration();
    branch_ = editor_.app_.versions().branch();
    version_ = editor_.app_.head().version;
    projectPath_ = editor_.app_.projectPath();
    stale_ = written_ = unsaved_ = false;
    rows_.clear();
    w_.list->setCount(0);
    w_.recordings->setOn(false);
    notice_.clear();
    folder_.clear();
    additional_.clear();
    if (projectPath_.empty()) {
        notice_ = "Save the song in a folder of its own, then refresh to check its instruments.";
        return display();
    }
    start(Value::object({{"job", true}}), false);
}

void MusicTransfer::stopChecking() {
    if (writing_) return;
    if (!job_.empty()) {
        editor_.bus_.jobs().release(job_);
        job_.clear();
    }
    plan_ = {};
}

void MusicTransfer::start(Value options, bool writeFiles) {
    options_ = std::move(options);
    auto result =
        editor_.bus_.execute({collecting() ? "music.collect" : "music.bring", options_, kOrigin});
    if (!result) {
        notice_ = result.error().message + ". " + result.error().hint;
        plan_ = {};
    } else {
        job_ = str(*result, "job");
        writing_ = writeFiles;
        notice_ = !writing_      ? "Checking instruments…"
                  : collecting() ? "Collecting instruments…"
                                 : "Installing instruments…";
    }
    display();
}

void MusicTransfer::toggle(std::size_t index) {
    if (index >= rows_.size() || !current() || writing_ || written_) return;
    auto& row = rows_[index];
    if (!row.available()) return;
    row.ticked = !row.ticked;
    recheck();
}
void MusicTransfer::select(bool all) {
    if (!current() || writing_ || written_) return;
    for (auto& row : rows_) row.ticked = row.available() && all;
    recheck();
}
void MusicTransfer::recheck() {
    stopChecking();
    w_.recordings->setOn(false);
    Value chosen = Value::array();
    for (const auto& row : rows_)
        if (row.ticked) chosen.push_back(row.key);
    if (!chosen.size() || chosen.size() > 128) {
        notice_ = chosen.size() ? "Choose up to 128 instruments at a time."
                                : "Select the instruments you want to take.";
        return display();
    }
    start(Value::object({{"only", std::move(chosen)}, {"job", true}}), false);
}
void MusicTransfer::write() {
    if (!current()) return sync();
    if (!canWrite()) return;
    auto args = options_;
    args["dry_run"] = false;
    args["expect_hash"] = *plan_.find("plan_hash");
    if (consent()) args["include_recordings"] = true;
    start(std::move(args), true);
}
void MusicTransfer::cancel() {
    if (!writing_) return;
    (void)editor_.bus_.jobs().cancel(job_);
    poll();
}

void MusicTransfer::accept(const Value& report) {
    const bool first = !options_.find("only");
    const auto& entries = *report.find("instruments");
    if (mode_ == Mode::Auto) {
        // Check what's already in the receiving studio first. A new
        // project with locally available voices is usually being sent.
        if (!count(report, "create") && *report.find("ready") == true &&
            std::none_of(entries.asArray().begin(), entries.asArray().end(),
                         [this](const auto& entry) { return reload(entry); }))
            return read(Mode::Collect);
        mode_ = Mode::Bring;
    }
    const bool collect = collecting();
    auto& app = editor_.app_;
    if (first) {
        const auto& extras = *report.find("other_plugins");
        std::set<std::string> other, missing;
        for (const auto& dependency : extras.asArray()) {
            auto name = str(dependency, "name");
            if (name.empty()) name = str(dependency, "plugin");
            const auto* listed = dependency.find("listed");
            if ((listed && *listed == false) || *dependency.find("disabled") == true)
                missing.insert(name);
            other.insert(name);
        }
        if (!missing.empty())
            additional_ = "Missing or disabled plug-ins    ·    " + join(missing);
        else if (other.size()) {
            additional_ = *report.find("catalogue_empty") == true
                              ? "Check availability separately    ·    "
                              : "Other plug-ins to check    ·    ";
            additional_ += join(other);
        }
        if (collect) {
            const auto* files = report.find("other_files");
            const auto* media = report.find("media_files");
            if (!media || !files || media->isNull() || files->isNull())
                folder_ =
                    "Some files could not be counted. Inspect the entire media folder before "
                    "sharing.";
            else {
                const auto n = count(report, "other_files") + count(report, "media_files");
                folder_ =
                    n ? "The folder also contains " + quantity(n, "other file", "other files") +
                            ". Check for older recordings before sharing."
                      : "Send the whole project folder, including media. Check its contents first.";
            }
        } else {
            folder_ =
                "Install the original players for all branches. The song and its undo history stay "
                "as they are.";
        }
        unsaved_ = collect && app.projectUnsaved();
    }

    bool changed = false;
    for (const auto& item : entries.asArray()) {
        auto key = str(item, "key");
        Row* target = nullptr;
        if (first) {
            auto& added = rows_.emplace_back();
            target = &added;
            added.key = key;
            std::set<std::string> tracks, branches;
            for (const auto& use : item.find("uses")->asArray()) {
                auto branch = str(use, "branch");
                branches.insert(branch);
                auto id = model::Id::parse(str(use, "fx"));
                auto song = app.versions().head(branch);
                if (id && song) tracks.insert(location(*song, *id));
            }
            added.owner = (tracks.size() > 1 ? "Tracks · " : "Track · ") + join(tracks);
            added.branch = join(branches);
        } else {
            auto it = std::find_if(rows_.begin(), rows_.end(),
                                   [&](const auto& row) { return row.key == key; });
            if (it == rows_.end()) continue;
            target = &*it;
        }
        auto& entry = *target;
        entry.name = str(item, "name");
        entry.status = !collect && reload(item) ? "reload" : str(item, "status");
        const auto* seconds = item.find("material_seconds");
        entry.seconds = seconds ? seconds->asDouble() : 0;
        entry.recording = seconds ? duration(seconds->asDouble()) + " recording"
                          : item.find("material_hash") ? "Recording"
                                                       : "Instrument only";
        if (auto* issue = item.find("error")) {
            entry.issue = str(*issue, "message");
            if (auto pos = entry.issue.find(" at ");
                pos != entry.issue.npos && entry.issue.find(".instrument") != entry.issue.npos)
                entry.issue.resize(pos);
            entry.hint = str(*issue, "code") == "plugin.disabled"
                             ? "Enable this plug-in in the FX window, then refresh."
                             : str(*issue, "hint");
        } else {
            entry.issue.clear();
            entry.hint.clear();
        }
        if (first)
            entry.ticked = entry.available() && entry.status != "unchecked";
        else if (entry.ticked && !entry.available()) {
            entry.ticked = false;
            changed = true;
        }
    }
    if (first) {
        w_.list->setCount(rows_.size());
        if (!rows_.empty()) w_.list->select(0);
    }
    const auto selected =
        std::count_if(rows_.begin(), rows_.end(), [](const auto& entry) { return entry.ticked; });
    // Request a fresh guard for exactly the proposed subset. A failed
    // selection check never changes the musician's other choices.
    if (selected && (changed || (first && static_cast<std::size_t>(selected) != rows_.size())))
        return recheck();
    plan_ = report;
    notice_.clear();
    const auto blocked = std::count_if(rows_.begin(), rows_.end(),
                                       [](const auto& entry) { return !entry.issue.empty(); });
    if (rows_.empty())
        notice_ =
            "In Music code, choose Make playable… to put a named voice on a track. Written audio "
            "travels with its media.";
    else if (report.find("limit"))
        notice_ = "Select fewer instruments. Each pass can carry 128 instruments and 256 MiB.";
    else if (*report.find("ready") != true)
        notice_ = "Check the highlighted instruments and select the ones you can carry.";
    else if (blocked)
        notice_ =
            quantity(static_cast<std::size_t>(blocked), "instrument needs", "instruments need") +
            " attention. The other players can travel.";
    else if (selected && !count(plan_, "create"))
        notice_ = "The files are here. Reload the selected instruments for the running song.";
    else if (!count(plan_, "create"))
        notice_ = collect ? "These instruments are already in the project folder."
                          : "These instruments are already installed in this studio.";
    display();
}

void MusicTransfer::poll() {
    if (job_.empty()) return;
    auto state = editor_.bus_.jobs().status(job_);
    if (state && str(*state, "status") == "running") {
        if (visible()) {
            const auto& progress = (*state)["progress"];
            auto text = str(progress, "message");
            if (!text.empty())
                w_.notice->setText(
                    text + "    ·    " +
                    std::to_string(static_cast<int>(progress.find("fraction")->asDouble() * 100.)) +
                    "%");
        }
        return;
    }
    editor_.bus_.jobs().release(job_);
    job_.clear();
    const bool wasWriting = std::exchange(writing_, false);
    if (!wasWriting && (!visible() || !current())) return;
    plan_ = {};
    if (w_.recordings) w_.recordings->setOn(false);
    if (!state)
        notice_ = state.error().message;
    else if (const auto* problem = state->find("error")) {
        notice_ = str(*problem, "message") + ". " + str(*problem, "hint");
    } else if (str(*state, "status") != "done") {
        notice_ = "Cancelled. Refresh to check again.";
    } else {
        const auto& result = *state->find("result");
        if (!wasWriting) return accept(result);
        written_ = true;
        const auto n = count(result, "written");
        for (auto& entry : rows_)
            if (entry.ticked) {
                entry.status = collecting() ? "collected" : "installed";
                entry.ticked = false;
            }
        notice_ = !collecting() && !n
                      ? "Asked Script Player to reload the restored instruments."
                      : (collecting() ? "Collected " : "Installed ") +
                            quantity(n, "instrument", "instruments") +
                            (collecting() ? " in the project's media folder."
                                          : " in this studio. The project is unchanged.");
    }
    if (visible())
        display();
    else {
        rows_.clear();
        if (wasWriting && editor_.actions_.onNotice) editor_.actions_.onNotice(notice_);
    }
}

void MusicTransfer::sync() {
    poll();
    if (!visible() || writing_ || stale_) return;
    if (current()) {
        // Save can leave the version and path unchanged. Keep the checked
        // selection and the recording permission in that case.
        if (unsaved_ && !editor_.app_.projectUnsaved()) {
            unsaved_ = false;
            display();
        }
        return;
    }
    stopChecking();
    stale_ = true;
    w_.recordings->setOn(false);
    notice_ = "The project changed. Refresh before continuing.";
    display();
}

void MusicTransfer::display() {
    if (!visible()) return;
    const bool collect = collecting();
    const bool ask = consent() && !written_ && !writing_ && current();
    std::size_t eligible = 0, chosen = 0, reloads = 0, present = 0;
    double seconds = 0, included = 0;
    for (const auto& entry : rows_) {
        if (entry.available()) ++eligible;
        if (entry.ticked) {
            ++chosen;
            if (entry.status == "reload")
                ++reloads;
            else
                seconds += entry.seconds;
        }
        if (entry.status == "collected" || entry.status == "installed" ||
            entry.status == "reload") {
            ++present;
            included += entry.seconds;
        }
    }
    w_.back->setText(editor_.history_.clean() || editor_.draft_.dirty ? "Back to draft" : "Close");
    for (auto* control : {w_.back, w_.refresh, w_.collect, w_.bring}) enable(*control, !writing_);
    w_.collect->invalidate();
    w_.bring->invalidate();
    const bool canChoose = !writing_ && !written_ && current();
    enable(*w_.all, canChoose && eligible > 0);
    enable(*w_.clear, canChoose && chosen > 0);
    enable(*w_.write, canWrite());
    show(*w_.cancel, writing_);
    show(*w_.recordings, ask);
    w_.recordings->setText(ask && count(plan_, "new_recordings") == 1 ? "Include whole recording"
                                                                      : "Include whole recordings");
    auto action = collect ? std::string("Collect") : std::string("Install");
    if (reloads) action = chosen == reloads ? "Reload" : "Install and reload";
    if (chosen && (!reloads || chosen == reloads))
        action += " " + quantity(chosen, "instrument", "instruments");
    w_.write->setText(action);
    auto summary = collect ? std::string("Project media") : std::string("This studio");
    if (mode_ == Mode::Auto) summary = "Checking this studio…";
    if (!rows_.empty()) {
        summary += "    ·    " + quantity(rows_.size(), "instrument", "instruments") +
                   " across all branches";
        if (present)
            summary += "    ·    " + std::to_string(present) +
                       (collect ? " already collected" : " already installed");
        if (included > 0) summary += " with " + duration(included) + " of audio";
        if (seconds > 0) summary += "    ·    " + duration(seconds) + " to add";
    }
    if (rows_.empty()) {
        auto title = projectPath_.empty()  ? "Save this song first"
                     : stale_              ? "Refresh to check this song"
                     : !job_.empty()       ? "Looking for instruments…"
                     : plan_.find("ready") ? "No live music code instruments in this project"
                                           : "Could not check this project";
        w_.empty->setText(title);
        summary = collect
                      ? "Copy the instruments used on all branches into the project's media folder."
                      : "Check this studio for the instruments used on all branches.";
    }
    show(*w_.empty, rows_.empty());
    show(*w_.list, !rows_.empty());
    w_.summary->setText(summary);

    std::string detail;
    if (auto i = w_.list->selected(); i && *i < rows_.size()) {
        const auto& row = rows_[*i];
        if (!row.issue.empty())
            detail = row.issue + ". " + row.hint;
        else if (row.status == "unchecked")
            detail = "Select this instrument to check its files.";
        else if (collect && row.status == "collected" && row.seconds > 0)
            detail = row.name + " already includes the entire " + duration(row.seconds) +
                     " recording. It will travel with the folder.";
        else if (collect && row.seconds > 0)
            detail = row.name + " uses a " + duration(row.seconds) +
                     " recording. Collecting it copies the whole recording.";
        else if (collect)
            detail =
                row.name +
                " keeps its original knob defaults. The settings for each player stay in the song.";
        else
            detail = row.name + "    ·    " + row.owner + "    ·    " + row.recording;
    }
    w_.detail->setText(detail);
    w_.detail->hint.name = detail;
    show(*w_.detail, !detail.empty());
    show(*w_.additional, !additional_.empty());
    w_.additional->setText(additional_);
    w_.additional->hint.name = additional_;
    show(*w_.folder, !folder_.empty());
    const auto folder =
        unsaved_ ? "Save the latest changes before sending.    " + folder_ : folder_;
    w_.folder->setText(folder);
    w_.folder->hint.name = folder;
    std::string notice = notice_;
    if (notice.empty()) {
        if (ask)
            notice = w_.recordings->on()
                         ? "The full recording for each selected instrument will be included."
                         : "Check the duration, then allow the entire recording to travel, even if "
                           "you play only a slice.";
        else
            notice = collect ? "Select the instruments to copy into the project's media folder."
                             : "Install only instruments you trust. This adds them to your Script "
                               "Player library.";
    }
    w_.notice->setText(notice);
    w_.notice->hint.name = notice;
    w_.list->invalidate();
}

void MusicTransfer::paint(ui::Canvas& c, std::size_t i, const ui::Rect& r, bool chosen) {
    if (i >= rows_.size()) return;
    const auto& entry = rows_[i];
    const auto& theme = c.theme();
    const auto ink = theme.color("ink"), quiet = theme.color("ink-quiet"),
               accent = theme.color("accent");
    const auto text = [&](float x, float width, float line, const std::string& message,
                          ui::Color color, bool bold = false) {
        c.text({r.x + x, r.y + line, width, 20}, message, bold ? ui::Font::UiBold : ui::Font::Ui,
               theme.type(bold ? "body" : "small"), color);
    };
    if (!chosen)
        c.line({r.x, r.bottom() - .5f}, {r.right(), r.bottom() - .5f}, theme.color("rule"));
    CheckedList::box(c, r, entry.ticked, entry.available());
    const float start = 42, owner = start + (r.w - start) * .31f,
                status = start + (r.w - start) * .65f;
    text(start, owner - start - 10, 5, entry.name, ink, true);
    text(start, owner - start - 10, 26, entry.recording, quiet);
    text(owner, status - owner - 10, 5, entry.owner, ink);
    text(owner, status - owner - 10, 26, "Branch · " + entry.branch, quiet);
    const auto title = entry.status == "collect"     ? "Collect"
                       : entry.status == "install"   ? "Install"
                       : entry.status == "installed" ? "Already installed"
                       : entry.status == "collected" ? "Already collected"
                       : entry.status == "reload"    ? "Reload player"
                       : entry.status == "unchecked" ? "Check separately"
                                                     : "Needs attention";
    text(status, r.w - status - 10, 5, title,
         !entry.issue.empty() ? theme.color("track-orange")
         : entry.ticked       ? accent
                              : ink,
         true);
    text(status, r.w - status - 10, 26,
         entry.issue.empty() ? (collecting() ? "Project media" : "Script Player library")
                             : entry.issue,
         quiet);
}

}  // namespace supple::gui
