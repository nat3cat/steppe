// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Only explicit music actions evaluate code. The edit recorded for replay
// attaches already generated material, and verifies it without loading Lua.
#include "music_publish.h"
#include "media_files.h"
#include "music_hash.h"
#include "music_rack_destination.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

#include <algorithm>
#include <cmath>

namespace supple::engine::music_code {
std::string recipeHash(const model::MusicRecipe& recipe, json::Value* encoded) {
    auto value = model::toJson(recipe);
    auto hash = sha256Text(json::writeCompact(value));
    if (encoded) *encoded = std::move(value);
    return hash;
}

namespace {
Processing processing(const model::Session& s, Id id) {
    Processing result;
    const auto& fx = s.takes.find(id)->chain;
    result.objects = fx;
    for (const auto effect : fx) {
        const auto& plugin = s.fx.find(effect)->plugin;
        result.plugins.push_back(plugin.format + ":" + plugin.id);
    }
    const auto owns = [&](Id target) {
        return target == id || std::find(fx.begin(), fx.end(), target) != fx.end();
    };
    for (const auto& lane : s.envelopes) {
        if (!owns(lane.value->target.object)) continue;
        result.objects.push_back(lane.id);
        for (const auto& drawing : s.autoItems)
            if (drawing.value->envelope == lane.id) result.objects.push_back(drawing.id);
    }
    if (!fx.empty())
        for (const auto& route : s.modulations)
            if (owns(route.value->target.object)) result.objects.push_back(route.id);
    return result;
}

auto commitSchema() {
    const auto processingSchema =
        schema::object<Processing>("music_take_processing")
            .field("objects", &Processing::objects, schema::arrayOf(model::idSchema()))
            .field("plugins", &Processing::plugins, schema::arrayOf(schema::string()))
            .build();
    return schema::object<Commit>("music_commit")
        .field("track", &Commit::track, model::idSchema())
        .field("item", &Commit::item, model::idSchema())
        .field("previous", &Commit::previous, model::idSchema())
        .field("name", &Commit::name)
        .field("position", &Commit::position, schema::number().min(0))
        .field("recipe", &Commit::recipe, model::schemaOf<model::MusicRecipe>())
        .field("audio", &Commit::audio, model::schemaOf<model::MediaSource>())
        .field("material", &Commit::material, model::schemaOf<model::MediaSource>())
        .field("midi", &Commit::midi, model::schemaOf<model::MidiSource>())
        .field("basis_hash", &Commit::basisHash, hashArg("hash of the previous MIDI"))
        .field("played_hash", &Commit::playedHash, hashArg("hash of the combined MIDI"))
        .field("offset", &Commit::offset, schema::number())
        .field("anchors", &Commit::anchors,
               schema::arrayOf(schema::number()).maxItems(model::kMaxAudioMarkers))
        .field("processing", &Commit::processing, processingSchema)
        .field("notes_only", &Commit::notesOnly)
        .defaultValue(false)
        .build();
}
Error stale() {
    return Error("music.stale", "the project or target changed during generation", "/item",
                 "check the active take and repeat the operation");
}
Error invalid() {
    return Error("music.material", "the cached performance does not match its recipe", "/recipe",
                 "restore the original generated material or make another take");
}

std::string filename(const model::MusicRecipe& recipe) {
    return "music-" + recipe.outputHash.substr(7) + ".wav";
}

// The longest generated take a recipe's profile allows, at any rate. A
// profile this build does not know gets the interactive cap (ADR-0154).
std::int64_t maxTakeFrames(const model::MusicRecipe& recipe) {
    const auto profile = music::profileNamed(recipe.profile);
    return music::budgetFor(profile.value_or(music::Profile::Interactive)).frames;
}

// Content-addressed names make regeneration idempotent. No publication may
// replace a file, including one still used by a branch or an undo step.
// Recordings keep the 12,000,000-frame cap; a generated take may have more.
Status checkAudio(EngineApp& host, const model::MediaSource& media, const std::string& hash,
                  std::int64_t maxFrames = music::kMaxFrames) {
    if (!hash.starts_with("sha256:") || hash.size() != 71) return invalid();
    const std::string name = "music-" + hash.substr(7) + ".wav";
    // A headless session without scratch storage records an absolute media
    // path. A first save elsewhere keeps that file (including branch steps).
    // A replay only reads the recorded WAV. It never copies or replaces it.
    const fs::path saved = media.path;
    const fs::path folder = saved.is_absolute() ? saved.parent_path() : host.mediaDir();
    const fs::path file = folder / name;
    if ((saved.is_absolute() ? saved.filename() != name : media.path != name) ||
        media.hash != hash || media.format != "wav" || media.channels < 1 || media.channels > 2 ||
        media.sampleRate < 8000 || media.sampleRate > 384000 || media.frames < 1 ||
        media.frames > maxFrames)
        return invalid();
    SUPPLE_TRY(detail::recoveryFileInside(folder, file));
    std::error_code ec;
    if (fs::file_size(file, ec) > static_cast<std::uintmax_t>(maxFrames) * 8 + 4096 || ec)
        return invalid();
    auto info = audio::inspect(file);
    if (!info || info->container != audio::Container::Wav || info->truncated ||
        info->sampleRate != media.sampleRate || info->channels != media.channels ||
        info->frames != media.frames)
        return invalid();
    auto verified = sha256File(file);
    if (!verified) return verified.error();
    if (*verified != media.hash) return invalid();
    return {};
}

Result<json::Value> attach(const Commit& result, cmd::Context& ctx) {
    auto& host = app(ctx);
    const auto s = host.view();
    if (result.audio) {
        if (result.audio->channels != 2 || result.audio->sampleRate != s.project->sampleRate)
            return invalid();
        SUPPLE_TRY(checkAudio(host, *result.audio, result.recipe.outputHash,
                              maxTakeFrames(result.recipe)));
    }
    auto& txn = host.txn();
    if (result.material) {
        const auto& binding = result.recipe.input;
        if (result.notesOnly || !binding || binding->firstFrame != 0 ||
            binding->frames != result.material->frames)
            return invalid();
        SUPPLE_TRY(checkAudio(host, *result.material, binding->hash));
        // This source has no item of its own. Only the take's input uses
        // it. Record the allocation so branch replay does the same work.
        (void)txn.create(*result.material);
    }
    auto placed = putTake(s, txn, result);
    if (!placed) return placed.error();
    const auto item = *placed;
    const auto tk = *txn.get<model::Item>(item)->activeTake;
    const auto source = *txn.get<model::Take>(tk)->source;
    const auto* oldItem = s.items.find(item);
    return json::Value::object(
        {{"item", item.str()},
         {"take", tk.str()},
         {"source", source.str()},
         {"position", oldItem ? model::itemSpan(s, *oldItem).startBeat : result.position},
         {"length", oldItem ? model::itemLengthBeats(s, *oldItem) : result.recipe.length},
         {"kind", result.audio ? "audio" : "midi"}});
}
}  // namespace

std::size_t publicationMemory(std::int64_t frames) {
    // Float32 stereo WAV: 8 bytes a frame, and a header well under 4096.
    const auto file = static_cast<std::size_t>(std::max<std::int64_t>(frames, 0)) * 8 + 4096;
    return 4 * file;
}
// The longest Extended take, published alone after its evaluation's whole
// share, fits the pool, so music.busy is the only pool refusal of a write.
static_assert(4 * (static_cast<std::size_t>(music::kExtendedBudget.frames) * 8 + 4096) +
                  music::kExtendedBudget.heapBytes + music::kExtendedBudget.bufferBytes <=
              music::kProfilePoolBytes);

void Request::rememberControls(model::MusicRecipe& result, const music::Score& score) const {
    for (const auto& ctl : score.controls) {
        const auto saved = adjustments.find(ctl.name);
        const bool retained =
            ctl.initial == ctl.value && saved != adjustments.end() && saved->second == ctl.value;
        result.controls.push_back(
            {ctl.name, ctl.initial, ctl.minimum, ctl.maximum, ctl.value, ctl.signal, retained});
    }
}

Result<Performance> stageTake(const Request& work, const music::Program& program,
                              const std::function<bool()>& cancelled) {
    Performance output;
    auto& edit = output.edit;
    const auto& score = program.score();
    if (work.track) edit.track = *work.track;
    edit.item = work.item;
    edit.previous = work.previous;
    if (work.previous) {
        const auto& previous = *work.snapshot.takes.find(*work.previous);
        edit.processing = processing(work.snapshot, *work.previous);
        if (!edit.processing->objects.empty() &&
            (previous.source->kind == model::Kind::Midi) != score.midi.has_value())
            return Error("music.kind",
                         "changing output type would leave the take's processing behind", "/source",
                         "keep the same output or write a new item");
        if (const auto* source = work.snapshot.midi.find(*previous.source))
            edit.basisHash = midiHash(*source);
    }
    edit.name = work.name;
    if (edit.name.empty())
        edit.name = score.instruments.size() == 1 ? score.instruments.front() : "Music";
    edit.position = work.position;
    edit.recipe = work.recipe;
    work.rememberControls(edit.recipe, score);
    if (score.midi) {
        edit.midi = model::MidiSource{*score.midi, false};
        edit.recipe.outputHash = midiHash(*edit.midi);
        if (score.edits && *score.midi != score.edits->generated) {
            edit.playedHash = edit.recipe.outputHash;
            edit.midi->musicBase = score.edits->generated;
            edit.recipe.outputHash = midiHash(score.edits->generated);
        }
        return output;
    }
    SUPPLE_TRY(rememberTempo(edit.recipe, *work.snapshot.timeMap, work.position));
    if (work.playback && work.playback->source->kind == model::Kind::Media) {
        edit.offset = work.playback->startOffset;
        if (!work.playback->stretchMarkers.empty()) {
            auto& anchors = edit.anchors.emplace();
            for (const auto& m : work.playback->stretchMarkers) anchors.push_back(m.sourcePos);
        }
    }
    // A larger profile keeps the render's pool share through encoding and
    // publication, sized for the encoding peak (music-profiles.md).
    auto sound = music::render(program, cancelled, publicationMemory(score.frames), output.hold);
    if (!sound) return sound.error();
    const auto stop = [&]() -> Status {
        if (cancelled && cancelled())
            return Error("job.cancelled", "music generation cancelled", {}, "retry when ready");
        return {};
    };
    SUPPLE_TRY(stop());
    auto encoded = audio::encodeWav(*sound);
    if (!encoded) return encoded.error();
    SUPPLE_TRY(stop());
    edit.recipe.outputHash = sha256Text(*encoded);
    SUPPLE_TRY(stop());
    // Free what is not kept before narrowing the share to what is, so the
    // pool never counts less than the memory still in use.
    if (work.mix) {
        encoded->clear();
        encoded->shrink_to_fit();
        output.hold.keep(sound->frames() * sound->channels.size() * sizeof(float));
        output.samples = std::make_shared<const audio::AudioData>(std::move(*sound));
    } else {
        *sound = {};
        output.wav = std::make_shared<const std::vector<std::uint8_t>>(std::move(*encoded));
        output.hold.keep(output.bytes().size());
    }
    edit.audio = model::MediaSource{
        filename(edit.recipe), edit.recipe.outputHash, "wav", score.sampleRate, 2, score.frames};
    return output;
}

Result<Id> putTake(const model::Session& s, model::EditTxn& tx, const Commit& result) {
    // Replay can combine an independent move or detach with this new take.
    // The strict snapshot check belongs to the action, before publication.
    const auto* oldItem = result.item ? s.items.find(*result.item) : nullptr;
    if (result.item.has_value() != result.previous.has_value() ||
        (result.item && (!oldItem || std::find(oldItem->takes.begin(), oldItem->takes.end(),
                                               *result.previous) == oldItem->takes.end())))
        return invalid();
    SUPPLE_TRY(destination(s, oldItem ? oldItem->track : result.track, {}, {}));
    if (oldItem) SUPPLE_TRY(checkUnlocked(s, *result.item));
    SUPPLE_TRY(model::checkedBeat(s, result.position, "/position"));
    SUPPLE_TRY(model::checkedBeat(s, result.position + result.recipe.length, "/length"));
    if (result.audio.has_value() == result.midi.has_value()) return invalid();
    if ((result.processing || result.basisHash) && !result.previous) return invalid();
    if (result.playedHash && (!result.basisHash || !result.midi || !result.midi->musicBase))
        return invalid();
    model::Take take;
    if (result.previous) {
        const auto* previous = s.takes.find(*result.previous);
        if (!previous || !previous->source) return invalid();
        if (result.basisHash) {
            // Updating a take changes the item. A piano-roll edit on
            // another branch may only have changed its MIDI source.
            const auto* heard = s.midi.find(*previous->source);
            if (!heard || midiHash(*heard) != *result.basisHash)
                return Error("music.stale", "the previous MIDI performance has changed", "/item",
                             "compare the two performances before choosing the active take");
        }
        if (result.processing && processing(s, *result.previous) != *result.processing)
            return Error("music.stale", "the take's effects or envelopes have changed", "/item",
                         "check the active take's processing before revising it");
        if ((previous->source->kind == model::Kind::Media) == result.audio.has_value()) {
            // Preserve how the source is read. The private processing
            // chain is cloned below. Analysis and warp peers belong to
            // this particular recording.
            take = *previous;
            take.chain.clear();
            take.transients.reset();
            take.warpPeers.clear();
            if (result.audio) {
                if (result.offset) take.startOffset = *result.offset;
                if (result.anchors) {
                    if (result.anchors->size() != take.stretchMarkers.size()) return stale();
                    for (size_t i = 0; i < result.anchors->size(); ++i)
                        take.stretchMarkers[i].sourcePos = (*result.anchors)[i];
                }
            }
        } else if (result.processing && !result.processing->objects.empty())
            return invalid();
        else if (previous->startOffset != 0 || !previous->stretchMarkers.empty())
            return Error("music.kind", "a trimmed or warped take cannot change source type",
                         "/source", "write a new item when switching between audio and MIDI");
    }
    take.name = result.name;
    if (result.notesOnly && (result.item || !result.midi)) return invalid();
    if (!result.notesOnly) take.music = result.recipe;
    if (result.audio) {
        take.source = tx.create(*result.audio);
    } else {
        const auto& midi = *result.midi;
        if (midi.pooled || midi.sequence.ppq != 960) return invalid();
        if (midi.musicBase) {
            if (!result.playedHash || midiHash(midi) != *result.playedHash ||
                *result.playedHash == result.recipe.outputHash ||
                !originalMidi(midi, result.recipe, *result.playedHash))
                return invalid();
        } else if (midi.sequence.notes.empty() ||
                   midi.sequence.length != std::llround(result.recipe.length * 960) ||
                   midiHash(midi) != result.recipe.outputHash)
            return invalid();
        take.source = tx.create(midi);
    }
    Id tk;
    const bool clone = result.processing && !result.processing->objects.empty();
    if (clone) {
        auto copy = copyTake(s, tx, *result.previous, std::move(take));
        if (!copy) return copy.error();
        tk = *copy;
    } else {
        tk = tx.create(std::move(take));
    }
    Id item;
    if (result.item) {
        item = *result.item;
        tx.modify<model::Item>(item, [&](model::Item& edited) {
            edited.takes.push_back(tk);
            edited.activeTake = tk;
        });
    } else {
        model::Item created;
        created.track = result.track;
        model::placeItem(s, created, result.position, result.recipe.length);
        created.takes = {tk};
        created.activeTake = tk;
        item = tx.create(std::move(created));
    }
    if (clone) {
        const auto dropped = settleCopiedRoutes(tx, false);
        if (!dropped.empty())
            return Error("music.processing", "the new take cannot keep its modulation", "/item",
                         dropped.front().message);
    }
    return item;
}

Status destination(const model::Session& s, Id track, std::optional<Id> item,
                   std::optional<Id> previous) {
    const auto* target = s.tracks.find(track);
    if (!target || target->type != model::StripType::Channel)
        return Error("music.track", "a music item needs a channel", "/track",
                     "choose a channel from track.list");
    if (auto owner = model::frozenOwner(s, track)) return model::frozenError(s, *owner, "/track");
    if (item.has_value() != previous.has_value()) return stale();
    if (item) {
        const auto* it = s.items.find(*item);
        if (!it || it->track != track || it->activeTake != previous) return stale();
        SUPPLE_TRY(checkUnlocked(s, *item));
        const auto* old = s.takes.find(*previous);
        if (!old || !old->music) return stale();
    }
    return {};
}

Status current(EngineApp& host, const Request& work) {
    const auto now = host.view();
    const auto& old = work.snapshot;
    // Views have stable identity across edits to unrelated tracks, mixer
    // changes, and other music jobs that finish on the same branch.
    if (!checkRenderTarget(host, work.target) || now.timeMap != old.timeMap ||
        now.contextView != old.contextView || now.project->sampleRate != old.project->sampleRate ||
        host.mediaDir() != work.mediaDir || host.projectDir() != work.projectDir ||
        !inputCurrent(work, now) || !partCurrent(work, now))
        return stale();
    if (work.installed) {
        const auto& original = *work.installed;
        const auto changed = [] {
            return Error("music.stale", "the instrument changed during generation", "/fx",
                         "read the current sound with music.check before trying again");
        };
        auto currentVoice = captureInstrument(host, original.fx);
        if (!currentVoice || currentVoice->hash != original.hash ||
            currentVoice->library != original.library)
            return changed();
    }
    if (work.item) {
        const auto* before = old.items.find(*work.item);
        const auto* after = now.items.find(*work.item);
        if (!after || after->track != before->track || after->activeTake != work.previous ||
            after->loop != before->loop ||
            now.takes.find(*work.previous) != old.takes.find(*work.previous))
            return stale();
        const auto source = old.takes.find(*work.previous)->source;
        if (source && now.midi.find(*source) != old.midi.find(*source)) return stale();
        const auto a = model::itemSpan(old, *before), b = model::itemSpan(now, *after);
        if (a.startSec != b.startSec || a.endSec != b.endSec) return stale();
    }
    return {};
}

Result<std::vector<TakeState>> takeStates(EngineApp& host, const model::Session& s, Id take) {
    std::vector<TakeState> states;
    const auto& chain = s.takes.find(take)->chain;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const auto id = chain[i];
        const auto& fx = *s.fx.find(id);
        const auto* base = host.head().fx.find(id);
        if (!base || fx.state != base->state || fx.plugin != base->plugin) continue;
        auto saved = host.instances().currentState(id, fx);
        if (!saved) return saved.error();
        if (!*saved) continue;
        auto hash = sha256Text((*saved)->data);
        if (fx.state != hash) states.push_back({i, std::move(hash), std::move(*saved)});
    }
    return states;
}

