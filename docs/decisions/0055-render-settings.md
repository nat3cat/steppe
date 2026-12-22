# ADR-0055: Render settings belong to the project, the render folder does not

## Decision

- **One set of settings in the project**, undoable, and used by the dialog, the menu and agents alike.
  Arguments to a command apply to that render only. What the project leaves open comes from the user's
  default, then from the built-in one.
- The dialog shows the values that will be used and where each comes from. It stores a change only when the
  user renders.
- **The folder is chosen by the user, for all projects**, and only in the GUI. No project and no agent can
  name another, so neither can write elsewhere. Subfolders go into the file name pattern.
- One render can be written in up to four formats. Processing has one fixed order, and the same project and
  settings give the same files.
- When a loudness or peak target is set, **the written files are measured**, after decoding: an MP3 can
  exceed the peak of what it was made from.
- MP3 uses LAME, LGPL, allowed in the application only.

## Alternatives

- **Remembering the dialog's last values outside the project:** an agent's render would differ from the
  user's without saying so.
- **A folder in the project:** a file from someone else could write anywhere.
- **Limiting each stem:** the stems would no longer add up to the mix.
- **Opus instead of Vorbis:** game engines import Vorbis directly.
