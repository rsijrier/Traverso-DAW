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
//   returned), a segment passed while late (late, then missing once the
//   filler passed it), a segment below the lowest readable one (NeedsStart,
//   the destination zeros).
// - A segment the read segment passes while io fills it.
// - start_at(): every slot emptied, the start segment the lowest readable
//   one, a start near the end fills only up to it.
// - Slots reused as the read segment moves on.
// - has_frames(), the freewheel question.
// - The debug checks, among them the precondition that a request lies within
//   the segments io fills.
// - The filler's progress: given up and skipped segments are missing, a
//   segment being filled is late; zeros around a cut; the end set later.
// - Two threads: io fills and starts, the audio thread reads, as the stream
//   will drive them.
// - The writer: the audio thread fills, io reads to the file; io stalls for
//   longer than the segments ahead and catches up; the file is checked
//   frame by frame.
// - The write permits (Debug): a filler call on the reader's role, the
//   owner writing after the handover and a start from another role assert;
//   each role on its side does not.
// - The stop (end_at(), the owner's call that picks by the buffer's state):
//   with a fill going on inside its segment, on the segment's start and end
//   edges, and in a fill resumed after a drop; with no fill going on on a
//   segment's edge and after a drop. In Debug a filler call after the stop
//   asserts (the stop took the filler's permit back).

#include "TRandomAccessBuffer.h"
#include "TSegmentSlots.h"
#include "TThreadRole.h"
#include "test_death.h"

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

// The roles of a buffer's sides (the owner is io). The tests on one thread
// run every role on the main thread, which has the role io
static constexpr Rab::Roles OneThread{.filler = TThreadRole::IO, .reader = TThreadRole::IO};
// The reader stream: io fills, the audio thread reads
static constexpr Rab::Roles ReaderStreamRoles{.filler = TThreadRole::IO, .reader = TThreadRole::RT};
// The writer: the audio thread fills, io reads
static constexpr Rab::Roles WriterRoles{.filler = TThreadRole::RT, .reader = TThreadRole::IO};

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

static void start(Rab& rab, frame_position_t frame, frame_position_t endFrame = Rab::NoEnd)
{
    rab.start_at(frame, endFrame);
    ++s_start;
}

// io's fill of one segment, up to a known end: the frames past it are zeros
static void fill(Rab& rab, segment_position_t segment, std::uint64_t forStart = s_start)
{
    const frame_position_t end = rab.end_frame();
    const auto filled = end == Rab::NoEnd ? S : nframes_t(std::min<frame_position_t>(S, end - at_segment(segment)));
    rab.begin_fill(segment);
    for (std::uint32_t channel = 0; channel < rab.channels(); ++channel) {
        audio_sample_t* samples = rab.fill_samples(segment, channel);
        for (nframes_t i = 0; i < filled; ++i) {
            samples[i] = content(at_segment(segment, i), channel, forStart);
        }
    }
    rab.end_fill(segment, filled);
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
        TSegmentSlots::FillerPermit fillerPermit(TThreadRole::IO, TThreadRole::IO);
        TSegmentSlots storage(pool, *buffers, slots, fillerPermit);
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
        std::unique_ptr<Rab> stereo = Rab::make(pool, 2, Ahead, Behind, OneThread);
        std::unique_ptr<Rab> mono = Rab::make(pool, 1, Ahead, Behind, OneThread);
        check(stereo && mono && stereo->channels() == 2 && mono->channels() == 1, "making: a stereo and a mono buffer");
        check(pool.buffers_in_use() == 3, "making: one pool buffer per channel");
        check(stereo->segments_ahead() == Ahead && stereo->segments_behind() == Behind, "making: the shape asked for");
    }
    check(pool.buffers_in_use() == 0, "making: destroying gives the memory back");

    // pool_need(): the need itself, and on a fresh pool a count the margin
    // cannot hide: 12 stereo playback streams are 24 buffers of 256 KiB,
    // 3 regions plus the margin
    const TLockedMemoryPool::Need need = Rab::pool_need(2 * 12, Ahead, Behind);
    check(need.bufferBytes == 256 * 1024 && need.count == 24, "making: pool_need() gives 24 buffers of 256 KiB");
    TLockedMemoryPool fresh;
    (void)fresh.reserve({&need, 1});
    check(fresh.target_regions() == 4 && fresh.regions() == 4, "making: the reserved need is 4 regions");
    {
        std::vector<std::unique_ptr<Rab>> rabs;
        for (int i = 0; i < 12; ++i) {
            rabs.push_back(Rab::make(fresh, 2, Ahead, Behind, OneThread));
        }
        check(fresh.regions() == 4 && fresh.buffers_in_use() == 24, "making: 12 stereo streams fit what pool_need() reserved, no new region");
    }
    (void)fresh.reserve({});
}

