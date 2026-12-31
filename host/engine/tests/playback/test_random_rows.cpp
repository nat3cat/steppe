// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Random rows of audio items and launched audio clips: files of any rate at any speed, looped,
// warped, split, faded, under a tempo that changes and a master playrate. However they come to be
// heard, played live, rendered whole or from the middle, from audio that was prepared before an
// edit, committed from a performance or printed, it is the same, and so is all beside what is
// printed. What fails is made as simple as it can be and written out.
//
// SUPPLE_RANDOM_ROWS=<seed>:<count> runs these, and SUPPLE_RANDOM_ROWS=<seed> one.
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <cstdlib>
#include <functional>
#include <random>
#include <set>

#include "disk/slow_disk.h"
#include "launcher/clip_player_support.h"
#include "supple/model/clip_window.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

struct File {
    double rate, seconds;
};
const std::vector<File> kFiles = {{48000, .25},  {44100, .25}, {96000, .2},    {22050, .3},
                                  {44100, .013}, {48000, .02}, {44100, .5001}, {48000, .4},
                                  {48000, .8},   {44100, .75}, {96000, .7}};
constexpr int kLongFiles = 3;  // the last ones, which are long enough to be stretched as one
constexpr int kMostMics = 3;   // each of the files is what one microphone heard of its recording
double rateOf(int file, int mic) { return mic == 2 ? 44100 : kFiles[std::size_t(file)].rate; }
double secondsOf(int file, int mic) {  // (one goes on for longer than its recording's others)
    return kFiles[std::size_t(file)].seconds + (mic == 1 && file == 9 ? .05 : 0);
}

struct Sound {
    int file = 0;
    double speed = 1;
    bool keep = false, loop = false;
    double offset = 0;  // seconds of the file
    double fadeIn = 0, fadeOut = 0;
    double warp = 0;  // by its markers the first .4 of the file last that much longer
    double pass() const { return kFiles[std::size_t(file)].seconds / speed * (1 + .4 * warp); }
};
struct Row {
    Sound sound{};
    double gap = 0;     // after the one before, in beats
    double length = 1;  // beats
    bool mute = false;
    std::vector<double> splits{};  // parts of the length, on one track after the other
    int missing = 0;               // the microphones, as bits, that nothing is left of here
};
struct Launched {
    Sound sound{};
    double length = .25;                // seconds
    double loopFrom = 0, loopFor = .1;  // the same
    bool once = false;
};
struct Launch {
    std::int64_t after = 24000;  // frames of the song, from the one before
    int what = 0;                // a clip, or -1: stop, -2: the arrangement
};
struct Song {
    std::vector<Row> rows{};
    std::vector<Launched> clips{};
    std::vector<Launch> launches{};
    double bpm = 120, then = 0, thenAt = 1;  // `then`: from beat `thenAt` on, or 0
    double master = 1;
    bool keep = false;  // the master playrate's pitch
    std::uint32_t block = 128;
    bool ahead = false;  // which executor
    int chosen = 0, way = 0;
    double part = .3;
    double rate = 48000;    // the project's
    double device = 48000;  // and that of what plays it
    int mics = 1;           // each on a track of its own
    int hears = 0;          // and which of them is listened to
};

std::string written(const Song& s) {
    std::ostringstream out;
    out.precision(17);
    const auto sound = [&](const Sound& x) {
        const File& f = kFiles[std::size_t(x.file)];
        out << "file " << x.file << " (" << f.rate << " Hz, " << f.seconds << " s) speed "
            << x.speed << (x.keep ? " keeps the pitch" : "") << (x.loop ? " loops" : "")
            << " offset " << x.offset << " fades " << x.fadeIn << "/" << x.fadeOut;
        if (x.warp != 0) out << " warp " << x.warp;
    };
    out << s.rate << " Hz, played at " << s.device << " Hz, bpm " << s.bpm;
    if (s.then > 0) out << ", " << s.then << " from beat " << s.thenAt;
    out << "; master " << s.master << (s.keep ? " keeps the pitch" : "") << "; block " << s.block
        << (s.ahead ? " ahead" : " in the callback") << "; chosen " << s.chosen << " way " << s.way
        << " part " << s.part;
    if (s.mics > 1) out << "; " << s.mics << " microphones, heard " << s.hears;
    for (const Row& r : s.rows) {
        out << "\n  item: gap " << r.gap << " length " << r.length << (r.mute ? " muted " : " ");
        sound(r.sound);
        for (const double at : r.splits) out << " split " << at;
        if (r.missing) out << " missing " << r.missing;
    }
    for (const Launched& c : s.clips) {
        out << "\n  clip: length " << c.length << (c.once ? " once" : "") << " window "
            << c.loopFrom << "+" << c.loopFor << " ";
        sound(c.sound);
    }
    for (const Launch& l : s.launches) out << "\n  after " << l.after << ": " << l.what;
    return out.str();
}

// ---- What is random ----

struct Dice {
    std::mt19937_64 engine;
    double real(double from, double to) {
        return from + (to - from) * (double(engine() >> 11) / double(1ULL << 53));
    }
    int below(int n) { return int(engine() % std::uint64_t(n)); }
    bool one(int in) { return below(in) == 0; }
    template <class T>
    T of(std::initializer_list<T> list) {
        return std::data(list)[below(int(list.size()))];
    }
};

// How long a switch from one clip to another fades, in frames.
std::int64_t fadeAt(double rate) {
    return time::samplesAt(engine::detail::kLaunchFadeSeconds, rate);
}

Sound soundOf(Dice& d, bool fades) {
    Sound s;
    s.file = d.below(int(kFiles.size()) - kLongFiles);
    s.speed = d.of({1., 1., 1., .8, 1.25, .5, 2., 1.37, .7, 1.6, .918, 1.0002});
    s.keep = d.one(3);
    s.loop = d.one(2);
    const double all = kFiles[std::size_t(s.file)].seconds;
    s.offset = d.one(2) ? 0 : d.one(3) ? all / 2 : d.real(0, all * .9);
    if (fades && d.one(3)) s.fadeIn = d.of({.001, .01, .03});
    if (fades && d.one(3)) s.fadeOut = d.of({.001, .01, .03});
    return s;
}

