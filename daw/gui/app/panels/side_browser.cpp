// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/side_browser.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <system_error>
#include <utility>

#include "plugins/fx_window.h"
#include "plugins/plugin_browser.h"
#include "supple/base/paths.h"
#include "supple/engine/importable.h"
#include "supple/json/get.h"
#include "supple/ui/canvas.h"
#include "supple/ui/text_field.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"

namespace supple::gui {

namespace {

namespace fs = std::filesystem;

struct Kind {
    const char* id;
    const char* title;
};
constexpr std::array<Kind, 4> kKinds{
    {{"plugins", "Plug-ins"}, {"chains", "Chains"}, {"files", "Files"}, {"media", "Media"}}};

// By name without regard to case.
bool before(const BrowserItem& a, const BrowserItem& b) {
    auto lower = [](const std::string& s) {
        std::string out(s);
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string x = lower(a.name), y = lower(b.name);
    return x != y ? x < y : a.name != b.name ? a.name < b.name : a.id < b.id;
}

BrowserItem folderItem(const fs::path& path, std::string name) {
    return {.name = std::move(name),
            .detail = "folder",
            .path = path,
            .icon = ui::Icon::Folder,
            .folder = true};
}

// The folders in `folder`, then the files that can be imported; hidden ones
// are left out.
std::vector<BrowserItem> listFolder(const fs::path& folder, std::error_code& failed) {
    std::vector<BrowserItem> out;
    fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, failed);
    if (failed) return out;
    std::error_code ec;
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;  // what was read so far is shown
        const fs::path path = it->path();
        const std::string name = path.filename().string();
        if (name.empty() || name.front() == '.') continue;
        std::error_code type;
        if (it->is_directory(type) && !type) {
            out.push_back(folderItem(path, name));
        } else if (const auto* kind = engine::importType(path);
                   kind && it->is_regular_file(type) && !type) {
            out.push_back({.name = name,
                           .detail = std::string(kind->name),
                           .path = path,
                           .icon = kind->midi ? ui::Icon::Midi : ui::Icon::Audio,
                           // A MIDI file has no instrument here to play it.
                           .playable = !kind->midi});
        }
    }
    std::sort(out.begin(), out.end(), [](const BrowserItem& a, const BrowserItem& b) {
        return a.folder != b.folder ? a.folder : before(a, b);
    });
    return out;
}

// Protect at least one full result row on short screens. The four
// catalogues use the same insets, search, list and footer rhythm.
class BrowserPane final : public ui::Node {
  public:
    BrowserPane() : Node("side.browser") { layout.dir = ui::Layout::Dir::Column; }
    void arrange(const ui::Canvas& c, const ui::Rect& b) override {
        const bool compact = b.h < 302;
        for (const auto& section : children()) {
            if (section.get() == children().front().get()) {
                section->layout.padding = {12, compact ? 3.f : 10.f, 12, 0};
            } else {
                section->layout.padding = ui::Insets::xy(12, compact ? 3.f : 12.f);
                section->layout.gap = compact ? 2.f : 8.f;
            }
        }
        Node::arrange(c, b);
    }
};

// The kinds side by side: the one shown is raised. A click picks one; with
// the focus, Left and Right do.
class Kinds : public ui::Node {
  public:
    Kinds(std::string id, const std::string& shown, std::function<void(const std::string&)> pick)
        : Node(std::move(id), ui::Role::Tab), shown_(shown), pick_(std::move(pick)) {
        interactive = true;
        focusable = true;
        layout.height = ui::SizeRule::fixed(32);
    }
    std::string valueText() const override {
        for (const Kind& k : kKinds)
            if (shown_ == k.id) return k.title;
        return {};
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        c.fillRound(bounds(), t.radius("s"), t.color("ground"));
        if (focused()) c.strokeRound(bounds(), t.radius("s"), t.color("focus"));
        for (std::size_t i = 0; i < kKinds.size(); ++i) {
            const auto r = part(i);
            const bool on = shown_ == kKinds[i].id;
            if (on) {
                c.fillRound(r.inset(2), t.radius("s"), t.color("raised"));
                c.strokeRound(r.inset(2), t.radius("s"), t.color("key-edge"));
            }
            c.text(r, kKinds[i].title, on ? ui::Font::UiBold : ui::Font::Ui,
                   t.type(r.w < 60 ? "caption" : "small"), t.color(on ? "ink" : "ink-quiet"),
                   ui::kCenter | ui::kMiddle);
        }
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1)
            return e.type != ui::PointerEvent::Type::Move;
        for (std::size_t i = 0; i < kKinds.size(); ++i)
            if (part(i).contains(e.pos)) pick_(kKinds[i].id);
        return true;
    }
    bool onKey(const ui::KeyEvent& e) override {
        if (e.key != SDLK_LEFT && e.key != SDLK_RIGHT) return false;
        std::size_t at = 0;
        for (std::size_t i = 0; i < kKinds.size(); ++i)
            if (shown_ == kKinds[i].id) at = i;
        if (e.key == SDLK_LEFT && at > 0) pick_(kKinds[at - 1].id);
        if (e.key == SDLK_RIGHT && at + 1 < kKinds.size()) pick_(kKinds[at + 1].id);
        return true;
    }

