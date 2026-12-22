// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Comping (docs/specs/session-model.md §1.5.1): a swipe over a take's lane, a
// comp's seam, and the crossfade at its seams. Each builds take.comp's
// arguments, as an agent would.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "drag_tool.h"
#include "supple/ui/canvas.h"
#include "supple/views/comp_view.h"

namespace supple::views {
namespace {

// The comp `item` belongs to and the stretch (compSpans) that ends at the
// seam after piece `left`: the seam is that stretch's `to`.
struct SeamAt {
    CompView comp;
    std::vector<CompSpan> spans;
    std::size_t k = 0;
};
std::optional<SeamAt> seamAt(const model::Session& s, model::Id item, model::Id left) {
    auto comp = compOf(s, item);
    if (!comp) return std::nullopt;
    auto spans = compSpans(s, *comp);
    for (std::size_t i = 0; i < comp->pieces.size(); ++i)
        if (comp->pieces[i].item == left) {
            const double at = s.timeMap->beatAt(static_cast<double>(comp->pieces[i].coreEnd) /
                                                s.project->sampleRate);
            for (std::size_t j = 0; j + 1 < spans.size(); ++j)
                if (std::abs(spans[j].to - at) < 1e-6) return SeamAt{*comp, spans, j};
        }
    return std::nullopt;
}
// The same seam found again by its beat (the pieces may have been rebuilt).
std::optional<SeamAt> seamAtBeat(const model::Session& s, model::Id item, double beat) {
    auto comp = compOf(s, item);
    if (!comp) return std::nullopt;
    auto spans = compSpans(s, *comp);
    for (std::size_t j = 0; j + 1 < spans.size(); ++j)
        if (std::abs(spans[j].to - beat) < 1e-6) return SeamAt{*comp, spans, j};
    return std::nullopt;
}

// A drag on a comp, or on an item that can become one.
class CompTool : public DragTool {
  public:
    CompTool(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit)
        : DragTool(g, press), id_(hit.item) {}

  protected:
    const model::Item* item() const { return itemOf(session(), id_); }
    std::optional<ui::Rect> rect() const {
        const model::Item* it = item();
        const auto row = it ? view().trackLayout().indexOf(it->track) : std::nullopt;
        return row ? std::optional(view().lanes().itemRect(*row, *it)) : std::nullopt;
    }
    // Alt at the press comps this track alone, past its edit group, as Alt on
    // the fader moves it alone.
    void sendComp(const std::string& label, json::Value args) const {
        g_.runComp(label, std::move(args), (mods_ & ui::kAlt) != 0);
    }

    model::Id id_;
};

// A swipe paints its range with the lane's take, a click in a comp that piece.
// No crossfade is sent: take.comp keeps the seams the call does not touch as
// they are, hand-set ones included, and gives the seams it makes the comp's
// own crossfade (its default on a first comp). On an edit-grouped track it
// comps every member. A click on a lone item hears that take throughout:
// take.activate (which a looped item also takes), or take.comp over the whole
// item in an edit group, so the members follow.
class SwipeComp : public CompTool {
  public:
    SwipeComp(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit)
        : CompTool(g, press, hit), take_(hit.takeLane.value_or(0)) {
        const model::Session& s = session();
        lo_ = startBeat(s, *item());
        hi_ = lo_ + lengthBeats(s, *item());
        // A swipe reaches across the comp.
        if (const auto comp = compsWithTakeComp(s, id_) ? compOf(s, id_) : std::nullopt) {
            const auto spans = compSpans(s, *comp);
            lo_ = spans.front().from;
            hi_ = spans.back().to;
        }
    }

