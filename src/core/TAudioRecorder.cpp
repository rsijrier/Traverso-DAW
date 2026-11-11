// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TAudioRecorder.h"

#include "TBufferedAudioStreamWriter.h"
#include "TExportSpecification.h"
#include "TLog.h"
#include "TRecordingLatency.h"
#include "TRecordingSettings.h"

std::unique_ptr<TAudioRecorder> TAudioRecorder::create(const QString& dir, const QString& fileName, uint channelCount, uint fileRate,
                                                       const TRecordingSettings& settings, const TRecordingDevice& device,
                                                       bool hardwareInput)
{
    Q_ASSERT(channelCount > 0);

    // What is played comes in the capture plus the playback latency after
    // the moment it belongs to: the writer drops that many frames first, so
    // the take lines up with what was heard (doc/design/recording-latency.md)
    const qint64 compensation = TRecordingLatency::compensation_frames(device.captureLatencyFrames, device.playbackLatencyFrames,
                                                                       settings.extraLatencyMilliseconds, device.rate, hardwareInput,
                                                                       settings.latencyCompensation);
    TLOG_I("recording", "{}: compensating {} frames of latency", fileName.toStdString(), compensation);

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
    writer->set_process_peaks(true);
    writer->set_recording(true);
    writer->set_frames_to_drop(compensation);

    return std::unique_ptr<TAudioRecorder>(new TAudioRecorder(std::move(writer), compensation, device.rate));
}

TAudioRecorder::TAudioRecorder(std::unique_ptr<TBufferedAudioStreamWriter> writer, qint64 compensation, uint rate)
    : m_writer(std::move(writer))
    , m_compensation(compensation)
    , m_rate(rate)
{
}

TAudioRecorder::~TAudioRecorder() = default;

void TAudioRecorder::process(TProcessContext& context) T_REALTIME_SAFE
{
    const nframes_t written = m_writer->ringbuffer_write(context);
    m_captured.fetch_add(written, std::memory_order_relaxed);

    const nframes_t toWrite = context.get_nframes_to_process();
    if (written != toWrite) {
        TLOG_RT_W("recording", "recording buffer: could only write {} of {} frames", written, toWrite);
    }
}

void TAudioRecorder::finish_file()
{
    Q_ASSERT(!m_finishing);
    m_writer->set_recording(false);
    m_finishing = true;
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
