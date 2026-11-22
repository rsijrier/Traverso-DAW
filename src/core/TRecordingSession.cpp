// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRecordingSession.h"

#include "TBufferedAudioStreamReader.h"
#include "TBufferedAudioStreamWriter.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TIOTransaction.h"
#include "TLog.h"
#include "TPeakBuildService.h"
#include "TPeakStream.h"

#include <QThread>

#include <algorithm>
#include <utility>

TRecordingSession::TRecordingSession(TRecordingServices services, QObject* parent)
    : QObject(parent)
    , m_services(std::move(services))
{
    Q_ASSERT(m_services.ioScheduler && m_services.ioGroup && m_services.peakBuilds);
    Q_ASSERT(m_services.prepareTake && m_services.startTake && m_services.stopTake);
    Q_ASSERT(m_services.addTakes && m_services.save && m_services.inform);
}

TRecordingSession::~TRecordingSession() = default;

// A take on every armed track at the context's location, in its track at
// once (it shows as it records), as the recording's undo step
int TRecordingSession::start(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context)
{
    // Takes make their sources, and ids are made on the GUI thread only
    Q_ASSERT(QThread::currentThread() == this->thread());

    // The recorders reach their clips and tracks in the event that puts the
    // takes in them (the step's own transaction joins this one)
    TRealTimeTransaction transaction;
    std::vector<std::unique_ptr<TAudioTake>> started;
    QList<TAudioClip*> newClips;
    // The writers into io as one set, sent at the end of this block: their
    // rings are made then, before the transaction above puts the recorders
    // in their tracks (it applies when this function returns). A write
    // failure comes back as an event, once per writer
    {
        TIOTransaction addWriters(*m_services.ioScheduler);
        for (TAudioTrack* track : armedTracks) {
            TTakeTarget target;
            target.track = track;
            TAudioTake::Failure failure = m_services.prepareTake(track, target);
            if (failure != TAudioTake::Failure::None) {
                tell_failure(target, failure);
                continue;
            }
            std::unique_ptr<TAudioTake> take = TAudioTake::start(target, context, m_services.clipCreator, failure);
            if (!take) {
                tell_failure(target, failure);
                continue;
            }
            addWriters.add_stream(take->writer());
            newClips.append(take->clip());
            started.push_back(std::move(take));
        }
        addWriters.on_write_failure(this, [this](TIOStream* writer) { end_failed_take(writer); });
    }
    if (started.empty()) {
        return 0;
    }
    // The disk belongs to the recording: no peak builds meanwhile
    m_services.ioGroup->set_recording(true);

    const int count = int(started.size());
    for (std::unique_ptr<TAudioTake>& take : started) {
        m_services.startTake(take->track(), take->recorder(), transaction);
        m_running.push_back(std::move(take));
    }
    // Into their tracks now, as the recording's undo step (the push's
    // transaction joins this one). Undo is refused while a take runs
    // (TProject::undo_refused())
    m_services.addTakes(newClips);
    emit takesChanged();
    return count;
}

void TRecordingSession::tell_failure(const TTakeTarget& target, TAudioTake::Failure failure)
{
    switch (failure) {
    case TAudioTake::Failure::None:
        Q_ASSERT_X(false, "TRecordingSession::tell_failure", "not a failure");
        return;
    case TAudioTake::Failure::NotArmed:
        // The session is given the armed tracks: one disarmed meanwhile
        // asked for nothing
        TLOG_I("recording", "{} is not armed: no take", target.trackName.toStdString());
        return;
    case TAudioTake::Failure::NoInputBus:
        m_services.inform(tr("Track %1 does not record: its input %2 is not on the audio device")
                              .arg(target.trackName, target.inputName));
        return;
    case TAudioTake::Failure::NoChannels:
        m_services.inform(tr("Track %1 does not record: its input bus has no channels").arg(target.trackName));
        return;
    case TAudioTake::Failure::FileNotCreated:
        m_services.inform(tr("Track %1 does not record: its file could not be created").arg(target.trackName));
        return;
    }
    Q_ASSERT_X(false, "TRecordingSession::tell_failure", "a failure without a case");
}

// The takes leave their tracks (from the cycle that applies the transaction
// the audio thread does not call their recorders), then the writers complete
// their files (their inputs end once the transaction was applied), and
// finish_take() follows for each
void TRecordingSession::end_takes()
{
    std::vector<TAudioTake*> ending;
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        // A take whose write failed was ended already (end_failed_take())
        if (!take->is_ended()) {
            ending.push_back(take.get());
        }
    }
    if (!ending.empty()) {
        TRealTimeTransaction transaction;
        detach_takes(transaction, ending);
    }
}

// GUI thread. The whole stop of takes: rt -> after applied -> io -> after io
void TRecordingSession::detach_takes(TRealTimeTransaction& transaction, const std::vector<TAudioTake*>& takes)
{
    Q_ASSERT(!takes.empty());
    TIOTransaction endInputs(*m_services.ioScheduler);
    for (TAudioTake* take : takes) {
        Q_ASSERT(!take->is_ended());
        m_services.stopTake(take->track(), transaction);    // rt: the recorder leaves its track
        take->end();
        endInputs.end_input(take->writer());                // io: collected, not sent yet
    }
    // io -> gui, one reply: each writer finished its file and left io
    endInputs.after_io(this, [this](const TIOResult& result) {
        for (const TIOStream* writer : result.finished) {
            finish_take(writer);
        }
    });
    // io once the audio thread let go of the recorders
    transaction.after_applied(std::move(endInputs));
}

