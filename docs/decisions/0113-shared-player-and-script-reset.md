# ADR-0113: Share the Script Player build and generate audio reset routines

**Accepted 2026-12-14.** Amends [ADR-0109](0109-shared-stock-plugin-build.md)
§2 and §4. Amended by [ADR-0155](0155-scratch-buffer-reset.md): an internal
`ScratchBuffer` is not cleared on reset. See the [plugin guide](../../plugins/README.md) and the
[sandbox contract](../specs/sandbox.md).

## Context

Script Player built the framework and compiler again in a nested project.
Stock scripts also restored an entire prepared object on every transport
reset. Copying editor data, fixed sample tables and empty delay buffers
could take longer than the audio callback budget.

## Decision

Build Script Player alongside the stock plugins. Reuse compiled host libraries
where their ABI and instrumentation match. Keep private builds for Windows
static CRT modules and for host-only ASan/UBSan instrumentation. Each plugin
still ships as a self-contained binary.

Maintain the MIT template directly in this repository. Exercise its DSP and
probe tests directly in the shared build. Exercise the standalone build
through source exports. Keep Steppe-specific dependencies outside the template.

Use the script compiler's analysis of audio hooks to generate typed native
reset assignments and equivalent copy ranges for JIT and interpreted code.
Omit only fields the compiler can prove safe to skip. Keep a full copy when
the analysis cannot establish that guarantee, including for editable exports
whose source can change after generation.

A prepared, empty delay or byte-zero buffer needs only its dimensions in
the reset image. Reset restores zeros into the already allocated storage.
The optimization applies only to the host's snapshot after preparation.

## Consequences

Every product still has its own processor and module checks. A regression
in the common layer can affect every product, so the shared tests cover
repeated preparation, allocation-free reset, restored audio and equivalence
across the three execution paths. No public script annotations, plugin ABI
changes or state migrations are required.

## Alternatives considered

A script-authored reset hook would make every author responsible for finding
all mutable state. Comparing entire objects during reset would keep the
large memory reads on the audio thread. Compiler analysis moves that work
to preparation while retaining a conservative fallback.
