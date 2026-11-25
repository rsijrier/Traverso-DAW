// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TTimeRef.h"

#include <QtGlobal>

#include <atomic>

class TIOScheduler;

/// A song: one sheet as io (TIOScheduler) sees it: where its transport is,
/// its seek, whether it plays, whether it records, and how many idle steps
/// at a time the disk of its audio takes. Each reader belongs to one song
/// (TIOStream).
///
/// What callers may rely on (a redesign keeps this):
/// - Real-time safe: no function waits.
/// - A song's seek gets at most one reply, TIOScheduler::seekFinished(group);
///   a seek the scheduler had not taken up when remove_group() came gets
///   none (TIOScheduler.h).
/// - Its owner (the sheet) owns it.
///
/// What a caller keeps: the song is added before its streams and removed
/// after them (TIOScheduler::add_group(), remove_group()). A song removed
/// before its seek was taken up keeps its seek flags set: it is not added to
/// a scheduler again.
class TIOGroup
{
public:
    /// Moves the song's transport, every cycle the song rolls
    /// (TSheet::process()).
    /// Audio thread.
    /// @param location where the transport is now.
    /// @pre The song does not seek (asserts): between request_seek() and
    ///      seekFinished(group) the transport is the scheduler's, which sets
    ///      it to the seek's location.
    void set_transport_location(const TTimeRef& location)
    {
        Q_ASSERT_X(!m_seeking.load(std::memory_order_relaxed), "TIOGroup::set_transport_location",
                   "the transport moves while the song seeks");
        m_transportLocation.store(location.universal_frame(), std::memory_order_relaxed);
    }

    /// Asks for a seek of the song. The scheduler takes it up in a round: the
    /// transport goes to location and the song's streams seek there. The
    /// request wakes nothing itself: at the latest the tick at the end of the
    /// same cycle (TProject::process()) starts the round that takes it. A
    /// song that does not play seeks as idle work: its seek steps start only
    /// when idle work may (TIOPlanner), never while a song records and within
    /// the idle limit; seekFinished(group) comes after them.
    /// Audio thread.
    /// @param location where the transport goes.
    /// @pre No seek of the song runs: the previous one ended with
    ///      seekFinished(group) (asserts). TSheet keeps it
    ///      (TSheet::initiate_seek_start(), also for a JACK relocation).
    void request_seek(const TTimeRef& location)
    {
        [[maybe_unused]] const bool seeking = m_seeking.exchange(true, std::memory_order_relaxed);
        Q_ASSERT_X(!seeking, "TIOGroup::request_seek", "a seek is asked for before the previous one finished");
        // The location before the flag: the scheduler takes the flag
        // (acquire), then reads the location
        m_seekLocation.store(location.universal_frame(), std::memory_order_relaxed);
        m_seekRequested.store(true, std::memory_order_release);
    }

    /// Sets whether the song plays, or plays once its seek is done (a seek
    /// during playback, play pressed during a seek). What it changes in the
    /// order of the steps: TIOPlanner.
    /// Any thread.
    /// @param playing the song plays, or plays once its seek is done.
    void set_playing(bool playing) { m_playing.store(playing, std::memory_order_relaxed); }

    /// Sets whether the song records: while any song records, no idle work
    /// starts; the disk belongs to the recording.
    /// Any thread.
    /// @param recording the song records.
    void set_recording(bool recording) { m_recording.store(recording, std::memory_order_relaxed); }

    /// Sets the most idle steps at a time for the disk of the song's audio
    /// (TIOScheduler::idle_limit_for(): 1 on a disk that seeks); 1 until set.
    /// How the scheduler takes it: TIOScheduler::set_idle_limit().
    /// Any thread.
    /// @param limit the most idle steps at a time.
    void set_idle_limit(int limit) { m_idleLimit.store(limit, std::memory_order_relaxed); }
    /// Returns the song's idle limit.
    /// Any thread.
    int idle_limit() const { return m_idleLimit.load(std::memory_order_relaxed); }

private:
    // The scheduler reads the fields itself, and writes the transport and
    // the seek's flags
    friend class TIOScheduler;

    std::atomic<qint64> m_transportLocation{0};     ///< universal frames
    std::atomic<qint64> m_seekLocation{0};          ///< universal frames
    std::atomic<bool> m_seekRequested{false};       ///< a seek waits for the scheduler to take it up
    /// From request_seek() until the scheduler finished the seek, for the
    /// asserts: one seek at a time, no transport move during it
    std::atomic<bool> m_seeking{false};
    std::atomic<bool> m_playing{false};
    std::atomic<bool> m_recording{false};
    std::atomic<int> m_idleLimit{1};
};
