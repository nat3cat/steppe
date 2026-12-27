// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The inspector's page for one track, or for what several share: each field
// one track.set.
#include <utility>

#include "arrange/typed_values.h"
#include "panels/inspector_page.h"
#include "rack/mod_source.h"
#include "supple/ui/text_area.h"

namespace supple::gui {
namespace {

// A rule around its one child, as a text field has (the multi-line editor
// draws none of its own).
class Framed : public ui::Node {
  public:
    using ui::Node::Node;
    void paint(ui::Canvas& c) override {
        c.strokeRect(bounds().inset(0.5f), c.theme().color("rule"), 1);
    }
};

class TrackPage final : public InspectorPage {
  public:
    TrackPage(ui::Root& root, AppActions& actions) : InspectorPage(root, actions, "track") {}

  private:
    void addFields(ui::Node& box) override;
    void read(bool force) override;
    bool takes(const model::Id& id, const std::string&, const json::Value&) override {
        return app_.head().tracks.find(id) != nullptr;
    }
    void setNotes(const std::string& typed);  // one track's, when they changed
    void showNotes(const std::string& text);

    InspectorColors* colors_ = nullptr;
    ui::Node* notesRow_ = nullptr;
    ui::TextArea* notes_ = nullptr;
    bool notesTyped_ = false;  // edited since they were shown or sent
    std::string notesShown_;   // as the session has them
};

void TrackPage::addFields(ui::Node& box) {
    box.emplace<InspectorSection>("inspector.track.section", "Track");
    text(box, "track.name", "Name", [this](const std::string& t) { set("name", t); });
    colors_ = &row(box, "track.color", "Colour").emplace<InspectorColors>("inspector.track.color");
    colors_->pick = [this](const std::string& name) { set("color", name); };
    box.emplace<InspectorSection>("inspector.track.levels", "Mix");
    number(box, "track.volume_db", "Volume", "dB",
           [this](double v) { set("volume_db", v, "volume"); });
    number(box, "track.pan", "Pan", "%", [this](double v) { set("pan", v); });
    addModulation(box);
    // Notes: several lines, for one track. Leaving the field or Ctrl+Enter
    // applies them; Escape puts back what the track has. The label is above
    // the field, which takes the panel's width: lines do not wrap, so every
    // unit of width counts.
    notesRow_ = &column(box, "inspector.row.track.notes", 4);
    notesRow_
        ->emplace<ui::Label>("inspector.label.track.notes", "Notes", ui::Font::Ui, "small",
                             "ink-quiet")
        .layout.height = ui::SizeRule::fixed(18);
    auto& frame = notesRow_->emplace<Framed>("inspector.track.notes.frame");
    frame.layout.height = ui::SizeRule::fixed(98);
    frame.layout.dir = ui::Layout::Dir::Row;
    frame.layout.padding = ui::Insets::all(1);
    notes_ = &frame.emplace<ui::TextArea>("inspector.track.notes");
    notes_->lineNumbers = false;
    notes_->layout.width = ui::SizeRule::fraction();
    notes_->onChange = [this](const std::string&) { notesTyped_ = true; };
    notes_->onSubmit = [this](const std::string& typed) { setNotes(typed); };
    notes_->onFocusChange = [this](bool focused) {
        if (!focused && notesTyped_) setNotes(notes_->text());
    };
    notes_->onCancel = [this] { showNotes(notesShown_); };
}

void TrackPage::showNotes(const std::string& text) {
    notesTyped_ = false;
    if (notes_->text() != text) notes_->setText(text);
}

void TrackPage::setNotes(const std::string& typed) {
    notesTyped_ = false;
    if (ids_.size() == 1 && typed != notesShown_) set("notes", typed);
}

void TrackPage::read(bool force) {
    const model::Session& s = app_.head();
    std::vector<const model::Track*> tracks;
    for (const model::Id& id : ids_)
        if (const model::Track* track = s.tracks.find(id)) tracks.push_back(track);
    if (tracks.empty()) return;
    const model::Track* one = tracks.size() == 1 ? tracks.front() : nullptr;
    showRow("track.name", one != nullptr);
    if (one) {
        // The name as stored: an unnamed track shows its label as a placeholder.
        showText("track.name", one->name, force);
        fields_.at("track.name")
            .node->setPlaceholder(one->name.empty() ? model::trackLabel(s, ids_.front())
                                                    : std::string());
    }
    colors_->show(common(tracks, [](const model::Track& t) { return t.color; }));
    std::optional<std::string> volume, pan;
    if (const auto db = common(tracks, [](const model::Track& t) { return t.volumeDb; }))
        volume = amountText(*db, 1, "dB");
    if (const auto percent = common(tracks, [](const model::Track& t) { return t.pan; }))
        pan = plainText(*percent, 1) + " %";
    showText("track.volume_db", volume, force);
    showText("track.pan", pan, force);
    readModulation(one ? modRoutesOfTrack(s, ids_.front()) : std::vector<model::Id>{});
    notesRow_->visible = one != nullptr;
    if (!one) return;
    notesShown_ = one->notes;
    // What is being typed stays, as in the one-line fields.
    if (force || !notesTyped_) showNotes(notesShown_);
}

}  // namespace

std::unique_ptr<InspectorPage> makeTrackPage(ui::Root& root, AppActions& actions) {
    return std::make_unique<TrackPage>(root, actions);
}

}  // namespace supple::gui