  private:
    ui::Rect part(std::size_t i) const {
        const ui::Rect b = bounds();
        const float w = b.w / static_cast<float>(kKinds.size());
        return {b.x + w * static_cast<float>(i), b.y, w, b.h};
    }
    const std::string& shown_;
    std::function<void(const std::string&)> pick_;
};

// A length as the Media page says it.
std::string lengthText(double seconds) { return PlaceBar::time(seconds + 0.5); }

}  // namespace

SideBrowser::SideBrowser(ui::Root& root, UiCommands& commands, const views::Selection& selection,
                         FxWindow& fx, BrowserDrag& drag)
    : root_(root),
      commands_(commands),
      app_(commands.app()),
      selection_(selection),
      fx_(fx),
      drag_(drag) {}

std::unique_ptr<ui::Node> SideBrowser::build() {
    auto pane = std::make_unique<BrowserPane>();
    auto& top = pane->emplace<ui::Node>("side.browser.top");
    top.layout.dir = ui::Layout::Dir::Column;
    top.layout.height = ui::SizeRule::content();
    top.emplace<Kinds>("side.browser.kinds", kind_,
                       [this](const std::string& kind) { show(kind); });
    // Over the Browser itself a dragged row is at home, not refused.
    drag_.home = [this] {
        const ui::Node* browser = root_.find("side.browser");
        return browser ? browser->bounds() : ui::Rect{};
    };
    plugins_ = &pane->add(
        fx_.buildSideBrowser(selection_, [this](const std::string& plugin, const std::string& name,
                                                ui::DragPhase phase, ui::Point at) {
            drag_.toTrack(name.empty() ? plugin : name, phase, at,
                          [&](const model::Id& track) { addPlugin(plugin, track); });
        }));
    buildChains(*pane);
    buildFiles(*pane);
    buildMedia(*pane);
    for (ui::Node* page : {chains_, files_, media_}) page->visible = false;
    return pane;
}

// What a page's own line says of a refusal: names, no ids.
std::string SideBrowser::refusal(const Error& error) const {
    return views::objectNames(app_.head(), error.message);
}

void SideBrowser::addPlugin(const std::string& plugin, const model::Id& track) {
    auto args = json::Value::object({{"track", track.str()}, {"plugin", plugin}});
    const auto added = commands_.tryRun("fx.add", std::move(args));
    fx_.sideBrowser().setStatus(added ? "Added to " + model::trackLabel(app_.head(), track)
                                      : refusal(added.error()));
}

