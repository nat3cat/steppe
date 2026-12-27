// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "clap_backend.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "clap_thread.h"
#include "documents.h"
#include "editor_platform.h"
#include "main_thread_wake.h"
#include "supple/json/json.h"

namespace supple::host {

namespace {

constexpr std::size_t kMaxInputEvents = 8192;
constexpr std::uint32_t kMaxPorts = 128, kMaxPortChannels = 64;

// A fixed text field, which a plug-in may have filled to its last byte.
template <std::size_t N>
std::string fieldText(const char (&field)[N]) {
    return {field, ::strnlen(field, N)};
}

// clap_ostream and clap_istream over memory.
template <class Container>
struct Sink {
    Container bytes;
    clap_ostream_t stream{this, [](const clap_ostream_t* s, const void* data, uint64_t size) {
                              auto& to = static_cast<Sink*>(s->ctx)->bytes;
                              const auto* from =
                                  static_cast<const typename Container::value_type*>(data);
                              to.insert(to.end(), from, from + size);
                              return static_cast<int64_t>(size);
                          }};
};
using StringSink = Sink<std::string>;
using ByteSink = Sink<std::vector<std::uint8_t>>;
struct ByteSource {
    std::span<const std::uint8_t> left;
    clap_istream_t stream{this, [](const clap_istream_t* s, void* to, uint64_t size) {
                              auto& from = static_cast<ByteSource*>(s->ctx)->left;
                              const auto n = std::min<std::size_t>(size, from.size());
                              if (n) std::memcpy(to, from.data(), n);
                              from = from.subspan(n);
                              return static_cast<int64_t>(n);
                          }};
};

std::uint32_t patchDetail(bool changedOnly) {
    return changedOnly ? CLAP_SUPPLE_PATCH_DETAIL_CHANGED : CLAP_SUPPLE_PATCH_DETAIL_FULL;
}

Error editorError(const char* message) {
    return Error("host.editor", message, "/editor",
                 "close and reopen the editor, or use the parameter panel");
}

}  // namespace

// --- creation -------------------------------------------------------------------------------

ClapBackend::ClapBackend(std::shared_ptr<Library> library, std::string id,
                         const HostIdentity& identity, Signals& signals, PluginLog& log)
    : Backend(signals, log),
      library_(std::move(library)),
      id_(std::move(id)),
      identity_(identity) {}

Result<std::unique_ptr<ClapBackend>> ClapBackend::create(std::shared_ptr<Library> library,
                                                         const std::string& id,
                                                         const HostIdentity& identity,
                                                         Signals& signals, PluginLog& log) {
    std::unique_ptr<ClapBackend> self(
        new ClapBackend(std::move(library), id, identity, signals, log));
    self->describeHost();
    const auto* factory = self->library_->factory();
    self->plugin_ = factory->create_plugin(factory, &self->host_, id.c_str());
    if (!self->plugin_)
        return Error("host.create", "the factory could not create \"" + id + "\"", {},
                     "check the plugin id with plugin.list");
    if (!self->plugin_->init(self->plugin_))
        return Error("host.create", "\"" + id + "\" failed to initialize");
    self->readExtensions();
    if (self->semantic_) (void)self->semanticSchema();  // one that is invalid is not offered
    self->chooseStereo();
    SUPPLE_TRY(self->readPorts());
    self->readNotePorts();
    return self;
}

ClapBackend::~ClapBackend() {
    if (plugin_) plugin_->destroy(plugin_);
}

void ClapBackend::readExtensions() {
    params_ = extension<clap_plugin_params_t>(CLAP_EXT_PARAMS);
    state_ = extension<clap_plugin_state_t>(CLAP_EXT_STATE);
    presetLoad_ = extension<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD);
    if (!presetLoad_)
        presetLoad_ = extension<clap_plugin_preset_load_t>(CLAP_EXT_PRESET_LOAD_COMPAT);
    if (presetLoad_ && !presetLoad_->from_location) presetLoad_ = nullptr;
    latency_ = extension<clap_plugin_latency_t>(CLAP_EXT_LATENCY);
    tail_ = extension<clap_plugin_tail_t>(CLAP_EXT_TAIL);
    timer_ = extension<clap_plugin_timer_support_t>(CLAP_EXT_TIMER_SUPPORT);
    gui_ = extension<clap_plugin_gui_t>(CLAP_EXT_GUI);
    fdSupport_ = extension<clap_plugin_posix_fd_support_t>(CLAP_EXT_POSIX_FD_SUPPORT);
    portsActivation_ =
        extension<clap_plugin_audio_ports_activation_t>(CLAP_EXT_AUDIO_PORTS_ACTIVATION);
    if (!portsActivation_)
        portsActivation_ =
            extension<clap_plugin_audio_ports_activation_t>(CLAP_EXT_AUDIO_PORTS_ACTIVATION_COMPAT);
    render_ = extension<clap_plugin_render_t>(CLAP_EXT_RENDER);
    if (render_ && (!render_->has_hard_realtime_requirement || !render_->set)) render_ = nullptr;
    noteName_ = extension<clap_plugin_note_name_t>(CLAP_EXT_NOTE_NAME);
    if (noteName_ && (!noteName_->count || !noteName_->get)) noteName_ = nullptr;
    // Our own extensions carry their size: a shorter one is too old to call. The semantic one
    // may stop before its last member, the factory patches.
    semantic_ = extension<clap_plugin_supple_semantic_params_t>(CLAP_EXT_SUPPLE_SEMANTIC_PARAMS);
    if (semantic_ && semantic_->struct_size <
                         offsetof(clap_plugin_supple_semantic_params_t, get_factory_patches))
        semantic_ = nullptr;
    status_ = extension<clap_plugin_supple_plugin_status_t>(CLAP_EXT_SUPPLE_PLUGIN_STATUS);
    if (status_ && (status_->struct_size < sizeof(*status_) || !status_->get_status))
        status_ = nullptr;
    picture_ = extension<clap_plugin_supple_editor_picture_t>(CLAP_EXT_SUPPLE_EDITOR_PICTURE);
    if (picture_ &&
        (picture_->struct_size < sizeof(*picture_) || !picture_->watch || !picture_->draw))
        picture_ = nullptr;
    trace_ = extension<clap_plugin_supple_trace_t>(CLAP_EXT_SUPPLE_TRACE);
    if (trace_ && (trace_->struct_size < sizeof(*trace_) || !trace_->start || !trace_->read))
        trace_ = nullptr;
}

