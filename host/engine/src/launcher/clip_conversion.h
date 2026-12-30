// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The conversion rule between an item and a clip (ADR-0097).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/automation_move.h"
#include "supple/model/clip_window.h"
#include "supple/model/session.h"
#include "supple/model/take_copy.h"
#include "supple/schema/schema.h"

namespace supple::engine {

// One bar in beats at the first meter.
double firstBarBeats(const model::Session& s);

// An envelope on a take's FX moving between an item, where it is in timeline
// position, and a clip, where it is in clip time from the clip's start:
// rewrites its points and timebase. Points before 0 go, with the curve's
// value at 0 kept as a point there.
// `target`: what the envelope was of before it was copied. `scaleOf` tells
// where each parameter moves evenly, so that a segment that is cut keeps its
// course.
using FxEnvelopeMap = model::EnvelopeConversion;
// Into a clip of `kind` from an item starting at `startBeat` (`startSec`):
// beats from its start on a MIDI clip, seconds on an audio clip.
FxEnvelopeMap fxEnvelopesToClip(const model::Session& s, const model::ScaleOf& scaleOf,
                                model::ClipKind kind, double startBeat, double startSec);
// Out of a clip of `kind` onto an item at `pos` (beats), the clip's content
// `phase` in (beats on a MIDI clip, seconds on an audio clip) at its start.
// With a `period` (the clip's, in its unit), the curve repeats each period
// over the item's `length` (in the clip's unit), as the clip plays it: each
// pass's points up to the period, its value there held to the boundary, and
// the next pass from its first value at the boundary; a span ending on a
// boundary takes the next pass's start, which its FX hears within its latency.
FxEnvelopeMap fxEnvelopesFromClip(const model::Session& s, const model::ScaleOf& scaleOf,
                                  model::ClipKind kind, double pos, double phase = 0,
                                  double period = 0, double length = 0);
// A clip take's own envelopes (volume, pan, mute) onto a looped item at `pos`
// that spans more than one of the clip's periods: repeated pass after pass, as
// fxEnvelopesFromClip repeats its FX's, in item-relative beats (a take
// envelope's unit on an item), its timebase kept. On an item the take's
// envelopes run once from its start, where the clip ran them from the start of
// each pass.
FxEnvelopeMap takeEnvelopesFromClip(const model::Session& s, model::ClipKind kind, double pos,
                                    double phase, double period, double length);
// Applies `map` to the envelopes on `take`'s FX.
void convertTakeFxEnvelopes(model::EditTxn& t, const model::Session& s, model::Id take,
                            const FxEnvelopeMap& map);

// Copies `takes` into new takes for another owner: FX,
// envelopes and their automation items come along; a MIDI source is copied
// unless it is pooled, or shared and made pooled when `pooled`.
// `envelopePos` maps each take envelope point's position from the old
// owner's unit to the new one's (null: unchanged); a take envelope with
// automation items cannot be mapped (clip.unsupported). `fxEnvelope` maps
// the envelopes on its FX the same way (null: unchanged), which cannot carry
// automation items either. `takeEnvelope`, when given, maps each take
// envelope whole instead of `envelopePos` point by point
// (takeEnvelopesFromClip). `path` is where errors point.
Result<std::vector<model::Id>> copyTakesFor(model::EditTxn& t, const model::Session& s,
                                            const std::vector<model::Id>& takes, bool pooled,
                                            const std::function<double(double)>& envelopePos,
                                            const std::string& path,
                                            const FxEnvelopeMap& fxEnvelope = {},
                                            const FxEnvelopeMap& takeEnvelope = {});

// The item a clip's `take` makes at `pos` on `track`: its length, loop,
// gain, mute and colour, with no takes yet. `envelopePos` is set to the
// take envelope conversion (null for a MIDI clip, whose beats stay). Of a
// clip that repeats a part of its content it is one of clipPasses.
struct ClipItem {
    model::Item item;
    std::function<double(double)> envelopePos;
    FxEnvelopeMap fxEnvelope;  // its take FX's envelopes onto the timeline
};
Result<ClipItem> itemFromClip(const model::Session& s, const model::Clip& clip,
                              const model::Take& take, model::Id track, double pos,
                              const std::string& path, const model::ScaleOf& scaleOf);
// What a clip plays in one of its periods, from `at` on, is its content from `from` on, counted
// from where its take begins; all in the clip's unit. It is one pass, unless the clip repeats a
// part of its content: as an item repeats only all of it, each pass is an item then.
struct ClipPass {
    double at = 0, length = 0, from = 0;
};
std::vector<ClipPass> clipPasses(const model::ClipWindow& window);
// `take` begins `from` later in its content, in the unit of a clip or an item.
void playFrom(model::Take& take, double from);
// So many items one clip may become at once.
inline constexpr int kMaxLaidPasses = 16384;
Error tooManyPasses(const std::string& name, const std::string& path);
// Rewrites the points of the envelopes on `take` itself through `pos`.
void convertTakeEnvelopes(model::EditTxn& t, const model::Session& s, model::Id take,
                          const std::function<double(double)>& pos);

// An item that a clip became, and where in the clip's period it begins.
struct ItemOfClip {
    model::Id item;
    double phase = 0;
};
// The `items` of an answer that names the first one by itself: all of them, if there are more.
std::optional<std::vector<std::string>> furtherItems(const std::vector<ItemOfClip>& laid);
schema::Schema<std::vector<std::string>> furtherItemsSchema();

// Whether launch.commit lays a stretch of `clip` (its active take `take`) as
// one looped item: its period is its content's pass, from the start and to the frame at `rate`,
// with no loop window inside it, no fade and no note that lasts past its end, which the
// clip cuts and the item plays on. Otherwise it lays one item per period, and the
// launched player on a playrate plan reads each period as that item does.
bool clipLaysAsOneItem(const model::Session& s, const model::Clip& clip, const model::Take& take,
                       double rate);
// Of an audio clip: a switch less than this many frames of the song before the end of a period lets
// it play to that end first, at full weight. So it does what plays once and would end inside the
// crossfade, and what hears the next period there: resampled audio, and all under a playrate. It
// goes out in that period then, and a commit lays both. 0: it goes out at any switch.
std::int64_t playsOutBefore(const model::Session& s, const model::Clip& clip,
                            const model::Take& take, double rate);

// The clip an item makes (clip.add {item}, scene.capture): its kind, length,
// loop, takes (copied; a MIDI source with them unless `pooled`), gain, mute,
// colour and name (an item's name is its active take's). The track, scene and
// mode are the caller's, and so is the name when one is given. Takes of both
// kinds are clip.mixed; errors point at `path`.
//
// `truncated`, when given, is set if the active take's context was longer than a clip holds
// (more points than the limit, or too many repeats to walk): the clip's context is then a
// shortened one, and the caller says so (`clip.context_dropped`).
Result<model::Clip> clipFromItem(model::EditTxn& t, const model::Session& s, model::Id item,
                                 bool pooled, const std::string& path,
                                 const model::ScaleOf& scaleOf, bool* truncated = nullptr);

// An item made from `clip` (its takes already copied and set on `item`) is
// named as the clip is: an item's name is its active take's, so the clip's
// name, when it has one, becomes that take's. A clip without a name leaves the
// copied take's own.
void nameItemFromClip(model::EditTxn& t, const model::Clip& clip, const model::Item& item);

// A clip laid on `track` over [startBeat, endBeat) of the timeline (scene.insert): a `once` clip
// lasts its length or the span if shorter; a `loop` clip fills the span, as one looping item when
// that plays the same (its period is its content, or whole repeats of a loop over it, and it has
// no fade), else as one item per pass (clipPasses), the last cut at the span's end. Takes are
// copied as for item.add {clip}. The items laid, in order.
Result<std::vector<ItemOfClip>> layClipOnTimeline(model::EditTxn& t, const model::Session& s,
                                                  model::Id clip, model::Id track, double startBeat,
                                                  double endBeat, bool pooled,
                                                  const std::string& path,
                                                  const model::ScaleOf& scaleOf);
// One period of the clip on `track` from `startBeat`, with only its `take` (take.extract): that
// itself goes into the first item, or the only one, and copies of it into those behind.
Result<std::vector<ItemOfClip>> moveTakeToTimeline(model::EditTxn& t, const model::Session& s,
                                                   model::Id clip, model::Id take, model::Id track,
                                                   double startBeat, const std::string& path,
                                                   const model::ScaleOf& scaleOf);

}  // namespace supple::engine
