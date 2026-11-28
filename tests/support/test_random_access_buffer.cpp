// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests TRandomAccessBuffer (TRandomAccessBuffer.h) and its storage
// (TSegmentSlots.h) at the shape they are made for: 20 segments ahead, 12
// behind, 2048 frames a segment, memory from the pool.
//
// The samples io writes depend on the frame, the channel and the start
// (start_at()) they were filled for, so a segment left over from before a
// start reads wrong.
// - The storage alone: a fill is invisible until it ends, a cancelled fill
//   leaves the slot empty, segment k lives in slot k mod N.
// - Making: one pool buffer per channel, given back when destroyed.
// - Filling and reading: complete reads over segment edges, reading back
//   within the segments behind, late segments (zeros, the late frames
//   returned), a segment below the lowest readable one or passed while late
//   (NeedsStart, with the rest of the destination zeros).
// - A segment the read segment passes while io fills it.
// - start_at(): every slot emptied, the start segment the lowest readable
//   one, a start near the end fills only up to it.
// - Slots reused as the read segment moves on.
// - has_frames(), the freewheel question.
// - The debug checks, among them the precondition that a request lies within
//   the segments io fills.
// - Two threads: io fills and starts, the audio thread reads, as the stream
//   (step 11) will drive them.

#include "TRandomAccessBuffer.h"
#include "TSegmentSlots.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

using Rab = TRandomAccessBuffer;
using Outcome = TRandomAccessBuffer::Outcome;

static constexpr std::uint32_t Ahead = 20;
static constexpr std::uint32_t Behind = 12;
static constexpr nframes_t S = Rab::SegmentFrames;

// The sample of a frame in a channel, filled for a start: exact in a float
// for frames below 2^20 (the frame, then half a step per channel and an
// eighth per start, modulo 4)
static audio_sample_t content(frame_position_t frame, std::uint32_t channel, std::uint64_t start)
{
    return audio_sample_t(frame + 1) + 0.5f * audio_sample_t(channel) + 0.125f * audio_sample_t(start % 4);
}

static frame_position_t at_segment(segment_position_t segment, nframes_t offset = 0)
{
    return frame_position_t(segment * S + offset);
}

// The single-thread cases' start: start_at() and the start count the
// samples are filled for
static std::uint64_t s_start = 0;

static void start(Rab& rab, frame_position_t frame, frame_position_t endFrame)
{
    rab.start_at(frame, endFrame);
    ++s_start;
}

// io's fill of one segment
static void fill(Rab& rab, segment_position_t segment, std::uint64_t forStart = s_start)
{
    rab.begin_fill(segment);
    for (std::uint32_t channel = 0; channel < rab.channels(); ++channel) {
        audio_sample_t* samples = rab.fill_samples(segment, channel);
        for (nframes_t i = 0; i < S; ++i) {
            samples[i] = content(at_segment(segment, i), channel, forStart);
        }
    }
    rab.end_fill(segment);
}

// io fills every segment it may from the read segment
static int fill_ahead(Rab& rab)
{
    int filled = 0;
    while (std::optional<segment_position_t> next = rab.next_segment_to_fill()) {
        fill(rab, *next);
        ++filled;
    }
    return filled;
}

// A stereo read into two arrays
struct Read
{
    std::vector<audio_sample_t> left;
    std::vector<audio_sample_t> right;
    Rab::ReadResult result;

    Read(Rab& rab, frame_position_t frame, nframes_t count)
        : left(count, -1.0f)
        , right(count, -1.0f)
    {
        audio_sample_t* destination[2] = {left.data(), right.data()};
        result = rab.read(frame, count, destination);
    }

    // No sample left at the -1 the arrays start with
    bool all_written() const
    {
        return std::find(left.begin(), left.end(), -1.0f) == left.end() && std::find(right.begin(), right.end(), -1.0f) == right.end();
    }

    bool holds(frame_position_t frame, std::uint64_t forStart = s_start) const
    {
        for (std::size_t i = 0; i < left.size(); ++i) {
            const frame_position_t f = frame + frame_position_t(i);
            if (left[i] != content(f, 0, forStart) || right[i] != content(f, 1, forStart)) {
                return false;
            }
        }
        return true;
    }
};