void SideBrowser::buildChains(ui::Node& pane) {
    chains_ = &pane.emplace<BrowserPage>("side.browser.chains");
    chains_->onAdd = [this](const BrowserItem& chain) {
        loadChain(chain, selection_.tracksIn(app_.head()));
    };
    chains_->onDrag = [this](const BrowserItem& chain, ui::DragPhase phase, ui::Point at) {
        drag_.toTrack(chain.name, phase, at,
                      [&](const model::Id& track) { loadChain(chain, {track}); });
    };
    chains_->addResults({.search = "Search chains…",
                         // Nothing saved yet: say where chains come from, in the list's place.
                         .none = {ui::Icon::Effects, "No saved chains yet",
                                  "Choose Save chain… in a track’s FX window to keep a copy here."},
                         .noMatch = {ui::Icon::Search, "No chain matches.", ""}});
}

void SideBrowser::buildFiles(ui::Node& pane) {
    files_ = &pane.emplace<BrowserPage>("side.browser.files");
    // The folder listed, and the way to the one above it.
    auto& where = files_->emplace<ui::Node>("side.browser.files.where");
    where.layout.dir = ui::Layout::Dir::Row;
    where.layout.height = ui::SizeRule::fixed(24);
    where.layout.gap = 6;
    where.layout.align = ui::Layout::Align::Center;
    auto& up = where.emplace<ui::Button>("side.browser.files.up", "Up", [this] { goUp(); });
    up.quiet = true;
    up.icon = ui::Icon::Up;
    up_ = &up;
    folderName_ =
        &where.emplace<ui::Label>("side.browser.files.folder", "", ui::Font::UiBold, "small");
    folderName_->layout.width = ui::SizeRule::fraction();
    addAudioFiles(*files_,
                  {.search = "Search this folder…",
                   .none = {ui::Icon::Folder, "No folders and no audio or MIDI files here.", ""},
                   .noMatch = {ui::Icon::Search, "Nothing here matches.", ""},
                   .plays = true});
    folderPath_ = &files_->emplace<PathLabel>("side.browser.files.path");
    folderPath_->layout.height = ui::SizeRule::fixed(16);
}

void SideBrowser::buildMedia(ui::Node& pane) {
    media_ = &pane.emplace<BrowserPage>("side.browser.media");
    media_->onFind = [this](const BrowserItem& source) {
        if (const auto id = model::Id::parse(source.id); id && files.find) files.find(*id);
    };
    addAudioFiles(*media_, {.search = "Search media…",
                            .none = {ui::Icon::Audio, "No project audio yet",
                                     "Record audio or import a file to see it here."},
                            .noMatch = {ui::Icon::Search, "No matching media", "Try another name."},
                            .plays = true});
}

// What the Files and Media pages do with a row. `item.import` knows the bytes and
// uses the source the project has: for one of its own nothing is copied.
void SideBrowser::addAudioFiles(BrowserPage& page, BrowserPage::Texts texts) {
    auto place = [this, &page](const BrowserItem& file,
                               const std::function<void(FileHooks::Ended)>& add) {
        stopPlay();  // it is added: no longer only heard
        page.setStatus("Adding " + file.name + "…");
        add([this, &page, name = file.name](const Status& added) {
            page.setStatus(added ? "Added " + name : refusal(added.error()));
            root_.damageAll();
        });
    };
    page.onAdd = [this, place](const BrowserItem& file) {
        if (file.folder)
            openFolder(file.path);
        else if (files.add)
            place(file, [&](auto ended) { files.add(file.path, std::move(ended)); });
    };
    page.onDrag = [this, place](const BrowserItem& file, ui::DragPhase phase, ui::Point at) {
        drag_.toPlace(file.name, phase, at, files.where, [&](ui::Point released) {
            if (files.drop)
                place(file, [&](auto ended) { files.drop(file.path, released, std::move(ended)); });
        });
    };
    page.onPlay = [this, &page] { playing_ ? stopPlay() : play(page); };
    page.onPlace = [this, &page](double seconds) { play(page, seconds); };
    page.onChosen = [this, &page] {  // another row: what plays stops
        const BrowserItem* chosen = page.chosen();
        if (!playing_ || playing_->page != &page) return;
        // A source whose file is elsewhere since a save is the same row.
        if (!chosen || chosen->id != playing_->id ||
            (chosen->id.empty() && chosen->path != playing_->row))
            stopPlay();
    };
    page.addResults(std::move(texts));
}

