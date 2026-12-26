// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/recordings.h"

#include <algorithm>
#include <string>

#include "supple/base/sha256.h"

namespace supple::model {

namespace {
// Recorded with others, which are known.
bool named(const MediaSource& md) {
    return !md.recording.empty() && md.recording != kRecordingUnknown;
}

// By what the files hold, so that a step that is run again finds the same name.
std::string newName(const Session& s, const std::set<Id>& media) {
    std::set<std::string> files;
    for (const Id id : media)
        if (const MediaSource* md = s.media.find(id))
            files.insert(md->hash.empty() ? md->path : md->hash);
    std::string all;
    for (const std::string& file : files) all += file + "\n";
    for (;; all += "\n") {
        std::string name = sha256Hex(all).substr(0, 16);
        if (std::ranges::none_of(s.media,
                                 [&](const auto& e) { return e.value->recording == name; }))
            return name;
    }
}
}  // namespace

std::set<Id> recordedWith(const Session& s, Id media) {
    std::set<Id> out{media};
    const MediaSource* md = s.media.find(media);
    if (!md || !named(*md)) return out;
    for (const auto& e : s.media)
        if (e.value->recording == md->recording) out.insert(e.id);
    return out;
}

bool recordedTogether(const Session& s, const std::set<Id>& media) {
    if (media.empty()) return false;
    const MediaSource* first = s.media.find(*media.begin());
    if (!first || first->recording == kRecordingUnknown) return false;
    if (first->recording.empty()) return media.size() == 1;
    return std::ranges::all_of(media, [&](Id id) {
        const MediaSource* md = s.media.find(id);
        return md && md->recording == first->recording;
    });
}

void joinRecordings(EditTxn& txn, const std::set<Id>& media) {
    const Session s = txn.preview();
    if (recordedTogether(s, media)) return;
    std::set<Id> all;
    std::string name;
    for (const Id id : media) {
        all.merge(recordedWith(s, id));
        if (const MediaSource* md = s.media.find(id); name.empty() && md && named(*md))
            name = md->recording;
    }
    if (name.empty() && all.size() > 1) name = newName(s, all);
    for (const Id id : all)
        if (const MediaSource* md = s.media.find(id); md && md->recording != name)
            txn.modify<MediaSource>(id, [&](MediaSource& m) { m.recording = name; });
}

void partRecordings(EditTxn& txn, const std::set<Id>& media) {
    const Session s = txn.preview();
    const auto alone = [&](Id id) {
        txn.modify<MediaSource>(id, [](MediaSource& md) { md.recording.clear(); });
    };
    for (const Id id : media) {
        const MediaSource* md = s.media.find(id);
        if (!md || md->recording.empty()) continue;
        std::set<Id> left = recordedWith(s, id);
        std::erase_if(left, [&](Id other) { return media.contains(other); });
        alone(id);
        if (left.size() == 1) alone(*left.begin());
    }
}

}  // namespace supple::model
