// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's space (docs/specs/gui-editors.md#racks): a plain background where
// modules sit anywhere, drawn from a RackScene. Middle-drag or Space-drag
// pans, the wheel scrolls, Ctrl+wheel zooms at the pointer (10-400 %).
// Modules are dragged by their body, selected by a click, Ctrl+click or a
// marquee, and move together. Jacks are circles in their signal's colour,
// lit by level; a drag from one draws a cable to a jack of the other
// direction or a knob. Cables sag and sit above the modules. Knobs drag
// vertically (Shift: fine) and show their modulated value as an arc.
//
// The node only draws and gestures; what an edit means is the window's
// (Host), which dispatches commands.
#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "rack/rack_face.h"
#include "rack/rack_scene.h"
#include "supple/ui/controls.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/node.h"
#include "supple/views/selection.h"

namespace supple::gui {

class RackSpace : public ui::Node {
  public:
    // What the space shows: the space point at its top-left, and the zoom.
    struct View {
        double x = 0, y = 0, zoom = 1;
        bool operator==(const View&) const = default;
    };
    static constexpr double kMinZoom = 0.1, kMaxZoom = 4.0;
    // Below this zoom the faces' small words go, and each module's name is
    // drawn at a readable size over it instead.
    static constexpr double kWordsZoom = 0.55;

    struct Move {
        model::Id module;
        double x = 0, y = 0;  // its new top-left
    };
    // A cable's end that hangs on the pointer: an output, or an input or
    // parameter it was drawn backwards from.
    struct LooseEnd {
        model::CableEnd from;
        bool output = true;
    };
    // What the gestures mean: the window's. `step` names the undo step the
    // edits of one drag share (empty: a step of its own).
    class Host {
      public:
        virtual void moveModules(const std::vector<Move>& moves) = 0;  // one undo step
        virtual void setParams(model::Id module, const std::vector<ModuleFace::Edit>& edits,
                               const std::string& step) = 0;
        virtual void setAmount(model::Id cable, double amount, const std::string& step) = 0;
        // A cable from `from` (an output) to `to` (an input or a parameter),
        // in place of `replace`.
        virtual void connect(const model::CableEnd& from, const model::CableEnd& to,
                             std::optional<model::Id> replace) = 0;
        virtual void disconnect(model::Id cable) = 0;
        // A cable from `from` dropped on a plugin module's body: which of its
        // plug-in's parameters it modulates is asked.
        virtual void pickParam(const model::CableEnd& from, model::Id module,
                               std::optional<model::Id> replace, ui::Point at) = 0;
        // Adds a module where the pointer is (window and space points): typed
        // into the space (`text`, the first letters), a double-click on it, or
        // a new cable let go on nothing, which the module then takes.
        virtual void quickAdd(ui::Point at, ui::Point space, const std::string& text,
                              std::optional<LooseEnd> cable) = 0;
        virtual void openModule(model::Id module) = 0;  // a plugin module, clicked
        // Right-clicks; a module is selected first.
        virtual void moduleMenu(model::Id module, ui::Point at) = 0;
        virtual void apartMenu(model::Id module, ui::Point at) = 0;  // its tag, clicked
        virtual void paramMenu(model::Id module, int param, ui::Point at) = 0;
        virtual void cableMenu(model::Id cable, ui::Point at) = 0;
        virtual void spaceMenu(ui::Point at, ui::Point space) = 0;
        // The selection's keys, and a paste at a space point.
        virtual void copySelected() = 0;
        virtual void cutSelected() = 0;
        virtual void duplicateSelected() = 0;
        virtual void deleteSelected() = 0;
        virtual void pasteAt(ui::Point space) = 0;
        virtual void selectionChanged() = 0;
        virtual void viewChanged(const View& view) = 0;
        virtual void spaceTapped() = 0;  // Space pressed and released without a drag
        // The start hint's links: add a module, or start from a patch.
        virtual void start(bool patch) = 0;

      protected:
        ~Host() = default;
    };

    explicit RackSpace(Host& host);