BrowserPage& SideBrowser::page(std::string_view kind) {
    return kind == "chains" ? *chains_ : kind == "files" ? *files_ : *media_;
}

ui::Node& SideBrowser::shownPage() { return kind_ == "plugins" ? *plugins_ : page(kind_); }

void SideBrowser::show(const std::string& kind) {
    const bool known = std::ranges::any_of(kKinds, [&](const Kind& k) { return kind == k.id; });
    if (!known || kind == kind_ || !plugins_) return;
    stopPlay();
    ui::Node& leaving = shownPage();
    root_.releaseWithin(&leaving);  // it gives up the keyboard
    leaving.visible = false;
    kind_ = kind;
    shownPage().visible = true;
    if (visible_) reload();
    root_.relayout();
    root_.damageAll();
}

void SideBrowser::setVisible(bool visible) {
    visible_ = visible;
    if (visible)
        reload();
    else
        stopPlay();  // out of view: nothing goes on playing unseen
}

void SideBrowser::focusSearch() {
    if (kind_ == "plugins")
        fx_.sideBrowser().focusSearch();
    else
        root_.focus(&page(kind_).search());
}

void SideBrowser::reload() {
    if (kind_ == "plugins") {
        fx_.sideBrowser().reload();
    } else if (kind_ == "chains") {
        loadChains();
    } else if (kind_ == "media") {
        loadMedia(false);  // in view again: the files are looked for too
    } else if (atRoots_) {
        openRoots();
    } else {
        // The first time: the project's folder, or the home folder for a
        // project not saved yet. After that, wherever the user went; a
        // folder that has gone falls back the same way.
        std::error_code ec;
        if (folder_.empty() || !fs::is_directory(folder_, ec)) {
            const fs::path project = app_.projectPath();
            folder_ = project.has_parent_path() ? project.parent_path() : paths::home();
        }
        listFiles(folder_);  // a reload keeps what was typed
    }
}

// --- Chains

void SideBrowser::loadChains() {
    std::vector<BrowserItem> found;
    if (const auto listed = commands_.tryRun("fx.chain.list"); !listed) {
        chains_->setStatus(listed.error().message);
    } else {
        for (const json::Value& c : json::items(*listed, "chains")) {
            const auto effects = json::integer(c, "effects");
            if (const std::string path = json::text(c, "path"); !path.empty())
                found.push_back(
                    {.name = json::text(c, "name"),
                     .detail = effects == 1 ? "1 effect" : std::to_string(effects) + " effects",
                     .path = path,
                     .icon = ui::Icon::Effects});
        }
    }
    chains_->setItems(std::move(found));
}

void SideBrowser::loadChain(const BrowserItem& chain, const std::vector<model::Id>& tracks) {
    if (tracks.empty()) return chains_->setStatus("Select a track first");
    // Several tracks: all of them or none, as one undo step.
    const Status loaded = commands_.tryTransact("Load chain", [&]() -> Status {
        for (const model::Id& track : tracks)
            SUPPLE_TRY(commands_.tryRun(
                "fx.chain.load",
                json::Value::object({{"track", track.str()}, {"path", chain.path.string()}})));
        return {};
    });
    chains_->setStatus(!loaded ? refusal(loaded.error())
                       : tracks.size() == 1
                           ? "Loaded onto " + model::trackLabel(app_.head(), tracks.front())
                           : "Loaded onto " + std::to_string(tracks.size()) + " tracks");
}

