// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where bars and markers fall in a rendered file, and what its header carries.
#pragma once

#include "render_plan.h"

namespace supple::engine {

double round4(double value);

// The tags, cover, cues and broadcast header one output carries (session-model
// §1.10 metadata). `startSeconds` is the file's first sample on the timeline.
Result<audio::FileMetadata> renderFileMetadata(const RenderPlan& plan, const RenderTask& task,
                                               const RenderEncoding& encoding,
                                               const audio::AudioData& data, double startSeconds);

// `bars: [{bar, time_s, meter?}]` (meter on the first and wherever it changes)
// and `markers: [{id, name, bar, beat, time_s}]`, in seconds from the file's
// first sample plus `offset` (a segment of a stitched file). `startSeconds` is
// that sample on the timeline; the file plays the timeline at the master
// playrate, unless not `rated`. A playrate envelope bends that line: the times
// then assume its scalar rate and `bars_approximate` says so.
void addTimeMap(json::Value& entry, const model::Session& s, double startSeconds,
                double fileSeconds, double offset = 0, bool rated = true);

}  // namespace supple::engine
