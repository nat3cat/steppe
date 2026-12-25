// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/collect_media.h"

#include <filesystem>
#include <map>
#include <set>
#include <utility>

#include "shell/quantities.h"
#include "shell/question.h"
#include "supple/json/get.h"
#include "supple/product.h"
#include "supple/ui/root.h"

namespace supple::gui {
namespace {

constexpr const char* kCommand = "project.media.collect";
constexpr const char* kWhat = "Collect recordings";
constexpr const char* kQuestion = "file.collect";
constexpr std::size_t kListed = 40;

std::string recordings(std::int64_t n) {
    return counted(static_cast<std::size_t>(n), "recording", "recordings");
}

// What the check found, in numbers.
struct Found {
    std::int64_t outside = 0, reused = 0, bytes = 0;
};
Found found(const json::Value& plan) {
    Found out;
    for (const json::Value& row : json::items(plan, "rows")) {
        if (json::text(row, "status") != "collect") continue;
        ++out.outside;
        if (json::flag(row, "reuse")) {
            ++out.reused;
            continue;
        }
        std::error_code ec;
        const auto size = std::filesystem::file_size(json::text(row, "file"), ec);
        if (!ec) out.bytes += static_cast<std::int64_t>(size);
    }
    return out;
}

std::string reason(const std::string& status, const std::string& branches) {
    if (status == "missing") return "the file is missing";
    if (status == "changed") return "the file is not the one that was recorded or imported";
    if (status == "external") return "used on " + branches + ", which is collected on its own";
    return "it cannot be read";
}

// One line for each file that will not be in the folder.
std::string staysBehind(const json::Value& plan) {
    std::map<std::pair<std::string, std::string>, std::set<std::string>> files;
    for (const json::Value& row : json::items(plan, "remaining"))
        for (const json::Value& branch : json::items(row, "branches"))
            files[{json::text(row, "key"), json::text(row, "status")}].insert(branch.asString());
    std::string text;
    std::size_t listed = 0;
    for (const auto& [file, on] : files) {
        if (++listed > kListed) {
            text += "\nand " + std::to_string(files.size() - kListed) + " more";
            break;
        }
        std::string branches = on.size() == 1 ? "branch " : "branches ";
        for (const std::string& branch : on)
            branches += (branch == *on.begin() ? "" : ", ") + branch;
        text += "\n" + std::filesystem::path(file.first).filename().string() + ": " +
                reason(file.second, branches);
    }
    return text;
}

}  // namespace

bool CollectMedia::sameProject() const {
    return commands_.app().projectGeneration() == generation_;
}

void CollectMedia::open() {
    if (running()) return;
    if (!commands_.app().projectPath().empty()) return check();
    openQuestion(
        root_,
        {.id = "file.collect.save",
         .icon = ui::Icon::Folder,
         .title = "Save the project first",
         .text = "Recordings are collected in the project's own folder, and this project has none "
                 "yet.",
         .answers = {{.id = "file.collect.save.cancel", .label = "Cancel"},
                     {.id = "file.collect.save.ok",
                      .label = "Save as…",
                      .run = [this] { save_([this] { open(); }); },
                      .kind = Question::Answer::Kind::Primary,
                      .icon = ui::Icon::Save,
                      .focused = true}}});
}

void CollectMedia::check() {
    copying_ = false;
    generation_ = commands_.app().projectGeneration();
    start(json::Value::object({{"dry_run", true}}));
}

void CollectMedia::copy(const std::string& planHash) {
    if (running() || !sameProject()) return;
    copying_ = true;
    start(json::Value::object({{"dry_run", false}, {"expect_hash", planHash}}));
}

void CollectMedia::start(json::Value args) {
    fraction_ = 0;
    if (auto started = job_.start(kCommand, std::move(args)); !started)
        commands_.notices().error(started.error(), kWhat);
}

void CollectMedia::cancel() {
    if (running())
        (void)commands_.run("job.cancel", json::Value::object({{"job", job_.id()}}), kWhat);
}

std::string CollectMedia::underway() const {
    if (!running()) return {};
    return std::string(copying_ ? "Copying" : "Checking") + " recordings… " +
           std::to_string(static_cast<int>(100 * fraction_)) + "%";
}

void CollectMedia::poll() {
    if (!running()) return;
    using State = CommandJob::Progress::State;
    const CommandJob::Progress progress = job_.poll();
    const Notices& notices = commands_.notices();
    switch (progress.state) {
        case State::Running:
            fraction_ = progress.fraction.value_or(fraction_);
            return;
        case State::Cancelled:
            notices.say("Collecting recordings was cancelled");
            return;
        case State::Failed:
            // What was agreed to is not what is there now: it is asked again.
            if (copying_ && progress.error->code == "project.stale" && sameProject())
                return check();
            notices.error(*progress.error, kWhat);
            return;
        case State::Done:
            break;
    }
    if (!copying_) return ask(progress.result);
    const json::Value* written = progress.result.find("written");
    notices.say("Collected " + recordings(written ? json::integer(*written, "relinked") : 0) +
                (json::flag(progress.result, "unsaved")
                     ? ". Save the project before you send its folder."
                     : "."));
}

void CollectMedia::ask(const json::Value& plan) {
    if (!sameProject()) return;
    const Found files = found(plan);
    const std::string folder = json::text(plan, "folder"), left = staysBehind(plan);
    if (!json::flag(plan, "ready")) {
        std::string why;
        for (const json::Value& row : json::items(plan, "rows"))
            if (const json::Value* error = row.find("error"); error && why.empty())
                why = json::text(*error, "message") + ": " + json::text(*error, "hint") + ".";
        return openMessage(root_, kQuestion, ui::Icon::Warning,
                           "The recordings cannot be collected", why + "\n\n" + folder);
    }
    if (files.outside == 0) {
        if (left.empty())
            return openMessage(root_, kQuestion, ui::Icon::Check,
                               "All recordings are in the project's folder",
                               folder +
                                   "\n\nInstruments have a check of their own: File > Project "
                                   "instruments…");
        return openMessage(root_, kQuestion, ui::Icon::Warning,
                           "Some recordings are not in the project's folder",
                           "None of them can be copied from here:" + left);
    }
    std::string text = files.outside == 1 ? "1 recording is" : recordings(files.outside) + " are";
    const std::string them = files.outside == 1 ? "it" : "them";
    text += " outside the project's folder. ";
    if (files.reused == files.outside)
        text += "The same audio is already in\n" + folder + "\nand is used from now on.";
    else
        text += std::string(product::kName) + " copies " + them + " (" + diskSize(files.bytes) +
                ") to\n" + folder + "\nand uses what is there from now on.";
    text += files.outside == 1 ? " The original stays where it is."
                               : " The originals stay where they are.";
    if (!left.empty()) text += "\n\nThese stay behind:" + left;
    openQuestion(root_,
                 {.id = kQuestion,
                  .icon = ui::Icon::Folder,
                  .title = "Collect recordings?",
                  .text = text,
                  .width = 540,
                  .limit = 280,
                  .answers = {{.id = "file.collect.cancel", .label = "Cancel"},
                              {.id = "file.collect.copy",
                               .label = files.reused == files.outside ? "Use them" : "Copy",
                               .run = [this, hash = json::text(plan, "plan_hash")] { copy(hash); },
                               .kind = Question::Answer::Kind::Primary,
                               .icon = ui::Icon::Copy,
                               .focused = true}}});
}

void CollectMedia::withdraw() {
    if (running()) (void)commands_.tryRun("job.cancel", json::Value::object({{"job", job_.id()}}));
    if (root_.find(kQuestion) || root_.find("file.collect.save")) root_.closePopups();
}

}  // namespace supple::gui