// Of the port configurations with stereo main ports (or no main input), the one with the most
// output ports: a multi-out instrument's outputs reach the track (ADR-0020).
void ClapBackend::chooseStereo() {
    const auto* configs = extension<clap_plugin_audio_ports_config_t>(CLAP_EXT_AUDIO_PORTS_CONFIG);
    if (!configs) return;
    std::optional<clap_audio_ports_config_t> best;
    for (uint32_t i = 0; i < configs->count(plugin_); ++i) {
        clap_audio_ports_config_t c{};
        if (!configs->get(plugin_, i, &c)) continue;
        const bool stereo = c.has_main_output && c.main_output_channel_count == 2 &&
                            (!c.has_main_input || c.main_input_channel_count == 2);
        if (stereo && (!best || c.output_port_count > best->output_port_count)) best = c;
    }
    if (best) configs->select(plugin_, best->id);
}

Status ClapBackend::readPorts() {
    const auto* ports = extension<clap_plugin_audio_ports_t>(CLAP_EXT_AUDIO_PORTS);
    if (!ports) return okStatus();
    for (const bool input : {true, false}) {
        PortSide& side = input ? in_ : out_;
        const uint32_t count = ports->count(plugin_, input);
        if (count > kMaxPorts)
            return Error("host.layout", "CLAP layout exceeds 128 audio ports", {},
                         "select a layout with at most 128 ports per direction");
        std::vector<std::string> names;
        for (uint32_t i = 0; i < count; ++i) {
            clap_audio_port_info_t p{};
            if (!ports->get(plugin_, i, input, &p)) p = {};
            if (p.channel_count > kMaxPortChannels)
                return Error("host.layout", "CLAP port exceeds 64 channels", {},
                             "select a layout with at most 64 channels per port");
            side.channels.push_back(p.channel_count);
            names.push_back(fieldText(p.name));
            if (side.main < 0 && (p.flags & CLAP_AUDIO_PORT_IS_MAIN))
                side.main = static_cast<int>(i);
        }
        if (count == 0) continue;
        side.main = std::max(side.main, 0);
        const auto main = static_cast<std::size_t>(side.main);
        std::vector<AudioPortInfo> others;
        for (std::size_t i = 0; i < count; ++i) {
            if (i == main) continue;
            others.push_back({names[i], side.channels[i]});
            if (input && key_ < 0 && side.channels[i] > 0) {
                key_ = static_cast<int>(i);
                ports_.key = side.channels[i];
            }
        }
        if (input)
            ports_.in = side.channels[main];
        else
            setOutputs(side.channels[main], names[main], std::move(others));
    }
    return okStatus();
}

