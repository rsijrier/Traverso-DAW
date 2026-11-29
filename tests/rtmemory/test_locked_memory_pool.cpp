// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests TLockedMemoryPool (TLockedMemoryPool.h) with the cases it is
// made for. The RAB's buffer is one channel: 256 KiB at 48 kHz, 512 KiB at
// 96 kHz. A clip holds its buffers from 0.85 s before its start until
// 0.51 s after its end (20 blocks ahead, 12 behind).
//
// reserve() growing and shrinking (the margin, two classes, a class out of
// the picture, a project closed, a large project then a small one),
// reserve() beside a user thread, two reserve() calls that meet, the fullest
// region first, take() beside a large reserve() (printed), give_back()
// under an allocator that fails, and the report of a failed lock. A failed map is
// tested apart (test_pool_failed_map.cpp, a test platform layer).
//
// Every case but the thread ones keeps the address ranges of the buffers
// it holds (LiveBuffers) and checks each new buffer against them, so a
// buffer handed out twice, or overlapping another, fails the case in every
// build, also without the pool's asserts.
// - The basics: a class per size, aligned buffers, giving back twice
//   asserts (a child process, Debug only).
// - Two classes alive at once while regions pass between them.
// - Playing through a song of 100 tracks: clips enter and leave the window.
// - A seek from a dense spot (100 stereo tracks) to a sparse one, and back.
// - A rate change, 48 to 96 kHz and back.
// - The GUI's small users and io's RABs at the same time, on two threads:
//   each writes its own pattern into its buffers and checks it before
//   giving them back (and TSan sees the mutex).
// - A user without the audio group: the lock limit of 8 MiB. This case runs
//   last: it lowers the limit for the whole process. Skipped where mlock()
//   ignores the limit (a sanitizer, root, CAP_IPC_LOCK).
//
// Linux only: fork(), /proc and Linux's lock limit.

#include "TLockedMemoryPool.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <new>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <random>
#include <span>
#include <thread>
#include <vector>

#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

// An allocator that can fail every allocation on this thread: give_back()
// must never allocate. A sanitizer brings its own operator new, so the
// replacement (and the test) is left out there; the test is single-threaded
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define T_OWN_ALLOCATOR 0
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define T_OWN_ALLOCATOR 0
#endif
#endif
#ifndef T_OWN_ALLOCATOR
#define T_OWN_ALLOCATOR 1
#endif

#if T_OWN_ALLOCATOR
static thread_local bool t_failAllocations = false;

void* operator new(std::size_t bytes)
{
    if (t_failAllocations) {
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(bytes ? bytes : 1)) {
        return memory;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return operator new(bytes); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
#endif

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

using Buffer = TLockedMemoryPool::Buffer;
using Need = TLockedMemoryPool::Need;

static constexpr std::size_t Region = TLockedMemoryPool::RegionBytes;
static constexpr std::size_t Rab48k = 256 * 1024;
static constexpr std::size_t Rab96k = 512 * 1024;
// A bus channel of 8192 frames: 64 of them in a region
static constexpr std::size_t BusChannel = 8192 * sizeof(float);

// The address ranges of the buffers a case holds. take() fails the case
// when a new buffer overlaps one it holds; give_back() when it gives back
// one it does not hold
class LiveBuffers
{
public:
    explicit LiveBuffers(TLockedMemoryPool& pool)
        : m_pool(pool)
    {
    }

    Buffer take(std::size_t bytes)
    {
        Buffer buffer = m_pool.take(bytes);
        if (!buffer.data) {
            ++m_overlaps;
            return buffer;
        }
        auto next = m_held.lower_bound(buffer.data);
        bool overlaps = next != m_held.end() && next->first < buffer.data + buffer.bytes;
        if (next != m_held.begin()) {
            auto before = std::prev(next);
            overlaps = overlaps || before->first + before->second > buffer.data;
        }
        if (overlaps) {
            ++m_overlaps;
        }
        m_held[buffer.data] = buffer.bytes;
        return buffer;
    }

    void give_back(const Buffer& buffer)
    {
        if (m_held.erase(buffer.data) != 1) {
            ++m_overlaps;
        }
        m_pool.give_back(buffer);
    }

    std::size_t held() const { return m_held.size(); }
    int overlaps() const { return m_overlaps; }

private:
    TLockedMemoryPool& m_pool;
    std::map<std::byte*, std::size_t> m_held;
    int m_overlaps = 0;
};

static std::size_t regions_in_use(const TLockedMemoryPool& pool)
{
    return pool.regions() - pool.free_regions();
}

// The fewest regions that hold this many buffers
static std::size_t regions_needed(std::size_t buffers, std::size_t bytes)
{
    std::size_t perRegion = Region / bytes;
    return (buffers + perRegion - 1) / perRegion;
}

static void test_basics()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    Buffer a = live.take(Rab48k);
    Buffer b = live.take(Rab96k);
    Buffer c = live.take(Rab48k);
    check(a.data && b.data && c.data, "basics: three buffers");
    check(a.sizeClass == c.sizeClass && a.sizeClass != b.sizeClass, "basics: one class per size");
    check(pool.regions() == 2, "basics: one region per class");
    check(reinterpret_cast<std::uintptr_t>(a.data) % Rab48k == 0 && reinterpret_cast<std::uintptr_t>(b.data) % Rab96k == 0,
          "basics: buffers aligned to their size");
    check(c.data == a.data + Rab48k, "basics: the next buffer follows in the same region");

    live.give_back(a);
    Buffer d = live.take(Rab48k);
    check(d.data == a.data, "basics: a buffer given back is handed out again");
    live.give_back(b);
    live.give_back(c);
    live.give_back(d);
    check(live.overlaps() == 0, "basics: no buffer overlaps another");
    check(pool.buffers_in_use() == 0 && pool.free_regions() == 2, "basics: all back, both regions free");
}

static void test_double_give_back()
{
#ifdef NDEBUG
    std::printf("basics: giving back twice asserts: skipped (no asserts in this build)\n");
#else
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        TLockedMemoryPool pool;
        Buffer keep = pool.take(Rab48k);
        Buffer buffer = pool.take(Rab48k);
        pool.give_back(buffer);
        pool.give_back(buffer);
        pool.give_back(keep);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "basics: giving back twice asserts");
#endif
}

