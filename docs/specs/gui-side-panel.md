# Side panel: Inspector, Browser, History

What the panel at the window's right edge promises, and what keeps it right. The code
is in `daw/gui/app/`: `side_panel.*`, `inspector*`, `side_browser.*`, `browser_*` and
`history_panel.*`. What each page offers is in the
[manual](../guides/manual.md#the-side-panel). The window around it, names and the
status line are in [gui](gui.md).

`daw/gui/tests/test_side_panel.cpp` and `daw/gui/tests/test_browser.cpp` hold what is
said here.

## The panel

- One page is in view. A hidden page keeps no focus, reads nothing and has no
  deadline. It is brought up to date when it is shown.
- It is closed until somebody asks for it. The sidebar button opens the page last in
  view. The action of a page shows that page, and closes the panel when it is in view
  already.
- It is as high as the work area and leaves the arrange view its smallest width.
- Which page, whether it is open, its width and the browser's kind belong to the
  project and are saved in its [interface file](gui.md#what-is-saved-and-where), also in
  a screenset.

## Inspector

**What it shows.** The launcher's clips when they were pressed last, else the selected
tracks when those were, else the items. One clip has fields; several are only counted.
It follows the selection and the session, whoever changed them.

**A field edits what it showed.**

- Text is applied with Enter or on leaving the field, and Escape takes it back. When
  the selection moves on meanwhile, the text goes to the thing it was typed for, never
  to the next one.
- A field in the middle of being typed in is not overwritten by what the session says.
- With several things selected a field that differs reads "mixed". What is typed goes to
  all of them in one undo step, or to none if one refuses.
- A locked item has every field disabled but Lock.
- Positions are written as the ruler writes them, `bar.beat.thousandths`, counted in the
  metre of that bar (`barsText` and `parseBars` in `daw/gui/app/arrange/typed_values.h`).

**Items.**

- A comp piece sets the crossfade at every seam of the comp, through `take.comp`. Its
  own fades are the comp's outer ones.
- With grouped tracks a take is chosen on all of them. Alt chooses it on this track alone.
  A piece that differs from its group says which track it differs from.
- What only one kind of take has, such as speed and pitch, or Follow and Bake, is
  there only for that kind. Follow needs a context at the take's start and says why
  when there is none.

**Clips** have length in beats for MIDI and in seconds for audio, fades for audio, and
what the launcher does with them: how they play, their launch quantize and Follow.

**Modulation** is there only while something of the thing is modulated. It lists each
route and leads to its source. A track counts its own controls and its effects; an item
or a clip counts the effects of the take it plays.

**Tracks.** Volume and pan of several tracks are set to one value. A drag on the mixer
moves them together instead.

## Browser

Four kinds of thing: plug-ins, chains, files, media. All have the same search, list and
button (`BrowserPage`); the plug-in page is the [browser of the FX
window](gui-editors.md#fx-window) in another place.

- **Add asks for a row and a selected track**, and says what is missing. A search
  chooses its first hit, so typing and Enter is enough. On several tracks an add is one
  transaction: all get it or none.
- **What is under the pointer decides a drop.** Strips of the mixer are asked before rows
  of the arrange view, since the mixer can lie over them. A strip and the track panel say
  only which track: a file goes to the playhead there. The row dragged is the one the
  drag began on, also when the list changes under it. Folders are not dragged.
- **Files** go in by the same way as a file dropped from outside the app. The list
  begins in the project's folder, or at home, and shows folders, then what can be
  imported. Hidden files are left out. The page says when a file is in, or why not.
- **Media** is what the project holds. It is read again only when a source or the media
  folder changes, and whether a file is missing is looked up only then or when the page
  comes into view: never on each pass. Adding one makes no copy. A missing file says so in
  its row, cannot be played or dragged, and has Find… in Add's place, which asks for that
  one file.
- **Play** is heard beside the project. It ends when another row is chosen, on an add, a
  drop or another kind, and when the page goes out of view. It stops only what it
  started, so a preview begun elsewhere goes on. The bar beside the button shows the
  place in the file; a press or a drag moves it, and the file goes on there at the
  release, so a drag is one seek. The page's line has the time.
- **Rescan** runs as a job; the list shows the new catalogue when it is done.
- What a page refuses is said on the page's own line, with names for ids.

## History

- The versions of the current branch, the branches and the log of commands, newest
  first. It is read again when the generation, the version, the list of branches or the
  current branch changes: two branches can share a version.
- What an agent did is marked in the agent's colour, by the origin of the command
  ([origins](command-bus.md#running-a-command)). Commands are shown as they ran, with
  their ids.
- Going to an earlier version undoes the steps after it. They stay in the list and are
  redone the same way.
