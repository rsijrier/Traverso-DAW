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
class TPeakStream;
struct TRecordingDevice;
struct TRecordingSettings;

/**
 * @brief Records one take: the input of a track into a file
 * (doc/design/audio-recorder.md).
 *
 * The recording session owns it; its track's process() calls it in the
 * audio thread while the transport rolls (TAudioTrack::attach_recorder()). The
 * session detaches it at the stop, finishes its file when the transport
 * stopped, and at the writer's fileFinished() takes the writer out of the disk
 * io; the writer goes with the recorder. Once the take's clip reads the file,
 * the session calls
 * file_opened() and deletes the recorder after the audio thread applied the
 * transactions that let go of it (doc/design/audio-recorder.md, section 5).
 */
class TAudioRecorder : public QObject
{
    Q_OBJECT

public:
    // GUI thread. The writer is prepared for a file of fileName in dir at
    // fileRate, its first frames dropped for the latency compensation
    // (TRecordingLatency; none for a software input). inputBus: the track's
    // input at the start of the take, recorded for the whole take; it lives
    // as long as its project. nullptr when the file cannot be written.
    static std::unique_ptr<TAudioRecorder> create(const QString& dir, const QString& fileName, AudioBus* inputBus,
                                                  uint fileRate, const TRecordingSettings& settings,
                                                  const TRecordingDevice& device, bool hardwareInput);
    // GUI thread, once the writer is out of the disk io
    ~TAudioRecorder() override;

    // Audio thread, one of its track's process callbacks
    // (TAudioTrack::build_process_callbacks()): the frames of this cycle of
    // its input bus into the writer. Returns 0: it adds nothing to the
    // track's process bus
    int process(TProcessContext& context) T_REALTIME_SAFE;

    // GUI thread, once the audio thread no longer calls process(): the writer
    // writes what it has and then emits fileFinished()
    void finish_file();

    // GUI thread: the recorder's writer, and what it knows
    TBufferedAudioStreamWriter* writer() const { return m_writer.get(); }
    std::shared_ptr<TPeakStream> peaks() const;
    QString file_name() const;
    // The take's length while it records: what was captured past the
    // latency compensation, in the device's rate
    TTimeRef captured_length() const;
    // finish_file() was called: the writer completes the file
    bool is_finishing() const { return m_finishing; }
    // GUI thread: the take's clip reads the file; emits finished()
    void file_opened();
    // After fileFinished(): no frames in the file (stopped at once, or within
    // the latency compensation)
    bool is_empty() const;

private:
    TAudioRecorder(std::unique_ptr<TBufferedAudioStreamWriter> writer, AudioBus* inputBus, qint64 compensation, uint rate);

    // Traverso is built for 32-bit ARM too
    static_assert(std::atomic<qint64>::is_always_lock_free, "written in the audio thread");

    // In the disk io from the session's add until its remove at fileFinished()
    // (or at project close); deleted with the recorder
    const std::unique_ptr<TBufferedAudioStreamWriter> m_writer;
    AudioBus* const             m_inputBus;
    // Audio thread the only writer, the GUI thread reads it
    std::atomic<qint64>         m_captured{0};
    const qint64                m_compensation;
    const uint                  m_rate;
    bool                        m_finishing{false};

signals:
    // The take is done: its clip reads the file (file_opened())
    void finished();
};