static void test_fill_and_read()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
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
    check(passed.result.outcome == Outcome::Late && passedBack.result.outcome == Outcome::Late,
          "read: segment 34, passed while late, is late while the filler has not passed it");
    // The filler fills on from the read segment (35): its progress passes 34
    fill_ahead(*rab);
    Read missing(*rab, at_segment(34), 64);
    check(missing.result.outcome == Outcome::Complete && missing.result.missingFrames == 64 && missing.left[0] == 0.0f,
          "read: segment 34, once the filler passed it, is missing: zeros, counted");
}

// io takes a segment to fill, the read segment passes it, io fills it:
// allowed, and a read back finds it as it is at that moment
static void test_segment_passed_while_filled()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
    start(*rab, 0, at_segment(400));
    fill_ahead(*rab);
    Read ahead(*rab, at_segment(5), 64);
    std::optional<segment_position_t> next = rab->next_segment_to_fill();
    check(next && *next == 20, "passed: io takes segment 20");
    Read past(*rab, at_segment(21), 64);
    check(past.result.outcome == Outcome::Late, "passed: the read segment passes 20 and finds 21 late");
    Read before(*rab, at_segment(20), 64);
    check(before.result.outcome == Outcome::Late, "passed: a read back before the fill is late");
    // From the whole segment 19 into segment 20: copied up to 20, zeros after
    Read across(*rab, at_segment(19, S - 10), 30);
    bool copiedThenZeros = across.result.outcome == Outcome::Late && across.result.lateFrames == 20 && across.all_written();
    for (std::size_t i = 0; i < 30; ++i) {
        const frame_position_t f = at_segment(19, S - 10) + frame_position_t(i);
        const bool expected = i < 10 ? across.left[i] == content(f, 0, s_start) && across.right[i] == content(f, 1, s_start)
                                     : across.left[i] == 0.0f && across.right[i] == 0.0f;
        copiedThenZeros = copiedThenZeros && expected;
    }
    check(copiedThenZeros, "passed: a read into it keeps what it copied and writes zeros after it");
    fill(*rab, *next);
    Read after(*rab, at_segment(20), 64);
    check(after.result.outcome == Outcome::Complete && after.holds(at_segment(20)), "passed: a read back after the fill is complete");
}

// The filler's progress: what it gave up or skipped is missing, what it is
// still filling is late (the progress moves only after the fact)
static void test_missing()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
    start(*rab, 0, at_segment(400));
    for (segment_position_t segment = 0; segment < 5; ++segment) {
        fill(*rab, segment);
    }
    // Being filled, not ended: late, never missing
    rab->begin_fill(5);
    Read during(*rab, at_segment(5), 64);
    check(during.result.outcome == Outcome::Late && during.result.missingFrames == 0, "missing: a segment being filled is late, not missing");
    // Given up (a read error): missing
    rab->cancel_fill(5);
    Read cancelled(*rab, at_segment(5), 64);
    check(cancelled.result.outcome == Outcome::Complete && cancelled.result.missingFrames == 64 && cancelled.all_written()
              && cancelled.left[0] == 0.0f,
          "missing: a cancelled fill reads as missing: zeros, counted, complete");
    check(rab->has_frames(at_segment(5), 64), "missing: has_frames() is true for a missing segment");
    // Skipped (a drop): missing below the skip, late at it
    rab->skip_to(9);
    Read skipped(*rab, at_segment(6), 3 * S);
    check(skipped.result.outcome == Outcome::Complete && skipped.result.missingFrames == 3 * S, "missing: skipped segments 6 to 8 are missing");
    Read atSkip(*rab, at_segment(9), 64);
    check(atSkip.result.outcome == Outcome::Late, "missing: the segment skipped to is late, it may still come");
    check(rab->next_segment_to_fill() == segment_position_t(9), "missing: the filler fills on from its progress, not the missing ones");
}

