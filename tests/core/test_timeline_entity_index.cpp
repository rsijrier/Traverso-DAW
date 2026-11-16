// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TTimeLineEntityIndex and its search, with a small fake
// entity.
//
// Fixed cases: empty, all before, all after, exactly at a bound, equal
// starts, the example of the header, the latest end; ranges and points
// (start = end) in one index through the base, TTimeLineEntity.
//
// Random cases, against a brute force over every entity:
//   - random sets and ranges, at several period sizes and sample rates;
//   - ranges given as low/high whatever the play direction;
//   - a loop jump as two ranges;
//   - entities on frame boundaries and between them.
//
// And the track's old linear searches against the index's searches.
// Seeded: the seed is printed, and "traverso_timeline_entity_index_test
// <seed>" replays a run. Times only through TTimeRef's conversions.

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

class FakeEntity final : public TTimeLineEntity
{
public:
    FakeEntity(const TTimeRef& start, const TTimeRef& end) { m_location.set_range(start, end); }
    void move_to_location(const TTimeRef& location) override
    {
        m_location.set_range(location, location + (get_location_end() - get_location_start()));
    }
    void set_range(const TTimeRef& start, const TTimeRef& end) { m_location.set_range(start, end); }
    const TLocation& location() const T_REALTIME_SAFE override { return m_location; }

private:
    TLocation m_location;
};

// A point, start = end: a marker's shape
class FakePoint final : public TTimeLineEntity
{
public:
    explicit FakePoint(const TTimeRef& at) { m_location.set_range(at, at); }
    void move_to_location(const TTimeRef& location) override { m_location.set_range(location, location); }
    const TLocation& location() const T_REALTIME_SAFE override { return m_location; }

private:
    TLocation m_location;
};

static TTimeRef seconds(double s)
{
    return TTimeRef::seconds_to_timeref(s);
}

// What the window must give: every entity whose range meets [low, high],
// inclusive at both edges, in the index's order
static std::vector<FakeEntity*> brute_force(const TTimeLineEntityIndex<FakeEntity>& index, const TTimeRef& low,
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
    TTimeLineEntityIndex<FakeEntity> index;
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
    check(TTimeLineEntityIndex<FakeEntity>().latest_end() == TTimeRef::zero(), "latest end: zero without entities");

    // Moved: back in order
    a.move_to_location(seconds(100));
    index.resort();
    check(index.entities().back() == &a, "moved to the end: last");
    index.remove(&a);
    check(!index.contains(&a) && index.size() == 5, "removed");
}

