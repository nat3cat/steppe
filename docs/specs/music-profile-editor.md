# Music editor limits

The music editor (gui.md §4.7a) edits scores written under a larger
execution profile and lets the musician choose one for a new audio score.
This spec covers the GUI. The engine contract is
[music-profiles](music-profiles.md) (ADR-0154), and the limits themselves are
in [music-code](music-code.md#execution-profiles).

Code: `daw/gui/app/music_draft.{h,cpp}` (the profile on the draft and the
argument rules), `daw/gui/app/music_editor.{h,cpp}` (menu, requests,
messages). Tests: `daw/gui/tests/test_music_draft.cpp` ("a score names its
limits only where the engine needs them", "limits follow the code, never a
reread take") and `daw/gui/tests/test_music_editor.cpp` ("a larger score is
checked, written and reopened under its own limits", "a new score offers
three limits and starts interactive").

## 1. The draft's profile

A draft carries two names:

| Member | Meaning |
| --- | --- |
| `profile` | The limits the next check, preview and write use. |
| `savedProfile` | The profile in the opened take's recipe. Empty for a new score. |

- **Opening a take** reads `recipe.profile` from `music.get` (absent means
  `interactive`) into both. Nothing else changes `profile`: not undo or
  redo of the code, not a check, not a write that completes after newer
  edits (`keepNewer` keeps the musician's later choice).
- **Use this code on the active take** keeps that take's own profile. When
  the draft had chosen another, the status says so and names both.
- **Keep code on a new track** keeps the chosen profile. A profile this build
  cannot run falls back to interactive, and the status says so.
- A **drawing** and an **installed instrument** are always interactive.
  `music.automate`, `music.instrument`, `music.trace`, stage and word edits
  take no profile.

## 2. Choosing limits

**Draft…** lists, after **Keep code on a new track**, a separator and one
checked row per known profile:

- Limits: Interactive (the usual limits)
- Limits: Background (more code and render work)
- Limits: Extended (Background, with items up to 300 s)

A saved profile this build does not know is shown as a fourth, disabled,
checked row, `Limits: <name> (saved; not in this build)`. The rows are
absent for a lane or an installed instrument.

Choosing a row while nothing is being written stops a running check or
preview, sets `profile`, schedules a new check and reports the choice in the
status line:

- "Background limits. Checks, previews and writes run as background jobs."
- On a take, when it differs from the saved profile: "The next take is
  written under them; the active take keeps Extended."
- With **In mix** on and a larger profile: "In mix is paused: the
  arrangement plays within interactive limits."

The choice is not a project edit and adds no project undo step. The place
label after the bar reads `· Background limits`, or
`· Interactive limits (saved Extended)` when the choice differs from the
take. An interactive new score shows nothing extra.

## 3. What each request sends

Every editor request already runs as a job (`job: true`), which a larger
profile requires. `music_draft::profileArgument` decides the `profile`
argument:

| Request | Sends `profile` when |
| --- | --- |
| `music.check`, dry `music.preview` (full score, `event`, `key`, `tap`, `without`, `swap`) | `profile` is a known profile other than interactive. A take's saved profile is named, since checks and previews do not inherit it. |
| `music.preview` with `mix` | never |
| `music.write` to a new item | `profile` is not interactive |
| `music.write` to an item | `profile` differs from `savedProfile`; otherwise the engine inherits the saved one |
| lane, drawing or instrument requests | never |

**In mix.** A mix preview is refused under a larger profile. While the
draft would name one, the toggle shows off and is disabled, its hint says
the arrangement plays within interactive limits, and full previews play dry.
The musician's own **In mix** setting is kept and shows again when the
draft returns to interactive limits.

**A profile this build cannot run.** Checks and previews run interactive
(no `profile`). **Write** does not start a job; the status says the take
still plays and to choose limits in **Draft…** (`profileRefusal`).

## 4. Messages

After a check:

- With a larger profile the cost reads `N% of Background budget`, against
  `profile_render_budget`.
- `profile_renderable: false` with `profile_refusal`: the status reads
  "Background limits cannot write this score." followed by the refusal's
  message and hint, and its `line` is marked in the code.
- `profile_renderable: true` with `renderable: false`: "Background limits
  write this score as a background job. Interactive limits would not:"
  followed by the interactive `refusal` message.
- An interactive audio score over the render budget adds "or choose larger
  limits in Draft…" to the existing message.

After a failed request:

- `music.limit` or `music.length` on an interactive check, preview or write
  of a score appends "Larger limits are in Draft…".
- `music.profile` on a score replaces the engine's hint (which names
  command arguments) with "Choose limits in Draft…". A drawing keeps the
  engine's hint.
- `music.busy` (the shared profile pool is full) says other large scores
  are running and to try again shortly.

A refused write leaves the take, its recipe and the draft unchanged.

## 5. Limits

- **Scores** (`music.revise`) already runs as a job, so a take saved under a
  larger profile updates there under its own limits. Its rows do not show
  the profile yet; the `music.list` row's `profile` field is available for it.
- Inspection (`music.trace`) has no profile argument. A score that needs
  larger Lua limits fails inspection with the interactive error.
- The editor knows the three profile names (`music_draft::kProfiles`). A
  newer engine's profile is shown by name but cannot be chosen.
