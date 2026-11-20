// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TRecordingSession (doc/design/recording-session-work-order.md,
// step 2), with stand-ins for the tracks, the clips, the undo steps and the
// resources manager (TRecordingServices, TTakeClipCreator), and the real
// takes, recorders, writers, schedulers, peak builds and undo stack. The
// Dummy driver's cycles feed the recorders that the stand-in tracks hold,
// as a track's call graph does.
// Checked:
// - a start with two tracks that record, one whose bus has no channels and
//   one that is not armed: two takes, both recorders into their tracks in
//   one transaction, one undo step that adds both clips, pushed at the
//   start, one message;
// - the stop: every file finished, no second undo step, saved, the takes
//   are deleted only after the audio thread let go of them; no recorder is
//   called once its file finished, and every file holds every frame its
//   recorder captured (a recorder called after its writer's input ended
//   would lose frames);
// - an empty take (its start and stop applied in the same cycle) stays, in
//   its undo step, and the session is saved; a take with one cycle between
//   its start and stop holds exactly that cycle's buffer. The test holds the
//   audio thread between cycles for both (CycleGate);
// - a start where no track records: none started, no step;
// - close() with a take that runs.
// Not checked here: a written file opened by its source (the source is a
// stand-in, so the reader is not put in the read scheduler).

#include "AudioBus.h"
#include "TAudioBusConfiguration.h"
#include "TAudioDevice.h"
#include "TAudioDeviceClient.h"
#include "TAudioDeviceSetup.h"
#include "TRealTimeMessenger.h"
#include "TAudioTake.h"
#include "TAudioRecorder.h"
#include "TBufferedAudioStream.h"
#include "TBufferedAudioStreamWriter.h"
#include "TInformUser.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TPeakBuildService.h"
#include "TPeakCache.h"
#include "TProcessContext.h"
#include "TProject.h"
#include "TRecordingSession.h"
#include "TRealTimeTransaction.h"
#include "TRealTimeValue.h"
#include "TSession.h"
#include "TTimeLineRuler.h"
#include "TWaveform.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QUndoCommand>
#include <QUndoStack>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <utility>
#include <vector>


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

// The stand-in tracks: opaque pointers, never dereferenced
static std::array<int, 5> s_trackObjects;
static TAudioTrack* track_at(int index) { return reinterpret_cast<TAudioTrack*>(&s_trackObjects[size_t(index)]); }
static TAudioTrack* const TrackA = track_at(0);
static TAudioTrack* const TrackB = track_at(1);
static TAudioTrack* const Silent = track_at(2);      // its bus has no channels
static TAudioTrack* const Unarmed = track_at(3);     // does not record
static TAudioTrack* const NoInput = track_at(4);     // its input is not on the device

// The stand-in clips and sources: one per take, opaque
static std::array<int, 64> s_clipObjects;
static std::array<int, 64> s_sourceObjects;

// A step that counts what was done with it
class CountingStep final : public QUndoCommand
{
public:
    explicit CountingStep(int& redos) : m_redos(redos) {}
    void redo() override { ++m_redos; }
    void undo() override {}

private:
    int& m_redos;
};

// The recorders whose files finished (the writer's fileFinished, at its
// emit): the audio side must not call them any more
struct Finishing
{
    std::array<std::atomic<TAudioRecorder*>, 8> recorders{};
    std::atomic<int> calls{0};

    bool contains(const TAudioRecorder* recorder) const
    {
        for (const std::atomic<TAudioRecorder*>& slot : recorders) {
            if (slot.load() == recorder) {
                return true;
            }
        }
        return false;
    }
    void add(TAudioRecorder* recorder)
    {
        for (std::atomic<TAudioRecorder*>& slot : recorders) {
            if (slot.load() == nullptr) {
                slot.store(recorder);
                return;
            }
        }
        std::printf("FAIL: more recorders finish at once than the test holds\n");
        std::abort();
    }
    // Before it is deleted: another recorder may get its address
    void remove(const TAudioRecorder* recorder)
    {
        for (std::atomic<TAudioRecorder*>& slot : recorders) {
            if (slot.load() == recorder) {
                slot.store(nullptr);
            }
        }
    }
};

