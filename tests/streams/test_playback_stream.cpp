// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the playback stream (step 10, the plan's §2): the jump
// (P1), the enter (P2), the read and the refill (P3), the recovery after
// NeedsStart (P4), the release (P5), the counters, the read assert and the
// freewheel question. The transfers run in a small loop of the test, not on
// io.
// - A jump, then reads until io confirms it: zeros, counted as waiting;
//   then the file's own frames.
// - A jump inside the window (ahead, and back inside the kept segments): no
//   zeros, the file's frames at once; how many late frames follow a jump
//   back.
// - A jump outside the window while confirmed: waiting, then the frames.
// - A free followed at once by a jump: the newest request wins, the RAB is
//   kept and started again, and nothing reads the old RAB.
// - Many requests in a row (an even and an odd count), and frees in a row:
//   io serves the newest at its own frame; the next jump starts.
// - Requests with no pause while io serves on the ring (also under TSan):
//   a request that meets io reading is served at its own ring.
// - An enter (P2): late zeros before the confirmation, then the file; a
//   re-enter after a free waits for its own confirmation.
// - The freewheel question: false before the confirmation, then the RAB's;
//   true after a failed start.
// - A jump before an enter is confirmed: waiting; a jump inside the window
//   after a confirmed enter: the file at once.
// - NeedsStart in Release (P4): missing, then the stream's own request,
//   late, then the file.
// - A failed start (no file, a file unlike its description): confirmed
//   as failed, the reads are missing, the next jump tries again; a read
//   error: its segment counted missing.
// - A file at another rate than the output's: output frames, converted.
// - The refill's rings per second of playback, per threshold.
// - The read assert (Debug): an unreported jump aborts.
// - Two threads (also under TSan): the audio thread reads, jumps, leaves
//   and enters; io serves only when the stream rings.
// Under RTSan the real-time calls (rt_jump(), rt_read(), the ring) are
// checked by the sanitizer itself.

#include "TLockedMemoryPool.h"
#include "TPlaybackStream.h"
#include "TThreadRole.h"
#include "TThreadWake.h"
#include "test_death.h"
#include "test_signals.h"

#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

#include <sys/prctl.h>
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

static constexpr std::uint32_t Rate = 48000;
// The resampler for a file at another rate than the output's
static constexpr TResamplerChoice ResamplerChoice{};
static constexpr frame_position_t Frames = 48000 * 30;
static constexpr nframes_t Cycle = 512;
static constexpr frame_position_t S = TRandomAccessBuffer::SegmentFrames;

// The test's wake: the rings counted, and a wake for the two-thread test
struct Rings
{
    /// The rings so far.
    /// Who writes: the audio thread (ring()).
    /// Guarantees: a sum, it protects no other data.
    /// Who reads: the test's main thread, after the audio thread's calls.
    /// Guarantees: the sum of the rings before that point.
    std::atomic<int> count{0};
    TThreadWake wake;
    static void ring(void* context) T_REALTIME_SAFE
    {
        auto* self = static_cast<Rings*>(context);
        self->count.fetch_add(1, std::memory_order_relaxed);
        self->wake.signal();
    }
};

// Two channels of the audio thread's destination
struct Out
{
    std::vector<audio_sample_t> left = std::vector<audio_sample_t>(Cycle);
    std::vector<audio_sample_t> right = std::vector<audio_sample_t>(Cycle);
    audio_sample_t* channels[2] = {left.data(), right.data()};

    bool is_file(frame_position_t frame) const
    {
        for (nframes_t i = 0; i < Cycle; ++i) {
            const float expected = TestSignals::ramp(nframes_t(frame + frame_position_t(i)));
            if (left[i] != expected || right[i] != expected) {
                return false;
            }
        }
        return true;
    }
    bool is_zero() const
    {
        return std::all_of(left.begin(), left.end(), [](float v) { return v == 0.0f; })
            && std::all_of(right.begin(), right.end(), [](float v) { return v == 0.0f; });
    }
    // Each frame is the file's or a zero; the zeros where the file is not 0
    long zeros_or_wrong(frame_position_t frame, bool& wrong) const
    {
        long zeros = 0;
        for (nframes_t i = 0; i < Cycle; ++i) {
            const float expected = TestSignals::ramp(nframes_t(frame + frame_position_t(i)));
            if (left[i] == expected && right[i] == expected) {
                continue;
            }
            if (left[i] == 0.0f && right[i] == 0.0f) {
                ++zeros;
            } else {
                wrong = true;
            }
        }
        return zeros;
    }
};

