// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Parameters, state and presets, and what the host asks about or tells the
// session. All of it on the main thread, but for a flush while active.
#include <cstdio>
#include <cstring>

#include "plugin/PluginInstance.h"
#include "plugin/PluginEvents.h"
#include "plugin/PresetDiscovery.h"

namespace supple::plugin {

void Plugin::editWhole(size_t i, double hostValue) {
    if (table().at(i).isOutput()) return;
    edits->begin(i);
    engine->store().set(i, hostValue);
    edits->value(i);
    edits->end(i);
    if (table().at(i).is(pflag::kRestart)) requestRestart();
    requestFlush();
    checkNoteNames();
}

NoteNames Plugin::currentNoteNames() const {
    NoteNames names;
    if (namesNotes()) {
        ParamValues values(table());
        for (size_t i = 0; i < table().count(); ++i)
            values.setIndex(i, toPlain(table().at(i), engine->store().get(i)));
        noteNamesOf<Processor>(*definition, values, names);
    }
    return names;
}

void Plugin::checkNoteNames() {
    if (!namesNotes() || !hostNoteName || !hostNoteName->changed) return;
    NoteNames now = currentNoteNames();
    if (now == noteNameList) return;
    noteNameList = std::move(now);
    hostNoteName->changed(host);
}

std::vector<uint8_t> Plugin::save(state::Context context) {
    state::Snapshot s = snapshot();
    s.editorScale = currentEditorScale();
    if (presets && context == state::Context::Project) presets->describe(s);
    std::vector<uint8_t> bytes = state::save(magic, s, context);
    appendChunks(bytes, s, context);
    return bytes;
}

bool Plugin::load(const uint8_t* data, size_t size, state::Context context) {
    state::Snapshot snapshot(*definition);
    const state::LoadResult result = state::load(data, size, magic, snapshot);
    if (result == state::LoadResult::Corrupt) {
        log(CLAP_LOG_WARNING, "the state to load is damaged; nothing was loaded");
        return false;
    }
    if (result == state::LoadResult::NotOurs) {
        log(CLAP_LOG_WARNING, "the state to load is not this plugin's; nothing was loaded");
        return false;
    }
    // The layer's chunk may rewrite the snapshot, or refuse it, before
    // anything is applied.
    const uint8_t* chunk = nullptr;
    size_t chunkSize = 0;
    if (layer && layer->chunkTag() != 0 &&
        state::findChunk(data, size, layer->chunkTag(), chunk, chunkSize) &&
        !layer->loadChunk(chunk, chunkSize, snapshot, context)) {
        log(CLAP_LOG_WARNING, "the state to load has a chunk this plugin cannot read; nothing was loaded");
        return false;
    }
    apply(snapshot, context);
    return true;
}

void Plugin::apply(const state::Snapshot& snapshot, state::Context context) {
    const bool session = context == state::Context::Project;
    applySound(snapshot, session);
    if (session && snapshot.editorScale > 0.0) restoreEditorScale(snapshot.editorScale);
    if (session && presets) presets->restore(snapshot);
    afterApply();
}

void Plugin::applyValues(const state::Snapshot& snapshot) {
    applySound(snapshot, true);
    afterApply();
}

void Plugin::applySound(const state::Snapshot& snapshot, bool perProject) {
    applyRestart = active && restartParamsDiffer(snapshot.host);
    // Only the stores are written here; the audio thread applies them.
    // Outputs are the processor's, and state does not carry them.
    for (size_t i = 0; i < table().count(); ++i)
        if (!table().at(i).isOutput()) engine->store().set(i, snapshot.host[i]);
    // A file property's file is relocated if it moved, and loaded before
    // this returns, so the next block plays it.
    for (size_t i = 0; i < propertyList().count(); ++i) {
        if (!perProject && propertyList().at(i).perProjectOnly()) continue;
        engine->setProperty(i, snapshot.hasProperty[i] ? std::string_view(snapshot.property[i])
                                                       : std::string_view(propertyList().at(i).def),
                            true);
    }
}

void Plugin::afterApply() {
    if (hostParams && hostParams->rescan) hostParams->rescan(host, CLAP_PARAM_RESCAN_VALUES);
    if (applyRestart) requestRestart();
    applyRestart = false;
    // A stopped host would otherwise apply the new values only when it
    // next processes; a flush applies them now.
    if (active) requestFlush();
    checkNoteNames();
}

void Plugin::createPresets() {
    if (!info().presets) return;
    presets = std::make_unique<PresetLibrary>(*this, PresetLibrary::defaultUserFolder(info()), definition);
    presets->onLoaded = [this](const PresetLibrary::Entry& entry) {
        if (!hostPresetLoad || !hostPresetLoad->loaded) return;
        if (entry.user()) {
            const std::string path = PresetLibrary::toUtf8(entry.file);
            hostPresetLoad->loaded(host, CLAP_PRESET_DISCOVERY_LOCATION_FILE, path.c_str(), nullptr);
        } else {
            hostPresetLoad->loaded(host, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, entry.name.c_str());
        }
    };
}

bool Plugin::restartParamsDiffer(const std::vector<double>& hostValues) const {
    if (!table().anyRestart()) return false;
    for (size_t i = 0; i < table().count(); ++i)
        if (table().at(i).is(pflag::kRestart) && hostValues[i] != engine->store().get(i)) return true;
    return false;
}

// --- params ----------------------------------------------------------------------------------

uint32_t CLAP_ABI paramsCount(const clap_plugin_t* p) {
    self(p)->expect(Thread::Main, Site::ParamsCount);
    return static_cast<uint32_t>(self(p)->table().count());
}

bool CLAP_ABI paramsInfo(const clap_plugin_t* plugin, uint32_t index, clap_param_info_t* out) {
    self(plugin)->expect(Thread::Main, Site::ParamsInfo);
    if (index >= self(plugin)->table().count()) return false;
    const ParamDef& p = self(plugin)->table().at(index);
    std::memset(out, 0, sizeof(*out));
    out->id = p.id;
    out->flags = 0;
    if (p.is(pflag::kAutomatable)) out->flags |= CLAP_PARAM_IS_AUTOMATABLE;
    if (p.is(pflag::kModulatable)) out->flags |= CLAP_PARAM_IS_MODULATABLE;
    if (p.is(pflag::kPolyMod))
        out->flags |= CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID | CLAP_PARAM_IS_MODULATABLE_PER_KEY |
                      CLAP_PARAM_IS_MODULATABLE_PER_CHANNEL | CLAP_PARAM_IS_MODULATABLE_PER_PORT;
    if (p.is(pflag::kHidden)) out->flags |= CLAP_PARAM_IS_HIDDEN;
    if (p.is(pflag::kBypass)) out->flags |= CLAP_PARAM_IS_BYPASS;
    if (p.isOutput()) out->flags |= CLAP_PARAM_IS_READONLY;
    if (p.stepped()) out->flags |= CLAP_PARAM_IS_STEPPED;
    if (p.kind == ParamKind::Choice) out->flags |= CLAP_PARAM_IS_ENUM;
    std::snprintf(out->name, sizeof(out->name), "%s", p.name);
    std::snprintf(out->module, sizeof(out->module), "%s", p.group);
    out->min_value = p.hostMin();
    out->max_value = p.hostMax();
    out->default_value = hostDefault(p);
    return true;
}

bool CLAP_ABI paramsValue(const clap_plugin_t* p, clap_id id, double* out) {
    self(p)->expect(Thread::Main, Site::ParamsValue);
    const ParamTable& table = self(p)->table();
    const int i = table.indexOf(id);
    if (i < 0) return false;
    if (table.at(static_cast<size_t>(i)).isOutput()) {
        for (size_t k = 0; k < table.outputs().size(); ++k)
            if (table.outputs()[k] == i) *out = self(p)->heardOutputs[k].load(std::memory_order_relaxed);
        return true;
    }
    *out = self(p)->engine->store().get(static_cast<size_t>(i));
    return true;
}

bool CLAP_ABI paramsValueToText(const clap_plugin_t* plugin, clap_id id, double value, char* out, uint32_t size) {
    self(plugin)->expect(Thread::Main, Site::ParamsToText);
    const ParamDef* p = self(plugin)->table().find(id);
    if (!p || !out || size == 0) return false;
    formatValue(*p, value, out, size);
    return true;
}

bool CLAP_ABI paramsTextToValue(const clap_plugin_t* plugin, clap_id id, const char* text, double* out) {
    self(plugin)->expect(Thread::Main, Site::ParamsFromText);
    const ParamDef* p = self(plugin)->table().find(id);
    return p && out && parseValue(*p, text, *out);
}

void CLAP_ABI paramsFlush(const clap_plugin_t* p, const clap_input_events_t* in,
                          const clap_output_events_t* out) SUPPLE_REALTIME {
    Plugin* s = self(p);
    s->expect(Thread::AudioWhileActive, Site::ParamsFlush);
    ClapEvents events(s->table(), s->info().takesNotes(), in);
    s->engine->flush(events);
    s->drainEdits(out);
    s->afterAudioWork(out, 0);
}

const clap_plugin_params_t kParams = {paramsCount, paramsInfo, paramsValue, paramsValueToText, paramsTextToValue,
                                      paramsFlush};

// --- state ---------------------------------------------------------------------------------

bool writeAll(const clap_ostream_t* stream, const std::vector<uint8_t>& bytes) {
    size_t written = 0;
    while (written < bytes.size()) {
        const int64_t n = stream->write(stream, bytes.data() + written, bytes.size() - written);
        if (n <= 0 || static_cast<uint64_t>(n) > bytes.size() - written) return false;
        written += static_cast<size_t>(n);
    }
    return true;
}

bool readAll(const clap_istream_t* stream, std::vector<uint8_t>& bytes) {
    uint8_t chunk[4096];
    for (;;) {
        const int64_t n = stream->read(stream, chunk, sizeof(chunk));
        if (n < 0 || n > static_cast<int64_t>(sizeof(chunk))) return false;  // more than it was given room for
        if (n == 0) return true;
        bytes.insert(bytes.end(), chunk, chunk + n);
        if (bytes.size() > state::kMaxBytes) return false;  // not ours, whatever it is
    }
}

bool CLAP_ABI stateSave(const clap_plugin_t* p, const clap_ostream_t* stream) {
    self(p)->expect(Thread::Main, Site::StateSave);
    return writeAll(stream, self(p)->save(state::Context::Project));
}

bool CLAP_ABI stateLoad(const clap_plugin_t* p, const clap_istream_t* stream) {
    self(p)->expect(Thread::Main, Site::StateLoad);
    std::vector<uint8_t> bytes;
    return readAll(stream, bytes) && self(p)->load(bytes.data(), bytes.size(), state::Context::Project);
}

state::Context contextOf(uint32_t type) {
    return type == CLAP_STATE_CONTEXT_FOR_PRESET ? state::Context::Preset : state::Context::Project;
}

bool CLAP_ABI stateContextSave(const clap_plugin_t* p, const clap_ostream_t* stream, uint32_t type) {
    self(p)->expect(Thread::Main, Site::StateSave);
    return writeAll(stream, self(p)->save(contextOf(type)));
}

bool CLAP_ABI stateContextLoad(const clap_plugin_t* p, const clap_istream_t* stream, uint32_t type) {
    self(p)->expect(Thread::Main, Site::StateLoad);
    std::vector<uint8_t> bytes;
    return readAll(stream, bytes) && self(p)->load(bytes.data(), bytes.size(), contextOf(type));
}

const clap_plugin_state_context_t kStateContext = {stateContextSave, stateContextLoad};

// --- presets (main thread) ----------------------------------------------------------------

bool CLAP_ABI presetFromLocation(const clap_plugin_t* p, uint32_t kind, const char* location, const char* loadKey) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::PresetLoad);
    bool ok = false;
    if (s->presets) {
        if (kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
            const int index = loadKey ? s->definition->findPreset(loadKey) : -1;
            ok = index >= 0 && s->presets->loadFactory(static_cast<size_t>(index));
        } else if (kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location) {
            ok = s->presets->loadFile(PresetLibrary::fromUtf8(location));
        }
    }
    if (!ok && s->hostPresetLoad && s->hostPresetLoad->on_error)
        s->hostPresetLoad->on_error(s->host, kind, location, loadKey, 0, "not a preset of this plugin");
    return ok;
}