PendingMedia::~PendingMedia() {
    std::error_code ignored;
    for (const auto& file : files) fs::remove(file, ignored);
}

Result<json::Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                            const Request& work, Commit result, std::span<const std::uint8_t> bytes,
                            PendingMedia* group) {
    SUPPLE_TRY(current(host, work));
    SUPPLE_TRY(rackCurrent(host.view(), work));
    if (!work.newTrack)
        SUPPLE_TRY(destination(host.view(), result.track, result.item, result.previous));
    const bool sampling = work.recording != nullptr;
    if ((result.audio || sampling) && !work.projectDir.empty())
        SUPPLE_TRY(host.replayMayWriteMedia());
    PendingMedia local;
    auto& created = group ? group->files : local.files;
    auto store = [&](model::MediaSource& media, std::span<const std::uint8_t> payload) -> Status {
        const auto file = work.mediaDir / media.path;
        if (work.projectDir.empty()) media.path = file.string();
        auto written = writeFileNew(file, payload);
        if (written)
            created.push_back(file);
        else if (written.error().code != "file.exists")
            return written.error();
        return {};
    };
    auto record = [&]() -> Result<json::Value> {
        if (result.audio) SUPPLE_TRY(store(*result.audio, bytes));
        if (sampling) {
            auto material = work.recording->media;
            SUPPLE_TRY(store(material, work.recording->wav));
            // Reuse an already imported copy when available. A recording
            // with the same hash outside the project may disappear later.
            bool known = result.audio && result.audio->hash == material.hash;
            const auto now = host.view();
            for (const auto& source : now.media) {
                if (source.value->hash == material.hash && source.value->path == material.path) {
                    known = true;
                    break;
                }
            }
            if (!known)
                result.material = std::move(material);
            else
                SUPPLE_TRY(checkAudio(host, material, material.hash));
        }
        if (!result.previous) return commit(bus, origin, result);
        const auto states = takeStates(host, host.view(), *result.previous);
        if (!states) return states.error();
        if (states->empty()) return commit(bus, origin, result);
        // Apply the live bytes only to the copies. Record ordinary state
        // captures so replay never needs to ask the original plug-in.
        return bus.transact("Revise music take", origin, [&]() -> Result<json::Value> {
            auto made = commit(bus, origin, result);
            if (!made) return made.error();
            const auto id = *Id::parse((*made)["take"].asString());
            const auto chain = host.txn().get<model::Take>(id)->chain;
            for (const auto& state : *states) {
                if (state.index >= chain.size()) return stale();
                host.txn().putBlob(state.hash, state.blob);
                auto args =
                    json::Value::object({{"fx", chain[state.index].str()}, {"state", state.hash}});
                auto captured = bus.execute({"fx.state.capture", std::move(args), origin});
                if (!captured) return captured.error();
            }
            return made;
        });
    };
    std::optional<Id> route;
    auto create = [&]() -> Result<json::Value> {
        auto track =
            bus.execute({"track.add", json::Value::object({{"name", result.name}}), origin});
        if (!track) return track.error();
        result.track = *Id::parse((*track)["track"].asString());
        if (work.rack) {
            auto wired = wireRack(bus, origin, *work.rack, result.track);
            if (!wired) return wired.error();
            route = *wired;
        }
        auto added = record();
        if (added) (*added)["track"] = result.track.str();
        return added;
    };
    auto published = work.newTrack
                         ? bus.transact(work.rack ? "Write notes for rack" : "Create music track",
                                        origin, create)
                         : record();
    if (published) local.files.clear();
    if (published && work.rack) {
        (*published)["track"] = result.track.str();
        (*published)["rack"] = describeRack(*work.rack, route);
    }
    return published;
}

Result<json::Value> commit(cmd::Dispatcher& bus, const cmd::Origin& origin, const Commit& result) {
    return bus.execute({"music.commit", commitSchema().encode(result), origin});
}

void registerCommit(cmd::Registry& registry) {
    Command<Commit, json::Value> command("music.commit", Kind::Edit, cmd::Exposure::Internal);
    command.summary = "Attach a rendered music take without evaluating its source.";
    command.args = commitSchema();
    command.run = attach;
    addChecked(registry, std::move(command));
}
}  // namespace supple::engine::music_code
