// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The editor: CLAP's gui extension, and what the editor asks of the plugin
// (gui/EditorHost.h). Main thread.
#include <cmath>
#include <cstring>

#include "plugin/PluginInstance.h"

#if SUPPLE_WITH_GUI
#include "gui/AutoEditor.h"
#include "gui/Offscreen.h"
#endif

namespace supple::plugin {

void Plugin::rebuildEditor() {
#if SUPPLE_WITH_GUI
    if (!editor) return;
    editor->rebuild(*this);
    uint32_t w = 0, h = 0, cw = 0, ch = 0;
    editor->sizeAt(editor->userScale(), w, h);
    editor->size(cw, ch);
    if ((w != cw || h != ch) && hostGui && hostGui->request_resize) hostGui->request_resize(host, w, h);
#endif
}

double Plugin::currentEditorScale() const {
#if SUPPLE_WITH_GUI
    return editor ? editor->userScale() : editorScale;
#else
    return editorScale;
#endif
}

void Plugin::restoreEditorScale(double scale) {
    editorScale = scale;
#if SUPPLE_WITH_GUI
    if (editor) {
        // The host decides: ask first, and resize only if it agrees. A
        // refusal keeps the open editor as it is, and that is what saves.
        uint32_t w = 0, h = 0, cw = 0, ch = 0;
        editor->sizeAt(scale, w, h);
        editor->size(cw, ch);
        if (w != cw || h != ch) {
            if (hostGui && hostGui->request_resize && hostGui->request_resize(host, w, h))
                editor->setUserScale(scale);
            else
                editorScale = editor->userScale();
        }
    }
#endif
}

bool Plugin::drawEditor(double scale, std::span<const PointerInput> input, Picture& picture,
                std::string& why) {
#if SUPPLE_WITH_GUI
    std::unique_ptr<gui::EditorBase> drawn = makeEditor(*this);
    return gui::drawOffscreen(*drawn, scale, input, picture, &why);
#else
    (void)scale, (void)input, (void)picture;
    why = "this build of the plugin has no editor";
    return false;
#endif
}

void Plugin::updateMetering() {
#if SUPPLE_WITH_GUI
    const bool on = watching || editorShown;
#else
    const bool on = watching;
#endif
    if (on == engine->metering()) return;
    engine->setMetering(on);
    // A host that let it rest has it play again, so what shows moves.
    if (on && host && host->request_process) host->request_process(host);
}

#if SUPPLE_WITH_GUI

constexpr uint32_t kTimerMs = 16;  // ~60 Hz editor ticks

// --- gui::EditorHost ---

std::unique_ptr<gui::EditorBase> Plugin::makeEditor(gui::EditorHost& h) {
    if (layer)
        if (std::unique_ptr<gui::EditorBase> e = layer->createEditor(h)) return e;
    return gui::automaticEditor(h);
}

void Plugin::beginEdit(uint32_t id) {
    const int i = editable(id);
    if (i < 0) return;
    edits->begin(static_cast<size_t>(i));
    requestFlush();
}

void Plugin::setValue(uint32_t id, double v) {
    const int i = editable(id);
    if (i < 0) return;
    const size_t index = static_cast<size_t>(i);
    engine->store().set(index, v);
    edits->value(index);
    if (table().at(index).is(pflag::kRestart)) requestRestart();
    requestFlush();
}

void Plugin::endEdit(uint32_t id) {
    const int i = editable(id);
    if (i < 0) return;
    edits->end(static_cast<size_t>(i));
    requestFlush();
    checkNoteNames();
}

std::string_view Plugin::property(uint32_t id) const {
    const int i = propertyList().indexOf(id);
    return i >= 0 ? std::string_view(engine->properties().get(static_cast<size_t>(i))) : std::string_view();
}

bool Plugin::setProperty(uint32_t id, std::string_view value) {
    const int i = propertyList().indexOf(id);
    if (i < 0) return false;
    const uint64_t before = engine->properties().version();
    if (!engine->setProperty(static_cast<size_t>(i), value)) return false;
    // The user chose this file: its folder helps find others.
    if (propertyList().at(static_cast<size_t>(i)).isFile() && !value.empty())
        engine->fileChosen(static_cast<size_t>(i));
    if (engine->properties().version() != before) {
        markDirty();
        if (active) requestFlush();
    }
    return true;
}

bool Plugin::hostPopup(uint32_t param, float x, float y) {
    if (!editor || !hostContextMenu || !hostContextMenu->can_popup || !hostContextMenu->popup ||
        !hostContextMenu->can_popup(host))
        return false;
    int32_t hx = 0, hy = 0;
    editor->window().designToHost(x, y, hx, hy);
    const clap_context_menu_target_t target{CLAP_CONTEXT_MENU_TARGET_KIND_PARAM, param};
    return hostContextMenu->popup(host, &target, 0, hx, hy);
}

bool Plugin::hostMenu(uint32_t param, gui::HostMenu& menu) {
    if (!hostContextMenu || !hostContextMenu->populate) return false;
    // Every kind is accepted and flattened: a submenu's label becomes a
    // header over its items, and its end a separator.
    clap_context_menu_builder_t builder{};
    builder.ctx = &menu;
    builder.supports = [](const clap_context_menu_builder_t*, clap_context_menu_item_kind_t kind) {
        return kind <= CLAP_CONTEXT_MENU_ITEM_TITLE;
    };
    builder.add_item = [](const clap_context_menu_builder_t* b, clap_context_menu_item_kind_t kind,
                          const void* data) {
        auto& m = *static_cast<gui::HostMenu*>(b->ctx);
        auto text = [](const char* t) { return std::string(t ? t : ""); };
        switch (kind) {
            case CLAP_CONTEXT_MENU_ITEM_ENTRY: {
                const auto* e = static_cast<const clap_context_menu_entry_t*>(data);
                if (!e) return false;
                m.items.push_back(gui::MenuItem::item(text(e->label), false, e->is_enabled));
                m.actions.push_back(e->action_id);
                return true;
            }
            case CLAP_CONTEXT_MENU_ITEM_CHECK_ENTRY: {
                const auto* e = static_cast<const clap_context_menu_check_entry_t*>(data);
                if (!e) return false;
                m.items.push_back(gui::MenuItem::item(text(e->label), e->is_checked, e->is_enabled));
                m.actions.push_back(e->action_id);
                return true;
            }
            case CLAP_CONTEXT_MENU_ITEM_BEGIN_SUBMENU: {
                const auto* e = static_cast<const clap_context_menu_submenu_t*>(data);
                m.items.push_back(gui::MenuItem::header(text(e ? e->label : nullptr)));
                break;
            }
            case CLAP_CONTEXT_MENU_ITEM_TITLE: {
                const auto* e = static_cast<const clap_context_menu_item_title_t*>(data);
                m.items.push_back(gui::MenuItem::header(text(e ? e->title : nullptr)));
                break;
            }
            case CLAP_CONTEXT_MENU_ITEM_SEPARATOR:
            case CLAP_CONTEXT_MENU_ITEM_END_SUBMENU: m.items.push_back(gui::MenuItem::separator()); break;
            default: return false;
        }
        m.actions.push_back(CLAP_INVALID_ID);
        return true;
    };
    const clap_context_menu_target_t target{CLAP_CONTEXT_MENU_TARGET_KIND_PARAM, param};
    return hostContextMenu->populate(host, &target, &builder);
}

bool Plugin::performHostMenu(uint32_t param, uint32_t action) {
    if (!hostContextMenu || !hostContextMenu->perform || action == CLAP_INVALID_ID) return false;
    const clap_context_menu_target_t target{CLAP_CONTEXT_MENU_TARGET_KIND_PARAM, param};
    return hostContextMenu->perform(host, &target, action);
}

void Plugin::unusedKey(uint32_t code, uint32_t mods) {
    if (layer) layer->unusedKey(code, mods);
}

void Plugin::startTimer() {
    if (timerId != CLAP_INVALID_ID || !hostTimer || !hostTimer->register_timer) return;
    clap_id id = CLAP_INVALID_ID;
    if (hostTimer->register_timer(host, kTimerMs, &id)) timerId = id;
}

void Plugin::stopTimer() {
    if (timerId != CLAP_INVALID_ID && hostTimer && hostTimer->unregister_timer)
        hostTimer->unregister_timer(host, timerId);
    timerId = CLAP_INVALID_ID;
}

void Plugin::closeEditor() {
    editorShown = false;
    updateMetering();
    stopTimer();
    if (editor) editorScale = editor->userScale();
    editor.reset();
}

void Plugin::log(gui::LogLevel level, std::string_view message) {
    const clap_log_severity severity = level == gui::LogLevel::Debug     ? CLAP_LOG_DEBUG
                                       : level == gui::LogLevel::Info    ? CLAP_LOG_INFO
                                       : level == gui::LogLevel::Warning ? CLAP_LOG_WARNING
                                                                         : CLAP_LOG_ERROR;
    const std::string text(message);
    log(severity, text.c_str());
}

void Plugin::playNote(int key, double velocity, bool on) {
    engine->playNote(key, velocity, on);  // played at the start of the next block
    if (info().takesNotes() && host && host->request_process) host->request_process(host);
}

#endif  // SUPPLE_WITH_GUI

// --- gui -------------------------------------------------------------------------------------

#if SUPPLE_WITH_GUI

#if defined(_WIN32)
constexpr const char* kWindowApi = CLAP_WINDOW_API_WIN32;
#elif defined(__APPLE__)
constexpr const char* kWindowApi = CLAP_WINDOW_API_COCOA;
#else
constexpr const char* kWindowApi = CLAP_WINDOW_API_X11;
#endif

bool CLAP_ABI guiIsApiSupported(const clap_plugin_t*, const char* api, bool isFloating) {
    return !isFloating && api && !std::strcmp(api, kWindowApi);
}

bool CLAP_ABI guiPreferredApi(const clap_plugin_t*, const char** api, bool* isFloating) {
    *api = kWindowApi;
    *isFloating = false;
    return true;
}

bool CLAP_ABI guiCreate(const clap_plugin_t* p, const char* api, bool isFloating) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::GuiCreate);
    if (!guiIsApiSupported(p, api, isFloating)) return false;
    if (!s->editor) {
        s->editor = std::make_unique<gui::Gui>(*s, s->info().name.c_str(),
                                               [s](gui::EditorHost& h) { return s->makeEditor(h); });
        s->editor->setPlatformScale(s->platformScale);
        s->editor->setUserScale(s->editorScale);
    }
    if (!s->editor->create()) {
        s->editor.reset();
        return false;
    }
    s->engine->telemetry().clear();  // a previous editor's unread frames
    s->editorShown = true;
    s->updateMetering();
    s->startTimer();
    return true;
}

