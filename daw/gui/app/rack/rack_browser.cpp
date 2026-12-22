// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_browser.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

#include "rack/rack_search.h"
#include "supple/base/ascii.h"
#include "supple/engine/racks.h"
#include "supple/json/get.h"
#include "supple/model/session.h"
#include "supple/ui/design.h"
#include "supple/ui/forms.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"

namespace supple::gui {
namespace {

constexpr float kBrowserW = 272;

Category moduleCategory(rack::Origin origin, const std::vector<std::string>& tags) {
    if (origin == rack::Origin::Host) return {"Host"};
    if (origin == rack::Origin::Library) return {"Library"};
    if (origin == rack::Origin::Project) return {"Project"};
    struct Group {
        std::string_view name;
        std::array<std::string_view, 2> primary;
    };
    static constexpr Group groups[] = {
        {"Clocks & rhythm", {"clock", "rhythm"}},
        {"Composition", {"sequencer", "generative"}},
        {"Pitch & harmony", {"pitch"}},
        {"Motion & chance", {"modulation", "random"}},
        {"Performance", {"controller"}},
        {"Oscillators & sources", {"oscillator", "source"}},
        {"Physical models", {"instrument"}},
        {"Circuit parts", {"circuit"}},
        {"Filters & shaping", {"filter", "shaper"}},
        {"Gain & dynamics", {"amplifier", "dynamics"}},
        {"Delay & space", {"delay", "space"}},
        {"Sampling & spectrum", {"sampler", "spectral"}},
        {"Math & logic", {"utility", "logic"}},
        {"Routing & voices", {"routing", "poly"}},
        {"Analysis", {"analysis"}},
    };
    if (!tags.empty() && !tags.front().empty())
        for (std::size_t i = 0; i < std::size(groups); ++i)
            for (const auto tag : groups[i].primary)
                if (tags.front() == tag) return {groups[i].name, i};
    return {"Stock", std::size(groups)};
}

}  // namespace

// The two views, side by side above the search.
class RackBrowser::Views : public ui::Node {
  public:
    explicit Views(RackBrowser& b) : Node("rack.browser.views", ui::Role::Tab), b_(b) {
        interactive = true;
        layout.height = ui::SizeRule::fixed(31);
    }
    std::string valueText() const override { return b_.patches_ ? "Patches" : "Modules"; }
    void paint(ui::Canvas& c) override {
        for (bool patches : {false, true})
            ui::drawTab(c, half(patches), patches ? ui::Icon::Folder : ui::Icon::Rack,
                        patches ? "Patches" : "Modules", b_.patches_ == patches, false, false);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1)
            return e.type != ui::PointerEvent::Type::Move;
        b_.setPatches(half(true).contains(e.pos));
        return true;
    }
    ui::Point at(bool patches) const {
        const ui::Rect r = half(patches);
        return {r.x + r.w / 2, r.y + r.h / 2};
    }

  private:
    ui::Rect half(bool patches) const {
        const ui::Rect b = bounds();
        return {b.x + (patches ? b.w / 2 : 0), b.y, b.w / 2, b.h};
    }
    RackBrowser& b_;
};

// A row's whole description, beside the browser while the row is hovered.
class RackBrowser::Card : public ui::Node {
  public:
    static constexpr float kW = 306, kPad = 14;
    Card() : Node("rack.browser.card") {}
    std::string name, description, detail;
    ui::Point anchor;  // its top-left, before it is kept in the window
    std::string valueText() const override {
        return name + ": " + description + (detail.empty() ? "" : " (" + detail + ")");
    }
    void arrange(const ui::Canvas& c, const ui::Rect&) override {
        const ui::Rect bounds = parent() ? parent()->bounds() : ui::Rect{0, 0, 1e6f, 1e6f};
        const float width = std::min(kW, std::max(100.f, bounds.right() - anchor.x - 6));
        const float w = width - 2 * kPad;
        float h = kPad + 25;
        h += static_cast<float>(c.wrap(description, ui::Font::Ui, 12, w).size()) * 17;
        if (!detail.empty())
            h += 9 + static_cast<float>(c.wrap(detail, ui::Font::Ui, 11, w).size()) * 15;
        h += kPad;
        const float y =
            std::clamp(anchor.y, bounds.y + 4, std::max(bounds.y + 4, bounds.bottom() - h - 4));
        setBounds({anchor.x, y, width, h});
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const ui::Rect b = bounds();
        const float radius = t.radius("m");
        c.fillRound({b.x + 1, b.y + 4, b.w, b.h}, radius, t.color("shadow").withAlpha(0.3f));
        c.fillRound(b, radius, t.color("raised"));
        c.strokeRound(b.inset(0.5f), radius, t.color("key-edge"));
        const float w = b.w - 2 * kPad;
        float y = b.y + kPad;
        c.text({b.x + kPad, y, w, 18}, name, ui::titleFace(t.design()), t.type("heading"),
               t.color("ink"));
        y += 25;
        for (const auto& line : c.wrap(description, ui::Font::Ui, 12, w)) {
            c.text({b.x + kPad, y, w, 17}, line, ui::Font::Ui, 12, t.color("ink-quiet"));
            y += 17;
        }
        if (detail.empty()) return;
        y += 9;
        for (const auto& line : c.wrap(detail, ui::Font::Ui, 11, w)) {
            c.text({b.x + kPad, y, w, 15}, line, ui::Font::Ui, 11, t.color("accent"));
            y += 15;
        }
    }
};