// A cut: frames a fill does not write are zeros, also over a slot's old samples
static void test_zeros_around_a_cut()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
    start(*rab, 0, at_segment(400));
    // Segments 0 to 31 fill every slot; reading at 32 leaves 0 to 19 behind
    for (segment_position_t segment = 0; segment < 20; ++segment) {
        fill(*rab, segment);
    }
    Read move(*rab, at_segment(19), 64);
    fill_ahead(*rab);
    Read on(*rab, at_segment(Ahead + Behind + 5), 64);
    // Segment 32 + 9 = 41 goes into slot 9, which held segment 9
    std::optional<segment_position_t> next = rab->next_segment_to_fill();
    while (next && *next < 41) {
        fill(*rab, *next);
        next = rab->next_segment_to_fill();
    }
    check(next && *next == 41, "cut: segment 41 next, in the slot of segment 9");
    // Filling resumes at frame 100 of it
    rab->begin_fill(41, 100);
    for (std::uint32_t channel = 0; channel < 2; ++channel) {
        audio_sample_t* samples = rab->fill_samples(41, channel);
        for (nframes_t i = 100; i < 1000; ++i) {
            samples[i] = content(at_segment(41, i), channel, s_start);
        }
    }
    // A drop at frame 1000 of it: the rest zeros
    rab->end_fill(41, 1000);
    Read cut(*rab, at_segment(41), S);
    bool right = cut.result.outcome == Outcome::Complete;
    for (nframes_t i = 0; i < S; ++i) {
        const bool inside = i >= 100 && i < 1000;
        const audio_sample_t left = inside ? content(at_segment(41, i), 0, s_start) : 0.0f;
        const audio_sample_t rightSample = inside ? content(at_segment(41, i), 1, s_start) : 0.0f;
        right = right && cut.left[i] == left && cut.right[i] == rightSample;
    }
    check(right, "cut: zeros before the resume point and after the drop point, own samples between, nothing old");
    check(cut.result.missingFrames == 100 + (S - 1000), "cut: the zeros around the cut counted as missing");
}

// The end set at the stop (the owner's end_at()), inside the last segment (a fill going on)
static void test_end_set_later()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
    start(*rab, 0);
    check(rab->end_frame() == Rab::NoEnd, "end: no end at a start without one");
    for (segment_position_t segment = 0; segment < 5; ++segment) {
        fill(*rab, segment);
    }
    rab->begin_fill(5);
    for (std::uint32_t channel = 0; channel < 2; ++channel) {
        audio_sample_t* samples = rab->fill_samples(5, channel);
        for (nframes_t i = 0; i < 300; ++i) {
            samples[i] = content(at_segment(5, i), channel, s_start);
        }
    }
    rab->end_at(at_segment(5, 300));
    check(rab->end_frame() == at_segment(5, 300), "end: set at the stop");
    check(rab->has_frames(at_segment(5), S), "end: the last, partial segment is there, read whole");
    Read last(*rab, at_segment(5), S);
    bool right = last.result.outcome == Outcome::Complete;
    for (nframes_t i = 0; i < S; ++i) {
        right = right && last.left[i] == (i < 300 ? content(at_segment(5, i), 0, s_start) : 0.0f);
    }
    check(right, "end: its frames up to the end, zeros past it");
    check(last.result.missingFrames == 0, "end: the frames past the end are not counted as missing");
    check(!rab->next_segment_to_fill(), "end: nothing to fill past the end");
}

