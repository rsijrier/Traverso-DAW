// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TClipSchedule, the audio thread's side of a track's clips.
//
// What it checks, with callbacks on a small fake clip:
//   - a build is sorted by start, also when the clips come in the wrong order
//     (a drag with SyncDuringDrag);
//   - the longest length;
//   - the window, against a brute force over the fake clips themselves
//     (which callbacks it calls);
//   - a drag built from a TTimeLineEntityIndex that was not resorted;
//   - an empty schedule.
// Seeded: "<seed>" replays a run. Times only through TTimeRef's conversions.
//
// Not checked here:
//   - which clips the track puts in (build_rt_clip_schedule());
//   - the transaction and the audio thread applying it (TRealTimeSnapshot,
//     TRealTimeTransaction);
//   - the real TAudioClip and TAudioTrack (T140, the core headless).

#include "TClipSchedule.h"
#include "TProcessContext.h"
#include "TTimeLineEntityIndex.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

// What process() of the fakes wrote, in call order. A fixed buffer: process()
// is real-time safe and may not allocate
static int         s_called[256];
static std::size_t s_calledCount = 0;

struct FakeClip
{
    int      id;
    TTimeRef start;
    TTimeRef end;

    int process(TProcessContext&, AudioBus*) T_REALTIME_SAFE
    {
        s_called[s_calledCount++] = id;
        return 0;
    }
    void move_to(const TTimeRef& to)
    {
        end = to + (end - start);
        start = to;
    }
};

static TTimeRef seconds(double s)
{
    return TTimeRef::seconds_to_timeref(s);
}

// As the track builds it: an entry per clip, in the clips' order
static std::shared_ptr<const TClipSchedule> build(const std::vector<FakeClip*>& clips)
{
    std::vector<TScheduledClip> entries;
    for (FakeClip* clip : clips) {
        entries.push_back(TScheduledClip{clip->start, clip->end, TClipProcessCallBack::from_method<FakeClip, &FakeClip::process>(clip)});
    }
    return TClipSchedule::build(std::move(entries));
}

// The ids the window calls, in its order
static std::vector<int> window_of(const TClipSchedule& schedule, const TTimeRef& low, const TTimeRef& high)
{
    TProcessContext context;
    s_calledCount = 0;
    schedule.window(low, high, [&context](const TScheduledClip& entry) T_REALTIME_SAFE { entry.process(context, nullptr); });
    return std::vector<int>(s_called, s_called + s_calledCount);
}

// From the fakes: those whose range meets [low, high], sorted by start, equal
// starts in the clips' order
static std::vector<int> brute_force(std::vector<FakeClip*> clips, const TTimeRef& low, const TTimeRef& high)
{
    std::stable_sort(clips.begin(), clips.end(), [](const FakeClip* a, const FakeClip* b) { return a->start < b->start; });
    std::vector<int> found;
    for (const FakeClip* clip : clips) {
        if (clip->start <= high && clip->end >= low) {
            found.push_back(clip->id);
        }
    }
    return found;
}

// Every entry calls its own fake: walking all of them gives the ids in the
// brute force's order, and the longest is the fakes' longest
static bool agrees(const TClipSchedule& schedule, const std::vector<FakeClip*>& clips)
{
    TTimeRef longest;
    TTimeRef first;
    TTimeRef last;
    for (const FakeClip* clip : clips) {
        longest = std::max(longest, clip->end - clip->start);
        first = std::min(first, clip->start);
        last = std::max(last, clip->end);
    }
    return schedule.entries.size() == clips.size() && schedule.longest == longest
           && window_of(schedule, first, last) == brute_force(clips, first, last);
}

static void test_fixed_cases()
{
    FakeClip a{1, seconds(0), seconds(30)};
    FakeClip b{2, seconds(10), seconds(12)};
    FakeClip c{3, seconds(20), seconds(25)};
    FakeClip d{4, seconds(40), seconds(45)};
    const std::vector<FakeClip*> clips{&d, &b, &a, &c};

    auto schedule = build(clips);
    check(agrees(*schedule, clips), "build: sorted by start, each entry calls its own clip");
    check(schedule->longest == seconds(30), "longest: A's 30 s");
    check(window_of(*schedule, seconds(26), seconds(26)) == std::vector<int>{1}, "at 26 s: A only, the walk stops at D");
    check(window_of(*schedule, seconds(45), seconds(46)) == std::vector<int>{4}, "a range starting at D's end: D");
    check(window_of(*schedule, seconds(60), seconds(70)).empty(), "after every clip: nothing");
    check(TClipSchedule::build({})->entries.empty() && window_of(*TClipSchedule::build({}), seconds(0), seconds(1)).empty(),
          "no clips: an empty schedule, nothing called");

    // Equal starts keep the order given
    FakeClip e{5, seconds(10), seconds(11)};
    const std::vector<FakeClip*> withEqual{&a, &e, &b};
    check(window_of(*build(withEqual), seconds(10), seconds(10)) == std::vector<int>{1, 5, 2}, "equal starts: in the order given");

    // A move that passes another clip, given in the old order (a drag with
    // SyncDuringDrag): the schedule sorts itself
    a.move_to(seconds(50));
    schedule = build(clips);
    check(agrees(*schedule, clips), "after a move past others: sorted, each entry calls its own clip");
    check(window_of(*schedule, seconds(55), seconds(55)) == std::vector<int>{1}, "after the move: found at its new place");
    check(window_of(*schedule, seconds(1), seconds(2)).empty(), "after the move: not at its old place");
}