// The test loop: io's part, in order, until nothing is due (it puts the
// stream back itself while more is due)
static TStreamTransferResult run_io(TPlaybackStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    TStreamTransferResult first = stream.io_serve();
    for (TStreamTransferResult more = first; more.moreDue;) {
        more = stream.io_serve();
    }
    t_set_thread_role(TThreadRole::RT);
    return first;
}

// The same, for a test that needs no result: run_io() looks at every one
static void serve(TPlaybackStream& stream)
{
    const TStreamTransferResult first = run_io(stream);
    (void)first.outcome;
}

static void read(TPlaybackStream& stream, frame_position_t frame, Out& out)
{
    stream.rt_read(frame, Cycle, out.channels);
}

// The end of each test: a free, served, so the stream holds nothing
static void finish(TPlaybackStream& stream)
{
    t_set_thread_role(TThreadRole::RT);
    stream.rt_free();
    serve(stream);
}

static TStreamDescription description(const QString& file, std::uint32_t channels = 2)
{
    TStreamDescription d;
    d.fileName = file;
    d.channels = channels;
    d.fileSampleRate = Rate;
    return d;
}

static QString write_scenario(const QTemporaryDir& dir, const char* name, int channels, const char* faults, std::uint32_t rate = Rate)
{
    const QString path = dir.filePath(QLatin1String(name));
    QFile out(path);
    QString list;
    for (int c = 0; c < channels; ++c) {
        list += (c ? QStringLiteral(", ") : QString()) + QStringLiteral(R"({"signal": "ramp"})");
    }
    const QByteArray scenario = QStringLiteral(R"(# tscenario 1
{"rate": %1, "frames": %2, "channels": [%3], "faults": %4})")
                                    .arg(rate)
                                    .arg(Frames)
                                    .arg(list, QLatin1String(faults))
                                    .toUtf8();
    if (!out.open(QIODevice::WriteOnly) || out.write(scenario) != scenario.size()) {
        return {};
    }
    return path;
}

static void test_jump_waits_then_reads(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);

    const frame_position_t at = 3 * S + 100;
    stream.rt_jump(at);
    check(rings.count == 1, "jump: one ring for the new request");
    Out out;
    read(stream, at, out);
    const bool firstZero = out.is_zero();
    read(stream, at + Cycle, out);
    check(firstZero && out.is_zero() && stream.waiting_frames() == 2 * Cycle && stream.late_frames() == 0,
          "jump: before io confirms it, zeros counted as waiting, not late");

    const TStreamTransferResult started = run_io(stream);
    read(stream, at + 2 * Cycle, out);
    check(started.outcome == TStreamTransferResult::Outcome::Started && out.is_file(at + 2 * Cycle)
              && stream.waiting_frames() == 2 * Cycle && stream.late_frames() == 0 && stream.missing_frames() == 0,
          "jump: after the confirmation the file's own frames, nothing late or missing");
    finish(stream);
    check(pool.buffers_in_use() == 0, "jump: the free gives the RAB's memory back");
}

static void test_jump_inside_window(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    serve(stream);
    Out out;
    read(stream, 0, out);

    const std::uint64_t waitingBefore = stream.waiting_frames();
    const std::uint64_t lateBefore = stream.late_frames();
    const frame_position_t ahead = 5 * S + 300;
    stream.rt_jump(ahead);
    read(stream, ahead, out);
    check(out.is_file(ahead) && stream.waiting_frames() == waitingBefore && stream.late_frames() == lateBefore,
          "inside the window, ahead: no new request, no zeros, the file's frames at once");
    finish(stream);
}

