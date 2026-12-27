// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the inspector's pages share: rows of a label and a control, each knowing
// what it sets on the things shown.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "plugins/plugin_scales.h"
#include "shell/app_actions.h"
#include "shell/noted_ids.h"
#include "supple/ui/forms.h"
#include "supple/ui/node.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui {

// Repeated form sections carry a caption and a fine rule. The rule shrinks
// first when the inspector is at its minimum width.
class InspectorSection : public ui::Label {
  public:
    InspectorSection(std::string id, std::string name);
    void paint(ui::Canvas& c) override;
};

// The track colours as swatches, then "none": a click picks one. The colour
// all of them have is ringed; several colours ring none. Tab reaches it; Left
// and Right move, Enter or Space picks.
class InspectorColors : public ui::Node {
  public:
    explicit InspectorColors(std::string id);
    std::function<void(const std::string&)> pick;
    void show(std::optional<std::string> color);  // "" is none; nothing is mixed
    std::size_t cursor() const { return cursor_; }
    void onFocus(bool focused) override;
    bool onKey(const ui::KeyEvent& e) override;
    bool onPointer(const ui::PointerEvent& e) override;
    void paint(ui::Canvas& c) override;
    std::string valueText() const override;

  private:
    std::optional<std::string> current_;
    std::size_t cursor_ = 0;
};

// The value every one of `things` has, or nothing when they differ.
template <class T, class F>
auto common(const std::vector<const T*>& things, F get)
    -> std::optional<decltype(get(*things[0]))> {
    std::optional<decltype(get(*things[0]))> value;
    for (const T* thing : things) {
        auto one = get(*thing);
        if (value && !(*value == one)) return std::nullopt;
        value = std::move(one);
    }
    return value;
}

// A page's fields for the items, the clip or the tracks that are selected. A
// field applies when it is left or Enter is pressed; Escape puts back what it
// showed. Several things that differ read "mixed".
class InspectorPage {
  public:
    // `name`: "item", "clip" or "track"; the box is "inspector.<name>".
    InspectorPage(ui::Root& root, AppActions& actions, std::string name);
    virtual ~InspectorPage() = default;
    InspectorPage(const InspectorPage&) = delete;
    InspectorPage& operator=(const InspectorPage&) = delete;

    ui::Node& build(ui::Node& form);
    // Shows `ids`. A focused field keeps what is being typed, unless `force`:
    // other things are shown now.
    void show(std::vector<model::Id> ids, bool force);
    void hide();
    // What it shows is called otherwise now.
    void follow(const NotedIds& ids) { ids.follow(ids_); }
    ui::Node* box() const { return box_; }
    // An edit was made (`ok`) or refused: the header follows at the next pass.
    std::function<void(bool ok)> onEdited;

  protected:
    using Apply = std::function<void(const std::string& text)>;
    using ApplyNumber = std::function<void(double value)>;
    struct Field {
        ui::TextField* node = nullptr;
        std::string shown;  // what it last took from the session
    };

    virtual void addFields(ui::Node& box) = 0;
    virtual void read(bool force) = 0;

    // Rows, "inspector.row.<key>", with the label at the left.
    ui::Node& row(ui::Node& parent, const std::string& key, const std::string& label);
    ui::TextField& text(ui::Node& parent, const std::string& key, const std::string& label,
                        Apply apply);
    ui::TextField& number(ui::Node& parent, const std::string& key, const std::string& label,
                          const char* unit, ApplyNumber apply);
    ui::Dropdown& dropdown(ui::Node& row, const std::string& key, std::vector<ui::Choice> choices,
                           Apply apply);
    ui::Toggle& cell(ui::Node& row, const std::string& key, const std::string& label,
                     const char* color, std::function<void(bool on)> apply);
    ui::Node& column(ui::Node& parent, const std::string& id, float gap);

    void showText(const std::string& key, const std::optional<std::string>& text, bool force);
    void showRow(const std::string& key, bool visible) { rows_.at(key)->visible = visible; }

    // One <name>.set on each of them, one undo step; `what` names it in the
    // history ("Item gain").
    void set(const std::string& member, json::Value value, const char* what = nullptr);
    void run(const char* command, json::Value args);
    void typed(const Result<double>& value, const ApplyNumber& apply);
    void done(const Status& result);  // the fields read again; a refusal is said

    // The Modulation row (ADR-0096): a line per route, "N routes" past four,
    // each to its source; not there while nothing is modulated.
    void addModulation(ui::Node& parent);
    void readModulation(const std::vector<model::Id>& routes);

    ui::Root& root_;
    AppActions& actions_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    const std::string name_;
    std::vector<model::Id> ids_;  // what is shown
    std::map<std::string, Field> fields_;

  private:
    // Several of them: whether `id` takes part in setting `member`.
    virtual bool takes(const model::Id& id, const std::string& member, const json::Value& value);

    ui::Node* box_ = nullptr;
    std::map<std::string, ui::Node*> rows_;
    std::unique_ptr<PluginScales> scales_;  // plug-in parameters' names
    ui::Node* modulation_ = nullptr;        // the row's lines
    std::string modulationShown_;           // what they were built from
};

std::unique_ptr<InspectorPage> makeItemPage(
    ui::Root& root, AppActions& actions, std::function<Status(model::Id item, double beat)> place);
std::unique_ptr<InspectorPage> makeClipPage(ui::Root& root, AppActions& actions);
std::unique_ptr<InspectorPage> makeTrackPage(ui::Root& root, AppActions& actions);

}  // namespace supple::gui