static void test_segment_slots()
{
    TLockedMemoryPool pool;
    constexpr std::uint32_t slots = Ahead + Behind;
    std::optional<std::vector<TLockedMemoryPool::Buffer>> buffers = TSegmentSlots::take_buffers(pool, 2, slots);
    check(buffers && buffers->size() == 2 && pool.buffers_in_use() == 2, "storage: two buffers taken");
    {
        TSegmentSlots storage(pool, *buffers, slots);
        check(storage.channels() == 2 && storage.slot_count() == slots, "storage: two channels, 32 slots");
        check(storage.slot_of(100) == 100 % slots, "storage: segment k in slot k mod N");
        check(!storage.holds(0) && storage.segment_in_slot_of(0) == TSegmentSlots::NoSegment, "storage: every slot empty at making");

        storage.begin_fill(4);
        storage.fill_samples(4, 0)[0] = 1.0f;
        storage.fill_samples(4, 1)[0] = 2.0f;
        check(!storage.holds(4), "storage: a fill is invisible until it ends");
        storage.end_fill(4);
        check(storage.holds(4) && !storage.holds(36), "storage: segment 4 whole, not segment 36 of the same slot");
        audio_sample_t left = 0.0f, right = 0.0f;
        audio_sample_t* destination[2] = {&left, &right};
        storage.copy_out(4, 0, 1, destination, 0);
        check(left == 1.0f && right == 2.0f, "storage: copied out per channel");

        storage.begin_fill(36);
        check(!storage.holds(4), "storage: refilling the slot with segment 36 takes segment 4 away first");
        storage.cancel_fill(36);
        check(storage.segment_in_slot_of(36) == TSegmentSlots::NoSegment, "storage: a cancelled fill leaves the slot empty");

        storage.begin_fill(5);
        storage.end_fill(5);
        storage.empty_all();
        check(!storage.holds(5), "storage: empty_all() empties every slot");
    }
    check(pool.buffers_in_use() == 0, "storage: destroying gives the buffers back");
}

static void test_making()
{
    TLockedMemoryPool pool;
    {
        std::unique_ptr<Rab> stereo = Rab::make(pool, 2, Ahead, Behind);
        std::unique_ptr<Rab> mono = Rab::make(pool, 1, Ahead, Behind);
        check(stereo && mono && stereo->channels() == 2 && mono->channels() == 1, "making: a stereo and a mono buffer");
        check(pool.buffers_in_use() == 3, "making: one pool buffer per channel");
        check(stereo->segments_ahead() == Ahead && stereo->segments_behind() == Behind, "making: the shape asked for");
    }
    check(pool.buffers_in_use() == 0, "making: destroying gives the memory back");
}

static void test_fill_and_read()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    const frame_position_t end = at_segment(400);
    start(*rab, 0, end);
    check(rab->segments_filled_ahead() == 0, "fill: nothing filled after the start");
    check(fill_ahead(*rab) == int(Ahead) && rab->segments_filled_ahead() == Ahead, "fill: the segments ahead filled");
    check(!rab->next_segment_to_fill(), "fill: nothing more to fill");

    Read first(*rab, 100, 3 * S);
    check(first.result.outcome == Outcome::Complete && first.holds(100), "read: complete over segment edges");

    // The read segment moves to 10; io fills on
    Read on(*rab, at_segment(10, 5), 64);
    check(on.result.outcome == Outcome::Complete && on.holds(at_segment(10, 5)), "read: at segment 10");
    check(fill_ahead(*rab) == 10, "fill: with the read segment at 10, io fills segments 20 to 29");
    Read back(*rab, 200, 64);
    check(back.result.outcome == Outcome::Complete && back.holds(200), "read: back within the segments behind");

    // The read segment to 14: segment 1 is below 14 − 12, and still whole
    Read further(*rab, at_segment(14), 64);
    check(further.result.outcome == Outcome::Complete, "read: at segment 14");
    Read below(*rab, at_segment(1), 64);
    check(below.result.outcome == Outcome::NeedsStart, "read: a whole segment below the lowest readable one needs a start");
    check(below.all_written() && below.left[0] == 0.0f, "read: NeedsStart writes zeros over the whole destination");

    // Segment 34 is not filled yet: late, zeros there
    fill_ahead(*rab);
    Read late(*rab, at_segment(33, 100), S);
    check(late.result.outcome == Outcome::Late && late.result.lateFrames == 100, "read: segment 34 late, its 100 frames returned");
    check(late.left[S - 1] == 0.0f && late.right[S - 1] == 0.0f && late.left[0] == content(at_segment(33, 100), 0, s_start),
          "read: zeros where late, samples where filled");
    Read lateAgain(*rab, at_segment(34), 64);
    check(lateAgain.result.outcome == Outcome::Late, "read: segment 34 late again, the read segment now 34");
    Read passed(*rab, at_segment(35), 64);
    Read passedBack(*rab, at_segment(34), 64);
    check(passed.result.outcome == Outcome::Late && passedBack.result.outcome == Outcome::NeedsStart,
          "read: segment 34, passed while late, needs a start");
}