static void test_jump_back_inside_kept(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    serve(stream);
    Out out;
    // Play 16 segments; io serves when the stream rings
    frame_position_t frame = 0;
    for (; frame < 16 * S; frame += Cycle) {
        const int rung = rings.count;
        read(stream, frame, out);
        if (rings.count != rung) {
            serve(stream);
        }
    }

    // Back 8 segments, within the 12 kept behind
    const frame_position_t back = frame - 8 * S + 17;
    const std::uint64_t waitingBefore = stream.waiting_frames();
    stream.rt_jump(back);
    read(stream, back, out);
    check(out.is_file(back) && stream.waiting_frames() == waitingBefore,
          "inside the kept segments, back: no new request, no zeros, the file's frames at once");

    // Play on from there for 30 segments, io serving at the rings only
    bool allFile = true;
    const std::uint64_t lateBefore = stream.late_frames();
    for (frame = back + Cycle; frame < back + 30 * S; frame += Cycle) {
        const int rung = rings.count;
        read(stream, frame, out);
        allFile = allFile && out.is_file(frame);
        if (rings.count != rung) {
            serve(stream);
        }
    }
    std::printf("back inside the kept segments: %llu late frames over the next 30 segments\n",
                static_cast<unsigned long long>(stream.late_frames() - lateBefore));
    check(allFile && stream.late_frames() == lateBefore,
          "back inside the kept segments: playing on, every frame the file's, none late");
    finish(stream);
}

static void test_jump_outside_window(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    serve(stream);
    Out out;
    read(stream, 0, out);

    const frame_position_t far = 300 * S + 9;
    const std::uint64_t waitingBefore = stream.waiting_frames();
    const int rung = rings.count;
    stream.rt_jump(far);
    read(stream, far, out);
    check(rings.count == rung + 1 && out.is_zero() && stream.waiting_frames() == waitingBefore + Cycle,
          "outside the window, confirmed: a new request, waiting zeros");
    const TStreamTransferResult started = run_io(stream);
    read(stream, far + Cycle, out);
    check(started.outcome == TStreamTransferResult::Outcome::Started && out.is_file(far + Cycle),
          "outside the window: after the confirmation, the frames");
    finish(stream);
}

static void test_free_then_jump(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    serve(stream);
    Out out;
    read(stream, 0, out);
    const std::size_t inUse = pool.buffers_in_use();

    // A free and at once a jump inside the old window, before io ran: a
    // read of the old RAB would give the file's frames, the right answer is
    // waiting zeros
    stream.rt_free();
    stream.rt_jump(2 * Cycle);
    const std::uint64_t waitingBefore = stream.waiting_frames();
    const std::uint64_t lateBefore = stream.late_frames();
    read(stream, 2 * Cycle, out);
    check(out.is_zero() && stream.waiting_frames() == waitingBefore + Cycle && stream.late_frames() == lateBefore,
          "free, then jump: before io, waiting zeros: the old RAB is not read");

    // io serves the newest, the jump: a start on the RAB it has, not a
    // release and a new RAB
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult first = stream.io_serve();
    t_set_thread_role(TThreadRole::RT);
    check(first.outcome == TStreamTransferResult::Outcome::Started && pool.buffers_in_use() == inUse,
          "free, then jump: the newest request wins, the RAB is started again");
    serve(stream);
    read(stream, 3 * Cycle, out);
    check(out.is_file(3 * Cycle), "free, then jump: the jump's frames");

    // A free that io serves, then a jump: a new RAB from the pool
    stream.rt_free();
    const TStreamTransferResult released = run_io(stream);
    check(released.outcome == TStreamTransferResult::Outcome::Released && pool.buffers_in_use() == 0,
          "free served: Release, the RAB's memory back");
    stream.rt_jump(7 * S);
    serve(stream);
    read(stream, 7 * S, out);
    check(out.is_file(7 * S) && pool.buffers_in_use() == inUse, "jump after a served free: a new RAB, the file's frames");
    finish(stream);
}

