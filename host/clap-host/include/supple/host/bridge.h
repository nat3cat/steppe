// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The processes isolated plug-ins run in (ADR-0013): where their executable is, how their
// audio threads are scheduled, and when one that does not answer has failed.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

#include "supple/base/result.h"
#include "supple/base/rt.h"
#include "supple/base/thread.h"

namespace supple::host {

class BridgeProcess;  // owns a bridge process and its control socket

// The bridge executable for isolated instances (process-wide, set at startup).
void setBridgeExecutable(std::filesystem::path path);
// The one set (empty when none is).
std::filesystem::path bridgeExecutable();
// Finds the bridge named `name` (<slug>-bridge) next to the running
// executable (installed) or in the build tree's host/clap-host directory, and
// sets it. False when there is none.
bool locateBridgeExecutable(std::string_view name);
Result<std::shared_ptr<BridgeProcess>> createBridgeProcess();
// The scheduling a bridged instance's audio thread takes when its processing
// starts (process-wide; Normal by default). The engine sets its background
// policy here while it runs, so a renderer that waits for a bridged plug-in
// does not wait behind a lower-priority thread (ADR-0026).
void setBridgeAudioPolicy(ThreadPolicy policy);
ThreadPolicy bridgeAudioPolicy() SUPPLE_RT;
// The failure deadline of a bridged call made off the device callback
// (ADR-0013): `process` waits this long, lifecycle commands 5/2 of it plus
// 2 s; a bridge that has not answered by then is killed and its instances
// fail (silent). Process-wide, for instances without their own
// (Instance::setCallDeadlineMs); 2000 ms by default, at least 1. A test that
// compares bridged renders bit for bit raises it, so a stalled machine
// fails no healthy plug-in (see bridge_patience.cpp in the engine tests).
void setBridgeDeadlineMs(int ms);
int bridgeDeadlineMs() SUPPLE_RT;
// The class a bridged instance's audio thread takes while it runs under a
// live deadline (ADR-0081): the device callback's (process-wide; Normal by
// default). On Linux this policy and priority; macOS and Windows apply their
// own audio class in the bridge (time-constraint, MMCSS Pro Audio) whatever
// it says. The engine sets it while it runs, with the device period (frames
// at the device's rate), which sizes the macOS time constraint (0: the
// command's block). Commands carry it as a duration, so an oversampled
// plug-in, running at another rate, asks for the device's period.
void setLiveBridgeAudioPolicy(ThreadPolicy policy, std::uint32_t periodFrames = 0,
                              double sampleRate = 0);
ThreadPolicy liveBridgeAudioPolicy() SUPPLE_RT;
std::uint32_t liveBridgePeriodNs() SUPPLE_RT;  // 0: none
bool bridgeProcessFailed(const std::shared_ptr<BridgeProcess>& process);

}  // namespace supple::host
