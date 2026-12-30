// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What items meet that are each rendered alone, with one of their takes heard whether it is the
// active one or not and the item is muted or not.
#pragma once

#include <deque>
#include <map>
#include <span>

#include "project/spliced_takes.h"
#include "render/render_view.h"
#include "supple/model/session.h"
#include "supple/model/take_owner.h"

namespace supple::engine {

// Makes the item play that take, unmuted and at its own gain. Its fades stay.
void hearAlone(model::EditTxn& view, const PrintedItem& print);

class HeardAlone {
  public:
    HeardAlone(const model::Session& s, std::span<const PrintedItem> prints);
    HeardAlone(const HeardAlone&) = delete;
    HeardAlone& operator=(const HeardAlone&) = delete;
    // Of one of `prints`, with all the others as the session has them.
    const detail::SplicedTakes& spliced(const PrintedItem& print) const;

  private:
    struct View {
        View(model::Session s, const model::TakeOwners& owners);
        const model::Session session;
        const detail::SplicedTakes spliced;
    };
    const model::TakeOwners owners_;
    std::deque<View> views_;               // the session's own first
    std::map<model::Id, std::size_t> in_;  // of the items that it doesn't play like that
};

}  // namespace supple::engine