void ClapBackend::readNotePorts() {
    const auto* ports = extension<clap_plugin_note_ports_t>(CLAP_EXT_NOTE_PORTS);
    if (!ports) return;
    ports_.acceptsNotes = ports->count(plugin_, true) > 0;
    ports_.outputsNotes = ports->count(plugin_, false) > 0;
    clap_note_port_info_t first{};
    if (ports_.acceptsNotes && ports->get(plugin_, 0, true, &first))
        midiNotes_ = !(first.supported_dialects & CLAP_NOTE_DIALECT_CLAP) &&
                     (first.supported_dialects & CLAP_NOTE_DIALECT_MIDI);
}

// --- lifecycle ------------------------------------------------------------------------------

void ClapBackend::PortSide::prepare(std::uint32_t maxFrames) {
    std::size_t total = 0;
    first.clear();
    for (const auto count : channels) {
        first.push_back(total);
        total += count;
    }
    buffers.assign(channels.size(), clap_audio_buffer_t{});
    spare.assign(total, std::vector<float>(maxFrames, 0.0f));
    pointers.assign(total, nullptr);
}

Status ClapBackend::activate(const Activation& how) {
    events_.assign(kMaxInputEvents, Event{});
    in_.prepare(how.maxFrames);
    out_.prepare(how.maxFrames);
    keyActive_ = how.keyActive;
    // A key that nothing feeds is deactivated, so that the plug-in can tell it from a silent
    // one and key from its own input.
    if (portsActivation_ && key_ >= 0)
        (void)portsActivation_->set_active(plugin_, true, static_cast<std::uint32_t>(key_),
                                           keyActive_, 32);
    if (render_ && how.mode != mode_) {
        const bool offline = how.mode == RenderMode::Offline;
        if (!(offline && render_->has_hard_realtime_requirement(plugin_)) &&
            render_->set(plugin_, offline ? CLAP_RENDER_OFFLINE : CLAP_RENDER_REALTIME))
            mode_ = how.mode;
    }
    if (!plugin_->activate(plugin_, how.sampleRate, how.minFrames, how.maxFrames))
        return Error(
            "host.activate",
            "\"" + id_ + "\" refused to activate at " + std::to_string(how.sampleRate) + " Hz", {},
            "try another sample rate or block size");
    active_ = true;
    delay_ = latency();
    second_ = static_cast<std::uint64_t>(std::llround(how.sampleRate));
    keysDown_.reserve(kMostKeys);
    forgetPlayed();
    return okStatus();
}

void ClapBackend::deactivate() {
    plugin_->deactivate(plugin_);
    active_ = false;
}