// --- Files

bool SideBrowser::importable(const fs::path& file) { return engine::importType(file) != nullptr; }

std::vector<fs::path> SideBrowser::roots() const {
    if (files.roots) return files.roots();
    std::vector<fs::path> out;
#if defined(_WIN32)
    // The drives there are, without touching any of them.
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (drives & (DWORD{1} << i))
            out.emplace_back(std::string(1, static_cast<char>('A' + i)) + ":\\");
#endif
    return out;
}

void SideBrowser::goUp() {
    if (atRoots_) return;
    if (folder_.has_parent_path() && folder_.parent_path() != folder_)
        openFolder(folder_.parent_path());
    else if (roots().size() > 1)
        openRoots();
}

void SideBrowser::openRoots() {
    std::vector<BrowserItem> found;
    for (const fs::path& root : roots()) found.push_back(folderItem(root, root.string()));
    atRoots_ = true;
    folder_.clear();
    folderName_->setText("Computer");
    folderPath_->setText("");
    up_->enabled = false;
    files_->setStatus({});
    files_->clearSearch();
    files_->setItems(std::move(found));
}

bool SideBrowser::openFolder(const fs::path& folder) {
    const std::string typed = files_->search().text();
    files_->clearSearch();
    if (listFiles(folder)) return true;
    files_->search().setText(typed);
    return false;
}

bool SideBrowser::listFiles(const fs::path& folder) {
    std::error_code failed;
    std::vector<BrowserItem> found = listFolder(folder, failed);
    if (failed) {
        files_->setStatus("Cannot open " + folder.filename().string() + ": " + failed.message());
        return false;
    }
    folder_ = folder;
    atRoots_ = false;
    // A root has no name of its own: its path stands for it.
    const std::string name = folder_.filename().string();
    folderName_->setText(name.empty() ? folder_.string() : name);
    folderPath_->setText(folder_.string());
    up_->enabled =
        (folder_.has_parent_path() && folder_.parent_path() != folder_) || roots().size() > 1;
    files_->setStatus({});
    files_->setItems(std::move(found));
    return true;
}

std::string SideBrowser::shownPath() const {
    return folderPath_ ? folderPath_->shown() : std::string();
}

// --- Media

// The session's audio sources, by file name without regard to case. A list
// that comes out as it was is left alone, so an edit elsewhere in the
// project does not take the chosen row away.
// `whenChanged` (the loop's pass): an edit that left the project's sources
// and its media folder as they were has nothing new to list, and the files
// are not looked for on disk again; most edits are of that kind, a fader's
// drag makes many of them, and a look is a file system call for each source.
void SideBrowser::loadMedia(bool whenChanged) {
    const model::Session& s = app_.head();
    const bool sameProject = app_.projectGeneration() == mediaGeneration_;
    const fs::path dir = app_.mediaDir();
    mediaVersion_ = s.version;
    mediaGeneration_ = app_.projectGeneration();
    if (whenChanged && sameProject && s.media.sameStorage(mediaSeen_) && dir == mediaDir_) return;
    mediaSeen_ = s.media;
    mediaDir_ = dir;
    std::vector<BrowserItem> found;
    for (const auto& e : s.media) {
        fs::path path(e.value->path);
        if (path.is_relative()) path = dir / path;
        std::string detail = e.value->format;
        for (char& c : detail) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        std::error_code ec;
        const bool missing = !fs::exists(path, ec);
        if (missing)
            detail = "missing";
        else if (e.value->sampleRate > 0)
            detail += (detail.empty() ? "" : " \u00b7 ") +
                      lengthText(static_cast<double>(e.value->frames) / e.value->sampleRate);
        found.push_back({.name = path.filename().string(),
                         .detail = std::move(detail),
                         .path = path,
                         .playable = !missing,
                         .id = e.id.str(),
                         .missing = missing});
    }
    std::ranges::sort(found, before);
    if (found == media_->items()) return;
    // Another project's source with the same id is another file, and is not chosen.
    media_->setItems(std::move(found), sameProject);
}