    // The rack to draw. Selection and gestures on modules that stay are kept.
    void setScene(RackScene scene);
    const RackScene& scene() const { return scene_; }
    RackScene& scene() { return scene_; }
    // New telemetry was read into the scene's modules: repaint.
    void telemetryChanged() { invalidate(); }
    // The modules whose outputs feed cables that cross `seen` (space units),
    // wherever the modules are: their telemetry makes those cables glow.
    std::vector<model::Id> cableSources(const ui::Rect& seen) const;

    const View& view() const { return view_; }
    void setView(View v);
    // Zoom `factor` around a window point (the pointer), or the middle.
    void zoomAt(ui::Point at, double factor);
    void zoomBy(double factor) { zoomAt(middle(), factor); }
    ui::Point middle() const;  // window
    // Everything in view, at most 100 % (an empty rack: the origin at 100 %).
    void frameAll();
    // `ids` filling the view, at most 150 % (F: the selection).
    void frame(const std::set<model::Id>& ids);
    // Where a paste goes: the pointer's space point when it is over the
    // space, else the middle of the view.
    ui::Point pastePoint() const;
    // `ids` in view: centred (zoomed out as far as they need) unless they are.
    void reveal(const std::set<model::Id>& ids);
    // reveal(ids) now, or once the space has its size (a window just opened).
    void revealWhenLaidOut(std::set<model::Id> ids) {
        if (bounds().empty())
            revealOnLayout_ = std::move(ids);
        else
            reveal(ids);
    }
    // frameAll() once the space has its size (before its first layout).
    void frameAllWhenLaidOut() {
        if (bounds().empty())
            frameOnLayout_ = true;
        else
            frameAll();
    }
    void arrange(const ui::Canvas& canvas, const ui::Rect& bounds) override;
    // The modules' space rectangle that is visible (for telemetry watching).
    ui::Rect visibleSpace() const;
    ui::Point toSpace(ui::Point window) const;
    ui::Point toWindow(ui::Point space) const;

    const std::set<model::Id>& selection() const { return selection_; }
    void select(std::set<model::Id> ids);
    // Before setScene() of a project in which the objects have other ids: a drag ends.
    void rename(const views::Selection::Renamed& now);
    // Optional subtitle below the patch cable in an empty workspace.
    void setEmptyText(std::string text);
    // Module and patch shortcuts, also shown below a rack's own Outs and Ins.
    void setStartHint(bool on);
    bool startHint() const { return startHint_; }
    // Tests: where a link is (window), once painted.
    std::optional<ui::Point> startLinkAt(bool patch) const;

    // A browser drag that is over the space (a type id), for the drop's ghost.
    void dragTypeOver(const std::string& name, std::optional<ui::Point> window);

    // --- for tests: a module's control or jack in window coordinates.
    std::optional<ui::Point> jackAt(model::Id module, const std::string& key, bool output) const;
    std::optional<ui::Point> controlAt(model::Id module, const std::string& key) const;
    std::optional<ui::Point> bodyAt(model::Id module) const;  // a point on its body
    // A plugin module's socket for its plug-in's parameter `key`.
    std::optional<ui::Point> socketAt(model::Id module, const std::string& key) const;
    // A point in view on a cable, clear of the modules, as near halfway as it can.
    std::optional<ui::Point> cableAt(model::Id cable) const;
    std::optional<ui::Point> apartAt(model::Id module) const;  // its tag, if it has one
    // The label a hovered socket or parameter cable shows ("" for none).
    std::string hoverText() const;
    std::string valueText() const override;

    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    // The move cursor while modules are in hand or the space is being panned.
    ui::Cursor cursorAt(ui::Point p) const override;
    // Edge scroll: modules in hand, a cable in hand or a
    // marquee held within the zone at an edge of the space, or past it, pan
    // the view that way at the arrange view's speeds, and what is in hand
    // stays under the pointer. True while such a drag is held at an edge;
    // autoScroll advances it by `seconds` and is true when the view moved
    // (the rack window's tick calls it with the pass's time step).
    bool autoScrolling() const;
    bool autoScroll(double seconds);
    bool onKey(const ui::KeyEvent& e) override;
    bool onKeyUp(const ui::KeyEvent& e) override;
    bool onText(std::string_view text) override;
    bool coalescesDrag() const override;

