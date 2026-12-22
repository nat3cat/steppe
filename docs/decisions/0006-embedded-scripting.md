# ADR-0006: Lua 5.4 for scripts that use commands

## Decision

- PUC Lua 5.4, vendored and linked statically, without `io`, `os`, `debug` and `package`: a script
  cannot reach what is not compiled in.
- Bindings are generated from the command registry (`q.track.add{name = "Bass"}`), so there is no
  second interface to keep up. `q.batch` is one undo step; `q.on` receives events.
- Scripts run on the model thread, never the audio thread, under an instruction and a memory limit.
  A limit that is reached stays reached until the outermost call returns, whatever the script catches.
- Finalizers are refused (`script.finalizer`): they run where the instruction limit cannot see them.

Music code uses the same Lua with its own library and limits ([ADR-0121](0121-music-code.md)).

## Why

Every command already checks its arguments and explains what is wrong, so the language needs no types of
its own. Language models and musicians know Lua.

## Alternatives

- **Luau:** gradual types and a sandbox, in a much larger codebase that fewer people know.
- **LuaJIT:** speed does not matter for scripts that call commands, and it is Lua 5.1.
- **QuickJS:** larger, and harder to embed under limits.
