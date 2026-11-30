// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the record stream (step 10, the plan's §3): the audio
// thread writes cycles, io empties the buffer into a WAV file and stops it.
// The transfers run in a small loop of the test, not on io (§7b); the file
// is read back and checked frame by frame.
// - A take stopped inside a segment, on a segment's edge, and before any
//   write: the file has the take's length and its own samples.
// - The latency drop: the first frames do not reach the file.
// - A drop: io does not empty the buffer for longer than 32 segments; the
//   file keeps the take's length, zeros exactly where frames were dropped,
//   and the dropped count equals the missing count.
// - One ring per segment the audio thread ends.
// - The freewheel question: no room once the buffer is full, room again
//   after io emptied it.
// - A stop while dropping (inside a segment, on its edge) and in a fill
//   resumed inside a segment; a stop that writes whole segments io did not
//   empty yet; a flush with a limit.
// - A full disk: the failure reported, the buffer emptied on.
// - A file that cannot be opened, and an opened stream never attached:
//   refused or removed, the RAB given back; the opened one's file removed
//   (the rollback of a start that could not happen), and reported.
// - Debug: a write after the stop aborts.
// - Two threads (also under TSan): the audio thread writes, io empties on
//   the stream's rings, then stops it.

#include "TAudioReader.h"
#include "TLockedMemoryPool.h"
#include "TRecordStream.h"
#include "TThreadRole.h"
#include "TThreadWake.h"
#include "test_death.h"

#include <QFile>
#include <QTemporaryDir>

#include <atomic>
#include <cstdio>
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
static constexpr nframes_t Cycle = 512;
static constexpr frame_position_t S = TRandomAccessBuffer::SegmentFrames;

// The take's sample of a frame in a channel: exact in a float below 2^23
static audio_sample_t take_sample(frame_position_t frame, std::uint32_t channel)
{
    return audio_sample_t(frame + 1) + 0.5f * audio_sample_t(channel);
}

// The test's wake: the rings counted, and a wake for the two-thread test
struct Rings
{
    /// The rings so far.
    /// Who writes: the audio thread (the stream's ring).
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

static TAudioEncodeSettings wav_settings()
{
    TAudioEncodeSettings settings;
    settings.writerType = TraversoDAW::WriterType::SNDFILE;
    settings.fileFormat = TraversoDAW::FileFormat::WAV;
    settings.dataFormat = TraversoDAW::DataFormat::FLOAT;
    settings.channelCount = 2;
    settings.sampleRate = Rate;
    settings.ditherType = GDitherNone;
    return settings;
}

static TStreamDescription description(const QString& file)
{
    TStreamDescription d;
    d.fileName = file;
    d.channels = 2;
    d.fileSampleRate = Rate;
    return d;
}

// One cycle of the take from frame on, as the track's input gives it
struct Cycles
{
    std::vector<audio_sample_t> left = std::vector<audio_sample_t>(Cycle);
    std::vector<audio_sample_t> right = std::vector<audio_sample_t>(Cycle);
    const audio_sample_t* channels[2] = {left.data(), right.data()};
    frame_position_t next = 0;

    void write(TRecordStream& stream, nframes_t frames = Cycle)
    {
        for (nframes_t i = 0; i < frames; ++i) {
            left[i] = take_sample(next + frame_position_t(i), 0);
            right[i] = take_sample(next + frame_position_t(i), 1);
        }
        stream.rt_write(channels, frames);
        next += frames;
    }
};

// The test loop: io's flushes, in order, until nothing is due
static void flush(TRecordStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    for (TStreamTransferResult result = stream.io_flush(); result.moreDue; result = stream.io_flush()) {
    }
    t_set_thread_role(TThreadRole::RT);
}

static TStreamTransferResult open(TRecordStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult result = stream.io_open();
    t_set_thread_role(TThreadRole::RT);
    return result;
}

static TStreamTransferResult stop(TRecordStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult result = stream.io_stop();
    t_set_thread_role(TThreadRole::RT);
    return result;
}

// The file read back: its frames and its two channels
struct File
{
    std::uint64_t frames = 0;
    std::vector<audio_sample_t> left;
    std::vector<audio_sample_t> right;
    bool opened = false;

