// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/offline.h"

#include "launcher/clip_launch.h"
#include "playback/plan_compile.h"
#include "playback/plan_process.h"
#include "playrate/rate_sources.h"
#include "project/spliced_takes.h"
#include "rack/rack_pool.h"
#include "rack/rack_process.h"

#include "playback/plan.h"
#include "playrate/stretch.h"
#include "render/render_view.h"
#include "render/render_watch.h"
#include "supple/audio/audio_store.h"
#include "supple/model/freeze.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <set>
#include <thread>

#include "supple/base/sha256.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
#include "supple/dsp/dsp.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/model/versions.h"
#include "supple/params/params.h"
#include "supple/time/timeline.h"

namespace supple::engine {

using model::Id;
using model::Kind;
using model::Session;
using namespace detail;

namespace {
// ADR-0081: a render's bridged calls wait with its own deadline, from its
// first activation to its last stopProcessing, and the process-wide one
// returns after it.
class RenderDeadlines {
  public:
    RenderDeadlines(std::vector<host::Instance*> list, int ms) : instances_(std::move(list)) {
        for (host::Instance* in : instances_) in->setCallDeadlineMs(std::max(ms, 1));
    }
    ~RenderDeadlines() {
        for (host::Instance* in : instances_) in->setCallDeadlineMs(0);
    }
    RenderDeadlines(const RenderDeadlines&) = delete;
    RenderDeadlines& operator=(const RenderDeadlines&) = delete;

  private:
    std::vector<host::Instance*> instances_;
};

// A stop or a cancel kills the render's own bridges, so a render blocked
// in a bridged call (activation, reset, flush, start, a block or
// stopProcessing) returns within a wait step instead of at its deadline.
// Every caller gives a render a pool of its own, so no one else uses them.
// The watch looks every 10 ms; what it does is decided by the request, not
// the clock. It runs only while the render has bridged instances.
RenderWatchTestHooks gWatchHooks;  // tests only, set while no render runs

class RenderWatch {
  public:
    RenderWatch(std::vector<host::Instance*> list, const OfflineSettings& opt)
        : instances_(std::move(list)), opt_(opt) {
        std::erase_if(instances_, [](host::Instance* in) { return !in->isolated(); });
        if (instances_.empty()) return;
        thread_ = std::thread([this] {
            nameThread("render-watch");
            std::unique_lock lock(mutex_);
            while (!finished_) {
                if (requested(opt_)) {
                    for (host::Instance* in : instances_) in->abandonBridge();
                    if (gWatchHooks.killed) gWatchHooks.killed(gWatchHooks.context);
                    abandoned_.store(true, std::memory_order_release);
                    return;
                }
                wake_.wait_for(lock, std::chrono::milliseconds(10));
            }
        });
    }
    ~RenderWatch() { finish(); }
    RenderWatch(const RenderWatch&) = delete;
    RenderWatch& operator=(const RenderWatch&) = delete;
    // A stop or a cancel was asked for.
    static bool requested(const OfflineSettings& opt) {
        return opt.stopToken.stop_requested() ||
               (opt.cancelFlag && opt.cancelFlag->load(std::memory_order_relaxed));
    }
    // Ends the watch; after it, abandoned() no longer changes.
    void finish() {
        if (gWatchHooks.finishing) gWatchHooks.finishing(gWatchHooks.context);
        {
            std::lock_guard lock(mutex_);
            finished_ = true;
        }
        wake_.notify_one();
        if (thread_.joinable()) thread_.join();
    }
    // The watch killed the render's bridges.
    bool abandoned() const { return abandoned_.load(std::memory_order_acquire); }

  private:
    std::vector<host::Instance*> instances_;
    const OfflineSettings& opt_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool finished_ = false;
    std::atomic<bool> abandoned_{false};
    std::thread thread_;
};

Error renderCancelled() {
    return Error("job.cancelled", "offline render cancelled", {},
                 "submit a new render job if its output is still wanted; the cancelled job "
                 "cannot resume");
}
}  // namespace

void setRenderWatchTestHooks(const RenderWatchTestHooks& hooks) { gWatchHooks = hooks; }

namespace {

// The rows OfflineSettings::songClock gets for a block that has just been processed: its first
// frame and its last, and, between them, the frames where the clock bends. A step in a playrate
// envelope falls at any frame, not at a block start, and the song position is straight between
// two rows. So every frame of a stretch is read and compared with the straight line between its
// ends (at most 62 reads), and the stretch is split at the frame that is furthest off while that
// is more than kClockTolerance song seconds: far above float noise and a fiftieth of the slack a
// note's place has at 120 bpm. Splitting at the worst frame, not at the middle, finds two
// opposite bends in one stretch too. The block's frames are still in the timeline's history.
// Unity is straight by construction (no reads), and a constant rate adds nothing.
constexpr double kClockTolerance = 1e-8;
template <class At>
void refineClock(std::vector<std::pair<std::int64_t, double>>& rows, const At& at, std::int64_t lo,
                 double from, std::int64_t hi, double to) {
    std::int64_t worst = lo;
    double worstSeconds = 0, worstOff = 0;
    for (std::int64_t frame = lo + 1; frame < hi; ++frame) {
        const double heard = at(frame);
        const double straight =
            from + (to - from) * static_cast<double>(frame - lo) / static_cast<double>(hi - lo);
        if (std::abs(heard - straight) > worstOff) {
            worst = frame;
            worstSeconds = heard;
            worstOff = std::abs(heard - straight);
        }
    }
    if (worstOff > kClockTolerance) {
        refineClock(rows, at, lo, from, worst, worstSeconds);
        refineClock(rows, at, worst, worstSeconds, hi, to);
        return;
    }
    rows.emplace_back(hi, to);
}
void appendSongClock(std::vector<std::pair<std::int64_t, double>>& rows, const detail::Plan& p,
                     std::int64_t pos, std::int64_t song, std::uint32_t n) {
    const auto at = [&](std::int64_t frame) { return p.rateSeconds(song + (frame - pos)); };
    const double first = at(pos);
    rows.emplace_back(pos, first);
    if (n < 2) return;
    if (p.rateEnabled)
        refineClock(rows, at, pos, first, pos + n - 1, at(pos + n - 1));
    else
        rows.emplace_back(pos + n - 1, at(pos + n - 1));
}

// One render: the session as the settings ask for it, compiled and prepared on
// this thread, rendered on an audio thread of its own.
class OfflineRender {
  public:
    OfflineRender(const Session& session, InstancePool& pool, const OfflineSettings& settings)
        : session_(session), pool_(pool), opt_(settings) {}
    Result<OfflineResult> run();

