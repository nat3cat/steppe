// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "backend.h"
#include "supple/host/scan.h"

namespace supple::host {

// A VST3 plug-in in this process. No SDK types cross this header.
class Vst3Backend final : public Backend {
  public:
    static Result<std::unique_ptr<Vst3Backend>> create(const PluginInfo& info,
                                                       const HostIdentity& host, Signals& signals,
                                                       PluginLog& log);
    ~Vst3Backend() override;

    Status activate(const Activation& how) override;
    void deactivate() override;
    std::uint32_t latency() const override;
    std::uint32_t tail() const override;
    bool reportsTail() const override { return true; }

    std::vector<ParamInfo> params() override;
    Result<double> paramValue(std::uint32_t id) override;
    Result<std::string> paramText(std::uint32_t id, double plain) override;
    Result<double> paramFromText(std::uint32_t id, std::string_view text) override;
    Status setParam(std::uint32_t id, double plain) override;
    Result<double> normalizedParam(std::uint32_t id, double plain) override;
    Result<double> plainParam(std::uint32_t id, double normalized) override;

    Result<std::vector<std::uint8_t>> saveState() override;
    Status loadState(std::span<const std::uint8_t> bytes) override;
    Result<std::vector<NativePreset>> programs() override;
    Status loadPreset(const NativePreset& preset) override;

    bool startProcessing() SUPPLE_RT override;
    void stopProcessing() SUPPLE_RT override;
    Instance::ProcessResult process(const ProcessBlock& block,
                                    OutputEvents* out) SUPPLE_RT override;
    void flushParams() SUPPLE_RT override {}  // the next block carries them
    void reset() SUPPLE_RT override;
    // An edit in the plug-in's own editor asked to process: a bypassed stage runs to report it.
    bool processRequested() const SUPPLE_RT override;
    bool takeProcessRequest() SUPPLE_RT override;

    bool service() override;
    Instance::Notifications takeNotifications() override;

    bool hasEditor() override;
    Result<Instance::EditorSize> openEditor(NativeWindow parent, double scale,
                                            std::optional<EditorFrame> frame) override;
    Result<Instance::EditorSize> resizeEditor(std::uint32_t width, std::uint32_t height) override;
    Result<Instance::EditorSize> setEditorScale(double scale, double from) override;
    std::optional<EditorFrame> closeEditor() override;
    Instance::EditorRequests takeEditorRequests() override;
    std::vector<std::pair<int, std::uint32_t>> watchedFds() const override;
    void onFd(int fd, std::uint32_t flags) override;
    int nextTimerMs() const override;

  private:
    Vst3Backend(Signals& signals, PluginLog& log);
    void offerLayout();
    Status readPorts();  // the bus widths as they stand
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace supple::host
