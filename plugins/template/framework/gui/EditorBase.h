// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What a product's editor derives from.
//
// A product editor builds its controls in its constructor (ui().knob(...)),
// draws the panel in paint(), and may react to telemetry. Everything else --
// input routing, gestures, keyboard focus, menus, text entry, repaint
// decisions, meter ballistics, fonts -- is here and in Ui.
//
// Repaint is decided in idle(), which Window calls on every timer tick
// whether or not anything was drawn: telemetry is drained there, and a
// parameter the host changed is noticed by comparing against what was last
// drawn. An idle editor (no audio, nobody touching it) draws nothing. An
// output parameter moves with the audio, so it repaints only when a visible
// control shows it or the product watch()es it.
//
// All coordinates are design units: the panel is laid out once at its
// design size and Window scales the whole drawing.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <nanovg.h>

#include "core/Telemetry.h"
#include "gui/EditorHost.h"
#include "gui/Meter.h"
#include "gui/Theme.h"
#include "gui/Ui.h"

namespace supple::gui {

class EditorBase {
  public:
    EditorBase(EditorHost& host, const Theme& theme, float width, float height);
    virtual ~EditorBase() = default;
    EditorBase(const EditorBase&) = delete;
    EditorBase& operator=(const EditorBase&) = delete;

    float width() const { return width_; }
    float height() const { return height_; }

    // --- for the product ------------------------------------------------------

    // The whole panel. Call drawControls() where the controls belong; menus
    // and text fields are drawn above everything afterwards.
    virtual void paint(NVGcontext* vg) = 0;
    // Every idle tick, with real elapsed seconds. Advance animation here and
    // call markDirty() when something on screen moved.
    virtual void animate(double seconds) { (void)seconds; }
    // Custom interactive drawing: return true to take the event before Ui.
    // A press taken here holds the pointer until that button is released:
    // every move and the release come to these hooks, and the wheel and
    // keys do nothing meanwhile, so nothing else closes the gesture a drag
    // opened with Ui::dragEdit. A menu or text field Ui has open still
    // comes first.
    virtual bool onPointerDown(float x, float y, int button, uint32_t mods, bool doubleClick) {
        (void)x, (void)y, (void)button, (void)mods, (void)doubleClick;
        return false;
    }
    virtual bool onPointerMove(float x, float y, uint32_t mods) {
        (void)x, (void)y, (void)mods;
        return false;
    }
    virtual bool onPointerUp(float x, float y, int button, uint32_t mods) {
        (void)x, (void)y, (void)button, (void)mods;
        return false;
    }
    // The wheel, before Ui: return true to take it. Not called while a
    // press is held or a menu or text field is open.
    virtual bool onWheel(float x, float y, float dx, float dy, uint32_t mods) {
        (void)x, (void)y, (void)dx, (void)dy, (void)mods;
        return false;
    }
    // Keys over a custom drawing, when no control, gesture or overlay has them.
    virtual bool onKey(uint32_t code, uint32_t mods) {
        (void)code, (void)mods;
        return false;
    }
    // The pointer left the editor (during a held press too): drop any hover
    // state, and markDirty() if that shows. Ui drops its own.
    virtual void onPointerLeave() {}
    // Focus was lost or the view is going away: drop any interaction the
    // pointer hooks started, as Ui drops its own. The release may never come.
    virtual void onCancel() {}

    // --- for Window -----------------------------------------------------------

    bool attach(NVGcontext* vg);  // registers fonts; false if the context is unusable
    void detach();                // the context is going away
    void idle(double seconds);
    bool needsRepaint();
    void render(NVGcontext* vg);

    bool pointerDown(float x, float y, int button, uint32_t mods, bool doubleClick);
    void pointerMove(float x, float y, uint32_t mods);
    void pointerUp(float x, float y, int button, uint32_t mods);
    void pointerLeave();
    bool wheel(float x, float y, float dx, float dy, uint32_t mods);
    bool key(uint32_t code, uint32_t mods);  // false: the editor has no use for it
    // A key pressed in the window: one the editor has no use for goes to the host.
    void keyPressed(uint32_t code, uint32_t mods) {
        if (!key(code, mods)) host_.unusedKey(code, mods);
    }
    bool text(uint32_t codepoint);
    void focusLost();
    // A drag of files over (x, y): whether it would be taken here. Then
    // the drop itself.
    bool dropOver(float x, float y);
    void drop(float x, float y, const std::vector<std::string>& paths);
    // The pointer shape. Override to give custom interactive drawing its own.
    virtual Cursor cursor() const { return ui_.cursor(); }
    uint32_t background() const { return theme_.ground; }
    // The controls, read-only: for tests and tools that inspect the layout.
    const Ui& layout() const { return ui_; }
    void markDirty() { dirty_ = true; }
    // The window's clipboard, for copying and pasting settings; null when
    // there is none.
    void setClipboard(Clipboard* clipboard) { ui_.setClipboard(clipboard); }
    // The window's file dialogs; null when there are none.
    void setFileDialogs(FileDialogs* files) { ui_.setFileDialogs(files); }

  protected:
    EditorHost& host() const { return host_; }
    // What the plugin is (EditorHost::pluginDefinition).
    const Definition& definition() const { return host_.pluginDefinition(); }
    const ParamTable& paramTable() const { return host_.pluginDefinition().params(); }
    Ui& ui() { return ui_; }
    const Ui& ui() const { return ui_; }
    const Theme& theme() const { return theme_; }

    // A parameter's plain value, for drawing. An output's is what the
    // processor last reported.
    double plain(uint32_t id) const;
    // Repaint when this output parameter changes, for drawing of the
    // product's own that reads it. A control bound to it needs no call.
    void watch(uint32_t id);

    void drawControls(NVGcontext* vg);

    // A product that does not draw inputMeters() and outputMeters() turns
    // them off, or meters nobody sees keep the editor repainting.
    void usePeakMeters(bool on) { peakMeters_ = on; }
    const PeakMeter* inputMeters() const { return input_; }
    const PeakMeter* outputMeters() const { return output_; }
    int meterChannels() const { return meterChannels_; }

  private:
    EditorHost& host_;
    const Theme theme_;
    float width_, height_;
    Ui ui_;
    std::vector<double> shownValue_;
    std::vector<double> shownModulation_;
    std::vector<bool> watched_;
    uint64_t shownProperties_ = 0;
    PeakMeter input_[kMeterChannels];
    PeakMeter output_[kMeterChannels];
    int meterChannels_ = kMeterChannels;
    bool peakMeters_ = true;
    bool dirty_ = true;
    bool attached_ = false;
    int held_ = -1;  // the button of a press onPointerDown() took, until it is released
    bool dropping_ = false;
    float dropX_ = 0.0f, dropY_ = 0.0f;
    double dropAge_ = 0.0;
};

}  // namespace supple::gui