Song songOf(std::uint64_t seed) {
    Dice d{std::mt19937_64(seed)};
    Song s;
    s.bpm = d.of({120., 120., 97., 93.5, 133.7});
    if (d.one(4)) {
        s.then = d.of({60., 90., 151.3});
        s.thenAt = d.of({1., 1.5, .77});
    }
    s.master = d.of({1., 1., 1., .75, 1.25, 1.3});
    s.keep = d.one(3);
    s.block = d.of({64U, 128U, 480U, 512U});
    s.ahead = d.one(2);
    s.chosen = d.below(100);
    s.way = d.below(100);
    s.part = d.real(.05, .9);
    const int rows = d.below(5);
    for (int i = 0; i < rows; ++i) {
        Row r;
        // Often it goes on with the audio of the last one.
        r.sound = i > 0 && !d.one(3) ? s.rows.back().sound : soundOf(d, true);
        if (i > 0 && d.one(3)) r.sound.fadeIn = r.sound.fadeOut = 0;
        r.gap = i > 0 && !d.one(4) ? 0 : d.of({0., .25, .1});
        const double beats = r.sound.pass() * s.bpm / 60;
        r.length = d.one(2)   ? beats * d.of({1, 1, 2, 3})
                   : d.one(2) ? d.of({.25, .5, 1., 1.5})
                              : d.real(.02, 1.6);
        r.length = std::clamp(r.length, .02, 2.);
        r.mute = d.one(12);
        while (d.one(3)) r.splits.push_back(d.real(.02, .98));
        s.rows.push_back(r);
    }
    const int clips = rows == 0 ? 1 + d.below(2) : d.below(3);
    for (int i = 0; i < clips; ++i) {
        Launched c;
        c.sound = soundOf(d, true);
        c.length = d.one(2) ? c.sound.pass() * d.of({1., 1., 2., 1.5}) : d.real(.02, .5);
        c.length = std::clamp(c.length, .02, .6);
        c.once = d.one(4);
        if (!d.one(4)) {
            c.loopFor = c.sound.pass();
        } else {
            c.loopFrom = d.real(0, c.sound.pass() * .5);
            c.loopFor = d.real(.005, c.sound.pass() * .5);
        }
        s.clips.push_back(c);
    }
    s.rate = d.of({48000., 44100., 96000., 88200., 32000.});
    s.device = d.one(2) ? s.rate : d.of({48000., 44100., 96000., 32000.});
    std::int64_t at = 0;
    while (clips > 0 && s.launches.size() < 5 && (s.launches.empty() || !d.one(4))) {
        Launch l;
        l.what = d.one(3) ? d.of({-1, -2}) : d.below(clips);
        const int last = s.launches.empty() ? -1 : s.launches.back().what;
        if (!s.launches.empty() && d.one(4)) {  // before the last one is over
            l.after = 1 + d.below(400);
        } else if (last >= 0 && !d.one(3)) {  // near the end of one of its periods
            const auto period = time::samplesAt(s.clips[std::size_t(last)].length, s.rate);
            l.after = period * (1 + d.below(3)) + (d.one(3) ? 0 : d.below(1400) - 900);
        } else {
            l.after = d.one(2) ? 12000 : d.below(24000);
        }
        l.after = std::max<std::int64_t>(l.after, s.launches.empty() ? fadeAt(s.rate) : 1);
        at += l.after;
        if (at > 90000) break;
        s.launches.push_back(l);
    }
    // Often one is as long as what is left of its file and a part of a frame, as a file is that was
    // cut to the grid.
    const auto lasting = [&](const Sound& x) {
        const File& f = kFiles[std::size_t(x.file)];
        return (f.seconds - x.offset + d.real(-1.2, 1.2) / f.rate) / x.speed;
    };
    if (d.one(3)) {
        for (Row& r : s.rows)
            if (!d.one(3)) r.length = std::clamp(lasting(r.sound) * s.bpm / 60, .02, 2.);
        for (Launched& c : s.clips) {
            if (d.one(3)) continue;
            c.loopFor = lasting(c.sound);
            c.length = std::clamp(c.loopFor * (d.one(3) ? 2 : 1), .02, .6);
        }
        if (!d.one(3)) s.rate = s.device = d.of({48000., 44100., 96000.});
    }
    // Or one recording after the other, as the tempo changed since.
    if (!s.rows.empty() && d.one(5)) {
        const double speed = d.of({.8, .918, 1.25});
        const int first = d.below(kLongFiles);
        s.rows.clear();
        for (int i = 0; i < kLongFiles; ++i) {
            Row r;
            r.sound.file = int(kFiles.size()) - 1 - (first + i) % kLongFiles;
            r.sound.keep = !d.one(4);
            r.sound.speed = d.one(4) ? 1 : speed;
            if (d.one(8)) r.sound.fadeOut = .01;
            r.gap = i == 0 || d.one(8) ? .1 : 0;
            r.length = r.sound.pass() * s.bpm / 60;
            r.mute = d.one(12);
            if (d.one(4)) r.splits.push_back(d.real(.02, .98));
            s.rows.push_back(r);
        }
        if (!d.one(3)) {
            s.mics = 2 + d.below(kMostMics - 1);
            s.hears = d.below(s.mics);
            for (Row& r : s.rows)
                if (d.one(4)) r.missing = 1 << d.below(s.mics);
        }
    }
    // Or loops, warped takes and short ones, each from the start of its file to its end.
    if (!s.rows.empty() && d.one(4)) {
        const int count = 2 + d.below(3);
        const double speed = d.of({.8, .918, 1.25});
        s.rows.clear();
        for (int i = 0; i < count; ++i) {
            Row r;
            r.sound.file = d.of({0, 1, 2, 3, 6, 7, 8, 9, 10});
            r.sound.keep = !d.one(5);
            r.sound.speed = d.one(4) ? 1 : speed;
            r.sound.loop = d.one(2);
            if (d.one(2)) r.sound.warp = d.of({.3, -.25, .1});
            if (i > 0 && d.one(4)) r.sound = s.rows.back().sound;
            if (d.one(10)) r.sound.fadeOut = .01;
            r.gap = i == 0 || d.one(8) ? .1 : 0;
            r.length = r.sound.pass() * (r.sound.loop ? 1 + d.below(3) : 1) * s.bpm / 60;
            r.mute = d.one(12);
            if (d.one(4)) r.splits.push_back(d.real(.02, .98));
            s.rows.push_back(r);
        }
        s.mics = d.one(3) ? 2 + d.below(kMostMics - 1) : 1;
        s.hears = d.below(s.mics);
        for (Row& r : s.rows)
            if (s.mics > 1 && d.one(5)) r.missing = 1 << d.below(s.mics);
        // (Of loops that don't last equally long, and of copies in a row of which one track has
        // fewer, each is stretched by itself. Where one of them meets a file does matter to the
        // others.)
        for (std::size_t i = 0; s.mics > 1 && i < s.rows.size(); ++i) {
            Sound& x = s.rows[i].sound;
            const double passes = s.rows[i].length / x.pass();
            if (x.loop && secondsOf(x.file, 0) != secondsOf(x.file, 1)) x.loop = false;
            if (i > 0 && x.file == s.rows[i - 1].sound.file) x.file = x.file == 8 ? 10 : 8;
            s.rows[i].length = x.pass() * (x.loop ? passes : s.bpm / 60);
        }
    }
    return s;
}

// ---- What is heard of it ----

std::string nameOf(int file, int mic) {
    return std::to_string(file) + (mic ? "-" + std::to_string(mic) : "") + ".wav";
}

const fs::path& files() {
    static const struct Folder {
        fs::path path = supple::test::uniqueTempDir("supple-rows-");
        Folder() {
            fs::create_directories(path);
            for (int i = 0; i < int(kFiles.size()); ++i)
                for (int mic = 0; mic < kMostMics; ++mic)
                    REQUIRE(audio::writeWav(
                        path / nameOf(i, mic),
                        disk_audio::noise(secondsOf(i, mic), 1, std::uint32_t(i + 100 * mic) + 1,
                                          rateOf(i, mic)),
                        {.format = audio::SampleFormat::Float32}));
        }
        ~Folder() { fs::remove_all(path); }
    } folder;
    return folder.path;
}

// A project with one of its tracks listened to.
struct Rows : Project {
    model::Id track = id("tr_1");
};

model::Id takeOf(model::EditTxn& t, const Sound& s, std::vector<model::Id>& media, int mic = 0,
                 bool together = false) {
    model::Id& source = media[std::size_t(s.file) + std::size_t(mic) * kFiles.size()];
    if (source == model::Id{}) {
        const double rate = rateOf(s.file, mic);
        model::MediaSource file{
            pathToUtf8(files() / nameOf(s.file, mic)),
            "",
            "wav",
            rate,
            1,
            std::int64_t(disk_audio::noise(secondsOf(s.file, mic), 1, 1, rate).frames())};
        if (together) file.recording = "rec-" + std::to_string(s.file);
        source = t.create(std::move(file));
    }
    model::Take take;
    take.source = source;
    take.startOffset = s.offset;
    take.playrate = s.speed;
    take.preservePitch = s.keep;
    if (s.warp != 0) {
        const double all = kFiles[std::size_t(s.file)].seconds, part = .4 * all;
        take.stretchMarkers = {{0, 0, 0},
                               {part, part / s.speed * (1 + s.warp), 0},
                               {all, part / s.speed * (1 + s.warp) + (all - part) / s.speed, 0}};
    }
    return t.create(take);
}

void lay(Rows& p, const Song& s) {
    for (int mic = 1; mic < s.mics; ++mic) p.run("track.add", R"({"name": "More"})");
    p.track = id(("tr_" + std::to_string(s.hears + 1)).c_str());
    json::Value points = json::Value::array();
    points.push_back(json::Value::object({{"beat", 0}, {"bpm", s.bpm}}));
    if (s.then > 0) points.push_back(json::Value::object({{"beat", s.thenAt}, {"bpm", s.then}}));
    p.runArgs("tempo.set", json::Value::object({{"points", points}}));
    auto txn = requireValue(p.app->beginTransaction(kOrigin, "Rows"));
    model::EditTxn& t = p.app->txn();
    model::Project project = t.project();
    project.sampleRate = s.rate;
    t.setProject(std::move(project));
    std::vector<model::Id> media(kFiles.size() * kMostMics);
    double at = 0;
    std::vector<std::pair<std::string, double>> splits;
    for (const Row& r : s.rows) {
        for (int mic = 0; mic < s.mics; ++mic) {
            if (r.missing >> mic & 1) continue;
            model::Item item;
            item.track = id(("tr_" + std::to_string(mic + 1)).c_str());
            item.position = at + r.gap;
            item.length = r.length;
            item.loop = r.sound.loop;
            item.mute = r.mute;
            item.fadeIn.length = r.sound.fadeIn;
            item.fadeOut.length = r.sound.fadeOut;
            item.takes = {takeOf(t, r.sound, media, mic, s.mics > 1)};
            item.activeTake = item.takes.front();
            const std::string name = t.create(item).str();
            std::vector<double> places;
            for (std::size_t k = std::size_t(mic); k < r.splits.size(); k += std::size_t(s.mics))
                places.push_back(r.splits[k]);
            std::sort(places.rbegin(), places.rend());
            for (const double part : places)
                splits.emplace_back(name, item.position + part * r.length);
        }
        at += r.gap + r.length;
    }
    for (const Launched& c : s.clips) {
        model::Clip clip;
        clip.track = id("tr_1");
        clip.scene = t.create(model::Scene{"", "", 10 + int(&c - s.clips.data())});
        clip.kind = model::ClipKind::Audio;
        clip.length = c.length;
        clip.mode = c.once ? model::ClipMode::Once : model::ClipMode::Loop;
        clip.loop.on = c.sound.loop;
        clip.loop.start = c.loopFrom;
        clip.loop.length = c.loopFor;
        clip.fadeIn.length = c.sound.fadeIn;
        clip.fadeOut.length = c.sound.fadeOut;
        clip.takes = {takeOf(t, c.sound, media)};
        clip.activeTake = clip.takes.front();
        t.create(clip);
    }
    REQUIRE(p.app->commitTransaction(txn));
    for (const auto& [item, beat] : splits)
        (void)p.bus->execute(  // (Two may fall on one place.)
            {"item.split", json::Value::object({{"item", item}, {"at", beat}}), kOrigin});
    if (s.master != 1)
        p.runArgs("transport.playrate.set",
                  json::Value::object({{"rate", s.master}, {"preserve_pitch", s.keep}}));
}