    explicit File(const QString& path)
    {
        auto reader = TAudioReader::open(path);
        if (!reader) {
            return;
        }
        opened = true;
        frames = (*reader)->output_frame_count();
        if (frames == 0) {
            return;
        }
        TAudioBuffer buffer;
        buffer.check_capacity(nframes_t(frames), 2);
        const TAudioFileResult read = (*reader)->read_file_frames(buffer, 0, nframes_t(frames));
        left.assign(buffer.get_channel_buffer(0).data(0, read.frames), buffer.get_channel_buffer(0).data(0, read.frames) + read.frames);
        right.assign(buffer.get_channel_buffer(1).data(0, read.frames), buffer.get_channel_buffer(1).data(0, read.frames) + read.frames);
    }
    bool whole() const { return left.size() == frames; }
    // Every frame the take's own sample, the take shifted by firstFrame
    bool is_take(frame_position_t firstFrame = 0) const
    {
        if (left.size() != frames) {
            return false;
        }
        for (std::size_t i = 0; i < left.size(); ++i) {
            const frame_position_t frame = frame_position_t(i) + firstFrame;
            if (left[i] != take_sample(frame, 0) || right[i] != take_sample(frame, 1)) {
                return false;
            }
        }
        return true;
    }
};

// A take of whole cycles, io emptying after every ring, stopped after
// frames frames (inside a segment, or on its edge)
static void test_take(const QTemporaryDir& dir, const char* name, frame_position_t frames, const char* what)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QLatin1String(name));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    const TStreamTransferResult opened = open(stream);
    Cycles cycles;
    int rung = 0;
    while (cycles.next < frames) {
        cycles.write(stream, nframes_t(std::min<frame_position_t>(Cycle, frames - cycles.next)));
        if (rings.count != rung) {
            rung = rings.count;
            flush(stream);
        }
    }
    check(stream.live_length() == frames, "take: the live length is the write position");
    const TStreamTransferResult stopped = stop(stream);
    File file(path);
    std::printf("%s: %llu frames in the file, %d rings\n", what, static_cast<unsigned long long>(file.frames), rings.count.load());
    check(opened.outcome == TStreamTransferResult::Outcome::Started && stopped.outcome == TStreamTransferResult::Outcome::Released,
          "take: opened, then stopped and released");
    check(file.opened && file.frames == std::uint64_t(frames) && file.is_take(), what);
    check(stream.written_frames() == std::uint64_t(frames) && stream.dropped_frames() == 0 && stream.missing_frames() == 0
              && !stream.write_failed() && pool.buffers_in_use() == 0,
          "take: written is the take's length, nothing dropped or missing, the RAB given back");
    check(rings.count == int(frames / S), "take: one ring per segment the audio thread ended");
}

static void test_stop_before_any_write(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("empty.wav"));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    (void)open(stream);
    (void)stop(stream);
    File file(path);
    std::printf("stop before any write: file %s, opened by the reader %d, %llu frames\n", QFile::exists(path) ? "there" : "absent",
                int(file.opened), static_cast<unsigned long long>(file.frames));
    check(QFile::exists(path) && file.frames == 0 && stream.written_frames() == 0 && pool.buffers_in_use() == 0,
          "stop before any write: an empty file, the RAB given back");
}

static void test_latency_drop(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("latency.wav"));
    const frame_position_t latency = 1000;
    TRecordStream stream(description(path), wav_settings(), Rate, latency, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    (void)open(stream);
    Cycles cycles;
    for (int i = 0; i < 30; ++i) {
        cycles.write(stream);
        flush(stream);
    }
    check(stream.live_length() == 30 * Cycle - latency, "latency: the live length leaves the dropped frames out");
    (void)stop(stream);
    File file(path);
    check(file.frames == std::uint64_t(30 * Cycle - latency) && file.is_take(latency),
          "latency: the first frames do not reach the file, the rest is the take from there");
}

