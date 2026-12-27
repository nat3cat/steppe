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
    explicit Playhead(const ArrangeView& view) : Node("playhead"), view_(view) {}
    // The overlay's children are arranged with their own bounds, so take the
    // parent's (the full window).
    void arrange(const ui::Canvas&, const ui::Rect&) override {
        if (parent()) setBounds(parent()->bounds());
    }
    void paint(ui::Canvas& c) override {
        if (!view_.visibleInTree()) return;
        const ui::Rect a = view_.lanesRect();
        if (a.empty()) return;
        const float x = view_.playheadX();
        if (x < a.x - 1 || x > a.right() + 1) return;
        const ui::Color col = c.theme().color("accent");
        const auto left = std::round(x);
        const float y = a.y - view_.rulerRows().height() + view_.rulerRows().beat - 10;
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
    const ArrangeView& view_;
};

// The tracks whose header in the track panel shows something else.
std::set<model::Id> changedHeaders(const model::Session& before, const model::Session& now,
                                   std::set<model::Id> tracks,
                                   const std::vector<model::Change>* changes) {
    // An effect's patch does not affect the chain badge.
    for (auto id : changedObjects(before.fx, now.fx, changes)) {
        const auto *was = before.fx.find(id), *is = now.fx.find(id);
        if (was && is && was->bypass == is->bypass && was->offline == is->offline) continue;
        for (const model::Session* at : {&before, &now})
            if (const auto track = model::trackOfFx(*at, id)) tracks.insert(*track);
    }
    // A route's change: its target's chain mark and the lanes' "mod" cells.
    for (auto id : changedObjects(before.modulations, now.modulations, changes))
        for (const model::Session* at : {&before, &now})
            if (const model::Modulation* m = at->modulations.find(id)) {
                if (auto track = model::trackOfFx(*at, m->target.object)) tracks.insert(*track);
                if (m->target.object.kind == model::Kind::Track) tracks.insert(m->target.object);
            }
    // A group's colour and state are tabs on its members' rows.
    for (auto id : changedObjects(before.groups, now.groups, changes))
        for (const model::Session* at : {&before, &now})
            if (const model::TrackGroup* g = at->groups.find(id))
                tracks.insert(g->members.begin(), g->members.end());
    return tracks;
}

// The envelopes that draw something else: their own points, or their items.
std::set<model::Id> changedEnvelopes(const model::Session& before, const model::Session& now,
                                     const std::vector<model::Change>* changes) {
    auto out = changedObjects(before.envelopes, now.envelopes, changes);
    for (auto id : changedObjects(before.autoItems, now.autoItems, changes))
        for (const model::Session* at : {&before, &now})
            if (const auto* item = at->autoItems.find(id)) out.insert(item->envelope);
    return out;
}

// The items to draw again: those that changed, and those with a take that did
// (its media, its notes or an envelope of its own).
std::set<model::Id> redrawnItems(const model::Session& before, const model::Session& now,
                                 std::set<model::Id> items, const std::set<model::Id>& envelopes,
                                 const std::vector<model::Change>* changes) {
    auto takes = changedObjects(before.takes, now.takes, changes);
    auto sources = changedObjects(before.midi, now.midi, changes);
    sources.merge(changedObjects(before.media, now.media, changes));
    for (const model::Session* at : {&before, &now}) {
        for (auto id : envelopes)
            if (const auto* env = at->envelopes.find(id);
                env && env->target.object.kind == model::Kind::Take)
                takes.insert(env->target.object);
        if (!sources.empty())
            for (const auto& take : at->takes)
                if (take.value->source && sources.contains(*take.value->source))
                    takes.insert(take.id);
    }
    if (!takes.empty())
        for (const model::Session* at : {&before, &now})
            for (const auto& item : at->items)
                if (std::ranges::any_of(item.value->takes,
                                        [&](auto take) { return takes.contains(take); }))
                    items.insert(item.id);
    return items;
}

// Where the last item, region or marker ends, in seconds.
double contentEnd(const model::Session& s) {
    double end = 0;
    for (const auto& e : s.items) end = std::max(end, model::itemSpan(s, *e.value).endSec);
    for (const auto& e : s.regions)
        end = std::max(end, atSeconds(*s.timeMap, e.value->end, e.value->timebase));
    for (const auto& e : s.markers)
        end = std::max(end, atSeconds(*s.timeMap, e.value->pos, e.value->timebase));
    return end;
}

}  // namespace