// A stop before any fill (a take of 0 frames): the end at 0, everything
// past it there as zeros, nothing to fill
static void test_stop_before_any_fill()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
    start(*rab, 0);
    rab->end_at(0);
    check(rab->end_frame() == 0 && rab->has_frames(0, S) && !rab->next_segment_to_fill(),
          "stop before any fill: the end at 0, past it there, nothing to fill");
    Read past(*rab, 0, S);
    check(past.result.outcome == Outcome::Complete && past.result.missingFrames == 0 && past.result.lateFrames == 0,
          "stop before any fill: a read is zeros, not counted");
}

// The stop with a fill going on, on the edges of its segment and in a fill
// resumed after a drop: the fill's branch every time
static void test_stop_branches()
{
    auto write = [](Rab& rab, segment_position_t segment, nframes_t from, nframes_t to) {
        for (std::uint32_t channel = 0; channel < 2; ++channel) {
            audio_sample_t* samples = rab.fill_samples(segment, channel);
            for (nframes_t i = from; i < to; ++i) {
                samples[i] = content(at_segment(segment, i), channel, s_start);
            }
        }
    };
    // The end on the segment's end edge: the segment is whole, nothing missing
    {
        TLockedMemoryPool pool;
        std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
        start(*rab, 0);
        fill(*rab, 0);
        rab->begin_fill(1);
        write(*rab, 1, 0, S);
        rab->end_at(at_segment(2));
        check(rab->end_frame() == at_segment(2), "stop, end edge: the end set");
        Read last(*rab, at_segment(1), S);
        bool right = last.result.outcome == Outcome::Complete && last.result.missingFrames == 0;
        for (nframes_t i = 0; i < S; ++i) {
            right = right && last.left[i] == content(at_segment(1, i), 0, s_start);
        }
        check(right, "stop, end edge: the last segment whole, its own samples, nothing missing");
        check(!rab->next_segment_to_fill(), "stop, end edge: nothing to fill past the end");
    }
    // The end on the segment's start edge: nothing of it filled, past the end
    {
        TLockedMemoryPool pool;
        std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
        start(*rab, 0);
        fill(*rab, 0);
        rab->begin_fill(1);
        rab->end_at(at_segment(1));
        check(rab->end_frame() == at_segment(1), "stop, start edge: the end set");
        Read past(*rab, at_segment(1), S);
        check(past.result.outcome == Outcome::Complete && past.result.missingFrames == 0 && past.result.lateFrames == 0
                  && past.left[0] == 0.0f,
              "stop, start edge: the segment past the end is zeros, not counted");
    }
    // A fill resumed inside a segment after a drop, then the stop in it
    {
        TLockedMemoryPool pool;
        std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
        start(*rab, 0);
        fill(*rab, 0);
        rab->begin_fill(1, 500);
        write(*rab, 1, 500, 900);
        rab->end_at(at_segment(1, 900));
        check(rab->end_frame() == at_segment(1, 900), "stop, resumed fill: the end set");
        Read last(*rab, at_segment(1), S);
        bool right = last.result.outcome == Outcome::Complete;
        for (nframes_t i = 0; i < S; ++i) {
            const audio_sample_t expected = (i >= 500 && i < 900) ? content(at_segment(1, i), 0, s_start) : 0.0f;
            right = right && last.left[i] == expected;
        }
        check(right, "stop, resumed fill: zeros before the resume point, its own samples, zeros past the end");
        check(last.result.missingFrames == 500, "stop, resumed fill: the dropped frames counted as missing, those past the end not");
    }
}