// io empties nothing for 40 segments: the audio thread drops what does not
// fit, then io catches up and the take goes on
static void test_drop(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("drop.wav"));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    (void)open(stream);
    Cycles cycles;
    while (cycles.next < 40 * S) {
        cycles.write(stream);
    }
    check(!stream.rt_can_fill(Cycle), "can fill: no room once the buffer is full");
    flush(stream);
    check(stream.rt_can_fill(Cycle), "can fill: room again after io emptied it, also right after whole dropped segments");
    for (int i = 0; i < 3; ++i) {
        cycles.write(stream);
    }
    check(stream.rt_can_fill(Cycle), "can fill: inside the segment being filled");
    for (int i = 0; i < 20; ++i) {
        cycles.write(stream);
        flush(stream);
    }
    const frame_position_t take = cycles.next;
    (void)stop(stream);
    File file(path);
    long zeros = 0;
    bool wrong = false;
    frame_position_t firstZero = -1;
    frame_position_t lastZero = -1;
    for (std::size_t i = 0; i < file.left.size(); ++i) {
        const auto frame = frame_position_t(i);
        if (file.left[i] == 0.0f && file.right[i] == 0.0f) {
            ++zeros;
            firstZero = firstZero < 0 ? frame : firstZero;
            lastZero = frame;
        } else if (file.left[i] != take_sample(frame, 0) || file.right[i] != take_sample(frame, 1)) {
            wrong = true;
        }
    }
    std::printf("drop: %llu dropped, %llu missing, %ld zeros in the file from frame %lld to %lld\n",
                static_cast<unsigned long long>(stream.dropped_frames()), static_cast<unsigned long long>(stream.missing_frames()), zeros,
                static_cast<long long>(firstZero), static_cast<long long>(lastZero));
    check(file.whole() && file.frames == std::uint64_t(take) && !wrong, "drop: the file has the take's length, every frame its own sample or a zero");
    check(stream.dropped_frames() > 0 && stream.dropped_frames() == stream.missing_frames() && std::uint64_t(zeros) == stream.dropped_frames(),
          "drop: the dropped count equals the missing count and the zeros in the file");
    check(firstZero == 32 * S && lastZero - firstZero + 1 == zeros, "drop: the zeros are one run, from the first segment that did not fit");
}

// A stop while the audio thread drops (inside a segment and on its edge),
// and a stop in a fill resumed inside a segment: the file has the take's
// length, zeros exactly where dropped, the counts equal
static void test_stop_in_a_drop(const QTemporaryDir& dir)
{
    struct Case
    {
        const char* name;
        frame_position_t dropUntil;  // write without io until here
        frame_position_t resumeFor;  // then io empties, and this many more frames
        const char* what;
    };
    const Case cases[] = {
        {"drop-inside.wav", 34 * S + 700, 0, "stop while dropping, inside a segment"},
        {"drop-edge.wav", 35 * S, 0, "stop while dropping, on a segment's edge"},
        {"resumed.wav", 33 * S + 300, 900, "stop in a fill resumed inside a segment"},
    };
    for (const Case& c : cases) {
        TLockedMemoryPool pool;
        Rings rings;
        const QString path = dir.filePath(QLatin1String(c.name));
        TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        (void)open(stream);
        Cycles cycles;
        while (cycles.next < c.dropUntil) {
            cycles.write(stream, nframes_t(std::min<frame_position_t>(Cycle, c.dropUntil - cycles.next)));
        }
        if (c.resumeFor > 0) {
            flush(stream);
            const frame_position_t until = cycles.next + c.resumeFor;
            while (cycles.next < until) {
                cycles.write(stream, nframes_t(std::min<frame_position_t>(Cycle, until - cycles.next)));
            }
        }
        const frame_position_t take = cycles.next;
        (void)stop(stream);
        File file(path);
        long zeros = 0;
        bool wrong = false;
        for (std::size_t i = 0; i < file.left.size(); ++i) {
            if (file.left[i] == 0.0f && file.right[i] == 0.0f) {
                ++zeros;
            } else if (file.left[i] != take_sample(frame_position_t(i), 0) || file.right[i] != take_sample(frame_position_t(i), 1)) {
                wrong = true;
            }
        }
        check(file.whole() && file.frames == std::uint64_t(take) && !wrong && stream.dropped_frames() > 0
                  && std::uint64_t(zeros) == stream.dropped_frames() && stream.dropped_frames() == stream.missing_frames()
                  && pool.buffers_in_use() == 0,
              c.what);
    }
}

