// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "supple/model/session.h"

namespace supple::model {
// checkInvariants() without the freeze state. `editValidated`: numbers and groups were checked by
// EditTxn::validateEdit.
Status checkStructure(const Session& s, bool editValidated, EditTxn::Source source);
}  // namespace supple::model