// Two classes alive at once: a region the first class empties goes to the
// second while the first still holds buffers in its other regions
static void test_two_classes_share_regions()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    std::vector<Buffer> small;
    for (std::size_t i = 0; i < 3 * Region / Rab48k; ++i) {
        small.push_back(live.take(Rab48k));
    }
    // Empty the first region (its 8 buffers), and half of the second
    for (std::size_t i = 0; i < 8 + 4; ++i) {
        live.give_back(small[i]);
    }
    small.erase(small.begin(), small.begin() + 8 + 4);
    check(pool.free_regions() == 1, "two classes: the emptied region is free, the half-used one is kept");

    std::vector<Buffer> large;
    for (std::size_t i = 0; i < Region / Rab96k; ++i) {
        large.push_back(live.take(Rab96k));
    }
    check(pool.regions() == 3 && pool.free_regions() == 0, "two classes: the second class takes the freed region, none new");

    // The first class grows again into its own half-used region, not into
    // the second class's
    for (int i = 0; i < 4; ++i) {
        small.push_back(live.take(Rab48k));
    }
    check(pool.regions() == 3, "two classes: the first class refills its half-used region");
    small.push_back(live.take(Rab48k));
    check(pool.regions() == 4, "two classes: past its own regions the first class maps a new one");

    check(live.overlaps() == 0, "two classes: no buffer of one class overlaps a buffer of the other");
    for (const Buffer& buffer : small) {
        live.give_back(buffer);
    }
    for (const Buffer& buffer : large) {
        live.give_back(buffer);
    }
    check(pool.free_regions() == 4, "two classes: all back, every region free");
}

// A clip on the timeline, in tenths of a second, and the buffers it holds
// while it is inside the window
struct Clip
{
    int start = 0;
    int end = 0;
    int channels = 1;
    std::vector<Buffer> held;

    bool in_window(int position) const { return position >= start - 9 && position < end + 5; }
};

// 100 tracks of clips of 5 to 90 s, with gaps of 0 to 20 s; seven in ten
// stereo
static std::vector<Clip> make_song(unsigned seed, int lengthTenths)
{
    std::mt19937 random(seed);
    std::vector<Clip> clips;
    for (int track = 0; track < 100; ++track) {
        int position = int(random() % 200);
        while (position < lengthTenths) {
            Clip clip;
            clip.start = position;
            clip.end = position + 50 + int(random() % 850);
            clip.channels = random() % 10 < 7 ? 2 : 1;
            clips.push_back(clip);
            position = clip.end + int(random() % 200);
        }
    }
    return clips;
}