std::uint32_t ClapBackend::latency() const { return latency_ ? latency_->get(plugin_) : 0; }
std::uint32_t ClapBackend::tail() const {
    const std::uint32_t frames = tail_ ? tail_->get(plugin_) : 0;
    return frames >= INT32_MAX ? UINT32_MAX : frames;  // CLAP's word for endless
}

// --- parameters -----------------------------------------------------------------------------

std::vector<ParamInfo> ClapBackend::params() {
    std::vector<ParamInfo> out;
    const uint32_t count = params_ ? params_->count(plugin_) : 0;
    for (uint32_t i = 0; i < count; ++i) {
        clap_param_info_t p{};
        if (!params_->get_info(plugin_, i, &p)) continue;
        out.push_back({p.id, fieldText(p.name), fieldText(p.module), p.min_value, p.max_value,
                       p.default_value, p.flags});
    }
    return out;
}

Result<double> ClapBackend::paramValue(std::uint32_t id) {
    double value = 0;
    if (!params_ || !params_->get_value(plugin_, id, &value))
        return Error("host.param", "no parameter with id " + std::to_string(id));
    return value;
}

Result<std::string> ClapBackend::paramText(std::uint32_t id, double plain) {
    char text[256] = {};
    if (!params_ || !params_->value_to_text(plugin_, id, plain, text, sizeof(text)))
        return Error("host.param", "the plugin has no text for parameter " + std::to_string(id));
    return fieldText(text);
}

Result<double> ClapBackend::paramFromText(std::uint32_t id, std::string_view text) {
    double value = 0;
    const std::string s(text);
    if (!params_ || !params_->text_to_value(plugin_, id, s.c_str(), &value))
        return Error("host.param_text",
                     "the plugin could not read \"" + s + "\" for parameter " + std::to_string(id),
                     {}, "use the plugin's own value text (param.get shows it)");
    return value;
}

Status ClapBackend::setParam(std::uint32_t id, double plain) {
    if (!params_) return Error("host.param", "the plugin has no parameters");
    if (active_) {
        if (edits_.push(id, plain)) return okStatus();
        return Error("host.param_queue", "too many queued parameter changes", {},
                     "render or flush first");
    }
    // Nothing takes from the queue while it is inactive: the plug-in gets the edit now, after
    // those queued before it was deactivated.
    flushInactiveEdits();
    if (events_.empty()) events_.resize(1);
    addParam(0, id, plain);
    flushEvents();
    return okStatus();
}

void ClapBackend::flushInactiveEdits() {
    const auto edits = edits_.pending();
    if (edits.empty() || !params_) return;
    if (events_.size() < edits.size()) events_.resize(edits.size());
    eventCount_ = 0;
    for (const auto& edit : edits) addParam(0, edit.id, edit.value);
    flushEvents();
    edits_.barrier();
}

// --- documents ------------------------------------------------------------------------------

Result<json::Value> ClapBackend::semanticSchema() {
    StringSink sink;
    if (!semantic_->get_schema(plugin_, &sink.stream))
        return Error("host.semantic", "get_schema failed");
    auto schema = json::parse(sink.bytes);
    if (schema && documents::validSemanticSchema(*schema, params())) return schema;
    semantic_ = nullptr;
    log_.add("warning: invalid semantic schema for " + id_ + "; using plain CLAP parameters");
    return Error("host.semantic.unsupported", "invalid semantic schema for " + id_, {},
                 "use plain CLAP parameters");
}

Result<std::string> ClapBackend::getPatch(bool changedOnly) {
    StringSink sink;
    if (!semantic_->get_patch(plugin_, patchDetail(changedOnly), &sink.stream))
        return Error("host.semantic", "get_patch failed");
    return std::move(sink.bytes);
}

Status ClapBackend::setPatch(std::string_view json, std::uint32_t mode) {
    StringSink errors;
    if (!semantic_->set_patch(plugin_, mode, json.data(), static_cast<uint32_t>(json.size()),
                              &errors.stream))
        return documents::rejection(errors.bytes, "the patch");
    return okStatus();
}