// Gives the project another sample rate, which nothing in it was made at.
void setRate(Project& p, double rate) {
    auto txn = requireValue(p.app->beginTransaction(kOrigin, "Rate"));
    model::Project project = p.app->txn().project();
    project.sampleRate = rate;
    p.app->txn().setProject(std::move(project));
    REQUIRE(p.app->commitTransaction(txn));
}

struct Heard {
    std::vector<float> audio;
    std::string error;
};
Heard heard(Rows& p, double from, double to, std::vector<LaunchLogEntry> log = {},
            MediaCache* media = nullptr, std::uint32_t block = 512, bool inSong = false) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = from;
    settings.endSeconds = to;
    settings.blockSize = block;
    settings.projectDir = p.app->projectDir();
    settings.track = p.track;
    settings.tap = model::Tap::PreFader;
    settings.launches = std::move(log);
    settings.launchesInSong = inSong;
    settings.media = media;
    auto r = renderOffline(p.app->head(), pool, settings);
    if (!r) return {{}, r.error().message};
    return {std::move(r->audio.channels[0]), {}};
}

double lasts(const Song& s) {  // in seconds of the song
    double beats = 0;
    for (const Row& r : s.rows) beats += r.gap + r.length;
    std::int64_t frames = 0;
    for (const Launch& l : s.launches) frames += l.after;
    return std::min(3.,
                    std::max(beats, 2 * double(frames) / s.rate) * 60 / std::min(s.bpm, 90.) + .2);
}

// Spans of frames in which something may be a few frames early or late: what a clip makes up for at
// most (seams.cpp).
using Spans = std::vector<std::pair<std::int64_t, std::int64_t>>;

constexpr std::int64_t kMadeUp = 5;
constexpr std::int64_t kTurned = 64;  // by more, where a join turns what is heard, or doesn't

// How far `x` is from frame k of `b`, if it may be early or late there.
double besides(double x, const std::vector<float>& b, std::int64_t k, std::int64_t by) {
    const auto from = b.begin() + std::max<std::int64_t>(k - by, 0);
    const auto to = b.begin() + std::min<std::int64_t>(k + by + 1, std::ssize(b));
    const auto [low, high] = std::minmax_element(from, to);
    // (Between two frames it may be further out than both, and where one clip goes over into
    // another each is early or late by itself.)
    const double over = 2 * (double(*high) - double(*low));
    return std::max({0., double(*low) - over - x, x - double(*high) - over});
}

// The first frame of [from, to) further apart than `most`, told in words.
std::string apart(const std::vector<float>& a, const std::vector<float>& b, std::int64_t from,
                  std::int64_t to, double most, std::int64_t shift = 0, const Spans& about = {},
                  const Spans& turned = {}) {
    std::int64_t first = -1, last = -1, count = 0;
    double worst = 0;
    for (std::int64_t k = std::max<std::int64_t>(from, 0); k < to; ++k) {
        if (k >= std::ssize(b) || k + shift >= std::ssize(a)) break;
        const double x = double(a[std::size_t(k + shift)]);
        double d = std::abs(x - double(b[std::size_t(k)]));
        if (d <= most) continue;
        const auto in = [k](const Spans& spans) {
            return std::ranges::any_of(spans,
                                       [&](const auto& s) { return k >= s.first && k < s.second; });
        };
        if (const std::int64_t by = in(turned) ? kTurned : in(about) ? kMadeUp : 0)
            d = std::min(besides(x, b, k, by),
                         besides(double(b[std::size_t(k)]), a, k + shift, by));
        if (d <= most) continue;
        if (first < 0) first = k;
        last = k;
        ++count;
        worst = std::max(worst, d);
    }
    if (first < 0) return {};
    return std::to_string(count) + " frames from " + std::to_string(first) + " to " +
           std::to_string(last) + " are apart, by " + std::to_string(worst) + " at most";
}

std::vector<LaunchLogEntry> logOf(const Song& s, const model::Session& session) {
    std::vector<LaunchLogEntry> log;
    std::int64_t at = 0;
    for (const Launch& l : s.launches) {
        at += l.after;
        if (l.what >= int(s.clips.size())) continue;
        LaunchLogEntry e;
        e.track = id("tr_1");
        e.action = l.what == -1   ? LaunchLogEntry::Action::Stop
                   : l.what == -2 ? LaunchLogEntry::Action::Arrangement
                                  : LaunchLogEntry::Action::Clip;
        if (l.what >= 0) e.clip = id(("cl_" + std::to_string(l.what + 1)).c_str());
        e.runningFrame = e.anchorSample = at;
        e.anchorBeat = session.timeMap->beatAt(double(at) / s.rate);
        log.push_back(e);
    }
    return log;
}

// ---- What has to hold ----

using Check = std::function<std::string(const Song&)>;  // what is wrong, or nothing

std::string rendersAnew(const Song& s) {
    // In other blocks, from audio prepared before an edit, and from the middle on.
    Rows p;
    Song was = s;
    Dice d{std::mt19937_64(std::uint64_t(s.way) * 7919 + 1)};
    if (!was.rows.empty()) {
        Row& r = was.rows[std::size_t(s.chosen) % was.rows.size()];
        switch (s.way % 6) {
            case 0:
                was.rows.front().gap += d.of({.25, .5, .1});
                break;
            case 1:
                r.length *= d.of({.5, 1.1});
                break;
            case 2:
                r.mute = !r.mute;
                break;
            case 3:
                r.sound.fadeIn = r.sound.fadeIn > 0 ? 0 : .02;
                break;
            case 4:
                r.sound.loop = !r.sound.loop;
                break;
            default:
                was.bpm = was.bpm == 97 ? 97.3 : 97;
                break;
        }
    }
    if (!was.clips.empty()) {
        Launched& c = was.clips[std::size_t(s.chosen) % was.clips.size()];
        switch (s.way % 5) {
            case 0:
                c.length *= 1.1;
                break;
            case 1:
                c.once = !c.once;
                break;
            case 2:
                c.sound.fadeOut = c.sound.fadeOut > 0 ? 0 : .01;
                break;
            case 3:
                was.master = was.master == 1 ? 1 / c.sound.speed : 1;
                break;
            default:
                c.sound.loop = !c.sound.loop;
                break;
        }
        was.master = std::clamp(was.master, .5, 2.);
    }
    MediaCache kept;
    const double end = lasts(s);
    {
        Rows q;
        lay(q, was);
        (void)heard(q, 0, end, logOf(was, q.app->head()), &kept);
    }
    lay(p, s);
    const auto log = logOf(s, p.app->head());
    const Heard want = heard(p, 0, end, log);
    if (!want.error.empty()) return "rendering: " + want.error;
    const auto to = std::int64_t(want.audio.size());
    if (auto e = apart(heard(p, 0, end, log, &kept).audio, want.audio, 0, to, 0); !e.empty())
        return "from kept audio: " + e;
    if (auto e = apart(heard(p, 0, end, log, nullptr, s.block).audio, want.audio, 0, to, 0);
        !e.empty())
        return "in other blocks: " + e;
    if (s.master != 1) return {};
    const auto from = std::int64_t(s.part * double(to));
    const Heard plain = heard(p, 0, end), later = heard(p, double(from) / s.rate, end);
    if (auto e = apart(later.audio, plain.audio, from, to, 0, -from); !e.empty())
        return "from the middle: " + e;
    return {};
}

std::string playsAsRendered(const Song& song) {
    Rows p;
    lay(p, song);
    Song s = song;
    s.rate = s.device;
    std::vector<Step> steps;
    std::int64_t at = 0;
    for (const Launch& l : s.launches) {
        at += l.after;
        if (l.what >= int(s.clips.size())) continue;
        LaunchRequest r;
        r.track = id("tr_1");
        if (l.what >= 0)
            r.clip = id(("cl_" + std::to_string(l.what + 1)).c_str());
        else
            r.action =
                l.what == -1 ? LaunchLogEntry::Action::Stop : LaunchLogEntry::Action::Arrangement;
        steps.push_back({std::int64_t(double(at) / s.master) / s.block,
                         {r},
                         s.way % 3 ? model::LaunchQuantize::None : model::LaunchQuantize::Beat});
    }
    const double seconds = lasts(s);
    const auto frames = std::int64_t(seconds * s.rate / s.master) / s.block * s.block;
    const auto options = engine::test::patient(
        withoutDeviceFades(s.ahead ? EngineOptions{.workers = 0} : kInCallback));
    const Live live = playLive(p.app->head(), p.app->projectDir(), options, s.block, frames,
                               serviced(steps, 0, frames, s.block), {}, 0, s.rate);
    if (s.rate != song.rate) setRate(p, s.rate);  // as whose own it renders
    const auto want = replay(p, seconds, live.log);
    return apart(live.left, want, 0,
                 std::min<std::int64_t>(frames - live.latency, std::ssize(want)), 0, live.latency);
}

// Whether `row` is stretched and longer than its audio.
bool fallsSilent(const Song& s, const Row& row) {
    const double lasts = row.length * 60 / std::min(s.bpm, s.then > 0 ? s.then : s.bpm);
    const Sound& x = row.sound;
    return x.keep && !x.loop && lasts > x.pass() - x.offset / x.speed + .001;
}

