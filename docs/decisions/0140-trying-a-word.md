# ADR-0140. Try a word on a written note before changing the score

**Status** Accepted for development on 2026-12-16. Extends
[ADR-0139](0139-instrument-words.md).

## The listening test

The last two keys of *Pane* share a chord and one word. A player wants
to try a different vowel on the B. Playing middle C with a fresh attack
changes too much at once. The comparison needs that B, with the touch
and duration of the chord. Changing the text would affect the E as well.

## Decision

Resolve an optional word **after** scheduling the score. Remove just
the original word's turns, keep any independent ones and try the new
set on this attack. An empty word leaves the key plain. The player can
inspect the signal path or listen to this note alone. Lua cannot tell
that we are doing this.

For a full dry note audition, offer a change to the written score only
after checking a second performance. Use the first note of a tie and
the original spelling of a repeated bar. Replace one whole note or chord
at its exact byte address. Close the first Lua state, then compile the
new text with the same limits, inputs, controls and seed.

Compare the two plans. The edited note must play exactly as auditioned.
Other strikes can change only through the same token on the same
instrument. Each must give exactly the result of trying the same word
on that strike. Count them all, even beyond the editor's outline. Keep
the order, voices, graph, noise assignments, mix and effects fixed.
Shift later source columns on that line by the change in byte length.
A report can describe the new word.

Return the usual source patch and all affected event numbers, or give a
reason the player needs to edit the code. Nothing is written by a preview.
A caller works on the same draft or uses the usual recipe guard for a
take. A different seed, input, control setting or song could change
which notes the program writes.

## Why compare two performances?

Lua can construct a string identical to an unused literal. It can copy a
note, set its word, move its line or use the spelling to choose an
instrument or a chord. Counting uses of an address cannot settle what
an edit will do. Comparing only audio could miss a changed note under
another sound, or an instrument setting that happens to be silent today.

The extra compilation is limited to proposals. Typing, ordinary checks,
signal inspection and unchanged playback need none. Computed gestures,
ambiguous literals and shared text across players can still be heard.
Editing them stays with the person or agent who can read the score.
