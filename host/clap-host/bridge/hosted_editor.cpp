// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "hosted_editor.h"

#include <utility>

#include "../src/bridge_notifications.h"

namespace supple::host::bridge {

#if defined(__APPLE__)

Result<Instance::EditorSize> HostedEditor::open(const msg::EditorOpen& how) {
    if (!validFloatingEditorParent(how.parent))
        return Error("host.editor.parent", "a bridged Cocoa editor requires its own window",
                     "/editor/parent", "pass Floating with a 32-bit owner window number or zero");
    const auto above = static_cast<std::uint32_t>(how.parent.handle);
    if (window_) {
        window_->showAbove(above);
        return size_;
    }
    auto window = FloatingEditorWindow::create(instance_.info().name);
    if (!window) return std::move(window).error();
    auto size = instance_.openEditor((*window)->parent(), how.scale);
    if (!size) return size;
    // Where the host remembered the window, and as large, if the plug-in can be resized. It may
    // accept another size.
    if (how.frame && size->resizable && how.frame->width > 0 && how.frame->height > 0)
        if (auto accepted = instance_.resizeEditor(how.frame->width, how.frame->height))
            *size = *accepted;
    window_ = std::move(*window);
    reported_.reset();
    size = fitted(std::move(size));
    if (how.frame) window_->moveTo(how.frame->x, how.frame->y);
    window_->showAbove(above);
    return size;
}

Result<Instance::EditorSize> HostedEditor::fitted(Result<Instance::EditorSize> size) {
    if (size && window_) {
        size_ = *size;
        window_->resize(size->width, size->height, size->resizable);
    }
    return size;
}

Result<Instance::EditorSize> HostedEditor::resize(std::uint32_t width, std::uint32_t height) {
    return fitted(instance_.resizeEditor(width, height));
}

Result<Instance::EditorSize> HostedEditor::rescale(double scale) {
    return fitted(instance_.setEditorScale(scale));
}

std::optional<EditorFrame> HostedEditor::close() {
    std::optional<EditorFrame> last;
    if (window_) last = window_->frame();
    instance_.closeEditor();
    window_.reset();
    reported_.reset();
    return last;
}

Instance::EditorRequests HostedEditor::takeRequests() {
    auto asked = instance_.takeEditorRequests();
    if (!window_) return asked;
    // The window is this process's: what concerns it is done here, and the host hears only that
    // it moved, changed its size or closed.
    Instance::EditorRequests news;
    if (window_->closed() || asked.closed) {
        news.closed = true;
        news.frame = close();
        return news;
    }
    unsigned width = 0, height = 0;
    if (window_->takeResize(width, height)) (void)resize(width, height);
    if (asked.resize)
        (void)fitted(Instance::EditorSize{asked.width, asked.height, size_.resizable});
    if (asked.show) window_->show();
    if (asked.hide) window_->hide();
    if (const auto now = window_->frame(); now != reported_) news.frame = reported_ = now;
    news.keys = std::move(asked.keys);
    mergeEditorRequests(news, {.keys = window_->takeKeys()});
    return news;
}

#else

Result<Instance::EditorSize> HostedEditor::open(const msg::EditorOpen& how) {
    return instance_.openEditor(how.parent, how.scale);
}
Result<Instance::EditorSize> HostedEditor::resize(std::uint32_t width, std::uint32_t height) {
    return instance_.resizeEditor(width, height);
}
Result<Instance::EditorSize> HostedEditor::rescale(double scale) {
    return instance_.setEditorScale(scale);
}
std::optional<EditorFrame> HostedEditor::close() {
    instance_.closeEditor();
    return {};
}
Instance::EditorRequests HostedEditor::takeRequests() { return instance_.takeEditorRequests(); }

#endif

}  // namespace supple::host::bridge
