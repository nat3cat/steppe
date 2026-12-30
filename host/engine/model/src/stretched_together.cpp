// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/stretched_together.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

#include "supple/model/audio_warp.h"
#include "supple/model/clip_window.h"
#include "supple/model/recordings.h"

namespace supple::model {

namespace {
constexpr double kSame = 1e-6;  // seconds, far less than a frame

const MediaSource* mediaOf(const Session& s, const Take& take) {
    return take.source && take.source->kind == Kind::Media ? s.media.find(*take.source) : nullptr;
}

bool before(const StretchedRun::File& a, const StretchedRun::File& b) {
    return std::tie(a.source, a.offset) < std::tie(b.source, b.offset);
}
}  // namespace

StretchedTogether::StretchedTogether(const Session& session) : session_(session) {
    std::map<std::pair<std::string_view, std::string_view>, Id> known;
    for (const auto& e : session.media) {
        const MediaSource& md = *e.value;
        if (md.recording.empty() || md.recording == kRecordingUnknown) continue;
        Recording& recording = recordings_[md.recording];
        // A file that came in twice is heard once.
        const auto path = known.try_emplace({md.recording, md.path}, e.id);
        const auto first =
            md.hash.empty() ? path : known.try_emplace({md.recording, md.hash}, path.first->second);
        if (first.first->second == e.id)
            recording.files.push_back(e.id);
        else
            same_[e.id] = first.first->second;
    }
    for (const auto& e : session.takes) {
        const auto* media = mediaOf(session, *e.value);
        if (!media || media->recording == kRecordingUnknown) continue;
        if (!media->recording.empty()) {
            recordings_[media->recording].takes.push_back(e.id);
        } else if (activeWarp(*e.value)) {
            Recording& alone = alone_[*e.value->source];
            alone.files = {*e.value->source};
            alone.takes.push_back(e.id);
        }
    }
    if (!recordings_.empty() || !alone_.empty()) owners_.emplace(session);
    for (const auto& e : session.clips)
        for (const Id id : e.value->takes) {
            const Take* take = session.takes.find(id);
            if (!take || !mediaOf(session, *take) || !activeWarp(*take)) continue;
            clipOf_.emplace(id, e.id);
            if (id == e.value->activeTake) scenes_[e.value->scene].push_back(id);
        }
}

const StretchedTogether::Recording* StretchedTogether::recordingOf(const Take& take) const {
    const auto* media = mediaOf(session_, take);
    if (!media) return nullptr;
    if (media->recording.empty()) {
        const auto found = alone_.find(*take.source);
        return found == alone_.end() || !activeWarp(take) ? nullptr : &found->second;
    }
    const auto found = recordings_.find(media->recording);
    return found == recordings_.end() ? nullptr : &found->second;
}

bool StretchedTogether::alikeInClips(Id one, Id other) const {
    const Take &a = *session_.takes.find(one), &b = *session_.takes.find(other);
    const Clip &x = *session_.clips.find(clipOf_.at(one)),
               &y = *session_.clips.find(clipOf_.at(other));
    const ClipWindow v = clipWindow(session_, x, a), w = clipWindow(session_, y, b);
    const auto same = [](double p, double q) { return std::abs(p - q) < 1e-9; };  // seconds
    return x.mode == y.mode && same(v.period, w.period) && v.looping == w.looping &&
           same(v.from, w.from) && same(v.length, w.length) &&
           v.begins.has_value() == w.begins.has_value() && sameSpeed(a, b) &&
           same(loopSeconds(session_, x, a), loopSeconds(session_, y, b)) &&
           same(a.stretchMarkers.front().itemPos, b.stretchMarkers.front().itemPos) &&
           sameShape(a.stretchMarkers, b.stretchMarkers);
}

bool StretchedTogether::alike(Id one, Id other) const {
    const Take &a = *session_.takes.find(one), &b = *session_.takes.find(other);
    if (!sameSpeed(a, b) || !(stretched(b) || activeWarp(b)) || activeWarp(a) != activeWarp(b))
        return false;
    if (!activeWarp(a)) return true;
    const auto itemOf = [&](Id take) {
        const auto owner = owners_->of(take);
        return owner ? session_.items.find(*owner) : nullptr;
    };
    const Item *x = itemOf(one), *y = itemOf(other);
    return x && y && x->loop == y->loop &&
           loopSeconds(session_, *x, a) == loopSeconds(session_, *y, b) &&
           sameShape(a.stretchMarkers, b.stretchMarkers);
}

void StretchedTogether::warped(Id asked, StretchedRun& run) const {
    const Take& own = *session_.takes.find(asked);
    const auto markerOf = [&](Id take) -> const StretchMarker& {
        return session_.takes.find(take)->stretchMarkers.front();
    };
    // The takes of each recording with this map, by where they read it. Those that follow
    // each other closely enough go together.
    std::map<const Recording*, std::vector<std::pair<double, Id>>> reading;
    std::set<Id> members{asked};
    std::vector<Id> next{asked};
    const auto add = [&](Id take) {
        if (members.insert(take).second) next.push_back(take);
    };
    while (!next.empty()) {
        const Id id = next.back();
        next.pop_back();
        const Take& take = *session_.takes.find(id);
        for (const Id with : take.warpPeers)
            if (const Take* peer = session_.takes.find(with); peer && activeWarp(*peer)) add(with);
        const Recording* recording = recordingOf(take);
        if (!recording) continue;
        const auto [found, fresh] = reading.try_emplace(recording);
        auto& places = found->second;
        if (fresh) {
            for (const Id other : recording->takes)
                if (other == asked || alike(asked, other))
                    places.emplace_back(markerOf(other).sourcePos, other);
            std::sort(places.begin(), places.end());
        }
        const auto at =
            std::lower_bound(places.begin(), places.end(), std::pair(markerOf(id).sourcePos, id));
        if (at == places.end() || at->second != id) continue;  // one before it took them all
        auto first = at, last = std::next(at);
        while (first != places.begin() && first->first - std::prev(first)->first <= kMostSlip)
            --first;
        while (last != places.end() && last->first - std::prev(last)->first <= kMostSlip) ++last;
        for (auto place = first; place != last; ++place) add(place->second);
        places.erase(first, last);
    }

    run.takes.clear();
    run.recording = !reading.empty();
    for (const Id id : members) run.takes.push_back({id});
    if (!run.recording) {
        run.from = -own.stretchMarkers.front().itemPos;
        run.files.clear();
        for (auto& heard : run.takes) {
            const Take& take = *session_.takes.find(heard.take);
            heard.file = run.files.size();
            run.files.push_back({take.source.value_or(Id{}), take.startOffset - own.startOffset});
        }
        return;
    }
    const Item* item = nullptr;
    if (const auto owner = owners_->of(asked)) item = session_.items.find(*owner);
    readFiles(asked, item ? loopSeconds(session_, *item, own) : 0, run);
}

void StretchedTogether::warpedInScene(Id asked, StretchedRun& run) const {
    const Clip& clip = *session_.clips.find(clipOf_.at(asked));
    if (const auto scene = scenes_.find(clip.scene); scene != scenes_.end())
        for (const Id other : scene->second)
            if (other != asked && alikeInClips(asked, other)) run.takes.push_back({other});
    std::sort(run.takes.begin(), run.takes.end(),
              [](const auto& a, const auto& b) { return a.take < b.take; });
    run.recording = std::any_of(run.takes.begin(), run.takes.end(), [&](const auto& heard) {
        return recordingOf(*session_.takes.find(heard.take));
    });
    readFiles(asked, loopSeconds(session_, clip, *session_.takes.find(asked)), run);
}

// The files that the takes of `run` play, with those they were warped with and the rest of their
// recordings, and where they are read while `asked` is where it is. If a loop repeats, only files
// as long as it fit.
void StretchedTogether::readFiles(Id asked, double loop, StretchedRun& run) const {
    const Take& own = *session_.takes.find(asked);
    const auto same = [](const StretchedRun::File& a, const StretchedRun::File& b) {
        return a.source == b.source && std::abs(a.offset - b.offset) < kSame;
    };
    const auto fits = [&](Id id) {
        const MediaSource* md = session_.media.find(id);
        return md && (loop == 0 || (md->sampleRate > 0 &&
                                    static_cast<double>(md->frames) / md->sampleRate == loop));
    };
    // From the first marker on, or an earlier start: so it doesn't matter to the others
    // where one of the items begins.
    std::vector<StretchedRun::File> files;
    std::map<const Recording*, StretchedRun::File> usual;  // where a recording is read
    for (const auto& heard : run.takes) {
        const Take& take = *session_.takes.find(heard.take);
        const StretchMarker& marker = take.stretchMarkers.front();
        run.from = std::min(run.from, -marker.itemPos);
        const Id source = take.source.value_or(Id{});
        const auto first = same_.find(source);
        const StretchedRun::File file{first == same_.end() ? source : first->second,
                                      marker.sourcePos - own.stretchMarkers.front().sourcePos};
        files.push_back(file);
        if (const Recording* recording = recordingOf(take)) {
            const auto [place, fresh] = usual.try_emplace(recording, file);
            if (!fresh && before(file, place->second)) place->second = file;
        }
    }
    const auto taken = files;
    for (std::size_t i = 0; run.recording && i < taken.size(); ++i)
        for (StretchedRun::File file : session_.takes.find(run.takes[i].take)->warpedWith) {
            file.offset += taken[i].offset;
            const bool has = std::any_of(files.begin(), files.end(),
                                         [&](const auto& known) { return same(known, file); });
            if (!has && fits(file.source)) files.push_back(file);
        }
    const auto warpedWith = files;
    for (const auto& [recording, place] : usual)
        for (const Id id : recording->files) {
            const bool has = std::any_of(warpedWith.begin(), warpedWith.end(),
                                         [&](const auto& file) { return file.source == id; });
            if (!has && fits(id)) files.push_back({id, place.offset});
        }
    if (run.recording) std::sort(files.begin(), files.end(), before);
    run.files.clear();
    for (const auto& file : files)
        if (std::none_of(run.files.begin(), run.files.end(),
                         [&](const auto& known) { return same(known, file); }))
            run.files.push_back(file);
    for (std::size_t i = 0; i < run.takes.size(); ++i)
        run.takes[i].file = static_cast<std::size_t>(
            std::find_if(run.files.begin(), run.files.end(),
                         [&](const auto& file) { return same(file, taken[i]); }) -
            run.files.begin());
}

StretchedRun StretchedTogether::of(Id id) const {
    StretchedRun run;
    run.takes = {{id}};
    const Take* take = session_.takes.find(id);
    if (!take || !take->source) return run;
    run.files = {{*take->source}};
    if (activeWarp(*take)) {
        clipOf_.contains(id) ? warpedInScene(id, run) : warped(id, run);
        return run;
    }
    const Recording* recording = recordingOf(*take);
    if (!recording || !stretched(*take)) return run;
    run.takes.clear();
    run.files.clear();
    run.recording = recording->files.size() > 1;
    for (const Id file : recording->files) run.files.push_back({file});
    for (const Id other : recording->takes) {
        if (other != id && !alike(id, other)) continue;
        const Id source = *session_.takes.find(other)->source;
        const auto first = same_.find(source);
        const auto file = std::lower_bound(recording->files.begin(), recording->files.end(),
                                           first == same_.end() ? source : first->second);
        run.takes.push_back({other, static_cast<std::size_t>(file - recording->files.begin())});
    }
    return run;
}

std::vector<Id> StretchedTogether::with(Id take) const {
    std::vector<Id> out;
    for (const auto& heard : of(take).takes) out.push_back(heard.take);
    return out;
}

std::vector<StretchedFile> StretchedTogether::recordedWith(Id media) const {
    const auto* source = session_.media.find(media);
    const auto found = source ? recordings_.find(source->recording) : recordings_.end();
    std::vector<StretchedFile> out;
    if (found == recordings_.end()) return {{media}};
    for (const Id file : found->second.files) out.push_back({file});
    return out;
}

std::set<Id> StretchedTogether::with(const std::set<Id>& takes) const {
    std::set<Id> out;
    for (const Id take : takes)
        if (!out.contains(take))  // else it is in a run of one before it
            for (const Id other : with(take)) out.insert(other);
    return out;
}

std::set<Id> StretchedTogether::files(const std::set<Id>& takes) const {
    std::set<Id> done, out;
    for (const Id take : takes) {
        if (const auto* t = session_.takes.find(take); t && t->source) out.insert(*t->source);
        if (done.contains(take)) continue;
        const StretchedRun run = of(take);
        for (const auto& heard : run.takes) done.insert(heard.take);
        for (const auto& file : run.files) out.insert(file.source);
    }
    return out;
}

void keepWarpedWith(EditTxn& txn, const std::set<Id>& takes, const Session* before) {
    if (before) {
        const StretchedTogether together(*before);
        for (const Id id : takes) {
            const Take* take = txn.get<Take>(id);
            if (!take || take->warpedWith.empty() || !before->takes.contains(id)) continue;
            std::set<Id> told;
            for (const Id each : together.with(id))
                if (const auto& source = before->takes.find(each)->source)
                    told.merge(recordedWith(*before, *source));
            txn.modify<Take>(id, [&](Take& t) {
                std::erase_if(t.warpedWith,
                              [&](const auto& file) { return told.contains(file.source); });
            });
        }
    }
    const Session s = txn.preview();
    const StretchedTogether together(s);
    for (const Id id : takes) {
        const Take* take = s.takes.find(id);
        const MediaSource* own = take ? mediaOf(s, *take) : nullptr;
        if (!own || own->recording == kRecordingUnknown || !activeWarp(*take)) continue;
        std::vector<StretchedFile> kept;
        for (const auto& file : together.of(id).files)
            // The rest of its own recording is found by itself, if it is read where this is.
            if (std::abs(file.offset) >= kSame ||
                !recordedTogether(s, {*take->source, file.source}))
                kept.push_back(file);
        if (kept != take->warpedWith)
            txn.modify<Take>(id, [&](Take& t) { t.warpedWith = std::move(kept); });
    }
}

}  // namespace supple::model