// What it is for: the test decides which messages one cycle applies. The
// Dummy driver runs its cycles on its own thread, and a cycle applies what
// was posted before it (TAudioDevice::run_cycle()); a test cannot run a
// cycle itself.
// How: at the end of its process callback the audio thread waits while the
// gate is closed. hold_cycles() closes it, let_one_cycle() lets exactly one
// more cycle run, open_cycles() lets them all go. The audio thread spins on
// atomics: no lock and no system call in its callback. A hold lasts
// milliseconds, far below the device's stall watchdog (2 s).
struct CycleGate
{
    std::atomic<bool> closed{false};
    // Cycles that may still pass while the gate is closed
    std::atomic<int> passes{0};
    // The cycle that waits at the gate, -1 while none waits
    std::atomic<int> waiting{-1};

    // Audio thread, at the end of a cycle
    void wait_at_end(int cycle) T_REALTIME_SAFE
    {
        while (closed.load() && passes.load() == 0) {
            waiting.store(cycle);
        }
        waiting.store(-1);
        if (passes.load() > 0) {
            passes.fetch_sub(1);
        }
    }
};

// The audio thread's side, as the tracks' call graphs and the sheet's tick:
// the buses filled, the recorders the tracks hold called
struct Audio
{
    TIOScheduler& readScheduler;
    TIOScheduler& writeScheduler;
    AudioBus& busA;
    AudioBus& busB;
    // Into and out of the "call graph" through the transaction, as a track's
    TRealTimeValue<TAudioRecorder*> recorderA{nullptr};
    TRealTimeValue<TAudioRecorder*> recorderB{nullptr};
    Finishing finishing{};
    std::atomic<int> cycles{0};
    CycleGate gate{};

    int process(TProcessContext& context) T_REALTIME_SAFE
    {
        readScheduler.tick();
        writeScheduler.tick();
        const nframes_t nframes = context.get_nframes_to_process();
        for (AudioBus* bus : {&busA, &busB}) {
            for (uint channel = 0; channel < bus->get_channel_count(); ++channel) {
                audio_sample_t* samples = bus->get_buffer(channel).get_data(nframes);
                for (nframes_t frame = 0; frame < nframes; ++frame) {
                    samples[frame] = 0.25f;
                }
            }
        }
        for (TAudioRecorder* recorder : {recorderA.rt_value(), recorderB.rt_value()}) {
            if (recorder) {
                if (finishing.contains(recorder)) {
                    finishing.calls.fetch_add(1);
                }
                recorder->process(context);
            }
        }
        const int cycle = cycles.fetch_add(1) + 1;
        gate.wait_at_end(cycle);
        return 0;
    }
};

// What the stand-ins were asked
struct Seen
{
    QStringList messages;
    QStringList order;
    std::vector<TRealTimeTransaction*> startTransactions;
    int addSteps{0};
    int addedClips{0};
    int stepRedos{0};
    int saves{0};
    int nextClip{0};
    int recordersDestroyed{0};
};

// The GUI thread's event loop as far as the session needs it: queued
// signals, and deferred deletes, which processEvents() leaves alone
static void run_gui_events(QCoreApplication& app)
{
    app.processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

template <typename Done>
static bool wait_for(QCoreApplication& app, Done done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 10000) {
        run_gui_events(app);
        QThread::msleep(2);
    }
    return done();
}

// GUI thread: close the gate, and wait until a cycle waits at it
static bool hold_cycles(QCoreApplication& app, CycleGate& gate)
{
    gate.closed.store(true);
    return wait_for(app, [&] { return gate.waiting.load() >= 0; });
}

// GUI thread, while a cycle waits at the gate: exactly one more cycle runs,
// applies what was posted meanwhile and waits at the gate again
static bool let_one_cycle(QCoreApplication& app, CycleGate& gate)
{
    Q_ASSERT(gate.closed.load() && gate.waiting.load() >= 0);
    const int waiting = gate.waiting.load();
    gate.passes.store(1);
    return wait_for(app, [&] { return gate.waiting.load() > waiting; });
}