const clap_plugin_preset_load_t kPresetLoad = {presetFromLocation};

// --- what the host says about the session (main thread) ------------------------------------

// Offline rendering, for a processor that declared kOfflineMode.
bool CLAP_ABI renderHardRealtime(const clap_plugin_t* p) {
    self(p)->expect(Thread::Main, Site::Render);
    return false;
}

bool CLAP_ABI renderSet(const clap_plugin_t* p, clap_plugin_render_mode mode) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::Render);
    if (mode != CLAP_RENDER_REALTIME && mode != CLAP_RENDER_OFFLINE) return false;
    s->engine->setOffline(mode == CLAP_RENDER_OFFLINE);
    return true;
}

const clap_plugin_render_t kRenderExt = {renderHardRealtime, renderSet};

// The plugin's own items in a host's context menu for a parameter: what the
// editor's menu offers too.
constexpr clap_id kMenuReset = 1;

bool CLAP_ABI menuPopulate(const clap_plugin_t* p, const clap_context_menu_target_t* target,
                           const clap_context_menu_builder_t* builder) {
    self(p)->expect(Thread::Main, Site::ContextMenu);
    if (!target || target->kind != CLAP_CONTEXT_MENU_TARGET_KIND_PARAM || !builder) return true;
    const int i = self(p)->editable(target->id);
    if (i < 0) return true;
    if (builder->supports && !builder->supports(builder, CLAP_CONTEXT_MENU_ITEM_ENTRY)) return true;
    const clap_context_menu_entry_t reset{"Reset to Default", true, kMenuReset};
    return builder->add_item(builder, CLAP_CONTEXT_MENU_ITEM_ENTRY, &reset);
}

