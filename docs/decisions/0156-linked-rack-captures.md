# ADR-0156. Keep a rack capture linked to its rack, refreshed only on request

**Status** Accepted for development on 2026-12-17. Contract:
[rack](../specs/rack.md) §7.4, [session model](../specs/session-model.md) §1.5
and §5 (schema 2.29).

## The problem

`rack.capture` prints what a rack plays as a MIDI item (§7.3). The take
forgets where it came from at once. When the patch, its automation, the tempo
or the notes it plays change, nothing says the printed notes are out of date,
and capturing again means remembering the ports, window, quantize and notation,
then deleting the old item and placing the new one where the old one was.

Rendering again on every change is not an answer. A capture is an offline
render of up to 600 seconds. It would also overwrite notes the musician has
since edited by hand. The printed take is something the musician owns.

## Decision

A capture may keep a **link** on its take, and the link never acts by itself.

- **Opt in.** `rack.capture {link: true}` stores `Take.rack_capture`: the
  kind, the rack, the ports by role, the window, `quantize` and `notes`, the
  hash of the notes it wrote, and four fingerprints of the state it read. The
  link is part of the model, so it saves, reopens, undoes, branches and
  merges like the rest of the take. Schema 2.29 adds it; nothing migrates.
  2.28 is ADR-0154's (music recipe profiles), which lands first.
- **Fingerprints, not timestamps or versions.** Each fingerprint is a SHA-256
  of `[id, object]` rows in canonical JSON, so it is the same after save
  and reopen and does not depend on edit order. There are four (rack,
  automation, timing, inputs) so the listing can say *what* changed. The
  rows are those the existing async capture already treats as invalidating
  (§7.3), plus what the rack hears in the window. Inputs are deliberately
  bounded: the Notes tracks' items and the routes into the rack, not the
  audio upstream of them. Following every route back would fingerprint most
  of a project and report every link stale on any mix edit.
- **Edits by hand win.** The link stores `output_hash`, computed the way
  music recipes hash MIDI. A take whose notes no longer match it reads
  `edited`. Refresh refuses it unless the caller passes `discard_edits`. The
  other choice is `rack.capture.detach`, which keeps the notes and drops the
  link. Neither happens by default.
- **Refresh is explicit, guarded and one step.** `rack.capture.refresh`
  renders with the shared capture renderer (the same code path as
  `rack.capture`), replaces the take's source in one undoable edit, and
  re-fingerprints against the state it rendered. A `state_hash` from the
  listing can be passed as `expect_hash`, so a caller refreshes exactly what
  it inspected. The internal commit re-checks that hash, so an async refresh
  whose state changed while rendering publishes nothing.
- **No self-hearing.** The link's own item is excluded from its inputs and
  muted in the refresh's copy, because the capture that wrote it did not
  hear it.
- **Copies follow the history's rack.** Paste and duplicate keep the link
  only when the rack maps into the destination history. A copy never renders
  a different rack that happens to share the id.

## Consequences

- Several takes may link to one rack. `rack.capture.links {rack}` is the
  consumer listing, and removing a rack leaves its links readable as
  `missing`.
- A take holds a music recipe or a rack link, never both. Each owns how the
  take's notes are made.
- The rack window links its captures by default and offers guarded refresh
  through [Linked captures…](../specs/rack-link-editor.md).

## Reuse for audio port capture

Audio port capture (`rack.capture {port}`, built separately) writes a port's
samples as an audio item. The link was shaped so it can be linked too
without a schema change:

- `kind` is a free name that unknown builds keep (`unsupported` in the
  listing; refresh and the model leave it alone), and `ports` is a role map.
  An audio link is `{kind: "audio", ports: {audio: "mo_N.key"}}`.
- `output_hash` for audio is the media source's file hash (`sha256:` of the
  written WAV), and `edited` compares it with the take's current media hash.
  The session invariant must then accept a media source for `kind: "audio"`.
- The fingerprints are kind-independent and reuse `rack_capture::fingerprint`
  unchanged. `rack_capture::link` gains an audio variant taking the file
  hash.
- Refresh dispatches on `kind`. The audio branch renders through the signal
  capture's renderer, writes a new file and swaps the take's media source in
  its commit (the old file stays for undo, as the capture's own commit
  does). `prepared_sources` already ignores the link when it keys audio
  preparation.

*Implemented as planned for `rack.capture {port, link: true}`*
([rack-capture](../specs/rack-capture.md) "Linked captures"), with one
refinement: the media source a refresh replaces stays in the pool, as an
item's removal leaves it, rather than being removed like replaced notes.
The listing also names each take's downstream consumers for both kinds.
