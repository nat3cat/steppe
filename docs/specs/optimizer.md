# The parameter optimizer

`optimize.start` tunes a plug-in's continuous parameters towards a reference
sound or a measured profile. The agent chooses the structure (modules, routing,
which knobs matter, a phrase that exercises the sound); the optimizer finds the
numbers. Arguments, results and errors are in the generated command reference.

- `libs/optimize`: CMA-ES. It knows nothing about audio.
- `host/sandbox/src/optimize_commands.cpp`: the command; `tuned_params.cpp`,
  `optimize_loss.cpp` and `optimize_job.cpp` beside it: which parameters it
  tunes, the loss, the run.

## Search

(μ/μ_w, λ)-CMA-ES written from N. Hansen's tutorial (arXiv:1604.00772) with its
default strategy parameters. `Cmaes` is the ask/tell core; `minimize()` drives
it. It stops on the evaluation or time budget, a reached target, stagnation, or
a collapsed step size. A failed candidate has an infinite loss, ranks last and
is counted in the result.

Every parameter is searched in its normalized domain, so a logarithmic frequency
and a linear percentage are equally easy. Bounds are handled by mirroring.
Integers and enums are never tuned: structure is the agent's choice. A run takes
at most 32 parameters.

The same seed, inputs and parameter order give the same result bit for bit. The
order matters because random numbers are drawn per coordinate.

Two defaults come from measuring searches against hidden patches of the Marram [session reader](session-readers.md):

- **The first step is 0.05 for a reference, 0.2 for a profile.** A reference
  search starts from a patch that is already close. At 0.2 of a full range one
  step is a factor of eight on a logarithmic time, and the search never
  improved on its start.
- **`"auto"` searches a window around each current value**
  (`optimize_range.h`): two octaves either way for frequency, time and pitch
  intervals, a quarter of the range for the rest. A key named without bounds
  keeps its full range, for answers far from the current patch.

`"auto"` takes continuous, modulatable, active parameters and leaves out
performance and placement (`voice.*`, pan, curves, delays, velocity) and the
output level, so a search cannot win by getting louder.

## Loss

A candidate is loudness-matched to the reference first. The match is a gain on
the analysis input; the stored render is untouched. The loss is
`Σ weight · (distance / scale)²` over these terms, and every run reports each
term's share.

| term | distance | weight | scale |
|---|---|---:|---:|
| `ltas` | RMS of the third-octave spectrum difference | 1.0 | 3 dB |
| `bands` | RMS of the named bands' level difference | 0.5 | 2 dB |
| `centroid` | ratio of median centroids | 0.5 | 0.25 oct |
| `trajectory` | RMS ratio of the centroid tracks over time | 1.0 | 0.1 oct |
| `flatness`, `flux` | difference of medians | 0.3 | 0.05, 0.02 |
| `envelope.attack`, `.decay20`, `.release` | `abs(log2((a + 10 ms) / (b + 10 ms)))` | 1.0 | 0.43 |
| `harmonics` | RMS of harmonics 2 to 8 | 0.5 | 3 dB |
| `inharmonicity` | difference | 0.3 | 0.01 |
| `stereo` | width difference | 0.2 | 0.1 |

- Envelope times are heard as ratios, and the 10 ms offset keeps the term
  bounded near zero. A time measured on one side only counts as a distance of
  1.43.
- `trajectory` is what makes a filter envelope's decay identifiable.
- Harmonic terms apply only when both sounds are pitched.

A profile adds one term per target: core-analysis' normalized distance with the
profile's weight. `compare` reports the same loss through
`detail::referenceScore`, so an agent can score a render without a search.

## Job

The command returns a job (`job.wait`, `job.cancel`; see
[the command bus](command-bus.md)) and refuses to run in a batch, because a job
cannot be rolled back.

- The model thread snapshots the plug-in's state. One worker thread creates,
  runs and destroys its own clone, reads and analyses the reference, and renders
  candidates in order.
- Cancellation is checked before each candidate, between render and analysis,
  and before publishing. A cancelled job never publishes a render.
- When every candidate fails, the job fails with the first cause.
- The result holds a merge patch for `patch.merge` and the id of the best
  render, which joins the session at the next command. Nothing is applied.

`sandbox-optimize.tests` recovers a hidden cutoff, resonance and decay within
10 % in 300 evaluations, reaches a profile's centroid and covers cancellation.
`optimize.tests` checks the algorithm on standard functions.
