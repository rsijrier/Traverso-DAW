// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TAudioRecorder.h"
#include "TIOScheduler.h"

#include "AudioBus.h"
#include "TBufferedAudioStreamWriter.h"
#include "TExportSpecification.h"
#include "TLog.h"
#include "TRecordingLatency.h"
#include "TRecordingSettings.h"

std::unique_ptr<TAudioRecorder> TAudioRecorder::create(const QString& dir, const QString& fileName, AudioBus* inputBus,
                                                       uint fileRate, const TRecordingSettings& settings,
                                                       const TRecordingDevice& device, bool hardwareInput)
{
    Q_ASSERT(inputBus && inputBus->get_channel_count() > 0);
    const uint channelCount = inputBus->get_channel_count();

    // What is played comes in the capture plus the playback latency after
    // the moment it belongs to: the writer drops that many frames first, so
    // the take lines up with what was heard (doc/design/recording-latency.md)
    const qint64 compensation = TRecordingLatency::compensation_frames(device.captureLatencyFrames, device.playbackLatencyFrames,
                                                                       settings.extraLatencyMilliseconds, device.rate, hardwareInput,
                                                                       settings.latencyCompensation);
    TLOG_I("recording", "{}: compensating {} frames of latency", fileName.toStdString(), compensation);

    // The file's format, through the one description a writer takes today
    // (TExportSpecification; T137 splits the file part from the export)
    TExportSpecification spec;
    spec.set_export_dir(dir);
    spec.set_file_format(settings.fileFormat);
    if (settings.fileFormat == TraversoDAW::FileFormat::WAVPACK) {
        spec.add_extra_format("quality", settings.wavpackCompression);
        spec.add_extra_format("skip_wvx", settings.wavpackSkipWvx);
    }
    spec.set_recording_state(TExportSpecification::RecordingState::RECORDING);
    spec.set_block_size(device.bufferSize);
    spec.set_channel_count(channelCount);
    spec.set_sample_rate(fileRate);
    spec.set_export_start_location(TTimeRef());
    spec.set_export_end_location(TTimeRef());
    spec.set_export_file_name(fileName);

    auto writer = std::make_unique<TBufferedAudioStreamWriter>(spec.get_export_dir(), spec.get_export_file_name());
    if (writer->prepare_file(&spec, device.rate) == -1) {
        TLOG_E("recording", "{}: preparing the file failed", fileName.toStdString());
        return nullptr;
    }
    // It builds the peaks while it writes, so the take shows its waveform as
    // it records
    writer->set_process_peaks(true);
    writer->start_recording();
    writer->set_frames_to_drop(compensation);

    return std::unique_ptr<TAudioRecorder>(new TAudioRecorder(std::move(writer), inputBus, compensation, device.rate));
}

TAudioRecorder::TAudioRecorder(std::unique_ptr<TBufferedAudioStreamWriter> writer, AudioBus* inputBus, qint64 compensation,
                               uint rate)
    : m_writer(std::move(writer))
    , m_inputBus(inputBus)
    , m_compensation(compensation)
    , m_rate(rate)
{
}

TAudioRecorder::~TAudioRecorder() = default;

int TAudioRecorder::process(TProcessContext& context) T_REALTIME_SAFE
{
    // The writer takes its frames from the context's write bus: this take's
    // input, not whatever the track's input is now
    context.set_ringbuffer_write_bus(m_inputBus);
    const nframes_t written = m_writer->ringbuffer_write(context);
    // Relaxed: only a count for the GUI's length; nothing is read through it
    m_captured.fetch_add(written, std::memory_order_relaxed);

    const nframes_t toWrite = context.get_nframes_to_process();
    // A full ring buffer (the disk could not keep up): those frames are lost,
    // which the session log says
    if (written != toWrite) {
        TLOG_RT_W("recording", "recording buffer: could only write {} of {} frames", written, toWrite);
    }
    return 0;
}

void TAudioRecorder::finish_file(TIOScheduler& writeScheduler)
{
    Q_ASSERT(!m_finishing);
    m_finishing = true;
    writeScheduler.end_input(m_writer.get());
}

std::shared_ptr<TPeakStream> TAudioRecorder::peaks() const
{
    return m_writer->get_peaks();
}

QString TAudioRecorder::file_name() const
{
    return m_writer->get_filename();
}

TTimeRef TAudioRecorder::captured_length() const
{
    const qint64 visible = TRecordingLatency::visible_frames(m_captured.load(std::memory_order_relaxed), m_compensation);
    return TTimeRef(uint64_t(visible), m_rate);
}

void TAudioRecorder::file_opened()
{
    Q_ASSERT(m_finishing);
    emit finished();
}

bool TAudioRecorder::is_empty() const
{
    Q_ASSERT(m_finishing);
    return m_writer->get_written_frames() == 0;
}
