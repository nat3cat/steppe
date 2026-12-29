// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_version.h"

#include <string_view>
#include <utility>

#include "supple/views/object_name.h"

namespace supple::gui {
namespace {

constexpr std::string_view kBranch = "branch:", kVersion = "version:";

// The branch or the number in a choice; "" when it is something else.
std::string_view branchIn(std::string_view choice) {
    return choice.starts_with(kBranch) ? choice.substr(kBranch.size()) : std::string_view();
}
std::optional<std::uint64_t> versionIn(const std::string& choice) {
    if (!choice.starts_with(kVersion)) return std::nullopt;
    return std::stoull(choice.substr(kVersion.size()));
}
std::string versionChoice(std::uint64_t version) {
    return std::string(kVersion) + std::to_string(version);
}

}  // namespace

RenderVersion::Outline RenderVersion::outlineOf(const model::Session& s) {
    Outline out;
    const auto entry = [&](model::Id id) { return Outline::Entry{id, views::objectName(s, id)}; };
    for (const model::Id id : s.project->masters) out.masters.push_back(entry(id));
    for (const auto& e : s.tracks) out.tracks.push_back(entry(e.id));
    for (const auto& e : s.regions) out.regions.push_back(entry(e.id));
    out.tempo = s.timeMap;
    out.lastBeat = model::lastItemBeat(s);
    out.sampleRate = s.project->sampleRate;
    return out;
}

void RenderVersion::open() {
    close();
    settle();
}

void RenderVersion::close() {
    choice_ = "current";
    wasBranch_.clear();
    played_.reset();
    own_.clear();
    chosen_.reset();
    held_.reset();
    regions_ = {};
    names_.reset();
}

void RenderVersion::choose(const std::string& choice) {
    const auto& versions = app_.versions();
    const std::string_view branch = branchIn(choice);
    const auto version = versionIn(choice);
    if (!branch.empty() && !versions.head(branch)) return;
    if (version && !versions.version(*version)) return;
    choice_ = choice;
    wasBranch_.clear();
    settle();
}

void RenderVersion::play(std::optional<std::uint64_t> version) {
    if (played_ == version) return;
    played_ = version;
    settle();
}

void RenderVersion::settle() {
    const auto& versions = app_.versions();
    head_ = app_.head().version;
    branches_ = versions.branches();
    branch_ = versions.branch();
    if (const std::string name(branchIn(choice_)); !name.empty() && !versions.head(name)) {
        // The branch is gone. Its last version is held here, so that is still in the history.
        auto own = own_.extract(choice_);
        choice_ = versionChoice(chosen_->version);
        wasBranch_ = name;
        if (own) {
            own.key() = choice_;
            own_.insert(std::move(own));
        }
    }
    if (const std::string_view branch = branchIn(choice_); !branch.empty())
        chosen_ = versions.pin(versions.headVersion(branch));
    else if (const auto version = versionIn(choice_))
        chosen_ = versions.pin(*version);
    else
        chosen_.reset();
    // The version of a capture is mostly the head, and then what is ticked is the project's.
    held_ = !played_ ? chosen_ : *played_ == head_ ? nullptr : versions.pin(*played_);
    key_ = played_ ? versionChoice(*played_) : choice_;
    if (const auto own = own_.find(key_); held_ && own != own_.end()) {
        const std::uint64_t from = std::exchange(own->second.of, held_)->version;
        if (from != held_->version)
            for (auto& [of, ticks] : own->second.ticks) ticks = translated(ticks, from);
    }
    outline_ = outlineOf(session());
}

RenderVersion::Moved RenderVersion::follow() {
    const auto& versions = app_.versions();
    const std::uint64_t head = app_.head().version;
    const std::string_view branch = branchIn(choice_);
    const bool listed = versions.branch() == branch_ && versions.branches() == branches_;
    const bool still = branch.empty() || versions.headVersion(branch) == chosen_->version;
    // Another version than the head stays as it is while the head moves, unless a capture that is
    // played may have been made on either.
    if (listed && still && (head == head_ || (held_ && !played_))) {
        head_ = head;
        return Moved::No;
    }
    const Outline before = std::move(outline_);
    settle();
    return listed && outline_ == before ? Moved::Inside : Moved::Outline;
}

std::optional<model::Id> RenderVersion::here(std::uint64_t from, model::Id id) const {
    const model::Session& s = session();
    if (from != s.version) {
        if (!names_ || names_->from != from || names_->to != s.version)
            names_ = Names{from, s.version, app_.versions().correspondence(from, s.version)};
        const auto match = names_->ids.match(id);
        if (!match) return std::nullopt;
        id = *match;
    }
    const bool there =
        id.kind == model::Kind::Region ? s.regions.contains(id) : s.tracks.contains(id);
    return there ? std::optional(id) : std::nullopt;
}

json::Value RenderVersion::translated(const json::Value& ticks, std::uint64_t from) const {
    return renamedTicks(ticks, [&](model::Id id) { return here(from, id); });
}

json::Value RenderVersion::ofHead(Ticks of) const {
    const auto member = [](const json::Value& in, const char* name) {
        const json::Value* value = in.find(name);
        return value ? *value : json::Value();
    };
    const json::Value& settings = settings_.effective();
    switch (of) {
        case Ticks::Masters:
            return member(settings, "masters");
        case Ticks::Stems:
            return member(member(settings, "stems"), "tracks");
        case Ticks::Regions:
            return regions_;
        case Ticks::Matrix:
            break;
    }
    return member(settings, "matrix");
}

json::Value RenderVersion::ticked(Ticks of) const {
    if (held_)
        if (const auto own = own_.find(key_); own != own_.end())
            if (const auto ticks = own->second.ticks.find(of); ticks != own->second.ticks.end())
                return ticks->second;
    json::Value ticks = translated(ofHead(of), app_.head().version);
    // A mix is of one master at least, so none of those ticked is the usual one. With the tracks
    // and the regions, none is none.
    if ((of == Ticks::Masters || of == Ticks::Matrix) && ticks.size() == 0) return {};
    return ticks;
}

void RenderVersion::tick(Ticks of, json::Value value) {
    if (held_) {
        Own& own = own_[key_];
        own.of = held_;
        own.ticks[of] = std::move(value);
        return;
    }
    switch (of) {
        case Ticks::Masters:
            return settings_.set("masters", std::move(value));
        case Ticks::Stems:
            return settings_.set("stems", "tracks", std::move(value));
        case Ticks::Regions:
            regions_ = std::move(value);
            return;
        case Ticks::Matrix:
            return settings_.set("matrix", std::move(value));
    }
}

void RenderVersion::rename(const views::Selection::Renamed& now) {
    settings_.rename(now);
    regions_ = renamedTicks(regions_, now);
}

}  // namespace supple::gui
