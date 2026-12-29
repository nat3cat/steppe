// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The settings the render dialog edits: a copy of
// render.settings' answer, what of it the project owns, and the text fields as
// they are typed, with what is wrong in them. No widgets.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/views/selection.h"

namespace supple::gui {

// What is ticked, a list of tracks or regions or the matrix, by what `now` calls them. Those that
// it has none for go.
json::Value renamedTicks(const json::Value& ticks, const views::Selection::Renamed& now);

class RenderSettings {
  public:
    enum class Source { Master, Stems, Regions };

    // render.settings' answer. `preset`: a preset's values, which the project
    // takes only when they are written to it.
    void load(const json::Value& answer, bool preset);
    void written();  // to the project: unchanged from here on
    // render.settings' answer once the user's default may be another: what was taken out here stays
    // out, though that has it now.
    void usual(const json::Value& answer);
    // render.settings' answer now that the project has other settings: what was not changed here
    // goes with them. Whether anything did.
    bool follow(const json::Value& answer);
    // The tracks and regions are called otherwise now, in the project's settings too. Those that
    // `now` has none for go.
    void rename(const views::Selection::Renamed& now);
    bool changed() const;  // from what the project has
    // Every setting that will apply, and those the project owns, as
    // project.set {render} takes them.
    const json::Value& effective() const { return all_; }
    json::Value project() const;
    bool owns(const std::string& member) const { return owned_.contains(member); }
    // The user's defaults, by member, as they were last read; null without any.
    const json::Value& defaults() const { return default_; }
    // The value is the user's default, not the project's: drawn quiet.
    bool fromDefault(const std::string& member) const;
    // The rate that the project or the user's default sets; none: the project's own.
    std::optional<std::int64_t> sampleRate() const;

    // The project owns `member` from now on; null takes it out, and what the user's default has
    // for it too.
    void set(const std::string& member, json::Value value);
    // One member of an object: set("trim", "end", true). An object that is
    // left empty goes.
    void set(const std::string& object, const std::string& member, json::Value value);

    Source source() const;
    void setSource(Source source);
    const char* sourceName() const;  // "mix", "stems", "regions"
    std::string pattern() const;     // the source's file name
    void setPattern(const std::string& pattern);

    // The formats each file is written in, one of them shown (a tab each).
    std::size_t outputs() const;
    std::size_t tab() const { return tab_; }
    void show(std::size_t tab);
    void addOutput();
    void removeOutput(std::size_t tab);
    const json::Value& output(std::size_t tab) const;
    const json::Value& output() const { return output(tab_); }
    void setOutput(const std::string& member, json::Value value);

    // What typing `text` in a field does (its id, as "render.tail"); empty
    // takes the setting back to its default. True when other controls appear or
    // go with it. An unknown id does nothing.
    bool type(const std::string& id, const std::string& text, const model::Session& session);
    // The range is shown in the bars of `session` from now on: what was typed in those of another
    // stays the beat it was, and is read again if it was none.
    void retime(const model::Session& session);
    // The field's text: as typed, else `value`.
    std::string shown(const std::string& id, std::string value) const;
    bool typed(const std::string& id) const { return typed_.contains(id); }
    void forget(const std::string& id);
    // What is wrong in the first field that cannot be used: "Tail: use 0 to
    // 600 s".
    std::optional<std::string> problem() const;

  private:
    // render.settings' answer, of which the layer `owner` is the project's.
    void read(const json::Value& answer, std::string_view owner);
    void readDefault(const json::Value& answer);
    void leaveOut(const std::string& member);
    struct NumberField;
    static const NumberField* numberField(std::string_view id);
    void typeNumber(const NumberField& field, const std::string& text,
                    const model::Session& session);
    bool typePosition(const std::string& id, const std::string& text,
                      const model::Session& session);
    void typeMetadata(const std::string& id, const std::string& text);

    json::Value all_ = json::Value::object();
    json::Value from_ = json::Value::object();  // the layer each member comes from
    json::Value default_;                       // the user's
    std::set<std::string> owned_;
    json::Value saved_ = json::Value::object();  // project() as the project has it
    std::map<std::string, std::string> typed_, problems_;
    std::size_t tab_ = 0;
};

}  // namespace supple::gui