    void paint(ui::Canvas& c) const override {
        const auto r = rect();
        if (!r || to_ <= from_) return;
        const ui::Rect lane = Lanes::takeLaneRect(*r, item()->takes.size(), take_);
        const float x0 = view().xAtBeat(from_), x1 = view().xAtBeat(to_);
        const ui::Color ink = c.theme().color("focus");
        c.fillRect({x0, lane.y, x1 - x0, lane.h}, ink.withAlpha(0.3f));
        c.strokeRect({x0, lane.y, x1 - x0, lane.h}, ink, 1.5f);
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const double a = std::clamp(snap(pressBeat()), lo_, hi_);
        const double b = std::clamp(snap(beatAt(e)), lo_, hi_);
        from_ = std::min(a, b);
        to_ = std::max(a, b);
    }
    void drop(const ui::PointerEvent&) override { apply(to_ - from_ >= kMinLength); }
    void click(const ui::PointerEvent&) override { apply(false); }

  private:
    void apply(bool swiped) const {
        const model::Session& s = session();
        const model::Item* it = item();
        if (!it || it->locked) return;
        const bool takeComp = compsWithTakeComp(s, id_);
        const auto comp = compOf(s, id_);
        const bool inComp = takeComp && comp && comp->pieces.size() > 1;
        const double start = startBeat(s, *it), end = start + lengthBeats(s, *it);
        const bool whole = !swiped || (from_ <= start + 1e-9 && to_ >= end - 1e-9);
        const auto index = static_cast<std::int64_t>(take_);
        if (!inComp && whole) {
            if (it->activeTake && take_ < it->takes.size() && it->takes[take_] == *it->activeTake)
                return;
            if (const auto lone = takeComp ? compPieceOf(s, id_) : std::nullopt)
                return sendComp("Switch take", compPieceArgs(s, *lone, id_, take_));
            g_.runSteps(
                "Switch take",
                {{"take.activate", json::Value::object({{"index", index}, {"item", id_.str()}})}});
            return;
        }
        if (!takeComp) return splitAndActivate(start, end);
        if (swiped)
            return sendComp("Comp take", compArgs(id_, {{from_, to_, take_}}, std::nullopt));
        if (compPieceIndex(*comp, id_) != take_)
            sendComp("Comp take", compPieceArgs(s, *comp, id_, take_));
    }

    // take.comp refuses a looped item (comp.loop): the swipe splits it at the
    // range and hears that take there, with hard cuts.
    void splitAndActivate(double start, double end) const {
        std::vector<EditStep> steps;
        std::string target = id_.str();
        auto split = [&](double at, const char* keep) {
            steps.push_back({"item.split", json::Value::object({{"item", target}, {"at", at}})});
            target = "$step" + std::to_string(steps.size() - 1) + keep;
        };
        if (from_ > start + 1e-9) split(from_, ".right");
        if (to_ < end - 1e-9) split(to_, ".left");
        steps.push_back(
            {"take.activate",
             json::Value::object({{"item", target}, {"index", static_cast<std::int64_t>(take_)}})});
        g_.runSteps("Comp take", steps);
    }

    std::size_t take_;
    double lo_ = 0, hi_ = 0;    // where a swipe may reach
    double from_ = 0, to_ = 0;  // swiped, in beats
};

// The edge between two stretches of the comp moves; what they do not cover
// keeps its take. No crossfade is sent: the seam keeps its own length and
// shape, and the others are not touched.
class DragSeam : public CompTool {
  public:
    DragSeam(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, const SeamAt& at)
        : CompTool(g, press, hit),
          at_(at.spans[at.k].to),
          lo_(at.spans[at.k].from + kMinLength),  // it stops short of the seams beside it
          hi_(at.spans[at.k + 1].to - kMinLength) {}
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }

    void paint(ui::Canvas& c) const override {
        if (const auto r = rect())
            c.fillRect({view().xAtBeat(at_ + beats_) - 1, r->y, 2, r->h}, c.theme().color("focus"));
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        if (hi_ > lo_) beats_ = std::clamp(snap(at_ + travel(e)), lo_, hi_) - at_;
    }
    void drop(const ui::PointerEvent&) override {
        auto at = std::abs(beats_) < 1e-9 ? std::nullopt : seamAtBeat(session(), id_, at_);
        if (!at) return;
        CompSpan &left = at->spans[at->k], &right = at->spans[at->k + 1];
        left.to = right.from = at_ + beats_;
        sendComp("Move comp seam", compArgs(id_, {left, right}, std::nullopt));
    }
    void click(const ui::PointerEvent&) override {}

