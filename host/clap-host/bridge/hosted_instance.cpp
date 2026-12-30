// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "hosted_instance.h"

#include <utility>

#include "../src/bridge_notifications.h"

namespace supple::host::bridge {

HostedInstance::HostedInstance(std::unique_ptr<Instance> instance, MainThreadWake& wake,
                               std::function<void()> news)
    : instance_(std::move(instance)), wake_(wake), onNews_(std::move(news)) {
    instance_->setMainThreadWake(wake);
}

HostedInstance::~HostedInstance() {
    editor_.close();
    deactivate();
}

PluginPorts HostedInstance::ports() const {
    PluginPorts ports = instance_->ports();
    if (ports.aux.size() > kMaxAuxPorts) ports.aux.resize(kMaxAuxPorts);
    return ports;
}

msg::Delays HostedInstance::delays() const {
    return {instance_->latency(), instance_->tail(), instance_->reportsTail(),
            instance_->activations(), instance_->activeLatency()};
}

Result<PluginPorts> HostedInstance::activate(const msg::Activate& how, Resource memory) {
    deactivate();
    auto audio = AudioThread::open(how, memory);
    if (!audio) return std::move(audio).error();
    (void)instance_->setSidechainActive((*audio)->keyActive());
    SUPPLE_TRY(instance_->setRenderMode(how.mode));
    SUPPLE_TRY(instance_->activate(how.sampleRate, how.minFrames, how.maxFrames));
    news_.delays = delays();  // no news: the host asks for them next
    audio_ = std::move(*audio);
    audio_->start(*instance_, lifecycle_, wake_);
    return ports();
}

void HostedInstance::deactivate() {
    if (audio_) audio_->stop();
    // A start answered after the host's live deadline may have left it processing (ADR-0081).
    // This thread is its audio thread now that that one has ended.
    if (instance_->processing()) instance_->stopProcessing();
    instance_->deactivate();
    audio_.reset();
}

void HostedInstance::service() {
    const std::lock_guard lock(lifecycle_);
    news_.did = instance_->serviceMainThread();
    collect();
}

void HostedInstance::onFd(int fd, std::uint32_t flags) {
    const std::lock_guard lock(lifecycle_);
    instance_->onFd(fd, flags);
}

void HostedInstance::collect() {
    auto notes = instance_->takeNotifications();
    auto idle = instance_->takeIdleOutputs();
    auto editor = editor_.takeRequests();
    auto lines = instance_->takeLog();
    const msg::Delays now = delays();
    const bool process = instance_->takeProcessRequest();
    const bool restart = instance_->restartPending(), flush = instance_->needsAudioFlush();
    const bool any = hasNotifications(notes) || !idle.events.empty() || idle.dropped ||
                     hasEditorRequests(editor) || !lines.empty() || process ||
                     now != news_.delays || restart != news_.restartPending ||
                     flush != news_.needsAudioFlush;
    if (!mergeNotifications(news_.notes, notes)) clearsLost_ = true;
    mergeIdleOutputs(idle_, idle);
    mergeEditorRequests(editorRequests_, editor);
    for (auto& line : lines) log_.add(std::move(line));
    news_.processRequested |= process;
    news_.delays = now;
    news_.restartPending = restart;
    news_.needsAudioFlush = flush;
    if (any) onNews_();
}

Result<msg::Serviced> HostedInstance::takeNews() {
    service();
    auto news = news_;
    news.log = log_.take();
    news_.processRequested = false;
    news_.notes = {};
    if (std::exchange(clearsLost_, false))
        return Error("bridge.notifications_limit", "too many parameter clears", "/paramsClear",
                     "drain Service snapshots before accumulating further clears");
    return news;
}

Instance::IdleOutputs HostedInstance::takeIdleOutputs() {
    const std::lock_guard lock(lifecycle_);
    collect();
    return std::exchange(idle_, {});
}

Instance::EditorRequests HostedInstance::takeEditorRequests() {
    const std::lock_guard lock(lifecycle_);
    collect();
    return std::exchange(editorRequests_, {});
}

Result<Instance::EditorSize> HostedInstance::openEditor(const msg::EditorOpen& how) {
    auto size = editor_.open(how);
    if (size) editorRequests_ = {};  // what was asked of the editor before it is void
    return size;
}

}  // namespace supple::host::bridge