// More frames of a faster rate last as long as `frames` at 48 kHz.
std::int64_t asLong(std::int64_t frames, double rate) {
    return std::int64_t(std::ceil(double(frames) * std::max(1., rate / 48000)));
}
// Over as many frames before a seam a file's own come closer to it, at any rate (seams.cpp).
constexpr std::int64_t kSettles = 512;
// As long after a switch what is left may still be heard.
std::int64_t switchedBy(double rate) { return kSettles + asLong(888, rate); }
// How far behind a seam it is heard, where nothing makes up for a rest. A resampler hears 32 frames
// of a file, which last the longer the slower that is played.
std::int64_t nearEnd(const Song& s) {
    double slowest = s.rate;
    const auto hear = [&](const Sound& x) {
        slowest = std::min(slowest, kFiles[std::size_t(x.file)].rate * x.speed);
    };
    for (const Row& r : s.rows) hear(r.sound);
    for (const Launched& c : s.clips) hear(c.sound);
    return std::max(asLong(80, s.rate), std::int64_t(std::ceil(32 * s.rate / slowest)) + 1);
}
// How far from where two items meet they hear it.
std::int64_t hears(const Song& s) { return kSettles + asLong(8, s.rate) + nearEnd(s); }

// Where the loop of a resampled clip goes back to a place inside its audio. A pass lasts whole
// frames, and by its end the clip makes up for what the loop is longer or shorter. The items of the
// passes don't know of it.
Spans loopEnds(const Song& s, const model::Session& session, const std::vector<LaunchLogEntry>& log,
               std::int64_t frames) {
    Spans out;
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (log[i].action != LaunchLogEntry::Action::Clip) continue;
        const Launched& c = s.clips[std::size_t(log[i].clip.n - 1)];
        const model::Clip& clip = *session.clips.find(log[i].clip);
        const auto window = model::clipWindow(session, clip, *session.takes.find(*clip.activeTake));
        const bool part = window.looping && !window.begins;
        // (The last pass of one that plays once knows that it ends, and its item cut before that
        // goes on by its loop.)
        const bool ends = clip.mode == model::ClipMode::Once && window.begins;
        if (!(part || ends) ||
            (c.sound.speed == 1 && kFiles[std::size_t(c.sound.file)].rate == s.rate))
            continue;
        const auto period = time::samplesAt(c.length, s.rate),
                   pass = time::samplesAt(c.loopFor, s.rate);
        // (A short pass makes up for it all over.)
        const std::int64_t before = pass < 2 * hears(s) ? 2 * hears(s) : hears(s);
        const std::int64_t after = s.master == 1 ? nearEnd(s) : hears(s);  // (a converter hears it)
        const std::int64_t to =
            (i + 1 < log.size() ? log[i + 1].runningFrame + switchedBy(s.rate) : frames) + hears(s);
        if (ends) {
            const std::int64_t end = log[i].runningFrame + period;
            out.emplace_back(std::int64_t(double(end - before) / s.master),
                             std::int64_t(double(end + after) / s.master));
            continue;
        }
        for (std::int64_t at = log[i].runningFrame; at < to; at += period)
            for (std::int64_t in = pass; in < period + pass; in += pass) {
                const std::int64_t end = at + std::min(in, period);
                out.emplace_back(std::int64_t(double(end - before) / s.master),
                                 std::int64_t(double(end + after) / s.master));
            }
    }
    return out;
}

// Where a stretched item sounds as it does alone, or turns sooner, once what was launched lies over
// the place where it met another one, or over most of what there is before that or after. The rest
// of it was heard to go on into that before.
Spans coveredJoins(const Song& s, const model::Session& session,
                   const std::vector<LaunchLogEntry>& log) {
    Spans out;
    if (std::ranges::none_of(s.rows, [](const Row& r) { return r.sound.keep; })) return out;
    const double reach = .43 * s.rate;
    for (const auto& e : session.items) {
        const double join = model::itemSpan(session, *e.value).startSec * s.rate;
        for (std::size_t i = 0; i < log.size(); ++i)
            if (log[i].action != LaunchLogEntry::Action::Arrangement &&
                double(log[i].runningFrame) < join + reach &&
                (i + 1 == log.size() || double(log[i + 1].runningFrame) > join - reach))
                out.emplace_back(std::int64_t((join - reach) / s.master),
                                 std::int64_t((join + reach) / s.master));
    }
    return out;
}

std::string commitsAsHeard(const Song& s) {
    if (s.keep && s.master != 1) return {};
    Rows p;
    lay(p, s);
    const auto log = logOf(s, p.app->head());
    if (log.empty()) return {};
    // Where a switch cuts off what the one before it left, the step is taken off, and the items
    // fade there.
    std::vector<bool> cuts(s.launches.size());
    for (std::size_t i = 1; i < s.launches.size(); ++i) {
        const Launch &a = s.launches[i - 1], &b = s.launches[i];
        cuts[i] = b.after < fadeAt(s.rate);
        // (A clip that hears its next period may go on that long before it goes out.)
        std::int64_t since = b.after;
        for (std::size_t left = i - 1; left > 0 && since < switchedBy(s.rate); --left) {
            cuts[i] = cuts[i] || s.launches[left - 1].what >= 0;
            since += s.launches[left].after;
        }
        // Under a playrate, a clip that begins again just as it has ended isn't laid as it is
        // heard: its item then hears the other.
        const Launched* c = a.what >= 0 ? &s.clips[std::size_t(a.what)] : nullptr;
        if (c && c->once && b.what == a.what && (s.master != 1 || c->sound.keep) &&
            std::abs(b.after - time::samplesAt(c->length, s.rate)) < 3)
            return {};
    }
    for (const Launched& c : s.clips)
        // An item whose speed the playrate undoes plays its own audio, and a clip doesn't.
        if (std::abs(c.sound.speed * s.master - 1) < 1e-3 && s.master != 1) return {};
    std::vector<std::pair<double, double>> edges;  // of the items, with their fades
    for (const auto& e : p.app->head().items) {
        const auto span = model::itemSpan(p.app->head(), *e.value);
        edges.emplace_back(span.startSec, span.startSec + e.value->fadeIn.length);
        edges.emplace_back(span.endSec - e.value->fadeOut.length, span.endSec);
    }
    const Spans unmet = coveredJoins(s, p.app->head(), log);
    const std::int64_t frames = log.back().runningFrame + 40000;
    const double end = double(frames) / s.rate;
    const Heard played = heard(p, 0, end + .1, log, nullptr, 512, true);
    if (!played.error.empty()) return "rendering: " + played.error;
    json::Value perf = json::Value::object({{"sample_rate", s.rate},
                                            {"start", 0},
                                            {"frames", frames},
                                            {"launches", json::Value::array()}});
    for (const LaunchLogEntry& e : log) {
        json::Value one = json::Value::object(
            {{"frame", e.runningFrame},
             {"track", "tr_1"},
             {"action", e.action == LaunchLogEntry::Action::Stop          ? "stop"
                        : e.action == LaunchLogEntry::Action::Arrangement ? "arrangement"
                                                                          : "clip"},
             {"anchor", e.anchorSample},
             {"anchor_beat", e.anchorBeat}});
        if (e.action == LaunchLogEntry::Action::Clip) one["clip"] = e.clip.str();
        perf["launches"].push_back(std::move(one));
    }
    const auto done =
        p.bus->execute({"launch.commit", json::Value::object({{"performance", perf}}), kOrigin});
    if (!done) return "commit: " + done.error().message;
    if (done->find("stretched")) return {};
    const Heard laid = heard(p, 0, end + .1);
    if (!laid.error.empty()) return "rendering the commit: " + laid.error;
    const bool rated = s.master != 1;
    const auto last = std::int64_t(double(frames - switchedBy(s.rate)) / s.master);
    // Away from the switches to the bit, and else to rounding. (What is resampled and cut near
    // another doesn't hear it any more.)
    const bool converts = rated || std::ranges::any_of(s.rows, [&](const Row& r) {
                              return r.sound.speed != 1 || r.sound.warp != 0 ||
                                     kFiles[std::size_t(r.sound.file)].rate != s.rate;
                          });
    const auto beside = [&](std::int64_t at) {
        return converts && std::ranges::any_of(edges, [&](const auto& edge) {
                   return edge.second * s.rate > double(at - hears(s)) &&
                          edge.first * s.rate < double(at + fadeAt(s.rate) + hears(s));
               });
    };
    std::int64_t from = 0;
    // (The fades that an item has no place for are in the volume envelope of its take.)
    const auto fades = [](const auto& x) { return x.sound.fadeIn + x.sound.fadeOut > 0; };
    const bool drawn = std::ranges::any_of(s.clips, fades) || std::ranges::any_of(s.rows, fades);
    // (A converter hears the next period under the end of a fade-out, the more the shorter it is.)
    const bool sudden = std::ranges::any_of(
        s.clips, [](const Launched& c) { return c.sound.fadeOut > 0 && c.sound.fadeOut <= .01; });
    const double loose = !rated ? 1e-3 : sudden ? 1.8e-2 : 4e-3;
    const double close = rated ? 1e-3 : drawn ? 3e-4 : 0;
    Spans about = loopEnds(s, p.app->head(), log, frames);
    for (std::size_t i = 0; i < log.size(); ++i) {
        const LaunchLogEntry& e = log[i];
        const auto at = std::int64_t(double(e.runningFrame) / s.master);
        const std::int64_t next = i + 1 < log.size()
                                      ? std::int64_t(double(log[i + 1].runningFrame) / s.master) - 2
                                      : last;
        if (!cuts[i] && !beside(e.runningFrame))
            if (auto w =
                    apart(laid.audio, played.audio, at - 2,
                          std::min({at + std::int64_t(switchedBy(s.rate) / s.master), next, last}),
                          loose, 0, about, unmet);
                !w.empty())
                return "at a switch: " + w;
        // (A converter reads on into what the clip's item is laid over, and into its fade.)
        auto until = double(rated ? at - std::int64_t(200 / s.master) : at - 2);
        for (const auto& edge : edges)
            if (converts && edge.second * s.rate > double(e.runningFrame))
                until = std::min(until, (edge.first * s.rate - hears(s)) / s.master);
        if (auto w = apart(laid.audio, played.audio, from, std::min(std::int64_t(until), last),
                           close, 0, about, unmet);
            !w.empty())
            return "away from the switches: " + w;
        from = at + std::int64_t(switchedBy(s.rate) / s.master);
    }
    if (auto w = apart(laid.audio, played.audio, from, last, close, 0, about, unmet); !w.empty())
        return "after the switches: " + w;
    return {};
}