// A stop on a segment's edge: a take of exactly k·2048 frames, io asks
// for segment k before the stop. After the stop segment k is past the end:
// zeros, not counted, Complete, has_frames() true; io, which set the end,
// writes the file only up to it
static void test_stop_on_an_edge()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
    start(*rab, 0);
    for (segment_position_t segment = 0; segment < 4; ++segment) {
        fill(*rab, segment);
    }
    Read before(*rab, at_segment(3), S);
    check(!rab->has_frames(at_segment(4), S), "edge: segment 4 asked before the stop: not yet");
    rab->end_at(at_segment(4));
    check(rab->has_frames(at_segment(4), S), "edge: after the stop, segment 4 is past the end: there");
    Read past(*rab, at_segment(4), S);
    check(past.result.outcome == Outcome::Complete && past.result.missingFrames == 0 && past.result.lateFrames == 0
              && past.all_written() && past.left[0] == 0.0f,
          "edge: a read past the end is zeros, not counted, complete");
    check(rab->end_frame() == at_segment(4), "edge: the end io set: the file stops at 4 segments");
    check(!rab->next_segment_to_fill(), "edge: nothing to fill past the end");
    // Past the end, also after a step back below the lowest readable segment
    Read further(*rab, at_segment(5), S);
    Read back(*rab, at_segment(4), S);
    check(further.result.outcome == Outcome::Complete && back.result.outcome == Outcome::Complete && back.result.missingFrames == 0,
          "edge: a read at or past the end is complete, never NeedsStart");
}

// The stop after a drop: no fill going on, the end inside a segment the
// filler skipped
static void test_stop_after_a_drop()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, OneThread);
    start(*rab, 0);
    for (segment_position_t segment = 0; segment < 3; ++segment) {
        fill(*rab, segment);
    }
    // Segment 3 and the start of 4 dropped, then the stop at 100 frames into 4
    rab->skip_to(4);
    rab->end_at(at_segment(4, 100));
    check(rab->end_frame() == at_segment(4, 100), "drop stop: the end set");
    check(rab->has_frames(at_segment(3), 2 * S), "drop stop: segments 3 and 4 are there");
    Read rest(*rab, at_segment(3), 2 * S);
    check(rest.result.outcome == Outcome::Complete && rest.result.missingFrames == S + 100 && rest.all_written(),
          "drop stop: segment 3 and the 100 frames of 4 missing, the rest of 4 past the end not counted");
    check(!rab->next_segment_to_fill(), "drop stop: nothing to fill past the end");
}