// Many requests in a row, io not running between them: io serves the
// newest, at its own frame, from either frame slot; and frees in a row,
// each served or not, leave the next jump free to start. Consecutive
// frames lie more than the window apart, so a start at the request before
// the newest would not hold the newest's frame
static void test_many_requests(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    Out out;
    // Every jump outside the window is a request with a ring, so the rings
    // are the count: 100, then 201, one even and one odd
    int count = 0;
    for (int requests = 100; requests <= 101; ++requests) {
        frame_position_t frame = 0;
        for (int i = 0; i < requests; ++i) {
            frame = frame_position_t(i % 7) * 25 * S + 17 + frame_position_t(requests);
            stream.rt_jump(frame);
        }
        count += requests;
        serve(stream);
        const std::uint64_t waitingBefore = stream.waiting_frames();
        const std::uint64_t lateBefore = stream.late_frames();
        read(stream, frame, out);
        check(rings.count.load() == count && out.is_file(frame) && stream.waiting_frames() == waitingBefore
                  && stream.late_frames() == lateBefore,
              count % 2 ? "many requests: io serves the newest at its frame (an odd count)"
                        : "many requests: io serves the newest at its frame (an even count)");
    }

    // Frees in a row, served at an even and at an odd count
    for (int i = 0; i < 40; ++i) {
        stream.rt_free();
        ++count;
        if (i % 3 == 0) {
            serve(stream);
        }
    }
    serve(stream);
    check(rings.count.load() == count && pool.buffers_in_use() == 0, "frees in a row: the RAB given back");
    stream.rt_jump(5 * S);
    serve(stream);
    read(stream, 5 * S, out);
    check(out.is_file(5 * S), "frees in a row: the next jump starts and reads the file");
    finish(stream);
}

// An enter (P2): its reads before io confirms are late, not waiting; then
// the file. A re-enter after a served free waits for its own confirmation
static void test_enter(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    Out out;
    const frame_position_t at = 4 * S + 9;
    stream.rt_enter(at);
    check(rings.count == 1, "enter: one ring for the request");
    read(stream, at, out);
    check(out.is_zero() && stream.late_frames() == Cycle && stream.waiting_frames() == 0,
          "enter: a read before io confirms is late zeros, not waiting");
    serve(stream);
    read(stream, at + Cycle, out);
    check(out.is_file(at + Cycle) && stream.late_frames() == Cycle, "enter: after the confirmation, the file's frames");

    stream.rt_free();
    serve(stream);
    check(pool.buffers_in_use() == 0, "re-enter: the free served first, the RAB given back");
    stream.rt_enter(10 * S);
    read(stream, 10 * S, out);
    check(out.is_zero() && stream.late_frames() == 2 * Cycle, "re-enter: waits for its own confirmation (late)");
    serve(stream);
    read(stream, 10 * S + Cycle, out);
    check(out.is_file(10 * S + Cycle), "re-enter: then the file's frames");
    finish(stream);
}

