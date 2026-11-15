// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TProcessContext.h"
#include "TRealTime.h"
#include "TRecordingLatency.h"
#include "TTimeRef.h"
#include "TTypes.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class AudioBus;
class TBufferedAudioStreamWriter;
class TIOScheduler;
class TPeakStream;
struct TRecordingDevice;
struct TRecordingSettings;

// TAudioRecorder
//
// What it is for: recording one take, the input of one track into one file
// (doc/design/audio-recorder.md).
//
// Where it comes from:
//   - A take (TAudioTake) makes it when the take starts (create()) and owns
//     it; the recording session (TRecordingSession) owns the takes. Export
//     can use it without a take: one bus into one file.
//   - The track calls it in the audio thread, as part of its call graph,
//     while it is attached (TAudioTrack::start_take()).
//
// Its life, in order (section 5 of the design):
//   1. At the stop the session detaches it from the track.
//   2. Once the transport stopped, finish_file(): the writer writes what it
//      has, then emits fileFinished().
//   3. At fileFinished() the session takes the writer out of the disk I/O.
//   4. Once the take's clip reads the file, file_opened(): emits finished().
//   5. The session deletes its take, and with it the recorder and its
//      writer, after the audio thread applied the transactions that let go
//      of it: an event posted after that transaction closed comes back
//      after it (TRecordingSession::takesReleased()).
class TAudioRecorder : public QObject
{
    Q_OBJECT

public:
    // GUI thread. A recorder with its writer ready for the file fileName in
    // dir, at fileRate.
    //   - The writer drops the first frames, for the latency compensation
    //     (TRecordingLatency; none for a software input).
    //   - inputBus: the track's input when the take starts, recorded for the
    //     whole take (an input change during the take does not reach it). It
    //     lives as long as its project.
    // Returns nullptr when the file cannot be written.
    static std::unique_ptr<TAudioRecorder> create(const QString& dir, const QString& fileName, AudioBus* inputBus,
                                                  uint fileRate, const TRecordingSettings& settings,
                                                  const TRecordingDevice& device, bool hardwareInput);
    // GUI thread, once the writer is out of the disk I/O (step 5 above)
    ~TAudioRecorder() override;

    // Audio thread, a callback in its track's call graph
    // (TAudioTrack::build_process_callbacks()): this cycle's frames of its
    // input bus into the writer's ring buffer. Returns 0: it adds nothing to
    // the track's process bus, so it does not count as sound
    int process(TProcessContext& context) T_REALTIME_SAFE;

    // GUI thread, once the audio thread no longer calls process() (step 2):
    // the writer's input ends through the scheduler it is in
    // (TIOScheduler::end_input(), so only DiskIO's side changes the writer);
    // it writes what it has, then emits fileFinished()
    void finish_file(TIOScheduler& writeScheduler);

    // GUI thread, all of the rest.
    // Its writer, the peaks the writer builds while it writes, its file name
    TBufferedAudioStreamWriter* writer() const { return m_writer.get(); }
    std::shared_ptr<TPeakStream> peaks() const;
    QString file_name() const;
    // How long the take is so far, in the device's rate: what was captured,
    // minus the frames the latency compensation drops at the start. What the
    // take's clip shows as its length while it records
    TTimeRef captured_length() const;
    // finish_file() was called: the writer is completing the file
    bool is_finishing() const { return m_finishing; }
    // The take's clip reads the file now (step 4): emits finished()
    void file_opened();
    // After fileFinished(): the file has no frames (the take stopped at once,
    // or within the latency compensation), so the session drops the take
    bool is_empty() const;

private:
    TAudioRecorder(std::unique_ptr<TBufferedAudioStreamWriter> writer, AudioBus* inputBus, qint64 compensation, uint rate);

    // Traverso is built for 32-bit ARM too
    static_assert(std::atomic<qint64>::is_always_lock_free, "written in the audio thread");

    // In the disk I/O from the session's add until its remove at
    // fileFinished() (or at the project's close); deleted with the recorder
    const std::unique_ptr<TBufferedAudioStreamWriter> m_writer;
    // The track's input at the start of the take (see create())
    AudioBus* const             m_inputBus;
    // Frames captured so far. The audio thread is its only writer; the GUI
    // thread reads it for captured_length()
    std::atomic<qint64>         m_captured{0};
    // Frames the writer drops at the start (the latency compensation)
    const qint64                m_compensation;
    // The device's rate, in which m_captured counts
    const uint                  m_rate;
    // GUI thread: finish_file() was called
    bool                        m_finishing{false};

signals:
    // The take is done: its clip reads the file (step 4, file_opened())
    void finished();
};