// Prints an item in one of three ways. Nothing is said if a stretcher makes nothing of its file.
struct Printing {
    bool done = true;
    std::string wrong;
};
Printing print(Project& p, model::Id chosen, int way) {
    const std::string item = "\"" + chosen.str() + "\"";
    const auto isShort = [](const std::string& what) {
        return what.find("shorter than the stretcher") != std::string::npos;
    };
    if (way == 0) {
        const auto r = p.bus->execute({"item.apply-fx", j("{\"item\": " + item + "}"), kOrigin});
        if (r) return {};
        return {false, isShort(r.error().message) ? "" : "printing: " + r.error().message};
    }
    const auto r = p.bus->execute({way == 1 ? "item.render-fx" : "item.consolidate",
                                   j("{\"items\": [" + item + "]}"), kOrigin});
    if (!r) return {false, "printing: " + r.error().message};
    for (;;) {
        p.bus->flushJobEvents();
        const auto status = requireValue(p.bus->jobs().status(r->find("job")->asString()));
        const std::string& now = status.find("status")->asString();
        if (now == "done") return {};
        const std::string all = json::writeCompact(status);
        if (isShort(all)) return {false, ""};
        if (now != "queued" && now != "running") return {false, "printing: " + all};
        std::this_thread::yield();
    }
}

std::vector<model::Id> heardItems(const model::Session& s) {
    std::vector<model::Id> items;
    for (const auto& e : s.items)
        if (!e.value->mute) items.push_back(e.id);
    return items;
}

// `now` is `before`, and to rounding where `prints` play it.
std::string sameRow(const std::vector<float>& now, const std::vector<float>& before,
                    std::vector<model::ItemSpan> prints, double rate) {
    std::ranges::sort(prints, {}, &model::ItemSpan::startSec);
    std::int64_t at = 0;
    for (const auto& span : prints) {
        const auto from = time::samplesAt(span.startSec, rate),
                   to = time::samplesAt(span.endSec, rate);
        if (auto e = apart(now, before, at, from, 0); !e.empty()) return "beside it: " + e;
        if (auto e = apart(now, before, from, to, 1e-6); !e.empty()) return e;
        at = to;
    }
    if (auto e = apart(now, before, at, std::ssize(before), 0); !e.empty())
        return "beside it: " + e;
    return {};
}

std::string printsAsHeard(const Song& song) {
    Song s = song;
    s.master = 1;
    s.launches.clear();
    Rows p;
    lay(p, s);
    const auto items = heardItems(p.app->head());
    if (items.empty()) return {};
    const auto pick = [&](int by) { return items[std::size_t(s.chosen + by) % items.size()]; };
    const auto spanOf = [&](model::Id item) {
        const auto now = p.app->head();
        return model::itemSpan(now, *now.items.find(item));
    };
    // (What is printed on another track changes nothing at all.)
    const auto isHeard = [&](model::Id item) {
        const auto now = p.app->head();
        return now.items.find(item)->track == p.track;
    };
    const model::Id chosen = pick(0);
    std::vector<model::ItemSpan> prints;
    if (isHeard(chosen)) prints.push_back(spanOf(chosen));
    const double end = lasts(s);
    const Heard before = heard(p, 0, end);
    if (!before.error.empty()) return "rendering: " + before.error;
    if (const Printing done = print(p, chosen, s.way % 3); !done.done) return done.wrong;
    if (auto e = sameRow(heard(p, 0, end).audio, before.audio, prints, s.rate); !e.empty())
        return e;

    // And whatever then changes nothing of what is heard.
    std::string then;
    const auto split = [&](model::Id item) {
        const auto now = p.app->head();
        const model::Item& it = *now.items.find(item);
        if (it.fadeIn.length > 0 || it.fadeOut.length > 0) return;  // (these get shorter)
        (void)p.bus->execute(                                       // (Too near an end is refused.)
            {"item.split",
             json::Value::object({{"item", item.str()}, {"at", it.position + s.part * it.length}}),
             kOrigin});
    };
    switch (s.way / 3 % 7) {
        case 0:
            then = "split: ";
            split(chosen);
            break;
        case 1:
            then = "with another split: ";
            split(pick(1));
            break;
        case 2: {
            then = "with another printed: ";
            const auto span = spanOf(pick(1));
            const bool counts = pick(1) != chosen && isHeard(pick(1));
            const Printing done = print(p, pick(1), s.way / 21 % 3);
            if (!done.done) return done.wrong;
            if (counts) prints.push_back(span);
            break;
        }
        case 3:
            then = "undone and done again: ";
            p.run("history.undo", "{}");
            if (auto e = sameRow(heard(p, 0, end).audio, before.audio, {}, s.rate); !e.empty())
                return "undone: " + e;
            p.run("history.redo", "{}");
            break;
        case 4: {
            then = "saved and opened: ";
            const auto file = p.root / "song.json";
            REQUIRE(p.app->save(file));
            REQUIRE(p.app->open(file));
            break;
        }
        case 5:
            then = "all printed: ";
            prints.clear();
            for (const model::Id item : items) {
                if (isHeard(item)) prints.push_back(spanOf(item));
                if (item == chosen) continue;
                const Printing done = print(p, item, s.way % 2 + 1);
                if (!done.done) return done.wrong;
            }
            break;
        default:
            then = "printed again: ";
            if (const Printing done = print(p, chosen, 2); !done.done) return done.wrong;
            break;
    }
    if (auto e = sameRow(heard(p, 0, end).audio, before.audio, prints, s.rate); !e.empty())
        return then + e;
    return {};
}

// At other rates than the one it was printed at.
std::string printsForOtherRates(const Song& song) {
    Song s = song;
    s.master = 1;
    s.launches.clear();
    // (Whether what is stretched goes round, from one item to the next too, is told to a frame.
    // Where that is another length, those beside a print keep the phase that it was printed with.)
    for (std::size_t i = 0; i < s.rows.size(); ++i) {
        const Sound& x = s.rows[i].sound;
        const auto again = [&](const Row& r) { return r.sound.keep && r.sound.file == x.file; };
        if (x.keep &&
            (x.loop || std::any_of(s.rows.begin() + std::ptrdiff_t(i) + 1, s.rows.end(), again)))
            return {};
    }
    Rows p;
    lay(p, s);
    const auto items = heardItems(p.app->head());
    if (items.empty()) return {};
    const model::Id chosen = items[std::size_t(s.chosen) % items.size()];
    const auto now = p.app->head();
    const auto span = model::itemSpan(now, *now.items.find(chosen));
    const double end = lasts(s);
    std::vector<std::pair<double, Heard>> before;
    for (const double rate : {44100., 48000., 96000., s.device}) {
        if (rate == s.rate) continue;
        setRate(p, rate);
        before.emplace_back(rate, heard(p, 0, end));
        if (!before.back().second.error.empty()) return "rendering: " + before.back().second.error;
    }
    setRate(p, s.rate);
    if (const Printing done = print(p, chosen, s.way % 3); !done.done) return done.wrong;
    for (const auto& [rate, was] : before) {
        setRate(p, rate);
        const Heard is = heard(p, 0, end);
        if (!is.error.empty()) return "rendering the print: " + is.error;
        for (const auto& [from, to] :
             {std::pair{std::int64_t{0}, time::samplesAt(span.startSec, rate)},
              std::pair{time::samplesAt(span.endSec, rate), std::int64_t(std::ssize(was.audio))}})
            if (auto e = apart(is.audio, was.audio, from, to, 0); !e.empty())
                return (from == 0 ? "before it at " : "behind it at ") + std::to_string(int(rate)) +
                       " Hz: " + e;
    }
    return {};
}

