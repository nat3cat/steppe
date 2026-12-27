// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "panels/inspector.h"

#include <algorithm>
#include <set>
#include <utility>

#include "arrange/typed_values.h"
#include "panels/inspector_page.h"
#include "supple/model/active_take.h"
#include "supple/ui/controls.h"
#include "supple/ui/scroll_view.h"
#include "supple/views/lanes.h"
#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::gui {
namespace {

// A small identity tile for the thing being edited. Resolve the symbol
// from its model type; an uncoloured track still has a recognisable tile.
class Swatch : public ui::Node {
  public:
    using Node::Node;
    std::optional<ui::Color> color;
    ui::Icon symbol = ui::Icon::Inspector;
    void describe(const InspectorSubject& subject, const model::Session& s) {
        using Kind = InspectorSubject::Kind;
        color = subject.color;
        symbol = ui::Icon::Inspector;
        if (subject.kind == Kind::Tracks || subject.kind == Kind::Track) symbol = ui::Icon::Track;
        if (subject.kind == Kind::Clip) symbol = ui::Icon::Launcher;
        if (subject.kind == Kind::Items) symbol = ui::Icon::Arrange;
        if (subject.kind == Kind::Item && !subject.ids.empty()) {
            const auto* item = s.items.find(subject.ids.front());
            const auto* take = model::activeTake(s, item);
            symbol = take && take->source && s.midi.find(*take->source) ? ui::Icon::Midi
                                                                        : ui::Icon::Audio;
        }
    }
    void paint(ui::Canvas& c) override {
        const auto& t = c.theme();
        const auto tint = color.value_or(t.color("accent"));
        const auto style = ui::clipStyle(t, tint);
        const auto b = bounds();
        c.fillRound(b, t.radius("m"), style.face);
        c.strokeRound(b, t.radius("m"), style.rim);
        ui::drawIcon(c, symbol, b, style.content, 23);
    }
};

const char* stripWord(model::StripType type) {
    switch (type) {
        case model::StripType::Channel:
            return "Channel";
        case model::StripType::Buss:
            return "Buss";
        case model::StripType::Master:
            return "Master";
    }
    return "Track";
}

template <class T>
std::vector<std::pair<model::Id, const T*>> held(const model::IdMap<T>& table,
                                                 const std::vector<model::Id>& ids) {
    std::vector<std::pair<model::Id, const T*>> out;
    for (model::Id id : ids)
        if (const T* value = table.find(id)) out.emplace_back(id, value);
    return out;
}

}  // namespace

InspectorSubject inspectorSubject(const model::Session& s, const views::Selection& selection,
                                  const ui::Theme& theme) {
    InspectorSubject out;
    using Focus = views::Selection::Focus;
    const auto tracks = held(s.tracks, selection.tracks());
    const auto items = held(s.items, selection.items());
    std::vector<std::pair<model::Id, const model::Clip*>> clips;
    if (selection.focusOn(Focus::Clips)) clips = held(s.clips, selection.clips());
    const bool showTracks = !tracks.empty() && (selection.focusOn(Focus::Tracks) || items.empty());
    if (clips.size() == 1) {
        const auto& [id, clip] = clips.front();
        out.kind = InspectorSubject::Kind::Clip;
        out.ids = {id};
        out.title = views::objectName(s, id);
        out.detail = std::string(clip->kind == model::ClipKind::Midi ? "MIDI clip" : "Audio clip") +
                     " on " + model::trackLabel(s, clip->track) + ", " +
                     views::objectName(s, clip->scene);
        out.color = views::clipColor(theme, s, *clip);
    } else if (clips.size() > 1) {
        out.title = std::to_string(clips.size()) + " clips";
        out.detail = "Selected together";
    } else if (showTracks && tracks.size() == 1) {
        const auto& [id, track] = tracks.front();
        out.kind = InspectorSubject::Kind::Track;
        out.ids = {id};
        out.title = model::trackLabel(s, id);
        out.detail = stripWord(track->type);
        out.color = theme.trackColor(track->color);
    } else if (showTracks) {
        out.kind = InspectorSubject::Kind::Tracks;
        for (const auto& [id, track] : tracks) out.ids.push_back(id);
        out.title = std::to_string(tracks.size()) + " tracks";
        out.detail = "Selected together";
    } else if (items.size() == 1) {
        const auto& [id, item] = items.front();
        const model::Track* track = s.tracks.find(item->track);
        out.kind = InspectorSubject::Kind::Item;
        out.ids = {id};
        out.title = views::objectName(s, id);
        const model::Take* take = model::activeTake(s, item);
        const char* what = !take || !take->source                   ? "Empty item"
                           : s.media.find(*take->source) != nullptr ? "Audio item"
                                                                    : "MIDI item";
        out.detail = std::string(what) + " on " + model::trackLabel(s, item->track);
        out.color = views::Lanes::itemColor(theme, *item, track,
                                            track ? track->type : model::StripType::Channel);
    } else if (!items.empty()) {
        out.kind = InspectorSubject::Kind::Items;
        for (const auto& [id, item] : items) out.ids.push_back(id);
        out.title = std::to_string(items.size()) + " items";
        std::set<model::Id> on;
        for (const auto& [id, item] : items) on.insert(item->track);
        out.detail = on.size() == 1 ? "On " + model::trackLabel(s, *on.begin())
                                    : "On " + std::to_string(on.size()) + " tracks";
    } else {
        out.title = "Nothing selected";  // no hint line: the empty panel says only that
    }
    return out;
}