static void test_start_at()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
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
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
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
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, OneThread);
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
            // The abort ends it, not RealtimeSanitizer (test_death.h)
            death_test_child_begins();
            body();
            _exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    };
    // The child ran to its end and exited with 0: no abort, no other signal
    auto exits_cleanly = [](auto&& body) {
        std::fflush(stdout);
        pid_t child = fork();
        if (child == 0) {
            body();
            _exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    };
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(0);
              rab->begin_fill(1);
          }),
          "debug: two fills at once assert");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(4);
              rab->end_fill(5);
          }),
          "debug: ending a fill of another segment asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(0, at_segment(100));
              rab->begin_fill(0);
              rab->start_at(0, at_segment(100));
          }),
          "debug: start_at() during a fill asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(0, at_segment(100));
              std::optional<segment_position_t> next = rab->next_segment_to_fill();
              rab->start_at(at_segment(10), at_segment(100));
              rab->begin_fill(*next);
          }),
          "debug: a segment taken before a start and begun after it asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(0, at_segment(100));
              std::vector<audio_sample_t> out(Ahead * S + 1);
              audio_sample_t* destination[1] = {out.data()};
              (void)rab->read(0, Ahead * S + 1, destination);
          }),
          "debug: a read that ends past the segments io fills asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, Ahead, Behind, OneThread);
              rab->start_at(at_segment(10), at_segment(100));
              (void)rab->has_frames(at_segment(10), Ahead * S + 1);
          }),
          "debug: has_frames() that ends past the segments io fills asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, OneThread);
              rab->start_at(0);
              rab->begin_fill(0);
              rab->end_fill(0, 300);
              rab->end_at(300);
          }),
          "debug: a stop inside a segment already ended asserts (the stop ends the fill itself)");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, OneThread);
              rab->start_at(0);
              rab->begin_fill(0);
              rab->cancel_fill(0);
              rab->end_at(300);
          }),
          "debug: a stop inside a segment given up asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, OneThread);
              rab->start_at(0);
              rab->begin_fill(0, 500);
              rab->end_at(300);
          }),
          "debug: a stop before the first frame of the fill going on asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, OneThread);
              rab->start_at(0);
              rab->begin_fill(0);
              rab->end_at(at_segment(1, 1));
          }),
          "debug: a stop past the segment of the fill going on asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, OneThread);
              rab->start_at(0);
              rab->end_at(at_segment(2));
              rab->end_at(at_segment(3));
          }),
          "debug: a second stop asserts (the end is set once)");
    // The write permits (TCrossThreadHeldValue.h)
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, ReaderStreamRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->begin_fill(0);
          }),
          "permits: a filler call on the reader's role asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, WriterRoles);
              rab->start_at(0);
              rab->begin_fill(0);
          }),
          "permits: the owner writing the filler's values after the handover asserts");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, ReaderStreamRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->start_at(at_segment(4));
          }),
          "permits: a start from another role than the owner's asserts");
    check(exits_cleanly([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, WriterRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->begin_fill(0);
              rab->end_fill(0);
              t_set_thread_role(TThreadRole::IO);
              rab->start_at(at_segment(4));
          }),
          "permits: each role on its side, and the owner after it, do not assert");
    check(aborts([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, WriterRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->begin_fill(0);
              rab->end_fill(0);
              t_set_thread_role(TThreadRole::IO);
              rab->end_at(at_segment(1, 100));
              t_set_thread_role(TThreadRole::RT);
              rab->skip_to(2);
          }),
          "permits: a filler call after the stop asserts (the stop took the permit back)");
    check(exits_cleanly([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, WriterRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->begin_fill(0);
              t_set_thread_role(TThreadRole::IO);
              rab->end_at(at_segment(0, 700));
          }),
          "permits: the stop from the owner after the filler's last call does not assert");
    check(exits_cleanly([] {
              TLockedMemoryPool pool;
              std::unique_ptr<Rab> rab = Rab::make(pool, 1, 32, 0, WriterRoles);
              rab->start_at(0);
              t_set_thread_role(TThreadRole::RT);
              rab->begin_fill(0);
              rab->end_fill(0);
              t_set_thread_role(TThreadRole::IO);
              rab->end_at(at_segment(1, 100));
              std::vector<audio_sample_t> out(2 * S);
              audio_sample_t* destination[1] = {out.data()};
              (void)rab->read(0, 2 * S, destination);
          }),
          "permits: the stop with no fill going on after an audio-thread filler, then io's read, do not assert");
#endif
}

// The writer's sample of a frame in a channel: exact in a float below 2^23
static audio_sample_t take_sample(frame_position_t frame, std::uint32_t channel)
{
    return audio_sample_t(frame + 1) + 0.5f * audio_sample_t(channel);
}

