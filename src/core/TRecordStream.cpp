// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TRecordStream.h"

#include "TAudioWriter.h"
#include "TLockedMemoryPool.h"
#include "TLog.h"
#include "TRecordingLatency.h"
#include "TThreadRole.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <utility>

namespace {
constexpr nframes_t SegmentFrames = TRandomAccessBuffer::SegmentFrames;
constexpr frame_position_t NoFrame = -1;

frame_position_t at_segment(segment_position_t segment)
{
    return frame_position_t(segment) * frame_position_t(SegmentFrames);
}
}

TRecordStream::TRecordStream(TStreamDescription description, TAudioEncodeSettings settings, std::uint32_t inputRate,
                             frame_position_t latencyDropFrames, TLockedMemoryPool& pool, TStreamWake wake)
    : m_description(std::move(description))
    , m_settings(std::move(settings))
    , m_inputRate(inputRate)
    , m_latencyDropFrames(latencyDropFrames)
    , m_pool(pool)
    , m_wake(wake)
    , m_dropRemaining(latencyDropFrames)
{
    assert(m_description.channels > 0 && m_settings.channelCount == m_description.channels);
    assert(m_settings.sampleRate == m_description.fileSampleRate);
    assert(m_inputRate > 0 && m_latencyDropFrames >= 0 && m_wake.ring);
}

TRecordStream::~TRecordStream()
{
    assert(!m_rab && !m_writer && "a record stream is destroyed only with no RAB and no open file");
}

// The audio thread

void TRecordStream::rt_write(const audio_sample_t* const* channels, nframes_t frameCount) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(m_rab && "a write before io opened the stream, or after its stop");
    const frame_position_t start = m_writePosition.my_value();
    const frame_position_t pastLast = start + frame_position_t(frameCount);
    frame_position_t frame = start;
    std::uint64_t dropped = 0;
    frame_position_t firstDropped = NoFrame;
    while (frame < pastLast) {
        const segment_position_t segment = TRandomAccessBuffer::segment_of(frame);
        const auto offset = nframes_t(frame - at_segment(segment));
        const auto length = nframes_t(std::min<frame_position_t>(SegmentFrames - offset, pastLast - frame));
        if (m_filling != segment) {
            // Every fill ends at its segment's end, so none is going on here
            assert(!m_filling && "a fill left going on across a segment edge");
            if (!rt_slot_for(segment)) {
                // No free slot: io did not keep up. The frames are dropped
                // here and read as missing on io's side; the file gets zeros
                // at their own position
                firstDropped = dropped == 0 ? frame : firstDropped;
                dropped += length;
                frame += length;
                continue;
            }
            // Resumed inside a segment after a drop: the frames before the
            // offset are zeros, missing
            m_rab->begin_fill(segment, offset);
            m_filling = segment;
        }
        const auto at = nframes_t(frame - start);
        for (std::uint32_t channel = 0; channel < m_description.channels; ++channel) {
            std::memcpy(m_rab->fill_samples(segment, channel) + offset, channels[channel] + at, length * sizeof(audio_sample_t));
        }
        frame += length;
        if (offset + length == SegmentFrames) {
            m_rab->end_fill(segment);
            m_filling.reset();
            // A whole segment to write: io's turn. Ring's type is real-time
            // safe: the compiler checked the function given
            m_wake.ring(m_wake.context);
        }
    }
    rt_count_drops(firstDropped, dropped);
    m_writePosition.publish(pastLast);
}

bool TRecordStream::rt_slot_for(segment_position_t segment) T_REALTIME_SAFE
{
    // Nothing below this segment comes any more (it was ended, or dropped):
    // the progress moves to it, so the RAB's next segment to fill is this
    // one when it has a free slot
    m_rab->skip_to(segment);
    return m_rab->next_segment_to_fill() == segment;
}