Result<std::string> ClapBackend::describe(bool changedOnly) {
    StringSink sink;
    if (!semantic_->describe(plugin_, patchDetail(changedOnly), &sink.stream))
        return Error("host.semantic", "describe failed");
    return std::move(sink.bytes);
}

Result<json::Value> ClapBackend::pluginStatus() {
    if (!status_) return json::Value();
    StringSink sink;
    if (!status_->get_status(plugin_, &sink.stream))
        return Error("host.status", "The plugin could not report its current problems.", {},
                     "Restart or replace the plugin, then inspect it again.");
    return documents::status(sink.bytes);
}

Result<json::Value> ClapBackend::factoryPatches() {
    if (!semantic_ ||
        semantic_->struct_size <
            offsetof(clap_plugin_supple_semantic_params_t, get_factory_patches) +
                sizeof(semantic_->get_factory_patches) ||
        !semantic_->get_factory_patches)
        return json::Value::array();
    StringSink sink;
    if (!semantic_->get_factory_patches(plugin_, &sink.stream))
        return Error("host.factory_patches", "The plugin could not report its factory patches.", {},
                     "Restart or replace the plugin, then list its factory patches again.");
    return documents::factoryPatches(sink.bytes);
}

Result<std::vector<NoteNameInfo>> ClapBackend::noteNames() {
    constexpr std::uint32_t kMaxNoteNames = 4096;
    std::vector<NoteNameInfo> out;
    const std::uint32_t count = noteName_ ? std::min(noteName_->count(plugin_), kMaxNoteNames) : 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        clap_note_name_t n{};
        if (!noteName_->get(plugin_, i, &n) || !n.name[0] || n.key < -1 || n.key > 127) continue;
        out.push_back({fieldText(n.name), n.port, n.channel, n.key});
    }
    return out;
}

Status ClapBackend::startTrace(std::uint32_t interval, std::uint32_t bins) {
    if (!trace_->start(plugin_, interval, bins))
        return Error("host.trace",
                     id_ + " refused a trace of " + std::to_string(bins) + " bins of " +
                         std::to_string(interval) + " frames",
                     {}, "give an interval of at least 1 and at most 4096 bins");
    return okStatus();
}

Result<json::Value> ClapBackend::readTrace() {
    StringSink sink;
    if (!trace_->read(plugin_, &sink.stream))
        return Error("host.trace", id_ + " has no trace to read", {},
                     "start one with startTrace() before processing");
    return documents::trace(sink.bytes, id_);
}

Result<Instance::Picture> ClapBackend::drawEditor(
    double scale, std::span<const clap_supple_pointer_input_t> input) {
    StringSink drawn, why;
    if (!picture_->draw(plugin_, scale, input.empty() ? nullptr : input.data(),
                        static_cast<std::uint32_t>(input.size()), &drawn.stream, &why.stream))
        return Error("host.picture",
                     id_ + " drew no picture" + (why.bytes.empty() ? "" : ": " + why.bytes));
    return documents::picture(drawn.bytes, id_);
}

// --- state ----------------------------------------------------------------------------------

Result<std::vector<std::uint8_t>> ClapBackend::saveState() {
    if (!state_) return Error("host.state.unsupported", id_ + " has no state extension");
    if (!active_) flushInactiveEdits();
    ByteSink sink;
    if (!state_->save(plugin_, &sink.stream))
        return Error("host.state", id_ + " failed to save its state");
    return std::move(sink.bytes);
}

Status ClapBackend::loadState(std::span<const std::uint8_t> bytes) {
    if (!state_) return Error("host.state", id_ + " has no state extension");
    edits_.barrier();  // the state replaces what is still queued
    ByteSource source{bytes};
    if (!state_->load(plugin_, &source.stream))
        return Error("host.state", id_ + " rejected the state", {},
                     "the state may belong to another version");
    return okStatus();
}