Inspector::Inspector(ui::Root& root, AppActions& actions)
    : root_(root),
      actions_(actions),
      app_(actions.app()),
      selection_(actions.selection()),
      // The same things under other names: a field being typed in goes on, and is written to them.
      follows_(actions.commands().heldIds().add([this](const NotedIds& ids) {
          ids.follow(shown_.ids);
          for (InspectorPage* page : {items_.get(), clip_.get(), tracks_.get()})
              if (page) page->follow(ids);
      })) {}

Inspector::~Inspector() = default;

std::unique_ptr<ui::Node> Inspector::build() {
    auto panel = std::make_unique<ui::Node>("inspector");
    panel_ = panel.get();
    panel->layout.dir = ui::Layout::Dir::Column;
    panel->layout.padding = {12, 14, 3, 8};
    panel->layout.gap = 9;
    auto& header = panel->emplace<ui::Node>("inspector.header");
    header.layout.dir = ui::Layout::Dir::Row;
    header.layout.height = ui::SizeRule::content();
    header.layout.gap = 12;
    header.layout.align = ui::Layout::Align::Center;
    header.layout.padding = {0, 0, 10, 4};
    auto& swatch = header.emplace<Swatch>("inspector.swatch");
    swatch.layout.width = swatch.layout.height = ui::SizeRule::fixed(42);
    swatch_ = &swatch;
    auto& text = header.emplace<ui::Node>("inspector.heading");
    text.layout.dir = ui::Layout::Dir::Column;
    text.layout.width = ui::SizeRule::fraction();
    text.layout.height = ui::SizeRule::content();
    text.layout.gap = 2;
    title_ = &text.emplace<ui::Label>("inspector.title", "", ui::Font::UiBold, "title");
    detail_ =
        &text.emplace<ui::TextBlock>("inspector.detail", "", ui::Font::Ui, "small", "ink-quiet");
    detail_->layout.height = ui::SizeRule::content();
    fields_ = &panel->emplace<ui::ScrollView>("inspector.fields");
    auto& form = fields_->content();
    form.layout.gap = 6;
    form.layout.padding = ui::Insets{1, 2, 1, 6};
    items_ = makeItemPage(root_, actions_,
                          [this](model::Id item, double beat) { return placeItem(item, beat); });
    clip_ = makeClipPage(root_, actions_);
    tracks_ = makeTrackPage(root_, actions_);
    for (InspectorPage* page : {items_.get(), clip_.get(), tracks_.get()}) {
        page->build(form);
        page->onEdited = [this](bool ok) {
            if (ok) version_ = ~std::uint64_t{0};  // the header (a new name) at the next pass
            panel_->invalidate();
        };
    }
    return panel;
}

void Inspector::setVisible(bool visible) {
    visible_ = visible;
    if (!visible) return;
    version_ = ~std::uint64_t{0};  // read afresh
    sync();
}

InspectorPage* Inspector::pageOf(InspectorSubject::Kind kind) const {
    using Kind = InspectorSubject::Kind;
    switch (kind) {
        case Kind::Item:
        case Kind::Items:
            return items_.get();
        case Kind::Track:
        case Kind::Tracks:
            return tracks_.get();
        case Kind::Clip:
            return clip_.get();
        case Kind::Nothing:
            break;
    }
    return nullptr;
}

void Inspector::sync() {
    if (!visible_ || !panel_) return;
    if (app_.head().version == version_ && app_.projectGeneration() == generation_ &&
        selection_.revision() == selected_ && design_ == root_.theme().design())
        return;
    auto subject = [this] { return inspectorSubject(app_.head(), selection_, root_.theme()); };
    InspectorSubject now = subject();
    const bool another = now.kind != shown_.kind || now.ids != shown_.ids;
    InspectorPage* leaving = pageOf(shown_.kind);
    if (another && leaving) {
        // Leaving a field applies it, to what it showed: that edit makes a
        // new head, so the subject is read again after it.
        root_.releaseWithin(leaving->box());
        now = subject();
    }
    version_ = app_.head().version;
    generation_ = app_.projectGeneration();
    selected_ = selection_.revision();
    design_ = root_.theme().design();  // the subject's colour is the design's
    shown_ = std::move(now);
    if (title_->text() != shown_.title) title_->setText(shown_.title);
    if (detail_->text() != shown_.detail) detail_->setText(shown_.detail);
    detail_->visible = !shown_.detail.empty();
    static_cast<Swatch*>(swatch_)->describe(shown_, app_.head());
    if (another) fields_->scrollTo(0);
    InspectorPage* page = pageOf(shown_.kind);
    if (leaving && leaving != page) leaving->hide();
    if (page) page->show(shown_.ids, another);
    root_.relayout();
    panel_->invalidate();
}

}  // namespace supple::gui