class RackBrowser::Tags : public ui::Node {
  public:
    explicit Tags(RackBrowser& b) : Node("rack.browser.tags"), b_(b) {
        interactive = true;
        layout.height = ui::SizeRule::content();
    }
    ui::Size measure(const ui::Canvas& c, ui::Size available) override {
        return {available.w, flow(c, available.w, nullptr)};
    }
    void paint(ui::Canvas& c) override {
        boxes_.clear();
        flow(c, bounds().w, &c);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (e.type != ui::PointerEvent::Type::Down || e.button != 1)
            return false;  // the enclosing view handles wheel events
        for (const auto& [r, chip] : boxes_)
            if (r.contains(e.pos)) {
                if (chip.kind == Chip::Kind::More)
                    b_.setTagsOpen(true);
                else if (chip.kind == Chip::Kind::Less)
                    b_.setTagsOpen(false);
                else {  // a tag picked from the whole set folds it again
                    b_.tagsOpen_ = false;
                    b_.setTag(b_.tag_ == chip.label ? std::nullopt : std::optional(chip.label));
                }
                return true;
            }
        return true;
    }
    std::vector<std::string> chips() const {
        std::vector<std::string> out;
        if (!visible) return out;
        for (const auto& [r, chip] : boxes_) out.push_back(chip.label);
        return out;
    }
    std::optional<ui::Point> at(const std::string& label) const {
        for (const auto& [r, chip] : boxes_)
            if (chip.label == label) return ui::Point{r.x + r.w / 2, r.y + r.h / 2};
        return std::nullopt;
    }
    std::string valueText() const override {
        std::string out;
        for (const auto& c : chips()) out += (out.empty() ? "" : ", ") + c;
        return out;
    }