  private:
    double at_, lo_, hi_;  // beats
    double beats_ = 0;
};

// The comp's crossfade, at every seam: its length dragged, or its shape
// toggled by a click. The one gesture that sends a crossfade, so take.comp
// rebuilds every seam with it, hand-set ones included; the stretches stay.
class DragCrossfade : public CompTool {
  public:
    DragCrossfade(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, const SeamAt& at,
                  bool cycles)
        : CompTool(g, press, hit), at_(at.spans[at.k].to), cycles_(cycles) {
        // Centred on its seam, as long as the shorter side allows.
        const auto& map = *session().timeMap;
        const double seam = map.secondsAt(at_);
        longest_ = 2 * std::min(seam - map.secondsAt(at.spans[at.k].from),
                                map.secondsAt(at.spans[at.k + 1].to) - seam);
        const auto now = compCrossfade(session(), at.comp);
        seconds_ = now ? now->seconds : model::kDefaultCompCrossfade;
    }
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }

    // Its extent about the seam, and its length.
    void paint(ui::Canvas& c) const override {
        const auto r = rect();
        if (!r) return;
        const ui::Theme& t = c.theme();
        const double seam = session().timeMap->secondsAt(at_);
        const float x0 = view().xAt(seam - seconds_ / 2), x1 = view().xAt(seam + seconds_ / 2);
        c.fillRect({x0, r->y, std::max(1.0f, x1 - x0), r->h}, t.color("focus").withAlpha(0.25f));
        c.fillRect({x0 - 0.75f, r->y, 1.5f, r->h}, t.color("focus"));
        c.fillRect({x1 - 0.75f, r->y, 1.5f, r->h}, t.color("focus"));
        char buf[32];
        if (seconds_ < 1)
            std::snprintf(buf, sizeof buf, "%.0f ms", seconds_ * 1000);
        else
            std::snprintf(buf, sizeof buf, "%.2f s", seconds_);
        c.text({x1 + 4, r->y + 2, 64, 14}, buf, ui::Font::Mono, t.type("caption"), t.color("ink"),
               ui::kLeft | ui::kMiddle);
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const double away = std::abs(view().timeAt(e.pos.x) - session().timeMap->secondsAt(at_));
        seconds_ = std::clamp(2 * away, 0.0, std::max(0.0, longest_));
    }
    void drop(const ui::PointerEvent&) override {
        send("Comp crossfade", [&](model::CompCrossfade& x) { x.seconds = seconds_; });
    }
    void click(const ui::PointerEvent&) override {
        using enum model::FadeShape;
        if (cycles_)
            send("Comp crossfade shape",
                 [](model::CompCrossfade& x) { x.shape = x.shape == Linear ? Cos : Linear; });
    }

  private:
    template <class F>
    void send(const std::string& label, F change) const {
        const auto at = seamAtBeat(session(), id_, at_);
        if (!at) return;
        auto crossfade = compCrossfade(session(), at->comp).value_or(model::CompCrossfade{});
        change(crossfade);
        sendComp(label, compArgs(id_, {at->spans[at->k], at->spans[at->k + 1]}, crossfade));
    }

    double at_;  // the seam, in beats
    double longest_ = 0, seconds_ = 0;
    bool cycles_;
};

}  // namespace

DragPtr swipeComp(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit) {
    return std::make_unique<SwipeComp>(g, e, hit);
}

DragPtr dragSeam(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit) {
    const auto at =
        hit.seamLeft ? seamAt(g.view().session(), hit.item, *hit.seamLeft) : std::nullopt;
    return at ? std::make_unique<DragSeam>(g, e, hit, *at) : nullptr;
}

DragPtr dragCrossfade(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool cycles) {
    const auto at =
        hit.seamLeft ? seamAt(g.view().session(), hit.item, *hit.seamLeft) : std::nullopt;
    return at ? std::make_unique<DragCrossfade>(g, e, hit, *at, cycles) : nullptr;
}

}  // namespace supple::views
