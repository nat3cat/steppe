# Plugin editors and shared state

With no editor code a plugin gets the automatic editor: every parameter, by
group (`.in()`), with meters, and a plugin with routes their list. To draw its own, it adds `editor()`, `draw()`
or both, and `pointer()` to make its drawing respond to the mouse:

| Hook | When | What goes there |
|---|---|---|
| `void editor(Editor& e)` | Once, as the editor opens (and after a reload) | Its size and its controls |
| `void draw(Canvas& g)` | At each repaint | What lies under the controls: panels, graphs, meters, text |
| `void pointer(const Pointer& p)` | As the pointer acts where no control is (needs `draw()`) | Handles to drag, shapes to click: edits parameters with `Param::edit()` |

```cpp
#include <supple/script.h>

struct Level : Effect {
    static constexpr Info info = {.name = "Level", .id = "com.example.level"};

    Param gain = decibels("Gain", -24, 24, 0).smoothed(20).help("The level out.");
    Shared<double> peak;  // what the editor shows, sent by the audio code
    double held = 0.0;    // the audio code's own

    void process(Block& io) {
        for (int i = 0; i < io.frames; ++i)
            for (int c = 0; c < io.channels; ++c) {
                io[c][i] *= dbToGain(gain.at(i));
                held = max(abs(io[c][i]), held * 0.9999);
            }
        peak.set(gainToDb(held));
    }
    void editor(Editor& e) {
        e.size(240, 180);
        e.knob(gain, 20, 50, 88, 100);
    }
    void draw(Canvas& g) {
        g.panel(8, 8, 224, 164, "Level");
        g.meter(peak.get(), 150, 50, 20, 100);
        g.fillStyle(Theme::textMuted);
        g.monoFont(11);
        g.fillText(format("%.1f dB", peak.get()), 140, 166);
    }
};
```

Editor code runs on the host's main thread, in a copy of the plugin of its
own. There each `Param` reads the value being heard (with the host's
modulation) and a `.meter()` reads what the plugin reports. A `Shared`
member holds what the audio code last sent.