// io takes a segment to fill, the read segment passes it, io fills it:
// allowed, and a read back finds it as it is at that moment
static void test_segment_passed_while_filled()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    start(*rab, 0, at_segment(400));
    fill_ahead(*rab);
    Read ahead(*rab, at_segment(5), 64);
    std::optional<segment_position_t> next = rab->next_segment_to_fill();
    check(next && *next == 20, "passed: io takes segment 20");
    Read past(*rab, at_segment(21), 64);
    check(past.result.outcome == Outcome::Late, "passed: the read segment passes 20 and finds 21 late");
    Read before(*rab, at_segment(20), 64);
    check(before.result.outcome == Outcome::NeedsStart, "passed: a read back before the fill needs a start");
    // From the whole segment 19 into segment 20: copied up to 20, zeros after
    Read across(*rab, at_segment(19, S - 10), 30);
    bool copiedThenZeros = across.result.outcome == Outcome::NeedsStart && across.all_written();
    for (std::size_t i = 0; i < 30; ++i) {
        const frame_position_t f = at_segment(19, S - 10) + frame_position_t(i);
        const bool expected = i < 10 ? across.left[i] == content(f, 0, s_start) && across.right[i] == content(f, 1, s_start)
                                     : across.left[i] == 0.0f && across.right[i] == 0.0f;
        copiedThenZeros = copiedThenZeros && expected;
    }
    check(copiedThenZeros, "passed: NeedsStart midway keeps what it copied and writes zeros after it");
    fill(*rab, *next);
    Read after(*rab, at_segment(20), 64);
    check(after.result.outcome == Outcome::Complete && after.holds(at_segment(20)), "passed: a read back after the fill is complete");
}

static void test_start_at()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    const frame_position_t end = at_segment(400);

    // A start in the middle: its segment is the lowest readable one
    start(*rab, at_segment(50, 7), end);
    fill_ahead(*rab);
    Read at(*rab, at_segment(50, 7), S);
    check(at.result.outcome == Outcome::Complete && at.holds(at_segment(50, 7)), "start: read at the start");

    // A start inside what is whole (52 to 69): every slot is emptied anyway,
    // and what is read is filled for this start
    start(*rab, at_segment(52), end);
    check(rab->segments_filled_ahead() == 0, "start: a start empties every slot, also the ones it could keep");
    fill_ahead(*rab);
    Read again(*rab, at_segment(52), 2 * S);
    check(again.result.outcome == Outcome::Complete && again.holds(at_segment(52)), "start: read after the start, its own samples");

    // A start near the end: filled up to it only
    const frame_position_t shortEnd = at_segment(103, 10);
    start(*rab, at_segment(100), shortEnd);
    check(fill_ahead(*rab) == 4, "start: near the end, segments 100 to 103 only");
    check(rab->segments_filled_ahead() == Ahead, "start: segments past the end count as whole");
    Read last(*rab, shortEnd - 64, 64);
    check(last.result.outcome == Outcome::Complete && last.holds(shortEnd - 64), "start: a read up to the end");
}

static void test_slots_reused()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    start(*rab, 0, at_segment(400));
    // Play on for ten times the slots: every slot holds many segments in turn
    bool right = true;
    for (segment_position_t segment = 0; segment < 320; ++segment) {
        fill_ahead(*rab);
        Read read(*rab, at_segment(segment, 1000), S);
        right = right && read.result.outcome == Outcome::Complete && read.holds(at_segment(segment, 1000));
    }
    check(right, "slots: 320 segments through 32 slots, every read its own frames");
}