  private:
    struct Chip {
        enum class Kind { Tag, More, Less } kind = Kind::Tag;
        std::string label;
    };
    static constexpr float kH = 20, kGap = 5, kFont = 11;
    static float widthOf(const ui::Canvas& c, const std::string& label) {
        return c.textWidth(label, ui::Font::Ui, kFont) + 14;
    }
    // The chips shown: folded, one row's worth; open, every tag.
    std::vector<Chip> chipsFor(const ui::Canvas& c, float width) const {
        std::vector<Chip> out;
        const auto& all = b_.allTags_;
        if (all.empty()) return out;
        if (b_.tagsOpen_) {
            for (const auto& t : all) out.push_back({Chip::Kind::Tag, t});
            out.push_back({Chip::Kind::Less, "Less"});
            return out;
        }
        std::vector<std::string> order;
        if (b_.tag_) order.push_back(*b_.tag_);
        for (const auto& t : b_.commonTags_)
            if (t != b_.tag_) order.push_back(t);
        const float more = widthOf(c, "+" + std::to_string(all.size())) + kGap;
        float x = 0;
        std::size_t shown = 0;
        for (const auto& t : order) {
            const float w = widthOf(c, t);
            const bool last = shown + 1 == order.size();
            if (x + w > width - (last ? 0 : more)) break;
            out.push_back({Chip::Kind::Tag, t});
            x += w + kGap;
            ++shown;
        }
        if (shown < order.size())
            out.push_back({Chip::Kind::More, "+" + std::to_string(order.size() - shown)});
        return out;
    }
    // Lays out (and with `paint` paints) the chips; returns their height.
    float flow(const ui::Canvas& c, float width, ui::Canvas* paint) {
        const std::vector<Chip> chips = chipsFor(c, width);
        float x = 0, y = 0;
        for (const Chip& chip : chips) {
            const float w = widthOf(c, chip.label);
            if (x > 0 && x + w > width) {
                x = 0;
                y += kH + kGap;
            }
            if (paint) {
                const ui::Theme& t = paint->theme();
                const ui::Rect r{bounds().x + x, bounds().y + y, w, kH};
                const bool on = chip.kind == Chip::Kind::Tag && b_.tag_ == chip.label;
                if (chip.kind == Chip::Kind::Tag)
                    paint->fillRound(r, t.radius("s"), on ? t.color("accent") : t.color("key"));
                else  // "+N" and "Less": outlined, not filled
                    paint->strokeRound(r, t.radius("s"), t.color("key-edge"), 1);
                paint->text(r, chip.label, ui::Font::Ui, kFont,
                            on                             ? t.on(t.color("accent"))
                            : chip.kind == Chip::Kind::Tag ? t.color("ink-quiet")
                                                           : t.color("ink"),
                            ui::kCenter | ui::kMiddle);
                boxes_.emplace_back(r, chip);
            }
            x += w + kGap;
        }
        return chips.empty() ? 0 : y + kH;
    }
    RackBrowser& b_;
    std::vector<std::pair<ui::Rect, Chip>> boxes_;
};

