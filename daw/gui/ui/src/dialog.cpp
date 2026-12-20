// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "supple/ui/dialog.h"

#include <algorithm>
#include <utility>

namespace supple::ui {

Dialog::Dialog(std::string key, Icon icon, std::string title, float width, std::string titleId)
    : Node(key), width_(width) {
    layout.dir = Layout::Dir::Column;
    layout.width = SizeRule::fixed(width_);
    layout.height = SizeRule::content();
    header_ = &emplace<PanelBar>(key + ".header", 46);
    header_->layout.padding = Insets::xy(16, 6);
    header_
        ->emplace<Heading>(titleId.empty() ? key + ".title" : std::move(titleId), icon,
                           std::move(title))
        .layout.width = SizeRule::fraction();
    scroll_ = &emplace<ScrollView>(key + ".scroll");
    scroll_->layout.height = SizeRule::fraction();
    body().layout.gap = 6;
    body().layout.padding = {18, 12, 10, 14};
}

Node& Dialog::actions() {
    if (!actions_) {
        actions_ = &emplace<PanelBar>(id() + ".actions", 46);
        actions_->layout.padding = Insets::xy(16, 8);
    }
    return *actions_;
}

Button& Dialog::addClose(std::function<void()> close) {
    return header_->emplace<Button>(id() + ".close", "Close", std::move(close)).symbol(Icon::Close);
}

Button& Dialog::confirm(const std::string& prefix, std::function<void()> cancel,
                        std::string buttonId, std::string label, std::function<void()> apply,
                        Icon icon) {
    auto& bar = actions();
    bar.emplace<Node>(prefix + ".space").layout.width = SizeRule::fraction();
    bar.emplace<Button>(prefix + ".cancel", "Cancel", std::move(cancel)).quiet = true;
    auto& accept = bar.emplace<Button>(std::move(buttonId), std::move(label), std::move(apply));
    accept.primary = true;
    accept.icon = icon;
    return accept;
}

Size Dialog::measure(const Canvas& c, Size available) {
    const float width = std::min(width_, available.w);
    const float outer =
        header_->layout.height.value + (actions_ ? actions_->layout.height.value : 0.f);
    const float content = scroll_->measure(c, {width, std::max(0.f, available.h - outer)}).h;
    return {width, outer + (bodyLimit > 0 ? std::min(bodyLimit, content) : content)};
}

}  // namespace supple::ui
