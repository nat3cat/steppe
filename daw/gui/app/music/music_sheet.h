// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/json/value.h>
#include <supple/ui/widgets.h>
#include <cstdint>
#include <string>
#include "music/music_jobs.h"

namespace supple::ui {
class List;
}

namespace supple::gui {
class MusicEditor;

// A list page of the Music window, in place of the draft's. It reads the song
// as it stands, the engine checks what is ticked, and one job applies it. No
// draft, check or audition is shared with the draft's page.
//
// Everything on the page belongs to one version of the song. When that moves
// the page is stale and only reading it again helps.
class MusicSheet {
  public:
    virtual ~MusicSheet() = default;
    MusicSheet(const MusicSheet&) = delete;
    MusicSheet& operator=(const MusicSheet&) = delete;

    bool visible() const;
    // The job that applies the selection is running. The page stays until it
    // ends, and nothing else is written meanwhile.
    bool writing() const;
    std::string jobId() const { return jobs_.id(); }
    void showEditor();
    void back();
    virtual bool key(const ui::KeyEvent& event) = 0;
    // The panel closed and its widget tree is gone. A write goes on.
    void closed();

  protected:
    explicit MusicSheet(MusicEditor& editor);
    struct Work {
        bool write = false;
    };
    using Jobs = MusicJobs<Work>;

    struct Frame {
        ui::Node& page;
        ui::Node& header;
        ui::Node& body;
    };
    // The page with its header bar and list area, named id + ".page" and so on.
    // Each page adds its own bar of actions below.
    Frame frame(ui::Node& pages, ui::Node& draft, const std::string& id);
    // Opens the window on this page, with focus on its list. False when a
    // write owns the window, or it would not open.
    bool enter();
    // "Back to draft", or "Close" when there is no draft to go back to.
    const char* backText() const;

    // Takes the song as it stands for what the page is about to read.
    void pin();
    bool sameSong() const;
    virtual bool current() const;
    bool stale() const { return stale_; }
    void setStale(bool stale) { stale_ = stale; }
    std::uint64_t version() const { return version_; }

    Status start(const char* command, json::Value args, bool write);
    bool running() const { return jobs_.running(); }
    // Forgets the last check and the one running. A write goes on.
    void stopChecking();
    // Asks a write to stop. What it had already done still arrives.
    void cancel();
    void poll();

    virtual void display() = 0;
    virtual void finished(const Jobs::Finished& job) = 0;
    virtual void forgetCheck() = 0;
    virtual void forgetRows() = 0;
    virtual void forgetWidgets() = 0;

    // Set as the page is built, null while the panel is closed.
    ui::List* list_ = nullptr;
    ui::Label* notice_ = nullptr;  // also tells how far a running job has come

    MusicEditor& editor_;
    std::uint64_t project_ = 0, version_ = 0;
    std::string branch_;

  private:
    Jobs jobs_;
    ui::Node *page_ = nullptr, *draft_ = nullptr;
    bool stale_ = false;
};
}  // namespace supple::gui