static void test_has_frames()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    start(*rab, at_segment(20), at_segment(400));
    for (segment_position_t segment = 20; segment < 25; ++segment) {
        fill(*rab, segment);
    }
    check(rab->has_frames(at_segment(20), 5 * S), "has_frames: segments 20 to 24 whole");
    check(!rab->has_frames(at_segment(20), 5 * S + 1), "has_frames: segment 25 not");

    // A whole segment below the lowest readable one: never
    start(*rab, 0, at_segment(400));
    fill_ahead(*rab);
    Read on(*rab, at_segment(14), 64);
    check(on.result.outcome == Outcome::Complete, "has_frames: the read segment at 14");
    check(!rab->has_frames(at_segment(1), 64), "has_frames: segment 1, whole but below 14 − 12, never");
    check(rab->has_frames(at_segment(2), 64), "has_frames: segment 2, the lowest readable one");

    // Freewheel: the read segment at 0, a question from segment 19, five
    // segments long. It moves the read segment there, so io fills 20 to 23
    // and the question becomes true, without a read in between
    start(*rab, 0, at_segment(400));
    fill_ahead(*rab);
    check(!rab->has_frames(at_segment(19), 5 * S), "has_frames: segments 19 to 23, the read segment at 0: not yet");
    check(fill_ahead(*rab) == 19, "has_frames: the question moved the read segment to 19, io fills 20 to 38");
    check(rab->has_frames(at_segment(19), 5 * S), "has_frames: then true, without a read in between");
}

static void test_debug_checks()
{
#ifdef NDEBUG
    std::printf("debug: skipped (no asserts in this build)\n");
#else
    auto aborts = [](auto&& body) {
        std::fflush(stdout);
        pid_t child = fork();
        if (child == 0) {
            body();
            _exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    };
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(0);
              rab->begin_fill(1);
          }),
          "debug: two fills at once assert");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(4);
              rab->end_fill(5);
          }),
          "debug: ending a fill of another segment asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(0);
              rab->start_at(0, at_segment(100));
          }),
          "debug: start_at() during a fill asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(0, at_segment(100));
              std::optional<segment_position_t> next = rab->next_segment_to_fill();
              rab->start_at(at_segment(10), at_segment(100));
              rab->begin_fill(*next);
          }),
          "debug: a segment taken before a start and begun after it asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(0, at_segment(100));
              std::vector<audio_sample_t> out(Ahead * S + 1);
              audio_sample_t* destination[1] = {out.data()};
              (void)rab->read(0, Ahead * S + 1, destination);
          }),
          "debug: a read that ends past the segments io fills asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind);
              rab->start_at(at_segment(10), at_segment(100));
              (void)rab->has_frames(at_segment(10), Ahead * S + 1);
          }),
          "debug: has_frames() that ends past the segments io fills asserts");
#endif
}