// io's work at one position: the clips that left give their buffers back,
// the clips that came in take theirs
static void move_to(LiveBuffers& live, std::vector<Clip>& clips, int position)
{
    for (Clip& clip : clips) {
        bool inside = clip.in_window(position);
        if (inside && clip.held.empty()) {
            for (int channel = 0; channel < clip.channels; ++channel) {
                clip.held.push_back(live.take(Rab48k));
            }
        } else if (!inside && !clip.held.empty()) {
            for (const Buffer& buffer : clip.held) {
                live.give_back(buffer);
            }
            clip.held.clear();
        }
    }
}

static void test_playing_through_a_song()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    constexpr int Length = 10 * 60 * 10;
    std::vector<Clip> clips = make_song(7, Length);

    std::size_t peak = 0;
    std::size_t mostExtra = 0;
    std::size_t mostExtraAtEnd = 0;
    std::size_t extraSum = 0;
    std::size_t steps = 0;
    for (int position = 0; position < Length + 1000; ++position) {
        move_to(live, clips, position);
        peak = std::max(peak, live.held());
        std::size_t extra = regions_in_use(pool) - regions_needed(live.held(), Rab48k);
        if (position < Length) {
            mostExtra = std::max(mostExtra, extra);
            extraSum += extra;
            ++steps;
        } else {
            mostExtraAtEnd = std::max(mostExtraAtEnd, extra);
        }
    }
    std::printf("song: %zu clips, at most %zu buffers at once, %zu regions made; while playing at most %zu regions more "
                "than needed, %.1f on average; as the song ends at most %zu more\n",
                clips.size(), peak, pool.regions(), mostExtra, double(extraSum) / double(steps), mostExtraAtEnd);
    check(live.overlaps() == 0, "song: no buffer handed out twice or overlapping another");
    // Measured on this song, as guards against a worse choice of region
    // (not guarantees of the pool): the regions made equal the peak's need;
    // while it plays 1.4 regions more than needed on average and 5 at most
    // (of about 20). A buffer handed out is never moved, so as the clips run
    // out at the end their last buffers stay spread (13 more than needed)
    check(pool.regions() == regions_needed(peak, Rab48k), "song: the regions made are what the peak needs (measured)");
    check(double(extraSum) / double(steps) <= 2.0, "song: while playing, on average at most two regions more than needed (measured)");
    check(mostExtra <= 5, "song: while playing, at most five regions more than needed (measured)");
    check(pool.buffers_in_use() == 0 && pool.free_regions() == pool.regions(), "song: at the end every region is free");
}

static void test_seek_dense_to_sparse()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    std::mt19937 random(11);

    // The dense spot: 100 stereo tracks play. Three stereo clips are long and
    // also play at the sparse spot
    std::vector<Buffer> dense;
    for (int i = 0; i < 200; ++i) {
        dense.push_back(live.take(Rab48k));
    }
    std::size_t made = pool.regions();
    check(made == 25 && regions_in_use(pool) == 25, "seek: 100 stereo tracks hold 25 regions");

    // The seek: io gives back the buffers of the clips that do not play at
    // the target, in the order of its requests
    std::shuffle(dense.begin(), dense.end(), random);
    std::vector<Buffer> staying(dense.begin(), dense.begin() + 6);
    for (std::size_t i = 6; i < dense.size(); ++i) {
        live.give_back(dense[i]);
    }
    std::printf("seek: after the seek, 6 buffers stay in %zu regions\n", regions_in_use(pool));
    check(regions_in_use(pool) <= 6, "seek: only the regions of the staying buffers are held");

    // Playing on at the sparse spot: clips come and go, never more than 14
    // buffers at once
    std::vector<Buffer> sparse;
    std::size_t mostHeld = 0;
    for (int round = 0; round < 2000; ++round) {
        if (sparse.size() < 14 && (sparse.empty() || random() % 2 == 0)) {
            sparse.push_back(live.take(Rab48k));
        } else {
            std::size_t i = random() % sparse.size();
            live.give_back(sparse[i]);
            sparse[i] = sparse.back();
            sparse.pop_back();
        }
        mostHeld = std::max(mostHeld, regions_in_use(pool));
    }
    std::printf("seek: playing at the sparse spot holds at most %zu regions\n", mostHeld);
    check(mostHeld <= 6 + 2, "seek: the sparse spot fills the staying buffers' regions");
    check(pool.regions() == made, "seek: the sparse spot maps no new region");

    // The seek back: the dense spot again
    for (const Buffer& buffer : sparse) {
        live.give_back(buffer);
    }
    sparse.clear();
    for (std::size_t i = staying.size(); i < 200; ++i) {
        staying.push_back(live.take(Rab48k));
    }
    check(pool.regions() == made, "seek: back at the dense spot, no new region");
    for (const Buffer& buffer : staying) {
        live.give_back(buffer);
    }
    check(live.overlaps() == 0, "seek: no buffer handed out twice or overlapping another");
}