class RackBrowser::List : public ui::Node {
  public:
    explicit List(RackBrowser& b) : Node("rack.browser.list", ui::Role::List), b_(b) {
        interactive = true;
        clipsChildren = true;
        layout.height = ui::SizeRule::fraction();
    }
    void reset() {
        scroll_ = 0;
        selected_.reset();
        for (std::size_t i = 0; i < b_.rows_.size(); ++i)
            if (b_.rows_[i].entry) {
                if (!b_.search_->text().empty() || (!b_.patches_ && b_.tag_) ||
                    !b_.category().empty())
                    selected_ = i;
                break;
            }
        invalidate();
    }
    std::string valueText() const override {
        return std::to_string(b_.shown().size()) + (b_.patches_ ? " patches" : " modules");
    }
    void onHover(bool on) override {
        if (on) return;
        hover_.reset();
        b_.hideCard();
        invalidate();
    }
    bool key(const ui::KeyEvent& e) {
        if (e.key != SDLK_DOWN && e.key != SDLK_UP) return false;
        const int dir = e.key == SDLK_DOWN ? 1 : -1;
        long i = selected_ ? static_cast<long>(*selected_) : -1;
        for (i += dir; i >= 0 && i < static_cast<long>(b_.rows_.size()); i += dir)
            if (b_.rows_[static_cast<std::size_t>(i)].entry) {
                selected_ = static_cast<std::size_t>(i);
                const float y = rowTop(*selected_);
                if (y < bounds().y)
                    scroll_ = std::max(0.f, scroll_ - (bounds().y - y));
                else if (y + rowH(b_.rows_[*selected_]) > bounds().bottom())
                    scroll_ += y + rowH(b_.rows_[*selected_]) - bounds().bottom();
                break;
            }
        invalidate();
        return true;
    }
    void activate() {
        if (selected_ && *selected_ < b_.rows_.size() && b_.rows_[*selected_].entry &&
            b_.hooks_.add)
            b_.hooks_.add(b_.entries_[*b_.rows_[*selected_].entry].id);
    }
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const ui::Rect b = bounds();
        c.save();
        c.clip(b);
        scroll_ = std::min(scroll_, std::max(0.f, rowTop(b_.rows_.size()) + scroll_ - b.bottom()));
        float y = b.y - scroll_;
        for (std::size_t i = 0; i < b_.rows_.size(); ++i) {
            const Row& r = b_.rows_[i];
            const float h = rowH(r);
            if (y + h >= b.y && y <= b.bottom()) {
                if (!r.entry) {
                    std::string head = r.heading;
                    for (char& ch : head) ch = ascii::upper(ch);
                    c.text({b.x + 2, y + 6, b.w - 4, h - 6}, head, ui::Font::UiBold, 9.5f,
                           t.color("ink-faint"), ui::kLeft | ui::kMiddle);
                } else {
                    const Entry& e = b_.entries_[*r.entry];
                    const ui::Rect box{b.x, y + 1, b.w - 3, h - 2};
                    if (selected_ == i || hover_ == i)
                        c.fillRound(box, t.radius("s"),
                                    t.color(selected_ == i ? "selection" : "raised"));
                    const auto tagged = [&](std::string_view tag) {
                        return std::find(e.tags.begin(), e.tags.end(), tag) != e.tags.end();
                    };
                    const bool timing = tagged("clock") || tagged("sequencer") || tagged("rhythm");
                    const bool note = tagged("midi") || tagged("pitch") || tagged("notes");
                    const bool source = tagged("oscillator") || tagged("source") || tagged("noise");
                    const bool filter = tagged("filter") || tagged("eq");
                    const bool host = e.origin == rack::Origin::Host;
                    const auto icon = e.preset                       ? ui::Icon::Rack
                                      : e.id == model::kPluginModule ? ui::Icon::Effects
                                      : timing                       ? ui::Icon::Clock
                                      : note                         ? ui::Icon::Midi
                                      : source                       ? ui::Icon::Audio
                                      : filter                       ? ui::Icon::Filter
                                      : host                         ? ui::Icon::Cable
                                      : tagged("modulation")         ? ui::Icon::Automation
                                                                     : ui::Icon::Mixer;
                    const auto tint = t.color(e.preset ? "accent"
                                              : timing ? "signal-gate"
                                              : note   ? "signal-pitch"
                                              : source ? "signal-audio"
                                              : filter ? "signal-unipolar"
                                              : host   ? "signal-phase"
                                                       : "signal-cv");
                    const ui::Rect tile{box.x + 5, y + (h - 27) / 2, 27, 27};
                    c.fillRound(tile, t.radius("s"), tint.withAlpha(0.13f));
                    ui::drawIcon(c, icon, tile, tint, 16);
                    c.text({b.x + 40, y + 4, b.w - 49, 17}, e.name, ui::Font::UiBold,
                           t.type("small"), t.color("ink"));
                    c.text({b.x + 40, y + 21, b.w - 49, 16}, e.description, ui::Font::Ui,
                           t.type("caption"), t.color("ink-quiet"));
                }
            }
            y += h;
        }
        const float total = y - b.y + scroll_;
        if (total > b.h && b.h > 20) {
            const float thumb = std::max(19.f, b.h * b.h / total);
            const float top = std::min(scroll_ / (total - b.h), 1.f) * (b.h - thumb);
            c.fillRound({b.right() - 3, b.y + top, 3, thumb}, 1.5f,
                        t.color("ink-faint").withAlpha(0.72f));
        }
        if (b_.rows_.empty()) {
            const bool empty = b_.patches_ && b_.search_->text().empty();
            ui::drawEmptyState(
                c, b, empty ? ui::Icon::Rack : ui::Icon::Search,
                empty         ? "No patches"
                : b_.patches_ ? "No patch matches"
                              : "No module matches",
                empty ? "Saved patches appear here." : "Try a different search or category.");
        }
        c.restore();
    }
    bool onPointer(const ui::PointerEvent& e) override {
        using T = ui::PointerEvent::Type;
        const ui::Rect b = bounds();
        if (e.type == T::Wheel) {
            float total = 0;
            for (const auto& r : b_.rows_) total += rowH(r);
            scroll_ = std::clamp(scroll_ - e.wheelY * 36, 0.0f, std::max(0.0f, total - b.h));
            hover_.reset();
            b_.hideCard();
            invalidate();
            return true;
        }
        if (e.type == T::Leave) {
            hover_.reset();
            b_.hideCard();
            invalidate();
            return true;
        }
        if (e.type == T::Move || e.type == T::Enter) {
            if (press_) {
                const bool out = !b.contains(e.pos);
                if (std::hypot(e.pos.x - pressAt_.x, e.pos.y - pressAt_.y) > 4) dragging_ = true;
                if (dragging_ && b_.hooks_.dragOver)
                    b_.hooks_.dragOver(b_.entries_[*b_.rows_[*press_].entry].name,
                                       out ? std::optional(e.pos) : std::nullopt);
                return true;
            }
            const auto row = rowAt(e.pos);
            if (row != hover_) {
                hover_ = row;
                if (row)
                    b_.showCard(*row, rowTop(*row));
                else
                    b_.hideCard();
                invalidate();
            }
            return true;
        }
        if (e.type == T::Down && e.button == 3) {
            const auto row = rowAt(e.pos);
            if (!row || !b_.rows_[*row].entry) return true;
            selected_ = row;
            invalidate();
            if (b_.hooks_.menu) b_.hooks_.menu(b_.entries_[*b_.rows_[*row].entry].id, e.pos);
            return true;
        }
        if (e.type == T::Down && e.button == 1) {
            const auto row = rowAt(e.pos);
            if (!row || !b_.rows_[*row].entry) return true;
            selected_ = row;
            invalidate();
            if (e.clicks >= 2) {
                activate();
                return true;
            }
            press_ = row;
            pressAt_ = e.pos;
            dragging_ = false;
            b_.hideCard();
            return true;
        }
        if (e.type == T::Up || e.type == T::Cancel) {
            const auto row = std::exchange(press_, std::nullopt);
            const bool dropped =
                std::exchange(dragging_, false) && row && e.type == T::Up && !b.contains(e.pos);
            if (b_.hooks_.dragOver) b_.hooks_.dragOver({}, std::nullopt);
            if (dropped && b_.hooks_.drop)
                b_.hooks_.drop(b_.entries_[*b_.rows_[*row].entry].id, e.pos);
            return true;
        }
        return false;
    }

  private:
    static float rowH(const Row& r) { return r.entry ? 43.0f : 26.0f; }

  public:
    float rowTop(std::size_t row) const {
        float y = bounds().y - scroll_;
        for (std::size_t i = 0; i < row && i < b_.rows_.size(); ++i) y += rowH(b_.rows_[i]);
        return y;
    }

  private:
    std::optional<std::size_t> rowAt(ui::Point p) const {
        float y = bounds().y - scroll_;
        for (std::size_t i = 0; i < b_.rows_.size(); ++i) {
            const float h = rowH(b_.rows_[i]);
            if (p.y >= y && p.y < y + h) return i;
            y += h;
        }
        return std::nullopt;
    }
    RackBrowser& b_;
    float scroll_ = 0;
    std::optional<std::size_t> selected_, hover_, press_;
    ui::Point pressAt_;
    bool dragging_ = false;
};