bool CLAP_ABI menuPerform(const clap_plugin_t* p, const clap_context_menu_target_t* target, clap_id action) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::ContextMenu);
    if (!target || target->kind != CLAP_CONTEXT_MENU_TARGET_KIND_PARAM || action != kMenuReset) return false;
    const int i = s->editable(target->id);
    if (i < 0) return false;
    s->editWhole(static_cast<size_t>(i), hostDefault(s->table().at(static_cast<size_t>(i))));
    return true;
}

const clap_plugin_context_menu_t kContextMenu = {menuPopulate, menuPerform};

// Note names (Processor::noteNames), read fresh each time a host counts them.
uint32_t CLAP_ABI noteNameCount(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::NoteNames);
    s->noteNameList = s->currentNoteNames();
    return static_cast<uint32_t>(s->noteNameList.size());
}

bool CLAP_ABI noteNameGet(const clap_plugin_t* p, uint32_t index, clap_note_name_t* out) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::NoteNames);
    if (!out || index >= s->noteNameList.size()) return false;
    const NoteName& n = s->noteNameList[index];
    std::memset(out, 0, sizeof(*out));
    std::snprintf(out->name, sizeof(out->name), "%s", n.name.c_str());
    out->port = static_cast<int16_t>(n.port);
    out->key = static_cast<int16_t>(n.key);
    out->channel = static_cast<int16_t>(n.channel);
    return true;
}

const clap_plugin_note_name_t kNoteName = {noteNameCount, noteNameGet};

const clap_plugin_state_t kState = {stateSave, stateLoad};

}  // namespace supple::plugin