// A stop with whole segments io did not empty yet: the stop writes them;
// a flush with a limit reports more due
static void test_stop_writes_the_rest(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("rest.wav"));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    (void)open(stream);
    Cycles cycles;
    while (cycles.next < 6 * S) {
        cycles.write(stream);
    }
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult one = stream.io_flush(1);
    t_set_thread_role(TThreadRole::RT);
    check(one.outcome == TStreamTransferResult::Outcome::Written && one.frames == std::uint64_t(S) && one.moreDue,
          "flush with a limit: one segment written, more due");
    (void)stop(stream);
    File file(path);
    check(file.whole() && file.frames == std::uint64_t(6 * S) && file.is_take() && stream.written_frames() == std::uint64_t(6 * S),
          "stop: the whole segments io did not empty yet are written, the file is the take");
}

// A full disk (/dev/full: WavPack opens there, its writes fail): the
// stream reports the failure, goes on emptying, and the counts stay equal
static void test_write_failure()
{
    if (!QFile::exists(QStringLiteral("/dev/full"))) {
        std::printf("write failure: no /dev/full here, not tested\n");
        return;
    }
    TAudioEncodeSettings settings = wav_settings();
    settings.writerType = TraversoDAW::WriterType::WAVPACK;
    settings.fileFormat = TraversoDAW::FileFormat::WAVPACK;
    TLockedMemoryPool pool;
    Rings rings;
    TRecordStream stream(description(QStringLiteral("/dev/full")), settings, Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::RT);
    const TStreamTransferResult opened = open(stream);
    if (opened.outcome != TStreamTransferResult::Outcome::Started) {
        std::printf("write failure: WavPack does not open /dev/full here, not tested\n");
        (void)stream.io_remove();
        return;
    }
    Cycles cycles;
    bool reported = false;
    for (int i = 0; i < 400; ++i) {
        cycles.write(stream);
        t_set_thread_role(TThreadRole::IO);
        for (TStreamTransferResult result = stream.io_flush(); ; result = stream.io_flush()) {
            reported = reported || result.writeFailed;
            if (!result.moreDue) {
                break;
            }
        }
        t_set_thread_role(TThreadRole::RT);
    }
    const TStreamTransferResult stopped = stop(stream);
    reported = reported || stopped.writeFailed;
    check(reported && stream.write_failed(), "write failure: reported, by a flush or at the stop's close");
    check(stream.dropped_frames() == stream.missing_frames() && pool.buffers_in_use() == 0,
          "write failure: the buffer emptied on, the counts equal, the RAB given back");
}

// A stream opened but never attached (a stop before the add's reply): the
// removal closes its file and gives the RAB back
static void test_remove_opened(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("never.wav"));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult opened = stream.io_open();
    const bool held = pool.buffers_in_use() > 0;
    const bool made = QFile::exists(path);
    const TStreamTransferResult removed = stream.io_remove();
    t_set_thread_role(TThreadRole::RT);
    check(opened.outcome == TStreamTransferResult::Outcome::Started && held && made && removed.outcome == TStreamTransferResult::Outcome::Released
              && pool.buffers_in_use() == 0,
          "removal of an opened stream: the RAB given back");
    check(removed.fileRemoved && !removed.removeFailed && !QFile::exists(path),
          "removal of an opened stream: its file removed (the rollback), and the result says so");
}