RackBrowser::RackBrowser(Hooks hooks) : Node("rack.browser"), hooks_(std::move(hooks)) {
    layout.dir = ui::Layout::Dir::Column;
    layout.width = ui::SizeRule::fixed(kBrowserW);
    layout.padding = {10, 10, 10, 6};
    layout.gap = 8;
    views_ = &emplace<Views>(*this);
    search_ = &emplace<ui::TextField>("rack.browser.search", "", "Search modules");
    search_->layout.height = ui::SizeRule::fixed(31);
    search_->search = true;
    search_->onChange = [this](const std::string&) { filter(); };
    search_->onOtherKey = [this](const ui::KeyEvent& e) { return list_->key(e); };
    search_->onSubmit = [this](const std::string&) { list_->activate(); };
    category_ = &emplace<ui::Dropdown>("rack.browser.category", std::vector<ui::Choice>{});
    category_->layout.height = ui::SizeRule::fixed(27);
    category_->onChange = [this](const std::string& value) {
        category() = value;
        if (!patches_) {
            tag_.reset();
            tagsOpen_ = false;
            updateTags();
        }
        filter();
    };
    tagView_ = &emplace<ui::ScrollView>("rack.browser.filters");
    tagView_->layout.height = ui::SizeRule::content();
    tags_ = &tagView_->content().emplace<Tags>(*this);
    list_ = &emplace<List>(*this);
}

void RackBrowser::arrange(const ui::Canvas& c, const ui::Rect& b) {
    // Expanded tags must leave room to see the results on small displays.
    tagView_->layout.maxHeight = std::max(20.f, (b.h - 140) * 0.62f);
    Node::arrange(c, b);
}

void RackBrowser::setEntries(std::vector<Entry> entries) {
    entries_ = std::move(entries);
    updateCategories();
    updateTags();
    filter();
}

