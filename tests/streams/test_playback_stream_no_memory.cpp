// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of a playback stream's start when the pool refuses its
// memory (step 10): the pool on the test's platform layer
// (tests/rtmemory/failing_memory_platform.cpp, chosen at link time), whose
// maps fail when the test says so.
// - The start fails with NoMemory; io confirms it as failed, so the audio
//   thread reads zeros counted as missing, not as waiting.
// - Nothing retries by itself; the next jump tries again, and with memory
//   it starts and reads the file's frames.
// - A record stream's open when the pool refuses: NoMemory, and no file
//   left behind (the memory is taken before the file is opened).

#include "TLockedMemoryPool.h"
#include "TPlaybackStream.h"
#include "TRecordStream.h"
#include "TThreadRole.h"
#include "failing_memory_platform.h"
#include "test_signals.h"

#include <QFile>
#include <QTemporaryDir>

#include <cstdio>
#include <vector>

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
static constexpr frame_position_t Frames = 48000 * 10;
static constexpr nframes_t Cycle = 512;

struct Rings
{
    int count = 0;
    static void ring(void* context) T_REALTIME_SAFE { ++static_cast<Rings*>(context)->count; }
};

static TStreamTransferResult serve_all(TPlaybackStream& stream)
{
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult first = stream.io_serve();
    for (TStreamTransferResult more = first; more.moreDue;) {
        more = stream.io_serve();
    }
    t_set_thread_role(TThreadRole::RT);
    return first;
}

static void test_record_no_memory(const QTemporaryDir& dir)
{
    TLockedMemoryPool pool;
    Rings rings;
    const QString path = dir.filePath(QStringLiteral("take.wav"));
    TStreamDescription description;
    description.fileName = path;
    description.channels = 2;
    description.fileSampleRate = Rate;
    TAudioEncodeSettings settings;
    settings.writerType = TraversoDAW::WriterType::SNDFILE;
    settings.fileFormat = TraversoDAW::FileFormat::WAV;
    settings.dataFormat = TraversoDAW::DataFormat::FLOAT;
    settings.channelCount = 2;
    settings.sampleRate = Rate;
    TRecordStream stream(description, settings, Rate, 0, pool, {&Rings::ring, &rings});
    g_mapsBeforeFailure.store(0);
    t_set_thread_role(TThreadRole::IO);
    const TStreamTransferResult opened = stream.io_open();
    const TStreamTransferResult removed = stream.io_remove();
    g_mapsBeforeFailure.store(-1);
    check(opened.outcome == TStreamTransferResult::Outcome::NoMemory && removed.outcome == TStreamTransferResult::Outcome::Released
              && pool.buffers_in_use() == 0 && !QFile::exists(path),
          "record, no memory: refused with NoMemory, removed, no file left behind");
}

int main()
{
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("ramp.tscenario"));
    {
        QFile out(file);
        const QByteArray scenario = QStringLiteral(R"(# tscenario 1
{"rate": %1, "frames": %2, "channels": [{"signal": "ramp"}, {"signal": "ramp"}]})")
                                        .arg(Rate)
                                        .arg(Frames)
                                        .toUtf8();
        if (!out.open(QIODevice::WriteOnly) || out.write(scenario) != scenario.size()) {
            std::printf("no scenario\n");
            return 1;
        }
    }

    TLockedMemoryPool pool;
    Rings rings;
    TStreamDescription description;
    description.fileName = file;
    description.channels = 2;
    description.fileSampleRate = Rate;
    TPlaybackStream stream(description, Frames, Rate, ResamplerChoice, pool, {&Rings::ring, &rings});
    std::vector<audio_sample_t> left(Cycle, 1.0f), right(Cycle, 1.0f);
    audio_sample_t* channels[2] = {left.data(), right.data()};
    auto zeros = [&] {
        for (nframes_t i = 0; i < Cycle; ++i) {
            if (left[i] != 0.0f || right[i] != 0.0f) {
                return false;
            }
        }
        return true;
    };

    // The pool refuses: every map fails
    g_mapsBeforeFailure.store(0);
    t_set_thread_role(TThreadRole::RT);
    stream.rt_jump(0);
    const TStreamTransferResult refused = serve_all(stream);
    stream.rt_read(0, Cycle, channels);
    check(refused.outcome == TStreamTransferResult::Outcome::NoMemory && pool.buffers_in_use() == 0,
          "no memory: the start ends with NoMemory, nothing held");
    check(zeros() && stream.missing_frames() == Cycle && stream.waiting_frames() == 0,
          "no memory: confirmed as failed, the read is zeros counted as missing, not waiting");

    // Nothing retries by itself: more reads stay missing, no ring
    const int rung = rings.count;
    stream.rt_read(Cycle, Cycle, channels);
    check(rings.count == rung && stream.missing_frames() == 2 * Cycle, "no memory: no retry by itself");

    // With memory again, the next jump tries again and starts
    g_mapsBeforeFailure.store(-1);
    const frame_position_t at = 3 * frame_position_t(TRandomAccessBuffer::SegmentFrames) + 5;
    stream.rt_jump(at);
    const TStreamTransferResult started = serve_all(stream);
    stream.rt_read(at, Cycle, channels);
    bool isFile = true;
    for (nframes_t i = 0; i < Cycle; ++i) {
        const float expected = TestSignals::ramp(nframes_t(at + frame_position_t(i)));
        isFile = isFile && left[i] == expected && right[i] == expected;
    }
    check(started.outcome == TStreamTransferResult::Outcome::Started && isFile && stream.missing_frames() == 2 * Cycle,
          "memory again: the next jump starts, the file's frames");

    stream.rt_free();
    const TStreamTransferResult released = serve_all(stream);
    check(released.outcome == TStreamTransferResult::Outcome::Released && pool.buffers_in_use() == 0, "the free gives the memory back");

    test_record_no_memory(dir);
    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