// Under a playrate, whose converters read on from one item into the next.
std::string printsUnderPlayrate(const Song& song) {
    if (song.master == 1) return {};
    Song s = song;
    s.launches.clear();
    Rows p;
    lay(p, s);
    const auto items = heardItems(p.app->head());
    if (items.empty()) return {};
    const model::Id chosen = items[std::size_t(s.chosen) % items.size()];
    const auto now = p.app->head();
    const model::Item item = *now.items.find(chosen);
    const model::Take take = *now.takes.find(*item.activeTake);
    auto span = model::itemSpan(now, item);
    const double end = lasts(s);
    Heard before = heard(p, 0, end);
    if (!before.error.empty()) return "rendering: " + before.error;
    if (const Printing done = print(p, chosen, s.way % 3); !done.done) return done.wrong;
    const Heard after = heard(p, 0, end);
    if (!after.error.empty()) return "rendering the print: " + after.error;
    // (On the frame where an item ends it is heard or not by the last digit of the clock.)
    const auto frameAt = [&](double sec, double rounds) {
        return std::int64_t(std::ceil(double(time::samplesAt(sec, s.rate)) / s.master + rounds));
    };
    const std::int64_t from = frameAt(span.startSec, -1e-6), to = frameAt(span.endSec, 1e-6);
    const auto leaveOut = [&](std::int64_t at, std::int64_t until) {
        until = std::min({until, to, std::int64_t(std::ssize(after.audio))});
        for (at = std::max(at, from); at < until; ++at)
            before.audio[std::size_t(at)] = after.audio[std::size_t(at)];
    };
    const auto quiet = [&](std::int64_t at, std::int64_t until) {
        for (; at < std::min<std::int64_t>(until, std::ssize(before.audio)); ++at)
            if (before.audio[std::size_t(at)] != 0) return false;
        return true;
    };
    if (std::abs(take.playrate * s.master - 1) < 1e-9 && model::keepsPitch(take) == s.keep) {
        leaveOut(from, to);  // it was read as it was recorded, which no print is
    } else if (quiet(from, to)) {
        // It may be too short for a stretcher. Then nothing was there for the next item to go on
        // from, and its print is.
        leaveOut(from, to);
    } else if (s.way % 3 == 2) {
        // Its fades are in the file, and go through the converter with it.
        const auto reach = [&](const model::Fade& fade) {
            return fade.length > 0 ? std::int64_t((fade.length * s.rate + hears(s)) / s.master) : 0;
        };
        // (What is beside it hears one that is as long as the item at its other end too. And a
        // stretcher finds other places for all that follows.)
        if (std::max(reach(item.fadeIn), reach(item.fadeOut)) >= to - from ||
            (s.keep && item.fadeIn.length + item.fadeOut.length > 0))
            return {};
        if (item.fadeIn.length > 0) leaveOut(from, from + reach(item.fadeIn));
        if (item.fadeOut.length > 0) leaveOut(to - reach(item.fadeOut), to);
    }
    span.startSec = double(from) / s.rate;
    span.endSec = double(to) / s.rate;
    return sameRow(after.audio, before.audio, {span}, s.rate);
}

// What is beside a print hears of an edit what it would have heard had nothing been printed.
std::string editsBesidePrints(const Song& song) {
    Song s = song;
    s.master = 1;
    s.launches.clear();
    // (Where a stretch is in another phase in each pass, those beside a print keep the one that it
    // was printed with.)
    if (std::ranges::any_of(s.rows, [](const Row& r) { return r.sound.keep; })) return {};
    Rows printed, plain;
    lay(printed, s);
    lay(plain, s);
    const auto items = heardItems(plain.app->head());
    if (items.empty()) return {};
    const model::Id chosen = items[std::size_t(s.chosen) % items.size()],
                    other = items[std::size_t(s.chosen + 1) % items.size()];
    if (const Printing done = print(printed, chosen, 1); !done.done) return done.wrong;
    const auto session = plain.app->head();
    const model::Item was = *session.items.find(chosen);
    const double part = std::round(s.part * 100) / 100;
    for (Rows* p : {&printed, &plain}) {
        const auto run = [&](const char* command, const json::Value& args) {
            return bool(p->bus->execute({command, args, kOrigin}));
        };
        const auto cut = [&](bool left) {
            const auto now = p->app->head();
            const std::uint32_t last = std::prev(now.items.end())->id.n;
            if (run("item.split", json::Value::object({{"item", chosen.str()},
                                                       {"at", was.position + part * was.length}})))
                run("item.remove",
                    json::Value::object(
                        {{"item",
                          left ? chosen.str() : model::Id{model::Kind::Item, last + 1}.str()}}));
        };
        switch (s.way / 3 % 6) {
            case 0:
                cut(true);
                break;
            case 1:
                cut(false);
                break;
            case 2:
                run("item.move",
                    json::Value::object({{"item", chosen.str()}, {"position", was.position + 40}}));
                break;
            case 3:
                run("item.remove", json::Value::object({{"item", other.str()}}));
                break;
            case 4:
                run("item.set",
                    json::Value::object({{"item", chosen.str()},
                                         {"fade_in", was.fadeIn.length > 0 ? 0 : .01},
                                         {"fade_out", was.fadeOut.length > 0 ? 0 : .01}}));
                break;
            default:
                run("item.set", json::Value::object({{"item", chosen.str()}, {"mute", true}}));
                break;
        }
    }
    const double end = lasts(s);
    const Heard want = heard(plain, 0, end), got = heard(printed, 0, end);
    if (!want.error.empty() || !got.error.empty()) return "rendering: " + want.error + got.error;
    const auto span = model::itemSpan(session, was);
    if (auto e = apart(got.audio, want.audio, 0, time::samplesAt(span.startSec, s.rate), 0);
        !e.empty())
        return "before it: " + e;
    return apart(got.audio, want.audio, time::samplesAt(span.endSec, s.rate),
                 std::ssize(want.audio), 0);
}

std::string splitsAsHeard(const Song& song) {
    // What was split at places of the song's choice, one time more.
    Song s = song;
    s.launches.clear();
    if (s.rows.empty()) return {};
    Rows p, q;
    lay(p, s);
    const auto before = heard(p, 0, lasts(s));
    if (!before.error.empty()) return "rendering: " + before.error;
    Row& row = s.rows[std::size_t(s.chosen) % s.rows.size()];
    // (A split in a fade makes that shorter.)
    const double seconds = row.length * 60 / std::max(s.bpm, s.then);
    if (s.part * seconds < row.sound.fadeIn || (1 - s.part) * seconds < row.sound.fadeOut)
        return {};
    // (A converter reads on from one that is silent by its end into what comes then, if both play
    // the same, as they may not do before the split.)
    if (s.master != 1 && fallsSilent(s, row)) return {};
    row.splits.push_back(s.part);
    lay(q, s);
    return apart(heard(q, 0, lasts(s)).audio, before.audio, 0, std::ssize(before.audio),
                 s.master == 1 ? 0 : 1e-6);
}

const std::vector<std::pair<std::string, Check>> kChecks = {
    {"renders anew", rendersAnew},
    {"plays as rendered", playsAsRendered},
    {"commits as heard", commitsAsHeard},
    {"prints as heard", printsAsHeard},
    {"prints for other rates", printsForOtherRates},
    {"prints under a playrate", printsUnderPlayrate},
    {"edits beside prints", editsBesidePrints},
    {"splits as heard", splitsAsHeard}};

// ---- Making it simpler ----

std::vector<Song> simpler(const Song& s) {
    std::vector<Song> out;
    const auto with = [&](const auto& change) {
        Song x = s;
        change(x);
        if (written(x) != written(s)) out.push_back(std::move(x));
    };
    for (std::size_t i = 0; i < s.rows.size(); ++i)
        with([&](Song& x) { x.rows.erase(x.rows.begin() + std::ptrdiff_t(i)); });
    for (std::size_t i = 0; i < s.launches.size(); ++i)
        with([&](Song& x) { x.launches.erase(x.launches.begin() + std::ptrdiff_t(i)); });
    for (std::size_t i = 0; i < s.clips.size(); ++i)
        if (s.clips.size() > 1 || s.launches.empty())
            with([&](Song& x) {
                x.clips.erase(x.clips.begin() + std::ptrdiff_t(i));
                std::erase_if(x.launches, [&](const Launch& l) { return l.what == int(i); });
                for (Launch& l : x.launches) l.what -= l.what > int(i);
            });
    with([](Song& x) { x.master = 1; });
    with([](Song& x) { x.keep = false; });
    with([](Song& x) { x.then = 0; });
    with([](Song& x) { x.bpm = 120; });
    with([](Song& x) { x.rate = x.device = 48000; });
    with([](Song& x) { x.device = x.rate; });
    with([](Song& x) { x.ahead = false; });
    with([](Song& x) { x.block = 128; });
    with([](Song& x) { x.chosen = 0; });
    with([](Song& x) { x.part = .5; });
    with([](Song& x) { x.mics = 1, x.hears = 0; });
    if (s.mics > 2 && s.hears < 2) with([](Song& x) { x.mics = 2; });
    with([](Song& x) { x.hears = 0; });
    const auto sound = [&](const auto& of) {
        with([&](Song& x) { of(x).fadeIn = 0; });
        with([&](Song& x) { of(x).fadeOut = 0; });
        with([&](Song& x) { of(x).offset = 0; });
        with([&](Song& x) { of(x).speed = 1; });
        with([&](Song& x) { of(x).speed = .8; });
        with([&](Song& x) { of(x).keep = false; });
        with([&](Song& x) { of(x).loop = false; });
        with([&](Song& x) { of(x).warp = 0; });
        with([&](Song& x) { of(x).file = 0; });
        if (of(s).file > 1) with([&](Song& x) { of(x).file = 1; });
        with([&](Song& x) { of(x).offset = std::round(of(x).offset * 100) / 100; });
    };
    for (std::size_t i = 0; i < s.rows.size(); ++i) {
        sound([i](auto& x) -> auto& { return x.rows[i].sound; });
        with([&](Song& x) { x.rows[i].gap = 0; });
        with([&](Song& x) { x.rows[i].mute = false; });
        with([&](Song& x) { x.rows[i].missing = 0; });
        with([&](Song& x) { x.rows[i].length = 1; });
        with([&](Song& x) { x.rows[i].length = std::round(x.rows[i].length * 8) / 8 + .125; });
        for (std::size_t k = 0; k < s.rows[i].splits.size(); ++k) {
            with([&](Song& x) {
                x.rows[i].splits.erase(x.rows[i].splits.begin() + std::ptrdiff_t(k));
            });
            with([&](Song& x) { x.rows[i].splits[k] = .5; });
        }
    }
    for (std::size_t i = 0; i < s.clips.size(); ++i) {
        sound([i](auto& x) -> auto& { return x.clips[i].sound; });
        with([&](Song& x) { x.clips[i].once = false; });
        with([&](Song& x) { x.clips[i].loopFrom = 0; });
        with([&](Song& x) { x.clips[i].loopFor = x.clips[i].sound.pass(); });
        with([&](Song& x) { x.clips[i].length = .125; });
        with([&](Song& x) { x.clips[i].length = std::ceil(x.clips[i].length * 100) / 100; });
    }
    for (std::size_t i = 0; i < s.launches.size(); ++i) {
        with([&](Song& x) { x.launches[i].after = 12000; });
        with([&](Song& x) { x.launches[i].after = (x.launches[i].after + 999) / 1000 * 1000; });
        with([&](Song& x) { x.launches[i].what = -1; });
    }
    return out;
}

