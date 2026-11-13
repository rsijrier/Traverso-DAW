// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TTimeLineIndex and its hand-written search
// (timeline_first_at_or_after), with a small fake entity: the fixed cases
// (empty, all before, all after, exactly at a bound, equal starts, the
// example of the header) and a randomised comparison with a brute-force
// check of every entity: random sets and ranges, period sizes and sample
// rates, ranges given as low/high whatever the direction, a loop jump as two
// ranges, entities on frame boundaries and between them (times only through
// TTimeRef's conversions). Seeded: the seed is printed, and
// "traverso_timeline_index_test <seed>" replays a run.

#include "TTimeLineIndex.h"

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

class FakeEntity final : public TTimeLineEntity
{
public:
    FakeEntity(const TTimeRef& start, const TTimeRef& end) { m_location.set_range(start, end); }
    void move_to_location(const TTimeRef& location) override
    {
        m_location.set_range(location, location + (get_location_end() - get_location_start()));
    }
    void set_range(const TTimeRef& start, const TTimeRef& end) { m_location.set_range(start, end); }
};

static TTimeRef seconds(double s)
{
    return TTimeRef::seconds_to_timeref(s);
}

// What the window must give: every entity whose range meets [low, high],
// inclusive at both edges, in the index's order
static std::vector<FakeEntity*> brute_force(const TTimeLineIndex<FakeEntity>& index, const TTimeRef& low,
                                            const TTimeRef& high)
{
    std::vector<FakeEntity*> found;
    for (FakeEntity* entity : index.entities()) {
        if (entity->get_location_start() <= high && entity->get_location_end() >= low) {
            found.push_back(entity);
        }
    }
    return found;
}

static void test_fixed_cases()
{
    TTimeLineIndex<FakeEntity> index;
    check(index.window(seconds(0), seconds(10)).empty() && index.longest() == TTimeRef::zero(), "empty index: nothing found");

    FakeEntity a(seconds(0), seconds(30));
    FakeEntity b(seconds(10), seconds(12));
    FakeEntity c(seconds(20), seconds(25));
    FakeEntity d(seconds(40), seconds(45));
    index.insert(&d);
    index.insert(&b);
    index.insert(&a);
    index.insert(&c);
    check(index.entities() == std::vector<FakeEntity*>{&a, &b, &c, &d}, "insert: sorted by start");
    check(index.longest() == seconds(30), "longest: A's 30 s");

    // The example of the header: at 26 s only A
    check(index.window(seconds(26), seconds(26)) == std::vector<FakeEntity*>{&a}, "at 26 s: A only");
    // All after the range, all before it
    check(index.window(seconds(-10), seconds(-1)).empty(), "range before every entity: nothing");
    check(index.window(seconds(50), seconds(60)).empty(), "range after every entity: nothing");
    // Exactly at a bound: generous, both edges count
    check(index.window(seconds(45), seconds(46)) == std::vector<FakeEntity*>{&d}, "range starting at D's end: D");
    check(index.window(seconds(39), seconds(40)) == std::vector<FakeEntity*>{&d}, "range ending at D's start: D");
    check(index.window(seconds(12), seconds(12)) == std::vector<FakeEntity*>{&a, &b}, "a point at B's end: A and B");

    // Several with the same start keep the order in which they came
    FakeEntity e(seconds(10), seconds(11));
    FakeEntity f(seconds(10), seconds(50));
    index.insert(&e);
    index.insert(&f);
    check(index.entities() == std::vector<FakeEntity*>{&a, &b, &e, &f, &c, &d}, "equal starts: in the order they came");
    check(index.longest() == seconds(40), "longest: F's 40 s");
    check(index.window(seconds(46), seconds(47)) == std::vector<FakeEntity*>{&f}, "a long one starting earlier: F");

    // Trimmed longer: the longest follows on resort()
    c.set_range(seconds(20), seconds(80));
    index.resort();
    check(index.longest() == seconds(60), "trimmed longer: longest 60 s");
    check(index.window(seconds(70), seconds(70)) == std::vector<FakeEntity*>{&c}, "trimmed longer: found far after its start");

    // The latest end, not the end of the last-starting one: C (20..80 s,
    // trimmed) ends after D (40..45 s), the last in the order
    check(index.entities().back() == &d && index.latest_end() == seconds(80), "latest end: C trimmed to 80 s, not D's 45 s");
    FakeEntity late(seconds(90), seconds(91));
    FakeEntity longEarly(seconds(5), seconds(200));
    index.insert(&late);
    index.insert(&longEarly);
    check(index.entities().back() == &late && index.latest_end() == seconds(200),
          "latest end: a long clip that starts earlier ends later than the last one");
    index.remove(&late);
    index.remove(&longEarly);
    check(TTimeLineIndex<FakeEntity>().latest_end() == TTimeRef::zero(), "latest end: zero without entities");

    // Moved: back in order
    a.move_to_location(seconds(100));
    index.resort();
    check(index.entities().back() == &a, "moved to the end: last");
    index.remove(&a);
    check(!index.contains(&a) && index.size() == 5, "removed");
}