// The requirement of 9b (Remon, 2026-11-28): when io cannot keep up for a
// while and then catches up, the file is still right. It has the take's
// full length, every frame sits at its own position, and there are zeros
// exactly where io could not keep up: nothing shifts, nothing old leaks in.
//
// The writer's shape: 32 segments ahead, none behind. The filler (as the
// audio thread) writes cycles of 32 to 511 frames, forward. When it has no
// slot for a cycle's segment it drops those frames, records them, and skips
// to that segment; filling resumes inside a segment with zeros before the
// resume point. At the stop io (the reader's thread here, after the filler
// let go) ends the last, partial segment and sets the end. The reader (as io) reads segment by segment into the file (every
// other segment after has_frames(), the others by reading again while
// late), and stalls three times until the filler is 72 segments past it,
// more than the 32 ahead. The reader's waits spin with a yield: a stress test.
static void test_writer_catches_up()
{
    TLockedMemoryPool pool;
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, 32, 0, WriterRoles);
    rab->start_at(0);
    const frame_position_t take = at_segment(400, 777);
    std::vector<std::uint8_t> dropped(std::size_t(take), 0);
    std::vector<audio_sample_t> fileLeft(std::size_t(take) + S, -1.0f);
    std::vector<audio_sample_t> fileRight(std::size_t(take) + S, -1.0f);
    std::atomic<frame_position_t> fillerAt{0};
    std::atomic<segment_position_t> readerAt{0};
    std::atomic<bool> stalling{false};
    // The test's stand-in for the stop's forward: the filler's last call is
    // done.
    // Who writes: the filler thread, once, after its last fill.
    // Guarantees: stored after every write of the filler.
    // Who reads: the reader thread (as io), before each read.
    // Guarantees: true: the filler acts no more, so io may stop the buffer.
    std::atomic<bool> fillerDone{false};
    bool stopped = false;
    long missingFrames = 0;
    frame_position_t fileEnd = Rab::NoEnd;
    bool readPastTheTake = false;

    std::thread filler([&] {
        t_set_thread_role(TThreadRole::RT);
        std::mt19937 random(5);
        frame_position_t position = 0;
        std::optional<segment_position_t> filling;
        while (position < take) {
            const frame_position_t cycleEnd = std::min(take, position + frame_position_t(32 + random() % 480));
            frame_position_t frame = position;
            while (frame < cycleEnd) {
                const segment_position_t segment = Rab::segment_of(frame);
                const auto offset = nframes_t(frame - at_segment(segment));
                const auto length = nframes_t(std::min<frame_position_t>(S - offset, cycleEnd - frame));
                if (filling != segment) {
                    rab->skip_to(segment);
                    if (rab->next_segment_to_fill() != segment) {
                        std::fill(dropped.begin() + frame, dropped.begin() + frame + length, std::uint8_t(1));
                        frame += length;
                        continue;
                    }
                    rab->begin_fill(segment, offset);
                    filling = segment;
                }
                for (std::uint32_t channel = 0; channel < 2; ++channel) {
                    audio_sample_t* samples = rab->fill_samples(segment, channel);
                    for (nframes_t i = 0; i < length; ++i) {
                        samples[offset + i] = take_sample(frame + frame_position_t(i), channel);
                    }
                }
                frame += length;
                if (offset + length == S) {
                    rab->end_fill(segment);
                    filling.reset();
                }
            }
            position = cycleEnd;
            fillerAt.store(position, std::memory_order_relaxed);
            std::this_thread::yield();
            // Paced as the audio thread is: outside the stalls io keeps up, so
            // the filler runs at most 8 segments ahead of the reader; during a
            // stall at most to the stall's target, 72, so the drops per stall
            // are set by the filler's position, not by the scheduler
            while (Rab::segment_of(position)
                   > readerAt.load(std::memory_order_relaxed) + (stalling.load(std::memory_order_relaxed) ? 72 : 8)) {
                std::this_thread::yield();
            }
        }
        // The audio thread lets go; the stop itself is io's (the stop's
        // forward after applied, here this flag)
        fillerDone.store(true, std::memory_order_release);
    });

    std::thread reader([&] {
        t_set_thread_role(TThreadRole::IO);
        const segment_position_t stalls[] = {40, 150, 300};
        segment_position_t segment = 0;
        while (true) {
            // The stop, io's own transfer: no read runs during it, and the
            // filler let go (one call, with or without a fill going on)
            if (!stopped && fillerDone.load(std::memory_order_acquire)) {
                rab->end_at(take);
                stopped = true;
            }
            const frame_position_t end = rab->end_frame();
            if (end != Rab::NoEnd && at_segment(segment) >= end) {
                break;
            }
            // A reader that never sets the end would read on past the take
            if (at_segment(segment) >= take) {
                readPastTheTake = true;
                break;
            }
            if (std::find(std::begin(stalls), std::end(stalls), segment) != std::end(stalls)
                && fillerAt.load(std::memory_order_relaxed) < std::min(take, at_segment(segment + 72))) {
                stalling.store(true, std::memory_order_relaxed);
                std::this_thread::yield();
                continue;
            }
            stalling.store(false, std::memory_order_relaxed);
            // Even segments: wait for has_frames(), then read. Odd segments:
            // read at once and read again while late, so read() itself must
            // never take a segment that is just finishing for missing
            if (segment % 2 == 0 && !rab->has_frames(at_segment(segment), S)) {
                std::this_thread::yield();
                continue;
            }
            audio_sample_t* destination[2] = {fileLeft.data() + at_segment(segment), fileRight.data() + at_segment(segment)};
            const Rab::ReadResult read = rab->read(at_segment(segment), S, destination);
            if (read.outcome == Rab::Outcome::Late) {
                std::this_thread::yield();
                continue;
            }
            missingFrames += read.missingFrames;
            // io writes the file only up to the end it set
            fileEnd = rab->end_frame();
            ++segment;
            readerAt.store(segment, std::memory_order_relaxed);
        }
    });
    filler.join();
    reader.join();

    long wrong = 0, droppedFrames = 0;
    for (frame_position_t frame = 0; frame < take; ++frame) {
        const auto f = std::size_t(frame);
        if (dropped[f]) {
            ++droppedFrames;
            wrong += fileLeft[f] != 0.0f || fileRight[f] != 0.0f;
        } else {
            wrong += fileLeft[f] != take_sample(frame, 0) || fileRight[f] != take_sample(frame, 1);
        }
    }
    std::printf("writer: %ld frames of %lld dropped, %ld missing frames read, %ld wrong\n", droppedFrames,
                static_cast<long long>(take), missingFrames, wrong);
    check(!readPastTheTake && fileEnd == take, "writer: the reader's file has the take's length, it learned the end");
    check(wrong == 0, "writer: every frame its own sample, zeros exactly where dropped");
    check(droppedFrames > at_segment(3 * 32), "writer: the stalls were longer than the segments ahead");
    // Each stall drops about 72 − 32 = 40 segments; outside them io keeps up
    check(droppedFrames < at_segment(3 * 50), "writer: the filler caught up after each stall (drops bounded)");
    check(missingFrames == droppedFrames, "writer: every dropped frame read as missing, none silent");
}

