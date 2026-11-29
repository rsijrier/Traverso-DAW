/*
Copyright (C) 2006-2026 Remon Sijrier

This file is part of Traverso

Traverso is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA.
*/

#pragma once

#include "TCrossThreadUnresolved.h"
#include "TBufferedAudioStream.h"

#include <atomic>
#include <memory>
#include <vector>
#include "TProcessContext.h"

class TExportSpecification;
class TPeakStream;
class TAudioWriter;
class AudioBus;
class TAudioBuffer;

class TBufferedAudioStreamWriter : public TBufferedAudioStream
{
    Q_OBJECT

public :
    TBufferedAudioStreamWriter(const QString& exportDir, const QString &exportFileName);
    ~TBufferedAudioStreamWriter();

    // Audio thread. Precondition (an assert): the input has not ended (no
    // step carried the end of input yet)
    nframes_t ringbuffer_write(TProcessContext &context) T_REALTIME_SAFE;
    int rb_file_write(TQueueBufferSlot* slot, TAudioBuffer& fileIOBuffer);

    TBufferedAudioStreamStatus& get_buffer_status() final;
    // The peaks of this recording, streamed to its peak file as level 0
    std::shared_ptr<TPeakStream> get_peaks() const { return m_peaks; }

    // The file a recording, an import or a merge writes into (not an export
    // of the project: TExportSpecification::prepare_export()); -1 when it
    // cannot be opened
    // inputRate: the rate the written frames come in at (the device's for a
    // recording); the file is written at the specification's rate
    int prepare_file(TExportSpecification* specification, uint inputRate);
    // All written: the file closed (the resampler's rest, the final header),
    // its peaks finished
    void finish_file();

    void set_process_peaks(bool process);
    // The owner's thread, before add_stream(): it records until its input
    // ends (its end set); its peaks are read while they are written
    void start_recording();
    // The frames in the file, after the dropped ones. Read it on the owner's
    // thread once the writer is in its end set's finished
    // (TIOResult::finished): its steps wrote it before
    qint64 written_frames() const { return m_writtenFrames; }
    // Before add_stream(): the first frames are not written
    // (latency compensation, TRecordingLatency)
    void set_frames_to_drop(qint64 frames) { m_framesToDrop = frames; }


private:
    std::unique_ptr<TAudioWriter>           m_audioWriter;
    std::shared_ptr<TPeakStream>                 m_peaks;
    std::vector<const float*>                       m_peakChannels;

    nframes_t       m_sampleRate;
    bool            m_processPeaks;
    // It records: set before add_stream() (start_recording()), cleared by
    // its first step that carries the end of input (StepInfo::endOfInput,
    // its end set: TIOScheduler::end_inputs()). Only its steps act on it;
    // the audio thread reads it for the precondition of ringbuffer_write().
    // An atomic: the writer's own state, later its state machine (writing,
    // finishing, closed)
    // T223: two writers (the GUI, io's step); the legacy writer goes in the switch
    TCrossThreadUnresolved<bool> m_isRecording{false};
    // Set by its step at the first failed write; its steps report it
    // (Progress::writeFailed), the scheduler tells the owner once. After it
    // the writer writes nothing more to the file but still empties its
    // ring, so the recorder goes on until its take is ended
    bool            m_writeFailed{false};
    // A recording: its peaks are read while they are written, and
    // post-processed in DiskIO's idle time (an import does it at once)
    bool            m_peaksAreRead{false};
    bool            m_fileFinished{false};
    qint64          m_framesToDrop{0};   // the writer's steps once it is added
    qint64          m_writtenFrames{0};

    TQueueBufferSlot* dequeue_from_free_queue(TProcessContext &context) T_REALTIME_SAFE;

    void process_realtime_buffers(TAudioBuffer &fileIOBuffer) final;
    // The end of input when the step carries it, then the base's step, and
    // finished once the file is finished
    Progress step(const StepInfo& info) final;
    void rb_seek_to_transport_location(TAudioBuffer&, const TTimeRef &/*transportLocation*/) final {}
    void set_output_rate_and_resampler(int /*outputRate*/, const Resampler& /*resampler*/) final {}
    // Something to write (it is recorded audio: as soon as it is there); the
    // last step, after the input ended, the scheduler makes due itself
    TIOStream::State disk_state(const TTimeRef& transportLocation) final;
};