// A drag with SyncDuringDrag: the track builds its schedule from its index,
// whose order waits for the drop (no resort() while dragging). A clip moved
// past its neighbour: the schedule is still sorted and the window finds it
class DragClip final : public TTimeLineEntity
{
public:
    DragClip(int id, const TTimeRef& start, const TTimeRef& end) : m_id(id) { m_location.set_range(start, end); }
    void move_to_location(const TTimeRef& to) override { m_location.set_range(to, to + (get_location_end() - get_location_start())); }
    int process(TProcessContext&, AudioBus*) T_REALTIME_SAFE
    {
        s_called[s_calledCount++] = m_id;
        return 0;
    }

    const TLocation& location() const T_REALTIME_SAFE override { return m_location; }

private:
    TLocation m_location;
    int m_id;
};

static std::shared_ptr<const TClipSchedule> build_from(const TTimeLineEntityIndex<DragClip>& index)
{
    std::vector<TScheduledClip> entries;
    for (DragClip* clip : index.entities()) {
        entries.push_back(TScheduledClip{clip->location().get_start(), clip->location().get_end(),
                                          TClipProcessCallBack::from_method<DragClip, &DragClip::process>(clip)});
    }
    return TClipSchedule::build(std::move(entries));
}

static void test_drag_without_resort()
{
    DragClip a(1, seconds(0), seconds(5));
    DragClip b(2, seconds(10), seconds(15));
    DragClip c(3, seconds(20), seconds(25));
    TTimeLineEntityIndex<DragClip> index;
    index.insert(&a);
    index.insert(&b);
    index.insert(&c);

    // Dragged past B and C, the index not resorted (the drop has not come)
    a.move_to_location(seconds(30));
    check(index.entities().front() == &a, "drag: the index still has A first (no resort)");
    const auto schedule = build_from(index);
    bool sorted = true;
    for (std::size_t i = 1; i < schedule->entries.size(); ++i) {
        sorted = sorted && !(schedule->entries[i].start < schedule->entries[i - 1].start);
    }
    check(sorted, "drag: the schedule is sorted by start anyway");
    check(window_of(*schedule, seconds(32), seconds(32)) == std::vector<int>{1}, "drag: the window finds A at its new place");
    check(window_of(*schedule, seconds(2), seconds(2)).empty(), "drag: and not at its old place");
}

// An empty track: longest is zero, the window visits nothing, also at the
// ends of the range a cycle can have
static void test_empty()
{
    const auto empty = TClipSchedule::build({});
    check(empty->longest == TTimeRef::zero(), "empty: longest is zero");
    check(window_of(*empty, TTimeRef::zero(), seconds(1)).empty(), "empty: the window visits nothing");
    check(window_of(*empty, TTimeRef::max_length(), TTimeRef::max_length()).empty(), "empty: at the longest time, no overflow");
    check(TClipSchedule{}.longest == TTimeRef::zero(), "a default schedule: longest is zero");
    TTimeLineEntityIndex<DragClip> index;
    check(index.longest() == TTimeRef::zero() && index.window(TTimeRef::zero(), seconds(1)).empty(), "empty index: longest zero, nothing found");
}

static void test_randomised(unsigned seed)
{
    std::printf("randomised: seed %u\n", seed);
    std::mt19937_64 random(seed);
    // Times only through TTimeRef's conversions: random seconds (between
    // frames) and frames at 44.1, 48 and 96 kHz (on a frame)
    auto seconds_between = [&](double maxSeconds) {
        return TTimeRef::seconds_to_timeref(double(random()) / double(std::mt19937_64::max()) * maxSeconds);
    };
    auto any_time = [&](uint64_t maxSeconds) {
        static const uint rates[] = {44100, 48000, 96000};
        const uint kind = uint(random() % 4);
        if (kind == 3) {
            return seconds_between(double(maxSeconds));
        }
        return TTimeRef::from_frames(uint64_t(random() % (maxSeconds * rates[kind])), rates[kind]);
    };
    for (int round = 0; round < 1000; ++round) {
        std::vector<std::unique_ptr<FakeClip>> storage;
        std::vector<FakeClip*> clips;
        const int count = int(random() % 50);
        for (int i = 0; i < count; ++i) {
            const TTimeRef start = any_time(600);
            const TTimeRef end = start + any_time(90);
            storage.push_back(std::make_unique<FakeClip>(FakeClip{i, start, end}));
            clips.push_back(storage.back().get());
        }
        for (int step = 0; step < 5; ++step) {
            auto schedule = build(clips);
            if (!agrees(*schedule, clips)) {
                std::printf("FAILED: randomised, the schedule against the clips (seed %u, round %d)\n", seed, round);
                ++failures;
                return;
            }
            for (int r = 0; r < 50; ++r) {
                const TTimeRef low = any_time(700);
                const TTimeRef high = low + any_time(1);
                if (window_of(*schedule, low, high) != brute_force(clips, low, high)) {
                    std::printf("FAILED: randomised, the window against brute force (seed %u, round %d)\n", seed, round);
                    ++failures;
                    return;
                }
            }
            // A move, given in the old order, then a new schedule
            if (!clips.empty()) {
                clips[std::size_t(random() % clips.size())]->move_to(any_time(600));
            }
        }
    }
    std::printf("randomised: 1000 clip sets, 5 builds each, 50 windows per build: as brute force\n");
}

int main(int argc, char** argv)
{
    const unsigned seed = argc > 1 ? unsigned(std::strtoul(argv[1], nullptr, 10)) : 20261112u;

    test_fixed_cases();
    test_drag_without_resort();
    test_empty();
    test_randomised(seed);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip schedule tests passed\n");
    return 0;
}