static void open_cycles(CycleGate& gate)
{
    gate.closed.store(false);
}

static TAudioBusConfiguration bus_config(const char* name, int channels)
{
    TAudioBusConfiguration config;
    config.name = QString::fromUtf8(name);
    config.type = QStringLiteral("input");
    config.bustype = QStringLiteral("software");
    config.channelcount = channels;
    config.isInternalBus = true;
    return config;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The messenger first, in the GUI thread, as the application makes
    // it (Traverso.cpp): the first call decides its thread
    tsmp();
    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    TPeakCache::set_directory(dir.filePath(QStringLiteral("peaks")));

    TAudioDevice device;
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(Rate);
    setup.set_buffer_size(BufferSize);
    device.set_parameters(setup);

    TIOScheduler readScheduler;
    readScheduler.set_output_sample_rate(Rate);
    readScheduler.set_buffer_size(BufferSize);
    readScheduler.start();
    TIOScheduler writeScheduler;
    writeScheduler.set_output_sample_rate(Rate);
    writeScheduler.set_buffer_size(BufferSize);
    writeScheduler.start();
    TIOGroup ioGroup;
    readScheduler.add_group(&ioGroup);
    TPeakBuildService peakBuilds;
    QUndoStack undoStack;

    AudioBus busA(device, bus_config("a", 2));
    AudioBus busB(device, bus_config("b", 1));
    AudioBus busSilent(device, bus_config("silent", 0));

    Audio audio{readScheduler, writeScheduler, busA, busB};
    TAudioDeviceClient client(QStringLiteral("test session"));
    client.set_process_callback(TProcessCallBack::from_method<Audio, &Audio::process>(&audio));
    device.add_client(&client);

    Seen seen;
    std::map<TAudioTrack*, int> takeNumbers;
    // Every recorder of the test; the files finished, and those that miss
    // frames their recorder captured
    std::vector<QPointer<TAudioRecorder>> recorders;
    std::atomic<int> filesFinished{0};
    std::atomic<int> filesMissingFrames{0};
    // The frames of the last file that finished (fileFinished's argument)
    std::atomic<qint64> lastWrittenFrames{-1};
    TRecordingServices services{
        .readScheduler = &readScheduler,
        .writeScheduler = &writeScheduler,
        .ioGroup = &ioGroup,
        .peakBuilds = &peakBuilds,
        .prepareTake = [&](TAudioTrack* track, TTakeTarget& target) {
            const QString trackName = track == TrackA ? "A" : track == TrackB ? "B" : track == NoInput ? "no input" : "silent";
            target.trackName = trackName;
            target.inputName = QStringLiteral("Capture 9");
            if (track == Unarmed) {
                return TAudioTake::Failure::NotArmed;
            }
            if (track == NoInput) {
                return TAudioTake::Failure::NoInputBus;
            }
            const int number = ++takeNumbers[track];
            target.name = QStringLiteral("%1-take-%2").arg(trackName).arg(number);
            target.fileName = target.name;
            target.bus = track == TrackA ? &busA : track == TrackB ? &busB : &busSilent;
            return TAudioTake::Failure::None;
        },
        .startTake = [&](TAudioTrack* track, TAudioRecorder* recorder, TRealTimeTransaction& transaction) {
            seen.order << QStringLiteral("start %1").arg(track == TrackA ? "A" : "B");
            seen.startTransactions.push_back(&transaction);
            recorders.emplace_back(recorder);
            QObject::connect(recorder, &QObject::destroyed, &app, [&seen, &audio, recorder]() {
                ++seen.recordersDestroyed;
                audio.finishing.remove(recorder);
            });
            // At the emit, on the DiskIO side, before the session's queued
            // slot deletes the take: the count comes with the signal
            QObject::connect(recorder->writer(), &TBufferedAudioStreamWriter::fileFinished, recorder->writer(),
                             [&audio, &filesFinished, &filesMissingFrames, &lastWrittenFrames, recorder](qint64 writtenFrames) {
                                 audio.finishing.add(recorder);
                                 filesFinished.fetch_add(1);
                                 lastWrittenFrames.store(writtenFrames);
                                 const TTimeRef written(uint64_t(writtenFrames), Rate);
                                 if (written != recorder->captured_length()) {
                                     filesMissingFrames.fetch_add(1);
                                 }
                             },
                             Qt::DirectConnection);
            (track == TrackA ? audio.recorderA : audio.recorderB).set(recorder, transaction);
        },
        .stopTake = [&](TAudioTrack* track, TRealTimeTransaction& transaction) {
            seen.order << QStringLiteral("stop %1").arg(track == TrackA ? "A" : "B");
            (track == TrackA ? audio.recorderA : audio.recorderB).set(nullptr, transaction);
        },
        // As the sheet: the step pushed, the push applies it
        .addTakes = [&](const QList<TAudioClip*>& clips) {
            ++seen.addSteps;
            seen.addedClips += int(clips.size());
            undoStack.push(new CountingStep(seen.stepRedos));
        },
        .save = [&]() { ++seen.saves; },
        .inform = [&](const QString& message) { seen.messages << message; },
        .clipCreator = TTakeClipCreator{
            .makeSource = [&](const QString&, const QString&, uint) {
                return reinterpret_cast<TBufferedAudioStreamReader*>(&s_sourceObjects[size_t(seen.nextClip)]);
            },
            .makeClip = [&](TAudioTrack*, const QString&, const TTimeRef&) {
                return reinterpret_cast<TAudioClip*>(&s_clipObjects[size_t(seen.nextClip++)]);
            },
            .giveSource = [](TAudioClip*, const TAudioRecorder*, TBufferedAudioStreamReader*) {},
            // The source is a stand-in: nothing to open
            .openFile = [](TBufferedAudioStreamReader*, const QString&) { return false; },
            .takeWritten = [](TAudioClip*, TBufferedAudioStreamReader*, TRealTimeTransaction&) {},
        },
    };

    TRecordingSession session(services);
    // Per takesChanged(): whether the session has takes then, and its undo steps
    std::vector<std::pair<bool, int>> takesSeen;
    QObject::connect(&session, &TRecordingSession::takesChanged, &app,
                     [&]() { takesSeen.emplace_back(session.has_takes(), undoStack.count()); });
    const TTakeContext context{
        .sourcesDir = dir.path() + QLatin1Char('/'),
        .projectRate = Rate,
        .device = TRecordingDevice{Rate, BufferSize, 0, 0},
        .settings = TRecordingSettings{},
        .location = TTimeRef(),
    };

    // A start: A and B record, the silent one is told, the unarmed one not
    const int started = session.start({TrackA, TrackB, Silent, Unarmed}, context);
    check(started == 2, "start: two takes");
    check(seen.messages.size() == 1 && seen.messages.first().contains("silent"), "start: one message, for the track without channels");
    check(seen.startTransactions.size() == 2 && seen.startTransactions[0] == seen.startTransactions[1],
          "start: both recorders into their tracks in one transaction");
    check(seen.addSteps == 1 && seen.addedClips == 2 && seen.stepRedos == 1 && undoStack.count() == 1,
          "start: one undo step adds both clips, pushed and so applied");
    check(session.has_takes() && session.has_take_on(TrackA) && session.has_take_on(TrackB) && !session.has_take_on(Silent),
          "start: the session has takes on A and B");
    check(takesSeen.size() == 1 && takesSeen.back().first, "start: takesChanged() once, with takes");

    int mark = audio.cycles.load();
    check(wait_for(app, [&] { return audio.cycles.load() > mark + 10; }), "cycles record");

    // The stop: every file finished, one undo step, saved, the takes deleted
    seen.order.clear();
    QPointer<TAudioRecorder> lastA = audio.recorderA.gui_value();
    QPointer<TAudioRecorder> lastB = audio.recorderB.gui_value();
    session.end_takes();
    check(seen.order == QStringList({"stop A", "stop B"}), "stop: the running takes leave their tracks");
    check(lastA && lastB && lastA->is_finishing() && lastB->is_finishing(), "stop: the takes ended, their recorders finish");
    check(wait_for(app, [&] { return !session.has_takes(); }), "stop: every file finished");
    check(undoStack.count() == 1 && seen.addSteps == 1 && seen.stepRedos == 1, "stop: still the one undo step of the start, applied once");
    check(takesSeen.size() == 3, "takesChanged(): for the start and the two files written");
    check(!takesSeen.empty() && !takesSeen.back().first && takesSeen.back().second == 1,
          "stop: the last takesChanged() has no takes");
    check(seen.saves == 1, "stop: saved once");
    check(wait_for(app, [&] { return seen.recordersDestroyed == 2; }), "stop: the two takes deleted after the audio thread let go");

    // An empty take: it stays, in its undo step, and the session is saved.
    // The start and the stop reach the audio thread in the same cycle, as
    // after a JACK relocate right after the start: the file has no frames,
    // finish_take() gets writtenFrames == 0
    seen.saves = 0;
    check(hold_cycles(app, audio.gate), "empty: the audio thread waits between two cycles");
    check(session.start({TrackA}, context) == 1, "empty: one take");
    session.end_takes();
    open_cycles(audio.gate);
    check(wait_for(app, [&] { return !session.has_takes(); }), "empty: the file finished");
    check(lastWrittenFrames.load() == 0, "empty: fileFinished() carries 0 frames");
    check(undoStack.count() == 2 && seen.saves == 1, "empty: its undo step stays, saved");

    // One cycle between the start and the stop: the file holds that cycle's
    // buffer, no frame more or less
    seen.saves = 0;
    check(hold_cycles(app, audio.gate), "one cycle: the audio thread waits between two cycles");
    check(session.start({TrackA}, context) == 1, "one cycle: one take");
    check(let_one_cycle(app, audio.gate), "one cycle: one cycle ran");
    session.end_takes();
    open_cycles(audio.gate);
    check(wait_for(app, [&] { return !session.has_takes(); }), "one cycle: the file finished");
    check(lastWrittenFrames.load() == qint64(BufferSize), "one cycle: fileFinished() carries one buffer");
    check(undoStack.count() == 3 && seen.saves == 1, "one cycle: its undo step stays, saved");

    // No track records: none started, no step; the unarmed one is not
    // told, the one without its input is
    const int steps = seen.addSteps;
    seen.messages.clear();
    check(session.start({Silent, Unarmed, NoInput}, context) == 0 && !session.has_takes() && seen.addSteps == steps,
          "none: no take, no step");
    check(seen.messages.size() == 2 && seen.messages.at(0).contains("silent")
              && seen.messages.at(1) == "Track no input does not record: its input Capture 9 is not on the audio device",
          "none: a message for the track without channels and for the one without its input");

    // close() with a take that runs. As in the application the project is
    // off the audio device first: here the audio side lets go of the
    // recorder and runs a cycle without it
    check(session.start({TrackA}, context) == 1, "close: one take");
    {
        TRealTimeTransaction transaction;
        audio.recorderA.set(nullptr, transaction);
    }
    mark = audio.cycles.load();
    check(wait_for(app, [&] { return audio.cycles.load() > mark + 1; }), "close: the audio side let go");
    const size_t seenBeforeClose = takesSeen.size();
    session.close();
    check(!session.has_takes(), "close: no takes left");
    check(takesSeen.size() == seenBeforeClose, "close: no takesChanged(), the project closes");

    check(audio.finishing.calls.load() == 0, "no recorder is called once its file finished");
    check(filesFinished.load() == int(recorders.size()) - 1, "every file finished, but the one close() ended");
    check(filesMissingFrames.load() == 0, "every file holds every frame its recorder captured");

    device.remove_client(&client);
    readScheduler.remove_group(&ioGroup);
    check(device.shutdown() != 0, "the device shuts down");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all recording session tests passed\n");
    return 0;
}