// The two threads, driven as the stream will drive them (step 11): the
// audio thread asks for a start by raising a count, and reads only at the
// count io acknowledged; one start in eight it asks again before the answer. io
// starts the buffer at each new count, fills it with samples of that start,
// acknowledges, and fills on (one to three segments a pass) while the audio
// thread reads up to six segments at a time; now and then it cancels a
// fill, or fills nothing for ten reads, so the reader overtakes it. io's
// loop and the audio thread's wait for an acknowledge spin with a yield: a
// stress test, not the product's wake.
static void test_two_threads()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind);
    const frame_position_t end = frame_position_t(1) << 20;
    constexpr long Reads = 20000;

    std::atomic<std::uint64_t> asked{0};
    std::atomic<frame_position_t> askedFrame{0};
    std::atomic<std::uint64_t> acknowledged{0};
    std::atomic<bool> done{false};
    std::atomic<long> readsDone{0};

    std::thread io([&] {
        std::mt19937 random(7);
        std::uint64_t seen = 0;
        long pauseUntil = 0;
        while (!done.load(std::memory_order_relaxed)) {
            const std::uint64_t live = asked.load(std::memory_order_acquire);
            if (live != seen) {
                seen = live;
                rab->start_at(askedFrame.load(std::memory_order_relaxed), end);
                while (std::optional<segment_position_t> next = rab->next_segment_to_fill()) {
                    fill(*rab, *next, live);
                }
                acknowledged.store(live, std::memory_order_release);
                continue;
            }
            if (readsDone.load(std::memory_order_relaxed) < pauseUntil) {
                std::this_thread::yield();
                continue;
            }
            if (random() % 32 == 0) {
                pauseUntil = readsDone.load(std::memory_order_relaxed) + 10;
            }
            const int segments = 1 + int(random() % 3);
            for (int i = 0; i < segments; ++i) {
                std::optional<segment_position_t> next = rab->next_segment_to_fill();
                if (!next) {
                    break;
                }
                if (random() % 16 == 0) {
                    rab->begin_fill(*next);
                    rab->cancel_fill(*next);
                    break;
                }
                fill(*rab, *next, seen);
            }
            std::this_thread::yield();
        }
    });

    std::mt19937 random(11);
    std::uint64_t count = 1;
    frame_position_t frame = 0;
    askedFrame.store(frame, std::memory_order_relaxed);
    asked.store(count, std::memory_order_release);
    long complete = 0, late = 0, starts = 0, startsBeforeAnswer = 0, wrong = 0, readBack = 0, heldButNotComplete = 0;
    frame_position_t highest = 0;
    bool askedAgain = true;
    auto ask_start = [&](frame_position_t at) {
        ++count;
        frame = at;
        highest = at;
        askedFrame.store(at, std::memory_order_relaxed);
        asked.store(count, std::memory_order_release);
    };
    while (readsDone.load(std::memory_order_relaxed) < Reads) {
        if (acknowledged.load(std::memory_order_acquire) != count) {
            // One start in eight asks again once before io answered
            if (!askedAgain && random() % 8 == 0) {
                ++startsBeforeAnswer;
                ask_start(frame_position_t(random() % std::uint64_t(end - 8 * S)));
            }
            askedAgain = true;
            std::this_thread::yield();
            continue;
        }
        askedAgain = false;
        const nframes_t frames = 16 + nframes_t(random() % (6 * S));
        frame = std::min(frame, end - frame_position_t(frames));
        const bool held = rab->has_frames(frame, frames);
        Read read(*rab, frame, frames);
        readsDone.fetch_add(1, std::memory_order_relaxed);
        if (held && read.result.outcome != Outcome::Complete) {
            ++heldButNotComplete;
        }
        bool needsStart = false;
        if (read.result.outcome == Outcome::NeedsStart) {
            needsStart = true;
            if (!read.all_written()) {
                ++wrong;
            }
        } else {
            nframes_t zeros = 0;
            for (std::size_t s = 0; s < read.left.size(); ++s) {
                const frame_position_t f = frame + frame_position_t(s);
                if (read.left[s] == 0.0f && read.right[s] == 0.0f) {
                    ++zeros;
                } else if (read.left[s] != content(f, 0, count) || read.right[s] != content(f, 1, count)) {
                    ++wrong;
                }
            }
            if (zeros != read.result.lateFrames) {
                ++wrong;
            }
            if (read.result.outcome == Outcome::Late) {
                ++late;
            } else {
                ++complete;
                if (Rab::segment_of(frame) < Rab::segment_of(highest)) {
                    ++readBack;
                }
            }
            highest = std::max(highest, frame);
        }

        const unsigned move = random() % 1000;
        if (needsStart) {
            ++starts;
            ask_start(frame);
        } else if (move < 8) {
            // Back within the segments behind
            frame = std::max<frame_position_t>(0, frame - frame_position_t(random() % (Behind * S)));
        } else if (move < 10) {
            // Back beyond them, without a start: NeedsStart comes
            frame = std::max<frame_position_t>(0, frame - frame_position_t((Ahead + Behind) * S));
        } else if (move < 13) {
            ++starts;
            ask_start(frame_position_t(random() % std::uint64_t(end - 8 * S)));
        } else {
            frame += frames;
            std::this_thread::yield();
            if (frame >= end - frame_position_t(8 * S)) {
                ++starts;
                ask_start(0);
            }
        }
    }
    done.store(true);
    io.join();
    std::printf("two threads: %ld complete, %ld late, %ld starts, %ld starts before an answer, %ld reads back, %ld wrong\n",
                complete, late, starts, startsBeforeAnswer, readBack, wrong);
    check(wrong == 0, "two threads: every sample its frame's and its start's, zeros only where late");
    check(heldButNotComplete == 0, "two threads: has_frames() true means the read is complete");
    check(complete > 0 && late > 0 && starts > 0 && readBack > 0, "two threads: every case met");
}

int main()
{
    test_segment_slots();
    test_making();
    test_fill_and_read();
    test_segment_passed_while_filled();
    test_start_at();
    test_slots_reused();
    test_has_frames();
    test_debug_checks();
    test_two_threads();

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
