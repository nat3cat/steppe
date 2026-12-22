// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/arrange.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "ruler.h"
#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/ui/theme.h"
#include "supple/ui/widgets.h"
#include "supple/views/launcher.h"
#include "supple/views/modulation_words.h"
#include "supple/views/object_name.h"
#include "supple/views/session_changes.h"
#include "track_panel_header.h"

namespace supple::views {
namespace {

class Corner : public ui::Node {
  public:
    using Node::Node;
    void paint(ui::Canvas& c) override {
        c.fillRect(bounds(), c.theme().color("panel"));
        c.fillRect({bounds().x, bounds().bottom() - 1, bounds().w, 1}, c.theme().color("rule"));
    }
};

// The playhead, on the overlay tree.

class Playhead : public ui::Node {
  public:
    explicit Playhead(std::shared_ptr<ArrangeView*> alive)
        : Node("playhead"), alive_(std::move(alive)) {}
    // The overlay's children are arranged with their own bounds, so take the
    // parent's (the full window).
    void arrange(const ui::Canvas&, const ui::Rect&) override {
        if (parent()) setBounds(parent()->bounds());
    }
    void paint(ui::Canvas& c) override {
        if (!*alive_) return;
        const ArrangeView& view = **alive_;
        if (!view.visibleInTree()) return;
        const ui::Rect a = view.lanesRect();
        if (a.empty()) return;
        const float x = view.playheadX();
        if (x < a.x - 1 || x > a.right() + 1) return;
        const ui::Color col = c.theme().color("accent");
        const auto left = std::round(x);
        const float y = a.y - view.rulerRows().height() + view.rulerRows().beat - 10;
        const auto shadow = c.theme().color("shadow").withAlpha(0.50f);
        c.fillRect({left - 1, y + 9, 1, a.bottom() - y - 9}, shadow);
        c.fillRect({left, y + 8, 1, a.bottom() - y - 8}, col);
        c.fillPath({{left - 5, y},
                    {left + 6, y},
                    {left + 6, y + 5},
                    {left + 0.5f, y + 11},
                    {left - 5, y + 5}},
                   col);
    }

