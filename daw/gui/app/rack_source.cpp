// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A module type's source in a code view: a library module's saves and compiles,
// a stock one offers an editable copy.
#include <algorithm>

#include "rack_window_internal.h"
#include "supple/base/ascii.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace rack_detail;

void RackWindow::showSource(const std::string& type) {
    auto args = json::Value::object({{"type", type}});
    auto got = exec("module.get", std::move(args));
    if (!got) return;
    const std::string origin = json::text(*got, "origin");
    const rack::Catalog::Entry* entry = catalog_ ? catalog_->find(type) : nullptr;
    const std::string title = entry ? entry->type->info().name : type;
    const bool library = origin == "library";
    // A library module's name: its file's.
    std::string name;
    if (library && entry) {
        const std::string path = entry->type->path();
        const auto slash = path.find_last_of("/\\");
        name = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (const auto dot = name.rfind('.'); dot != std::string::npos) name.resize(dot);
    }
    const ui::Rect win = root().content() ? root().content()->bounds() : ui::Rect{0, 0, 900, 600};
    auto form = std::make_unique<ui::Node>("rack.source");
    form->layout.dir = ui::Layout::Dir::Column;
    form->layout.width = ui::SizeRule::fixed(std::min(980.f, win.w - 42));
    form->layout.height = ui::SizeRule::fixed(std::max(240.f, win.h - 54));
    form->layout.gap = 10;
    auto& head = form->emplace<ui::PanelBar>("rack.source.head", 46);
    auto& label = head.emplace<ui::Heading>("rack.source.title", ui::Icon::Code,
                                            title + "  ·  " + origin + "  ·  " + type);
    label.layout.width = ui::SizeRule::fraction();
    ui::TextArea* code = nullptr;
    ui::Label* note = nullptr;
    if (library) {
        auto& save = head.emplace<ui::Button>("rack.source.save", "Save");
        save.icon = ui::Icon::Save;
        save.primary = true;
    } else
        head.emplace<ui::Button>(
                "rack.source.fork", "Make editable copy",
                [this, type, title] {
                    std::string base;
                    for (char ch : title)
                        if (const char c = ascii::lower(ch);
                            (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
                            base += c;
                    if (base.empty()) base = "module";
                    // A free library name and id: "vco", then "vco_2"...
                    std::string copy = base;
                    for (int n = 2; catalog_ && catalog_->find("com.library." + copy); ++n)
                        copy = base + "_" + std::to_string(n);
                    auto a = json::Value::object(
                        {{"type", type}, {"id", "com.library." + copy}, {"name", copy}});
                    root().closePopup();
                    auto r = exec("module.fork", std::move(a));
                    if (!r) return;
                    version_ = ~std::uint64_t{0};
                    sync();
                    showSource("com.library." + copy);
                })
            .icon = ui::Icon::Copy;
    head.emplace<ui::Button>("rack.source.close", "Close", [this] { root().closePopup(); })
        .symbol(ui::Icon::Close);
    auto& body = form->emplace<ui::Node>("rack.source.body");
    body.layout.dir = ui::Layout::Dir::Column;
    body.layout.padding = {12, 0, 12, 12};
    body.layout.gap = 9;
    code = &body.emplace<ui::TextArea>("rack.source.text", json::text(*got, "source"));
    code->layout.height = ui::SizeRule::fraction();
    note = &body.emplace<ui::Label>(
        "rack.source.status",
        library ? "Save to compile the module and reload the racks that use it."
                : "Make an editable copy to change this " + origin + " module.",
        ui::Font::Ui, "small", "ink-quiet");
    note->layout.height = ui::SizeRule::fixed(18);
    code->onCancel = [this] { root().closePopup(); };
    if (library) {
        auto compile = [this, name, code, note] {
            auto a = json::Value::object({{"name", name}, {"source", code->text()}});
            auto r = dispatcher_.execute({"module.write", std::move(a), kOrigin});
            if (!r) {
                note->setText(views::objectNames(app_.head(), r.error().message));
                return;
            }
            std::vector<ui::TextArea::Mark> marks;
            for (const auto& x : json::items(*r, "diagnostics")) {
                ui::TextArea::Mark mk;
                mk.line = static_cast<int>(json::integer(x, "line", mk.line));
                mk.column = static_cast<int>(json::integer(x, "column", mk.column));
                mk.message = json::text(x, "message");
                if (const std::string hint = json::text(x, "hint"); !hint.empty())
                    mk.message += " (" + hint + ")";
                mk.error = json::text(x, "severity") != "warning";
                marks.push_back(std::move(mk));
            }
            if (json::flag(*r, "ok"))
                note->setText("Compiled; " + std::to_string(json::integer(*r, "reloaded")) +
                              " playing modules reloaded.");
            else
                note->setText(marks.empty() ? std::string("It does not compile.")
                                            : "Line " + std::to_string(marks.front().line) + ": " +
                                                  marks.front().message);
            // The caret to the first mistake, which scrolls it into view.
            if (!marks.empty() && marks.front().line > 0) {
                const std::string& t = code->text();
                std::size_t at = 0;
                for (int line = 1; line < marks.front().line && at != std::string::npos; ++line)
                    if ((at = t.find('\n', at)) != std::string::npos) ++at;
                if (at != std::string::npos) code->setCaret(at);
            }
            code->setMarks(std::move(marks));
            version_ = ~std::uint64_t{0};
            sync();
        };
        code->onSubmit = [compile](const std::string&) { compile(); };
        if (auto* b = static_cast<ui::Button*>(head.find("rack.source.save"))) b->onClick = compile;
    }
    root().openPopup(std::move(form), {}, ui::Placement::Center);
    root().focus(code);
}

}  // namespace supple::gui
