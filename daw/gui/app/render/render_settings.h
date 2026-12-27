// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The settings the render dialog edits: a copy of
// render.settings' answer, what of it the project owns, and the text fields as
// they are typed, with what is wrong in them. No widgets.
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "supple/json/value.h"
#include "supple/model/session.h"
#include "supple/views/selection.h"

namespace supple::gui {

class RenderSettings {
  public:
    enum class Source { Master, Stems, Regions };

    // render.settings' answer. `preset`: a preset's values, which the project
    // takes only when they are written to it.
    void load(const json::Value& answer, bool preset);
    void written();  // to the project: unchanged from here on
    // The tracks and regions are called otherwise now, in the project's settings too. Those that
    // `now` has none for go.
    void rename(const views::Selection::Renamed& now);
    bool changed() const;  // from what the project has
    // Every setting that will apply, and those the project owns, as
    // project.set {render} takes them.
    const json::Value& effective() const { return all_; }
    json::Value project() const;
    bool owns(const std::string& member) const { return owned_.contains(member); }
    // The value is the user's default, not the project's: drawn quiet.
    bool fromDefault(const std::string& member) const;

    // The project owns `member` from now on; null takes it out.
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
    // The field's text: as typed, else `value`.
    std::string shown(const std::string& id, std::string value) const;
    bool typed(const std::string& id) const { return typed_.contains(id); }
    void forget(const std::string& id);
    // What is wrong in the first field that cannot be used: "Tail: use 0 to
    // 600 s".
    std::optional<std::string> problem() const;

  private:
    struct NumberField;
    static const NumberField* numberField(std::string_view id);
    void typeNumber(const NumberField& field, const std::string& text,
                    const model::Session& session);
    bool typePosition(const std::string& id, const std::string& text,
                      const model::Session& session);
    void typeMetadata(const std::string& id, const std::string& text);

    json::Value all_ = json::Value::object();
    json::Value from_ = json::Value::object();  // the layer each member comes from
    std::set<std::string> owned_;
    json::Value saved_ = json::Value::object();  // all_ and owned_ as the project has them
    std::set<std::string> savedOwned_;
    std::map<std::string, std::string> typed_, problems_;
    std::size_t tab_ = 0;
};

}  // namespace supple::gui