  private:
    std::shared_ptr<ArrangeView*> alive_;
};

}  // namespace

ArrangeView::ArrangeView(peaks::PeakService& peaks, Resolve resolve, TransportSource transport)
    : Node("arrange", ui::Role::Custom),
      peaks_(peaks),
      resolve_(std::move(resolve)),
      transportSource_(std::move(transport)) {
    alive_ = std::make_shared<ArrangeView*>(this);
    gestures_ = std::make_unique<ItemGestures>(*this);
    interactive = true;
    focusable = true;
    layout.dir = ui::Layout::Dir::Column;

    auto& header = emplace<Node>("arrange-header");
    header.layout.dir = ui::Layout::Dir::Row;
    header.layout.height = ui::SizeRule::fixed(rulerRows_.height());
    headerRow_ = &header;
    header_ = &header.emplace<TcpHeader>(*this);
    header_->layout.width = ui::SizeRule::fixed(TcpRowGeometry::kWidth);
    launcherHeader_ = &header.emplace<LauncherHeader>(*this);
    launcherHeader_->visible = false;
    ruler_ = &header.emplace<Ruler>(*this);
    ruler_->layout.width = ui::SizeRule::fraction();
    auto& corner = header.emplace<Corner>("arrange-corner");
    corner.layout.width = ui::SizeRule::fixed(ui::ScrollBar::kThickness);

    auto& body = emplace<Node>("arrange-body");
    body.layout.dir = ui::Layout::Dir::Row;
    // The panel's callbacks forward to the view's, so the app can install them
    // after the tree is built.
    TcpCallbacks forward;
    forward.selected = [this](const model::Id& id) {
        return tcpCallbacks_.selected && tcpCallbacks_.selected(id);
    };
    forward.select = [this](const model::Id& id, unsigned mods) {
        if (tcpCallbacks_.select) tcpCallbacks_.select(id, mods);
    };
    forward.commit = [this](std::string_view command, json::Value args, std::string gesture) {
        if (tcpCallbacks_.commit)
            tcpCallbacks_.commit(command, std::move(args), std::move(gesture));
    };
    forward.addStrip = [this](std::string_view type) {
        if (tcpCallbacks_.addStrip) tcpCallbacks_.addStrip(type);
    };
    forward.meterShown = [this](const std::string& track, ui::Meter* meter) {
        if (tcpCallbacks_.meterShown) tcpCallbacks_.meterShown(track, meter);
    };
    forward.meterHidden = [this](ui::Meter* meter) {
        if (tcpCallbacks_.meterHidden) tcpCallbacks_.meterHidden(meter);
    };
    // The input button's two: what to write on it, and the picker (both are the
    // app's, since it owns the engine's input list and the popup).
    forward.inputText = [this](const model::Id& id, const std::string& channels) {
        return tcpCallbacks_.inputText ? tcpCallbacks_.inputText(id, channels) : std::string{};
    };
    forward.pickInput = [this](const model::Id& id, const ui::Rect& anchor) {
        if (tcpCallbacks_.pickInput) tcpCallbacks_.pickInput(id, anchor);
    };
    forward.envelopes = [this](const model::Id& id, const ui::Rect& anchor) {
        if (tcpCallbacks_.envelopes) tcpCallbacks_.envelopes(id, anchor);
    };
    forward.fx = [this](const model::Id& id) {
        if (tcpCallbacks_.fx) tcpCallbacks_.fx(id);
    };
    forward.addFx = [this](const model::Id& id) {
        if (tcpCallbacks_.addFx) tcpCallbacks_.addFx(id);
    };
    forward.fxNeedsAttention = [this](const model::Id& id) {
        return tcpCallbacks_.fxNeedsAttention && tcpCallbacks_.fxNeedsAttention(id);
    };
    forward.modulationSource = [this](const model::EnvTarget& target, const ui::Rect& anchor) {
        if (tcpCallbacks_.modulationSource) tcpCallbacks_.modulationSource(target, anchor);
    };
    forward.menu = [this](const model::Id& id, const ui::Rect& anchor,
                          std::function<void()> rename) {
        if (tcpCallbacks_.menu) tcpCallbacks_.menu(id, anchor, std::move(rename));
    };
    forward.learn = [this](const model::Id& id, const std::string& param, const ui::Rect& anchor) {
        if (tcpCallbacks_.learn) tcpCallbacks_.learn(id, param, anchor);
    };
    forward.addSend = [this](const model::Id& from, const model::Id& to) -> Result<json::Value> {
        if (tcpCallbacks_.addSend) return tcpCallbacks_.addSend(from, to);
        return Error("gui.send", "send editing is unavailable", {}, "wire the TCP send callback");
    };
    forward.onError = [this](const Error& error) {
        if (tcpCallbacks_.onError) tcpCallbacks_.onError(error);
    };
    forward.routing = [this](const model::Id& track, const ui::Rect& anchor) {
        if (tcpCallbacks_.routing) tcpCallbacks_.routing(track, anchor);
    };
    forward.resizeTrack = [this](const model::Id& id, float height) {
        layout_.setTrackHeight(id, height);
        clampScroll();
        if (tcp_) tcp_->scrolled();
        damageViews();
    };
    forward.lanesRect = [this] {
        return tcpCallbacks_.lanesRect ? tcpCallbacks_.lanesRect() : ui::Rect{};
    };

    tcp_ = &body.emplace<TcpPanel>(layout_, view_, std::move(forward));
    tcp_->layout.width = ui::SizeRule::fixed(TcpRowGeometry::kWidth);
    launcherPane_ = &body.emplace<LauncherPane>(*this, peaks_, resolve_);
    launcherPane_->visible = false;
    auto& lanesCol = body.emplace<Node>("lanes-column");
    lanesColumn_ = &lanesCol;
    lanesCol.layout.dir = ui::Layout::Dir::Column;
    lanesCol.layout.width = ui::SizeRule::fraction();
    lanes_ = &lanesCol.emplace<Lanes>(peaks_, resolve_, layout_, view_);
    lanes_->layout.height = ui::SizeRule::fraction();
    hbar_ = &lanesCol.emplace<ui::ScrollBar>("hscroll", ui::ScrollBar::Axis::Horizontal);
    hbar_->layout.height = ui::SizeRule::fixed(ui::ScrollBar::kThickness);
    hbar_->onScroll = [this](float v) {
        Viewport nv = view_;
        nv.startSeconds = static_cast<double>(v);
        setViewport(nv);
    };
    vbar_ = &body.emplace<ui::ScrollBar>("vscroll", ui::ScrollBar::Axis::Vertical);
    vbar_->layout.width = ui::SizeRule::fixed(ui::ScrollBar::kThickness);
    vbar_->onScroll = [this](float v) {
        Viewport nv = view_;
        nv.scrollY = v;
        setViewport(nv);
    };
    // Any row-geometry change (a new session, per-track heights, vertical zoom)
    // re-clamps the scroll and refreshes both bars.
    layout_.onChanged = [this] {
        clampScroll();
        syncScrollbars();
        if (tcp_) tcp_->scrolled();
        damageViews();
    };
}

ArrangeView::~ArrangeView() { *alive_ = nullptr; }

void ArrangeView::show(const model::Session& session, const std::vector<model::Change>* changes,
                       std::uint64_t generation) {
    const auto before = layout_.session();
    const bool replaced = generation != generation_;
    if (!replaced && before.version == session.version && layout_.rebuilds() != 0) return;
    peaks_.revalidate();  // a new version may name replaced media files
    if (replaced) {
        changes = nullptr;
        gestures_->clearClipboard();
        if (root()) root()->releaseWithin(this);
        // Ids start again in each project: a selection would name other objects.
        gestures_->clearPoints();
        clearLauncherSelection();
        landing_.clear();
    }
    generation_ = generation;
    const bool rebuilt = layout_.show(session, generation);
    syncChordRow();
    syncLauncher();
    if (!landing_.empty()) {
        std::vector<model::Id> made;
        for (const Cell& cell : landing_)
            if (const auto clip = clipIn(session, cell.track, cell.scene)) made.push_back(*clip);
        landing_.clear();
        if (!made.empty()) selectClips(std::move(made));
    }
    if (rebuilt) {
        lanes_->rebuild();
        tcp_->setSession(session);
        header_->invalidate();
        clampScroll();
        syncScrollbars();
        damageViews();
        return;
    }
    auto tracks = changedObjects(before.tracks, session.tracks, changes);
    const auto changedItems = changedObjects(before.items, session.items, changes);
    auto items = changedItems;
    auto takes = changedObjects(before.takes, session.takes, changes);
    const auto envelopes = changedObjects(before.envelopes, session.envelopes, changes);
    const auto routes = changedObjects(before.routes, session.routes, changes);
    const auto midi = changedObjects(before.midi, session.midi, changes);
    const auto media = changedObjects(before.media, session.media, changes);
    const bool timing = !before.tempo.sameStorage(session.tempo) ||
                        !before.meters.sameStorage(session.meters) ||
                        before.project->timebase != session.project->timebase;
    std::set<model::Id> timebaseTracks, laneTracks, dirtyEnvelopes = envelopes;
    for (auto id : tracks) {
        const auto* old = before.tracks.find(id);
        const auto* now = session.tracks.find(id);
        if (old && now && old->timebase != now->timebase) timebaseTracks.insert(id);
        // What the items of the row wear: their track's colour, its frozen
        // mark and a master's lane mute.
        if (old && now &&
            (old->laneMute != now->laneMute || old->color != now->color ||
             old->freeze.has_value() != now->freeze.has_value()))
            laneTracks.insert(id);
    }
    // FX patch/parameter edits do not affect the TCP's chain badge.
    for (auto id : changedObjects(before.fx, session.fx, changes)) {
        const auto* old = before.fx.find(id);
        const auto* now = session.fx.find(id);
        if (!old || !now || old->bypass != now->bypass || old->offline != now->offline) {
            if (auto track = model::trackOfFx(before, id)) tracks.insert(*track);
            if (auto track = model::trackOfFx(session, id)) tracks.insert(*track);
        }
    }
    // A route's change: its target's chain mark and the lanes' "mod" cells.
    const auto modulations = changedObjects(before.modulations, session.modulations, changes);
    for (auto id : modulations)
        for (const model::Session* at : {&before, &session})
            if (const model::Modulation* m = at->modulations.find(id)) {
                if (auto track = model::trackOfFx(*at, m->target.object)) tracks.insert(*track);
                if (m->target.object.kind == model::Kind::Track) tracks.insert(m->target.object);
            }
    // A group's colour and state are tabs on its members' rows.
    const auto groups = changedObjects(before.groups, session.groups, changes);
    for (auto id : groups)
        for (const model::Session* at : {&before, &session})
            if (const model::TrackGroup* g = at->groups.find(id))
                tracks.insert(g->members.begin(), g->members.end());
    tcp_->updateSession(session, tracks, envelopes, routes, !modulations.empty());
    for (auto id : changedObjects(before.autoItems, session.autoItems, changes)) {
        if (const auto* old = before.autoItems.find(id)) dirtyEnvelopes.insert(old->envelope);
        if (const auto* now = session.autoItems.find(id)) dirtyEnvelopes.insert(now->envelope);
    }
    // A lane with no points draws its control's own value, and every lane its
    // track's colour.
    std::set<model::Id> controls = tracks;
    controls.insert(routes.begin(), routes.end());
    controls.insert(groups.begin(), groups.end());
    controls.merge(changedObjects(before.fx, session.fx, changes));
    if (before.project->playrate.rate != session.project->playrate.rate)
        controls.insert(model::kMaster);
    for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
        const TrackRow& row = layout_.rows()[i];
        if (row.lane() && (controls.contains(row.target->object) || laneTracks.contains(row.track)))
            lanes_->invalidate(lanes_->rowRect(i).intersect(lanes_->bounds()));
    }
    for (auto id : dirtyEnvelopes) {
        for (const auto* snapshot : {&before, &session})
            if (const auto* env = snapshot->envelopes.find(id))
                if (env->target.object.kind == model::Kind::Take) takes.insert(env->target.object);
        if (auto row = layout_.indexOfEnv(id))
            lanes_->invalidate(lanes_->rowRect(*row).intersect(lanes_->bounds()));
    }
    if (!media.empty() || !midi.empty())
        for (const auto* snapshot : {&before, &session})
            for (const auto& entry : snapshot->takes)
                if (entry.value->source &&
                    (media.contains(*entry.value->source) || midi.contains(*entry.value->source)))
                    takes.insert(entry.id);
    if (!takes.empty())
        for (const auto* snapshot : {&before, &session})
            for (const auto& entry : snapshot->items)
                if (std::any_of(entry.value->takes.begin(), entry.value->takes.end(),
                                [&](auto take) { return takes.contains(take); }))
                    items.insert(entry.id);
    if (timing) {
        lanes_->rebuild();
        ruler_->invalidate();
    } else {
        lanes_->updateIndex(before, items, timebaseTracks);
        for (const auto* set : {&timebaseTracks, &laneTracks})
            for (auto track : *set)
                if (auto row = layout_.indexOf(track))
                    lanes_->invalidate(lanes_->rowRect(*row).intersect(lanes_->bounds()));
        // Clear both the old and the new footprint (moves, deletion, undo).
        for (auto id : items)
            for (const auto* snapshot : {&before, &session}) {
                const auto* item = snapshot->items.find(id);
                if (!item) continue;
                const auto row = layout_.indexOf(item->track);
                if (!row) continue;
                const auto span = model::itemSpan(*snapshot, *item);
                const auto r = lanes_->rowRect(*row);
                lanes_->invalidate(ui::Rect{xAt(span.startSec), r.y,
                                            std::max(1.0f, xAt(span.endSec) - xAt(span.startSec)),
                                            r.h}
                                       .inset(-2)
                                       .intersect(lanes_->bounds()));
            }
    }
    if (before.project->mediaDir != session.project->mediaDir) lanes_->invalidate();
    const bool markers = !before.markers.sameStorage(session.markers) ||
                         !before.regions.sameStorage(session.regions) ||
                         !before.context.sameStorage(session.context);
    if (markers) ruler_->invalidate();
    bool extent = timing || markers || !timebaseTracks.empty();
    for (auto id : changedItems) {
        const auto* old = before.items.find(id);
        const auto* now = session.items.find(id);
        extent |= !old || !now ||
                  model::itemSpan(before, *old).endSec != model::itemSpan(session, *now).endSec;
    }
    if (extent) {
        clampScroll();
        syncScrollbars();
    }
}