// The two threads, driven as the stream will drive them: the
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
    std::unique_ptr<Rab> rab = Rab::make(pool, 2, Ahead, Behind, ReaderStreamRoles);
    // This thread is the audio thread here: it reads
    t_set_thread_role(TThreadRole::RT);
    const frame_position_t end = frame_position_t(1) << 20;
    constexpr long Reads = 20000;

    std::atomic<std::uint64_t> asked{0};
    std::atomic<frame_position_t> askedFrame{0};
    std::atomic<std::uint64_t> acknowledged{0};
    std::atomic<bool> done{false};
    std::atomic<long> readsDone{0};

    std::thread io([&] {
        t_set_thread_role(TThreadRole::IO);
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
            if (zeros != read.result.lateFrames + read.result.missingFrames) {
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
    t_set_thread_role(TThreadRole::IO);
    std::printf("two threads: %ld complete, %ld late, %ld starts, %ld starts before an answer, %ld reads back, %ld wrong\n",
                complete, late, starts, startsBeforeAnswer, readBack, wrong);
    check(wrong == 0, "two threads: every sample its frame's and its start's, zeros only where late or missing");
    check(heldButNotComplete == 0, "two threads: has_frames() true means the read is complete");
    check(complete > 0 && late > 0 && starts > 0 && readBack > 0, "two threads: every case met");
}

int main()
{
    // The owner is io; the tests on one thread run every role here
    t_set_thread_role(TThreadRole::IO);
    test_segment_slots();
    test_making();
    test_fill_and_read();
    test_segment_passed_while_filled();
    test_missing();
    test_zeros_around_a_cut();
    test_end_set_later();
    test_stop_before_any_fill();
    test_stop_branches();
    test_stop_on_an_edge();
    test_stop_after_a_drop();
    test_start_at();
    test_slots_reused();
    test_has_frames();
    test_debug_checks();
    test_two_threads();
    test_writer_catches_up();

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