  private:
    // --- What to render ---
    Status checkRange() const;
    Result<Session> view() const;  // the tracks and items heard
    // `view` with the items it leaves out that have a say in how its takes sound.
    Session sources(const Session& view) const;
    Status prepare(const Session& view);
    Status selectOutput();
    // The render's length in stream frames, and where in it the launches and the
    // cue fall.
    Status placeInTime();
    Status placeOnRate(std::int64_t timelineLength);
    std::int64_t mostFrames() const;
    Status openOutput();

    // --- The audio thread ---
    void render(detail::Workers& workers);
    // A launch of the log at a node (NodeLaunch): with its early halves, or a
    // rack Notes feed's.
    struct Switch {
        enum class What : std::uint8_t { Input, Warm, Launch };
        std::int64_t at = 0;
        std::size_t node = 0;
        LaunchAction action;
        What what = What::Launch;
        int feed = -1;
        Id clip;
        bool carried = false;           // what its track begins in
        std::int64_t switchStream = 0;  // Warm: the stream frame of its switch
    };
    std::vector<Switch> switches() const;
    void apply(const Switch& s);
    // The processed block's output into block_.
    void capture(std::uint32_t n);
    // A freeze's tail after the captured block at `pos`: false when the render is
    // to end, settled or because it never will.
    bool tailGoesOn(std::int64_t pos, std::uint32_t n);
    // The captured block's part of the output to the sink.
    Status deliver(std::int64_t pos, std::uint32_t n);
    // What a freeze held back, to the sink: more was heard after it.
    Status release();
    void reportProgress(std::int64_t done);
    // The tail the output's plug-ins report, in frames; -1: no end, none within
    // the most that a render waits for, or one of them doesn't say.
    std::int64_t reportedTail() const;

    // --- What came of it ---
    // The instances the render lost while it ran; one that had failed before
    // keeps its behaviour.
    struct Watched {
        host::Instance* instance = nullptr;
        Id fx;
        bool failedBefore = false;
        bool lost() const { return !failedBefore && instance->failed(); }
    };
    // `log`: what the plug-ins said, for a failure of theirs.
    Status outcome(const std::vector<std::string>& log);
    Status tailOutcome() const;
    std::vector<std::string> takeWarnings();
    OfflineResult result();

    const Session& session_;
    InstancePool& pool_;
    const OfflineSettings& opt_;
    MediaCache localMedia_;
    Plan plan_;
    // From the compile on every bridged call of the render has its deadline and
    // its stop, activation while preparing included.
    std::optional<RenderDeadlines> deadlines_;
    std::optional<RenderWatch> watch_;
    std::vector<Watched> watched_;

    Node* output_ = nullptr;  // whose signal is captured
    std::int64_t outputLatency_ = 0;
    LoopRange loop_;
    std::vector<LaunchLogEntry> launches_;  // at stream frames
    std::int64_t contentFrames_ = 0, tailFrames_ = 0, total_ = 0, cueFrame_ = 0;
    audio::AudioData held_;  // the output, without a sink of the caller's
    audio::AudioDataSink holder_{held_};
    FrameSink* sink_ = nullptr;
    std::optional<FrameBlock> block_;
    std::optional<ConsoleDecode> stemDecoder_;
    // Per channel of a freeze whose print also holds what goes into the effects: as late as they
    // are, so that the print's frames are the song's.
    std::vector<MonoDelay> beforeFx_;