bool ArrangeView::poll(bool force, std::chrono::steady_clock::time_point at) {
    const double now = std::chrono::duration<double, std::milli>(at.time_since_epoch()).count();
    // A drag held at an edge scrolls by the time since the last pass (capped,
    // so a stalled frame is not a jump; nothing on the scroll's first pass).
    bool scrolled = false;
    if (autoScrolling()) {
        const double seconds = edgeClock_.step(at);
        scrolled = autoScroll(seconds);
        if (scrolled || seconds == 0)
            if (ui::Root* r = root()) r->requestAnimationFrame();
    } else {
        edgeClock_.reset();
    }
    if (!transportSource_) return scrolled;
    if (!force && now - lastPollMs_ < 15.0) return scrolled;
    lastPollMs_ = now;
    const Transport t = transportSource_();
    const bool wasPlaying = transport_.playing;
    const bool rangesChanged =
        t.loopEnabled != transport_.loopEnabled || t.loopStart != transport_.loopStart ||
        t.loopEnd != transport_.loopEnd || t.punchEnabled != transport_.punchEnabled ||
        t.punchStart != transport_.punchStart || t.punchEnd != transport_.punchEnd;
    transport_ = t;
    if (rangesChanged && ruler_) ruler_->invalidate();
    if (t.seconds != playhead_) {
        setPlayhead(t.seconds);
        return true;
    }
    return scrolled || t.playing != wasPlaying;
}

