// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TAudioTake (doc/design/recording-session-work-order.md,
// step 1), with a stand-in clip creator and the real recorder and writer:
// - a take that starts: the creator is asked for the source, the clip and
//   to give the clip its source, in that order, after the recorder exists;
// - a take whose file cannot be created, and one whose bus has no channels:
//   nothing is created (check first, then create), the reason is given;
// - finish_file(), open_file() and take_written() go to the recorder and the
//   creator with the take's track, clip and source; open_file() failing
//   still lets take_written() run (the caller's rule, tested here as it is
//   passed through).
// The session around it is TSheet's today (runtime-tested).

#include "AudioBus.h"
#include "TAudioBusConfiguration.h"
#include "TAudioDevice.h"
#include "TAudioDeviceSetup.h"
#include "TAudioThreadMessageQueue.h"
#include "TAudioTake.h"
#include "TBufferedAudioStream.h"
#include "TIOScheduler.h"
#include "TInformUser.h"
#include "TPeakCache.h"
#include "TProject.h"
#include "TRtTransaction.h"
#include "TSession.h"
#include "TTimeLineRuler.h"
#include "TWaveform.h"

#include <QCoreApplication>
#include <QStringList>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>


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

// Stand-ins for the core objects the take only passes on: never dereferenced
static int s_trackObject;
static int s_clipObject;
static int s_sourceObject;
static TAudioTrack* const Track = reinterpret_cast<TAudioTrack*>(&s_trackObject);
static TAudioClip* const Clip = reinterpret_cast<TAudioClip*>(&s_clipObject);
static TBufferedAudioStreamReader* const Source = reinterpret_cast<TBufferedAudioStreamReader*>(&s_sourceObject);

// What the stand-in creator was asked, in order
struct Calls
{
    QStringList log;
    const TAudioRecorder* recorderGiven{nullptr};
    QString fileOpened;
    bool openResult{true};
    TRtTransaction* transaction{nullptr};
};

static TTakeClipCreator creator_for(Calls& calls)
{
    return TTakeClipCreator{
        .makeSource = [&calls](const QString& name, const QString& fileName, uint channelCount) {
            calls.log << QStringLiteral("source %1 %2 %3").arg(name, fileName).arg(channelCount);
            return Source;
        },
        .makeClip = [&calls](TAudioTrack* track, const QString& name, const TTimeRef& location) {
            calls.log << QStringLiteral("clip %1 %2 %3").arg(track == Track ? "track" : "other", name).arg(location.universal_frame());
            return Clip;
        },
        .giveSource = [&calls](TAudioClip* clip, const TAudioRecorder* recorder, TBufferedAudioStreamReader* source) {
            calls.log << QStringLiteral("give %1 %2").arg(clip == Clip ? "clip" : "other", source == Source ? "source" : "other");
            calls.recorderGiven = recorder;
        },
        .openFile = [&calls](TBufferedAudioStreamReader* source, const QString& fileName) {
            calls.log << QStringLiteral("open %1").arg(source == Source ? "source" : "other");
            calls.fileOpened = fileName;
            return calls.openResult;
        },
        .takeWritten = [&calls](TAudioClip* clip, TBufferedAudioStreamReader* source, TRtTransaction& transaction) {
            calls.log << QStringLiteral("written %1 %2")
                             .arg(clip == Clip ? "clip" : "other", source == Source ? "source" : "other");
            calls.transaction = &transaction;
        },
    };
}

static TAudioDeviceSetup dummy_setup()
{
    TAudioDeviceSetup setup;
    setup.set_driver_type("Dummy");
    setup.set_sample_rate(Rate);
    setup.set_buffer_size(BufferSize);
    return setup;
}