void CLAP_ABI guiDestroy(const clap_plugin_t* p) {
    self(p)->expect(Thread::Main, Site::GuiDestroy);
    self(p)->closeEditor();
}

bool CLAP_ABI guiSetScale(const clap_plugin_t* p, double scale) {
#if defined(__APPLE__)
    // Cocoa sizes are logical points; the host must not scale us as well.
    (void)p;
    (void)scale;
    return false;
#else
    Plugin* s = self(p);
    if (!std::isfinite(scale) || scale <= 0.0) return false;
    s->platformScale = scale;
    if (s->editor) s->editor->setPlatformScale(scale);
    return true;
#endif
}

bool CLAP_ABI guiGetSize(const clap_plugin_t* p, uint32_t* w, uint32_t* h) {
    Plugin* s = self(p);
    if (!s->editor) return false;
    s->editor->size(*w, *h);
    return true;
}

bool CLAP_ABI guiCanResize(const clap_plugin_t*) { return true; }

bool CLAP_ABI guiResizeHints(const clap_plugin_t* p, clap_gui_resize_hints_t* hints) {
    Plugin* s = self(p);
    if (!s->editor) return false;
    uint32_t w = 0, h = 0;
    s->editor->aspect(w, h);
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = true;
    hints->aspect_ratio_width = w;
    hints->aspect_ratio_height = h;
    return true;
}