static void test_search()
{
    // timeline_first_at_or_after() against std::lower_bound on plain times,
    // frames at 48 kHz, the key also before the first
    std::mt19937 random(7);
    const TTimeRef fifty = TTimeRef::from_frames(uint64_t(50), 48000);
    for (int round = 0; round < 2000; ++round) {
        std::vector<TTimeRef> starts(random() % 40);
        for (TTimeRef& start : starts) {
            start = TTimeRef::from_frames(uint64_t(random() % 1000), 48000);
        }
        std::sort(starts.begin(), starts.end());
        const TTimeRef key = TTimeRef::from_frames(uint64_t(random() % 1100), 48000) - fifty;
        const std::size_t found = timeline_first_at_or_after(starts.data(), starts.size(), key,
                                                             [](const TTimeRef& t) { return t; });
        const std::size_t expected = std::size_t(std::lower_bound(starts.begin(), starts.end(), key) - starts.begin());
        if (found != expected) {
            check(false, "the search: as std::lower_bound");
            return;
        }
    }
}

// One random set of entities and many ranges, at a rate and a period size.
// Times only through TTimeRef's own conversions: on a frame of the rate
// (from_frames()) half of the time, else random seconds
// (seconds_to_timeref()), which lie between frames
static bool random_round(std::mt19937_64& random, uint rate, uint period)
{
    auto frames = [&](uint64_t maxSeconds) { return TTimeRef::from_frames(uint64_t(random() % (maxSeconds * rate)), rate); };
    auto seconds_between = [&](double maxSeconds) {
        return TTimeRef::seconds_to_timeref(double(random()) / double(std::mt19937_64::max()) * maxSeconds);
    };
    auto random_time = [&](uint64_t maxSeconds, bool onFrame) { return onFrame ? frames(maxSeconds) : seconds_between(double(maxSeconds)); };

    // A QObject inside: not movable, so each on its own
    std::vector<std::unique_ptr<FakeEntity>> storage;
    const int count = int(random() % 60);
    for (int i = 0; i < count; ++i) {
        const bool onFrame = random() % 2;
        const TTimeRef start = random_time(600, onFrame);
        // Lengths from one frame to minutes, some zero
        const int lengthKind = int(random() % 4);
        const TTimeRef length = lengthKind == 0   ? TTimeRef::zero()
                                : lengthKind == 1 ? TTimeRef::from_frames(uint64_t(1 + random() % 64), rate)
                                                  : seconds_between(120.0);
        storage.push_back(std::make_unique<FakeEntity>(start, start + length));
    }
    TTimeLineIndex<FakeEntity> index;
    for (const auto& entity : storage) {
        index.insert(entity.get());
    }

    const TTimeRef periodTime = TTimeRef::from_frames(nframes_t(period), rate);
    for (int r = 0; r < 200; ++r) {
        // A cycle's range: a period from a frame boundary, given as low/high
        // also when the playback runs backwards (the caller swaps)
        const TTimeRef a = frames(620);
        const bool reverse = random() % 4 == 0;
        TTimeRef low = reverse ? a - periodTime : a;
        TTimeRef high = reverse ? a : a + periodTime;
        if (high < low) {
            std::swap(low, high);
        }
        if (index.window(low, high) != brute_force(index, low, high)) {
            return false;
        }

        // A loop jump inside the cycle: two ranges, searched one after the other
        const TTimeRef loopStart = frames(600);
        const TTimeRef split = TTimeRef::from_frames(uint64_t(random() % (period + 1)), rate);
        const TTimeRef firstHigh = low + split;
        const TTimeRef secondHigh = loopStart + periodTime - split;
        if (index.window(low, firstHigh) != brute_force(index, low, firstHigh)
            || index.window(loopStart, secondHigh) != brute_force(index, loopStart, secondHigh)) {
            return false;
        }
    }

    // A move and a trim, then the same comparison
    if (!storage.empty()) {
        FakeEntity& moved = *storage[std::size_t(random() % storage.size())];
        moved.move_to_location(random_time(600, false));
        index.resort();
        FakeEntity& trimmed = *storage[std::size_t(random() % storage.size())];
        trimmed.set_range(trimmed.get_location_start(), trimmed.get_location_start() + seconds_between(300.0));
        index.resort();
        const TTimeRef low = frames(600);
        const TTimeRef high = low + periodTime;
        if (index.window(low, high) != brute_force(index, low, high)) {
            return false;
        }
    }
    return true;
}

static void test_randomised(unsigned seed)
{
    std::printf("randomised: seed %u\n", seed);
    std::mt19937_64 random(seed);
    int rounds = 0;
    for (uint rate : {44100u, 48000u, 96000u}) {
        for (uint period : {32u, 64u, 256u, 1024u, 4096u}) {
            for (int i = 0; i < 200; ++i) {
                ++rounds;
                if (!random_round(random, rate, period)) {
                    std::printf("FAILED: randomised, against brute force (seed %u, rate %u, period %u, round %d)\n", seed,
                                rate, period, i);
                    ++failures;
                    return;
                }
            }
        }
    }
    std::printf("randomised: %d sets, each 200 ranges and 200 loop pairs: as brute force\n", rounds);
}

int main(int argc, char** argv)
{
    const unsigned seed = argc > 1 ? unsigned(std::strtoul(argv[1], nullptr, 10)) : 20261112u;

    test_fixed_cases();
    test_search();
    test_randomised(seed);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all timeline index tests passed\n");
    return 0;
}
