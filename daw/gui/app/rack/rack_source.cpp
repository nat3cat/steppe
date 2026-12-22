// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A module type's source in a code view: a library module's saves and compiles,
// a stock one offers an editable copy.
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "rack/rack_window_internal.h"
#include "supple/base/ascii.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace rack_detail;

namespace {

const std::string kLibraryPrefix = "com.library.";

// A library module's name: its file's.
std::string fileStem(const std::string& path) {
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    if (const auto dot = name.rfind('.'); dot != std::string::npos) name.resize(dot);
    return name;
}

// A library name no module has, from a title: "vco", then "vco_2"…
std::string freeName(const rack::Catalog& catalog, const std::string& title) {
    std::string base;
    for (char ch : title)
        if (const char c = ascii::lower(ch); (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            base += c;
    if (base.empty()) base = "module";
    std::string name = base;
    for (int n = 2; catalog.find(kLibraryPrefix + name); ++n) name = base + "_" + std::to_string(n);
    return name;
}

// module.write's diagnostics, as marks in the code.
std::vector<ui::TextArea::Mark> marksOf(const json::Value& result) {
    std::vector<ui::TextArea::Mark> marks;
    for (const auto& x : json::items(result, "diagnostics")) {
        ui::TextArea::Mark mark;
        mark.line = static_cast<int>(json::integer(x, "line", mark.line));
        mark.column = static_cast<int>(json::integer(x, "column", mark.column));
        mark.message = json::text(x, "message");
        if (const std::string hint = json::text(x, "hint"); !hint.empty())
            mark.message += " (" + hint + ")";
        mark.error = json::text(x, "severity") != "warning";
        marks.push_back(std::move(mark));
    }
    return marks;
}

// Where line `line` (from 1) starts, or none.
std::optional<std::size_t> lineStart(std::string_view text, int line) {
    std::size_t at = 0;
    for (; line > 1; --line) {
        at = text.find('\n', at);
        if (at == std::string_view::npos) return std::nullopt;
        ++at;
    }
    return line == 1 ? std::optional(at) : std::nullopt;
}

}  // namespace

void RackWindow::showSource(const std::string& type) {
    auto got = exec("module.get", json::Value::object({{"type", type}}));
    if (!got) return;
    const std::string origin = json::text(*got, "origin");
    const rack::Catalog::Entry* entry = catalog_ ? catalog_->find(type) : nullptr;
    const std::string title = entry ? entry->type->info().name : type;
    const bool library = origin == "library";
    const ui::Rect win = root().content() ? root().content()->bounds() : ui::Rect{0, 0, 900, 600};
    auto form = std::make_unique<ui::Node>("rack.source");
    form->layout.dir = ui::Layout::Dir::Column;
    form->layout.width = ui::SizeRule::fixed(std::min(980.f, win.w - 42));
    form->layout.height = ui::SizeRule::fixed(std::max(240.f, win.h - 54));
    form->layout.gap = 10;
    auto& head = form->emplace<ui::PanelBar>("rack.source.head", 46);
    head.emplace<ui::Heading>("rack.source.title", ui::Icon::Code,
                              title + "  ·  " + origin + "  ·  " + type)
        .layout.width = ui::SizeRule::fraction();
    auto& act = library ? head.emplace<ui::Button>("rack.source.save", "Save")
                        : head.emplace<ui::Button>("rack.source.fork", "Make editable copy");
    act.icon = library ? ui::Icon::Save : ui::Icon::Copy;
    act.primary = library;
    head.emplace<ui::Button>("rack.source.close", "Close", [this] { root().closePopup(); })
        .symbol(ui::Icon::Close);
    auto& body = form->emplace<ui::Node>("rack.source.body");
    body.layout.dir = ui::Layout::Dir::Column;
    body.layout.padding = {12, 0, 12, 12};
    body.layout.gap = 9;
    auto& code = body.emplace<ui::TextArea>("rack.source.text", json::text(*got, "source"));
    code.layout.height = ui::SizeRule::fraction();
    auto& note = body.emplace<ui::Label>(
        "rack.source.status",
        library ? "Save to compile the module and reload the racks that use it."
                : "Make an editable copy to change this " + origin + " module.",
        ui::Font::Ui, "small", "ink-quiet");
    note.layout.height = ui::SizeRule::fixed(18);
    code.onCancel = [this] { root().closePopup(); };
    if (library) {
        act.onClick = [this, name = fileStem(entry ? entry->type->path() : ""), &code, &note] {
            compile(name, code, note);
        };
        code.onSubmit = [run = act.onClick](const std::string&) { run(); };
    } else {
        act.onClick = [this, type, title] { fork(type, title); };
    }
    root().openPopup(std::move(form), {}, ui::Placement::Center);
    root().focus(&code);
}

void RackWindow::fork(const std::string& type, const std::string& title) {
    const std::string name = freeName(*catalog_, title), id = kLibraryPrefix + name;
    root().closePopup();
    if (!exec("module.fork", json::Value::object({{"type", type}, {"id", id}, {"name", name}})))
        return;
    refresh();
    showSource(id);
}

void RackWindow::compile(const std::string& name, ui::TextArea& code, ui::Label& note) {
    auto r = commands_.tryRun("module.write",
                              json::Value::object({{"name", name}, {"source", code.text()}}));
    if (!r) return note.setText(views::objectNames(app_.head(), r.error().message));
    std::vector<ui::TextArea::Mark> marks = marksOf(*r);
    if (json::flag(*r, "ok"))
        note.setText("Compiled; " + std::to_string(json::integer(*r, "reloaded")) +
                     " playing modules reloaded.");
    else if (marks.empty())
        note.setText("It does not compile.");
    else
        note.setText("Line " + std::to_string(marks.front().line) + ": " + marks.front().message);
    // The caret to the first mistake, which scrolls it into view.
    if (const auto at = marks.empty() ? std::nullopt : lineStart(code.text(), marks.front().line))
        code.setCaret(*at);
    code.setMarks(std::move(marks));
    refresh();
}

}  // namespace supple::gui
