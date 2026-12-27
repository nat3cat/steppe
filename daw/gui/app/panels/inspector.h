// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The inspector (docs/specs/gui-side-panel.md#inspector): the side panel's tab
// that says what is selected. It reads the selection and the session each pass
// and executes nothing by itself.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "shell/app_actions.h"
#include "supple/engine/app.h"
#include "supple/ui/canvas.h"
#include "supple/ui/node.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"

namespace supple::ui {
class Label;
class ScrollView;
class TextBlock;
}  // namespace supple::ui

namespace supple::gui {

// What the inspector's header says about a selection: a title, a line under
// it, and the colour the thing is drawn in elsewhere (an item's or a track's;
// none for several things or nothing).
struct InspectorSubject {
    enum class Kind { Nothing, Item, Items, Track, Tracks, Clip } kind = Kind::Nothing;
    std::string title, detail;
    std::optional<ui::Color> color;
    std::vector<model::Id> ids;  // the items (Item, Items), tracks (Track, Tracks) or clip
};
// Launcher clips win when they were selected last (one clip has its fields,
// several only a count), then tracks when they were, else items; ids the
// session no longer holds are left out.
InspectorSubject inspectorSubject(const model::Session& session, const views::Selection& selection,
                                  const ui::Theme& theme);

class InspectorPage;

class Inspector {
  public:
    Inspector(ui::Root& root, AppActions& actions);
    ~Inspector();
    std::unique_ptr<ui::Node> build();
    void setVisible(bool visible);  // the side panel tells it; it reads nothing while hidden
    void sync();                    // every loop pass
    // The app sets it: moves an item to a beat with what goes along (ItemGestures::placeItem).
    std::function<Status(model::Id item, double beat)> placeItem;

  private:
    InspectorPage* pageOf(InspectorSubject::Kind kind) const;  // null for nothing

    ui::Root& root_;
    AppActions& actions_;
    engine::EngineApp& app_;
    const views::Selection& selection_;
    std::unique_ptr<InspectorPage> items_, clip_, tracks_;
    InspectorSubject shown_;
    std::shared_ptr<void> follows_;
    ui::Node* panel_ = nullptr;
    ui::Node* swatch_ = nullptr;
    ui::Label* title_ = nullptr;
    ui::TextBlock* detail_ = nullptr;
    ui::ScrollView* fields_ = nullptr;
    bool visible_ = false;
    // What `shown_` was read from.
    std::uint64_t version_ = ~std::uint64_t{0}, generation_ = ~std::uint64_t{0};
    std::uint64_t selected_ = ~std::uint64_t{0};  // Selection::revision()
    ui::Design design_ = ui::Design::Slate;
};

}  // namespace supple::gui