void RackBrowser::updateCategories() {
    std::vector<ui::Choice> choices{{"", patches_ ? "All patches" : "All modules"}};
    std::map<std::string, std::size_t> counts;
    std::size_t total = 0;
    for (const auto& e : entries_) {
        if (e.preset != patches_) continue;
        const std::string label(e.category.name);
        if (++counts[label] == 1) choices.push_back({label, label});
        ++total;
    }
    choices.front().label += "  ·  " + std::to_string(total);
    for (std::size_t i = 1; i < choices.size(); ++i)
        choices[i].label += "  ·  " + std::to_string(counts[choices[i].value]);
    if (!counts.contains(category())) category().clear();
    category_->setChoices(std::move(choices));
    category_->setValue(category());
}

void RackBrowser::updateTags() {
    std::map<std::string, int> tags;
    for (const auto& e : entries_)
        if (!e.preset && (moduleCategory_.empty() || e.category.name == moduleCategory_))
            for (const auto& t : e.tags) ++tags[t];
    allTags_.clear();
    for (const auto& [t, n] : tags) allTags_.push_back(t);
    // The folded row's order: the most used first.
    commonTags_ = allTags_;
    std::stable_sort(commonTags_.begin(), commonTags_.end(),
                     [&](const std::string& a, const std::string& b) { return tags[a] > tags[b]; });
    if (tag_ && !tags.contains(*tag_)) tag_.reset();
    tags_->relayout();
}

std::vector<std::string> RackBrowser::shown() const {
    std::vector<std::string> out;
    for (const auto& r : rows_)
        if (r.entry) out.push_back(entries_[*r.entry].id);
    return out;
}

void RackBrowser::setPatches(bool on) {
    hideCard();
    if (on == patches_) return;
    patches_ = on;
    search_->setText("");
    search_->setPlaceholder(on ? "Search patches" : "Search modules");
    tagView_->visible = tags_->visible = !on;
    updateCategories();
    filter();
    tags_->relayout();
    views_->invalidate();
}

void RackBrowser::paint(ui::Canvas& c) {
    c.fillRect(bounds(), c.theme().color("panel"));
    c.fillRect({bounds().right() - 1, bounds().y, 1, bounds().h}, c.theme().color("rule"));
}

void RackBrowser::setTag(std::optional<std::string> tag) {
    tag_ = std::move(tag);
    filter();
    tags_->relayout();
}

void RackBrowser::focusSearch() {
    if (root()) root()->focus(search_);
    search_->selectAll();
}

ui::Point RackBrowser::viewAt(bool patches) const { return views_->at(patches); }

std::optional<ui::Point> RackBrowser::rowAt(const std::string& id) const {
    for (std::size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].entry && entries_[*rows_[i].entry].id == id) {
            const float y = list_->rowTop(i);
            if (y < list_->bounds().y || y + 18 > list_->bounds().bottom()) return std::nullopt;
            return ui::Point{list_->bounds().x + 40, y + 18};
        }
    return std::nullopt;
}

void RackBrowser::setTagsOpen(bool open) {
    tagsOpen_ = open;
    tags_->relayout();
}

std::vector<std::string> RackBrowser::tagChips() const { return tags_->chips(); }

std::optional<ui::Point> RackBrowser::tagChipAt(const std::string& label) const {
    return tags_->at(label);
}

void RackBrowser::filter() {
    rows_.clear();
    const RackSearch search(search_->text());
    std::vector<std::pair<int, std::size_t>> matches;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_[i];
        if (e.preset != patches_ || (!category().empty() && e.category.name != category()))
            continue;
        if (!patches_ && tag_ && std::find(e.tags.begin(), e.tags.end(), *tag_) == e.tags.end())
            continue;
        const int rank =
            search.words.empty()
                ? 0
                : search.rank(e.name, e.id, e.description + " " + e.terms(), e.tags, e.related);
        if (rank >= 0) matches.emplace_back(rank, i);
    }
    std::sort(matches.begin(), matches.end());
    std::string_view group;
    for (const auto& [rank, i] : matches) {
        std::string_view heading = entries_[i].category.name;
        if (!search.words.empty())
            heading = rank < RackSearch::kTextMatch                    ? "Top matches"
                      : matches.front().first < RackSearch::kTextMatch ? "Other matches"
                                                                       : "Matches";
        if (category().empty() && group != heading) {
            group = heading;
            rows_.push_back({std::nullopt, std::string(heading)});
        }
        rows_.push_back({i, {}});
    }
    hideCard();
    list_->reset();
}