void run(std::uint64_t seed) {
    const Song song = songOf(seed);
    const char* only = std::getenv("SUPPLE_RANDOM_ROWS_CHECK");
    for (const auto& [name, check] : kChecks) {
        if (only && name.find(only) == std::string::npos) continue;
        Song now = song;
        std::string wrong = check(now);
        if (wrong.empty()) continue;
        std::set<std::string> tried{written(now)};
        for (bool better = !std::getenv("SUPPLE_RANDOM_ROWS_AS_IT_IS"); better;) {
            better = false;
            for (const Song& x : simpler(now))
                if (!tried.insert(written(x)).second) {
                    continue;
                } else if (tried.size() > 400) {
                    break;
                } else if (const std::string w = check(x); !w.empty()) {
                    now = x;
                    wrong = w;
                    better = true;
                    break;
                }
        }
        FAIL_CHECK("seed " << seed << ", " << name << ": " << wrong << "\n" << written(now));
    }
}

Row row(double length, Sound sound, double gap = 0) {
    return Row{.sound = sound, .gap = gap, .length = length};
}

}  // namespace

TEST_CASE("audio sounds the same however it comes to be heard") {
    // The simplest of what such rows told apart.
    struct Known {
        std::string check;
        Song song;
    };
    const std::vector<Known> known = {
        // Split off the grid of frames, .4 of one before the next, as the item begins .2 before it.
        {"splits", {.rows = {row(2, {.file = 7}, .13)}, .bpm = 97, .part = .300002819}},
        // Beginning and split half a frame off, to the digit and nearly.
        {"splits", {.rows = {row(1, {.file = 6}, .25)}, .part = .5, .rate = 44100}},
        {"splits", {.rows = {row(1, {.file = 6}, 2.125)}, .bpm = 100, .part = .5, .rate = 44100}},
        // Parts of short loops, and of what follows on them.
        {"splits", {.rows = {row(.039, {.file = 4, .speed = .8, .loop = true})}, .part = .5}},
        {"splits",
         {.rows = {row(.60140051241873627,
                       {.file = 4, .loop = true, .offset = .011002028862895715})},
          .bpm = 93.5,
          .part = .40939966192057115}},
        {"splits",
         {.rows = {row(.125, {.file = 5, .speed = .7, .loop = true, .offset = .014318138125})},
          .part = .0713920596}},
        {"splits",
         {.rows = {row(.03068126520681265, {.file = 4, .speed = 1.37, .loop = true}),
                   row(4, {.file = 4, .speed = 1.37})},
          .bpm = 97,
          .part = .5}},
        {"splits",
         {.rows = {row(.057142857142857148, {.file = 5, .speed = .7, .loop = true})},
          .part = .69222353159517913}},
        // Beyond the end of the audio.
        {"splits",
         {.rows = {row(5.875, {.file = 5, .speed = 1.37}), row(.0584, {.file = 5, .speed = 1.37})},
          .chosen = 1,
          .part = .5}},
        {"splits",
         {.rows = {row(.24933333333333335, {.file = 2, .speed = 1.25, .keep = true}),
                   row(.375, {.file = 2, .speed = 1.25, .keep = true})},
          .bpm = 93.5,
          .chosen = 1,
          .part = .5}},
        // Faded out by the end of a loop.
        {"prints",
         {.rows = {row(1.94, {.file = 3, .loop = true, .fadeOut = .03})}, .bpm = 97, .way = 55}},
        {"prints",
         {.rows = {row(.505309375, {.file = 6, .speed = 1.6, .loop = true, .fadeOut = .03})},
          .bpm = 97,
          .way = 39}},
        // Launched clips: all of a short file, near its end, again near that, and over a row of
        // copies.
        {"commits",
         {.clips = {{.sound = {.file = 5, .speed = .918},
                     .length = .02178649237472767,
                     .loopFor = .02178649237472767}},
          .launches = {{12000, 0}}}},
        {"commits",
         {.clips = {{.sound = {.file = 5, .speed = 1.0002}, .length = .02}},
          .launches = {{12000, 0}}}},
        {"commits",
         {.clips = {{.sound = {.file = 2, .speed = 1.0002, .loop = true, .fadeIn = .03},
                     .length = .19996000799840033,
                     .loopFor = .19996000799840033}},
          .launches = {{12000, 0}, {9272, -1}}}},
        {"commits",
         {.clips = {{.sound = {.speed = 2, .keep = true, .fadeIn = .03}, .length = .125}},
          .launches = {{12000, 0}, {5764, -1}}}},
        {"commits",
         {.rows = {row(.28436739659367394,
                       {.speed = 1.37, .keep = true, .loop = true, .offset = .09376443652627324}),
                   row(3.125,
                       {.speed = 1.37, .keep = true, .loop = true, .offset = .09376443652627324})},
          .clips = {{.sound = {.file = 5}, .length = .48}},
          .launches = {{12000, -1}, {305, -2}},
          .bpm = 93.5}},
        {"commits",
         {.rows = {row(8.25, {.file = 5, .speed = .8})},
          .clips = {{.sound = {.file = 5, .speed = .7, .loop = true, .offset = .010017409248629532},
                     .length = .042857142857142858,
                     .loopFor = .028571428571428574}},
          .launches = {{5458, 0}, {6171, -2}}}},
        // Longer than its audio, after a copy of itself.
        {"commits",
         {.rows = {row(.4, {.speed = 1.25, .keep = true}), row(1.5, {.speed = 1.25, .keep = true})},
          .clips = {{}},
          .launches = {{12000, -1}, {2400, -2}}}},
        // Half a frame longer than its period, which it is all of.
        {"commits",
         {.clips = {{.sound = {.file = 2, .speed = 1.6}, .length = .125, .loopFor = .125}},
          .launches = {{12000, 0}},
          .rate = 44100}},
        {"commits",
         {.clips = {{.sound = {.file = 5, .speed = .8}, .length = .025, .loopFor = .025}},
          .launches = {{12000, 0}},
          .rate = 44100}},
        // Short loops with a last pass of one frame, and with a first one of ten.
        {"splits",
         {.rows = {row(.11142857142857143, {.file = 4, .speed = .7, .loop = true}),
                   row(4, {.file = 4, .speed = .7})},
          .part = .73}},
        {"splits",
         {.rows = {row(4, {.file = 3}),
                   row(.11142857142857143,
                       {.file = 4, .speed = .7, .loop = true, .offset = .0128541667})},
          .chosen = 1,
          .part = .2}},
        // What is stretched and begins half a frame off, before a print and behind one.
        {"prints under a playrate",
         {.rows = {row(1.25, {.file = 2, .speed = .918, .keep = true, .loop = true}),
                   row(3.125, {.file = 2, .speed = .918, .keep = true, .loop = true})},
          .master = 1.3,
          .way = 2,
          .rate = 44100}},
        {"prints under a playrate",
         {.rows = {row(.36496350364963503, {.file = 1, .speed = 1.37, .keep = true}, .25),
                   row(3.875, {.file = 1, .speed = 1.37, .keep = true})},
          .master = 1.3,
          .rate = 44100}},
        // One that is stretched as another is which begins half a frame off.
        {"prints as heard",
         {.rows = {row(1.25, {.file = 2, .speed = .918, .keep = true, .loop = true}, .25),
                   row(.5, {.file = 0}),
                   row(.87, {.file = 2, .speed = .918, .keep = true, .loop = true})},
          .rate = 44100}},
        // Periods that begin on an odd frame and end half a frame after one.
        {"commits",
         {.clips = {{.length = .125, .loopFor = .25}}, .launches = {{15423, 0}}, .rate = 44100}},
        // A clip that is switched away from while it fades in, at a rate at which that takes
        // longer.
        {"commits",
         {.clips = {{.length = .125, .loopFor = .25}},
          .launches = {{12000, 0}, {362, -1}},
          .rate = 96000}},
        {"commits",
         {.clips = {{.sound = {.file = 3, .loop = true},
                     .length = .125,
                     .loopFor = .054895223875072154}},
          .launches = {{12000, 0}},
          .rate = 88200}},
        // Before another file: longer than its own and printed twice, cut off in it, and one that
        // is the only resampled one until it is printed.
        {"prints as heard",
         {.rows = {row(.625, {.file = 0, .speed = .8}), row(4.125, {.file = 1})}, .way = 62}},
        {"splits",
         {.rows = {row(4.875, {.file = 0, .speed = .8}), row(.024629567072228142, {.file = 7}, .1),
                   row(1.337, {.file = 2, .loop = true})},
          .chosen = 1,
          .part = .5,
          .rate = 88200}},
        {"prints under a playrate",
         {.rows = {{.sound = {.file = 3, .speed = 1.6, .loop = true}, .length = 1, .mute = true},
                   row(.75, {.file = 3, .speed = 1.6, .loop = true}),
                   row(1.2, {.file = 3, .speed = .5, .keep = true, .offset = .15})},
          .master = .75,
          .way = 61,
          .rate = 88200}},
        // Longer than another that goes round the same file, whose audio stands for what was
        // printed.
        {"prints under a playrate",
         {.rows = {{.sound = {.file = 4, .speed = 1.6, .keep = true, .loop = true},
                    .length = 1,
                    .splits = {.5}},
                   row(2.125, {.file = 4, .speed = 1.6, .keep = true, .loop = true}, .25),
                   row(.35, {.file = 2, .speed = .918})},
          .master = 1.3,
          .chosen = 1,
          .way = 88}},
        // Given back as it was recorded, and split: at each turn of the loop its first frame.
        {"splits",
         {.rows = {row(2.25, {.speed = .8, .keep = true, .loop = true})},
          .bpm = 97,
          .master = 1.25,
          .keep = true,
          .part = .66675011916516191}},
        // The same where a pass isn't a whole number of frames, of one file and of two that were
        // recorded together.
        {"splits",
         {.rows = {row(1.25, {.speed = .8, .keep = true, .loop = true})},
          .master = 1.25,
          .keep = true,
          .part = .5,
          .rate = 88200}},
        {"splits",
         {.rows = {row(2.5, {.speed = .8, .keep = true, .loop = true})},
          .master = 1.25,
          .keep = true,
          .part = .7,
          .rate = 88200,
          .mics = 2}},
        // Printed, before one that hears it as it is played at other rates.
        {"prints under a playrate",
         {.rows = {{.sound = {.speed = .8, .keep = true, .loop = true},
                    .length = 1.515625,
                    .splits = {.5}},
                   row(2.25, {.speed = .8})},
          .bpm = 97,
          .master = 1.25,
          .keep = true,
          .way = 30}},
        // Printed at one rate and played at others: behind another part of its item, before one,
        // and as an item that keeps its loop.
        {"prints for other rates",
         {.rows =
              {{.sound = {.file = 6, .speed = .8}, .length = 1, .splits = {.94085291176747743}}},
          .chosen = 1}},
        {"prints for other rates",
         {.rows = {{.sound = {.file = 0, .speed = .8, .loop = true},
                    .length = .062333333333333338,
                    .splits = {.28763198653039596}}}}},
        // A loop of a file that is played so slowly that its seam is heard for longer.
        {"commits",
         {.clips = {{.sound = {.file = 3, .speed = .5, .loop = true},
                     .length = .41,
                     .loopFor = .14380496384877658}},
          .launches = {{12000, 0}}}},
        // A loop whose passes are rounded to within a frame of the end of its file.
        {"commits",
         {.clips = {{.sound = {.file = 4, .loop = true, .offset = .0065},
                     .length = .125,
                     .loopFor = .0065187794765640275}},
          .launches = {{12000, 0}},
          .rate = 44100}},
        // From half a frame into its file.
        {"commits",
         {.clips = {{.sound = {.file = 6, .offset = .125}, .length = .25}},
          .launches = {{12001, 0}, {5001, -1}},
          .rate = 44100}},
        // Stretched files side by side, one of them split, printed or cut far from there.
        {"",
         {.rows = {row(1.2731481481481481, {.file = 9, .speed = .918, .keep = true}),
                   row(1.5, {.file = 8, .speed = .8})},
          .bpm = 93.5,
          .way = 25,
          .part = .5}},
        {"",
         {.rows =
              {{.sound = {.file = 9, .speed = 1.25, .keep = true}, .length = .935, .splits = {.5}},
               {.sound = {.file = 8, .speed = .8, .keep = true},
                .length = 1.5,
                .splits = {.93537188779048341}}},
          .bpm = 93.5,
          .chosen = 11,
          .way = 43,
          .part = .5}},
        {"commits",
         {.rows = {row(1.875, {.file = 9, .speed = .8, .keep = true}),
                   row(1.625, {.file = 0, .speed = .8})},
          .clips = {{.sound = {.file = 5}, .length = .02, .loopFor = .0085729004090239706}},
          .launches = {{11996, -1}, {12000, -2}}}},
        // The parts of the one that was cut fade over each other.
        {"commits",
         {.rows = {row(.97, {.file = 9, .speed = 1.25, .keep = true}), row(2.375, {.file = 0})},
          .clips = {{.sound = {.file = 2, .speed = .8}, .length = .16, .loopFor = .16}},
          .launches = {{15322, -1}, {168, -2}},
          .bpm = 97}},
        // Given back as it was recorded, from one part of a loop to the next in the midst of its
        // file.
        {"splits",
         {.rows = {{.sound = {.file = 1, .speed = .8, .loop = true, .offset = .040470309587692169},
                    .length = 7.25,
                    .splits = {.63980740591519003}}},
          .master = 1.25,
          .part = .5}},
        // The same before what is stretched for the playrate, whose stretcher hears all of it.
        {"splits",
         {.rows = {row(1.6166666666666667, {.file = 8, .speed = .8, .keep = true}),
                   row(2.625, {.file = 0, .speed = .8})},
          .bpm = 97,
          .master = 1.25,
          .keep = true,
          .part = .5}},
        // Warped, each part from markers of its own, before another file.
        {"splits",
         {.rows = {row(.54, {.file = 3, .keep = true, .warp = -.25}),
                   row(1.875, {.file = 9, .speed = .8, .keep = true})},
          .part = .51049059316168099,
          .rate = 44100}},
        // One microphone of a take that others turn to, printed.
        {"prints as heard",
         {.rows = {{.sound = {.file = 3, .speed = .8, .keep = true, .loop = true, .warp = -.25},
                    .length = .675,
                    .missing = 1},
                   {.sound = {.file = 10, .keep = true, .warp = .3}, .length = 1.568}},
          .chosen = 2,
          .way = 20,
          .rate = 44100,
          .mics = 2}},
        // A pass within the period of a clip, a part of a frame longer than what is left of the
        // file.
        {"commits",
         {.clips = {{.sound = {.file = 0, .loop = true, .offset = .125},
                     .length = .26,
                     .loopFor = .12501215192878765}},
          .launches = {{12000, 0}}}},
    };
    for (const auto& [name, song] : known)
        for (const auto& [check, of] : kChecks) {
            if (check.find(name) == std::string::npos) continue;
            CAPTURE(written(song));
            CHECK(of(song) == "");
        }
}

