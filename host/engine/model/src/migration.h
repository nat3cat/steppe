// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Older supple.project/2 files. A minor version is migrated where its text means something else
// now; what a version only added is optional, and an older file without it reads as it always did.
//
//   2.1  master playrate                    2.16 modulation routes
//   2.2  track groups                  *    2.17 context points
//   2.3  render settings' present shape     2.18 scenes and clips
//   2.4  masters' hw_output            *    2.19 clip take FX envelopes in clip time   *
//   2.5  masters' lane_mute                 2.20 clip context and follow
//   2.7  racks                              2.21 take context and follow
//   2.9  a rack's Out keeps its input,      2.22 clip fades
//        pan laws and modes            *
//   2.10 MIDI along the chain and into      2.23 modulation of take FX
//        Notes                         *    2.24 console_encode, console_decode (schemas.cpp)
//   2.12 one record input a track      *    2.25 music recipes on takes and automation items
//   2.14 branches                           2.26 knob turns on notes
//   2.15 autosaved_through                  2.27 the origin of a recorded input
//                                           2.28 a music recipe's profile, no longer read
//                                           2.29 a take's rack capture link
//                                           2.30 a rack's align; media longer than 2^31 frames
//                                           2.31 a render's plugin_quality
//                                           2.32 stretch markers count in a loop,    *
//                                                which files were recorded together,
//                                                a warped take that was cut is one     *
//                                           2.33 a gain on MIDI is heard,       *
//                                                which parameters a plug-in's     *
//                                                state has elsewhere,
//                                                a send before the effects carries     *
//                                                the items, and takes every channel
//                                                there, a take's curve begins
//                                                before its item
//                                           2.34 a rack has no align            *
//                                           2.35 what a file is a print of
//
// * migrated here.
#pragma once
#include <vector>

#include "supple/model/session.h"
#include "supple/model/versions.h"
#include "supple/schema/schema.h"

namespace supple::model {
inline constexpr int kProjectMajor = 2, kProjectMinor = 35;  // kProjectSchema's

// Before the sections are read. Malformed members are left for the reader to refuse.
Status migrateDocument(json::Value& doc, int minor, std::vector<schema::Warning>* warnings);
// After, on objects.
Result<Session> migrateSession(Session s, int minor, std::vector<schema::Warning>* warnings);
// A step of a branch that an older build recorded, as the commands take it now.
void migrateStep(Invocation& step);
}  // namespace supple::model