Status ClapBackend::loadPreset(const NativePreset& preset) {
    const bool file = preset.kind == NativePreset::Kind::ClapFile;
    if (!file && preset.kind != NativePreset::Kind::ClapInternal) return unsupported();
    if (!presetLoad_)
        return Error("host.preset.unsupported", id_ + " loads presets only in its own editor");
    edits_.barrier();
    presetError_.clear();
    if (presetLoad_->from_location(
            plugin_,
            file ? CLAP_PRESET_DISCOVERY_LOCATION_FILE : CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
            file ? preset.location.c_str() : nullptr,
            preset.key.empty() ? nullptr : preset.key.c_str()))
        return okStatus();
    return Error("host.preset", id_ + " could not load \"" + preset.name + "\"" +
                                    (presetError_.empty() ? "" : ": " + presetError_));
}

// --- servicing ------------------------------------------------------------------------------

bool ClapBackend::service() {
    bool did = false;
    if (callbackRequested_.exchange(false)) {
        plugin_->on_main_thread(plugin_);
        did = true;
    }
    // While active the audio thread serves a flush, by processing or in flushParams().
    if (!active_ && flushRequested_.exchange(false)) {
        eventCount_ = 0;
        flushEvents();
        did = true;
    }
    if (!timer_) return did;
    const auto now = std::chrono::steady_clock::now();
    const auto due = timers_;  // a callback may add and remove timers
    for (const auto& timer : due) {
        if (now < timer.next) continue;
        const auto live = std::find_if(timers_.begin(), timers_.end(),
                                       [&](const auto& t) { return t.id == timer.id; });
        if (live == timers_.end()) continue;
        live->next = now + std::chrono::milliseconds(timer.periodMs);
        timer_->on_timer(plugin_, timer.id);
        did = true;
    }
    return did;
}

void ClapBackend::dropRequests() {
    Backend::dropRequests();
    flushRequested_ = false;
    callbackRequested_ = false;
}

Instance::Notifications ClapBackend::takeNotifications() {
    Instance::Notifications n;
    n.stateDirty = stateDirty_.exchange(false);
    n.latencyChanged = latencyChanged_.exchange(false);
    n.semanticChanged = semanticChanged_.exchange(false);
    n.tailChanged = tailChanged_.exchange(false);
    n.droppedEvents = droppedEvents_.exchange(0);
    n.paramsRescan = rescanned_.exchange(false);
    n.paramsRescanFlags = rescanFlags_.exchange(0);
    n.paramsClear = std::exchange(paramsClear_, {});
    return n;
}

Instance::IdleOutputs ClapBackend::takeIdleOutputs() {
    Instance::IdleOutputs out;
    OutputEvent event;
    // Only what is there now: a plug-in that flushes on may add more without end.
    for (std::size_t left = idleOutputs_.size(); left > 0 && idleOutputs_.pop(event); --left)
        out.events.push_back(event);
    out.dropped = idleDropped_.exchange(0);
    return out;
}

void ClapBackend::collectLog() {
    for (LogLine line{}; audioLog_.pop(line);) log_.add(line.text);
}

void ClapBackend::onFd(int fd, std::uint32_t flags) {
    // An earlier callback of the same poll may have unregistered and closed it.
    if (fdSupport_ &&
        std::any_of(fds_.begin(), fds_.end(), [&](const auto& x) { return x.first == fd; }))
        fdSupport_->on_fd(plugin_, fd, flags);
}

int ClapBackend::nextTimerMs() const {
    if (!timer_ || timers_.empty()) return -1;
    const auto next =
        std::min_element(timers_.begin(), timers_.end(),
                         [](const auto& a, const auto& b) { return a.next < b.next; });
    return timerTimeout(next->next, std::chrono::steady_clock::now());
}

// --- the editor -----------------------------------------------------------------------------