bool TRecordStream::rt_can_fill(nframes_t frameCount) T_REALTIME_SAFE
{
    T_ASSERT_THREAD_ROLE(TThreadRole::RT);
    assert(m_rab && "a question before io opened the stream, or after its stop");
    (void)frameCount;
    // The segment of the next frame, by the same rule as rt_write() (the
    // plan §3). A cycle that crosses a segment edge needs the next
    // segment's slot as well, which the RAB does not answer: T34's
    const segment_position_t next = TRandomAccessBuffer::segment_of(m_writePosition.my_value());
    return m_filling == next || rt_slot_for(next);
}

void TRecordStream::rt_count_drops(frame_position_t frame, std::uint64_t dropped) T_REALTIME_SAFE
{
    m_droppedFrames.add(dropped);
    const bool failed = dropped > 0;
    if (failed && !m_inFailureRun) {
        // One line per run: the counter carries the amount, the log when it began
        TLOG_RT_W("recording", "record stream: io did not keep up, frames dropped from frame {} on ({} in this cycle)", frame,
                  dropped);
    }
    m_inFailureRun = failed;
}

// io

TStreamTransferResult TRecordStream::io_open()
{
    T_ASSERT_THREAD_ROLE(TThreadRole::IO);
    assert(!m_opened && "the stream is opened once");
    m_opened = true;
    // The memory first: a pool without memory then leaves no file behind
    m_rab = TRandomAccessBuffer::make(m_pool, m_description.channels, SegmentsAhead, 0,
                                      {.filler = TThreadRole::RT, .reader = TThreadRole::IO});
    if (!m_rab) {
        // The pool logs it; the track is refused as for a failed open
        return {.outcome = TStreamTransferResult::Outcome::NoMemory};
    }
    auto opened = TAudioWriter::open(m_settings, m_description.fileName, m_inputRate);
    if (!opened) {
        TLOG_E("recording", "{}: the file cannot be opened: {}", m_description.fileName.toStdString(),
               opened.error().detail.toStdString());
        m_rab.reset();
        return {.outcome = TStreamTransferResult::Outcome::StartFailed};
    }
    m_writer = std::move(*opened);
    // The audio thread fills from the attach on, which comes after io's
    // reply to the add: the reply orders this before its first write
    m_rab->start_at(0);
    m_readBuffer.check_capacity(SegmentFrames, m_description.channels);
    m_destination.resize(m_description.channels);
    for (std::uint32_t channel = 0; channel < m_description.channels; ++channel) {
        m_destination[channel] = m_readBuffer.get_channel_buffer(channel).data(0, SegmentFrames);
    }
    return {.outcome = TStreamTransferResult::Outcome::Started};
}

TStreamTransferResult TRecordStream::io_flush(std::uint32_t maxSegments)
{
    T_ASSERT_THREAD_ROLE(TThreadRole::IO);
    assert(m_rab && m_writer && "a flush of a stream io did not open");
    TStreamTransferResult result;
    write_out(TRandomAccessBuffer::NoEnd, maxSegments, result);
    result.outcome = result.frames > 0 ? TStreamTransferResult::Outcome::Written : TStreamTransferResult::Outcome::Nothing;
    result.moreDue = m_rab->has_frames(m_flushFrame, SegmentFrames);
    return result;
}

TStreamTransferResult TRecordStream::io_stop()
{
    T_ASSERT_THREAD_ROLE(TThreadRole::IO);
    assert(m_rab && m_writer && "a stop of a stream io did not open: a broken route");
    // After the stop's forward: the audio thread wrote its last position
    // and acts no more. end_at() takes the filler's permit back and ends
    // the half segment
    const frame_position_t end = m_writePosition.observe();
    m_rab->end_at(end);
    TStreamTransferResult result;
    write_out(end, FillToFull, result);
    if (const TAudioFileStatus closed = m_writer->close(); !closed) {
        TLOG_E("recording", "{}: closing the file failed: {}", m_description.fileName.toStdString(), closed.error().detail.toStdString());
        m_writeFailed.publish(true);
        result.writeFailed = true;
    }
    // One gap, two counts: the audio thread's drop and io's missing read of
    // the same frames. Equal by the design (the plan §3.2): a difference is
    // a bug
    assert(m_droppedFrames.observe() == m_missingFrames.my_value() && "dropped and missing frames differ");
    m_rab.reset();
    m_writer.reset();
    result.outcome = TStreamTransferResult::Outcome::Released;
    return result;
}