A drawing can read an [`AudioFile`](dsp-runtime.md#files) directly.
For a waveform, draw each pixel from `sample.peak(0, first, last)`. Zoomed
in to individual frames, use `sample.sample(0, i)`. The file stays the
same throughout each call to `editor()`, `draw()` or `pointer()`. A
replacement triggers a repaint. Check `loaded()` first. At opening time
there may be no file yet. `Convolver` stays on the audio side. Neither
kind of file is available to `noteNames()`.

Other members the editor uses belong to it alone, such as a zoom or a
hover. To share a playhead or meter with the drawing, use one of these
members.

| Member | Audio code | Editor code |
|---|---|---|
| `Shared<double> level;` (or `float`, `int`, `bool`) | `level.set(x)` | `level.get()` |
| `SharedArray<float, 256> scope;` (an `Array`) | `scope[i] = x` | `scope[i]` |

They are members of the plugin struct, start at zero, and arrive together,
as of one moment, about 120 times a second while the editor is open. Editor
code never changes them, and changes a parameter only as a user would:
through a control, or by `edit()` in `pointer()`.

A restart (a new sample rate, a parameter that `.restarts()`) starts them
again with everything else. So that a display that scrolls goes on instead,
ask for them back first in `prepare()`, and take its position from them:

```cpp
void prepare() {
    restoreShared();  // as the editor last saw them; nothing on a new plugin
    at = head.get();  // where process() writes scope[at] next, then head.set(at)
}
```

Such a plugin keeps nothing its sound depends on in `Shared` members: an
envelope or a gain that ran in one would come back too, and the first block
after a restart would sound different from a new plugin's. Run it in a plain
member, and `set()` the `Shared` one from that.

Controls, `e.knob(p, x, y, w, h)` and the like, are the framework's own,
bound to a parameter and labelled with its name, in design units (the
window scales everything): `knob`, `slider` (along its longer side),
`toggle`, `choice` (buttons for up to four options, a menu for more),
`readout` (shown, not edited: a `.meter()`), `xyPad(across, up, ...)`,
`envelope(attack, decay, sustain, release, ...)`, `file(member, ...)` (an
`AudioFile` or `Convolver`: its name; a click chooses, a dropped file is
taken), `keyboard(lowKey, highKey, ...)` (an instrument's) and
`meters(...)` (the input and output peak meters), and `routes(...)` (a
plugin with routes: the list of them, each with its source, the parameter it
moves, its amount and its via source, to change and add to; 29 units a
row under a 22-unit header, scrolling when they do not fit). `e.size(w, h)`: 480 by 320 unless given.

`Canvas` is HTML canvas's 2D context, as methods:

| Calls | |
|---|---|
| `fillStyle(c)` `strokeStyle(c)` `globalAlpha(a)` `lineWidth(w)` `lineCap(LineCap::Round)` `lineJoin(LineJoin::Round)` `linearGradient(x0, y0, x1, y1, from, to)` `radialGradient(x, y, r0, r1, from, to)` | Styles, until changed or `restore()`d. A colour is `0xRRGGBB` or one of the palette's: `Theme::ground` `surface` `raised` `recess` `line` `lineLit` `textFaint` `textMuted` `text` `accent` `accent2` `modulation` `alert`. Fill and stroke start as `Theme::text` |
| `fillRect` `strokeRect` `clearRect` `(x, y, w, h)` | Each a path of its own |
| `beginPath()` `moveTo` `lineTo` `bezierCurveTo` `quadraticCurveTo` `arc(x, y, r, start, end)` `arcTo` `rect` `roundRect(x, y, w, h, r)` `ellipse(x, y, rx, ry)` `circle(x, y, r)` `closePath()`, then `fill()` or `stroke()` | Paths. Angles in radians, 0 to the right, clockwise |
| `save()` `restore()` `translate` `rotate` `scale` `clip(x, y, w, h)` | Transforms and a rectangular clip |
| `font(size)` `boldFont(size)` `monoFont(size)` `serifFont(size)` `serifItalicFont(size)` `textAlign(TextAlign::Center)` `textBaseline(TextBaseline::Middle)` `fillText(text, x, y)` `measureText(text)` | Text: Inter, `monoFont` (Plex Mono) for numbers, `serifFont` (Fraunces SemiBold) for a name or heading, `serifItalicFont` for an aside |
| `panel(x, y, w, h, "Title")` `well` `meter(levelDb, ...)` `frequencyGrid(x, y, w, h, lowHz, highHz)` `levelGrid(x, y, w, h, lowDb, highDb, stepDb)` | The editor's furniture, in its look |
| `setStroke(colour, width)` `align(horizontal, vertical)` `strokeLine(x1, y1, x2, y2)` `fillRoundRect(x, y, w, h, r)` `strokeRoundRect(x, y, w, h, r)` `fillCircle(x, y, r)` `strokeCircle(x, y, r)` `fillEllipse(x, y, rx, ry)` `strokeArc(x, y, r, start, end)` | Style and path shortcuts. Each path helper calls `beginPath()`, builds and paints the shape, and leaves that path active for a follow-up `fill()` or `stroke()`. Style state persists across calls |
| `dialArc(x, y, radius, norm, from)` | Maps `norm` and `from` (clamped to `0..1`, with `0.5` for a bipolar centre) onto a clockwise 7-to-5 o'clock dial track starting at `0.75 * pi` with a `1.5 * pi` sweep in radians. Calls `strokeArc` between them in the current stroke style when their angles differ by more than `0.001` radians, and always returns the `double` angle in radians at `norm` for a pointer |
| `shadedPanel(x, y, w, h, bottom)` `shadedWell(x, y, w, h, top, bottom)` `heading(text, x, y, size)` `aside(text, x, y, edge, size)` `label(text, x, y, edge)` `buttonFace(x, y, w, h, r, bg, outline, ink, size)` `stereoMeter(x, y, w, leftDb, rightDb, bg, low, high)` | Themed editor components in the `Theme` palette. `shadedPanel` draws a vertical gradient from `Theme::surface` to `bottom` with radius 10, a 1 px `Theme::line` border, and a 0.5-alpha `Theme::lineLit` top highlight. `shadedWell` draws a vertical gradient from `top` to `bottom` with radius 6 and a 1 px `Theme::line` border. `heading`, `aside`, and `label` draw middle-aligned `Theme::text` serif, `Theme::textFaint` italic serif, and `Theme::textFaint` bold 8.5 text. `buttonFace` fills a rounded button, adds an optional 1 px `Theme::line` outline, and leaves `ink`, `boldFont(size)`, and center/middle alignment ready for a following `fillText`. `stereoMeter` draws two 4-unit horizontal dBFS bars from -60 to 0 dBFS spaced 6 units apart, switching the top colour to `Theme::alert` above -0.1 dB |
| `width()` `height()` | The editor's size |

These `Canvas` helpers are restricted to `draw()` and behave identically in
`Script Player` and native builds.

Text is a string literal, `format("%.1f dB", x)` (printf's number
conversions, up to four values), or a parameter's `p.text()` (its value as
hosts show it) and `p.name()`; it lasts until the hook returns, so a local
`const char*` or `Array<const char*, N>` holds it but a member cannot, in
an `Array` or a struct either. `hzToX(hz, lowHz, highHz, x, w)`
and `dbToY(db, lowDb, highDb, y, h)` place a graph's points on the grids'
lines. To draw a filter's response, give the editor a `Biquad` of its own,
designed from the parameters in `draw()`, and plot its `responseDb(hz)`.
Editor code may loop freely within a generous budget; a hook that spends it
stops, and the editor says where. `dsp.preview` saves the editor as a PNG.

`pointer(p)` hears what the mouse does where no control is, and the editor
repaints after each call. `p.action()` is what happened:

| `PointerAction::` | |
|---|---|
| `Press` | The main button went down here (`p.doubleClick()`: the second of two). The pointer is the script's until the release |
| `Drag` | It moved with that button down, wherever it went: `p.dx()`, `p.dy()` since the last |
| `Release` | The button came up (or the editor lost focus mid-drag) |
| `Move` | It moved with the button up: a hover, over controls too |
| `Wheel` | The wheel turned here: `p.wheel()` notches, positive up |
| `Leave` | It left the editor |
| `Key` | A key went down on a focused drawing that requested `e.keyInput()` |
| `Blur` | The drawing lost keyboard focus. Drop any unfinished entry here |

`p.x()`, `p.y()` are where, in design units; `p.over(x, y, w, h)` and
`p.within(x, y, radius)` test it; `p.shift()` (fine adjustment, by custom),
`p.ctrl()` and `p.alt()` are the keys held. `xToHz(x, lowHz, highHz, gx, gw)`
and `yToDb(y, lowDb, highDb, gy, gh)` undo `hzToX` and `dbToY`. A parameter
changes as a user turning its knob would change it: `p.edit(value)` (in its
units, kept in range), `p.editNormalized(position)` (0 to 1, as its knob
travels; `p.normalized()` reads it) or `p.reset()` (its default). The host
records it, the audio code hears it, and `value()` has it at once. A
press's edits, through its drags to its release, are one gesture, however
many parameters they change; a wheel's are one per burst, and
edits on a `Move`, `Leave` or `Blur` do nothing. Only `pointer()` (and what it
calls) may edit; `draw()` runs with no user acting. An instrument's
`pointer()` may also play itself, as its keyboard does:
`playNote(key, velocity, on)` (velocity 0 to 1) on a `Press`, `Drag` or
`Release` reaches the audio code as a host's note does, through
`startVoice()`; a note still on when the press ends is ended then, so
none is left sounding. A drum pad played where it is clicked is
`playNote(36 + pad, velocity, true)` on its press. A hover or a drag
state is a member of the editor's own:

```cpp
    bool held = false;  // the editor's own

    void pointer(const Pointer& p) {
        if (p.action() == PointerAction::Press) held = p.within(nodeX(), nodeY(), 10);
        if (p.action() == PointerAction::Drag && held) {
            cutoff.edit(xToHz(p.x(), 20, 20000, 20, 440));
            resonance.edit(resonance - p.dy() * (p.shift() ? 0.002 : 0.02));
        }
        if (p.action() == PointerAction::Release) held = false;
    }
```

A drawing can request shortcuts with `e.keyInput()` in `editor()`. Click the
drawing to focus it. A held press, a focused control, text entry or a menu
still has first claim on keys. A key edits as the wheel does, one gesture
per burst. Only a pointer press can hold a note.

In a `PointerAction::Key`, `p.key("a")` tests the unshifted key, ignoring
case. Use `p.shift()`, `p.ctrl()` and `p.alt()` for modifiers. `p.digit()` is
0 through 9, including on a number pad, or −1. Key names are a single
printable ASCII character, `Left`, `Right`, `Up`, `Down`, `PageUp`, `PageDown`,
`Home`, `End`, `Tab`, `Space`, `Enter`, `Escape`, `Backspace` or `Delete`.

The `bell` example drags an EQ band's node. `dsp.preview` takes pointer
actions (including `{"action":"key","key":"Up","shift":true}`) before it draws, and says
what they edited, so a script's `pointer()` can be checked without a
mouse.
