// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_sheet.h"

#include <utility>
#include "music/music_editor.h"
#include "music/music_widgets.h"
#include "supple/ui/list.h"

namespace supple::gui {
using namespace music_ui;

MusicSheet::MusicSheet(MusicEditor& editor)
    : editor_(editor),
      jobs_(editor.commands_.dispatcher().jobs(),
            [&commands = editor.commands_](std::string name, Value args) {
                return commands.tryRun(name, std::move(args), kOrigin);
            }) {}

bool MusicSheet::visible() const { return page_ && page_->visible; }

bool MusicSheet::writing() const {
    const auto* job = jobs_.active();
    return job && job->write;
}

MusicSheet::Frame MusicSheet::frame(ui::Node& pages, ui::Node& draft, const std::string& id) {
    page_ = &pages.emplace<ui::Node>(id + ".page");
    draft_ = &draft;
    page_->visible = writing();
    if (writing()) draft.visible = false;
    page_->layout.dir = Dir::Column;
    auto& header = page_->emplace<ui::PanelBar>(id + ".header", 50);
    header.layout.padding = ui::Insets::xy(15, 8);
    auto& body = page_->emplace<ui::Node>(id + ".body");
    body.layout.dir = Dir::Column;
    body.layout.padding = ui::Insets::xy(16, 10);
    body.layout.gap = 6;
    return {*page_, header, body};
}

bool MusicSheet::enter() {
    const bool busy = editor_.publishing();
    if (visible())
        editor_.panel_.raise();
    else if (auto shown = editor_.show(); !shown) {
        editor_.actions_.commands().notices().error(shown.error());
        return false;
    }
    if (busy) return false;
    editor_.enterSheet(*page_, *draft_, *list_);
    stopChecking();
    return true;
}

const char* MusicSheet::backText() const {
    return editor_.history_.clean() || editor_.draft_.dirty ? "Back to draft" : "Close";
}

void MusicSheet::showEditor() {
    stopChecking();
    editor_.leaveSheet(*page_, *draft_);
    forgetRows();
}

void MusicSheet::back() {
    if (writing() || !visible()) return;
    if (!editor_.history_.clean() && !editor_.draft_.dirty) return editor_.panel_.close();
    showEditor();
}

void MusicSheet::closed() {
    stopChecking();
    page_ = draft_ = nullptr;
    list_ = nullptr;
    notice_ = nullptr;
    forgetWidgets();
    if (!writing()) forgetRows();
}

void MusicSheet::pin() {
    project_ = editor_.app_.projectGeneration();
    branch_ = editor_.app_.versions().branch();
    version_ = editor_.app_.head().version;
    stale_ = false;
}

bool MusicSheet::sameSong() const {
    const auto& versions = editor_.app_.versions();
    // A merge can give the objects of a branch other ids, and what is listed goes by them.
    return project_ == editor_.app_.projectGeneration() && branch_ == versions.branch() &&
           (!versions.version(version_) || versions.sameIds(version_));
}

bool MusicSheet::current() const {
    return !stale_ && sameSong() && version_ == editor_.app_.head().version;
}

Status MusicSheet::start(const char* command, Value args, bool write) {
    return jobs_.start(command, std::move(args), {write});
}

void MusicSheet::stopChecking() {
    if (writing()) return;
    jobs_.release();
    forgetCheck();
}

void MusicSheet::cancel() {
    if (!writing()) return;
    jobs_.requestStop();
    poll();
}

void MusicSheet::poll() {
    if (auto done = jobs_.poll()) return finished(*done);
    if (!visible()) return;
    const auto progress = jobs_.progress();
    if (const auto text = str(progress, "message"); !text.empty()) {
        const auto* part = progress.find("fraction");
        const int percent = part && part->isNumber() ? static_cast<int>(part->asDouble() * 100) : 0;
        notice_->setText(text + "    •    " + std::to_string(percent) + "%");
    }
}
}  // namespace supple::gui