static void test_rate_change()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    std::vector<Buffer> buffers;
    for (int i = 0; i < 200; ++i) {
        buffers.push_back(live.take(Rab48k));
    }
    check(pool.regions() == 25, "rate change: 100 stereo tracks at 48 kHz, 25 regions");

    // The stop: every buffer back. The start at 96 kHz: buffers twice as large
    for (const Buffer& buffer : buffers) {
        live.give_back(buffer);
    }
    buffers.clear();
    check(pool.free_regions() == 25, "rate change: at the stop every region is free");
    for (int i = 0; i < 200; ++i) {
        buffers.push_back(live.take(Rab96k));
    }
    check(pool.regions() == 50, "rate change: at 96 kHz the 25 regions are reused and 25 added");

    // And back to 48 kHz: half the regions stay free, none is made
    for (const Buffer& buffer : buffers) {
        live.give_back(buffer);
    }
    buffers.clear();
    for (int i = 0; i < 200; ++i) {
        buffers.push_back(live.take(Rab48k));
    }
    check(pool.regions() == 50 && pool.free_regions() == 25, "rate change: back at 48 kHz, 25 regions free, none made");
    for (const Buffer& buffer : buffers) {
        live.give_back(buffer);
    }
    check(live.overlaps() == 0, "rate change: no buffer handed out twice or overlapping another");
}

// The three places a pattern is written in a buffer: its start, middle and end
static void mark(const Buffer& buffer, std::uint64_t value)
{
    std::memcpy(buffer.data, &value, sizeof value);
    std::memcpy(buffer.data + buffer.bytes / 2, &value, sizeof value);
    std::memcpy(buffer.data + buffer.bytes - sizeof value, &value, sizeof value);
}

static bool marked(const Buffer& buffer, std::uint64_t value)
{
    std::uint64_t first = 0, middle = 0, last = 0;
    std::memcpy(&first, buffer.data, sizeof first);
    std::memcpy(&middle, buffer.data + buffer.bytes / 2, sizeof middle);
    std::memcpy(&last, buffer.data + buffer.bytes - sizeof last, sizeof last);
    return first == value && middle == value && last == value;
}

// One thread's use of the pool: takes and gives back at random, holding at
// most mostHeld buffers of bytes each. Returns the buffers whose pattern
// another thread overwrote
static int use_pool(TLockedMemoryPool& pool, std::uint64_t pattern, unsigned seed, std::size_t bytes, std::size_t mostHeld)
{
    std::mt19937 random(seed);
    std::vector<Buffer> held;
    std::vector<std::uint64_t> values;
    int overwritten = 0;
    for (std::uint64_t round = 0; round < 20000; ++round) {
        if (held.empty() || (held.size() < mostHeld && random() % 2 == 0)) {
            Buffer buffer = pool.take(bytes);
            mark(buffer, pattern + round);
            held.push_back(buffer);
            values.push_back(pattern + round);
        } else {
            std::size_t i = random() % held.size();
            if (!marked(held[i], values[i])) {
                ++overwritten;
            }
            pool.give_back(held[i]);
            held[i] = held.back();
            values[i] = values.back();
            held.pop_back();
            values.pop_back();
        }
    }
    for (std::size_t i = 0; i < held.size(); ++i) {
        if (!marked(held[i], values[i])) {
            ++overwritten;
        }
        pool.give_back(held[i]);
    }
    return overwritten;
}

static void test_gui_and_io_threads()
{
    TLockedMemoryPool pool;
    std::atomic<int> overwritten{0};
    // The GUI makes and drops bus channels; io lends and takes RABs
    std::thread gui([&] { overwritten += use_pool(pool, std::uint64_t(1) << 40, 1u, BusChannel, 128); });
    std::thread io([&] { overwritten += use_pool(pool, std::uint64_t(2) << 40, 2u, Rab48k, 48); });
    gui.join();
    io.join();
    check(overwritten.load() == 0, "two threads: no buffer held by both");
    check(pool.buffers_in_use() == 0 && pool.free_regions() == pool.regions(), "two threads: all back, every region free");
}