void SideBrowser::mediaLocated() {
    mediaVersion_ = ~std::uint64_t{0};  // read again now, or once it is in view
    if (visible_ && kind_ == "media") loadMedia(false);
}

// --- Play: hearing a file before it is added (ADR-0094)

std::string SideBrowser::playingText(const std::string& name, double place, double seconds,
                                     bool reading) {
    // Its start is read before it sounds.
    if (reading) return "Reading " + name + "\u2026";
    const std::string text = "Playing " + name;
    if (seconds < 1) return text;  // over before a time can be read
    return text + " \u00b7 " + PlaceBar::time(place) + " of " + lengthText(seconds);
}

void SideBrowser::showPlace(const engine::AuditionStatus& now) {
    playing_->page->setPlace(now.position, now.seconds);
    next_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
    // (A drag's place, while there is one. On the way to another place it plays.)
    std::string say = playingText(playing_->name, playing_->page->place(), now.seconds,
                                  now.decoding && now.position == 0);
    if (say == playing_->said) return;
    // What was said since it began to play stays.
    if (playing_->said.empty() || playing_->page->status() == playing_->said)
        playing_->page->setStatus(say);
    playing_->said = std::move(say);
}

void SideBrowser::play(BrowserPage& page, double start) {
    const BrowserItem* file = page.chosen();
    if (!file || !file->playable) return;
    const auto played = commands_.tryRun(
        "audition.play", json::Value::object({{"path", file->path.string()}, {"start", start}}));
    if (!played) return page.setStatus(played.error().message);
    const engine::AuditionStatus now = app_.audition().status();
    playing_ = Playing{&page, file->id, file->path, file->path, now.play, file->name, {}};
    page.setPlaying(true);
    showPlace(now);
}

// What was played from here, wherever a save has put its file since; or the same
// file, started again by someone else.
bool SideBrowser::stillPlays(const engine::AuditionStatus& now) {
    if (!now.playing) return false;
    if (now.play == playing_->play) playing_->path = now.path;
    return fs::path(now.path) == playing_->path;
}

void SideBrowser::stopPlay() {
    if (!playing_) return;
    // Only what was played from here: another file an agent has since
    // started is not this page's to stop.
    if (stillPlays(app_.audition().status())) (void)commands_.tryRun("audition.stop");
    playEnded({});
}

void SideBrowser::playEnded(const std::string& say) {
    if (!playing_) return;
    const Playing was = *std::exchange(playing_, std::nullopt);
    next_.reset();
    was.page->setPlaying(false);
    was.page->setPlace(0, 0);
    // The line stops saying it plays; what was said since (Added…) stays.
    if (was.page->status() == was.said) was.page->setStatus(say);
    root_.damageAll();
}

const fs::path& SideBrowser::auditioned() const {
    static const fs::path none;
    return playing_ ? playing_->path : none;
}

void SideBrowser::auditionFailed(const json::Value& event) {
    if (playing_ && fs::path(json::text(event, "path")) == playing_->path)
        playEnded(json::text(event, "message"));
}

void SideBrowser::sync() {
    // A save that puts the media somewhere else makes no new version.
    if (visible_ && kind_ == "media" &&
        (app_.head().version != mediaVersion_ || app_.projectGeneration() != mediaGeneration_ ||
         app_.mediaDir() != mediaDir_))
        loadMedia(true);
    if (playing_) {
        // It ended, was stopped or replaced from elsewhere (an agent's
        // audition.play, the engine stopping, another project): Play again.
        const engine::AuditionStatus now = app_.audition().status();
        if (stillPlays(now))
            showPlace(now);
        else
            playEnded({});
    }
}

}  // namespace supple::gui