ArrangeView::ArrangeView(peaks::PeakService& peaks, Resolve resolve, TransportSource transport,
                         Selection* selection)
    : Node("arrange", ui::Role::Custom),
      peaks_(peaks),
      resolve_(std::move(resolve)),
      transportSource_(std::move(transport)),
      ownSelection_(selection ? nullptr : std::make_unique<Selection>()),
      selection_(selection ? *selection : *ownSelection_) {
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
    tcp_ = &body.emplace<TcpPanel>(layout_, view_, selection_);
    setTcpCallbacks({});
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

ArrangeView::~ArrangeView() = default;

void ArrangeView::mediaChanged() {
    peaks_.revalidate();
    damageViews();
}

void ArrangeView::rename(const Selection::Renamed& now) {
    if (root()) root()->cancelWithin(this);
    layout_.rename(now);
    tcp_->rename(now);
    gestures_->renamePoints(now);
    const auto renamed = [&](const Cell& cell) -> std::optional<Cell> {
        const auto track = now(cell.track), scene = now(cell.scene);
        return track && scene ? std::optional(Cell{*track, *scene}) : std::nullopt;
    };
    if (selectedCell_) selectedCell_ = renamed(*selectedCell_);
    for (const Cell& cell : std::exchange(landing_, {}))
        if (const auto here = renamed(cell)) landing_.push_back(*here);
}

std::function<bool(const std::string&)> ArrangeView::about(
    model::Id id, std::function<bool(model::Id, const std::string&)> submit) {
    return [this, id, now = noteIds(), submit = std::move(submit)](const std::string& text) {
        if (const auto here = now(id)) return submit(*here, text);
        if (gestures_->onNotice) gestures_->onNotice(Selection::kNotHere);
        return true;
    };
}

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
        leaveLauncher();
        landing_.clear();
    }
    generation_ = generation;
    contentEnd_.reset();
    if (!before.scenes.sameStorage(session.scenes) || !before.clips.sameStorage(session.clips))
        launcherGrid_ = LauncherGrid(session);
    const bool rebuilt = layout_.show(session, generation);
    syncChordRow();
    syncLauncher();
    selectLanded();
    if (rebuilt) {
        lanes_->rebuild();
        tcp_->setSession(session);
        header_->invalidate();
        clampScroll();
        syncScrollbars();
        damageViews();
        return;
    }
    showChanges(before, changes);
}

// The clips a drop, a paste or a duplicate made, once they are there.
void ArrangeView::selectLanded() {
    if (landing_.empty()) return;
    std::vector<model::Id> made;
    for (const Cell& cell : std::exchange(landing_, {}))
        if (const auto clip = launcherGrid_.clip(cell.track, cell.scene)) made.push_back(*clip);
    if (!made.empty()) selectClips(std::move(made));
}

// Redraws what differs between `before` and the session shown now, whose rows
// are the same.
void ArrangeView::showChanges(const model::Session& before,
                              const std::vector<model::Change>* changes) {
    const model::Session& session = this->session();
    const auto tracks = changedObjects(before.tracks, session.tracks, changes);
    const auto routes = changedObjects(before.routes, session.routes, changes);
    const auto items = changedObjects(before.items, session.items, changes);
    const auto envelopes = changedEnvelopes(before, session, changes);
    std::set<model::Id> timebaseTracks, laneTracks;
    for (auto id : tracks) {
        const auto* old = before.tracks.find(id);
        const auto* now = session.tracks.find(id);
        if (!old || !now) continue;
        if (old->timebase != now->timebase) timebaseTracks.insert(id);
        // What the items of the row wear: their track's colour, its frozen
        // mark and a master's lane mute.
        if (old->laneMute != now->laneMute || old->color != now->color ||
            old->freeze.has_value() != now->freeze.has_value())
            laneTracks.insert(id);
    }
    const auto headers = changedHeaders(before, session, tracks, changes);
    tcp_->updateSession(session, headers, routes);
    damageLanes(before, headers, laneTracks, envelopes, changes);

    const bool timing = !before.tempo.sameStorage(session.tempo) ||
                        !before.meters.sameStorage(session.meters) ||
                        before.project->timebase != session.project->timebase;
    if (timing) {
        lanes_->rebuild();
        ruler_->invalidate();
    } else {
        const auto drawn = redrawnItems(before, session, items, envelopes, changes);
        lanes_->updateIndex(before, drawn, timebaseTracks);
        for (const auto* set : {&timebaseTracks, &laneTracks})
            for (auto track : *set)
                if (auto row = layout_.indexOf(track)) damageRow(*row);
        damageItems(before, drawn);
    }
    if (before.project->mediaDir != session.project->mediaDir) lanes_->invalidate();
    const bool markers = !before.markers.sameStorage(session.markers) ||
                         !before.regions.sameStorage(session.regions) ||
                         !before.context.sameStorage(session.context);
    if (markers) ruler_->invalidate();
    const bool extent =
        timing || markers || !timebaseTracks.empty() || std::ranges::any_of(items, [&](auto id) {
            const auto* old = before.items.find(id);
            const auto* now = session.items.find(id);
            return !old || !now ||
                   model::itemSpan(before, *old).endSec != model::itemSpan(session, *now).endSec;
        });
    if (extent) {
        clampScroll();
        syncScrollbars();
    }
}

void ArrangeView::damageRow(std::size_t row) {
    lanes_->invalidate(lanes_->rowRect(row).intersect(lanes_->bounds()));
}

