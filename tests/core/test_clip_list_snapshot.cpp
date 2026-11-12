// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the clip list's audio-thread side (TClipListSnapshot),
// with a fake clip: which clips a snapshot holds (only those that play), in
// which order, with which range, and its window against a brute-force check
// of every entry. The publish: after a move (also one whose order the GUI
// side has not caught up with, a drag with SyncDuringDrag), the snapshot's
// order and entries agree with the clips' positions and with the view each
// clip publishes in the same transaction. Seeded ("<seed>" replays).
//
// Not covered here: the transaction itself and the audio thread applying it
// (TRtSnapshot, tested where it lives), and the real TAudioClip and
// TAudioTrack (T140, the core headless).

#include "TAudioClipList.h"
#include "TLocation.h"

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

// What the clip list reads of a clip: is_playable() and location(); and the
// view the real clip publishes with it (TAudioClip::ProcessView: start, end)
class FakeClip
{
public:
    FakeClip(const TTimeRef& start, const TTimeRef& end, bool playable = true) : m_playable(playable)
    {
        m_location.set_range(start, end);
    }
    bool is_playable() const { return m_playable; }
    const TLocation& location() const { return m_location; }
    void move_to(const TTimeRef& start) { m_location.set_range(start, start + (m_location.get_end() - m_location.get_start())); }
    void set_playable(bool playable) { m_playable = playable; }

    struct View
    {
        TTimeRef start;
        TTimeRef end;
    };
    View view() const { return View{m_location.get_start(), m_location.get_end()}; }

private:
    TLocation m_location;
    bool      m_playable;
};

using Snapshot = TClipListSnapshot<FakeClip>;

static TTimeRef seconds(double s)
{
    return TTimeRef::seconds_to_timeref(s);
}

static std::vector<FakeClip*> window_of(const Snapshot& snapshot, const TTimeRef& low, const TTimeRef& high)
{
    // The visitor runs in a real-time function: it may not allocate, so it
    // fills a buffer as large as the snapshot
    std::vector<FakeClip*> found(snapshot.entries.size());
    std::size_t count = 0;
    FakeClip** out = found.data();
    snapshot.window(low, high, [out, &count](const Snapshot::Entry& entry) T_REALTIME_SAFE { out[count++] = entry.clip; });
    found.resize(count);
    return found;
}

static std::vector<FakeClip*> brute_force(const Snapshot& snapshot, const TTimeRef& low, const TTimeRef& high)
{
    std::vector<FakeClip*> found;
    for (const Snapshot::Entry& entry : snapshot.entries) {
        if (entry.start <= high && entry.end >= low) {
            found.push_back(entry.clip);
        }
    }
    return found;
}

// The snapshot agrees with the clips: sorted by start, one entry per clip
// that plays, each entry's range the clip's position and its published view
static bool agrees(const Snapshot& snapshot, const std::vector<FakeClip*>& clips)
{
    std::size_t playing = 0;
    for (FakeClip* clip : clips) {
        playing += clip->is_playable() ? 1 : 0;
    }
    if (snapshot.entries.size() != playing) {
        return false;
    }
    TTimeRef longest;
    for (std::size_t i = 0; i < snapshot.entries.size(); ++i) {
        const Snapshot::Entry& entry = snapshot.entries[i];
        if (i > 0 && entry.start < snapshot.entries[i - 1].start) {
            return false;
        }
        if (!entry.clip->is_playable() || entry.start != entry.clip->location().get_start()
            || entry.end != entry.clip->location().get_end() || entry.start != entry.clip->view().start
            || entry.end != entry.clip->view().end) {
            return false;
        }
        longest = std::max(longest, entry.end - entry.start);
    }
    return snapshot.longest == longest;
}

static void test_fixed_cases()
{
    FakeClip a(seconds(0), seconds(30));
    FakeClip b(seconds(10), seconds(12));
    FakeClip c(seconds(20), seconds(25));
    FakeClip d(seconds(40), seconds(45));
    FakeClip recording(seconds(5), seconds(100), false);
    const std::vector<FakeClip*> clips{&a, &b, &recording, &c, &d};

    auto snapshot = Snapshot::build(clips);
    check(agrees(*snapshot, clips), "build: the clips that play, sorted, with their ranges");
    check(window_of(*snapshot, seconds(26), seconds(26)) == std::vector<FakeClip*>{&a}, "at 26 s: A only, the walk stops at D");
    check(window_of(*snapshot, seconds(60), seconds(70)).empty(), "a recording clip is not in the list");
    check(Snapshot::build({})->entries.empty(), "no clips: an empty snapshot");

    // A move that passes another clip: the GUI side's order has not caught up
    // (a drag with SyncDuringDrag), the snapshot sorts itself
    a.move_to(seconds(50));
    snapshot = Snapshot::build(clips);
    check(agrees(*snapshot, clips), "after a move past others: order, entries and views agree");
    check(window_of(*snapshot, seconds(55), seconds(55)) == std::vector<FakeClip*>{&a}, "after the move: found at its new place");
    check(window_of(*snapshot, seconds(1), seconds(2)).empty(), "after the move: not at its old place");

    // The recording finished: it plays, in the same build
    recording.set_playable(true);
    snapshot = Snapshot::build(clips);
    check(agrees(*snapshot, clips) && snapshot->longest == seconds(95), "a finished recording enters the list");
}

static void test_randomised(unsigned seed)
{
    std::printf("randomised: seed %u\n", seed);
    std::mt19937_64 random(seed);
    const qint64 universal = TTimeRef::UNIVERSAL_SAMPLE_RATE;
    for (int round = 0; round < 1000; ++round) {
        std::vector<std::unique_ptr<FakeClip>> storage;
        std::vector<FakeClip*> clips;
        const int count = int(random() % 50);
        for (int i = 0; i < count; ++i) {
            const TTimeRef start(qint64(random() % std::uint64_t(600 * universal)));
            const TTimeRef end(start.universal_frame() + qint64(random() % std::uint64_t(90 * universal)));
            storage.push_back(std::make_unique<FakeClip>(start, end, random() % 5 != 0));
            clips.push_back(storage.back().get());
        }
        for (int step = 0; step < 5; ++step) {
            auto snapshot = Snapshot::build(clips);
            if (!agrees(*snapshot, clips)) {
                std::printf("FAILED: randomised, the snapshot against the clips (seed %u, round %d)\n", seed, round);
                ++failures;
                return;
            }
            for (int r = 0; r < 50; ++r) {
                TTimeRef low(qint64(random() % std::uint64_t(700 * universal)));
                TTimeRef high(low.universal_frame() + qint64(random() % std::uint64_t(universal)));
                if (window_of(*snapshot, low, high) != brute_force(*snapshot, low, high)) {
                    std::printf("FAILED: randomised, the window against brute force (seed %u, round %d)\n", seed, round);
                    ++failures;
                    return;
                }
            }
            // Moves and a change of who plays, then a new snapshot
            if (!clips.empty()) {
                clips[std::size_t(random() % clips.size())]->move_to(TTimeRef(qint64(random() % std::uint64_t(600 * universal))));
                FakeClip* toggled = clips[std::size_t(random() % clips.size())];
                toggled->set_playable(!toggled->is_playable());
            }
        }
    }
    std::printf("randomised: 1000 clip sets, 5 publishes each, 50 windows per publish: as brute force\n");
}

int main(int argc, char** argv)
{
    const unsigned seed = argc > 1 ? unsigned(std::strtoul(argv[1], nullptr, 10)) : 20261112u;

    test_fixed_cases();
    test_randomised(seed);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all clip list snapshot tests passed\n");
    return 0;
}
