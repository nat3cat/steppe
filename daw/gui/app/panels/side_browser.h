// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The side panel's Browser tab (docs/specs/gui-side-panel.md#browser): a row of
// kinds over one page per kind. Plug-ins is the plugin browser built as a
// panel's content; Chains lists the saved FX chain presets; Files lists a
// folder's audio and MIDI files; Media lists the audio the project already
// holds. What is chosen goes on the selected tracks, or where it is dragged,
// through commands that exist (`fx.add`, `fx.chain.load`, `item.import`). An audio
// file of the last two is heard first with Play (`audition.play`).
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "panels/browser_drag.h"
#include "panels/browser_page.h"
#include "shell/ui_commands.h"
#include "supple/engine/app.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Label;
}  // namespace supple::ui

namespace supple::gui {

class FxWindow;

class SideBrowser {
  public:
    // `ui` (the selection) and the others outlive the browser.
    SideBrowser(ui::Root& root, UiCommands& commands, const views::Selection& selection,
                FxWindow& fx, BrowserDrag& drag);
    // What the Files page does with a file; set before build(). The app
    // gives File > Import's own path and the arrange view's file drop.
    // The file arrives once it is read; `ended` then hears so, or why it did not.
    struct FileHooks {
        using Ended = std::function<void(const Status&)>;
        // Add: onto the selected track or a new one, at the playhead.
        std::function<void(const std::filesystem::path&, Ended ended)> add;
        // A drag: where it may land (the part of the window to outline),
        // and the drop at the release point.
        BrowserDrag::Place where;
        std::function<void(const std::filesystem::path&, ui::Point, Ended ended)> drop;
        // A project source whose file is missing: asks for the file.
        std::function<void(model::Id source)> find;
        // The file system's roots, for a test. Unset: the drives on
        // Windows, and none elsewhere (one root, nothing to choose).
        std::function<std::vector<std::filesystem::path>()> roots;
    };
    FileHooks files;
    std::unique_ptr<ui::Node> build();  // once
    // The tab came into view or left it: in view, the kind shown reads its
    // list again (the scan cache and favourites, the chains folder).
    void setVisible(bool visible);
    // The kinds, in the row's order: "plugins", "chains", "files", "media".
    // Unknown: ignored.
    void show(const std::string& kind);
    const std::string& kind() const { return kind_; }
    void focusSearch();  // the shown kind's search field; typing searches
    // Once per pass of the loop: the Media page, while in view, lists the
    // project's media again when the project has changed; and a file played
    // from here that has ended gives its button back to Play.
    void sync();
    // When sync() has something to show although nothing happens: the place in the
    // file that plays.
    std::optional<std::chrono::steady_clock::time_point> nextDeadline() const { return next_; }

    // Play, beside Add on the Files and Media pages: the chosen audio file
    // is heard on the main master's outputs before it is added (`audition.play`); the button
    // reads Stop meanwhile, and the bar beside it shows the place and goes to
    // another. The file played from here, empty when none is.
    const std::filesystem::path& auditioned() const;
    // The engine's `audition.error` event: a file that could not be read
    // after all. Said on the page when it is the one played from here.
    void auditionFailed(const json::Value& event);
    // Missing files of the project are there again, which its sources do not show.
    void mediaLocated();
    // What the status line says while a file plays, or is still being read.
    static std::string playingText(const std::string& name, double place, double seconds,
                                   bool reading);

    // The Chains, Files and Media pages: their rows after the search.
    BrowserPage& page(std::string_view kind);
    // The Files page: the folder listed, its folders first, then the files that
    // can be imported. openFolder lists another; false and a status line when
    // it cannot.
    static bool importable(const std::filesystem::path& file);  // by extension
    const std::filesystem::path& folder() const { return folder_; }
    bool openFolder(const std::filesystem::path& folder);
    // The roots as a list of folders (Up from a root where there are
    // several: the drives on Windows). folder() is then empty.
    void openRoots();
    // The folder's path as its line last drew it: whole, or with its start
    // cut ("…/Loops/Drums") so that the last folders stay readable.
    std::string shownPath() const;

  private:
    // The file played from here and what the engine said of it.
    struct Playing {
        BrowserPage* page;
        std::string id;  // the row's
        std::filesystem::path row;
        std::filesystem::path path;  // the same, until a save moves the file
        std::uint64_t play;          // AuditionStatus::play
        std::string name;
        std::string said;  // the page's status line
    };
    void buildChains(ui::Node& pane);
    void buildFiles(ui::Node& pane);
    void buildMedia(ui::Node& pane);
    void addAudioFiles(BrowserPage& page, BrowserPage::Texts texts);
    ui::Node& shownPage();
    void reload();  // the kind in view
    void addPlugin(const std::string& plugin, const model::Id& track);
    std::string refusal(const Error& error) const;
    void loadChains();
    void loadChain(const BrowserItem& chain, const std::vector<model::Id>& tracks);
    // From the session. `whenChanged`: only when its sources or its media
    // folder are not those the list was last read from.
    void loadMedia(bool whenChanged);
    std::vector<std::filesystem::path> roots() const;
    void goUp();
    bool listFiles(const std::filesystem::path& folder);  // openFolder, with the search kept
    void play(BrowserPage& page, double start = 0);       // its chosen file
    void stopPlay();                                      // if it still plays
    void playEnded(const std::string& say);
    void showPlace(const engine::AuditionStatus& now);
    bool stillPlays(const engine::AuditionStatus& now);

    ui::Root& root_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    const views::Selection& selection_;
    FxWindow& fx_;
    BrowserDrag& drag_;
    std::string kind_ = "plugins";
    bool visible_ = false;
    ui::Node* plugins_ = nullptr;
    BrowserPage *chains_ = nullptr, *files_ = nullptr, *media_ = nullptr;
    std::optional<Playing> playing_;
    std::optional<std::chrono::steady_clock::time_point> next_;
    ui::Label* folderName_ = nullptr;
    PathLabel* folderPath_ = nullptr;
    ui::Node* up_ = nullptr;
    std::filesystem::path folder_;  // the folder listed; empty until first shown
    bool atRoots_ = false;          // the roots are listed, not a folder
    // The session the media were read from; ~0: not read yet.
    std::uint64_t mediaVersion_ = ~std::uint64_t{0}, mediaGeneration_ = ~std::uint64_t{0};
    // Its sources (they share storage with the session's until an edit
    // changes them) and the folder their relative paths were resolved in.
    model::IdMap<model::MediaSource> mediaSeen_;
    std::filesystem::path mediaDir_;
};

}  // namespace supple::gui
