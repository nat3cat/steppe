// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/locate_media.h"

#include <utility>
#include <vector>

#include "shell/quantities.h"
#include "shell/question.h"
#include "supple/json/get.h"
#include "supple/ui/root.h"

namespace supple::gui {
namespace {

namespace fs = std::filesystem;

constexpr const char* kCommand = "project.media.locate";
constexpr const char* kWhat = "Find missing audio";
constexpr const char* kQuestion = "file.locate";
constexpr const char* kSaveFirst = "file.locate.save";
constexpr std::size_t kListed = 40;

std::string files(std::size_t n) { return counted(n, "audio file", "audio files"); }

// The rows the search left without a file it may use.
struct Left {
    std::vector<std::string> missing, other;  // the paths the project has
};
Left leftOf(const json::Value& result, bool otherUsed) {
    Left out;
    for (const json::Value& row : json::items(result, "rows")) {
        const std::string status = json::text(row, "status");
        if (status == "missing") out.missing.push_back(json::text(row, "path"));
        if (status == "other_content" && !otherUsed) out.other.push_back(json::text(row, "path"));
    }
    return out;
}

}  // namespace

bool LocateMedia::sameProject() const { return commands_.app().projectGeneration() == generation_; }

// "kick.wav, in /home/me/Samples": its name first, which is what one looks for.
std::string LocateMedia::expected(const std::string& path) const {
    const fs::path named(path);
    const fs::path folder =
        named.is_absolute() ? named.parent_path()
                            : (commands_.app().mediaDir() / named).lexically_normal().parent_path();
    return named.filename().string() + ", in " + folder.string();
}

void LocateMedia::open() {
    if (running()) return;
    const auto found = commands_.run(kCommand, json::Value::object(), kWhat);
    if (!found) return;
    const std::vector<std::string> missing = leftOf(*found, false).missing;
    if (missing.empty())
        return openMessage(root_, kQuestion, ui::Icon::Check, "No audio file is missing",
                           "Every audio file of the project is where the project names it.");
    std::string text = "What plays them is silent. Expected were:";
    for (std::size_t i = 0; i < missing.size() && i < kListed; ++i)
        text += "\n" + expected(missing[i]);
    if (missing.size() > kListed)
        text += "\nand " + std::to_string(missing.size() - kListed) + " more";
    openQuestion(root_, {.id = kQuestion,
                         .icon = ui::Icon::Search,
                         .title = files(missing.size()) + (missing.size() == 1 ? " is" : " are") +
                                  " missing",
                         .text = std::move(text),
                         .width = 540,
                         .limit = 280,
                         .answers = {{.id = "file.locate.close", .label = "Close"},
                                     {.id = "file.locate.folder",
                                      .label = "Look in a folder…",
                                      .run = [this] { chooseFolder(); },
                                      .kind = Question::Answer::Kind::Primary,
                                      .icon = ui::Icon::Folder,
                                      .focused = true}}});
}

void LocateMedia::withFolder(std::function<void()> then) {
    if (!commands_.app().projectPath().empty()) return then();
    openQuestion(root_, {.id = kSaveFirst,
                         .icon = ui::Icon::Folder,
                         .title = "Save the project first",
                         .text = "What is found is kept in the project's own folder, and this "
                                 "project has none yet.",
                         .answers = {{.id = "file.locate.save.cancel", .label = "Cancel"},
                                     {.id = "file.locate.save.ok",
                                      .label = "Save as…",
                                      .run = [this, then] { asks_.save(then); },
                                      .kind = Question::Answer::Kind::Primary,
                                      .icon = ui::Icon::Save,
                                      .focused = true}}});
}

void LocateMedia::chooseFolder() {
    if (running()) return;
    withFolder([this] {
        std::error_code ec;
        const fs::path start = fs::is_directory(search_.where, ec)
                                   ? search_.where
                                   : commands_.app().projectPath().parent_path();
        asks_.folder(start, [this](fs::path folder) { look({std::move(folder), {}, false}); });
    });
}

void LocateMedia::chooseFile(model::Id source) { chooseFile(source, noteIds(commands_.app())); }

void LocateMedia::chooseFile(model::Id source, views::Selection::Renamed now) {
    if (running()) return;
    withFolder([this, source, now = std::move(now)] {
        asks_.file(commands_.app().projectPath().parent_path(), [this, source, now](fs::path file) {
            look({std::move(file), source, false, now});
        });
    });
}

void LocateMedia::look(Search search) {
    if (running()) return;
    const auto source = search.source ? search.now(*search.source) : std::nullopt;
    if (search.source && !source) return sayNotHere(commands_);
    search_ = std::move(search);
    fraction_ = 0;
    generation_ = commands_.app().projectGeneration();
    auto args = json::Value::object({{"path", search_.where.string()}});
    if (source) args["source"] = source->str();
    if (search_.other) args["other_content"] = true;
    if (auto started = job_.start(kCommand, std::move(args)); !started)
        commands_.notices().error(started.error(), kWhat);
}

void LocateMedia::cancel() {
    if (running())
        (void)commands_.run("job.cancel", json::Value::object({{"job", job_.id()}}), kWhat);
}

std::string LocateMedia::underway() const {
    if (!running()) return {};
    return "Looking for missing audio… " + std::to_string(static_cast<int>(100 * fraction_)) + "%";
}

void LocateMedia::poll() {
    if (!running()) return;
    using State = CommandJob::Progress::State;
    const CommandJob::Progress progress = job_.poll();
    switch (progress.state) {
        case State::Running:
            fraction_ = progress.fraction.value_or(fraction_);
            return;
        case State::Cancelled:
            commands_.notices().say("The search for missing audio was cancelled");
            return;
        case State::Failed:
            commands_.notices().error(*progress.error, kWhat);
            return;
        case State::Done:
            break;
    }
    if (sameProject()) ended(progress.result);
}

void LocateMedia::ended(const json::Value& result) {
    const Left left = leftOf(result, search_.other);
    const std::size_t rows = json::items(result, "rows").size();
    const std::size_t found = rows - left.missing.size() - left.other.size();
    if (found > 0)
        commands_.notices().say(
            "Found " + files(found) + ", which " + (found == 1 ? "plays" : "play") + " again." +
            (json::flag(result, "unsaved") ? " Save the project to keep where." : ""));
    if (left.missing.empty() && left.other.empty()) return;

    using Answer = Question::Answer;
    std::string text;
    std::vector<Answer> answers = {{.id = "file.locate.close", .label = "Close"}};
    const auto list = [&](const std::vector<std::string>& paths) {
        for (std::size_t i = 0; i < paths.size() && i < kListed; ++i)
            text += "\n" + fs::path(paths[i]).filename().string();
        if (paths.size() > kListed)
            text += "\nand " + std::to_string(paths.size() - kListed) + " more";
    };
    if (!left.other.empty()) {
        if (search_.source)
            text += search_.where.filename().string() + " holds other audio than the missing";
        else
            text += left.other.size() == 1
                        ? "A file with this name was found, but it holds other audio:"
                        : "Files with these names were found, but they hold other audio:";
        list(left.other);
        text +=
            "\nTrims, fades and warp markers were made for the audio that is missing, and "
            "would lie on the new one.";
        answers.push_back({.id = "file.locate.use",
                           .label = left.other.size() == 1 ? "Use it anyway" : "Use them anyway",
                           .run = [this] {
                               Search again = search_;
                               again.other = true;
                               if (sameProject()) look(std::move(again));
                           }});
    }
    if (!left.missing.empty()) {
        const std::string where = search_.where.filename().string();
        text += std::string(text.empty() ? "" : "\n\n") +
                (search_.source ? where + " cannot be read as audio, and is not used for"
                                : "Not in " + where + ":");
        list(left.missing);
    }
    answers.push_back({.id = "file.locate.folder",
                       .label = search_.source ? "Another file…" : "Look in another folder…",
                       .run =
                           [this] {
                               if (!sameProject()) return;
                               search_.source ? chooseFile(*search_.source, search_.now)
                                              : chooseFolder();
                           },
                       .kind = Answer::Kind::Primary,
                       .icon = ui::Icon::Folder});
    const std::size_t still = left.missing.size() + left.other.size();
    openQuestion(root_, {.id = kQuestion,
                         .icon = ui::Icon::Warning,
                         .title = files(still) + (still == 1 ? " is" : " are") + " still missing",
                         .text = std::move(text),
                         .width = 540,
                         .limit = 280,
                         .answers = std::move(answers)});
}

void LocateMedia::withdraw() {
    if (running()) (void)commands_.tryRun("job.cancel", json::Value::object({{"job", job_.id()}}));
    search_ = {};
    if (root_.find(kQuestion) || root_.find(kSaveFirst)) root_.closePopups();
}

}  // namespace supple::gui