bool CLAP_ABI guiAdjustSize(const clap_plugin_t* p, uint32_t* w, uint32_t* h) {
    Plugin* s = self(p);
    return s->editor && s->editor->adjustSize(*w, *h);
}

bool CLAP_ABI guiSetSize(const clap_plugin_t* p, uint32_t w, uint32_t h) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::GuiSize);
    return s->editor && s->editor->setSize(w, h);
}

bool CLAP_ABI guiSetParent(const clap_plugin_t* p, const clap_window_t* window) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::GuiParent);
    if (!s->editor || !window) return false;
#if defined(_WIN32) || defined(__APPLE__)
    const uintptr_t parent = reinterpret_cast<uintptr_t>(window->ptr);
#else
    const uintptr_t parent = static_cast<uintptr_t>(window->x11);
#endif
    const bool ok = s->editor->setParent(parent);
    // A wrapper without clap.timer-support (clap-wrapper's AUv2 refuses every
    // timer) would leave a correct but frozen editor. Drive it ourselves.
    if (ok && s->timerId == CLAP_INVALID_ID) s->editor->startFallbackTimer(kTimerMs / 1000.0);
    return ok;
}

bool CLAP_ABI guiSetTransient(const clap_plugin_t*, const clap_window_t*) { return false; }
void CLAP_ABI guiSuggestTitle(const clap_plugin_t*, const char*) {}

