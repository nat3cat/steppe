# ADR-0007: One registry of commands for the interface, agents, scripts and tools

## Decision

- **Every change of state is a command**, declared once in C++ with its schema, errors and examples. The
  interface, MCP, the control socket and Lua call the same ones. The reference, the tool list and the
  bindings are generated from the registry, and each example is a test.
- A command is a `query`, an `edit` (a new version of the project, undoable) or an `action` (playing,
  rendering, devices). `batch` is one transaction and one undo step.
- **Errors are for acting on:** all problems at once, each with a code, a path and a hint. Warnings of a
  successful command are in its reply under `warnings`, the same in every transport.
- **The control protocol** is JSON-RPC 2.0, a message a line, on a Unix socket only the user can open.
  MCP is a thin adapter, in the process or as a proxy.
- **MCP shows about fifty tools**, chosen so that an agent sees that it can write music code, patch racks
  and shape sounds, plus `describe`, `query` and `exec` for the rest. `describe` goes from groups to one
  group to one command. Each level has a byte budget that a test holds: when one is full, split the group
  or shorten the text, never raise the budget. `--tools all` lists everything.
- **The socket has limits**: message size, values in a message, work waiting, and a separate thread for
  output, so that a stuck client cannot stop the app.
- **Only a request that certainly was not sent is sent again.** An edit without an answer may have
  happened.
- **A server holds the lock file beside its socket for as long as it lives.** The lock says who owns the
  socket; trying to connect cannot, since macOS refuses a busy server and a dead one alike.

## Why

Whatever the mouse can do, an agent can do, with one implementation and one test. Listing all commands as
tools cost 330 KB before the first call; many clients put that into the model's context.

## Alternatives

- **gRPC:** code generators and errors a language model cannot read. MCP is JSON-RPC too.
- **An interface description language:** another language and build step for what the C++ declaration
  already says.
- **Falling back to the full catalogue with an older app:** hides the mismatch. The proxy says to update
  both.
