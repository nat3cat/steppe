// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Running a plan: one block of its nodes, and moving it to a position.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "playback/executors.h"
#include "playback/plan.h"
#include "playback/workers.h"
#include "realtime/live_workers.h"

namespace supple::engine::detail {

// A plugin module's stage (plugin_module.cpp): its automation for `n` frames
// from `offset` in `block`, then the plug-in in place on `audio`.
bool runModuleStage(Plan& p, Stage& st, const ChainAudio& audio, std::uint32_t offset,
                    std::uint32_t n, const host::Transport& transport, SongClock block,
                    const void* self, std::vector<host::Event>* sortScratch = nullptr) SUPPLE_RT;
// An edge's signal summed into `into` through its compensation delay.
void addEdge(Plan& p, Edge& e, Stereo& into, SongClock song, std::uint32_t n) SUPPLE_RT;
// One link of `e` (ADR-0020), linear, at its `linkGain`, added to `to` in the same way.
void addLink(Plan& p, Edge& e, Edge::AuxLink& link, float* to, std::uint32_t n) SUPPLE_RT;

const Stereo& edgeSignal(const Plan& p, const Edge& e) SUPPLE_RT;

// Audio thread: one block of node `index` at plan sample `pos` (its sources
// must have been processed for this block). The node, its plug-ins included,
// runs with FTZ/DAZ set; the caller's MXCSR is restored (ADR-0012). `self`:
// with several executors, only stages whose instance this executor owns are
// processed (the rest pass through); null: no ownership check.
bool processNode(Plan& p, std::size_t index, std::int64_t pos, std::uint32_t frames,
                 const host::Transport& transport, const void* self = nullptr) SUPPLE_RT;
// Audio thread: one block of every node at plan sample `pos`, in order.
// `playing` false: the transport is stopped — plugins and monitored inputs
// run, items and MIDI do not play (and `pos` should not advance).
bool processBlock(Plan& p, std::int64_t pos, std::uint32_t frames, bool playing = true,
                  const LoopRange* loop = nullptr) SUPPLE_RT;
// The same on the worker pool (the caller helps): bit-identical results.
// Not SUPPLE_RT itself (it wakes the helpers); every node task is.
bool processBlockOn(Workers& workers, Plan& p, std::int64_t pos, std::uint32_t frames,
                    const LoopRange* loop = nullptr);
// Callback fork-join; split selects the live subgraph, otherwise all nodes.
// Transport/device input and buffers stay immutable until all helpers depart.
// `catchesUp`: what is left of the frames that take chains may hear besides in this callback
// (shareCatchUp); null: they hear all they lack.
bool processCallbackBlock(LiveWorkers* workers, Plan& p, std::int64_t pos, std::uint32_t frames,
                          bool playing, bool split, const void* self,
                          const LoopRange* loop = nullptr,
                          std::int64_t* catchesUp = nullptr) SUPPLE_RT;
// The renderer's nodes only: on `workers`' pool over rendererGraph (the
// caller helps), or serially in rendererNodes order when `workers` is null or
// has no helpers. `playing` as for processBlock.
// Not SUPPLE_RT itself (it wakes the helpers); every node task is.
bool processRendererBlock(Workers* workers, Plan& p, std::int64_t pos, std::uint32_t frames,
                          const void* self, const LoopRange* loop = nullptr, bool playing = true);
// Repositions the cursors and clears the delay lines of the live nodes (or
// of the others) and of the edges into them.
// `restartConsole` false: an executor continues the nodes (a plan swap, or
// the live region taking nodes over from the renderer), keeping voices.
void locateClass(Plan& p, std::int64_t pos, bool live, bool restartConsole = true) SUPPLE_RT;
// What a node keeps where the song goes on from another position.
enum class Relocation {
    Continue,  // everything: another plan or executor plays on (restartConsole false)
    RingOn,    // what sounds: a cut in a strip someone is heard on (Node::heard)
    Afresh,    // nothing, as an offline render begins
};
// locateClass for one node; a song that jumps has forgotten its passes first.
void locateNode(Plan& p, Node& n, std::int64_t pos, Relocation how) SUPPLE_RT;
// A cut in the strips that ring on: the song's notes end with the next block.
void endSong(Plan& p, NodeClass cls) SUPPLE_RT;
// `n` and the racks before it were located afresh while someone is heard through
// them: the step in its own signal, and in what those racks send it, is taken
// off (RestartTail). Nothing for a node nobody is heard through.
void smoothRestart(Plan& p, Node& n) SUPPLE_RT;
// What `n` keeps of the sound that it and what comes to it played last, to go on from there.
void forgetPlayed(Plan& p, Node& n) SUPPLE_RT;
// Audio thread: repositions every playback cursor at `pos` (events,
// automation) and clears delay lines: locateNode for every node. Plugins
// are not touched. Plan adoption passes restartConsole=false to preserve
// console state and mixer ramps.
void locate(Plan& p, std::int64_t pos, bool restartConsole = true) SUPPLE_RT;
// Where playback goes on after the block [pos, pos + frames) (ADR-0014): behind the end of `loop`
// at its start. In what reaches the loop's end here, each node and stage of `cls` as far behind the
// transport as latency compensation has it (LoopFold), the next pass begins: notes held there get
// note-offs at the start of the next block; delay lines and plug-in tails go on, console seeds
// start again.
std::int64_t passOn(Plan& p, const LoopRange& loop, std::int64_t pos, std::uint32_t frames,
                    NodeClass cls) SUPPLE_RT;
// Of the block [pos, pos + frames) of a unity plan, the frames before one where a pass of `loop`
// begins, at the transport or at something behind or ahead of it, or where a take chain is left
// that the next pass enters again (untilLeft): a block ends there.
std::uint32_t untilPasses(Plan& p, const LoopRange& loop, std::int64_t pos, std::uint32_t frames,
                          NodeClass cls) SUPPLE_RT;
// Of the frames [pos, pos + frames), those before one where a pass begins, at the transport or at
// something behind or ahead of it.
std::uint32_t inOnePass(const Plan& p, std::int64_t pos, std::uint32_t frames, bool live) SUPPLE_RT;
// passOn for the stages of `chain`, which have heard the frames [from, to).
void beginPasses(const Plan& p, std::span<Stage> chain, std::int64_t from, std::int64_t to,
                 bool live) SUPPLE_RT;
// The transport goes on from `pos` in `loop`: the passes of `cls` know what comes (LoopFold).
void loopWithin(Plan& p, const LoopRange& loop, std::int64_t pos, NodeClass cls) SUPPLE_RT;
// The song jumps for the nodes of `cls`: what is behind has no pass before to play to its end.
void forgetPasses(Plan& p, NodeClass cls) SUPPLE_RT;
// A run starts at the plan's next block (ADR-0096, Stage::modRunStart):
// locates and wraps start one per node; an offline render calls this
// before its first block.
void startModulationRun(Plan& p) SUPPLE_RT;
// One stage's modulation events for a block (plan_process.cpp): after its
// automation, at each point of the absolute grid (SongClock::grid); `origin` is
// the plan's first sample. Exposed for tests.
void modulateStage(Plan& p, Stage& st, const SongClock& song, std::uint32_t n, std::int64_t origin,
                   const void* self, std::vector<host::Event>* sortScratch = nullptr) SUPPLE_RT;
// The device output for `k` frames (ADR-0056): every output master's main
// pair at its channels (taps beyond `width` are skipped), the rest silent.
// `out[c] + offset` receives channel c. A channel's first tap is copied, so a
// single master reaches the device bit-exact; further taps add.
void writeOutputs(Plan& p, float* const* out, std::uint32_t width, std::uint32_t offset,
                  std::uint32_t k) SUPPLE_RT;

// `loop`: the executor's transport loop, for plugins that follow it.
host::Transport transportAt(const Plan& p, std::int64_t sample, const LoopRange* loop = nullptr,
                            bool live = false) SUPPLE_RT;
// The song at a time on the timeline, in seconds: tempo, beat, bar and meter
// from the tempo map (transportAt without playrate or loop).
host::Transport transportAtSeconds(const Plan& p, double seconds) SUPPLE_RT;

}  // namespace supple::engine::detail