void ArrangeView::setModulationOffsets(std::map<model::Id, double> offsets) {
    if (offsets == layout_.liveOffsets) return;
    layout_.liveOffsets = std::move(offsets);
    if (tcp_) tcp_->refreshModulation();
    invalidateModulatedLanes();
}

// The lanes of modulated targets: their live dot sits at the playhead.
void ArrangeView::invalidateModulatedLanes() {
    if (!lanes_ || layout_.session().modulations.empty()) return;
    for (std::size_t row = 0; row < layout_.rowCount(); ++row)
        if (const auto& target = layout_.rows()[row].target)
            if (liveOffset(layout_.session(), *target, layout_.liveOffsets) ||
                layout_.liveOffsets.empty())
                lanes_->invalidate(lanes_->rowRect(row).intersect(lanes_->bounds()));
}

void ArrangeView::setPlayhead(double seconds) {
    if (seconds == playhead_) return;
    playhead_ = seconds;
    if (lanes_) lanes_->livePlayhead = seconds;
    if (!layout_.liveOffsets.empty()) invalidateModulatedLanes();
    applyFollow();
    if (ui::Root* r = root()) r->requestAnimationFrame();
}

void ArrangeView::setLoopRange(double start, double end, bool on) {
    if (transport_.loopStart == start && transport_.loopEnd == end && transport_.loopEnabled == on)
        return;
    transport_.loopEnabled = on;
    transport_.loopStart = start;
    transport_.loopEnd = end;
    if (ruler_) ruler_->invalidate();
}

void ArrangeView::setPunchRange(double start, double end, bool on) {
    if (transport_.punchStart == start && transport_.punchEnd == end &&
        transport_.punchEnabled == on)
        return;
    transport_.punchEnabled = on;
    transport_.punchStart = start;
    transport_.punchEnd = end;
    if (ruler_) ruler_->invalidate();
}

void ArrangeView::setViewport(const Viewport& v) {
    const Viewport from = view_;
    view_ = v;
    view_.pixelsPerSecond = std::clamp(view_.pixelsPerSecond, 0.01, 200000.0);
    view_.startSeconds = std::max(0.0, view_.startSeconds);
    clampScroll();
    // A move in time other than a zoom step's lets go of the zoom anchor (zoomBy).
    if (view_.startSeconds != from.startSeconds || view_.pixelsPerSecond != from.pixelsPerSecond)
        zoomHold_.reset();
    if (tcp_ && view_.scrollY != from.scrollY) tcp_->scrolled();  // the tracks follow the lanes
    syncScrollbars();
    damageViews();
    const bool moved = view_.startSeconds != from.startSeconds ||
                       view_.pixelsPerSecond != from.pixelsPerSecond ||
                       view_.scrollY != from.scrollY;
    if (!moved || !dragging()) return;
    // The pointer is over other content now: for the drag that is a move.
    const ui::PointerEvent e = held_->last;
    if (held_->ruler)
        ruler_->handle(e);
    else
        gestures_->pointer(e);
}

float ArrangeView::scrollHeight() const { return layout_.contentHeight(); }

void ArrangeView::refreshPanelToggles() {
    if (header_) header_->refreshToggles();
}

void ArrangeView::syncScrollbars() {
    if (!hbar_ || !vbar_) return;
    hbar_->setRange(static_cast<float>(totalSeconds()), static_cast<float>(viewWidthSeconds()));
    hbar_->setValue(static_cast<float>(view_.startSeconds));
    const float shown = lanes_ ? lanes_->bounds().h : 0.0f;
    vbar_->setRange(scrollHeight(), shown);
    vbar_->setValue(view_.scrollY);
}

void ArrangeView::clampScroll() {
    const float visibleHeight = lanes_ ? lanes_->bounds().h : 0.0f;
    if (visibleHeight <= 0) return;  // not laid out yet: keep what was asked for
    const float maxScroll = std::max(0.0f, scrollHeight() - visibleHeight);
    view_.scrollY = std::clamp(view_.scrollY, 0.0f, maxScroll);
}

void ArrangeView::arrange(const ui::Canvas& canvas, const ui::Rect& r) {
    // Clamp before arranging: the rows the TCP binds must match the scroll the
    // frame will actually paint with (the visible height is known from `r`).
    const float visibleHeight =
        std::max(0.0f, r.h - rulerRows_.height() - ui::ScrollBar::kThickness);
    view_.scrollY = std::clamp(view_.scrollY, 0.0f, std::max(0.0f, scrollHeight() - visibleHeight));
    const auto width = TcpRowGeometry::width(r.w);
    header_->layout.width = tcp_->layout.width = ui::SizeRule::fixed(width);
    if (launcherPane_->visible && !launcherFull_) {
        const float maxWidth =
            std::max(LauncherColumns::kMinWidth, r.w - width - 120 - ui::ScrollBar::kThickness);
        launcherHeader_->layout.maxWidth = launcherPane_->layout.maxWidth = maxWidth;
    } else
        launcherHeader_->layout.maxWidth = launcherPane_->layout.maxWidth = 1e9f;
    ui::Node::arrange(canvas, r);
    clampScroll();  // exact, now that the children have their bounds
    syncScrollbars();
}

