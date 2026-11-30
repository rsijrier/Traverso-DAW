// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstdint>

/**
 * What one transfer of a stream did, for whoever runs the transfers (in
 * step 10 the tests' loop, later io).
 *
 * A plain struct that depends on nothing in core, so that io's new stream
 * half (10b) can take it to its own side unchanged: io owns the contract it
 * calls (Remon, 2026-11-29, step-10 plan §5).
 *
 * [[nodiscard]]: whoever runs a transfer must look at its result, a partial
 * fill included (moreDue: it puts the stream back in its queue itself).
 */
struct [[nodiscard]] TStreamTransferResult
{
    /// How the transfer ended: what it did.
    enum class Outcome : std::uint8_t
    {
        Nothing,      ///< nothing to do: no request, or a refill with the window full
        Started,      ///< a new request started and confirmed; a record stream opened
        StartFailed,  ///< a new request could not start (an open, a file unlike its
                      ///< description): confirmed as failed, so the audio thread
                      ///< reads zeros counted as missing; the next request tries again.
                      ///< A record stream: its file could not be opened
        NoMemory,     ///< a new request could not start: the pool refused the RAB's
                      ///< memory (its limit, not io); as StartFailed otherwise
        Refilled,     ///< the window filled further
        Released,     ///< a free or a stop served: no RAB, no reader or writer any more
        Written,      ///< a record stream's flush wrote frames to its file
        Outdated,     ///< a newer request came while the transfer read the one
                      ///< before it: nothing served; that request's own ring
                      ///< asks for the next transfer
    };

    Outcome outcome = Outcome::Nothing;
    /// The frames this transfer put into the stream's buffer (playback), or
    /// handed to the file (record).
    std::uint64_t frames = 0;
    /// The window is not full: run the transfer again. The stream rings only
    /// once per crossing of its threshold, so whoever runs the transfers puts
    /// the stream back in its queue itself while this is true.
    bool moreDue = false;
    /// A read from the file failed in this transfer; its segment reads as
    /// missing.
    bool readFailed = false;
    /// A write to the file failed in this transfer (a record stream): the
    /// stream writes no more, but goes on emptying its buffer.
    bool writeFailed = false;
    /// A record stream's removal took its file away (the rollback of a take
    /// that never came to be), or tried and the file stayed. The caller
    /// rolls its own state back by these.
    bool fileRemoved = false;
    bool removeFailed = false;
    /// The fill level ahead after the transfer, in segments.
    std::uint32_t segmentsFilledAhead = 0;
};