// The scheduler's event at the writer's first failed write (on_write_failure()
// in start()); it comes before the end set's reply that names the writer,
// so its take is still here
void TRecordingSession::end_failed_take(const TIOStream* writer)
{
    auto it = std::find_if(m_running.begin(), m_running.end(),
                           [writer](const std::unique_ptr<TAudioTake>& take) { return take->writer() == writer; });
    if (it == m_running.end()) {
        // Not one of its takes (any more). A debug build stops here, a
        // release build goes on without it
        TLOG_E("recording", "a write failed for a take that does not run");
        Q_ASSERT_X(false, "TRecordingSession::end_failed_take", "a take that does not run");
        return;
    }
    TAudioTake* failed = it->get();
    TLOG_E("recording", "{}: writing its file failed", failed->name().toStdString());
    if (failed->is_ended()) {
        // Ended already (a stop at the same moment, or the failure in its
        // last step): the user is told, it is not detached again
        m_services.inform(tr("Take %1: writing its file failed. %2 holds only what was recorded before.")
                              .arg(failed->name(), failed->writer()->get_filename()));
        return;
    }
    // Detached first, then the user is told: what the message sets off
    // (a stop) finds the take ended
    {
        TRealTimeTransaction transaction;
        detach_takes(transaction, {failed});
    }
    m_services.inform(tr("Take %1 stopped: writing its file failed. %2 holds only what was recorded before.")
                          .arg(failed->name(), failed->writer()->get_filename()));
}

bool TRecordingSession::has_take_on(const TAudioTrack* track) const
{
    return std::any_of(m_running.begin(), m_running.end(),
                       [track](const std::unique_ptr<TAudioTake>& take) { return take->track() == track; });
}

// The writer wrote the take's file to its end and is out of io (the end
// set's reply)
void TRecordingSession::finish_take(const TIOStream* writer)
{
    auto it = std::find_if(m_running.begin(), m_running.end(),
                           [writer](const std::unique_ptr<TAudioTake>& take) { return take->writer() == writer; });
    if (it == m_running.end()) {
        // Not one of its takes (any more): nothing to finish. A debug build
        // stops here, a release build goes on without it
        TLOG_E("recording", "a file finished for a take that does not run");
        Q_ASSERT_X(false, "TRecordingSession::finish_take", "a take that does not run");
        return;
    }
    TAudioTake* finished = it->get();
    // Its steps wrote it before the writer left io; the reply came after
    const qint64 writtenFrames = finished->writer()->written_frames();
    TAudioRecorder* recorder = finished->recorder();
    Q_ASSERT(recorder->is_finishing());

    // The writer completed level 0 of the take's peak file on DiskIO; the
    // levels above it follow in the read DiskIO's idle time. Asked for before
    // the clip's file waveform asks for its peak file: that one joins the
    // job and shows level 0 meanwhile.
    if (const std::shared_ptr<TPeakStream> peaks = recorder->peaks(); peaks && !peaks->write_failed()) {
        m_services.peakBuilds->post_process(peaks, m_services.ioScheduler);
    }

    // No frames: the take stopped at once, or within the latency
    // compensation
    const bool empty = writtenFrames == 0;
    if (!finished->open_file()) {
        if (empty) {
            TLOG_W("recording", "{}: no frames recorded", finished->name().toStdString());
        } else {
            TLOG_E("recording", "{}: the recorded file cannot be read", finished->name().toStdString());
        }
    } else {
        // Directly, not as a forward over the route, and the take plays
        // from take_written() below before io filled its reader: until the
        // take's clip gets its reader only once its file is written (T204)
        m_services.ioScheduler->add_stream(finished->source(), m_services.ioGroup);
    }

    // Deleted when this function returns, in the GUI thread. The audio
    // thread let go of its recorder before the writer's input ended (the
    // batch that detached it), the clip lets go of it below, and the writer
    // left the disk I/O before the reply
    const std::unique_ptr<TAudioTake> done = std::move(*it);
    m_running.erase(it);
    {
        TRealTimeTransaction transaction;
        // Also when the file could not be opened: the clip lets go of its
        // recorder either way
        finished->take_written(transaction);
    }

    // A take that got no frames (stopped within the latency compensation)
    // stays in its track with length 0, part of the recording's undo step;
    // a project load skips a clip of length 0 (Remon, 2026-11-16: rare)
    if (empty) {
        TLOG_I("recording", "take {} got no frames", finished->name().toStdString());
    }

    if (m_running.empty()) {
        m_services.ioGroup->set_recording(false);
        // Every clip has its source and length now
        m_services.save();
    }

    recorder->file_opened();

    // What waited for the take sees it
    emit takesChanged();
}

// A project closed while takes still finish their files: each file gets
// what was written and its header now (the writer's destructor closes it,
// with its recorder). The project is off the audio device by now
// (TProject::set_project_closed() waits for it), so nothing writes.
void TRecordingSession::close()
{
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        m_services.ioScheduler->remove_stream(take->writer());
    }
    m_running.clear();
}
