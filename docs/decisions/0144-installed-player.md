# ADR-0144. Play the instrument in an installed studio

Accepted for development on 2026-12-16. Amends
[ADR-0048](0048-packaging-and-distribution.md).

## The missing player

The recording of *The Skater* opened in a fresh copy of the Linux
package. Its MIDI performance needed a player that only the development
build had. Even a sine with one note failed at **Make playable**.
Script Player has become part of playing a song.

## Decision

Ship the native Script Player CLAP and its notices as part of the private
runtime. It reads the studio's installed scripts. Looking at a project
still does not install its instruments or evaluate its scores.

Use a sibling of the stock plug-in folder. The app looks for that
specific module after stock and before the usual system and user paths.
The player can describe a different set of instruments on each scan.
The scanner already handles that case. Its normal supervision and the
user's isolation choices apply. Keep the stock exception for fixed
products. Development builds keep their existing shared staging folder.

The optional plug-ins for other hosts come entirely from the original
stock directory. A musician wants to give someone *one* instrument.
They can send a portable `.instrument` file to another Steppe studio.
For a separate CLAP, `dsp.export` already knows how to embed one script
and supply the licenses. External recordings still need their own
arrangements. Source exports still need the development kit.

## Evidence

Counting plug-ins in an empty library misses this failure. The package
check now writes one key to the roll, closes the engine and hears that
note from the installed player in a new process. It also exports the
instrument and checks where the player and notices came from.