bool ClapBackend::hasEditor() {
    return gui_ && gui_->is_api_supported(plugin_, editorClapApi(), false);
}

Result<Instance::EditorSize> ClapBackend::openEditor(NativeWindow parent, double scale,
                                                     std::optional<EditorFrame>) {
    if (!gui_->create(plugin_, editorClapApi(), false))
        return editorError("the plugin could not create its editor");
    const auto fail = [&](const char* message) {
        gui_->destroy(plugin_);
        return editorError(message);
    };
#if !defined(__APPLE__)
    (void)gui_->set_scale(plugin_, scale);
#else
    (void)scale;
#endif
    clap_window_t window{};
    window.api = editorClapApi();
    if (parent.kind == NativeWindow::Kind::X11)
        window.x11 = static_cast<unsigned long>(parent.handle);
    else
        window.ptr = reinterpret_cast<void*>(parent.handle);
    if (!gui_->set_parent(plugin_, &window)) return fail("the plugin refused the parent window");
    Instance::EditorSize size;
    if (!gui_->get_size(plugin_, &size.width, &size.height))
        return fail("the plugin could not report its editor size");
    size.resizable = gui_->can_resize(plugin_);
    // Before show: what the plug-in asks for while it shows stands.
    guiClosed_ = false;
    guiResize_ = false;
    editorKeys_.clear();
    if (!gui_->show(plugin_)) {
        guiResize_ = false;
        return fail("the plugin could not show its editor");
    }
    editorOpen_ = true;
    return size;
}

Result<Instance::EditorSize> ClapBackend::resizeEditor(std::uint32_t width, std::uint32_t height) {
    Instance::EditorSize size{width, height, gui_->can_resize(plugin_)};
    if (size.resizable) {
        (void)gui_->adjust_size(plugin_, &size.width, &size.height);
        (void)gui_->set_size(plugin_, size.width, size.height);
    }
    (void)gui_->get_size(plugin_, &size.width, &size.height);
    return size;
}

Result<Instance::EditorSize> ClapBackend::setEditorScale(double scale, double from) {
    Instance::EditorSize before;
    if (!gui_->get_size(plugin_, &before.width, &before.height))
        return editorError("the plugin could not report its editor size");
    before.resizable = gui_->can_resize(plugin_);
    Instance::EditorSize size = before;
    if (!editorTakesScale(nativeWindowKind())) return size;
    (void)gui_->set_scale(plugin_, scale);
    (void)gui_->get_size(plugin_, &size.width, &size.height);
    // A plug-in that rescaled itself has answered; another keeps its logical size.
    if (before.resizable && size.width == before.width && size.height == before.height) {
        rescaleEditorSize(size.width, size.height, from, scale);
        (void)gui_->adjust_size(plugin_, &size.width, &size.height);
        (void)gui_->set_size(plugin_, size.width, size.height);
        (void)gui_->get_size(plugin_, &size.width, &size.height);
    }
    return size;
}

std::optional<EditorFrame> ClapBackend::closeEditor() {
    if (std::exchange(editorOpen_, false)) {
        (void)gui_->hide(plugin_);
        gui_->destroy(plugin_);
    }
    return {};
}

Instance::EditorRequests ClapBackend::takeEditorRequests() {
    Instance::EditorRequests r;
    if (guiResize_.exchange(false)) {
        r.resize = true;
        const auto size = guiSize_.load(std::memory_order_acquire);
        r.width = static_cast<std::uint32_t>(size >> 32);
        r.height = static_cast<std::uint32_t>(size);
    }
    r.show = guiShow_.exchange(false);
    r.hide = guiHide_.exchange(false);
    r.closed = guiClosed_.exchange(false);
    r.keys = std::exchange(editorKeys_, {});
    // The plug-in closed the window itself, which leaves its editor to be released.
    if (r.closed && std::exchange(editorOpen_, false)) gui_->destroy(plugin_);
    return r;
}

}  // namespace supple::host