void RackBrowser::showCard(std::size_t row, float y) {
    if (row >= rows_.size() || !rows_[row].entry || !root()) return hideCard();
    const Entry& e = entries_[*rows_[row].entry];
    if (e.description.empty() && e.detail.empty()) return hideCard();
    if (!card_) {
        auto made = std::make_unique<Card>();
        cardNode_ = made.get();
        card_ = root()->addOverlay(std::move(made));
    }
    cardNode_->name = e.name;
    cardNode_->description = e.description;
    cardNode_->detail = e.detail;
    cardNode_->anchor = {bounds().right() + 6, y};
    cardNode_->relayout();
    cardNode_->invalidate();
}

void RackBrowser::hideCard() {
    card_.reset();
    cardNode_ = nullptr;
}

std::vector<RackBrowser::Entry> entriesOf(const rack::Catalog& catalog,
                                          const json::Value& presets) {
    std::vector<RackBrowser::Entry> entries;
    auto tagsLine = [](const std::vector<std::string>& tags) {
        std::string out;
        for (const auto& t : tags) out += (out.empty() ? "" : " \u00b7 ") + t;
        return out;
    };
    // Plug-ins are modules too: picked from the plug-in browser.
    const auto& plugin = engine::pluginModuleType()->info();
    entries.push_back({plugin.id,
                       "Plugin\u2026",
                       "A CLAP or VST3 plug-in; a click opens its editor.",
                       plugin.tags,
                       rack::Origin::Host,
                       false,
                       false,
                       tagsLine(plugin.tags),
                       {"Host"}});
    for (const rack::Catalog::Entry* e : catalog.list()) {
        const auto& info = e->type->info();
        if (info.id == plugin.id) continue;
        entries.push_back({info.id, info.name, info.description, info.tags, e->type->origin(),
                           false, false, tagsLine(info.tags),
                           moduleCategory(e->type->origin(), info.tags)});
        // Search the controls as labelled on the module, without crowding
        // the hover card with every jack, knob and option.
        auto& extra = entries.back().extra;
        for (const auto& port : e->type->ports()) extra += " " + port.name;
        for (const auto& param : e->type->params()) {
            extra += " " + param.name;
            for (const auto& choice : param.choices) entries.back().related += " " + choice;
        }
    }
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return std::pair{a.origin, a.category.order} < std::pair{b.origin, b.category.order};
    });
    // Rack patches: whole patches, loaded as a module type is added.
    std::vector<RackBrowser::Entry> saved, factory;
    for (const auto& p : json::items(presets, "presets")) {
        RackBrowser::Entry e;
        e.name = json::text(p, "name");
        e.id = std::string(kPresetPrefix) + e.name;
        e.preset = true;
        e.factory = json::flag(p, "factory");
        e.category = e.factory ? Category{"Generative"} : Category{"Yours"};
        const auto modules = json::integer(p, "modules"), cables = json::integer(p, "cables");
        std::string contents = std::to_string(modules) + (modules == 1 ? " module" : " modules");
        if (cables > 0)
            contents += ", " + std::to_string(cables) + (cables == 1 ? " cable" : " cables");
        std::string names;
        for (const auto& t : json::items(p, "types")) {
            if (e.factory) {
                if (t.asString() == model::kInModule) e.category = {"Effects", 2};
                if (t.asString() == model::kNotesModule) e.category = {"Instruments", 1};
            }
            const rack::Catalog::Entry* ce = catalog.find(t.asString());
            if (ce) {
                const auto& info = ce->type->info();
                e.extra += " " + info.id.substr(info.id.rfind('.') + 1);
                e.related += " " + tagsLine(info.tags);
            }
            names += (names.empty() ? ": " : ", ") + (ce ? ce->type->info().name : t.asString());
        }
        contents += names;
        e.description = json::text(p, "description");
        if (e.description.empty()) e.description = contents;
        e.detail = std::string(e.factory ? "Factory patch" : "Your patch") + " \u00b7 " + contents;
        (e.factory ? factory : saved).push_back(std::move(e));
    }
    std::stable_sort(factory.begin(), factory.end(), [](const auto& a, const auto& b) {
        return a.category.order < b.category.order;
    });
    for (auto* group : {&saved, &factory})
        entries.insert(entries.end(), std::make_move_iterator(group->begin()),
                       std::make_move_iterator(group->end()));
    for (auto& e : entries) {
        e.related = ascii::lower(e.related);
        std::erase(e.related, '-');
    }
    return entries;
}

}  // namespace supple::gui