    std::chrono::steady_clock::time_point progressAt_ =
        std::chrono::steady_clock::time_point::min();
    std::int64_t minimumTail_ = 0, quietFrames_ = 0;
    std::int64_t renderedFrames_ = 0, expectedFrames_ = 0;
    // A freeze listens for longer than it prints: to `printEnd_` for as long as
    // nothing more is heard. What came after that is held back, per channel.
    std::int64_t printEnd_ = 0, delivered_ = 0, listened_ = 0;
    std::vector<std::vector<float>> heldBack_;
    bool settled_ = false, endless_ = false;
    std::optional<Error> preparationError_, sourceError_, sinkError_;
    bool startFailed_ = false, failed_ = false, cancelled_ = false;
};

constexpr double kMaxTailSeconds = 600;
// A plug-in that doesn't know when it ends: how long nothing may come until
// nothing will, and after how long what still sounds is taken to go on for ever.
constexpr double kUnsureSeconds = 10, kEndlessSeconds = 120;
constexpr std::size_t kMostHeldBack = std::size_t{1} << 24;  // samples of all channels

// Held audio stops at 2 GiB. What goes to a sink may be as long as a media file.
std::int64_t OfflineRender::mostFrames() const {
    return opt_.sink ? model::kMaxMediaFrames : std::int64_t{1} << 28;
}

Status OfflineRender::checkRange() const {
    if (!(opt_.endSeconds > opt_.startSeconds))
        return Error("engine.range", "the render range is empty", {}, "end must be after start");
    if (opt_.blockSize < 1 || opt_.blockSize > 8192)
        return Error("engine.block_size", "block size out of range", {}, "1 .. 8192");
    if (!(opt_.tailSeconds >= 0 && opt_.tailSeconds <= kMaxTailSeconds))
        return Error("engine.tail", "tail out of range", {}, "0 .. 600 s");
    SUPPLE_TRY(model::checkedSeconds(session_, opt_.startSeconds, "/start_seconds"));
    SUPPLE_TRY(model::checkedSeconds(session_, opt_.endSeconds, "/end_seconds"));
    // Reject obvious expanded-output excess before constructing media/DSP state
    // or iterating the inverse clock. Envelopes get an optimistic 4x bound;
    // their exact duration is checked by the bounded inverse-clock prepass.
    const auto& project = *session_.project;
    const double fastest = !opt_.applyMasterPlayrate                 ? 1.
                           : model::activePlayrateEnvelope(session_) ? model::kMaxPlayrate
                                                                     : project.playrate.rate;
    const long double minimumFrames =
        ((static_cast<long double>(opt_.endSeconds) - static_cast<long double>(opt_.startSeconds)) /
             static_cast<long double>(fastest) +
         static_cast<long double>(opt_.tailSeconds)) *
        static_cast<long double>(project.sampleRate);
    if (minimumFrames > static_cast<long double>(mostFrames()))
        return Error("engine.too_long", "playrate-expanded render exceeds the frame budget",
                     "/end_seconds", "shorten the timeline range or increase the master playrate");
    return okStatus();
}

Result<Session> OfflineRender::view() const {
    Session view =
        opt_.track ? upstreamSession(session_, *opt_.track, opt_.auditionNotes) : session_;
    // What goes into a frozen channel's effects, where its print doesn't hold it.
    if (const auto* tapped = opt_.track ? view.tracks.find(*opt_.track) : nullptr;
        tapped && tapped->freeze && opt_.tap == model::Tap::PreFx &&
        !model::printsBeforeFx(session_, *tapped)) {
        auto thawed = std::make_shared<model::Track>(*tapped);
        thawed->freeze.reset();
        model::IdMap<model::Track>::Builder tracks(view.tracks);
        tracks.put(*opt_.track, view.tracks.entry(*opt_.track)->rev, std::move(thawed));
        view.tracks = tracks.build();
    }
    if (opt_.throughMaster) {
        if (!session_.tracks.contains(*opt_.throughMaster) || *opt_.throughMaster == model::kMaster)
            return Error("track.unknown", "through-master stem track does not exist", "/track",
                         "use an existing track id from track.list");
        // One exclusive solo uses precisely the playback compiler's signal-path
        // semantics, including nested parents and ordinary sends. Existing
        // solos/solo-defeat must not add other contributors to this stem.
        model::IdMap<model::Track>::Builder tracks(session_.tracks);
        for (const auto& entry : session_.tracks) {
            auto soloed = std::make_shared<model::Track>(*entry.value);
            soloed->solo = entry.id == *opt_.throughMaster ? model::Solo::On : model::Solo::Off;
            tracks.put(entry.id, entry.rev, std::move(soloed));
        }
        view.tracks = tracks.build();
        model::IdMap<model::TrackGroup>::Builder groups(session_.groups);
        for (const auto& entry : session_.groups) {
            if (!entry.value->vca || !entry.value->vca->solo) continue;
            auto control = std::make_shared<model::TrackGroup>(*entry.value);
            control->vca->solo = false;
            groups.put(entry.id, entry.rev, std::move(control));
        }
        view.groups = groups.build();
    }
    // A stem of a channel or buss (isolated or through the master) and a
    // freeze capture leave the masters' own items out: they belong to no
    // channel (ADR-0056). A master's mix keeps them.
    if (opt_.track || opt_.throughMaster || opt_.freezeTrack)
        view.items = view.items.where([&](const auto& entry) {
            const model::Track* owner = view.tracks.find(entry.value->track);
            return !owner || owner->type != model::StripType::Master;
        });
    if (!opt_.leftOut.empty() || !opt_.unfaded.empty()) {
        view.items =
            view.items.where([&](const auto& entry) { return !opt_.leftOut.contains(entry.id); });
        model::IdMap<model::Item>::Builder items(view.items);
        for (const Id id : opt_.unfaded) {
            const auto* entry = view.items.entry(id);
            if (!entry) continue;
            auto item = std::make_shared<model::Item>(*entry->value);
            item->fadeIn.length = item->fadeOut.length = 0;
            items.put(id, entry->rev, std::move(item));
        }
        view.items = items.build();
    }
    return view;
}

Session OfflineRender::sources(const Session& view) const {
    // The whole session but for the items: so no unrelated track, which may
    // legitimately have missing media, is decoded.
    Session out = session_;
    std::set<Id> takes;
    for (const auto& entry : view.items)
        if (entry.value->activeTake) takes.insert(*entry.value->activeTake);
    const model::StretchedTogether together(session_);
    std::set<Id> with = together.with(takes), files;
    for (const Id take : takes)
        if (const auto* played = session_.takes.find(take); played && played->source)
            files.insert(*played->source);
    // From item to item: only what is left out by name lies beside what is heard, and what was
    // recorded with that meets others with it, also what is a print of that now.
    std::set<Id> met;
    if (!opt_.leftOut.empty() || with.size() > takes.size() ||
        together.files(takes).size() > files.size()) {
        const model::TakeOwners owners(session_);
        met = detail::SplicedTakes(session_, owners, session_.project->sampleRate).rowsOf(takes);
        with.merge(together.with(met));
    }
    takes = std::move(with);
    const auto plays = [&](const auto& entry) {
        return view.items.contains(entry.id) ||
               (entry.value->activeTake && met.contains(*entry.value->activeTake));
    };
    out.items = session_.items.where([&](const auto& entry) {
        return plays(entry) || std::ranges::any_of(entry.value->takes,
                                                   [&](Id take) { return takes.contains(take); });
    });
    model::IdMap<model::Item>::Builder items(out.items);
    for (const auto& entry : out.items) {
        if (plays(entry)) continue;
        // It only has a say in how they are stretched.
        auto item = std::make_shared<model::Item>(*entry.value);
        item->activeTake.reset();
        items.put(entry.id, entry.rev, std::move(item));
    }
    out.items = items.build();
    if (!plan_.clipPlayers) out.clips = {};
    return out;
}

Status OfflineRender::prepare(const Session& view) {
    if (opt_.modules) pool_.racks().setCatalog(opt_.modules);
    auto compiled = detail::compile(view, pool_, opt_.startSeconds, opt_.blockSize);
    if (!compiled) return std::move(compiled).error();
    plan_ = std::move(*compiled);
    deadlines_.emplace(plan_.instances, opt_.bridgeDeadlineMs);
    watch_.emplace(plan_.instances, opt_);
    if (RenderWatch::requested(opt_)) return renderCancelled();
    if (!opt_.applyMasterPlayrate) plan_.rateEnabled = plan_.rateStretch = false;
    plan_.projectDir = opt_.projectDir;
    plan_.media = opt_.media ? opt_.media : &localMedia_;
    // Without a launch log a render plays the arrangement only (ADR-0097): no
    // clip audio is prepared and no clip player or chain compiled, so a clip's
    // warnings never reach it.
    plan_.clipPlayers = !opt_.launches.empty();
    if (!plan_.clipPlayers) detail::dropClipChains(plan_);
    if (opt_.freezeProbe) {
        plan_.preparedSources = std::make_shared<const PreparedSources>();
    } else {
        auto prepared = plan_.media->prepareSources(sources(view), plan_.projectDir, plan_.rate,
                                                    [&] { return RenderWatch::requested(opt_); });
        if (!prepared) {
            if (RenderWatch::requested(opt_)) return renderCancelled();
            return std::move(prepared).error();
        }
        plan_.preparedSources = *prepared;
    }
    if (auto ready = detail::prepare(plan_, view); !ready) {
        watch_->finish();
        // A stop while it activated: the watch killed what it waited for.
        if (watch_->abandoned()) return renderCancelled();
        return ready;
    }
    // A pool's rack modules outlive a render, and a caller may render from
    // one pool more than once: the render restarts the modules it took, and
    // ends their notes, as a locate does, so it plays as from a fresh pool
    // (its first block runs the restart, on the render's audio thread).
    for (Node& node : plan_.nodes)
        if (node.rack)
            node.rack->resetModules = node.rack->resetNotes = node.rack->resetOutputs = true;
    // Its first block starts a run: every modulated parameter is sent there
    // (an instance from a pool may hold what an earlier render sent it).
    detail::startModulationRun(plan_);
    for (const Node& node : plan_.nodes)
        forEachStage(node, [&](const Stage& st) {
            if (st.instance) watched_.push_back({st.instance, st.fx, st.instance->failed()});
        });
    return okStatus();
}

Status OfflineRender::selectOutput() {
    output_ = findNode(plan_, opt_.master);
    if (!output_ || !output_->master)
        return Error("track.strip_type", "mix output must be a master", "/master",
                     "choose a master id from track.list");
    const auto track = opt_.freezeTrack ? opt_.freezeTrack : opt_.track;
    bool chain = true;  // its own latency counts: the tap follows its chain
    if (track) {
        output_ = findNode(plan_, *track);
        if (!output_)
            return Error("track.unknown", "track is absent from the render plan", "/track",
                         "use an existing track id from track.list");
        if (opt_.auditionNotes && !opt_.freezeTrack) {
            // Keep faders, including VCA gain and automation. Other members
            // of the same group (e.g. an upstream sidechain) keep their own
            // mute gates. Only the auditioned strip needs to be audible.
            output_->mute = false;
            output_->autoMute = {};
            for (auto& take : output_->takeChains) take.mute = {};
            for (auto& vca : output_->vcas.values) {
                vca.mute = false;
                vca.gate = {};
            }
        }
        // An analysis tap is isolated from the session's current solo state.
        for (Node& node : plan_.nodes) node.soloSilenced = false;
        for (Edge& edge : plan_.edges) edge.homeSilenced = false;  // rack sends (ADR-0062)
        chain = opt_.tap != model::Tap::PreFx;
    }
    outputLatency_ = output_->timelineShift + (chain ? output_->latChain : 0);
    if (opt_.track && opt_.tap == model::Tap::PostFader && !output_->master) {
        stemDecoder_.emplace();
        stemDecoder_->init(console::seedsFor(session_.project->seed, (output_->id.n << 3) | 4),
                           plan_.consoleDecode);
    }
    return okStatus();
}

std::int64_t OfflineRender::reportedTail() const {
    const auto chainTail = [this](const std::vector<Stage>& chain) {
        std::int64_t sum = 0;
        for (const auto& stage : chain) {
            if (!stage.instance || (stage.bypass && !stage.levels.bypass.active())) continue;
            const auto tail = stage.instance->tail();
            if (tail == UINT32_MAX || !stage.instance->reportsTail()) return std::int64_t(-1);
            sum += (std::int64_t(tail) + stage.os - 1) / stage.os;
        }
        return sum > time::samplesAt(kMaxTailSeconds, plan_.rate) ? -1 : sum;
    };
    const auto trackTail = chainTail(output_->chain);
    if (trackTail < 0) return -1;
    std::int64_t takeTail = 0;
    for (const auto& take : output_->takeChains) {
        const auto tail = chainTail(take.chain);
        if (tail < 0) return -1;
        takeTail = std::max(takeTail, tail);
    }
    const auto both = trackTail + takeTail;
    return both > time::samplesAt(kMaxTailSeconds, plan_.rate) ? -1 : both;
}

Status OfflineRender::placeInTime() {
    const std::int64_t origin = time::samplesAt(opt_.startSeconds, plan_.rate);
    const auto songFrame = [&](double seconds) {
        return time::samplesAt(seconds, plan_.rate) - origin;
    };
    // The launch log's replay wraps in plan samples, converted as the live
    // transport converts its loop (Engine::setLoop).
    if (opt_.loop) {
        if (plan_.rateEnabled)
            return Error("render.loop", "a looped render cannot follow a master playrate", "",
                         "render without the loop, or without the master playrate");
        loop_ = {songFrame(std::max(0.0, opt_.loop->first)),
                 songFrame(std::max(0.0, opt_.loop->second)), true};
    }
    if (opt_.freezeProbe) return okStatus();
    double tail = opt_.tailSeconds;
    if (opt_.freezeTail) {
        minimumTail_ = reportedTail();
        if (minimumTail_ < 0) minimumTail_ = time::samplesAt(kUnsureSeconds, plan_.rate);
        tail = kMaxTailSeconds;
    }
    tailFrames_ = time::samplesAt(tail, plan_.rate);
    if (opt_.cueSeconds && *opt_.cueSeconds > opt_.startSeconds)
        cueFrame_ = songFrame(std::min(*opt_.cueSeconds, opt_.endSeconds));
    launches_ = opt_.launches;
    contentFrames_ = songFrame(opt_.endSeconds);
    if (plan_.rateEnabled) SUPPLE_TRY(placeOnRate(contentFrames_));
    std::int64_t captureTail = 0;
    for (const Node& node : plan_.nodes)
        if (node.rack) captureTail = std::max(captureTail, node.rack->captureTail);
    const std::int64_t late = std::max(outputLatency_, captureTail);
    total_ = contentFrames_ + tailFrames_ + late;
    // A tail that goes on until it is quiet has most often ended by then.
    expectedFrames_ = opt_.freezeTail
                          ? contentFrames_ + late + minimumTail_ + time::samplesAt(1., plan_.rate)
                          : total_;
    if (total_ > mostFrames())
        return Error("engine.too_long", "render too long", {},
                     "shorten the render range or use a lower sample rate");
    return okStatus();
}

Status OfflineRender::placeOnRate(std::int64_t timelineLength) {
    // Count inverse-clock boundaries using bounded scratch/history. This
    // prepass never renders audio and never allocates an expanded timeline.
    auto& timeline = *plan_.timelines[0];
    // A cut, launch and render end at the same song position must
    // all land on the very same output frame, even inside a rate ramp.
    const auto firstAt = [&](std::int64_t lo, std::int64_t hi, std::int64_t reach) {
        while (lo < hi) {
            const auto mid = lo + (hi - lo) / 2;
            if (timeline.phase(mid) < double(reach))
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo;
    };
    std::size_t unplaced = opt_.launchesInSong ? 0 : launches_.size();
    bool needCue = cueFrame_ > 0;
    const auto place = [&](std::int64_t from, std::int64_t to) {
        const double reached = timeline.phase(to);
        while (unplaced < launches_.size() && reached >= double(launches_[unplaced].runningFrame)) {
            auto& launch = launches_[unplaced++];
            launch.runningFrame = firstAt(from, to, launch.runningFrame);
        }
        if (needCue && reached >= double(cueFrame_)) {
            cueFrame_ = firstAt(from, to, cueFrame_);
            needCue = false;
        }
    };
    std::int64_t device = 0;
    place(0, 0);
    while (timeline.phase(device) < double(timelineLength)) {
        if (RenderWatch::requested(opt_)) return renderCancelled();
        if (device + tailFrames_ + outputLatency_ > mostFrames())
            return Error("engine.too_long", "playrate-expanded render exceeds the frame budget", {},
                         "shorten the timeline range or increase the master playrate");
        const auto end = device + 4096;
        timeline.ensure(end);
        place(device, end);
        if (timeline.phase(end) >= double(timelineLength)) {
            device = firstAt(device, end, timelineLength);
            break;
        }
        device = end;
    }
    contentFrames_ = device;
    return okStatus();
}

Status OfflineRender::openOutput() {
    auto channels = opt_.freezeTrack ? std::size_t(2 + output_->auxCount) : 2u;
    if (opt_.freezeTrack && model::heardBeforeFx(session_, *opt_.freezeTrack)) {
        beforeFx_.resize(channels);
        for (MonoDelay& delay : beforeFx_) delay.init(output_->latChain);
        channels *= 2;
    }
    sink_ = opt_.sink ? opt_.sink : &holder_;
    SUPPLE_TRY(sink_->begin(plan_.rate, channels, total_ - outputLatency_));
    block_.emplace(channels, plan_.block);
    renderedFrames_ = total_;
    settled_ = !opt_.freezeTail;
    printEnd_ = opt_.freezeTail ? contentFrames_ + outputLatency_ + time::samplesAt(1., plan_.rate)
                                : total_;
    delivered_ = outputLatency_;  // the output starts late by its latency
    heldBack_.resize(channels);
    if (opt_.songClock) {
        // Room for a first and a last row per block up front; a bend inside a
        // block adds rows, which is a reallocation on the render's thread,
        // harmless. (They are appended by its block loop, never by
        // processBlock, which the live executors share.)
        opt_.songClock->clear();
        opt_.songClock->reserve(
            2 * static_cast<std::size_t>(total_ / std::min<std::int64_t>(plan_.block, 64)) + 16);
    }
    return okStatus();
}

std::vector<OfflineRender::Switch> OfflineRender::switches() const {
    // The launch log's replay (launcher.md): each channel switches at the
    // block boundary where its running frame reaches the anchor's, its log frame
    // plus its timeline shift. Without a loop the running frame is the song
    // position; with one the song wraps at the loop end as the live executors'
    // does, and the running frames go on. A rack Notes feed that follows the
    // track switches with it, at its rack's own position.
    std::vector<Switch> out;
    // The log's anchors are timeline samples (the live plan counts from 0); this
    // plan counts from the render's start. Beats are absolute in both.
    const std::int64_t origin = time::samplesAt(opt_.startSeconds, plan_.rate);
    // Its start is a relocation (launcher.md, "Phase"): each track's first
    // entry, at its running frame 0 and anchored off the start, is what was
    // carried there and plays as live relocated it: by its phase (a loop clip a
    // seek back carried before its anchor too), no crossfade. An entry anchored
    // at the start is a launch there, unless another one follows it at frame 0:
    // that is the launch then, a switch from what was carried. (By track, not
    // node: a modulated clip chain's node holds only its own clip's entries.)
    std::map<Id, int> atStart;
    for (const LaunchLogEntry& e : launches_) atStart[e.track] += e.runningFrame <= 0;
    std::set<Id> begun;
    for (const LaunchLogEntry& e : launches_) {
        const bool carried = begun.insert(e.track).second && e.runningFrame <= 0 &&
                             (e.anchorSample != origin || atStart[e.track] > 1);
        const auto kind = launchKind(e.action);
        for (std::size_t k = 0; k < plan_.nodes.size(); ++k) {
            const Node& node = plan_.nodes[k];
            // What was carried there plays from the node's first frame, in the
            // frames its timeline runs before the song's start too, as live
            // does: its notes and the chain after it have their full run-in.
            const std::int64_t at = carried ? 0 : e.runningFrame + node.timelineShift;
            LaunchAction action{kind, -1, e.anchorSample - origin, e.anchorBeat};
            if (node.rack)
                for (std::size_t f = 0; f < node.rack->notes.size(); ++f) {
                    const NotesFeed& feed = node.rack->notes[f];
                    if (feed.follows && feed.source == e.track &&
                        (kind != LaunchState::Kind::Clip || playerOf(feed, e.clip) >= 0))
                        out.push_back({.at = at,
                                       .node = k,
                                       .action = action,
                                       .feed = static_cast<int>(f),
                                       .clip = e.clip,
                                       .carried = carried});
                }
            if (node.id != e.track || node.players.empty()) continue;
            if (kind == LaunchState::Kind::Clip) {
                action.player = playerOf(node, e.clip);
                if (action.player < 0) continue;
            }
            const SwitchFrames frames = switchFrames(node, kind, action.player, at);
            for (const auto [frame, what] : {std::pair{frames.chain, Switch::What::Input},
                                             std::pair{frames.warm, Switch::What::Warm},
                                             std::pair{frames.at, Switch::What::Launch}})
                if (frame != SwitchFrames::kNone)
                    out.push_back({.at = frame,
                                   .node = k,
                                   .action = action,
                                   .what = what,
                                   .carried = what == Switch::What::Launch && carried,
                                   .switchStream = e.runningFrame});
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Switch& a, const Switch& b) { return a.at < b.at; });
    return out;
}

void OfflineRender::apply(const Switch& s) {
    Node& node = plan_.nodes[s.node];
    const bool beforeAnchor = s.carried && s.action.anchorSample >= 0;
    if (s.feed >= 0) {
        auto& feed = node.rack->notes[static_cast<std::size_t>(s.feed)];
        detail::applyFeedLaunch(feed, s.action.kind, s.clip, s.action.anchorSample,
                                s.action.anchorBeat);
        if (!beforeAnchor) return;
        feed.launch.unanchored = true;
        feed.launchFresh = false;
        return;
    }
    switch (s.what) {
        case Switch::What::Input:
            return detail::prelaunch(node, s.action);
        case Switch::What::Warm:
            return detail::prewarm(node, s.action, s.switchStream);
        case Switch::What::Launch:
            break;
    }
    detail::applyLaunch(node, s.action);
    if (!s.carried) return;
    if (beforeAnchor) node.launch.now.unanchored = true;
    node.launch.now.fade = LaunchState::Fade::None;
    node.launch.now.comesIn = false;
    node.launch.fresh = false;
}

void OfflineRender::capture(std::uint32_t n) {
    const Stereo& tap = opt_.tap == model::Tap::PreFx      ? output_->preFx
                        : opt_.tap == model::Tap::PreFader ? output_->preFader
                                                           : output_->post;
    float* const l = block_->channel(0);
    float* const r = block_->channel(1);
    if (stemDecoder_) {
        dsp::DenormalGuard denormals;  // as the graph's own decode (ADR-0012)
        for (std::uint32_t i = 0; i < n; ++i) stemDecoder_->sample(tap.l[i], tap.r[i], l[i], r[i]);
    } else {
        std::copy_n(tap.l.begin(), n, l);
        std::copy_n(tap.r.begin(), n, r);
    }
    const std::size_t behind = block_->channels() - beforeFx_.size();
    for (std::size_t c = 2; c < behind; ++c)  // a freeze's auxiliaries
        std::copy_n(output_->aux[c - 2].begin(), n, block_->channel(c));
    for (std::size_t c = 0; c < beforeFx_.size(); ++c) {
        std::copy_n(output_->beforeFx(c), n, block_->channel(behind + c));
        beforeFx_[c].process(block_->channel(behind + c), n);
    }
}

bool OfflineRender::tailGoesOn(std::int64_t pos, std::uint32_t n) {
    const auto tail = reportedTail();
    const bool known = tail >= 0;
    if (known) minimumTail_ = std::max(minimumTail_, tail);
    const std::int64_t end = contentFrames_ + outputLatency_;
    const std::int64_t second = time::samplesAt(1., plan_.rate);
    const std::int64_t wait = known ? second : time::samplesAt(kUnsureSeconds, plan_.rate);
    for (std::int64_t at = std::max(pos, end); at < pos + n; ++at) {
        bool quiet = true;
        for (std::size_t c = 0; quiet && c < block_->channels(); ++c) {
            const float sample = block_->channel(c)[at - pos];
            quiet = std::isfinite(sample) && std::abs(sample) < 1.e-6f;
        }
        quietFrames_ = quiet ? quietFrames_ + 1 : 0;
        if (!quiet) printEnd_ = at + 1 + second;
        listened_ = at + 1 - end;
        if (quietFrames_ >= wait && (!known || listened_ >= minimumTail_)) {
            settled_ = true;
            renderedFrames_ = std::max(printEnd_, delivered_);
            return false;
        }
    }
    endless_ = !known && listened_ >= time::samplesAt(kEndlessSeconds, plan_.rate) &&
               quietFrames_ < second;
    return !endless_;
}

Status OfflineRender::deliver(std::int64_t pos, std::uint32_t n) {
    const std::int64_t from = std::max(pos, outputLatency_);
    const std::int64_t to = std::min(pos + n, renderedFrames_);
    if (from >= to) return okStatus();
    const std::int64_t now = std::clamp(printEnd_, from, to);
    if (now > from) {
        SUPPLE_TRY(release());
        std::array<const float*, 2 * model::kMaxTrackChannels> channels{};
        for (std::size_t c = 0; c < block_->channels(); ++c)
            channels[c] = block_->channel(c) + (from - pos);
        SUPPLE_TRY(sink_->write(channels.data(), static_cast<std::size_t>(now - from)));
        delivered_ = now;
    }
    for (std::size_t c = 0; c < heldBack_.size(); ++c)
        heldBack_[c].insert(heldBack_[c].end(), block_->channel(c) + (now - pos),
                            block_->channel(c) + (to - pos));
    // More than fits is in the print, sound or silence.
    return heldBack_.front().size() * heldBack_.size() > kMostHeldBack ? release() : okStatus();
}

Status OfflineRender::release() {
    if (heldBack_.front().empty()) return okStatus();
    std::array<const float*, 2 * model::kMaxTrackChannels> channels{};
    for (std::size_t c = 0; c < heldBack_.size(); ++c) channels[c] = heldBack_[c].data();
    SUPPLE_TRY(sink_->write(channels.data(), heldBack_.front().size()));
    delivered_ += static_cast<std::int64_t>(heldBack_.front().size());
    for (auto& channel : heldBack_) channel.clear();
    return okStatus();
}

void OfflineRender::reportProgress(std::int64_t done) {
    const double fraction =
        opt_.progressBase +
        opt_.progressScale *
            std::min(1.0, static_cast<double>(done) / static_cast<double>(expectedFrames_));
    static_assert(std::atomic<double>::is_always_lock_free);
    if (opt_.progressFlag) opt_.progressFlag->store(fraction, std::memory_order_relaxed);
    if (!opt_.progress) return;
    const auto now = std::chrono::steady_clock::now();
    if (done != total_ && now < progressAt_) return;
    opt_.progress(fraction);
    progressAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
}

void OfflineRender::render(detail::Workers& workers) {
    if (const auto primed = detail::prepareRateSources(plan_, 0, 0); !primed) {
        preparationError_ = primed.error();
        return;
    }
    // Every instance the plan processes (track and take chains), once each.
    for (host::Instance* in : plan_.instances) {
        in->reset();
        in->flushParams();
        if (!in->startProcessing()) startFailed_ = true;
    }
    const std::vector<Switch> switches = this->switches();
    auto next = switches.begin();
    const LoopRange* looped = loop_.active() ? &loop_ : nullptr;
    std::int64_t song = 0;  // the plan sample `pos` (the running frame) plays
    for (std::int64_t pos = 0; !startFailed_ && pos < total_;) {
        cancelled_ = RenderWatch::requested(opt_);
        if (cancelled_) break;
        for (; next != switches.end() && next->at <= pos; ++next) apply(*next);
        // No block crosses a step of the rate clock's grid, a loop wrap or a
        // switch.
        auto n = static_cast<std::uint32_t>(std::min<std::int64_t>(plan_.block, total_ - pos));
        if (plan_.rateEnabled)  // (never with a loop)
            n = std::min(n, static_cast<std::uint32_t>(64 - (pos & 63)));
        else
            n = detail::untilPasses(plan_, loop_, song, n, NodeClass::All);
        if (next != switches.end())
            n = static_cast<std::uint32_t>(std::min<std::int64_t>(n, next->at - pos));
        // Asked for now, it is there when it is played; what is not, is waited for.
        (void)detail::streamsReady(plan_, song, n, NodeClass::All, looped);
        failed_ = !(workers.helpers() ? processBlockOn(workers, plan_, song, n, looped)
                                      : processBlock(plan_, song, n, true, looped));
        // A failed plug-in's output went silent (ADR-0013).
        if (failed_ || std::any_of(watched_.begin(), watched_.end(),
                                   [](const Watched& w) { return w.lost(); }))
            break;
        if (const DiskStream* unread = failedStream(plan_)) {
            sourceError_ = unread->failure();
            break;
        }
        if (opt_.songClock)
            appendSongClock(*opt_.songClock, plan_, pos, song, opt_.blockClockOnly ? 1 : n);
        capture(n);
        const bool goesOn = !opt_.freezeTail || tailGoesOn(pos, n);
        if (endless_) break;
        if (auto delivered = deliver(pos, n); !delivered) {
            sinkError_ = delivered.error();
            break;
        }
        pos += n;
        reportProgress(pos);
        if (!goesOn) break;
        song = detail::passOn(plan_, loop_, song, n, NodeClass::All);
    }
    for (host::Instance* in : plan_.instances) in->stopProcessing();
}

Status OfflineRender::outcome(const std::vector<std::string>& log) {
    if (preparationError_) return *preparationError_;
    std::vector<const Watched*> lost;
    for (const Watched& w : watched_)
        if (w.lost() && std::none_of(lost.begin(), lost.end(), [&](const Watched* seen) {
                return seen->instance == w.instance;
            }))
            lost.push_back(&w);
    // A call the watch's kill ended can return before the watch has said it
    // killed: a failed render waits for the watch to end first (the join
    // orders its kills before abandoned()), and a stop or cancel asked for
    // by then is the outcome too.
    if (startFailed_ || failed_ || !lost.empty()) watch_->finish();
    // Cancelled between blocks, or stopped while a bridged call waited: the
    // job's outcome, whatever the abandoned bridges' instances say.
    if (cancelled_ || watch_->abandoned() || RenderWatch::requested(opt_)) return renderCancelled();
    if (sourceError_) return *sourceError_;
    if (sinkError_) return *sinkError_;
    // Failed starting, processing or stopping: the render's audio is not
    // what the session plays.
    if (!lost.empty()) {
        const Watched& first = *lost.front();
        std::string message = first.instance->info().name + " (" + first.fx.str() +
                              ") failed during the render: " + first.instance->failure();
        for (std::size_t i = 1; i < lost.size(); ++i)
            message += (i == 1 ? "; so did " : ", ") + lost[i]->instance->info().name + " (" +
                       lost[i]->fx.str() + ")";
        return host::withPluginLog(
            Error("engine.fx_failed", message, "/fx/" + first.fx.str(),
                  "render again: an offline render starts its own plug-in instances; if the "
                  "FX fails again, bypass or replace it"),
            log);
    }
    if (startFailed_)
        return host::withPluginLog(
            Error("engine.start_failed", "a plugin refused to start processing", {},
                  "restart or replace the FX that refused processing with a plugin supporting "
                  "the render sample rate and block size"),
            log);
    if (failed_)
        return host::withPluginLog(
            Error("engine.process_error", "a plugin reported a processing error", {},
                  "bypass or replace the failing FX and render the range again"),
            log);
    return okStatus();
}

Status OfflineRender::tailOutcome() const {
    if (!opt_.freezeTail) return okStatus();
    if (endless_)
        return Error("freeze.tail_limit",
                     "the track still sounds two minutes after its last item, and no plug-in says "
                     "when it ends",
                     "/track", "disable continuous sound or infinite feedback before freezing");
    if (!settled_)
        return Error("freeze.tail_limit", "the tail did not settle within ten minutes", "/track",
                     "reduce feedback or disable continuous sound before freezing");
    if (reportedTail() > listened_)
        return Error("freeze.tail_changed", "a bridge reported a longer tail after rendering",
                     "/track", "use in-process isolation to capture a dynamically changing tail");
    return okStatus();
}

std::vector<std::string> OfflineRender::takeWarnings() {
    std::vector<std::string> out = std::move(plan_.warnings);
    for (const auto& node : plan_.nodes) {
        if (node.midiDropped)
            out.push_back(node.id.str() +
                          ": MIDI send capacity exceeded: " + std::to_string(node.midiDropped));
        forEachStage(node, [&](const Stage& st) {
            if (st.turns.dropped)
                out.push_back(st.fx.str() + ": dropped " + std::to_string(st.turns.dropped) +
                              " strikes with note turns to fit 2048 events per block");
            if (st.voiceDropped > st.turns.dropped)
                out.push_back(st.fx.str() + ": voice tracking capacity exceeded: " +
                              std::to_string(st.voiceDropped - st.turns.dropped));
            if (st.modDeferred)
                out.push_back(st.fx.str() + ": " + std::to_string(st.modDeferred) +
                              " modulation events waited past their grid point for room "
                              "in a block (modulation.events)");
        });
    }
    return out;
}

OfflineResult OfflineRender::result() {
    OfflineResult r;
    r.cueFrame = cueFrame_;
    r.freezeLatency = output_->latChain;
    r.freezeShift = output_->timelineShift;
    r.outputLatency = static_cast<std::uint32_t>(outputLatency_);
    r.warnings = takeWarnings();
    if (opt_.freezeProbe) return r;
    r.frames = renderedFrames_ - outputLatency_;
    r.freezeTailFrames = renderedFrames_ - outputLatency_ - contentFrames_;
    r.audio = std::move(held_);
    return r;
}

Result<OfflineResult> OfflineRender::run() {
    SUPPLE_TRY(checkRange());
    auto view = this->view();
    if (!view) return std::move(view).error();
    SUPPLE_TRY(prepare(*view));
    SUPPLE_TRY(selectOutput());
    SUPPLE_TRY(placeInTime());
    if (opt_.freezeProbe) return result();
    SUPPLE_TRY(openOutput());
    detail::Workers workers(opt_.threads == 0 ? detail::Workers::defaultHelpers()
                                              : std::min(opt_.threads, 64u) - 1);
    std::thread audio([&] {
        nameThread("audio-offline");
        (void)diagctx::registerThread(diagctx::ThreadRole::AudioOffline);
        render(workers);
    });
    audio.join();
    for (const auto& fx : session_.fx) pool_.service(fx.id);
    std::vector<std::string> log;
    for (host::Instance* in : plan_.instances)
        for (auto& line : in->takeLog()) log.push_back(in->info().name + ": " + line);
    SUPPLE_TRY(outcome(log));
    // Read once the render is known good: a readout is a bridged request too,
    // and a failed instance has none.
    std::map<std::string, json::Value> meters;
    for (const auto& fx : session_.fx)
        if (host::Instance* in = pool_.find(fx.id); in && !in->failed())
            if (auto readouts = instanceReadouts(*in); readouts && readouts->size() > 0)
                meters[fx.id.str()] = std::move(*readouts);
    // The watch covered the requests above too; a stop during them still
    // cancels the render.
    watch_->finish();
    if (watch_->abandoned()) return renderCancelled();
    SUPPLE_TRY(tailOutcome());
    OfflineResult r = result();
    r.log = std::move(log);
    r.meters = std::move(meters);
    return r;
}

}  // namespace

Result<OfflineResult> renderOffline(const Session& session, InstancePool& pool,
                                    const OfflineSettings& settings) {
    return OfflineRender(session, pool, settings).run();
}

Result<json::Value> instanceReadouts(host::Instance& in) {
    json::Value out = json::Value::object();
    if (in.info().semantic && !in.paramsNormalized()) {
        auto schema = in.semanticSchema();
        if (!schema) return std::move(schema).error();
        const auto* entries = schema->find("params");
        if (!entries || !entries->isObject()) return out;
        for (const auto& m : entries->asObject()) {
            auto described = params::fromDescription(m.key, m.value);
            if (!described || !((*described)->spec.flags & params::kReadonly)) continue;
            auto value = in.paramValue((*described)->spec.id);
            if (!value) return std::move(value).error();
            const auto& spec = (*described)->spec;
            const double physical = params::fromClap(spec, *value);
            out[m.key] = spec.type == params::Type::Float
                             ? json::Value(std::round(physical * 1e4) / 1e4)
                             : params::toJson(spec, physical);
        }
        return out;
    }
    for (const host::ParamInfo& p : in.params()) {
        if (!(p.flags & CLAP_PARAM_IS_READONLY) || (p.flags & CLAP_PARAM_IS_HIDDEN)) continue;
        auto value = in.paramValue(p.id);
        if (!value) return std::move(value).error();
        out[p.name] = *value;
    }
    return out;
}

}  // namespace supple::engine
