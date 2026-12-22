// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One plug-in in the bridge, and what it has to tell the host.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

#include "../src/bridge_messages.h"
#include "../src/plugin_log.h"
#include "audio_thread.h"
#include "hosted_editor.h"
#include "supple/base/main_thread_wake.h"
#include "supple/host/instance.h"

namespace supple::host::bridge {

class HostedInstance {
  public:
    // `wake` outlives this and the plug-in's threads. `news` is called whenever something is
    // taken in that the host has not been told, whatever call took it in.
    HostedInstance(std::unique_ptr<Instance> instance, MainThreadWake& wake,
                   std::function<void()> news);
    ~HostedInstance();
    HostedInstance(const HostedInstance&) = delete;
    HostedInstance& operator=(const HostedInstance&) = delete;

    // For calls that neither start, stop nor service the plug-in.
    Instance& plugin() { return *instance_; }

    PluginPorts ports() const;  // at most kMaxAuxPorts of its further outputs
    msg::Delays delays() const;

    // Answers the ports the plug-in settled on: when they are not the ones the memory was laid
    // out for, the host deactivates and comes back. The caller keeps `memory`.
    Result<PluginPorts> activate(const msg::Activate& how, Resource memory);
    void deactivate();

    // Runs the plug-in's main-thread work and takes in what is new.
    void service();
    void onFd(int fd, std::uint32_t flags);
    // What is new since the last call, now included.
    Result<msg::Serviced> takeNews();
    Instance::IdleOutputs takeIdleOutputs();
    Instance::EditorRequests takeEditorRequests();

    Result<Instance::EditorSize> openEditor(const msg::EditorOpen& how);
    HostedEditor& editor() { return editor_; }

  private:
    void collect();  // under lifecycle_

    std::unique_ptr<Instance> instance_;
    MainThreadWake& wake_;
    const std::function<void()> onNews_;
    HostedEditor editor_{*instance_};
    std::mutex lifecycle_;  // see AudioThread::start()
    std::unique_ptr<AudioThread> audio_;

    msg::Serviced news_;
    PluginLog log_;  // the lines of news_, bounded
    bool clearsLost_ = false;
    Instance::IdleOutputs idle_;
    Instance::EditorRequests editorRequests_;
};

}  // namespace supple::host::bridge