// The whole picture of needs, as the GUI sends it through io
static TLockedMemoryPool::ReserveResult reserve(TLockedMemoryPool& pool, std::initializer_list<TLockedMemoryPool::Need> needs)
{
    return pool.reserve(std::span<const TLockedMemoryPool::Need>(needs.begin(), needs.size()));
}

// reserve(): the need sets the regions both ways, in steps of a region,
// with one region of margin; only free regions go back to the system
static void test_reserve_grows_and_shrinks()
{
    TLockedMemoryPool pool;
    LiveBuffers live(pool);
    // 40 buffers of 256 KiB are 5 regions, plus the margin
    check(reserve(pool, {{Rab48k, 40}}).notMapped == 0, "reserve: all regions mapped");
    check(pool.target_regions() == 6 && pool.regions() == 6 && pool.free_regions() == 6, "reserve: grows to the need plus one region");
    std::vector<Buffer> buffers;
    for (int i = 0; i < 40; ++i) {
        buffers.push_back(live.take(Rab48k));
    }
    check(pool.regions() == 6, "reserve: taking what was reserved maps nothing");

    // A smaller need while 24 buffers (3 regions) are still in use
    for (int i = 0; i < 16; ++i) {
        live.give_back(buffers.back());
        buffers.pop_back();
    }
    reserve(pool, {{Rab48k, 8}});
    check(pool.target_regions() == 2, "reserve: the target follows the smaller need");
    check(pool.regions() == 3 && pool.free_regions() == 0, "reserve: regions in use stay, the free ones above the target go");
    for (const Buffer& buffer : buffers) {
        live.give_back(buffer);
    }
    buffers.clear();
    reserve(pool, {{Rab48k, 8}});
    check(pool.regions() == 2, "reserve: once given back, they go down to the target");

    // Two classes in one picture: the target is the sum of their regions,
    // plus the margin; equal sizes add up (a playback and a record RAB)
    reserve(pool, {{Rab48k, 8}, {Rab96k, 4}});
    check(pool.target_regions() == 1 + 1 + 1 && pool.regions() == 3, "reserve: two classes add up");
    reserve(pool, {{Rab48k, 8}, {Rab48k, 8}});
    check(pool.target_regions() == 2 + 1, "reserve: equal sizes add up");

    // A rate change: the old class falls out of the picture
    reserve(pool, {{Rab96k, 4}});
    check(pool.target_regions() == 1 + 1, "reserve: a class not in the picture needs nothing");

    // A project closed: an empty picture, the margin stays
    reserve(pool, {});
    check(pool.target_regions() == 1 && pool.regions() == 1, "reserve: a project closed leaves the margin");

    // After a large project, a small one gives the locked memory back
    reserve(pool, {{Rab48k, 400}});
    check(pool.regions() == 51, "reserve: a large project, 51 regions");
    reserve(pool, {{Rab48k, 16}});
    check(pool.regions() == 3, "reserve: a small one after it gives 48 back");
    check(live.overlaps() == 0, "reserve: no buffer overlaps another");
}

// reserve() on io's worker while another thread takes and gives back: a
// fixed number of reserve() calls, so the test's length is bounded
static void test_reserve_beside_users()
{
    TLockedMemoryPool pool;
    std::atomic<int> overwritten{0};
    std::thread user([&] { overwritten += use_pool(pool, std::uint64_t(3) << 40, 3u, Rab48k, 64); });
    std::mt19937 random(9);
    for (int i = 0; i < 200; ++i) {
        reserve(pool, {{Rab48k, random() % 200}});
    }
    user.join();
    reserve(pool, {});
    check(overwritten.load() == 0, "reserve beside users: no buffer held by two");
    check(pool.buffers_in_use() == 0 && pool.regions() == 1, "reserve beside users: all back, down to the margin");
}