// The automation lanes: a changed envelope's, one without points on a control
// that changed (it draws the control's own value), and every one of a track
// whose colour did.
void ArrangeView::damageLanes(const model::Session& before, const std::set<model::Id>& headers,
                              const std::set<model::Id>& laneTracks,
                              const std::set<model::Id>& envelopes,
                              const std::vector<model::Change>* changes) {
    const model::Session& session = this->session();
    std::set<model::Id> controls = headers;
    controls.merge(changedObjects(before.routes, session.routes, changes));
    controls.merge(changedObjects(before.groups, session.groups, changes));
    controls.merge(changedObjects(before.fx, session.fx, changes));
    if (before.project->playrate.rate != session.project->playrate.rate)
        controls.insert(model::kMaster);
    for (std::size_t i = 0; i < layout_.rowCount(); ++i) {
        const TrackRow& row = layout_.rows()[i];
        if (row.lane() && (controls.contains(row.target->object) || laneTracks.contains(row.track)))
            damageRow(i);
    }
    for (auto id : envelopes)
        if (auto row = layout_.indexOfEnv(id)) damageRow(*row);
}

// Both the old and the new footprint (moves, deletion, undo).
void ArrangeView::damageItems(const model::Session& before, const std::set<model::Id>& items) {
    const model::Session& session = this->session();
    for (auto id : items)
        for (const auto* at : {&before, &session}) {
            const auto* item = at->items.find(id);
            const auto row = item ? layout_.indexOf(item->track) : std::nullopt;
            if (!row) continue;
            const auto span = model::itemSpan(*at, *item);
            const float left = xAt(span.startSec), width = xAt(span.endSec) - left;
            const ui::Rect r = lanes_->rowRect(*row);
            lanes_->invalidate(ui::Rect{left, r.y, std::max(1.0f, width), r.h}.inset(-2).intersect(
                lanes_->bounds()));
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

// Also while the curves hold still: a control let go of shows its curve again.
void ArrangeView::setAutomatedControls(AutomatedControls now) {
    if (now.empty() && layout_.automated.empty()) return;
    std::swap(layout_.automated, now);
    if (tcp_) tcp_->refreshLevels(now);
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
    // Asked on every scroll, so each frame while the view follows the song.
    if (!contentEnd_) contentEnd_ = contentEnd(layout_.session());
    const double end =
        transport_.loopEnabled ? std::max(*contentEnd_, transport_.loopEnd) : *contentEnd_;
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

void ArrangeView::installOverlay(ui::Root& root) {
    if (overlay_) return;
    overlay_ = root.addOverlay(std::make_unique<Playhead>(*this));
    gestures_->installOverlay(root);
}

ui::Node& ArrangeView::tcp() { return *tcp_; }
void ArrangeView::setTcpCallbacks(TcpCallbacks callbacks) {
    callbacks.resizeTrack = [this](const model::Id& id, float height) {
        layout_.setTrackHeight(id, height);
    };
    tcp_->setCallbacks(std::move(callbacks));
}
const TcpCallbacks& ArrangeView::tcpCallbacks() const { return tcp_->callbacks(); }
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
ui::Rect ArrangeView::rowRect(std::size_t row) const {
    return lanes_ ? lanes_->rowRect(row) : ui::Rect{};
}
std::optional<std::size_t> ArrangeView::rowAt(float y) const {
    for (std::size_t row = 0; row < layout_.rowCount(); ++row)
        if (const ui::Rect r = rowRect(row); y >= r.y && y < r.bottom()) return row;
    return std::nullopt;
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
    v["audio_grid"] = gestures_->audioGrid;
    // The clip launcher: what View > Clip launcher chose, its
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
    saved.erase("audio_grid");
    if (json::Value* clips = saved.find("clips"); clips && clips->isObject()) {
        clips->asObject().erase("follow_song");
        clips->asObject().erase("write_context");
        if (clips->asObject().empty()) saved.erase("clips");
    }
    return v;
}

void ArrangeView::loadScreenLayout(const json::Value& v) {
    const SceneLaying kept = sceneLaying_;
    const double grid = gestures().audioGrid;
    loadLayout(v);
    sceneLaying_ = kept;
    gestures().audioGrid = grid;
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
    if (const json::Value* grid = v.find("audio_grid"); grid && grid->isNumber())
        for (const GridChoice& each : kAudioGrids)
            if (std::abs(each.beats - grid->asDouble()) < 1e-6) gestures().audioGrid = each.beats;
    if (const json::Value* f = v.find("follow"); f && f->isString())
        if (const auto mode = views::followFrom(f->asString())) setFollow(*mode);
    {
        const json::Value* chords = v.find("chords");
        setChordRow(chords && chords->isBool() ? std::optional<bool>(chords->asBool())
                                               : std::nullopt);
    }
    {
        // The clip launcher's entry; none: the project decides.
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
    // A press on the lanes clears the launcher's selection.
    if (e.type == ui::PointerEvent::Type::Down && lanes_ && lanes_->bounds().contains(e.pos))
        leaveLauncher();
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
        // The anchor goes with the follow mode: the project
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