bool CLAP_ABI guiShow(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::GuiShow);
    if (!s->editor) return false;
    s->engine->telemetry().clear();
    const bool shown = s->editor->show();
    s->editorShown = shown;
    s->updateMetering();
    if (shown) {
        s->startTimer();
        if (s->timerId == CLAP_INVALID_ID) s->editor->startFallbackTimer(kTimerMs / 1000.0);
    }
    return shown;
}

bool CLAP_ABI guiHide(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::GuiHide);
    s->editorShown = false;
    s->updateMetering();
    s->stopTimer();
    if (!s->editor) return false;
    s->editor->stopFallbackTimer();
    s->editor->editor().focusLost();  // no gesture may outlive the window being visible
    return s->editor->hide();
}

const clap_plugin_gui_t kGui = {guiIsApiSupported, guiPreferredApi, guiCreate,       guiDestroy,
                                guiSetScale,       guiGetSize,      guiCanResize,    guiResizeHints,
                                guiAdjustSize,     guiSetSize,      guiSetParent,    guiSetTransient,
                                guiSuggestTitle,   guiShow,         guiHide};

#endif  // SUPPLE_WITH_GUI

// The editor's timer, and the layer's.
void CLAP_ABI timerTick(const clap_plugin_t* p, clap_id id) {
    Plugin* s = self(p);
    s->expect(Thread::Main, Site::Timer);
#if SUPPLE_WITH_GUI
    if (s->editor && id == s->timerId) s->editor->tick();
#endif
    if (s->layer && id == s->layerTimerId) s->layer->tick();
}

const clap_plugin_timer_support_t kTimer = {timerTick};

#if SUPPLE_WITH_GUI
std::unique_ptr<gui::EditorBase> Layer::createEditor(gui::EditorHost& host) {
    (void)host;
    return nullptr;
}
#endif

}  // namespace supple::plugin
