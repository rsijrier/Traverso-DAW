// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRecordingSession.h"

#include "TBufferedAudioStreamReader.h"
#include "TBufferedAudioStreamWriter.h"
#include "TIOGroup.h"
#include "TIOScheduler.h"
#include "TLog.h"
#include "TPeakBuildService.h"
#include "TPeakStream.h"
#include "TRecordingCommand.h"
#include "TAudioThreadMessageQueue.h"
#include "TRtTransaction.h"

#include <QThread>
#include <QUndoCommand>
#include <QUndoStack>

#include <algorithm>

TRecordingSession::TRecordingSession(TRecordingServices services, QObject* parent)
    : QObject(parent)
    , m_services(std::move(services))
{
    Q_ASSERT(m_services.readScheduler && m_services.writeScheduler && m_services.ioGroup && m_services.peakBuilds);
    Q_ASSERT(m_services.historyStack && m_services.prepareTake && m_services.startTake && m_services.stopTake);
    Q_ASSERT(m_services.addTakesStep && m_services.dropEmptyTake && m_services.discardTakes && m_services.save
             && m_services.inform);
    // Emitted by the message queue worker: queued to this thread
    connect(this, &TRecordingSession::takesDetached, this, &TRecordingSession::finish_detached_takes, Qt::QueuedConnection);
    connect(this, &TRecordingSession::takesReleased, this, &TRecordingSession::delete_released_takes, Qt::QueuedConnection);
}

TRecordingSession::~TRecordingSession() = default;

int TRecordingSession::start(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context)
{
    m_settings = context.settings;
    return start_takes(armedTracks, context);
}

int TRecordingSession::split(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context)
{
    TLOG_I("recording", "seek during the recording: new takes at {}", TTimeRef::timeref_to_ms_3(context.location));
    // The running takes are written to their end, the new takes keep the
    // session going meanwhile. One transaction: the old recorders leave and
    // the new ones arrive in the same cycle (both join it). The detach's
    // event follows after the transaction closed
    quint64 detach = 0;
    int started = 0;
    {
        TRtTransaction transaction;
        detach = detach_running_takes();
        started = start_takes(armedTracks, context);
    }
    if (detach != 0) {
        post_detached(detach);
    }
    return started;
}

// A take on every armed track at the context's location, in its track at once (it shows
// as it records); the session's undo step follows when the recording ends
// (push_session())
int TRecordingSession::start_takes(const QList<TAudioTrack*>& armedTracks, const TTakeContext& given)
{
    // Takes make their sources, and ids are made on the GUI thread only
    Q_ASSERT(QThread::currentThread() == this->thread());
    // Every take of one recording gets the settings it started with
    TTakeContext context = given;
    context.settings = m_settings;

    // The recorders reach their clips and tracks in the event that puts the
    // takes in them (the step's own transaction joins this one)
    TRtTransaction transaction;
    std::vector<std::unique_ptr<TAudioTake>> started;
    QList<TAudioClip*> newClips;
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
        m_services.writeScheduler->add_stream(take->writer());
        // From the DiskIO thread
        connect(take->writer(), &TBufferedAudioStreamWriter::fileFinished, this,
                [this, t = take.get()]() { finish_take(t); }, Qt::QueuedConnection);
        newClips.append(take->clip());
        started.push_back(std::move(take));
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
    std::unique_ptr<QUndoCommand> step = m_services.addTakesStep(newClips);
    step->redo();
    m_sessionSteps.push_back(std::move(step));
    m_sessionTakes.append(newClips);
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
// their files (finish_detached_takes(), after the transaction was applied),
// and finish_take() follows for each
void TRecordingSession::end_takes()
{
    const quint64 detach = detach_running_takes();
    if (detach != 0) {
        post_detached(detach);
    }
}

quint64 TRecordingSession::detach_running_takes()
{
    TRtTransaction transaction;
    quint64 detach = 0;
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        // A take ended before (a stop right after a seek) is left alone
        if (!take->is_ended()) {
            if (detach == 0) {
                detach = ++m_detaches;
            }
            m_services.stopTake(take->track(), transaction);
            take->set_ended(detach);
        }
    }
    return detach;
}

// The session outlives the audio thread's use of the project: it goes with
// its sheet, after the project left the audio device
// (TProject::disconnect_from_audio_device())
void TRecordingSession::post_detached(quint64 detach)
{
    Q_ASSERT_X(!TRtTransaction::is_open(), "TRecordingSession::post_detached",
               "an event posted inside an open transaction overtakes its batch");
    tsmp().post_rt_task([]() T_REALTIME_SAFE {}, [this, detach]() { emit takesDetached(detach); });
}

// The same guarantee as post_detached()
void TRecordingSession::post_released(quint64 release)
{
    Q_ASSERT_X(!TRtTransaction::is_open(), "TRecordingSession::post_released",
               "an event posted inside an open transaction overtakes its batch");
    tsmp().post_rt_task([]() T_REALTIME_SAFE {}, [this, release]() { emit takesReleased(release); });
}

// After the audio thread applied the detach: it no longer calls the
// recorders of the takes it ended, or of earlier ones
void TRecordingSession::finish_detached_takes(quint64 detach)
{
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        if (take->is_ended() && take->ended_in() <= detach && !take->recorder()->is_finishing()) {
            take->finish_file(*m_services.writeScheduler);
        }
    }
}

// After the audio thread applied the transaction that let go of the
// recorders of these takes
void TRecordingSession::delete_released_takes(quint64 release)
{
    std::erase_if(m_finished, [release](const FinishedTake& finished) { return finished.release <= release; });
}