static void test_open_failed(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    TRecordStream stream(description(dir.filePath(QStringLiteral("no/such/dir/take.wav"))), wav_settings(), Rate, 0, pool,
                         {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult opened = stream.io_open();
    const TStreamTransferResult removed = stream.io_remove();
    t_set_thread_role(TThreadRole::RT);
    check(opened.outcome == TStreamTransferResult::Outcome::StartFailed && removed.outcome == TStreamTransferResult::Outcome::Released
              && !removed.fileRemoved && !removed.removeFailed && pool.buffers_in_use() == 0,
          "open failed: refused, removed, no file to remove, no memory held");
}

static void test_write_after_stop(const QTemporaryDir& dir)
{
#ifdef NDEBUG
    (void)dir;
    std::printf("write after stop: skipped (no asserts in this build)\n");
#else
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        death_test_child_begins();
        prctl(PR_SET_DUMPABLE, 0);
        std::freopen("/dev/null", "w", stderr);
        TLockedMemoryPool pool;
        Rings rings;
        TRecordStream stream(description(dir.filePath(QStringLiteral("after-stop.wav"))), wav_settings(), Rate, 0, pool,
                             {&Rings::ring, &rings});
        t_set_thread_role(TThreadRole::RT);
        (void)open(stream);
        Cycles cycles;
        cycles.write(stream);
        (void)stop(stream);
        cycles.write(stream);
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "write after stop: aborts");
#endif
}

static void test_two_threads(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("threads.wav"));
    TRecordStream stream(description(path), wav_settings(), Rate, 0, pool, {&Rings::ring, &rings});
    t_set_thread_role(TThreadRole::IO);
    (void)stream.io_open();
    // The test's stand-in for the stop's forward after applied: the audio
    // thread's last write is done.
    // Who writes: the test's main thread, once, after the audio thread joined.
    // Guarantees: stored before the wake's signal.
    // Who reads: the io thread, after each wake.
    // Guarantees: true: no write follows; io empties what is left and stops.
    std::atomic<bool> stopped{false};
    std::thread io([&] {
        t_set_thread_role(TThreadRole::IO);
        while (!stopped.load(std::memory_order_acquire)) {
            rings.wake.wait_and_take_all();
            while (stream.io_flush().moreDue) {
            }
        }
        (void)stream.io_stop();
    });
    frame_position_t take = 0;
    std::thread audio([&] {
        t_set_thread_role(TThreadRole::RT);
        Cycles cycles;
        for (int i = 0; i < 3000; ++i) {
            cycles.write(stream, nframes_t(64 + (i * 37) % 449));
        }
        take = cycles.next;
    });
    audio.join();
    stopped.store(true, std::memory_order_release);
    rings.wake.signal();
    io.join();
    File file(path);
    long zeros = 0;
    bool wrong = false;
    for (std::size_t i = 0; i < file.left.size(); ++i) {
        if (file.left[i] == 0.0f && file.right[i] == 0.0f) {
            ++zeros;
        } else if (file.left[i] != take_sample(frame_position_t(i), 0) || file.right[i] != take_sample(frame_position_t(i), 1)) {
            wrong = true;
        }
    }
    std::printf("two threads: %lld frames, %llu dropped\n", static_cast<long long>(take), static_cast<unsigned long long>(stream.dropped_frames()));
    check(file.whole() && file.frames == std::uint64_t(take) && !wrong && std::uint64_t(zeros) == stream.dropped_frames()
              && stream.dropped_frames() == stream.missing_frames() && pool.buffers_in_use() == 0,
          "two threads: the take's length, its own samples or counted zeros, the RAB given back");
}

int main()
{
    QTemporaryDir dir;
    test_take(dir, "inside.wav", 12 * S + 700, "take: stopped inside a segment, the file is the take");
    test_take(dir, "edge.wav", 4 * S, "take: stopped on a segment's edge, the file is the take");
    test_stop_before_any_write(dir);
    test_latency_drop(dir);
    test_drop(dir);
    test_stop_in_a_drop(dir);
    test_stop_writes_the_rest(dir);
    test_write_failure();
    test_remove_opened(dir);
    test_open_failed(dir);
    test_write_after_stop(dir);
    test_two_threads(dir);
    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