// The freewheel question at the next read's frame: false until io
// confirmed, then the RAB's answer; true after a failed start (the read
// gives all it ever will)
static void test_has_frames(const QTemporaryDir& dir, const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    {
        TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        Out out;
        stream.rt_jump(0);
        check(!stream.rt_has_frames(0, Cycle), "has frames: false before io confirmed");
        serve(stream);
        check(stream.rt_has_frames(0, Cycle), "has frames: true once io filled");
        read(stream, 0, out);
        check(out.is_file(0), "has frames: the read that follows gives the file");
        // Outside the window: a new request, so false again until io confirms
        stream.rt_jump(60 * S);
        check(!stream.rt_has_frames(60 * S, Cycle), "has frames: false after a jump outside the window");
        serve(stream);
        check(stream.rt_has_frames(60 * S, Cycle), "has frames: true once io confirmed the jump");
        finish(stream);
    }
    {
        TPlaybackStream stream(description(dir.filePath(QStringLiteral("none.tscenario"))), Frames, Rate, ResamplerChoice, pool,
                               {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        stream.rt_jump(0);
        serve(stream);
        check(stream.rt_has_frames(0, Cycle), "has frames: true after a failed start (no wait makes it better)");
        finish(stream);
    }
}

// A jump before an enter is confirmed counts as waiting (the jump's kind);
// a jump inside the window after a confirmed enter reads at once
static void test_enter_then_jump(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    Out out;
    stream.rt_enter(0);
    stream.rt_jump(8 * S);
    read(stream, 8 * S, out);
    check(out.is_zero() && stream.waiting_frames() == Cycle && stream.late_frames() == 0,
          "enter, then jump before io: the silence is waiting, not late");
    serve(stream);
    read(stream, 8 * S + Cycle, out);
    check(out.is_file(8 * S + Cycle), "enter, then jump: the jump's frames");
    finish(stream);

    stream.rt_enter(2 * S);
    serve(stream);
    read(stream, 2 * S, out);
    const int rung = rings.count;
    stream.rt_jump(6 * S + 5);
    read(stream, 6 * S + 5, out);
    check(rings.count == rung && out.is_file(6 * S + 5) && stream.waiting_frames() == Cycle && stream.late_frames() == 0,
          "confirmed enter, then a jump inside the window: no request, the file at once");
    finish(stream);
}

// NeedsStart in Release (P4): a read far behind the kept segments, with no
// jump reported, gives missing zeros, then the stream's own request of the
// enter kind at the next read's frame: late zeros until io confirms, then
// the file. In Debug the read assert fires first (test_read_assert)
static void test_needs_start_recovery(const QString& file)
{
#ifndef NDEBUG
    (void)file;
    std::printf("NeedsStart recovery: skipped (Debug asserts instead)\n");
#else
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    Out out;
    stream.rt_jump(40 * S);
    serve(stream);
    read(stream, 40 * S, out);
    const int rung = rings.count;
    // Unreported: back to 0, far below the kept segments
    read(stream, 0, out);
    check(out.is_zero() && stream.missing_frames() == Cycle && rings.count == rung + 1,
          "NeedsStart recovery: missing zeros, and a request of the stream's own");
    read(stream, Cycle, out);
    check(out.is_zero() && stream.late_frames() == Cycle && stream.waiting_frames() == 0,
          "NeedsStart recovery: late zeros until io confirms");
    serve(stream);
    read(stream, 2 * Cycle, out);
    check(out.is_file(2 * Cycle), "NeedsStart recovery: then the file's frames where reading is");
    finish(stream);
#endif
}

// The audio thread makes requests with no pause while io serves on the
// ring: a request made during io's reads is not served then (Outdated), and
// its ring brings io back. The last request is served at its own frame
static void test_requests_while_io_reads(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    // The end of the test.
    // Who writes: the test's main thread, once, after its last request.
    // Guarantees: stored before the wake's signal.
    // Who reads: the io thread, after each wake.
    // Guarantees: true: no request follows; io serves what is left and ends.
    std::atomic<bool> done{false};
    // io's own count of Outdated serves, read by the main thread after the join
    long outdated = 0;
    std::thread io([&] {
        t_set_thread_role(TThreadRole::IO);
        const auto serve_all = [&] {
            for (TStreamTransferResult r = stream.io_serve();; r = stream.io_serve()) {
                outdated += r.outcome == TStreamTransferResult::Outcome::Outdated;
                if (!r.moreDue) {
                    break;
                }
            }
        };
        while (!done.load(std::memory_order_acquire)) {
            rings.wake.wait_and_take_all();
            serve_all();
        }
        serve_all();
    });

    t_set_thread_role(TThreadRole::RT);
    frame_position_t frame = 0;
    for (int i = 0; i < 20000; ++i) {
        frame = frame_position_t(i % 11) * 25 * S + frame_position_t(i % 5);
        stream.rt_jump(frame);
    }
    done.store(true, std::memory_order_release);
    rings.wake.signal();
    io.join();
    // io ran its last serve after the last request: confirmed at its frame
    Out out;
    read(stream, frame, out);
    check(out.is_file(frame), "requests while io reads: the last request served at its frame");
    std::printf("requests while io reads: %ld of 20000 requests met io reading (Outdated)\n", outdated);
    t_set_thread_role(TThreadRole::RT);
    stream.rt_free();
    t_set_thread_role(TThreadRole::IO);
    while (stream.io_serve().moreDue) {
    }
    check(pool.buffers_in_use() == 0, "requests while io reads: the RAB given back");
}

static void test_start_failed(const QTemporaryDir& dir, const QString& mono)
{
    TLockedMemoryPool pool;
    Rings rings;
    {
        TPlaybackStream stream(description(dir.filePath(QStringLiteral("none.tscenario"))), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        stream.rt_jump(0);
        const TStreamTransferResult result = run_io(stream);
        Out out;
        read(stream, 0, out);
        check(result.outcome == TStreamTransferResult::Outcome::StartFailed && out.is_zero() && stream.missing_frames() == Cycle
                  && stream.waiting_frames() == 0 && pool.buffers_in_use() == 0,
              "start failed, no file: confirmed as failed, the read is missing (not waiting), no memory held");
        // The next request tries again; nothing retried in between
        const int rung = rings.count;
        read(stream, Cycle, out);
        stream.rt_jump(5 * S);
        const TStreamTransferResult again = run_io(stream);
        check(rings.count == rung + 1 && again.outcome == TStreamTransferResult::Outcome::StartFailed && stream.missing_frames() == 2 * Cycle,
              "start failed: no retry by itself, the next jump tries again");
        finish(stream);
    }
    {
        // A mono file under a stereo description
        TPlaybackStream stream(description(mono), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        stream.rt_jump(0);
        const TStreamTransferResult result = run_io(stream);
        Out out;
        read(stream, 0, out);
        check(result.outcome == TStreamTransferResult::Outcome::StartFailed && pool.buffers_in_use() == 0 && out.is_zero()
                  && stream.missing_frames() == Cycle,
              "start failed, a file unlike its description: confirmed as failed, the read is missing");
        finish(stream);
    }
}

static void test_output_rate(const QString& file44)
{
    // A 44.1 kHz file at an output rate of 48 kHz: the reader converts, the
    // stream's frames are output frames
    TLockedMemoryPool pool;
    Rings rings;
    TStreamDescription d = description(file44);
    d.fileSampleRate = 44100;
    TPlaybackStream stream(d, Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    const frame_position_t at = 10 * S;
    stream.rt_jump(at);
    const TStreamTransferResult started = run_io(stream);
    // Output frame n holds the file's ramp at file frame n * 44100 / 48000.
    // The first frames after a start are the resampler's warm-up after its
    // seek (the RAB research §3.7: audiofileio's to fix); measured apart
    double warmUp = 0;
    double after = 0;
    Out out;
    for (frame_position_t frame = at; frame < at + 4 * S; frame += Cycle) {
        const int rung = rings.count;
        read(stream, frame, out);
        for (nframes_t i = 0; i < Cycle; ++i) {
            const double fileFrame = double(frame + frame_position_t(i)) * 44100.0 / 48000.0;
            const double difference = std::abs(double(out.left[i]) * TestSignals::RampFrames - fileFrame);
            (frame + frame_position_t(i) < at + 256 ? warmUp : after) =
                std::max(frame + frame_position_t(i) < at + 256 ? warmUp : after, difference);
        }
        if (rings.count != rung) {
            serve(stream);
        }
    }
    std::printf("output rate: the first 256 frames after the start differ by up to %.1f file frames (the resampler's warm-up), "
                "the next 4 segments by up to %.3f\n",
                warmUp, after);
    check(started.outcome == TStreamTransferResult::Outcome::Started && after < 0.01 && stream.missing_frames() == 0
              && stream.late_frames() == 0,
          "output rate: a 44.1 kHz file read as 48 kHz output frames, the converted ramp over segment edges");
    finish(stream);
}

static void test_read_error(const QString& faulty)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(faulty), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    serve(stream);
    Out out;
    bool readFailed = false;
    for (frame_position_t frame = 0; frame < 12 * S; frame += Cycle) {
        const int rung = rings.count;
        read(stream, frame, out);
        if (rings.count != rung) {
            readFailed = readFailed || run_io(stream).readFailed;
        }
    }
    // The fault lies in segment 3 (written by main()): that segment reads as
    // missing, whole
    check(stream.missing_frames() == std::uint64_t(S) && stream.late_frames() == 0,
          "a read error: its segment counted missing, nothing late");
    finish(stream);
}

static void test_ring_rate(const QString& file)
{
    // 20 seconds of playback; io serves at every ring and puts the stream
    // back while more is due. The rings after the jump's, per second
    for (std::uint32_t below : {4u, 8u, 12u, 16u}) {
        TLockedMemoryPool pool;
        Rings rings;
        TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings}, {.refillBelow = below});
        t_set_thread_role(TThreadRole::RT);
        stream.rt_jump(0);
        serve(stream);
        const int afterJump = rings.count;
        Out out;
        constexpr frame_position_t Seconds = 20;
        for (frame_position_t frame = 0; frame < Seconds * Rate; frame += Cycle) {
            const int rung = rings.count;
            read(stream, frame, out);
            if (rings.count != rung) {
                serve(stream);
            }
        }
        const double perSecond = double(rings.count - afterJump) / double(Seconds);
        std::printf("refill below %u segments: %.2f rings per second of playback, %llu late frames\n", below, perSecond,
                    static_cast<unsigned long long>(stream.late_frames()));
        if (below == TPlaybackStream::Tuning{}.refillBelow) {
            check(perSecond > 1.0 && perSecond < 3.0 && stream.late_frames() == 0,
                  "refill: about 2 rings per second at the default threshold, nothing late");
        }
        finish(stream);
    }
}

static void test_read_assert(const QString& file)
{
#ifdef NDEBUG
    (void)file;
    std::printf("read assert: skipped (no asserts in this build)\n");
#else
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        death_test_child_begins();
        prctl(PR_SET_DUMPABLE, 0);
        std::freopen("/dev/null", "w", stderr);
        TLockedMemoryPool pool;
        Rings rings;
        TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        stream.rt_jump(0);
        serve(stream);
        Out out;
        read(stream, 0, out);
        // A small jump inside the window, not reported
        read(stream, 3 * Cycle, out);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "read assert: an unreported jump inside the window aborts");

    // A read after a free (P5: the audio thread reads no more), and an
    // enter of a stream that plays
    for (int which = 0; which < 2; ++which) {
        std::fflush(stdout);
        pid_t other = fork();
        if (other == 0) {
            death_test_child_begins();
            prctl(PR_SET_DUMPABLE, 0);
            std::freopen("/dev/null", "w", stderr);
            TLockedMemoryPool pool;
            Rings rings;
            TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
            t_set_thread_role(TThreadRole::RT);
            stream.rt_jump(0);
            serve(stream);
            Out out;
            read(stream, 0, out);
            if (which == 0) {
                stream.rt_free();
                read(stream, Cycle, out);
            } else {
                stream.rt_enter(Cycle);
            }
            _exit(0);
        }
        int otherStatus = 0;
        waitpid(other, &otherStatus, 0);
        check(WIFSIGNALED(otherStatus) && WTERMSIG(otherStatus) == SIGABRT,
              which == 0 ? "read assert: a read after a free aborts" : "enter assert: an enter of a stream that plays aborts");
    }
#endif
}

static void test_two_threads(const QString& file)
{
    TLockedMemoryPool pool;
    Rings rings;
    TPlaybackStream stream(description(file), Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    // The end of the test.
    // Who writes: the test's main thread, once, after its last request.
    // Guarantees: stored before the wake's signal.
    // Who reads: the io thread, after each wake.
    // Guarantees: true: no request follows; io serves what is left and ends.
    std::atomic<bool> done{false};

    // io serves only when the stream rang, and puts it back while more is
    // due; the end of the test also signals
    std::thread io([&] {
        t_set_thread_role(TThreadRole::IO);
        while (!done.load(std::memory_order_acquire)) {
            rings.wake.wait_and_take_all();
            while (stream.io_serve().moreDue) {
            }
        }
        while (stream.io_serve().moreDue) {
        }
    });

    t_set_thread_role(TThreadRole::RT);
    std::mt19937 random(7);
    Out out;
    long wrongCycles = 0;
    long fileCycles = 0;
    long cycles = 0;
    frame_position_t frame = 0;
    stream.rt_jump(frame);
    for (int jump = 0; jump < 60; ++jump) {
        for (int i = 0; i < 300; ++i, ++cycles) {
            const std::uint64_t before = stream.waiting_frames() + stream.late_frames() + stream.missing_frames();
            const std::uint64_t waitingBefore = stream.waiting_frames();
            read(stream, frame, out);
            const std::uint64_t counted = stream.waiting_frames() + stream.late_frames() + stream.missing_frames() - before;
            bool wrong = false;
            const long zeros = out.zeros_or_wrong(frame, wrong);
            // Every frame the file's or a zero; the zeros are the counted
            // frames (a waiting cycle is all zeros and counted whole)
            const bool waitingCycle = stream.waiting_frames() != waitingBefore;
            wrong = wrong || std::uint64_t(zeros) > counted || (waitingCycle && (!out.is_zero() || counted != Cycle));
            wrongCycles += wrong;
            fileCycles += counted == 0;
            frame += Cycle;
            if (frame + Cycle >= Frames) {
                frame = 0;
                stream.rt_jump(frame);
            }
            // The audio thread's pace, faster than real time: io gets turns
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        // A jump (near ahead, near back, far), or a leave and an enter
        switch (jump % 4) {
        case 0:
            frame = std::min<frame_position_t>(Frames - 20 * S, frame + 4 * S + 33);
            break;
        case 1:
            frame = std::max<frame_position_t>(0, frame - 3 * S);
            break;
        default:
            frame = frame_position_t(random() % std::uint32_t(Frames - 20 * S));
            break;
        }
        if (jump % 4 == 3) {
            stream.rt_free();
            stream.rt_enter(frame);
        } else {
            stream.rt_jump(frame);
        }
    }
    stream.rt_free();
    done.store(true, std::memory_order_release);
    rings.wake.signal();
    io.join();
    check(wrongCycles == 0, "two threads: every frame the file's or a counted zero");
    check(fileCycles > cycles / 2, "two threads: most cycles are the file's frames (io confirms and fills)");
    check(stream.missing_frames() == 0 && pool.buffers_in_use() == 0, "two threads: nothing missing, the RAB given back");
    std::printf("two threads: %ld cycles, %ld of them the file's, %llu waiting, %llu late frames\n", cycles, fileCycles,
                static_cast<unsigned long long>(stream.waiting_frames()),
                static_cast<unsigned long long>(stream.late_frames()));
}

int main()
{
    QTemporaryDir dir;
    const QString file = write_scenario(dir, "ramp.tscenario", 2, "[]");
    const QString mono = write_scenario(dir, "mono.tscenario", 1, "[]");
    // A read error inside segment 3
    const QString faulty = write_scenario(dir, "faulty.tscenario", 2, R"([{"kind": "read-error", "frame": 6500, "frames": 100}])");
    const QString file44 = write_scenario(dir, "ramp44.tscenario", 2, "[]", 44100);
    if (file.isEmpty() || mono.isEmpty() || faulty.isEmpty() || file44.isEmpty()) {
        std::printf("no scenario\n");
        return 1;
    }

    test_jump_waits_then_reads(file);
    test_jump_inside_window(file);
    test_jump_back_inside_kept(file);
    test_jump_outside_window(file);
    test_free_then_jump(file);
    test_many_requests(file);
    test_requests_while_io_reads(file);
    test_enter(file);
    test_has_frames(dir, file);
    test_enter_then_jump(file);
    test_needs_start_recovery(file);
    test_start_failed(dir, mono);
    test_output_rate(file44);
    test_read_error(faulty);
    test_ring_rate(file);
    test_read_assert(file);
    test_two_threads(file);

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