bool TRecordingSession::has_take_on(const TAudioTrack* track) const
{
    return std::any_of(m_running.begin(), m_running.end(),
                       [track](const std::unique_ptr<TAudioTake>& take) { return take->track() == track; });
}

// The writer wrote the take's file to its end (DiskIO, queued)
void TRecordingSession::finish_take(TAudioTake* finished)
{
    auto it = std::find_if(m_running.begin(), m_running.end(),
                           [finished](const std::unique_ptr<TAudioTake>& take) { return take.get() == finished; });
    if (it == m_running.end()) {
        // Not one of its takes (any more): nothing to finish. A debug build
        // stops here, a release build goes on without it
        TLOG_E("recording", "a file finished for a take that does not run");
        Q_ASSERT_X(false, "TRecordingSession::finish_take", "a take that does not run");
        return;
    }
    TAudioRecorder* recorder = finished->recorder();
    Q_ASSERT(recorder->is_finishing());
    TAudioClip* clip = finished->clip();

    // The writer completed level 0 of the take's peak file on DiskIO; the
    // levels above it follow in the read DiskIO's idle time. Asked for before
    // the clip's file waveform asks for its peak file: that one joins the
    // job and shows level 0 meanwhile.
    if (const std::shared_ptr<TPeakStream> peaks = recorder->peaks(); peaks && !peaks->write_failed()) {
        m_services.peakBuilds->post_process(peaks, m_services.readScheduler);
    }

    const bool empty = recorder->is_empty();
    if (!finished->open_file()) {
        if (empty) {
            TLOG_W("recording", "{}: no frames recorded", finished->name().toStdString());
        } else {
            TLOG_E("recording", "{}: the recorded file cannot be read", finished->name().toStdString());
        }
    } else {
        m_services.readScheduler->add_stream(finished->source(), m_services.ioGroup);
    }

    // The writer is done: out of the disk io, it goes with the recorder
    m_services.writeScheduler->remove_stream(finished->writer());

    // The take waits in m_finished until the audio thread applied the
    // transaction below, which lets go of its recorder, and the track's
    // detach before it; then it is deleted in the GUI thread
    // (delete_released_takes())
    const quint64 release = ++m_releases;
    m_finished.push_back(FinishedTake{release, std::move(*it)});
    m_running.erase(it);
    {
        TRtTransaction transaction;
        // Also when the file could not be opened: the clip lets go of its
        // recorder either way
        finished->take_written(transaction);
    }
    post_released(release);

    if (empty) {
        drop_empty_take(clip);
    }

    if (m_running.empty()) {
        m_services.ioGroup->set_recording(false);
        // The session is over: one undo step for all its takes
        push_session();
        // Every clip has its source and length now
        m_services.save();
    }

    // After the session's own handling (an empty take is out of its track)
    recorder->file_opened();

    // After the session's undo step: what waited for the take sees it
    emit takesChanged();
}

// A take that got no frames (stopped at once, or within the latency
// compensation): nothing to keep and nothing to ask. Out of its track and
// the session's takes; the removal joins the session's steps, so its undo
// and redo leave the take out as well. Its empty file goes at the next save.
void TRecordingSession::drop_empty_take(TAudioClip* clip)
{
    // Applied by the service: out of the track, then out of the resources
    // manager
    m_sessionSteps.push_back(m_services.dropEmptyTake(clip));
    m_sessionTakes.removeAll(clip);
}

void TRecordingSession::push_session()
{
    if (m_sessionTakes.isEmpty()) {
        // Nothing recorded (every take was empty): no undo step
        m_sessionSteps.clear();
        return;
    }
    const QString description = tr("Recording to %n Clip(s)", "", int(m_sessionTakes.size()));
    auto* command = new TRecordingCommand(m_services.discardTakes, std::move(m_sessionSteps), m_sessionTakes, description);
    m_sessionSteps.clear();
    m_sessionTakes.clear();
    if (QUndoStack* undoStack = m_services.historyStack()) {
        // Its first redo does nothing: the takes are in their tracks
        undoStack->push(command);
    } else {
        delete command;   // applied: the takes stay
    }
}

bool TRecordingSession::discard_last()
{
    QUndoStack* undoStack = m_services.historyStack();
    if (!undoStack || !m_running.empty()) {
        return false;
    }
    TRecordingCommand* last = TRecordingCommand::last_discardable(*undoStack);
    if (!last) {
        return false;
    }
    // It makes itself obsolete in this undo, so the stack deletes it;
    // deleted undone, it discards its takes
    last->discard_on_undo();
    undoStack->undo();
    return true;
}

void TRecordingSession::discard_undone()
{
    QUndoStack* undoStack = m_services.historyStack();
    if (!undoStack) {
        return;
    }
    QList<TAudioClip*> takes;
    for (int i = undoStack->index(); i < undoStack->count(); ++i) {
        if (auto* session = dynamic_cast<const TRecordingCommand*>(undoStack->command(i))) {
            takes.append(session->takes());
            const_cast<TRecordingCommand*>(session)->set_handled();
        }
    }
    if (!takes.isEmpty()) {
        m_services.discardTakes(takes);
    }
}

// A project closed while takes still finish their files: each file gets
// what was written and its header now (the writer's destructor closes it,
// with its recorder). The project is off the audio device by now
// (TProject::set_project_closed() waits for it), so nothing writes.
void TRecordingSession::close()
{
    for (const std::unique_ptr<TAudioTake>& take : m_running) {
        m_services.writeScheduler->remove_stream(take->writer());
    }
    m_running.clear();
    m_finished.clear();
}