// take() beside a large reserve() (mapping and unmapping 50 regions at a
// time), measured and printed. Whether a map runs outside the mutex is tested
// without a clock in test_pool_failed_map.cpp
static void test_take_beside_a_large_reserve()
{
    using Clock = std::chrono::steady_clock;
    TLockedMemoryPool pool;
    // The time of one region, measured alone: the worst of 20
    Clock::duration oneRegion{};
    for (int i = 0; i < 20; ++i) {
        const auto start = Clock::now();
        reserve(pool, {{Rab48k, 8 * std::size_t(i + 1)}});
        oneRegion = std::max(oneRegion, Clock::now() - start);
    }
    reserve(pool, {});

    std::atomic<bool> done{false};
    std::thread io([&] {
        for (int round = 0; round < 10; ++round) {
            reserve(pool, {{Rab48k, 400}});
            reserve(pool, {});
        }
        done.store(true);
    });
    Clock::duration longestTake{};
    long takes = 0;
    while (!done.load()) {
        const auto start = Clock::now();
        Buffer buffer = pool.take(Rab96k);
        longestTake = std::max(longestTake, Clock::now() - start);
        pool.give_back(buffer);
        ++takes;
    }
    io.join();
    reserve(pool, {});
    const auto us = [](Clock::duration d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
    std::printf("promise: %ld takes, the longest %lld us; one region alone %lld us\n", takes, static_cast<long long>(us(longestTake)),
                static_cast<long long>(us(oneRegion)));
    // The take maps its own region when the pool has none free: one region,
    // with the scheduler's slack on top
    // A measurement only: the promise itself is tested without a clock
    // (test_pool_failed_map.cpp, a take() and a reserve() inside their map)
}

// Giving back never allocates: m_freeRegions keeps room for every region,
// so give_back() runs under an allocator that fails every allocation
static void test_give_back_never_allocates()
{
#if !T_OWN_ALLOCATOR
    std::printf("never allocates: skipped (a sanitizer's operator new)\n");
    return;
#else
    TLockedMemoryPool pool;
    std::vector<Buffer> buffers;
    for (int i = 0; i < 24; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    for (int i = 0; i < 4; ++i) {
        buffers.push_back(pool.take(Rab96k));
    }
    bool threw = false;
    t_failAllocations = true;
    try {
        // The last buffer of each region sends the region to the free list
        for (const Buffer& buffer : buffers) {
            pool.give_back(buffer);
        }
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    t_failAllocations = false;
    check(!threw && pool.buffers_in_use() == 0 && pool.free_regions() == pool.regions(),
          "never allocates: every give_back() ran under an allocator that fails, every region free");
#endif
}

// The fullest region with room first: two regions in use, the second fuller;
// the next buffer comes from the second
static void test_fullest_region_first()
{
    TLockedMemoryPool pool;
    std::vector<Buffer> buffers;
    for (int i = 0; i < 16; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    std::byte* firstRegion = buffers[0].data;
    std::byte* secondRegion = buffers[8].data;
    const auto in = [](const Buffer& buffer, std::byte* region) { return buffer.data >= region && buffer.data < region + Region; };
    // Six back from the first region (2 left), two from the second (6 left)
    for (std::size_t i : {0, 1, 2, 3, 4, 5, 8, 9}) {
        pool.give_back(buffers[i]);
    }
    Buffer next = pool.take(Rab48k);
    check(in(next, secondRegion), "fullest: the next buffer comes from the fuller region, the second");
    pool.give_back(next);
    // The mirror: five more back from the second (1 left), so the first is fuller
    for (std::size_t i : {10, 11, 12, 13, 14}) {
        pool.give_back(buffers[i]);
    }
    Buffer mirror = pool.take(Rab48k);
    check(in(mirror, firstRegion), "fullest: mirrored, the next buffer comes from the first region, now the fuller");
    pool.give_back(mirror);
    for (std::size_t i : {6, 7, 15}) {
        pool.give_back(buffers[i]);
    }
}

// Two reserve() calls that meet, with a user thread beside them: the pool
// ends at the margin, nothing overlaps
static void test_two_reserves_meet()
{
    TLockedMemoryPool pool;
    std::atomic<int> overwritten{0};
    std::thread user([&] { overwritten += use_pool(pool, std::uint64_t(4) << 40, 4u, Rab48k, 32); });
    std::thread one([&] {
        std::mt19937 random(13);
        for (int i = 0; i < 100; ++i) {
            reserve(pool, {{Rab48k, random() % 160}});
        }
    });
    std::thread two([&] {
        std::mt19937 random(17);
        for (int i = 0; i < 100; ++i) {
            reserve(pool, {{Rab96k, random() % 40}, {Rab48k, random() % 80}});
        }
    });
    one.join();
    two.join();
    user.join();
    reserve(pool, {});
    check(overwritten.load() == 0, "two reserves: no buffer held by two");
    check(pool.buffers_in_use() == 0 && pool.regions() == 1, "two reserves: all back, down to the margin");
}

// A failed allocation changes nothing: under an allocator that fails, take()
// with a full class and no free region, take() with a free region but no
// empty slot, take() whose new slot fails after its map, and reserve() with
// a new class throw, and the pool is as it was; the next call works
static void test_failed_allocation_changes_nothing()
{
#if !T_OWN_ALLOCATOR
    std::printf("failed allocation: skipped (a sanitizer's operator new)\n");
    return;
#else
    auto throws = [](auto&& call) {
        t_failAllocations = true;
        bool threw = false;
        try {
            call();
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        t_failAllocations = false;
        return threw;
    };
    TLockedMemoryPool pool;
    std::vector<Buffer> buffers;
    for (int i = 0; i < 8; ++i) {
        buffers.push_back(pool.take(Rab48k));
    }
    // The class is full and the pool has no free region: take() makes room
    // in its lists before a map
    const std::size_t regions = pool.regions();
    check(throws([&] { (void)pool.take(Rab48k); }) && pool.regions() == regions && pool.buffers_in_use() == 8,
          "failed allocation: take() before a map leaves the pool as it was");
    Buffer after = pool.take(Rab48k);
    check(after.data && pool.buffers_in_use() == 9, "failed allocation: the next take() works");
    buffers.push_back(after);

    // A free region, but a new class with no slot yet
    const Need some{Rab48k, 24};
    (void)pool.reserve({&some, 1});
    const std::size_t free = pool.free_regions();
    check(throws([&] { (void)pool.take(Rab96k); }) && pool.free_regions() == free && pool.buffers_in_use() == 9,
          "failed allocation: take() into a new class leaves the free regions as they were");

    // reserve() with a new class: the needs stay as they were
    const std::size_t target = pool.target_regions();
    const Need other[] = {{Rab48k, 8}, {std::size_t(64) * 1024, 4}};
    check(throws([&] { (void)pool.reserve(other); }) && pool.target_regions() == target,
          "failed allocation: reserve() with a new class leaves the needs as they were");
    (void)pool.reserve(other);
    check(pool.target_regions() == 1 + 1 + 1, "failed allocation: the next reserve() works");

    for (const Buffer& buffer : buffers) {
        pool.give_back(buffer);
    }
    (void)pool.reserve({});

    // After the map: the lists have room already (an earlier reserve() grew
    // them), so take() maps, then the class's new slot fails; the new region
    // goes back
    {
        TLockedMemoryPool mapped;
        const Need many{Rab48k, 40};
        (void)mapped.reserve({&many, 1});
        const Need two{Rab48k, 16};
        (void)mapped.reserve({&two, 1});
        std::vector<Buffer> full;
        while (mapped.free_regions() > 0 || full.size() % 8 != 0) {
            full.push_back(mapped.take(Rab48k));
        }
        const std::size_t before = mapped.regions();
        check(throws([&] { (void)mapped.take(Rab48k); }) && mapped.regions() == before && mapped.free_regions() == 0
                  && mapped.buffers_in_use() == full.size(),
              "failed allocation: take() whose new slot fails after the map gives the region back");
        Buffer next = mapped.take(Rab48k);
        check(next.data && mapped.regions() == before + 1, "failed allocation: the next take() maps and works");
        full.push_back(next);
        for (const Buffer& buffer : full) {
            mapped.give_back(buffer);
        }
        (void)mapped.reserve({});
    }
#endif
}

// The memory this process has locked already (VmLck), in bytes: the lowered
// limit counts it too
static std::size_t locked_now()
{
    std::FILE* status = std::fopen("/proc/self/status", "r");
    std::size_t kib = 0;
    char line[256];
    while (status && std::fgets(line, sizeof line, status)) {
        if (std::sscanf(line, "VmLck: %zu kB", &kib) == 1) {
            break;
        }
    }
    if (status) {
        std::fclose(status);
    }
    return kib * 1024;
}

// Whether mlock() keeps to the limit: a sanitizer replaces it by a call that
// always succeeds, and root or CAP_IPC_LOCK is not limited
static bool lock_limit_holds(std::size_t limit)
{
    std::size_t bytes = limit + Region;
    void* probe = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (probe == MAP_FAILED) {
        return false;
    }
    bool refused = mlock(probe, bytes) != 0;
    munlock(probe, bytes);
    munmap(probe, bytes);
    return refused;
}

static void test_lock_limit()
{
    rlimit limit{};
    getrlimit(RLIMIT_MEMLOCK, &limit);
    rlimit lowered = limit;
    // The kernel's limit for a user without the audio group: 8 MiB
    lowered.rlim_cur = locked_now() + 8 * 1024 * 1024;
    if (lowered.rlim_cur > limit.rlim_max) {
        std::printf("lock limit: skipped (the hard limit is below 8 MiB)\n");
        return;
    }
    if (setrlimit(RLIMIT_MEMLOCK, &lowered) != 0) {
        check(false, "lock limit: lowering the limit");
        return;
    }
    // The start's report needs only the finite limit, not an mlock() that keeps to it
    {
        int startReports = 0;
        TLockedMemoryPool pool([&](const TLockedMemoryPool::LockFailure& failure) {
            startReports += failure.at == TLockedMemoryPool::LockFailureAt::Start
                            && failure.reason == TLockedMemoryPool::LockFailureReason::LimitIsFinite
                            && failure.lockLimitBytes == lowered.rlim_cur;
        });
        pool.check_lock_limit();
        check(startReports == 1, "report: the finite limit told at the start");
    }
    if (!lock_limit_holds(lowered.rlim_cur)) {
        std::printf("lock limit: skipped (mlock() ignores the limit here: a sanitizer, root or CAP_IPC_LOCK)\n");
        setrlimit(RLIMIT_MEMLOCK, &limit);
        return;
    }
    {
        TLockedMemoryPool pool;
        LiveBuffers live(pool);
        std::vector<Buffer> buffers;
        for (int i = 0; i < 48; ++i) {
            buffers.push_back(live.take(Rab48k));
        }
        check(pool.regions() == 6, "lock limit: 24 stereo tracks, 6 regions");
        check(pool.unlocked_regions() == 2, "lock limit: four regions fit in 8 MiB, the fifth and sixth stay unlocked");
        bool usable = true;
        for (const Buffer& buffer : buffers) {
            std::memset(buffer.data, 0x5a, buffer.bytes);
            usable = usable && buffer.data[buffer.bytes - 1] == std::byte{0x5a};
        }
        check(usable, "lock limit: the unlocked buffers are usable");
        for (const Buffer& buffer : buffers) {
            live.give_back(buffer);
        }
        check(live.overlaps() == 0, "lock limit: no buffer handed out twice or overlapping another");
    }
    // The report to the user: at the start, after a reserve() that could not
    // lock, and from take() once until a lock succeeds
    {
        std::vector<TLockedMemoryPool::LockFailure> reports;
        // The report asks the pool: it runs outside the pool's mutex
        TLockedMemoryPool pool([&](const TLockedMemoryPool::LockFailure& failure) {
            reports.push_back(failure);
            reports.back().unlockedRegions = pool.unlocked_regions();
        });
        pool.check_lock_limit();
        check(reports.size() == 1 && reports[0].at == TLockedMemoryPool::LockFailureAt::Start, "report: the start");
        // 48 buffers are 6 regions plus the margin: 4 fit in 8 MiB
        const std::size_t notLocked = reserve(pool, {{Rab48k, 48}}).notLocked;
        check(notLocked == 3 && reports.size() == 2 && reports[1].at == TLockedMemoryPool::LockFailureAt::Reserve
                  && reports[1].unlockedRegions == 3,
              "report: one report for a reserve() that could not lock three regions, the pool asked from the report");
        std::vector<Buffer> buffers;
        for (int i = 0; i < 56; ++i) {
            buffers.push_back(pool.take(Rab48k));
        }
        check(reports.size() == 2, "report: taking what was reserved reports nothing");
        for (int i = 0; i < 24; ++i) {
            buffers.push_back(pool.take(Rab48k));
        }
        check(reports.size() == 3 && reports[2].at == TLockedMemoryPool::LockFailureAt::Take,
              "report: take() grew the pool unlocked: told once, not for every new region");
        for (const Buffer& buffer : buffers) {
            pool.give_back(buffer);
        }
        reserve(pool, {});
        check(reports.size() == 3 && pool.unlocked_regions() == 0, "report: shrinking reports nothing, the unlocked regions went first");
    }
    setrlimit(RLIMIT_MEMLOCK, &limit);
}

int main()
{
    test_basics();
    test_double_give_back();
    test_two_classes_share_regions();
    test_playing_through_a_song();
    test_seek_dense_to_sparse();
    test_rate_change();
    test_gui_and_io_threads();
    test_reserve_grows_and_shrinks();
    test_reserve_beside_users();
    test_take_beside_a_large_reserve();
    test_fullest_region_first();
    test_two_reserves_meet();
    test_give_back_never_allocates();
    test_failed_allocation_changes_nothing();
    test_lock_limit();

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
