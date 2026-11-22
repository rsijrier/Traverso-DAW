// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the contract of a reader's rings
// (TBufferedAudioStream::prepare_ring_buffers()): they are freed and made
// again only in the song's seek step, after the output rate or the buffer
// size changed, and nobody reads them while the song seeks. The real stream
// on the real scheduler, a scenario file in a temporary directory, an
// "audio" thread that ticks the scheduler and reads one slot every
// millisecond as TBufferedAudioStreamReader::ringbuffer_read() does (the
// status first, then the ring), and the GUI side that changes the rate or
// the buffer size 200 times, each followed by a seek of the song that the
// audio thread asks for, as TSheet::rt_inititate_seek() does.
//
// Two modes, by the first argument:
//   (none)   the audio thread reads nothing while the song seeks, as
//            TSheet::process() skips every clip while is_seeking(): clean
//            under ASan and TSan, and after each seek every slot read has the
//            new size (the rings were made again).
//   through  the control, run by hand under ASan or TSan: the audio thread
//            reads on through the seek and looks only at the stream's status.
//            The sanitizer must report (a use after free or a data race on
//            the rings): the status is no handshake, and the test sees it.

#include "TBufferedAudioStreamReader.h"
#include "TChannelBuffer.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "test_io_scheduler.h"
#include "TProject.h"
#include "TProjectManager.h"
#include "TQueueBufferSlot.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <semaphore>
#include <thread>

// What the stream needs of core: no project
TProjectManager& pm()
{
    alignas(TProjectManager) static char nothing[sizeof(TProjectManager)]{};
    return *reinterpret_cast<TProjectManager*>(nothing);
}
TProject* TProjectManager::get_project()
{
    return nullptr;
}
QString TProject::get_root_dir() const
{
    return QString();
}
uint TProject::get_rate() const
{
    return 48000;
}

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr uint FileRate = 48000;
static constexpr nframes_t Frames = 60 * FileRate;
static constexpr nframes_t LargestBuffer = 1024;
static constexpr int Changes = 200;

// The stream's friend: a stream takes part in a project through it
class TResourcesManager
{
public:
    static void use(TBufferedAudioStreamReader& stream) { stream.ref(); }
};

class Stream final : public TBufferedAudioStreamReader
{
public:
    Stream(const QString& dir, const QString& name) : TBufferedAudioStreamReader(dir, name) {}

    // The audio thread, as ringbuffer_read(): nothing while the status is out
    // of sync; else one slot from the ring, read, and back to the free queue.
    // It reads the status member, as ringbuffer_read() does, not
    // get_buffer_status(): that getter is io's, it reads the free queue and
    // writes the fill. A new stream is out of sync until its first seek has
    // made its rings, so the audio thread does not touch them before.
    // The size of the slot it read, 0 when it read none
    nframes_t read_one_slot(TChannelBuffer& channel)
    {
        if (m_bufferstatus.out_of_sync()) {
            return 0;
        }
        TQueueBufferSlot* slot = nullptr;
        if (!m_rtBufferSlotsQueue->try_dequeue(slot)) {
            return 0;
        }
        const nframes_t size = slot->get_buffer_size();
        slot->read_buffer(channel, 0, size);
        m_freeBufferSlotsQueue->try_enqueue(slot);
        return size;
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The one messenger of the process: the schedulers talk through it
    // (TestIOScheduler)
    TRealTimeMessenger messenger;
    const bool through = argc > 1 && std::strcmp(argv[1], "through") == 0;
    std::printf("mode: %s\n", through ? "through (the control: a sanitizer must report)" : "skip while the song seeks");

    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    QFile file(dir.filePath(QStringLiteral("ramp.tscenario")));
    const QByteArray scenario = QStringLiteral(R"(# tscenario 1
{"rate": %1, "frames": %2, "channels": [{"signal": "ramp"}]})").arg(FileRate).arg(Frames).toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(scenario) != scenario.size()) {
        std::printf("no scenario\n");
        return 1;
    }
    file.close();

    Stream stream(dir.path() + QLatin1Char('/'), QStringLiteral("ramp.tscenario"));
    TResourcesManager::use(stream);
    check(stream.init() == 1, "the stream opens its file");
    stream.set_stream_location_window(TTimeRef(), TTimeRef(Frames, FileRate));

    TestIOScheduler scheduler;
    scheduler.set_output_sample_rate(48000);
    scheduler.set_buffer_size(256);
    TIOGroup group;
    group.set_playing(true);
    std::counting_semaphore<> seekDone{0};
    QObject::connect(&scheduler, &TIOScheduler::seekFinished, &scheduler, [&seekDone](TIOGroup*) { seekDone.release(); },
                     Qt::DirectConnection);
    scheduler.start();
    scheduler.add_group(&group);
    // Its first seek makes its rings
    scheduler.add_stream(&stream, &group);

    // The song's seek state, as TSheet's: set by the audio thread when it asks
    // for the seek, cleared by the GUI side after seekFinished
    std::atomic<bool> seekWanted{false};
    std::atomic<bool> seeking{false};
    // The slot size after the last seek, set before seeking is cleared
    std::atomic<nframes_t> slotSize{256};
    std::atomic<bool> stop{false};
    std::atomic<long> slotsRead{0};
    std::atomic<long> wrongSize{0};

    std::thread audio([&] {
        TChannelBuffer channel(LargestBuffer);
        long seekCount = 0;
        while (!stop.load()) {
            scheduler.tick();
            if (seekWanted.exchange(false)) {
                // As TSheet::rt_inititate_seek(): the song seeks from here on
                seeking.store(true);
                group.request_seek(TTimeRef(nframes_t((++seekCount * 7919) % (Frames / 2)), FileRate));
            }
            if (through || !seeking.load(std::memory_order_acquire)) {
                const nframes_t size = stream.read_one_slot(channel);
                if (size > 0) {
                    slotsRead.fetch_add(1);
                    if (!through && size != slotSize.load(std::memory_order_relaxed)) {
                        wrongSize.fetch_add(1);
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });

    // The GUI side: a change, then the song's seek, then wait for it
    nframes_t bufferSize = 256;
    uint rate = 48000;
    int seeks = 0;
    for (int change = 0; change < Changes; ++change) {
        if (change % 2 == 0) {
            rate = rate == 48000 ? 44100 : 48000;
            scheduler.set_output_sample_rate(rate);
        } else {
            bufferSize = bufferSize == 256 ? 512 : 256;
            scheduler.set_buffer_size(bufferSize);
        }
        seekWanted.store(true);
        if (seekDone.try_acquire_for(std::chrono::seconds(10))) {
            ++seeks;
        }
        slotSize.store(bufferSize, std::memory_order_relaxed);
        // As TSheet::seek_finished(): the clips are read again
        seeking.store(false, std::memory_order_release);
        // Some reads before the next change
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    stop.store(true);
    audio.join();
    scheduler.remove_stream(&stream);
    scheduler.remove_group(&group);
    TIOStream& io = stream;
    io.retire();

    std::printf("%d changes, %d seeks finished, %ld slots read\n", Changes, seeks, slotsRead.load());
    check(seeks == Changes, "every change's seek finished");
    check(slotsRead.load() > 0, "the audio thread read slots");
    if (!through) {
        check(wrongSize.load() == 0, "after each seek every slot read has the new size: the rings were made again");
    }
    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all stream ring tests passed\n");
    return 0;
}