TEST_CASE("an item split half way between two frames has neither a gap nor a frame twice") {
    // The end of one part and the start of the next are computed each in its own way.
    for (const double bpm : {120., 97., 133.7}) {
        CAPTURE(bpm);
        Song s;
        s.bpm = bpm;
        s.rows = {row(.7, {.file = 7}, 1. / 3)};
        Rows whole, split;
        lay(whole, s);
        lay(split, s);
        const double from = std::floor(20 / bpm * s.rate);
        for (int i = 180; i > 0; --i)
            split.runArgs("item.split",
                          json::Value::object({{"item", "it_1"},
                                               {"at", (from + i * 73 + .5) / s.rate * bpm / 60}}));
        const auto want = heard(whole, 0, .6), is = heard(split, 0, .6);
        REQUIRE(want.error == "");
        REQUIRE(is.error == "");
        CHECK(apart(is.audio, want.audio, 0, std::ssize(want.audio), 0) == "");
    }
}

TEST_CASE("random rows of audio sound the same however they come to be heard" *
          doctest::description("rt")) {
    std::uint64_t seed = 1, count = fullSet() ? 300 : 12;
    if (const char* asked = std::getenv("SUPPLE_RANDOM_ROWS")) {
        char* end = nullptr;
        seed = std::strtoull(asked, &end, 10);
        count = *end == ':' ? std::strtoull(end + 1, nullptr, 10) : 1;
    }
    for (std::uint64_t i = 0; i < count; ++i) run(seed + i);
}