static void test_search()
{
    // TTimeLineSearch::first_at_or_after() against std::lower_bound on plain times,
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
        const std::size_t found = TTimeLineSearch::first_at_or_after(starts.data(), starts.size(), key,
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
    TTimeLineEntityIndex<FakeEntity> index;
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

// The track's GUI searches as they were (TAudioTrack::get_clip_after(),
// get_clip_before(), get_clip_at_location() before 2026-11-13: linear over
// the sorted clips), against the index's searches that replace them
static FakeEntity* old_clip_after(const TTimeLineEntityIndex<FakeEntity>& index, const TTimeRef& pos)
{
    for (FakeEntity* clip : index.entities()) {
        if (clip->get_location_start() > pos) {
            return clip;
        }
    }
    return nullptr;
}

static FakeEntity* old_clip_before(const TTimeLineEntityIndex<FakeEntity>& index, const TTimeRef& pos)
{
    TTimeRef shortestDistance = TTimeRef::max_length();
    FakeEntity* nearest = nullptr;
    for (FakeEntity* clip : index.entities()) {
        if (clip->get_location_start() < pos) {
            TTimeRef diff = pos - clip->get_location_start();
            if (diff < shortestDistance) {
                shortestDistance = diff;
                nearest = clip;
            }
        }
    }
    return nearest;
}

static FakeEntity* old_clip_at_location(const TTimeLineEntityIndex<FakeEntity>& index, const TTimeRef& location)
{
    for (FakeEntity* clip : index.entities()) {
        if (clip->get_location_start() < location && clip->get_location_end() > location) {
            return clip;
        }
    }
    return nullptr;
}

// after(), before(), ending_at(), starting_at()
static void test_neighbours_and_edges()
{
    // In the order: A 0..10, F 5..10, B 10..20, C 10..15 (B's start, after
    // it), E 15..25, D 20..30
    FakeEntity a(seconds(0), seconds(10));
    FakeEntity f(seconds(5), seconds(10));
    FakeEntity b(seconds(10), seconds(20));
    FakeEntity c(seconds(10), seconds(15));
    FakeEntity e(seconds(15), seconds(25));
    FakeEntity d(seconds(20), seconds(30));
    TTimeLineEntityIndex<FakeEntity> index;
    for (FakeEntity* entity : {&a, &b, &c, &d, &e, &f}) {
        index.insert(entity);
    }

    check(index.after(&a) == &f && index.after(&f) == &b, "after(): the next in the order");
    check(index.after(&b) == &c, "after(): also at an equal start");
    check(index.after(&d) == nullptr, "after(): none after the last");
    check(index.before(&c) == &b, "before(): also at an equal start");
    check(index.before(&e) == &c && index.before(&b) == &f, "before(): the previous in the order");
    check(index.before(&a) == nullptr, "before(): none before the first");

    check(index.ending_at(seconds(10)) == &a, "ending_at(): of two that end there the first in the order");
    check(index.ending_at(seconds(15)) == &c && index.ending_at(seconds(30)) == &d, "ending_at(): the one that ends there");
    check(index.ending_at(seconds(12)) == nullptr, "ending_at(): none ends there");
    check(index.starting_at(seconds(10)) == &b, "starting_at(): of two that start there the first in the order");
    check(index.starting_at(seconds(20)) == &d && index.starting_at(seconds(0)) == &a, "starting_at(): the one that starts there");
    check(index.starting_at(seconds(12)) == nullptr, "starting_at(): none starts there");

    // Two touching clips with a short one over their cut: the neighbour in
    // the order is the short one, the edges are the touching ones
    FakeEntity left(seconds(100), seconds(110));
    FakeEntity right(seconds(110), seconds(120));
    FakeEntity over(seconds(109), seconds(111));
    TTimeLineEntityIndex<FakeEntity> cut;
    for (FakeEntity* entity : {&left, &right, &over}) {
        cut.insert(entity);
    }
    check(cut.after(&left) == &over && cut.before(&right) == &over, "a short clip over the cut is the neighbour in the order");
    check(cut.starting_at(left.get_location_end()) == &right, "starting_at(the left one's end): the right one, past the short one");
    check(cut.ending_at(right.get_location_start()) == &left, "ending_at(the right one's start): the left one, past the short one");
}

// The index through the base (doc/design/timeline-contract-work-order.md,
// step 7): ranges and points in one index of TTimeLineEntity, every search
// through the contract's location(). Under Clang the walk's checked lambdas
// call the virtual location(), so this also checks that its real-time mark
// on the base declaration is enough
static void test_through_the_base()
{
    FakeEntity range(seconds(10), seconds(20));
    FakePoint early(seconds(5));
    FakePoint inside(seconds(15));
    FakePoint atEnd(seconds(20));
    FakePoint late(seconds(30));

    TTimeLineEntityIndex<TTimeLineEntity> index;
    for (TTimeLineEntity* entity : std::vector<TTimeLineEntity*>{&late, &range, &inside, &early, &atEnd}) {
        index.insert(entity);
    }
    using Found = std::vector<TTimeLineEntity*>;
    check(index.entities() == Found{&early, &range, &inside, &atEnd, &late}, "through the base: ranges and points sorted by start");
    check(index.longest() == seconds(10), "through the base: a point has no length, the range is the longest");

    check(index.window(seconds(15), seconds(15)) == Found{&range, &inside}, "window at a point inside the range: the range and the point");
    check(index.window(seconds(20), seconds(20)) == Found{&range, &atEnd}, "window at the range's end: the range and the point there");
    check(index.window(seconds(21), seconds(29)).empty(), "window between the range and a point: nothing");
    check(index.window(seconds(30), seconds(30)) == Found{&late}, "window exactly at a point: the point");
    check(index.window(seconds(0), seconds(40)) == Found{&early, &range, &inside, &atEnd, &late}, "window over everything: all, in order");

    check(index.first_covering(seconds(15)) == &range, "first_covering(): the range; a point covers nothing");
    check(index.first_covering(seconds(5)) == nullptr, "first_covering(): a point alone covers nothing");
    check(index.ending_at(seconds(20)) == &range, "ending_at(): the range first, then the point that ends there");
    check(index.ending_at(seconds(5)) == &early, "ending_at(): a point ends where it starts");
    check(index.starting_at(seconds(20)) == &atEnd, "starting_at(): the point at the range's end");
    check(index.first_starting_after(seconds(15)) == &atEnd, "first_starting_after(): not the point at t itself");
    check(index.last_starting_before(seconds(15)) == &range, "last_starting_before(): the range, not the point at t");
    check(index.latest_end() == seconds(30), "latest_end(): the last point");
    check(index.after(&range) == &inside && index.before(&inside) == &range, "after() and before() across a range and a point");

    // Moved through the contract, then resorted as the track does
    late.move_to_location(seconds(1));
    range.move_to_location(seconds(12));
    index.resort();
    check(index.entities() == Found{&late, &early, &range, &inside, &atEnd}, "moved through the contract and resorted");
    check(index.window(seconds(21), seconds(22)) == Found{&range}, "the moved range found at its new end");

    index.remove(&inside);
    check(!index.contains(&inside) && index.window(seconds(15), seconds(15)) == Found{&range}, "a point removed");
}

static void test_searches_against_old(unsigned seed)
{
    std::mt19937_64 random(seed + 1);
    auto frames = [&](uint64_t maxSeconds) { return TTimeRef::from_frames(uint64_t(random() % (maxSeconds * 48000)), 48000u); };
    auto seconds_between = [&](double maxSeconds) {
        return TTimeRef::seconds_to_timeref(double(random()) / double(std::mt19937_64::max()) * maxSeconds);
    };
    int queries = 0;
    for (int round = 0; round < 2000; ++round) {
        std::vector<std::unique_ptr<FakeEntity>> storage;
        TTimeLineEntityIndex<FakeEntity> index;
        const int count = int(random() % 40);
        for (int i = 0; i < count; ++i) {
            // Some equal starts and zero lengths on purpose
            const TTimeRef start = (i > 0 && random() % 5 == 0) ? storage.back()->get_location_start()
                                   : (random() % 2 ? frames(300) : seconds_between(300.0));
            const TTimeRef length = random() % 6 == 0 ? TTimeRef::zero() : seconds_between(60.0);
            storage.push_back(std::make_unique<FakeEntity>(start, start + length));
            index.insert(storage.back().get());
        }
        for (int q = 0; q < 50; ++q, ++queries) {
            // Also exactly on a start or an end
            TTimeRef t = frames(320);
            if (!storage.empty() && random() % 3 == 0) {
                const FakeEntity& on = *storage[std::size_t(random() % storage.size())];
                t = random() % 2 ? on.get_location_start() : on.get_location_end();
            }
            if (index.first_starting_after(t) != old_clip_after(index, t)
                || index.last_starting_before(t) != old_clip_before(index, t)
                || index.first_covering(t) != old_clip_at_location(index, t)) {
                std::printf("FAILED: the searches against the old code (seed %u, round %d, query %d)\n", seed, round, q);
                ++failures;
                return;
            }
        }
    }
    std::printf("searches: %d queries on 2000 sets: as the old code\n", queries);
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
    test_neighbours_and_edges();
    test_through_the_base();
    test_searches_against_old(seed);
    test_randomised(seed);

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all timeline index tests passed\n");
    return 0;
}