TStreamTransferResult TRecordStream::io_remove()
{
    T_ASSERT_THREAD_ROLE(TThreadRole::IO);
    // Never attached: the audio thread never had the RAB, so it wrote nothing
    assert(m_writePosition.observe() == 0 && "a removal of a stream the audio thread wrote: a stop, not a removal");
    TStreamTransferResult result{.outcome = TStreamTransferResult::Outcome::Released};
    if (m_writer) {
        // The rollback of a start that could not happen (Remon, 2026-11-30):
        // the writer that made the file removes it, and the caller hears it
        if (const TAudioFileStatus discarded = m_writer->discard(); discarded) {
            result.fileRemoved = true;
        } else {
            TLOG_W("recording", "{}: the file of a take that never started stays: {}", m_description.fileName.toStdString(),
                   discarded.error().detail.toStdString());
            result.removeFailed = true;
        }
    }
    m_rab.reset();
    m_writer.reset();
    return result;
}

void TRecordStream::write_out(frame_position_t endFrame, std::uint32_t maxSegments, TStreamTransferResult& result)
{
    const std::uint32_t channels = m_description.channels;
    audio_sample_t* const* destination = m_destination.data();
    for (std::uint32_t done = 0; done < maxSegments; ++done) {
        nframes_t count = SegmentFrames;
        if (endFrame == TRandomAccessBuffer::NoEnd) {
            // A flush: only segments the audio thread ended whole
            if (!m_rab->has_frames(m_flushFrame, SegmentFrames)) {
                break;
            }
        } else {
            // The stop: up to the end, its last segment in part
            if (m_flushFrame >= endFrame) {
                break;
            }
            count = nframes_t(std::min<frame_position_t>(SegmentFrames, endFrame - m_flushFrame));
        }
        const TRandomAccessBuffer::ReadResult read = m_rab->read(m_flushFrame, count, destination);
        // Every segment below the progress is final, and none lies below the
        // read segment: nothing reads late, nothing needs a start
        assert(read.outcome == TRandomAccessBuffer::Outcome::Complete && "a write-out of a segment still to come");
        m_missingFrames.add(read.missingFrames);
        m_flushFrame += count;
        // The latency drop: the first frames of the take, discarded once,
        // before the frames go anywhere
        qint64 remaining = m_dropRemaining;
        const auto drop = nframes_t(TRecordingLatency::frames_to_drop(remaining, count));
        m_dropRemaining = remaining;
        const nframes_t keep = count - drop;
        if (keep == 0) {
            continue;
        }
        if (drop > 0) {
            for (std::uint32_t channel = 0; channel < channels; ++channel) {
                std::memmove(destination[channel], destination[channel] + drop, keep * sizeof(audio_sample_t));
            }
        }
        // After a failed write the file takes no more, but the RAB is still
        // emptied, so the dropped count stays equal to the missing count
        if (m_writeFailed.my_value()) {
            continue;
        }
        const TAudioFileResult written = m_writer->write(m_readBuffer, keep);
        if (written.error) {
            TLOG_E("recording", "{}: writing failed: {}", m_description.fileName.toStdString(), written.error->detail.toStdString());
            m_writeFailed.publish(true);
            result.writeFailed = true;
            continue;
        }
        m_writtenFrames.add(keep);
        result.frames += keep;
    }
}

frame_position_t TRecordStream::live_length() const
{
    return frame_position_t(TRecordingLatency::visible_frames(m_writePosition.observe(), m_latencyDropFrames));
}
