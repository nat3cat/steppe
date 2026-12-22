# ADR-0162: The engine is one-shot, behind its header, and made of classes by subject

The contract is [realtime](../specs/realtime.md#executors). The executors and who owns which state are
[ADR-0107](0107-executors.md).

## Decision

- **`realtime.h` declares the engine and nothing else.** State, threads and executors are `Engine::Impl`, in a
  header only the engine library and its tests include.
- **An engine runs once**, from `start()` to `stop()`. Starting again makes a new one. What outlives it
  (plug-in instances, decoded audio, preferences) belongs to its owner and is passed in.
- **A subject with state of its own is a class** that holds both sides of its exchange between the threads:
  the launch queue, the audition, the metronome, the plug-ins' outputs. New state goes to such a class, not to
  `Impl`.
- **The launcher's main-thread classes see the engine through `PlaybackView`**: the plan and session in force,
  the transport, and how far it was heard. They never hold an engine.

## Why

Every change to the engine rebuilt the application, the interface and their tests. The launcher was about 150
members and functions of `Engine`, and nothing said which of the rest it needed. Each member also needed a
value for "after the last run", and a missed one was a bug.

## Alternatives

- **An abstract interface:** a second list of every function, for one implementation.
- **Splitting the compiled plan as well:** the executors carry state from one plan to the next across all of
  it. Its headers and sources are split by subject instead.
