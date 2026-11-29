// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TAudioRecorder (doc/design/audio-recorder.md): a take
// recorded by the Dummy driver's cycles into a file in a temporary
// directory, its writer on a real io scheduler. The input is a ramp,
// every sample the number of its frame, so the file shows which frames it
// holds. Checked: the length while it records (the count past the latency
// compensation), the frames in the file and the first of them (the
// compensation dropped), an empty take (stopped at once, or within the
// compensation), finished() once. A write after the input's end stops a
// debug build (the precondition of ringbuffer_write(), in a child process
// of this test). The session around it (TSheet) is runtime-tested.

#include "TRealTimeMessenger.h"
#include "AudioBus.h"
#include "TAudioBusConfiguration.h"
#include "TAudioBuffer.h"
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
#include "TRecordingLatency.h"
#include "TRecordingSettings.h"
#include "TSession.h"
#include "TTimeLineRuler.h"
#include "TWaveform.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/resource.h>

// What the writer needs of core. TExportSpecification's project export
// (prepare_export(), the CD's table of contents) and its warnings for a
// specification that is not valid are not reached by a recording. They go
// when the file's part of TExportSpecification is split off (T137).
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
// The writer's peak file: TWaveform.cpp's own line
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
static constexpr nframes_t BufferSize = 256;
static constexpr uint ChannelCount = 2;
// What ALSA reports at 256 frames and 3 periods (test_recording_latency.cpp)
static constexpr nframes_t CaptureLatency = 256;
static constexpr nframes_t PlaybackLatency = 512;
// 2^24: a float holds every frame number below it exactly
static constexpr float RampScale = 16777216.0f;

static float ramp(qint64 frame, uint channel)
{
    // The second channel is the first one negated: the channels stay apart
    return (channel == 0 ? 1.0f : -1.0f) * float(frame) / RampScale;
}

// The audio thread's side, as a track's process() and the sheet's tick: the
// ramp into the bus (the recorder's input bus), the recorder's process callback, as many
// cycles as asked
struct Input
{
    TIOScheduler& scheduler;
    AudioBus& bus;
    std::atomic<TAudioRecorder*> recorder{nullptr};
    std::atomic<int> cyclesLeft{0};
    // Set by the GUI thread before recorder, read by the audio thread after it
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
        for (uint channel = 0; channel < ChannelCount; ++channel) {
            audio_sample_t* samples = bus.get_buffer(channel).get_data(nframes);
            for (nframes_t frame = 0; frame < nframes; ++frame) {
                samples[frame] = ramp(nextFrame + frame, channel);
            }
        }
        take->process(context);
        nextFrame += nframes;
        cyclesLeft.fetch_sub(1);
        // The test's thread waits on it for the cycles (wait_until())
        cycleWake.signal();
        return 0;
    }
};

struct Take
{
    const char* name;
    bool hardwareInput;
    int cycles;
};