  private:
    struct Hit {
        enum class Kind { None, Body, Control, Jack, Ring, Display, Socket, Apart };
        Kind kind = Kind::None;
        std::size_t module = 0;
        std::size_t item = 0;            // in the module's face; Socket: in its mods
        std::optional<model::Id> cable;  // Ring, Socket: the modulation cable
    };
    Hit hitAt(ui::Point space) const;
    bool words() const { return view_.zoom >= kWordsZoom; }
    double zoomToFit(const ui::Rect& r) const;
    void paintNames(ui::Canvas& c) const;  // below kWordsZoom
    std::optional<ui::Rect> boundsOf(const std::set<model::Id>& ids) const;
    void centreOn(const ui::Rect& r, double zoom);
    ui::Point pointerOrMiddle() const;  // window
    void nudge(double dx, double dy);
    std::optional<std::size_t> cableNear(ui::Point space) const;
    void paintModule(ui::Canvas& c, const RackScene::Module& m, bool selected, bool hot) const;
    void paintLabels(ui::Canvas& c, const RackScene::Module& m,
                     std::optional<std::size_t> hotItem) const;
    // `lit`: under the pointer or in the hand.
    void paintKnob(ui::Canvas& c, const RackScene::Module& m, const rack::PanelItem& item,
                   const rack::sd::ParamModel& p, double v, bool lit) const;
    void paintModulation(ui::Canvas& c, const RackScene::Module& m, const rack::PanelItem& item,
                         const rack::sd::ParamModel& p, double v) const;
    void paintJack(ui::Canvas& c, const RackScene::Module& m, const rack::PanelItem& item,
                   bool hot) const;
    void paintItem(ui::Canvas& c, const RackScene::Module& m, const rack::PanelItem& item,
                   std::size_t index, bool hot) const;
    void paintCables(ui::Canvas& c) const;
    void paintCable(ui::Canvas& c, const RackScene::Cable& cable, float alpha) const;
    bool cableInFocus(std::size_t cable) const;
    float cableGlow(const RackScene::Cable& cable) const;
    void paintSockets(ui::Canvas& c, const RackScene::Module& m) const;
    void paintHover(ui::Canvas& c) const;
    ui::Color cableColor(const ui::Theme& t, const RackScene::Cable& k) const;
    // The hovered parameter cable or latency detail, and where (space).
    struct HoverNote {
        std::string text;
        ui::Point at;
    };
    std::optional<HoverNote> hoverNote() const;
    double jackLevel(const RackScene::Module& m, const rack::PanelItem& item) const;
    // How strong `src`'s output `out` is, 0..1, from its telemetry or, out of
    // view, its measured level.
    double outputLevel(const RackScene::Module& src, int out) const;
    model::CableEnd endOf(const RackScene::Module& m, const rack::PanelItem& item) const;
    // The module's display copy (made on first use; null without draw() or
    // pointer()), and pointer() run on it with a window point.
    ModuleFace* faceOf(const RackScene::Module& m) const;
    struct DisplayEvent {
        script::PointerAction action;
        ui::Point at;          // window
        ui::Point moved = {};  // window units since the last one
        double wheel = 0;
        bool doubleClick = false;
        unsigned mods = 0;
        std::string step = {};  // the undo step of what it changes
    };
    void tellDisplay(model::Id module, const DisplayEvent& event);
    void leaveDisplay();  // the display under the pointer hears it go
    std::string nextStep(const char* what, model::Id id);

