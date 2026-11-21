/*
Copyright (C) 2005-2007 Remon Sijrier 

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


#include "TBufferedAudioStream.h"

#include <utility>
#include "TClock.h"
#include "TQueueBufferSlot.h"
#include "TIOPlanner.h"
#include "TLog.h"
#include "TAudioIOStats.h"




#include "Debugger.h"

// This constructor is called at file import or recording
TBufferedAudioStream::TBufferedAudioStream(QString  dir, const QString& name)
	: m_dir(std::move(dir))
	, m_name(name)
	, m_shortName(name)
	, m_wasRecording (false)
{
	PENTERCONS;
	m_fileName = m_dir + m_name;

    m_rtBufferSlotsQueue = nullptr;
    m_freeBufferSlotsQueue = nullptr;
    m_bufferstatus.set_sync_status(TBufferedAudioStreamStatus::SyncStatus::OUT_OF_SYNC);

}


// This constructor is called for existing (recorded/imported) audio sources
TBufferedAudioStream::TBufferedAudioStream()
	: m_dir("")
	, m_name("")
	, m_fileName("")
	, m_wasRecording(false)
{
    m_rtBufferSlotsQueue = nullptr;
    m_freeBufferSlotsQueue = nullptr;
    m_bufferstatus.set_sync_status(TBufferedAudioStreamStatus::SyncStatus::OUT_OF_SYNC);

}


TBufferedAudioStream::~TBufferedAudioStream()
{
	PENTERDES;
}

void TBufferedAudioStream::prepare_ring_buffers(nframes_t bufferSize)
{
    Q_ASSERT(m_outputRate > 0);

    uint slotcount = (m_outputRate / bufferSize);
    // Make sure we have enough slots to keep the buffer status logic intact
    if (slotcount < 5) {
        slotcount = 5;
    }

    // only re-create our buffers if slotcount and buffersize are different
    if (m_freeBufferSlotsQueue && m_rtBufferSlotsQueue && m_lastQueuedRTBufferSlot) {
        if (m_lastQueuedRTBufferSlot->get_buffer_size() == bufferSize &&
            m_slotcount == slotcount) {
            return;
        }
    }

    // The contract of the free. A stream's old rings are freed only here, and
    // for a reader only in its song's seek step (step(), info.sampleRateChanged:
    // the scheduler sets it only in a seek, TIOScheduler::step_info()); a
    // writer never gets here with rings, it has no seek. Nobody reads them
    // then because the song's one reader, the audio thread, reads no clip
    // while the song seeks: TSheet::process() returns before its clips while
    // is_seeking(), from the seek's request (TSheet::rt_inititate_seek(), on
    // the audio thread) until seek_finished() after seekFinished. The status
    // set below is no handshake: a reader that only looks at it can be inside
    // a read when the rings go. A second reader of a ring outside
    // TSheet::process() must keep the same rule, or it reads freed memory
    // (tests/streams/test_stream_rings.cpp, with its control mode)
    m_bufferstatus.set_sync_status(TBufferedAudioStreamStatus::QUEUE_ABOUT_TO_BE_DELETED);

    delete_queue_buffers();

    TQueueBufferSlot* slot = nullptr;
    m_slotcount = slotcount;

    m_rtBufferSlotsQueue = new moodycamel::BlockingReaderWriterCircularBuffer<TQueueBufferSlot*>(m_slotcount);
    m_freeBufferSlotsQueue = new moodycamel::BlockingReaderWriterCircularBuffer<TQueueBufferSlot*>(m_slotcount);


    m_bufferSlotDuration = TTimeRef(bufferSize, m_outputRate);
    m_bufferSlotFrames = bufferSize;

    for (size_t i=0; i<m_slotcount;++i) {
        slot = new TQueueBufferSlot(i, m_channelCount, bufferSize);
        bool queued = m_freeBufferSlotsQueue->try_enqueue(slot);
        Q_ASSERT(queued);
    }

    Q_ASSERT(slot);
    // We have to assign m_lastQueuedRTBufferSlot to an existing slot
    m_lastQueuedRTBufferSlot = slot;

    m_bufferstatus.set_sync_status(TBufferedAudioStreamStatus::SyncStatus::OUT_OF_SYNC);

    // printf("AudioSource::::prepare_ring_buffers: freeBufferSlotsQueue slot count %zu\n", m_freeBufferSlotsQueue->size_approx());
    // printf("AudioSource::::prepare_ring_buffers: rtBufferSlotsQueue slot count %zu\n", m_rtBufferSlotsQueue->size_approx());
}

// Where a seek step's time went, from the decoder's counters before and
// after it: the reads of the decoder's seek and of the refill after it,
// each by kind (page cache, medium, unclassified), the decoding (the calls' time
// without their reads, the decoder's own seek in it) and the rest
// (resampling, the ring), one line per stream (T71: is a slow seek the
// medium or the decoder, and were the bytes for the seek or for the refill)
struct TSeekReads
{
    double cachedKiB, cachedMs, mediumKiB, mediumMs, unclassifiedKiB, unclassifiedMs;
    uint64_t nanoseconds;
};

static TSeekReads seek_reads(const TReadsByOrigin& before, const TReadsByOrigin& after)
{
    const auto kibibytes = [](const TReadTotals& a, const TReadTotals& b) { return double(a.bytes - b.bytes) / 1024.0; };
    const auto milliseconds = [](const TReadTotals& a, const TReadTotals& b) { return double(a.nanoseconds - b.nanoseconds) / 1.0e6; };
    return TSeekReads{kibibytes(after.cached, before.cached), milliseconds(after.cached, before.cached),
                      kibibytes(after.medium, before.medium), milliseconds(after.medium, before.medium),
                      kibibytes(after.unclassified, before.unclassified), milliseconds(after.unclassified, before.unclassified),
                      after.read_nanoseconds() - before.read_nanoseconds()};
}

static void log_seek(const QString& name, const TAudioIOStats& before, const TAudioIOStats& after, uint64_t wallNanoseconds)
{
    const uint64_t callsNanoseconds = (after.seek.nanoseconds - before.seek.nanoseconds) + (after.stream.nanoseconds - before.stream.nanoseconds);
    // Nothing decoded (a stream out of its window): nothing to tell
    if (callsNanoseconds == 0) {
        return;
    }
    const TSeekReads seek = seek_reads(before.seek.reads, after.seek.reads);
    const TSeekReads fill = seek_reads(before.stream.reads, after.stream.reads);
    const uint64_t readsNanoseconds = seek.nanoseconds + fill.nanoseconds;
    const uint64_t decodeNanoseconds = callsNanoseconds > readsNanoseconds ? callsNanoseconds - readsNanoseconds : 0;
    const uint64_t restNanoseconds = wallNanoseconds > callsNanoseconds ? wallNanoseconds - callsNanoseconds : 0;
    // The decoder's seek without its reads: its share of decode
    const uint64_t seekCallNanoseconds = after.seek.nanoseconds - before.seek.nanoseconds;
    const uint64_t seekDecodeNanoseconds = seekCallNanoseconds > seek.nanoseconds ? seekCallNanoseconds - seek.nanoseconds : 0;
    // The numbers first: a log line is cut after 256 characters, so only a
    // long file name can be cut. c, m, u: cache, medium, unclassified (KiB, ms)
    TLOG_I("diskio", "seek {:.1f} ms: seek reads c{:.0f}K {:.1f} m{:.0f}K {:.1f} u{:.0f}K {:.1f}, fill reads c{:.0f}K {:.1f} m{:.0f}K {:.1f} u{:.0f}K {:.1f}, decode {:.1f} (in seek {:.1f}), rest {:.1f}: {}",
           double(wallNanoseconds) / 1.0e6,
           seek.cachedKiB, seek.cachedMs, seek.mediumKiB, seek.mediumMs, seek.unclassifiedKiB, seek.unclassifiedMs,
           fill.cachedKiB, fill.cachedMs, fill.mediumKiB, fill.mediumMs, fill.unclassifiedKiB, fill.unclassifiedMs,
           double(decodeNanoseconds) / 1.0e6, double(seekDecodeNanoseconds) / 1.0e6, double(restNanoseconds) / 1.0e6,
           name.toStdString());
}

TIOStream::Progress TBufferedAudioStream::step(const StepInfo& info)
{
    // One decode buffer per thread that steps (a worker of the scheduler's
    // pool)
    static thread_local TAudioBuffer fileIOBuffer;

    // A refill from before a seek that came while it waited for a thread: the
    // seek step comes next. A seek step is stale only when it is a new
    // stream's first seek and its song's seek came meanwhile (a song seeks
    // once at a time, and this stream's own seeks run in its steps): it still
    // makes the rings, stops reading where it sees it is stale, and the song's
    // seek step comes next (TIOScheduler::take_reports()).
    m_stepGeneration = info.generation;
    if (!info.seek && stale()) {
        return Progress{-1, false};
    }

    if (info.seek) {
        const TAudioIOStats* stats = decoder_stats();
        const TAudioIOStats before = stats ? *stats : TAudioIOStats{};
        const uint64_t start = TClock::now_nanoseconds();
        if (info.sampleRateChanged) {
            set_output_rate_and_resampler(int(info.outputRate), info.resampler);
            // A reader's rings are made here, in a seek step on the
            // scheduler side, and nowhere else. Two seeks come here: its first
            // (it has no rate yet; also when it comes back after a removal),
            // and its first after the output rate or the buffer size changed;
            // that one makes new rings only when the slot count or the slot
            // size changed (prepare_ring_buffers()). An add_streams() of a
            // stream the scheduler has gives it no seek, so no new rings. A
            // writer never comes here: it has no song, so no seek; its rings
            // are made in TIOScheduler::add_stream(). The place stays: once
            // the io scheduler's memory pool exists (T152), this seek takes
            // its rings from the pool instead of allocating them, and nothing
            // else changes
            prepare_ring_buffers(info.bufferSize);
        }
        // The status once the rings exist: a new stream's first seek, or one
        // that comes back after retire(), has just made them, and the
        // reader's status reads its free slots
        TBufferedAudioStreamStatus& status = get_buffer_status();
        rb_seek_to_transport_location(fileIOBuffer, info.seekLocation);
        // The seek fills part of the ring; the rest at once
        const int seekFill = status.get_fill_status();
        if (!status.out_of_sync() && seekFill <= TIOPlanner::IdleStartThreshold) {
            process_realtime_buffers(fileIOBuffer);
        }
        if (stats) {
            log_seek(get_name(), before, *stats, TClock::now_nanoseconds() - start);
        }
        // Out of its window is no failure: nothing to read there yet
        const int syncStatus = status.get_sync_status();
        if (syncStatus != TBufferedAudioStreamStatus::IN_SYNC && syncStatus != TBufferedAudioStreamStatus::OUT_OF_WINDOW) {
            TLOG_W("diskio", "{}: the seek did not get in sync ({}); the next step tries again",
                   get_name().toStdString(), status.get_readable_sync_status().toStdString());
        }
        return Progress{status.out_of_sync() ? -1 : seekFill, false};
    }

    // Out of sync: seek to where the transport is (a reader whose window the
    // transport entered); otherwise read or write all there is room for. A
    // refill comes only after the stream's first seek: its rings exist
    TBufferedAudioStreamStatus& status = get_buffer_status();
    if (status.out_of_sync()) {
        m_stepGeneration = next_generation();
        rb_seek_to_transport_location(fileIOBuffer, info.transportLocation);
    } else {
        process_realtime_buffers(fileIOBuffer);
    }
    return Progress{status.out_of_sync() ? -1 : status.get_fill_status(), false};
}

void TBufferedAudioStream::retire()
{
    m_bufferstatus.set_sync_status(TBufferedAudioStreamStatus::QUEUE_ABOUT_TO_BE_DELETED);
    delete_queue_buffers();
}

void TBufferedAudioStream::delete_queue_buffers()
{
    Q_ASSERT(m_bufferstatus.get_sync_status() == TBufferedAudioStreamStatus::QUEUE_ABOUT_TO_BE_DELETED);

    TQueueBufferSlot* slot;

    if (m_freeBufferSlotsQueue) {
        while(m_freeBufferSlotsQueue->try_dequeue(slot)) {
            delete slot;
            slot = nullptr;
        }
        Q_ASSERT(m_freeBufferSlotsQueue->size_approx() == 0);
        delete m_freeBufferSlotsQueue;
        m_freeBufferSlotsQueue = nullptr;
    }

    if (m_rtBufferSlotsQueue) {
        while (m_rtBufferSlotsQueue->try_dequeue(slot)) {
            delete slot;
            slot = nullptr;
        }
        Q_ASSERT(m_rtBufferSlotsQueue->size_approx() == 0);
        delete m_rtBufferSlotsQueue;
        m_rtBufferSlotsQueue = nullptr;
    }

    // It was one of the slots that just went; the next
    // prepare_ring_buffers() makes it again
    m_lastQueuedRTBufferSlot = nullptr;
}



void TBufferedAudioStream::set_name(const QString& name)
{
	m_name = name;
	m_shortName = m_name;
	m_fileName = m_dir + m_name;
}


void TBufferedAudioStream::set_dir(const QString& dir)
{
	m_dir = dir;
	m_fileName = m_dir + m_name;
}


uint TBufferedAudioStream::get_sample_rate( ) const
{
	return m_rate;
}

void TBufferedAudioStream::set_original_bit_depth( uint bitDepth )
{
	m_origBitDepth = bitDepth;
}

void TBufferedAudioStream::set_created_by_sheet(SongId song)
{
	m_originSong = song;
}

QString TBufferedAudioStream::get_filename( ) const
{
	return m_fileName;
}

QString TBufferedAudioStream::get_dir( ) const
{
	return m_dir;
}

QString TBufferedAudioStream::get_name( ) const
{
	return m_name;
}

uint TBufferedAudioStream::get_bit_depth( ) const
{
	return m_origBitDepth;
}

QString TBufferedAudioStream::get_short_name() const
{
	return m_shortName;
}

// eof
