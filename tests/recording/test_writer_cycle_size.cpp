// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of a writer whose cycle differs from its slots: a take's
// writer gets its rings in TIOScheduler::add_stream(), with the buffer size
// then, and never again; the audio thread writes one cycle into one slot
// (TBufferedAudioStreamWriter::ringbuffer_write()) and the step writes the
// whole slot to the file. Two cases, each a take recorded by the Dummy
// driver's cycles with the writer's rings at 256 frames:
//   smaller  cycles of 128: the file must hold the frames recorded and no
//            more; today each slot's old tail goes into the take as well.
//   larger   cycles of 512: the write must stay inside the slot; today it
//            writes past it, a heap overflow on the audio thread. Built with
//            QT_NO_DEBUG, as a release build, so the assert in
//            TQueueBufferSlot::write_channel() is off and ASan sees the
//            overflow; run only in an ASan build (elsewhere it would write
//            over the heap unseen).
// It fails today: ctest runs it as expected to fail (WILL_FAIL, the
// CMakeLists.txt) until the audioruntime refactor, which gives the buffer
// size one owner; then it must pass and the mark goes.

#include "TRealTimeMessenger.h"
#include "AudioBus.h"
#include "TAudioBuffer.h"
#include "TAudioBusConfiguration.h"
#include "TAudioDevice.h"
#include "TAudioDeviceClient.h"
#include "TAudioDeviceSetup.h"
#include "TAudioReader.h"
#include "TAudioRecorder.h"
#include "TBufferedAudioStreamWriter.h"
#include "TInformUser.h"
#include "TIOScheduler.h"
#include "test_io_scheduler.h"
#include "TPeakCache.h"
#include "TProcessContext.h"
#include "TProject.h"
#include "TRecordingSettings.h"
#include "TSession.h"
#include "TTimeLineRuler.h"
#include "TWaveform.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <cstdlib>

#if defined(__SANITIZE_ADDRESS__)
#define TRAVERSO_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define TRAVERSO_TEST_ASAN 1
#endif
#endif

// What the writer needs of core, as test_audio_recorder.cpp: not reached by
// a recording
[[noreturn]] static void not_reached(const char* what)
{
    std::printf("not reached in this test: %s\n", what);
    std::abort();
}
TInformUser& tInformUser()
{
    not_reached("tInformUser()");
}
void TInformUser::warning(const QString&)
{
    not_reached("TInformUser::warning()");
}
QString TProject::get_title() const { not_reached("TProject"); }
QString TProject::get_discid() const { not_reached("TProject"); }
QString TProject::get_performer() const { not_reached("TProject"); }
QString TProject::get_arranger() const { not_reached("TProject"); }
QString TProject::get_songwriter() const { not_reached("TProject"); }
QString TProject::get_message() const { not_reached("TProject"); }
QString TProject::get_upc_ean() const { not_reached("TProject"); }
int TProject::get_genre() { not_reached("TProject"); }
TTimeLineRuler* TSession::get_timeline_ruler() const
{
    not_reached("TSession::get_timeline_ruler()");
}
QString TTimeLineRuler::get_cdrdao_tracklist(TExportSpecification*, QString, bool)
{
    not_reached("TTimeLineRuler::get_cdrdao_tracklist()");
}
QString TWaveform::peak_path(const TBufferedAudioStream* source)
{
    return TPeakCache::path_for(source->get_filename());
}

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static constexpr uint Rate = 48000;
// The writer's slots: the buffer size at its add_stream()
static constexpr nframes_t SlotFrames = 256;
static constexpr uint ChannelCount = 1;
static constexpr int Cycles = 10;
// 2^24: a float holds every frame number below it exactly
static constexpr float RampScale = 16777216.0f;

// The audio thread's side, as in test_audio_recorder.cpp: a ramp into the
// recorder's input bus, then the recorder's process callback
struct Input
{
    TIOScheduler& scheduler;
    AudioBus& bus;
    std::atomic<TAudioRecorder*> recorder{nullptr};
    std::atomic<int> cyclesLeft{0};
    qint64 nextFrame{0};
    // Signalled after each cycle that recorded
    TThreadWake cycleWake{};

    int process(TProcessContext& context) T_REALTIME_SAFE
    {
        scheduler.tick();
        TAudioRecorder* take = recorder.load(std::memory_order_acquire);
        if (!take || cyclesLeft.load() <= 0) {
            return 0;
        }
        const nframes_t nframes = context.get_nframes_to_process();
        audio_sample_t* samples = bus.get_buffer(0).get_data(nframes);
        for (nframes_t frame = 0; frame < nframes; ++frame) {
            samples[frame] = float(nextFrame + frame) / RampScale;
        }
        take->process(context);
        nextFrame += nframes;
        cyclesLeft.fetch_sub(1);
        // The test's thread waits on it for the cycles (wait_until())
        cycleWake.signal();
        return 0;
    }
};

