// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <string>
#include <string_view>

#include "supple/base/result.h"

namespace supple::schema {

// What a document says it is, in its "schema" member: "supple.project/2.14".
struct DocumentId {
    std::string ns, type;
    int major = 0;
    int minor = 0;
};
Result<DocumentId> parseDocumentId(std::string_view text);

}  // namespace supple::schema
