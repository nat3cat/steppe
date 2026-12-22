# ADR-0153. Name a music voice apart from the script that plays it

**Status** Accepted for development on 2026-12-17. Contract:
[music-code](../specs/music-code.md), `supple/music/music.h`.

**Note, 2026-12-21.** The fingerprint and the generator version had no
reader and are gone. A script is still trusted only when its voice writes it
again byte for byte, and what a signal writes never changes; tests pin it.

## The problem

A named music voice becomes a stand-alone DSP script. Its plug-in ID and
library folder (`<vendor>.music.<32 hex>`, `music_<32 hex>`) are a digest of
the generated script, and an installed instrument is trusted only when a
fresh regeneration equals the installed text byte for byte. That is the
right check: the script is what plays, and a match proves that the saved
voice, its words and its recording still describe exactly that plug-in.

But the same digest was the only name a voice had. Any change to the
emitter, even a help string or a blank line, would change every ID and make
every installed instrument fail the match used to rebuild it, read its
words, collect it or transfer it. Nothing in a script said which emitter
wrote it, so a future change could neither verify an older script nor
explain why it failed.

## Decision

Keep two identities and version both.

- **Implementation identity, unchanged.** `Instrument::id` and `script`
  remain the digest of the exact generated source. Every script written
  before this decision keeps its bytes, its ID and its folder; tests pin
  three of them. A plug-in ID therefore always names one exact
  implementation, and a different implementation of the same voice is a
  different plug-in. Sounds never change behind an existing ID.
- **Voice fingerprint, new.** `Instrument::fingerprint` is
  `music-voice-1:` followed by the SHA-256 of a canonical serialization of
  the voice: its name; keyboard defaults; playable keys; each reachable node
  in order with a stable operation name, its inputs and exact parameters;
  knob names, ranges and defaults, key maps, harmonic weights and component
  canonical text in place of table indices; the seed only when noise or
  drift bakes it in; and the word table. Source lines, derived costs and
  generator spelling are left out, and the recording is excluded exactly as
  it is from the script. Extracting and recompiling a voice keeps its
  fingerprint. A change to what the serialization covers or how it spells
  it is a new fingerprint version, not a silent change to version 1.
- **Generator versions.** `kVoiceGenerator` writes new instruments and
  `kOldestVoiceGenerator` is the oldest that still verifies. Generator 1 is
  today's emitter. It has no version line, and must not gain one, because
  that would change its bytes; its scripts are recognised by their fixed
  header. Every later generator writes `// Music voice generator N` on the
  line after the include, so the digest and the ID include the version.
  `scriptGenerator` reads the version and refuses anything else: text that
  no generator writes, a noncanonical number, a newer version or a retired
  one, with `music.generator`.
- **Explicit legacy verification.** `matchInstrument` (inspection, no
  probe) and `regenerateInstrument` (with the same key probe as
  `instrument`) regenerate the graph with the generator named by the
  installed script, and the comparison is still byte for byte. The host
  routes every check of an existing script through them: rebuilding an
  installed instrument, reading its words, preparing an existing
  `voice.lua`, and collecting a voice against its rebuilt original. Only a
  new installation uses `instrument`, which always writes the current
  generator. Nothing in the installed text is ever executed or trusted; it
  only selects which known emitter must reproduce it.

## Changing the emitter

Any change to an emitted byte:

1. Raise `kVoiceGenerator` and branch in `generate` on the version, keeping
   the previous output exactly. Add the new version line.
2. Keep the pinned generator-1 IDs and add pinned IDs for the new version.
3. Leave `kOldestVoiceGenerator` alone until a deliberate retirement. A
   retired version fails with a hint to reinstall from the voice; it is
   never matched approximately.

Existing instruments keep playing their installed script under their old
ID. A new installation of the same voice gets the new generator and a new
ID, so two plug-ins never share an ID with different code. The fingerprint
lets a later command recognise that an installed instrument and a fresh
build are the same voice and offer an explicit upgrade; that command is
not part of this decision.

## Consequences

- Library folders and IDs do not move, and no migration is needed for
  generator 1.
- A studio receiving a transferred instrument from an older supported
  generator can verify it with that generator. Transfer still compares the
  file's rebuilt ID with the sender's plug-in ID and builds through
  `instrument`, so it needs the same generator on both sides until it is
  routed through `regenerateInstrument`.
- The emitter carries old versions for as long as they are supported. That
  cost is deliberate: an installed instrument is worth more than tidier
  emitter code.