static TAudioBusConfiguration bus_config(int channels)
{
    TAudioBusConfiguration config;
    config.name = QStringLiteral("test input");
    config.type = QStringLiteral("input");
    config.bustype = QStringLiteral("software");
    config.channelcount = channels;
    config.isInternalBus = true;
    return config;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    // The message queue first, in the GUI thread, as the application makes
    // it (Traverso.cpp): the first call decides its thread
    tsmp();
    QTemporaryDir dir;
    if (!dir.isValid()) {
        std::printf("no temporary directory\n");
        return 1;
    }
    TPeakCache::set_directory(dir.filePath(QStringLiteral("peaks")));

    TAudioDevice device;
    device.set_parameters(dummy_setup());

    AudioBus stereo(device, bus_config(2));
    const TTakeContext context{
        .sourcesDir = dir.path() + QLatin1Char('/'),
        .projectRate = Rate,
        .device = TRecordingDevice{Rate, BufferSize, 0, 0},
        .settings = TRecordingSettings{},
        .location = TTimeRef::from_frames(nframes_t(4800), Rate),
    };

    // A take that starts
    {
        Calls calls;
        TAudioTake::Failure failure = TAudioTake::Failure::FileNotCreated;
        std::unique_ptr<TAudioTake> take =
            TAudioTake::start(TTakeTarget{Track, QStringLiteral("track"), QStringLiteral("Capture 1"), QStringLiteral("take-1"), QStringLiteral("file-1"), &stereo}, context,
                              creator_for(calls), failure);
        check(take != nullptr && failure == TAudioTake::Failure::None, "the take starts");
        if (take) {
            const QStringList expected{
                QStringLiteral("source take-1 file-1 2"),
                QStringLiteral("clip track take-1 %1").arg(context.location.universal_frame()),
                QStringLiteral("give clip source"),
            };
            check(calls.log == expected, "source, clip, then the clip gets its source");
            check(calls.recorderGiven == take->recorder() && take->recorder(), "the clip is given the take's recorder");
            check(take->track() == Track && take->clip() == Clip && take->source() == Source, "the take holds track, clip and source");
            check(take->writer() == take->recorder()->writer(), "the writer is the recorder's");

            // Not started: the request waits in it, the writer is not in it
            TIOScheduler writeScheduler;
            take->finish_file(writeScheduler);
            check(take->recorder()->is_finishing(), "finish_file(): the recorder finishes");

            calls.log.clear();
            calls.openResult = false;
            const bool opened = take->open_file();
            check(!opened && calls.fileOpened == take->recorder()->file_name(), "open_file(): the creator opens the recorder's file");
            {
                TRtTransaction transaction;
                take->take_written(transaction);
                check(calls.transaction == &transaction, "take_written(): in the caller's transaction");
            }
            check(calls.log == QStringList{QStringLiteral("open source"), QStringLiteral("written clip source")},
                  "take_written() runs after an open that failed");
        }
    }

    // The file cannot be created: nothing is created
    {
        Calls calls;
        TAudioTake::Failure failure = TAudioTake::Failure::None;
        TTakeContext nowhere = context;
        nowhere.sourcesDir = QStringLiteral("/nonexistent-traverso-test-dir/");
        std::unique_ptr<TAudioTake> take =
            TAudioTake::start(TTakeTarget{Track, QStringLiteral("track"), QStringLiteral("Capture 1"), QStringLiteral("take-2"), QStringLiteral("file-2"), &stereo}, nowhere,
                              creator_for(calls), failure);
        check(!take && failure == TAudioTake::Failure::FileNotCreated, "an unwritable file: no take, the reason given");
        check(calls.log.isEmpty(), "an unwritable file: no source, no clip");
    }

    // The bus has no channels: nothing is created
    {
        AudioBus silent(device, bus_config(0));
        Calls calls;
        TAudioTake::Failure failure = TAudioTake::Failure::None;
        std::unique_ptr<TAudioTake> take =
            TAudioTake::start(TTakeTarget{Track, QStringLiteral("track"), QStringLiteral("Capture 1"), QStringLiteral("take-3"), QStringLiteral("file-3"), &silent}, context,
                              creator_for(calls), failure);
        check(!take && failure == TAudioTake::Failure::NoChannels, "no channels: no take, the reason given");
        check(calls.log.isEmpty(), "no channels: no source, no clip");
    }

    check(device.shutdown() != 0, "the device shuts down");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all audio take tests passed\n");
    return 0;
}