// One take as the session runs it: create, into the io scheduler, cycles,
// detached, set_finishing(), the end set, its reply (the writer out of the
// scheduler), the file
static void record(QCoreApplication& app, TestIOScheduler& scheduler, Input& input, const QString& dir, const Take& take)
{
    std::printf("-- %s\n", take.name);
    const TRecordingSettings settings;   // WAV (float), latency compensated
    const TRecordingDevice device{Rate, BufferSize, CaptureLatency, PlaybackLatency};
    std::unique_ptr<TAudioRecorder> recorder = TAudioRecorder::create(dir, QString::fromUtf8(take.name), &input.bus, Rate, settings,
                                                                      device, take.hardwareInput);
    check(recorder != nullptr, "the recorder prepares its file");
    if (!recorder) {
        return;
    }

    const qint64 compensation = take.hardwareInput ? qint64(CaptureLatency + PlaybackLatency) : 0;
    const qint64 captured = qint64(take.cycles) * BufferSize;
    const qint64 expected = TRecordingLatency::visible_frames(captured, compensation);

    TBufferedAudioStreamWriter* writer = recorder->writer();
    int finished = 0;
    QObject::connect(recorder.get(), &TAudioRecorder::finished, &app, [&finished]() { ++finished; });
    scheduler.add_stream(writer);

    check(recorder->captured_length() == TTimeRef(), "nothing captured before the first cycle");
    input.nextFrame = 0;
    input.cyclesLeft.store(take.cycles);
    input.recorder.store(recorder.get(), std::memory_order_release);
    check(wait_until(scheduler, input.cycleWake, [&] { return input.cyclesLeft.load() <= 0; }), "the cycles ran");
    // Detached: the audio thread checks cyclesLeft before it calls process()
    input.recorder.store(nullptr);
    check(recorder->captured_length() == TTimeRef(uint64_t(expected), Rate), "the length is what was captured past the compensation");

    check(!recorder->is_finishing(), "not finishing while it records");
    // As the session: finishing at the detach, the writer's input ends once
    // the audio thread let go (after applied; here at once, the test has no
    // recorder in a call graph), as an end set with its reply
    recorder->set_finishing();
    check(recorder->is_finishing(), "finishing after set_finishing()");
    bool fileFinished = false;
    scheduler.end_inputs({writer}, &app, [&fileFinished, writer](std::vector<TIOStream*> done) {
        fileFinished = done.size() == 1 && done.front() == writer;
    });
    check(wait_for_events([&] { return fileFinished; }), "the writer finishes the file and leaves io: the reply names it");
    check(writer->written_frames() == expected, "the writer's frames at the reply: the length's frames");
    const QString fileName = recorder->file_name();
    check(recorder->captured_length() == TTimeRef(uint64_t(expected), Rate), "the length stays after the file is finished");

    // As TRecordingSession::finish_take(): the writer is out of the
    // scheduler by itself (it goes with the recorder; the scheduler's
    // destructor asserts that no stream is left), the clip opens the file,
    // then file_opened()
    recorder->file_opened();
    check(finished == 1, "finished() once, at file_opened()");

    if (expected == 0) {
        return;
    }
    auto reader = TAudioReader::open(fileName);
    check(reader.has_value(), "the file opens");
    if (!reader) {
        return;
    }
    check((*reader)->file_frame_count() == nframes_t(expected), "the file's frame count is the length");
    TAudioBuffer buffer;
    buffer.check_capacity(nframes_t(expected), ChannelCount);
    const TAudioFileResult read = (*reader)->read_file_frames(buffer, 0, nframes_t(expected));
    check(read.frames == nframes_t(expected), "the file reads");
    bool right = true;
    for (uint channel = 0; channel < ChannelCount; ++channel) {
        const audio_sample_t* samples = buffer.get_channel_buffer(channel).get_data(nframes_t(expected));
        for (qint64 frame = 0; frame < expected; ++frame) {
            right = right && samples[frame] == ramp(compensation + frame, channel);
        }
    }
    check(right, "the file starts with the first frame past the compensation, every frame in order");
}