// One take at the device's cycle, its writer's slots at SlotFrames. One
// device for every case, switched to the case's cycle: the messenger's
// cycle callback is taken once
static void record(QCoreApplication& app, TAudioDevice& device, const QString& dir, nframes_t cycle, const char* name)
{
    std::printf("-- %s: cycles of %u frames, slots of %u\n", name, unsigned(cycle), unsigned(SlotFrames));
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(Rate);
    setup.set_buffer_size(cycle);
    device.set_parameters(setup);
    check(device.get_buffer_size() == cycle, "the Dummy driver runs at the cycle");

    TestIOScheduler scheduler;
    scheduler.set_output_sample_rate(Rate);
    // The buffer size the writer's rings get
    scheduler.set_buffer_size(SlotFrames);
    scheduler.start();

    TAudioBusConfiguration config;
    config.name = QStringLiteral("test input");
    config.type = QStringLiteral("input");
    config.bustype = QStringLiteral("software");
    config.channelcount = int(ChannelCount);
    config.isInternalBus = true;
    AudioBus bus(device, config);
    Input input{scheduler, bus};
    TAudioDeviceClient client(QStringLiteral("test recorder"));
    client.set_process_callback(TProcessCallBack::from_method<Input, &Input::process>(&input));
    device.add_client(&client);

    const TRecordingSettings settings;
    const TRecordingDevice recordingDevice{Rate, cycle, 0, 0};
    std::unique_ptr<TAudioRecorder> recorder =
        TAudioRecorder::create(dir, QString::fromUtf8(name), &bus, Rate, settings, recordingDevice, false);
    check(recorder != nullptr, "the recorder prepares its file");
    if (!recorder) {
        device.remove_client(&client);
        return;
    }
    TBufferedAudioStreamWriter* writer = recorder->writer();
    scheduler.add_stream(writer);

    input.cyclesLeft.store(Cycles);
    input.recorder.store(recorder.get(), std::memory_order_release);
    check(wait_until(scheduler, input.cycleWake, [&] { return input.cyclesLeft.load() <= 0; }), "the cycles ran");
    input.recorder.store(nullptr);
    recorder->set_finishing();
    // The writer's input ends as an end set; it leaves io by itself
    bool fileFinished = false;
    scheduler.end_inputs({writer}, &app, [&fileFinished, writer](std::vector<TIOStream*> done) {
        fileFinished = done.size() == 1 && done.front() == writer;
    });
    check(wait_until(scheduler, scheduler.deliveryWake, [&] { return fileFinished; }), "the writer finishes the file and leaves io");
    const qint64 writtenFrames = writer->written_frames();
    const QString fileName = recorder->file_name();
    recorder->file_opened();
    device.remove_client(&client);

    const qint64 recorded = qint64(Cycles) * cycle;
    std::printf("recorded %lld frames, the file holds %lld\n", static_cast<long long>(recorded), static_cast<long long>(writtenFrames));
    check(writtenFrames == recorded, "the file holds the frames recorded, no more");
    auto reader = TAudioReader::open(fileName);
    check(reader.has_value(), "the file opens");
    if (!reader) {
        return;
    }
    const nframes_t frames = (*reader)->file_frame_count();
    TAudioBuffer buffer;
    buffer.check_capacity(frames, ChannelCount);
    const TAudioFileResult read = (*reader)->read_file_frames(buffer, 0, frames);
    const audio_sample_t* samples = buffer.get_channel_buffer(0).get_data(frames);
    bool inOrder = read.frames == frames;
    for (nframes_t frame = 0; inOrder && frame < frames; ++frame) {
        inOrder = samples[frame] == float(frame) / RampScale;
    }
    check(inOrder, "every frame in the file is the next recorded one: no old tail of a slot");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    TAudioDevice device;
    device.set_messenger_callback(messenger.take_cycle_callback());
    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    TPeakCache::set_directory(dir.filePath(QStringLiteral("peaks")));
    const QString takeDir = dir.path() + QLatin1Char('/');

    record(app, device, takeDir, SlotFrames / 2, "smaller");
#if defined(TRAVERSO_TEST_ASAN)
    record(app, device, takeDir, SlotFrames * 2, "larger");
#else
    std::printf("-- larger: not run, it needs an ASan build to see the overflow\n");
#endif

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all writer cycle size tests passed\n");
    return 0;
}