double ArrangeView::viewWidthSeconds() const {
    const double pps = view_.pixelsPerSecond > 0 ? view_.pixelsPerSecond : 40;
    return static_cast<double>(lanes_ ? lanes_->bounds().w : 0.0f) / pps;
}

double ArrangeView::totalSeconds() const {
    double end = 0;
    const model::Session& s = layout_.session();
    for (const auto& e : s.items) end = std::max(end, model::itemSpan(s, *e.value).endSec);
    for (const auto& e : s.regions)
        end = std::max(end, atSeconds(*s.timeMap, e.value->end, e.value->timebase));
    for (const auto& e : s.markers)
        end = std::max(end, atSeconds(*s.timeMap, e.value->pos, e.value->timebase));
    if (transport_.loopEnabled) end = std::max(end, transport_.loopEnd);
    return end + 8.0;  // margin past the session
}

void ArrangeView::damageViews() {
    ui::Rect r;
    for (ui::Node* n :
         {static_cast<ui::Node*>(lanes_), static_cast<ui::Node*>(ruler_),
          static_cast<ui::Node*>(hbar_), static_cast<ui::Node*>(vbar_),
          static_cast<ui::Node*>(launcherPane_), static_cast<ui::Node*>(launcherHeader_)})
        if (n && n->visible) r = r.unite(n->bounds());
    if (!r.empty()) invalidate(r);
}

void ArrangeView::applyFollow() {
    if (!lanes_ || follow_ == Follow::Off || dragging()) return;
    const ui::Rect a = lanes_->bounds();
    if (a.w <= 0) return;
    const float x = playheadX();
    const bool inView = x >= a.x && x <= a.right() - 4;
    Viewport v = view_;
    if (follow_ == Follow::Continuous && transport_.playing) {
        // The playhead walks to the middle, then the view scrolls under it;
        // one out of view (a seek, a loop back) is centred at once.
        const double half = static_cast<double>(a.w) / 2.0 / v.pixelsPerSecond;
        const double centred = std::max(0.0, playhead_ - half);
        if (inView && centred <= v.startSeconds) return;
        // On whole device pixels, so the view moves in whole-pixel steps:
        // ticks and text land on the same pixels from frame to frame, and each
        // waveform column keeps summarising the same stretch of audio rather
        // than a slightly shifted one (which made the waveforms wobble).
        const ui::Root* r = root();
        const double perSecond =
            v.pixelsPerSecond * static_cast<double>(r ? r->pixelRatio() : 1.0f);
        v.startSeconds = std::round(centred * perSecond) / perSecond;
    } else {  // page, and continuous while stopped: jump when the playhead leaves the view
        if (inView) return;
        v.startSeconds =
            std::max(0.0, playhead_ - static_cast<double>(a.w) * 0.25 / v.pixelsPerSecond);
    }
    setViewport(v);
}

bool ArrangeView::installOverlay(ui::Root& root) {
    if (overlayInstalled_) return true;
    overlayInstalled_ = true;
    overlay_ = root.addOverlay(std::make_unique<Playhead>(alive_));
    gestures_->installOverlay(root);
    return true;
}

