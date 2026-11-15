// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QtGlobal>

#include "TAudioRecorder.h"
#include "TRecordingSettings.h"
#include "TTimeRef.h"

#include <QString>

#include <functional>
#include <memory>

class AudioBus;
class TAudioClip;
class TAudioTrack;
class TBufferedAudioStreamReader;
class TBufferedAudioStreamWriter;
class TIOScheduler;
class TRtTransaction;

// What a take records: its track, its names (TTakeName, from the track's
// take number), and the bus it records, which need not be the track's input
// (a bounce can give another bus)
struct TTakeTarget
{
    TAudioTrack* track{nullptr};
    // For the user's messages: which track does not record, and its input's
    // name (also when there is no such bus)
    QString      trackName;
    QString      inputName;
    QString      name;
    // Without its extension: the writer adds the format's
    QString      fileName;
    AudioBus*    bus{nullptr};
};

// What a take is given when it starts, the same for every take of one start
struct TTakeContext
{
    QString            sourcesDir;
    // The rate the file is written at
    uint               projectRate{0};
    TRecordingDevice   device;
    TRecordingSettings settings;
    // Where the take's clip starts on the timeline
    TTimeRef           location;
};

// TTakeClipCreator
//
// What it is for: the take's part that needs the resources manager, the
// clip and the track, which cannot be made in a headless test yet (T140).
// TSheet fills it in; a test gives stand-ins. When T140 is done, the take
// gets those objects instead (doc/decisions.md, 2026-11-14).
struct TTakeClipCreator
{
    // The take's source, registered with the resources manager; cannot fail
    std::function<TBufferedAudioStreamReader*(const QString& name, const QString& fileName, uint channelCount)> makeSource;
    // The take's clip on track at location; cannot fail
    std::function<TAudioClip*(TAudioTrack* track, const QString& name, const TTimeRef& location)> makeClip;
    // The clip becomes the take's (TAudioClip::become_take()), then gets its
    // source: in this order, the clip's waveform depends on the recorder
    std::function<void(TAudioClip* clip, const TAudioRecorder* recorder, TBufferedAudioStreamReader* source)> giveSource;
    // The written file opened by the take's source; false when it cannot be
    // read
    std::function<bool(TBufferedAudioStreamReader* source, const QString& fileName)> openFile;
    // The finished take plays: the clip lets go of its recorder and reads
    // its file through source, and its track's clip schedule takes it in
    std::function<void(TAudioClip* clip, TBufferedAudioStreamReader* source, TRtTransaction& transaction)> takeWritten;
};

// TAudioTake
//
// What it is for: one take on one track, from its start to its file being
// written (doc/design/recording-session-work-order.md).
//
// What is in it:
//   - its recorder, which it owns (and the recorder its writer);
//   - the track, the clip and the source, which it holds but does not own:
//     the resources manager owns the clip and the source;
//   - the clip creator it was made with.
//
// Its life, in order:
//   1. start(): check first, then create. Whether the bus has channels and
//      the file can be written is known before a source or clip exists, so
//      a take that cannot start leaves nothing behind.
//   2. The session puts its recorder in the track's call graph, and its
//      writer in the disk I/O.
//   3. The session takes the recorder out of the call graph (ended()), then
//      finish_file(), once the audio thread applied that and no longer calls
//      the recorder.
//   4. At the writer's fileFinished(): open_file(), then take_written() in
//      a transaction, also when the file could not be opened (the clip lets
//      go of its recorder either way).
//   5. Deleted, with its recorder, after the audio thread applied that
//      transaction.
//
// GUI thread, all of it; the recorder's process() runs in the audio thread.
// It never touches the clip, the source or the track itself: they are
// pointers it passes to the clip creator.
class TAudioTake
{
public:
    // Why a take does not start: the first two the track's (prepareTake,
    // TRecordingServices), the others the take's own
    enum class Failure
    {
        None,
        // The track is not armed
        NotArmed,
        // The track's input is not on the audio device
        NoInputBus,
        // The bus to record has no channels
        NoChannels,
        // The take's file cannot be created
        FileNotCreated,
    };

    // A take ready to record, or nullptr with the reason in failure
    static std::unique_ptr<TAudioTake> start(const TTakeTarget& target, const TTakeContext& context,
                                             const TTakeClipCreator& creator, Failure& failure);
    ~TAudioTake();

    TAudioRecorder* recorder() const { return m_recorder.get(); }
    TBufferedAudioStreamWriter* writer() const { return m_recorder->writer(); }
    TAudioTrack* track() const { return m_target.track; }
    TAudioClip* clip() const { return m_clip; }
    TBufferedAudioStreamReader* source() const { return m_source; }
    const QString& name() const { return m_target.name; }

    // Step 3: the recorder left the track's call graph in the session's
    // detach number detach; its file finishes once the audio thread applied
    // that (TRecordingSession::takesDetached())
    void set_ended(quint64 detach) { m_endedIn = detach; }
    bool is_ended() const { return m_endedIn != 0; }
    quint64 ended_in() const { return m_endedIn; }
    // Step 3: the writer's input ends through writeScheduler, it writes
    // what it has, then emits fileFinished()
    void finish_file(TIOScheduler& writeScheduler);
    // Step 4: the written file opened by the source; false when it cannot be
    // read
    bool open_file();
    // Step 4: the finished take into its track's clip schedule
    void take_written(TRtTransaction& transaction);

private:
    TAudioTake(const TTakeTarget& target, const TTakeClipCreator& creator, std::unique_ptr<TAudioRecorder> recorder,
               TBufferedAudioStreamReader* source, TAudioClip* clip);

    const TTakeTarget                     m_target;
    const TTakeClipCreator                m_creator;
    const std::unique_ptr<TAudioRecorder> m_recorder;
    TBufferedAudioStreamReader* const     m_source;
    TAudioClip* const                     m_clip;
    // The session's detach number, 0 while the recorder is in the call graph
    quint64                               m_endedIn{0};
};
