// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TAudioTake.h"
#include "TRecordingSettings.h"
#include "TTimeRef.h"

#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class QUndoCommand;
class QUndoStack;
class TAudioClip;
class TAudioRecorder;
class TAudioTrack;
class TIOGroup;
class TIOScheduler;
class TPeakBuildService;
class TRtTransaction;

// TRecordingServices
//
// What it is for: what a recording session uses of its song and project,
// given by its creator (TSheet). Real objects where they can be made in a
// headless test today; functions for the track, the clips, the undo steps
// and the resources manager, which cannot (T140). When T140 is done, those
// functions give way to the objects (doc/decisions.md, 2026-11-14).
struct TRecordingServices
{
    // The song's read scheduler and the application's write scheduler
    TIOScheduler*      readScheduler{nullptr};
    TIOScheduler*      writeScheduler{nullptr};
    // The song in the read scheduler: no idle work while it records
    TIOGroup*          ioGroup{nullptr};
    // The project's peak builds: a recording's levels above level 0
    TPeakBuildService* peakBuilds{nullptr};
    // The song's undo stack when the session ends; none: the takes stay
    std::function<QUndoStack*()> historyStack;

    // The track's part of a take: whether it records (armed, an input bus),
    // its next take's names and the bus, into target. Failure::None, or
    // NotArmed or NoInputBus; the session tells the user. Then the recorder
    // into and out of the track's call graph
    std::function<TAudioTake::Failure(TAudioTrack* track, TTakeTarget& target)> prepareTake;
    std::function<void(TAudioTrack* track, TAudioRecorder* recorder, TRtTransaction& transaction)> startTake;
    std::function<void(TAudioTrack* track, TRtTransaction& transaction)> stopTake;

    // The session's undo steps: the takes into their tracks (not applied
    // yet); an empty take out of its track and out of the resources manager
    // (applied)
    std::function<std::unique_ptr<QUndoCommand>(const QList<TAudioClip*>& clips)> addTakesStep;
    std::function<std::unique_ptr<QUndoCommand>(TAudioClip* clip)> dropEmptyTake;
    // Takes that can never come back, queued to the resources manager
    std::function<void(const QList<TAudioClip*>& takes)> discardTakes;
    // The autosave at the session's end
    std::function<void()> save;
    // A message to the user
    std::function<void(const QString& message)> inform;

    // Given to each take (TAudioTake.h)
    TTakeClipCreator clipCreator;
};

// TRecordingSession
//
// What it is for: one song's recordings, from the start of recording until
// its last take's file is written (doc/design/recording-session.md,
// doc/design/recording-session-work-order.md). It coordinates the takes:
// every armed track's take starts in the same cycle, the session is one
// undo step, the disk records meanwhile.
//
// What is in it: the takes that record or finish (TAudioTake, owned), the
// finished ones until the audio thread let go of them, the session's takes
// and steps for its undo step, the settings of the running recording.
//
// Who calls it: TSheet, its owner, on the GUI thread; the writers'
// fileFinished comes queued from the DiskIO thread. The audio thread only
// calls the recorders, through the tracks' call graphs.
class TRecordingSession : public QObject
{
    Q_OBJECT

public:
    explicit TRecordingSession(TRecordingServices services, QObject* parent = nullptr);
    ~TRecordingSession() override;

    // A recording starts: a take on every armed track, in one transaction.
    // context: where the files go, their rate, the device's facts now, the
    // user's settings, the location. The settings are kept for the
    // recording's later takes (a seek). Returns how many takes started
    int start(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context);
    // A seek during the recording: the running takes end, new ones start at
    // context's location, all in one transaction, with the settings the
    // recording started with. Returns how many started
    int split(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context);
    // The transport stopped: the takes leave their tracks, their writers
    // complete the files
    void end_takes();

    // A take records or finishes its file
    bool has_takes() const { return !m_running.empty(); }
    // track has a take that records or finishes its file
    bool has_take_on(const TAudioTrack* track) const;

    // The project closes while takes finish: their files get what was
    // written (the writers close them). From the owner's destructor, before
    // the undo stack goes
    void close();

    // The last undo step, if it is a recording session: undone and dropped,
    // its takes discarded. False when the last step is something else or a
    // take still finishes (the owner checks record mode first)
    bool discard_last();
    // The recording sessions that are undone: discarded
    void discard_undone();

signals:
    // A take started or its file was written: has_takes() and has_take_on()
    // may answer otherwise now. Not from close(): the project closes, its
    // sheet goes
    void takesChanged();
    // From the message queue worker, through an event posted after a
    // transaction closed (TRtTransaction.h: never inside one), so it comes
    // after that transaction's batch: the detach number detach, or the
    // take written with release number release, was applied by the audio
    // thread. Connected queued to the session's own slots in the GUI thread
    void takesDetached(quint64 detach);
    void takesReleased(quint64 release);

private:
    int start_takes(const QList<TAudioTrack*>& armedTracks, const TTakeContext& context);
    // The running takes not ended before leave their tracks, in a
    // transaction (it joins an open one); their detach number, 0 when none
    // ran
    quint64 detach_running_takes();
    // After the transaction that carries it closed: an event whose worker
    // callback only emits takesDetached() or takesReleased()
    void post_detached(quint64 detach);
    void post_released(quint64 release);
    // GUI thread, queued: the detach detach was applied, the files of the
    // takes it ended finish; the takes released up to release go
    void finish_detached_takes(quint64 detach);
    void delete_released_takes(quint64 release);
    // Why target's track does not record, to the user (not for NotArmed)
    void tell_failure(const TTakeTarget& target, TAudioTake::Failure failure);
    void finish_take(TAudioTake* take);
    void drop_empty_take(TAudioClip* clip);
    void push_session();

    TRecordingServices                       m_services;
    TRecordingSettings                       m_settings;
    // Recording or finishing their files
    std::vector<std::unique_ptr<TAudioTake>> m_running;
    // Written, until the audio thread applied the transaction that let go of
    // the recorder (one owner throughout), with its release number
    struct FinishedTake
    {
        quint64                     release;
        std::unique_ptr<TAudioTake> take;
    };
    std::vector<FinishedTake> m_finished;
    // The numbers of the detaches and releases posted so far
    quint64 m_detaches{0};
    quint64 m_releases{0};
    // The session's takes and the steps that put them in their tracks
    QList<TAudioClip*>                        m_sessionTakes;
    std::vector<std::unique_ptr<QUndoCommand>> m_sessionSteps;
};