ui::Node& ArrangeView::tcp() { return *tcp_; }
ui::Node& ArrangeView::ruler() { return *ruler_; }
void ArrangeView::setRulerCallbacks(RulerCallbacks callbacks) {
    ruler_->callbacks = std::move(callbacks);
}
void ArrangeView::setRulerRows(const RulerRows& rows) {
    if (rows == rulerRows_) return;
    rulerRows_ = rows;
    headerRow_->layout.height = ui::SizeRule::fixed(rulerRows_.height());
    relayout();  // the header, the lanes and the TCP below it move
    invalidate();
}
void ArrangeView::setChordRow(std::optional<bool> shown) {
    chordRowChoice_ = shown;
    syncChordRow();
}
void ArrangeView::syncChordRow() {
    RulerRows rows = rulerRows_;
    const bool shown = chordRowChoice_.value_or(!session().contextView->chords.empty());
    rows.chord = shown ? RulerRows::kChordHeight : 0;
    setRulerRows(rows);
}
bool ArrangeView::launcherShown() const {
    return launcherChoice_.value_or(!session().scenes.empty());
}
void ArrangeView::setLauncherShown(std::optional<bool> shown) {
    launcherChoice_ = shown;
    syncLauncher();
}
float ArrangeView::launcherWidth() const {
    return launcherPane_ && launcherPane_->visible ? launcherPane_->bounds().w : 0.0f;
}
float ArrangeView::launcherRoom() const {
    // The lanes keep at least this much before the pane takes the view.
    constexpr float kMinLanes = 120;
    return std::max(LauncherColumns::kMinWidth, bounds().w - TcpRowGeometry::width(bounds().w) -
                                                    ui::ScrollBar::kThickness - kMinLanes);
}
void ArrangeView::setLauncherWidth(float width, bool full) {
    launcherWidth_ = width > 0 ? std::max(width, LauncherColumns::kMinWidth) : 0.0f;
    launcherFull_ = full;
    syncLauncher();
}
void ArrangeView::dragLauncherWidth(float width) {
    // Past the room the lanes need, the pane fills the view; back under it,
    // the lanes return at the dragged width.
    const float room = launcherRoom();
    if (width >= room)
        setLauncherWidth(launcherWidth_ > 0 ? launcherWidth_ : room, true);
    else
        setLauncherWidth(width, false);
}
void ArrangeView::syncLauncher() {
    if (!launcherPane_) return;
    const bool shown = launcherShown();
    const bool full = shown && launcherFull_;
    LauncherColumns cols = launcherColumns(session());
    const float fit = std::max(LauncherColumns::kMinWidth, cols.contentWidth());
    const float width = launcherWidth_ > 0 ? launcherWidth_ : fit;
    const ui::SizeRule rule = full ? ui::SizeRule::fraction() : ui::SizeRule::fixed(width);
    const bool changed = launcherPane_->visible != shown || lanesColumn_->visible == full ||
                         launcherPane_->layout.width.value != rule.value ||
                         launcherPane_->layout.width.kind != rule.kind;
    launcherPane_->visible = launcherHeader_->visible = shown;
    launcherPane_->layout.width = launcherHeader_->layout.width = rule;
    lanesColumn_->visible = ruler_->visible = !full;
    // The scene columns scroll no further than their content needs.
    const float span = cols.contentWidth() - LauncherColumns::kArr;
    launcherScroll_ =
        std::clamp(launcherScroll_, 0.0f, std::max(0.0f, span - (width - LauncherColumns::kArr)));
    if (changed) {
        relayout();
        header_->invalidate();  // its Clips toggle
    }
    if (shown) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::selectClips(std::vector<model::Id> clips) {
    selectedCell_.reset();
    if (clips != selectedClips_) {
        selectedClips_ = std::move(clips);
        if (launcherCallbacks_.onSelection) launcherCallbacks_.onSelection(selectedClips_);
    }
    if (launcherPane_) launcherPane_->invalidate();
}
void ArrangeView::selectCell(std::optional<Cell> cell) {
    // Always told, cell or none: with a cell, a launcher cell was clicked last
    // (the app's Delete then takes clips only, and there are none).
    selectedClips_.clear();
    selectedCell_ = cell;
    if (launcherCallbacks_.onSelection) launcherCallbacks_.onSelection(selectedClips_);
    if (launcherPane_) launcherPane_->invalidate();
}
void ArrangeView::clearLauncherSelection() {
    if (selectedClips_.empty() && !selectedCell_) return;
    selectCell(std::nullopt);
}
Result<json::Value> ArrangeView::runLauncher(const std::string& command, json::Value args) {
    if (!launcherCallbacks_.run)
        return Error("gui.launcher", "the clip launcher has no command path", {},
                     "wire ArrangeView::setLauncherCallbacks");
    // Clips laid on the timeline: what they did with their keys goes to the
    // status line (gui.md §4.15).
    const bool lays =
        command == "item.add" || command == "scene.insert" || command == "arrangement.build";
    const json::Value asked = lays ? args : json::Value();
    const model::Session before = session();
    auto r = launcherCallbacks_.run(command, std::move(args));
    // Refusals reach the user with names, not ids (objectNames), and what
    // ADR-0096 M5 adds to a copy or a move in the GUI's words.
    if (!r && launcherCallbacks_.onError)
        launcherCallbacks_.onError(
            objectNames(before, modulationRefusal(before, command, r.error())));
    if (r && launcherCallbacks_.onNotice) {
        std::string notice;
        if (lays)
            if (const auto followed = followNotice(session(), command, asked, *r))
                notice = *followed;
        // Named from the session before it: a route a delete (Delete scene)
        // took with it is gone after it.
        if (const std::string mod = modulationNote(before, command, *r); !mod.empty())
            notice += (notice.empty() ? "" : " ") + mod;
        if (!notice.empty()) launcherCallbacks_.onNotice(notice);
    }
    return r;
}
void ArrangeView::setCaptureArmed(bool armed) {
    if (armed == captureArmed_) return;
    captureArmed_ = armed;
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setCaptureEnding(bool ending) {
    if (ending == captureEnding_) return;
    captureEnding_ = ending;
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setCaptureKept(std::string line) {
    if (line == captureKept_) return;
    captureKept_ = std::move(line);
    if (launcherHeader_) launcherHeader_->invalidate();
}
void ArrangeView::setLaunchRefusals(LaunchRefusals refusals) {
    if (refusals == launchRefusals_) return;
    launchRefusals_ = std::move(refusals);
    if (launcherPane_ && launcherPane_->visible) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::setLaunchState(LaunchViews views) {
    if (views == launchViews_) return;
    std::set<model::Id> held;
    for (const auto& [track, v] : views)
        if (v.plays != LaunchView::Plays::Arrangement) held.insert(track);
    if (held != layout_.heldTracks) {
        layout_.heldTracks = std::move(held);
        damageViews();
    }
    launchViews_ = std::move(views);
    if (launcherPane_ && launcherPane_->visible) {
        launcherPane_->invalidate();
        launcherHeader_->invalidate();
    }
}
void ArrangeView::addMarker() { ruler_->addMarker(); }
void ArrangeView::addRegion() { ruler_->addRegion(); }
const RulerStats& ArrangeView::rulerStats() const { return ruler_->stats; }

ui::Rect ArrangeView::rowRect(std::size_t row) const {
    return lanes_ ? lanes_->rowRect(row) : ui::Rect{};
}

ui::Rect ArrangeView::tcpRowRect(std::size_t row) const {
    return tcp_ ? tcp_->rowRect(row) : ui::Rect{};
}

json::Value ArrangeView::saveLayout() const {
    const views::Viewport& vp = viewport();
    auto v = json::Value::object({{"start_seconds", vp.startSeconds},
                                  {"pixels_per_second", vp.pixelsPerSecond},
                                  {"scroll_y", static_cast<double>(vp.scrollY)},
                                  {"row_height", static_cast<double>(trackLayout().globalHeight())},
                                  {"follow", std::string(views::followName(follow()))}});
    if (chordRowChoice_) v["chords"] = *chordRowChoice_;  // View > Chords chose
    // The clip launcher (gui.md §4.15): what View > Clip launcher chose, its
    // dragged width and whether it fills the view.
    if (launcherChoice_ || launcherWidth_ > 0 || launcherFull_ || sceneLaying_ != SceneLaying{}) {
        json::Value clips = json::Value::object();
        if (launcherChoice_) clips["shown"] = *launcherChoice_;
        if (launcherWidth_ > 0) clips["width"] = static_cast<double>(launcherWidth_);
        if (launcherFull_) clips["full"] = true;
        // How scenes are laid on the timeline (the scene menu's checks).
        if (sceneLaying_.followSong) clips["follow_song"] = true;
        if (sceneLaying_.writeContext) clips["write_context"] = true;
        v["clips"] = std::move(clips);
    }
    json::Value heights = json::Value::object();
    for (const auto& [track, h] : trackLayout().heights())
        heights[track.str()] = static_cast<double>(h);
    v["track_heights"] = std::move(heights);
    json::Value expanded = json::Value::array();  // "Show all takes"
    for (model::Id item : trackLayout().expandedItems()) expanded.push_back(item.str());
    v["expanded_takes"] = std::move(expanded);
    return v;
}

json::Value ArrangeView::saveScreenLayout() const {
    json::Value v = saveLayout();
    json::Object& saved = v.asObject();
    if (json::Value* clips = saved.find("clips"); clips && clips->isObject()) {
        clips->asObject().erase("follow_song");
        clips->asObject().erase("write_context");
        if (clips->asObject().empty()) saved.erase("clips");
    }
    return v;
}

void ArrangeView::loadScreenLayout(const json::Value& v) {
    const SceneLaying kept = sceneLaying_;
    loadLayout(v);
    sceneLaying_ = kept;
}

void ArrangeView::loadLayout(const json::Value& v) {
    views::Viewport vp = viewport();
    auto num = [&](const char* k, auto& out) {
        if (const json::Value* x = v.find(k); x && x->isNumber())
            out = static_cast<std::remove_reference_t<decltype(out)>>(x->asDouble());
    };
    num("start_seconds", vp.startSeconds);
    num("pixels_per_second", vp.pixelsPerSecond);
    num("scroll_y", vp.scrollY);
    setViewport(vp);
    if (const json::Value* rh = v.find("row_height"); rh && rh->isNumber())
        trackLayout().setGlobalHeight(static_cast<float>(rh->asDouble()));
    trackLayout().clearTrackHeights();
    if (const json::Value* th = v.find("track_heights"); th && th->isObject())
        for (const auto& m : th->asObject()) {
            const auto id = model::Id::parse(m.key);
            if (id && m.value.isNumber())
                trackLayout().setTrackHeight(*id, static_cast<float>(m.value.asDouble()));
        }
    if (const json::Value* f = v.find("follow"); f && f->isString())
        if (const auto mode = views::followFrom(f->asString())) setFollow(*mode);
    {
        const json::Value* chords = v.find("chords");
        setChordRow(chords && chords->isBool() ? std::optional<bool>(chords->asBool())
                                               : std::nullopt);
    }
    {
        // The clip launcher's entry (gui.md §4.15); none: the project decides.
        const json::Value* clips = v.find("clips");
        const json::Value* shown = clips && clips->isObject() ? clips->find("shown") : nullptr;
        const json::Value* width = clips && clips->isObject() ? clips->find("width") : nullptr;
        const json::Value* full = clips && clips->isObject() ? clips->find("full") : nullptr;
        launcherChoice_ =
            shown && shown->isBool() ? std::optional<bool>(shown->asBool()) : std::nullopt;
        setLauncherWidth(width && width->isNumber() ? static_cast<float>(width->asDouble()) : 0.0f,
                         full && full->isBool() && full->asBool());
        auto flag = [clips](const char* key) {
            const json::Value* x = clips && clips->isObject() ? clips->find(key) : nullptr;
            return x && x->isBool() && x->asBool();
        };
        sceneLaying_ = {flag("follow_song"), flag("write_context")};
    }
    trackLayout().clearTakesExpanded();
    if (const json::Value* ex = v.find("expanded_takes"); ex && ex->isArray())
        for (const json::Value& item : ex->asArray())
            if (const auto id = item.isString() ? model::Id::parse(item.asString()) : std::nullopt)
                trackLayout().setTakesExpanded(*id, true);
}

ui::Cursor ArrangeView::cursorAt(ui::Point p) const { return gestures_->cursorAt(p); }

bool ArrangeView::dragging() const {
    if (!held_) return false;
    return held_->ruler ? ruler_->dragging() : gestures_->dragging();
}

void ArrangeView::noteDrag(const ui::PointerEvent& e, bool ruler) {
    using T = ui::PointerEvent::Type;
    // The drag's own node says when it ends; an event of the other one
    // (a wheel turn over it) leaves it alone.
    const bool ends = !(ruler ? ruler_->dragging() : gestures_->dragging());
    if (ends && held_ && held_->ruler == ruler) held_.reset();
    if (ends || (e.type != T::Down && e.type != T::Move)) return;
    held_ = HeldDrag{.ruler = ruler, .last = e};
    held_->last.type = T::Move;
    if (e.type == T::Down) return;  // a press scrolls nothing until it moves
    const ui::Rect lanes = lanesRect();
    held_->vx = ui::edgeScrollSpeed(e.pos.x, lanes.x, lanes.right());
    if (!ruler && gestures_->dragCrossesRows())
        held_->vy = ui::edgeScrollSpeed(e.pos.y, lanes.y, lanes.bottom());
    if (!autoScrolling()) return;
    if (ui::Root* r = root()) r->requestAnimationFrame();  // poll advances it
}

bool ArrangeView::autoScroll(double seconds) {
    if (!dragging()) held_.reset();
    if (!autoScrolling()) return false;
    const Viewport before = view_;
    Viewport next = view_;
    next.startSeconds = std::max(
        0.0, next.startSeconds + static_cast<double>(held_->vx) * seconds / next.pixelsPerSecond);
    next.scrollY += held_->vy * static_cast<float>(seconds);
    setViewport(next);  // clamps both, and moves what is in hand along
    return view_.startSeconds != before.startSeconds || view_.scrollY != before.scrollY;
}

bool ArrangeView::onPointer(const ui::PointerEvent& e) {
    // A press on the lanes clears the launcher's selection (gui.md §4.15).
    if (e.type == ui::PointerEvent::Type::Down && lanes_ && lanes_->bounds().contains(e.pos))
        clearLauncherSelection();
    if (e.type != ui::PointerEvent::Type::Wheel) {
        const bool handled = gestures_->pointer(e);
        noteDrag(e, false);
        return handled;
    }
    // The mouse map says what the wheel does: over the TCP its tcp.wheel
    // bindings (plain scrolls the tracks, Ctrl and Alt resize them), over the
    // lanes and the ruler its arrange.wheel ones (plain zooms at the project
    // cursor or the pointer, Shift scrolls in time, Ctrl scrolls the tracks,
    // Alt resizes every track). A sideways wheel scrolls in time where the
    // wheel would zoom.
    Viewport v = view_;
    const bool overTracks =
        (tcp_ && tcp_->bounds().contains(e.pos)) ||
        (launcherPane_ && launcherPane_->visible && launcherPane_->bounds().contains(e.pos));
    const std::string_view behaviour =
        gestures_->mouse.behaviour(overTracks ? "tcp.wheel" : "arrange.wheel", e.mods);
    if (behaviour == "resize_all") {
        std::optional<std::size_t> anchor;
        float fraction = 0;
        for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
            const auto row = rowRect(i);
            if (row.y <= e.pos.y && e.pos.y < row.bottom()) {
                anchor = i;
                fraction = (e.pos.y - row.y) / row.h;
                break;
            }
        }
        // Keep fractional/trackpad deltas: one wheel notch is eight design units.
        layout_.adjustAllTrackHeights(e.wheelY * 8.0f);
        if (anchor)
            v.scrollY = layout_.yOf(*anchor) + fraction * layout_.heightOf(*anchor) -
                        (e.pos.y - lanesRect().y);
        setViewport(v);  // clamps at the timeline's top/end when the anchor cannot hold
        return true;
    }
    if (behaviour == "scroll") {  // vertical scroll
        v.scrollY -= e.wheelY * layout_.globalHeight();
    } else if (behaviour == "scroll_time" || e.wheelX != 0) {  // horizontal scroll
        const float dx = e.wheelX != 0 ? e.wheelX : e.wheelY;
        v.startSeconds =
            std::max(0.0, v.startSeconds - static_cast<double>(dx) * 60.0 / v.pixelsPerSecond);
    } else {  // horizontal zoom, held still at the anchor
        // The anchor goes with the follow mode (gui.md §4.3): the project
        // cursor (the playhead, the transport position) while the view follows
        // it, the mouse pointer when following is off. A cursor outside the
        // lanes' view has nothing to hold still: zoom at the pointer then, as
        // the cursor would otherwise slide out of reach.
        const ui::Rect lanes = lanesRect();
        const double factor = std::pow(1.25, static_cast<double>(e.wheelY));
        if (follow_ != Follow::Off) {
            const float cursorX = playheadX();
            if (cursorX >= lanes.x && cursorX <= lanes.right()) {
                zoomBy(factor, playhead_, cursorX - lanes.x, true);
                return true;
            }
        }
        // Over the TCP the pointer's x is not a time: hold the lanes' left edge.
        const float x = overTracks ? lanes.x : e.pos.x;
        zoomBy(factor, timeAt(x), x - lanes.x, false);
        return true;
    }
    setViewport(v);
    return true;
}

// Horizontal zoom by `factor`, holding `seconds` at `offset` design units
// into the lanes. The timeline's start is a wall: zooming out with the anchor
// near it pulls the anchor left on screen. While nothing but zooming has moved
// the view in time since and the anchor is the same (the same cursor time, or
// a pointer that has not moved), a step keeps the place the anchor first held
// rather than where the wall pushed it, so zooming back in brings it back to
// where it was (as REAPER does).
void ArrangeView::zoomBy(double factor, double seconds, float offset, bool cursor) {
    const float given = offset;
    if (zoomHold_ && zoomHold_->cursor == cursor &&
        (cursor ? zoomHold_->seconds == seconds : zoomHold_->given == given)) {
        seconds = zoomHold_->seconds;
        offset = zoomHold_->offset;
    }
    Viewport v = view_;
    v.pixelsPerSecond = std::clamp(v.pixelsPerSecond * factor, 0.01, 200000.0);
    v.startSeconds = std::max(0.0, seconds - static_cast<double>(offset) / v.pixelsPerSecond);
    setViewport(v);
    zoomHold_ = ZoomHold{seconds, offset, given, cursor};
}

void ArrangeView::zoomStep(bool in) {
    const double zoom = 1.25;
    zoomBy(in ? zoom : 1 / zoom, playhead_, playheadX() - lanesRect().x, true);
}

std::string_view followName(Follow f) {
    switch (f) {
        case Follow::Off:
            return "off";
        case Follow::Page:
            return "page";
        case Follow::Continuous:
            return "continuous";
    }
    return "page";
}

std::optional<Follow> followFrom(std::string_view name) {
    if (name == "off") return Follow::Off;
    if (name == "page") return Follow::Page;
    if (name == "continuous") return Follow::Continuous;
    return std::nullopt;
}

}  // namespace supple::views
