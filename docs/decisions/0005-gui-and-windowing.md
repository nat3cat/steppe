# ADR-0005: Our own toolkit on SDL3 and OpenGL, native plug-in editors, no agent panel

## Decision

- **SDL3 windows**: X11 on Linux (through XWayland on Wayland desktops), Cocoa on macOS, Win32 on
  Windows. One OpenGL context for each window: 3.3 core, 4.1 on macOS.
- **A retained widget tree of our own** in `daw/gui/ui`. It redraws what changed; an idle window costs
  nothing. NanoVG draws widgets and text. Waveforms, notes and meters go through batched GL, because
  NanoVG tessellates on the CPU and a screen of waveforms took 81 ms.
- **Layout follows the size the window has**, never the size we asked for: tiling window managers
  decide for themselves.
- **Plug-in editors are the plug-in's own native windows**, embedded in one of ours. On macOS a bridged
  editor cannot be a child of our window, since a view pointer means nothing in another process; the
  bridge owns the window and orders it just above ours, at the normal level, without taking focus.
- **No agent chat in the app.** Agents connect from their own programs over MCP.

## Why

X11 plug-in editors need an X11 parent, which a Wayland surface cannot be. SDL brings text composition,
file dialogs, drag and drop and display scaling. An editor at the floating level stayed above every other
application, which is why it is ordered instead.

The app once had an agent panel. It added nothing an MCP client lacks, and a good one needs context
management, retries and caching that existing programs already do better.

## Alternatives

- **Qt, GTK:** licences. **Web views, RmlUi:** a second UI language and less control of a frame's cost.
- **Dear ImGui:** redraws while idle, weak text editing. **GLFW, Pugl:** no text composition, dialogs or
  file drops. (Pugl stays inside our plug-ins.)
- **Metal for the DAW:** a second renderer to keep identical. The stock plug-ins do use it on macOS.
