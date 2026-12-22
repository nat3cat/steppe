// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/model/session.h"
#include "supple/rack/schedule.h"

namespace supple::engine {
struct EngineTestAccess;
}  // namespace supple::engine

namespace supple::engine::detail {

// Module instances by module id, kept while the module's type, its code and
// the rate stay; replaced ones live until every plan that may use them is
// gone (setGeneration, prune), as InstancePool's plug-ins. Main thread.
class RackPool {
    friend struct ::supple::engine::EngineTestAccess;  // read-only test probes

  public:
    RackPool();
    ~RackPool();
    void setCatalog(std::shared_ptr<const rack::Catalog> catalog);
    const std::shared_ptr<const rack::Catalog>& catalog() const { return catalog_; }
    struct NotesInput {
        model::Id source;
        std::optional<std::string> device, sourceDevice;
        int fromChannel = 0, toChannel = 0;
        bool monitoring = false, tapeAuto = false;
        bool operator==(const NotesInput&) const = default;
    };
    // The instance for `id` of `type` (null: the catalog does not know the
    // type), its knobs set from the module's params.
    rack::Instance* get(model::Id id, const model::RackModule& module,
                        const rack::Instance::Setup& setup,
                        const std::optional<NotesInput>& notesInput = {});
    rack::Instance* find(model::Id id) const;
    // Bumped whenever a Notes module's live input changes (0: never).
    std::uint64_t liveGeneration(model::Id id) const;
    void setGeneration(std::uint64_t generation) { generation_ = generation; }
    void prune(const model::Session& session, std::uint64_t liveGeneration = UINT64_MAX);
    // Knob values from the session's modules into their instances (a knob
    // edit needs no compile). Main thread.
    void applyParams(const model::Session& session);
    std::size_t size() const { return modules_.size(); }

  private:
    struct Entry {
        std::unique_ptr<rack::Instance> instance;
        std::string type;
        std::uint64_t code = 0;  // the catalog entry's generation
        double rate = 0;
        int seed = 0;
        std::optional<NotesInput> notesInput;
        std::uint64_t liveGeneration = 0;
    };
    std::shared_ptr<const rack::Catalog> catalog_;
    std::map<model::Id, Entry> modules_;
    std::vector<std::pair<std::uint64_t, std::unique_ptr<rack::Instance>>> retired_;
    std::uint64_t generation_ = 0;
};

}  // namespace supple::engine::detail
