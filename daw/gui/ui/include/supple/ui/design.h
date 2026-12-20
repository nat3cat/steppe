// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Visual vocabulary shared by the retained widgets and virtualized views.
#pragma once

#include "supple/ui/canvas.h"

namespace supple::ui {

enum class Icon {
    None,
    Menu,
    Close,
    Check,
    Plus,
    Minus,
    Previous,
    Next,
    Up,
    Down,
    More,
    Undo,
    Redo,
    Search,
    Shortcuts,
    Sidebar,
    TransportTop,
    TransportBottom,
    Theme,
    Settings,
    Inspector,
    History,
    Folder,
    File,
    Save,
    Import,
    Export,
    Trash,
    Copy,
    Refresh,
    Warning,
    Lock,
    Track,
    Audio,
    Midi,
    Notes,
    Piano,
    Cable,
    Automation,
    Mixer,
    Effects,
    Routing,
    Rack,
    Launcher,
    Chords,
    Arrange,
    Browser,
    Code,
    Branch,
    Sync,
    Listen,
    Power,
    Mono,
    Polarity,
    Start,
    Play,
    Stop,
    Record,
    Loop,
    Punch,
    Click,
    Count,
    Follow,
    Grid,
    Magnet,
    ZoomIn,
    ZoomOut,
    Split,
    Pin,
    Favorite,
    Clock,
    Filter,
    Expand,
    Collapse,
    Edit,
    Freeze,
    Paste,
    End,
    Layers,
    Mouse,
    Group,
    Merge
};

// Original line drawings on a 20-unit grid, centred inside the target.
void drawIcon(Canvas& c, Icon icon, const Rect& target, Color ink, float size = 16);
Icon actionIcon(std::string_view action);

// Shared by buttons, transport keys, tabs and custom-drawn rows. Returns the
// appropriate foreground for this key's material and interaction state.
struct KeyState {
    bool enabled = true, hot = false, down = false, focus = false, quiet = false;
    std::optional<Color> active = std::nullopt;
};
Color drawKey(Canvas& c, const Rect& b, const KeyState& state);
// The pointer, scale and modulation rings are separate from the dial itself.
void drawDialCap(Canvas& c, Point centre, float radius, bool hot);
void drawField(Canvas& c, const Rect& b, bool focused, bool hot, bool enabled);
void drawHeading(Canvas& c, const Rect& b, Icon icon, std::string_view text);
void drawTab(Canvas& c, const Rect& b, Icon icon, std::string_view text, bool on, bool hot,
             bool focused);
void drawPanelBar(Canvas& c, const Rect& b);
// Shared by the timeline, launcher and gallery. The same track may be
// given an arbitrary sRGB colour by the project.
struct ClipStyle {
    Color face, rim, title, label, content;
};
ClipStyle clipStyle(const Theme& t, Color track, bool muted = false);

void drawTrackNumber(Canvas& c, const Rect& badge, std::size_t number, Color tint);
// Lists and custom catalogues share the same centred empty state.
void drawEmptyState(Canvas& c, const Rect& bounds, Icon icon, std::string_view title,
                    std::string_view detail = {});
void drawThumb(Canvas& c, const Rect& b, bool active);

}  // namespace supple::ui