static TAudioDeviceSetup dummy_setup()
{
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(Rate);
    setup.set_buffer_size(BufferSize);
    return setup;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The messenger first, as the application's owner makes it (Traverso)
    TRealTimeMessenger messenger;
    // The child of the death test: its recorder writes after its input ended
    const bool writeAfterEnd = argc == 2 && std::strcmp(argv[1], "--write-after-end") == 0;
    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    // The takes' peaks into the temporary directory, not the user's cache
    TPeakCache::set_directory(dir.filePath(QStringLiteral("peaks")));

    TAudioDevice device;
    device.set_apply_messages_callback(messenger.apply_messages_callback());
    device.set_parameters(dummy_setup());
    check(device.get_buffer_size() == BufferSize, "the Dummy driver starts");

    TestIOScheduler scheduler;
    scheduler.set_output_sample_rate(Rate);
    scheduler.set_buffer_size(BufferSize);
    scheduler.start();

    TAudioBusConfiguration config;
    config.name = QStringLiteral("test input");
    config.type = QStringLiteral("input");
    config.bustype = QStringLiteral("software");
    config.channelcount = int(ChannelCount);
    config.isInternalBus = true;
    {
        AudioBus bus(device, config);
        Input input{scheduler, bus};
        TAudioDeviceClient client(QStringLiteral("test recorder"));
        client.set_process_callback(TProcessCallBack::from_method<Input, &Input::process>(&input));
        device.add_client(&client);

        const QString takeDir = dir.path() + QLatin1Char('/');
        if (writeAfterEnd) {
            // The input ends before the audio thread's last write: the
            // assert at the top of ringbuffer_write() aborts this process
            const TRecordingSettings settings;
            const TRecordingDevice recordingDevice{Rate, BufferSize, CaptureLatency, PlaybackLatency};
            std::unique_ptr<TAudioRecorder> recorder = TAudioRecorder::create(takeDir, QStringLiteral("write after end"), &bus, Rate,
                                                                              settings, recordingDevice, false);
            if (!recorder) {
                std::printf("the recorder does not prepare its file\n");
                return 2;
            }
            // As record(): on the scheduler, which prepares its ring buffers;
            // then its end set, and its reply (the input ended)
            TBufferedAudioStreamWriter* writer = recorder->writer();
            scheduler.add_stream(writer);
            bool ended = false;
            scheduler.end_inputs({writer}, &app, [&ended](std::vector<TIOStream*>) { ended = true; });
            if (!wait_for_events([&ended] { return ended; })) {
                std::printf("the input does not end\n");
                return 2;
            }
            input.cyclesLeft.store(3);
            input.recorder.store(recorder.get(), std::memory_order_release);
            wait_until(scheduler, input.cycleWake, [&input] { return input.cyclesLeft.load() <= 0; }, [] {},
                       std::chrono::milliseconds(2000));
            // Not aborted: the assert is off (a release build) or missing
            input.recorder.store(nullptr);
            device.remove_client(&client);
            std::printf("wrote after the input's end without an abort\n");
            return 0;
        }

#if defined(QT_NO_DEBUG)
        std::printf("a write after the input's end: not checked, the assert is off in a release build\n");
#else
        // The death test: the child writes after the input's end and must
        // abort (the precondition of ringbuffer_write())
        {
            QProcess child;
            child.setProcessChannelMode(QProcess::ForwardedErrorChannel);
            // An expected abort: no core dump for it
            child.setChildProcessModifier([]() {
                const struct rlimit none{0, 0};
                setrlimit(RLIMIT_CORE, &none);
            });
            // The abort ends it, not RealtimeSanitizer: the assert allocates
            // its message on the audio thread, and RTSan would stop the
            // child for that with its own exit code (T178). Only this
            // child; nothing in a build without RTSan
            QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
            const QString rtsanOptions = environment.value(QStringLiteral("RTSAN_OPTIONS"));
            environment.insert(QStringLiteral("RTSAN_OPTIONS"),
                               rtsanOptions.isEmpty() ? QStringLiteral("halt_on_error=false")
                                                      : rtsanOptions + QStringLiteral(":halt_on_error=false"));
            child.setProcessEnvironment(environment);
            child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--write-after-end")});
            const bool ended = child.waitForFinished(20000);
            check(ended && child.exitStatus() == QProcess::CrashExit, "a write after the input's end aborts (debug build)");
        }
#endif
        // No compensation for a software input: every frame
        record(app, scheduler, input, takeDir, {"software input", false, 10});
        // A hardware input: the first 768 frames dropped, in the third buffer
        record(app, scheduler, input, takeDir, {"hardware input", true, 10});
        // Stopped within the compensation, and stopped at once
        record(app, scheduler, input, takeDir, {"within the compensation", true, 2});
        record(app, scheduler, input, takeDir, {"stopped at once", true, 0});
        // The end set comes right after the last cycle: the last slot may
        // still be in the ring, and a step of the writer may run when the
        // scheduler ends the input; the slot is in the file. The writer's
        // step reads the end before it drains its queue
        // (TBufferedAudioStreamWriter::process_realtime_buffers()); read
        // after the drain, a step running at that moment could finish the
        // file without the slot. What this shows: the slot is written. What
        // it does not: that the old order fails
        for (int run = 0; run < 100; ++run) {
            record(app, scheduler, input, takeDir, {"end after the last cycle", false, 1 + run % 3});
        }

        device.remove_client(&client);
    }
    check(device.shutdown() != 0, "the device shuts down");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all audio recorder tests passed\n");
    return 0;
}