    // What a press has in hand.
    struct Pan {};
    struct Marquee {
        std::set<model::Id> before;  // with Ctrl or Shift: the selection it adds to
    };
    struct MoveModules {
        model::Id pressed;
        std::map<model::Id, ui::Point> origins;  // each module's place at the press
    };
    // A control's position (0..1) or a modulation cable's amount under a
    // vertical drag: `held` at the drag's start, `now` where it is.
    struct Turn {
        double held = 0, now = 0;
        std::string step;
    };
    struct TurnControl : Turn {
        model::Id module;
        std::size_t item = 0;  // in the module's face
    };
    struct SetAmount : Turn {
        model::Id cable;
        bool fraction = false;  // a plug-in parameter's: a fraction of its range
    };
    struct DrawCable {
        model::CableEnd from;
        bool fromOutput = true;
        std::optional<model::Id> replace;  // the cable it moves, picked up at its input
    };
    struct PlayDisplay {
        model::Id module;
        std::string step;
    };
    struct Drag {
        ui::Point start, last;  // window
        // The press in the space. Modules in hand, a marquee's corner and a
        // pan measure from it, so they hold when the view scrolls or zooms
        // under the drag.
        ui::Point at;
        unsigned mods = 0;
        std::variant<Pan, Marquee, MoveModules, TurnControl, SetAmount, DrawCable, PlayDisplay>
            what;
        bool moved = false;
    };
    template <class T>
    const T* inHand() const {
        return drag_ ? std::get_if<T>(&drag_->what) : nullptr;
    }
    template <class T>
    T* inHand() {
        return drag_ ? std::get_if<T>(&drag_->what) : nullptr;
    }
    bool turning(const RackScene::Module& m, std::size_t item) const;
    void hold(const ui::PointerEvent& press, decltype(Drag::what) what);
    void keepDrag(RackScene& next);  // through a new scene
    void wheel(const ui::PointerEvent& e);
    void hoverAt(const ui::PointerEvent& e);
    void press(const ui::PointerEvent& e);
    void pressOn(const Hit& h, const ui::PointerEvent& e);
    void pressControl(const Hit& h, const ui::PointerEvent& e);
    void openMenuAt(const Hit& h, ui::Point at);
    void moveDrag(ui::Point to, unsigned mods);
    void rebase(Turn& turn, ui::Point from, unsigned mods);
    void turnControl(TurnControl& turn, ui::Point from, unsigned mods);
    void turnAmount(SetAmount& turn, ui::Point from, unsigned mods);
    void endDrag(bool commit);
    void clickModule(model::Id module, unsigned mods);
    void dropCable(const DrawCable& cable, ui::Point at);
    void paintDrawnCable(ui::Canvas& c, const DrawCable& drawn) const;

    Host& host_;
    RackScene scene_;
    // Displays: each drawing module's copy, made when first painted.
    mutable std::map<model::Id, std::unique_ptr<ModuleFace>> faces_;
    View view_;
    std::set<model::Id> selection_;
    std::optional<model::Id> hot_;  // the module under the pointer
    std::optional<std::size_t> hotCable_;
    std::optional<ui::Point> pointer_;  // window
    std::string emptyText_;
    bool startHint_ = false;
    ui::Rect startLinks_[2];       // window, as last painted (empty: not shown)
    std::optional<int> startHot_;  // the link under the pointer
    std::optional<int> startLinkAt(ui::Point window) const;
    std::string dropName_;
    std::optional<ui::Point> dropAt_;
    std::optional<Drag> drag_;
    int steps_ = 0;  // undo steps named so far
    void noteDragEdge();
    bool edgeDrag() const;           // a drag that scrolls at the edges
    float edgeVx_ = 0, edgeVy_ = 0;  // window units per second
    bool spaceHeld_ = false, spaceUsed_ = false, frameOnLayout_ = false;
    std::set<model::Id> revealOnLayout_;  // revealWhenLaidOut's, until then
    // pointer(): the display under the pointer (it hears Leave when it goes),
    // and the wheel's burst.
    std::optional<model::Id> displayHot_;
    ui::Point displayLast_;
    std::optional<model::Id> wheelModule_;
    std::chrono::steady_clock::time_point wheelAt_;
    std::string wheelStep_;
};

}  // namespace supple::gui
