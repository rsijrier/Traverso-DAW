// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// A measurement, not a ctest (its numbers depend on the machine and its
// load): a jump with N playback streams, the audio thread paced in real
// time, io as a loop of workers with an urgent queue (starts) before a
// normal one (refills), and each stream's first open delayed by 30 ms (a
// compressed file's open). Per N and per "segments before the
// confirmation": the waiting and late frames per stream (step-10 plan §0,
// the slice's follow-up).
//
// The pool's memory is reserved before the jump, as the GUI's reserve()
// does at the switch, so the measurement is io's, not the system's lock
// limit; a refused take() is counted apart (NoMemory).
//
// Usage: traverso_playback_jump_measure [workers]  (default: the app's
// count, idealThreadCount / 2 + 3)

#include "TLockedMemoryPool.h"
#include "TPlaybackStream.h"
#include "TThreadRole.h"
#include "TThreadWake.h"
#include "cameron/readerwriterqueue.h"

#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <sys/resource.h>

static constexpr std::uint32_t Rate = 48000;
// The resampler for a file at another rate than the output's
static constexpr TResamplerChoice ResamplerChoice{};
static constexpr frame_position_t Frames = 48000 * 60;
static constexpr nframes_t Cycle = 512;
static constexpr auto Period = std::chrono::nanoseconds(1'000'000'000LL * Cycle / Rate);
static constexpr auto OpenDelay = std::chrono::milliseconds(30);
static constexpr int CyclesAfterJump = 188;  // 2 seconds of audio

struct Run;

struct Slot
{
    Run* run = nullptr;
    int index = 0;
};

// io for the measurement: a dispatcher takes the rings (one producer, the
// audio thread, through a single-producer queue) and hands the streams to
// workers, starts before refills; at most one transfer per stream at a
// time, and a stream with more due goes back into the queue
struct Run
{
    explicit Run(int count)
        : rings(4096)
        , pending(count)
        , needsStart(count)
        , queued(count)
        , running(count)
        , again(count)
    {
    }

    std::vector<std::unique_ptr<TPlaybackStream>> streams;
    std::vector<Slot> contexts;
    moodycamel::ReaderWriterQueue<int> rings;
    TThreadWake wake;
    // A stream's ring is in the queue and not yet taken.
    // Who writes: the audio thread sets it (ring()), the dispatcher clears it.
    // Guarantees: both by an exchange, so the dispatcher's clear takes in
    //   the request of every ring that found it set.
    // Who reads: the same two, by their exchange.
    // Guarantees: one queue entry per run of rings.
    std::vector<std::atomic<bool>> pending;
    // The stream's next serve is a start, which costs an open.
    // Who writes: the main thread at the making, the worker that takes it.
    // Guarantees: set before the threads start; cleared by an exchange.
    // Who reads: the dispatcher (urgent or normal), the worker (the open).
    // Guarantees: the worker that clears it pays the open once.
    std::vector<std::atomic<bool>> needsStart;
    // The starts the pool refused.
    // Who writes: the workers, a sum.
    // Guarantees: it protects no other data.
    // Who reads: the main thread, after the join.
    // Guarantees: the sum of the run.
    std::atomic<int> noMemory{0};
    // The end of the run.
    // Who writes: the main thread, once.
    // Guarantees: set after the last request, then the wakes.
    // Who reads: the dispatcher and the workers.
    // Guarantees: true: they serve what is queued and end.
    std::atomic<bool> done{false};

    std::mutex mutex;
    std::condition_variable work;
    std::condition_variable idle;
    std::deque<int> urgent;
    std::deque<int> normal;
    std::vector<char> queued;
    std::vector<char> running;
    std::vector<char> again;

    static void ring(void* context) T_REALTIME_SAFE
    {
        auto* slot = static_cast<Slot*>(context);
        Run* run = slot->run;
        // A real-time safe post: the queue's room is made before the run
        T_REALTIME_SAFE_BY_CONTRACT(if (!run->pending[slot->index].exchange(true, std::memory_order_acq_rel)) {
            (void)run->rings.try_enqueue(slot->index);
        })
        run->wake.signal();
    }

    // The mutex held
    void push(int i)
    {
        if (running[i]) {
            again[i] = 1;
            return;
        }
        if (queued[i]) {
            return;
        }
        queued[i] = 1;
        (needsStart[i].load(std::memory_order_acquire) ? urgent : normal).push_back(i);
        work.notify_one();
    }

    void dispatcher()
    {
        while (!done.load(std::memory_order_acquire)) {
            wake.wait_and_take_all();
            int i = 0;
            std::lock_guard lock(mutex);
            while (rings.try_dequeue(i)) {
                // An exchange, not a store: it reads the last ring's set,
                // so that ring's request is visible to the serve that follows
                (void)pending[i].exchange(false, std::memory_order_acq_rel);
                push(i);
            }
        }
    }

    void worker()
    {
        t_set_thread_role(TThreadRole::IO);
        for (;;) {
            int i = 0;
            {
                std::unique_lock lock(mutex);
                work.wait(lock, [&] { return done.load() || !urgent.empty() || !normal.empty(); });
                if (done.load() && urgent.empty() && normal.empty()) {
                    return;
                }
                std::deque<int>& from = urgent.empty() ? normal : urgent;
                i = from.front();
                from.pop_front();
                queued[i] = 0;
                running[i] = 1;
            }
            if (needsStart[i].exchange(false, std::memory_order_acq_rel)) {
                // The open of a compressed file
                std::this_thread::sleep_for(OpenDelay);
            }
            const TStreamTransferResult result = streams[i]->io_serve();
            if (result.outcome == TStreamTransferResult::Outcome::NoMemory) {
                noMemory.fetch_add(1);
            }
            std::lock_guard lock(mutex);
            running[i] = 0;
            if (result.moreDue || again[i]) {
                again[i] = 0;
                push(i);
            }
            idle.notify_all();
        }
    }
};

struct Measured
{
    std::uint64_t waitingMax = 0;
    double waitingMean = 0;
    std::uint64_t lateTotal = 0;
    std::uint64_t lateMax = 0;
    int streamsLate = 0;
    int noMemory = 0;
    long overruns = 0;
};

static Measured measure(const QString& file, int count, std::uint32_t beforeConfirm, int workers)
{
    TLockedMemoryPool pool;
    // The GUI's reserve(): the memory of every stream's RAB, before the jump
    {
        t_set_thread_role(TThreadRole::IO);
        TLockedMemoryPool::Need need = TRandomAccessBuffer::pool_need(2, TPlaybackStream::Tuning{}.segmentsAhead, TPlaybackStream::Tuning{}.segmentsBehind);
        need.count *= std::size_t(count);
        (void)pool.reserve(std::span<const TLockedMemoryPool::Need>(&need, 1));
    }

    Run run(count);
    run.contexts.resize(std::size_t(count));
    TStreamDescription description;
    description.fileName = file;
    description.channels = 2;
    description.fileSampleRate = Rate;
    for (int i = 0; i < count; ++i) {
        run.contexts[std::size_t(i)] = {&run, i};
        run.streams.push_back(std::make_unique<TPlaybackStream>(description, Frames, Rate, ResamplerChoice, pool,
                                                                TPlaybackStream::Wake{&Run::ring, &run.contexts[std::size_t(i)]},
                                                                TPlaybackStream::Tuning{.segmentsBeforeConfirm = beforeConfirm}));
        run.needsStart[std::size_t(i)].store(true);
    }
    std::thread dispatcher([&] { run.dispatcher(); });
    std::vector<std::thread> pool_threads;
    for (int w = 0; w < workers; ++w) {
        pool_threads.emplace_back([&] { run.worker(); });
    }

    // The audio thread
    Measured m;
    {
        t_set_thread_role(TThreadRole::RT);
        std::vector<audio_sample_t> left(Cycle), right(Cycle);
        audio_sample_t* channels[2] = {left.data(), right.data()};
        // Each stream at its own offset inside a segment
        std::vector<frame_position_t> frame(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            frame[std::size_t(i)] = 2 * frame_position_t(Rate) + frame_position_t(i) * 97;
            run.streams[std::size_t(i)]->rt_jump(frame[std::size_t(i)]);
        }
        auto next = std::chrono::steady_clock::now();
        for (int cycle = 0; cycle < CyclesAfterJump; ++cycle) {
            next += Period;
            std::this_thread::sleep_until(next);
            for (int i = 0; i < count; ++i) {
                run.streams[std::size_t(i)]->rt_read(frame[std::size_t(i)], Cycle, channels);
                frame[std::size_t(i)] += Cycle;
            }
            if (std::chrono::steady_clock::now() > next + Period) {
                ++m.overruns;
            }
        }
        std::uint64_t waitingSum = 0;
        for (int i = 0; i < count; ++i) {
            TPlaybackStream& stream = *run.streams[std::size_t(i)];
            m.waitingMax = std::max(m.waitingMax, stream.waiting_frames());
            waitingSum += stream.waiting_frames();
            m.lateTotal += stream.late_frames();
            m.lateMax = std::max(m.lateMax, stream.late_frames());
            m.streamsLate += stream.late_frames() > 0;
            stream.rt_free();
        }
        m.waitingMean = double(waitingSum) / count;
    }

    // io releases every stream (the free's rings pass the dispatcher), then
    // the threads end: an event, each worker notifies after its transfer
    {
        std::unique_lock lock(run.mutex);
        run.idle.wait(lock, [&] { return pool.buffers_in_use() == 0; });
    }
    run.done.store(true);
    run.wake.signal();
    run.work.notify_all();
    dispatcher.join();
    for (std::thread& t : pool_threads) {
        t.join();
    }
    m.noMemory = run.noMemory.load();
    return m;
}

int main(int argc, char** argv)
{
    const int workers = argc > 1 ? std::atoi(argv[1]) : std::max(QThread::idealThreadCount() / 2, 1) + 1 + 2;
    rlimit memlock{};
    getrlimit(RLIMIT_MEMLOCK, &memlock);
    std::printf("RLIMIT_MEMLOCK: %s; io workers: %d; open delay: 30 ms; cycle: %u frames at %u Hz (%.2f ms); %d cycles after the jump\n",
                memlock.rlim_cur == RLIM_INFINITY ? "unlimited" : QByteArray::number(qulonglong(memlock.rlim_cur)).constData(), workers,
                Cycle, Rate, double(Cycle) * 1000.0 / Rate, CyclesAfterJump);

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

    std::printf("\n%5s %8s | %12s %12s | %12s %10s %8s | %8s %9s\n", "N", "before", "waiting max", "waiting mean", "late total",
                "late max", "streams", "NoMemory", "overruns");
    std::printf("%5s %8s | %12s %12s | %12s %10s %8s | %8s %9s\n", "", "confirm", "(ms)", "(ms)", "(frames)", "(frames)", "late", "",
                "(cycles)");
    for (int count : {8, 30, 64, 128}) {
        for (std::uint32_t before : {1u, 2u, 3u, 4u, 6u, 10u, 20u}) {
            const Measured m = measure(file, count, before, workers);
            std::printf("%5d %8u | %12.1f %12.1f | %12llu %10llu %8d | %8d %9ld\n", count, before,
                        double(m.waitingMax) * 1000.0 / Rate, m.waitingMean * 1000.0 / Rate,
                        static_cast<unsigned long long>(m.lateTotal), static_cast<unsigned long long>(m.lateMax), m.streamsLate,
                        m.noMemory, m.overruns);
            std::fflush(stdout);
        }
    }
    return 0;
}
