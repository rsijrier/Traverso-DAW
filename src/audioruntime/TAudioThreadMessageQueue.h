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

#include <QObject>
#include <QThread>
#include <cstdint>
#include <memory>
#include <type_traits>
#include "cameron/readerwritercircularbuffer.h"
#include "TRealTime.h"
#include "TRealTimeClosure.h"

/**
 * @brief An event passed between the GUI thread, the audio thread and the
 *        message queue worker thread (TAudioThreadMessageQueueThread).
 *
 * What it is for: the two directions between the GUI and the audio thread.
 *   - The GUI asks: rtTask runs in the audio thread, then afterRealTime says
 *     it is done, or frees what the audio thread let go of (post_rt_task()).
 *   - The audio thread tells the GUI something: afterRealTime only
 *     (post_after_real_time()).
 * afterRealTime is the last step of an event. It is how Traverso says "once
 * the audio thread applied it" or "once the audio thread let go of it".
 * Inside a transaction, say it with TRtAfterRealTime::add() or
 * TRtAfterRealTime::add_io() (TRtAfterRealTime.h); do not build a second
 * mechanism for it (doc/design/realtime-audio-path.md, 2.3).
 *
 * Which thread runs what (an implementation fact, not a promise of the
 * names):
 *   - rtTask: the audio thread.
 *   - afterRealTime: the message queue's worker thread, not the GUI thread.
 *     It reaches the GUI thread through a signal or a queued call.
 *
 * Why "after" holds: the queues are first in, first out. The worker gets an
 * event only after the audio thread ran it, and in the order they were
 * posted.
 *
 * What afterRealTime may do:
 *   - free plain memory nobody references any more: it keeps freeing out of
 *     the audio thread and out of the GUI thread;
 *   - emit a signal, or make a queued call (QMetaObject::invokeMethod with
 *     Qt::QueuedConnection) to an object in the GUI thread;
 *   - call a function documented as "any thread", such as
 *     TBufferedAudioStreamWriter::end_input() (TRtAfterRealTime::add_io()).
 *
 * What it must not do:
 *   - call GUI or model functions directly: they belong to the GUI thread;
 *   - delete a QObject of the GUI thread: use deleteLater() or a queued call.
 *
 * It can be dropped, in theory: when the worker's queue is full, the audio
 * thread drops afterRealTime (it must not wait) and counts it
 * (queueOverflowDetected()). In practice not: the worker would have to stall
 * for seconds.
 *
 * Inside a TRtTransaction: the transaction's batch is one such event, and
 * its afterRealTime deletes the batch's steps, so a TRtStep's destructor
 * runs in the worker after the audio thread applied the batch
 * (TRtTransaction.h). Never post an event of your own while a transaction is
 * open: the outermost commit posts its batch later, so the event would
 * overtake it.
 */
struct TAudioThreadMessageQueueEvent {
    TRealTimeClosure rtTask;
    TAfterRealTimeClosure afterRealTime;
};

class TAudioThreadMessageQueueThread : public QThread
{
protected:
    void run() override;
};

class TAudioThreadMessageQueue : public QObject
{
    Q_OBJECT

public:
    /**
     * GUI thread. Posts a change for the audio thread and, optionally, what
     * follows once the audio thread made it.
     *   - rtTask runs in the audio thread: a TRealTimeClosure, whose type
     *     checks at compile time that it is real-time safe.
     *   - afterRealTime, the last step, runs afterwards in the message
     *     queue's worker thread: a TAfterRealTimeClosure. It passes through
     *     the audio thread, which may drop it (in theory: a full queue).
     * What afterRealTime may and may not do: TAudioThreadMessageQueueEvent.
     * Not while a transaction is open: use TRtAfterRealTime there.
     */
    template<typename RTTask, typename AfterRealTime = std::nullptr_t>
    void post_rt_task(RTTask&& rtTask, AfterRealTime&& afterRealTime = nullptr)
    {
        TAudioThreadMessageQueueEvent event{};
        event.rtTask = TRealTimeClosure(std::forward<RTTask>(rtTask));
        event.afterRealTime = TAfterRealTimeClosure(std::forward<AfterRealTime>(afterRealTime));
        post_gui_event(std::move(event));
    }

    void post_gui_event(TAudioThreadMessageQueueEvent &&event);
    // Audio thread. Tells the GUI something: event.afterRealTime runs in the
    // message queue's worker thread, which reaches the GUI thread through a
    // signal (TAudioThreadMessageQueueEvent)
    void post_after_real_time(TAudioThreadMessageQueueEvent &&event) T_REALTIME_SAFE;

    // GUI thread, once, at the end of the application, before the
    // application object goes (Main.cpp). After it no after real-time work
    // is posted to an owner the application's end already deleted.
    // One question decides how: does the audio thread still run cycles
    // (TAudioDevice::audio_thread_stalled(), the watchdog's answer, also
    // the route to audioThreadDead)?
    //   - Yes: the worker runs what came back from the audio thread, then
    //     stops. A cycle wakes it (TAudioDevice::run_cycle()).
    //   - No: the worker stops at once, without running what came back.
    //     No cycle would wake it, so stop() does, with an empty event on
    //     the audio thread's queue: a second producer (T171), allowed here
    //     because the audio thread posts nothing any more.
    // Asked again while it waits: a thread that dies meanwhile is seen
    // within the watchdog's stall time
    void stop();

    // The events dropped in this session: what the worker reported plus what
    // it has not yet. For the exit line, which main() writes before the log
    // stops (the queue itself is destroyed after main())
    int64_t dropped_events_in_session() const
    {
        return m_droppedRtEventsTotal.load() + m_droppedRtEvents.load();
    }

private:
    TAudioThreadMessageQueue();
    ~TAudioThreadMessageQueue() override;
    TAudioThreadMessageQueue(const TAudioThreadMessageQueue&) = delete;

    friend TAudioThreadMessageQueue& tsmp() T_REALTIME_SAFE;
    // The one queue, made by the first call (tsmp())
    static TAudioThreadMessageQueue& make_instance();

    friend class TAudioDevice;
    friend class TAudioThreadMessageQueueThread;

    void process_posted_gui_events() T_REALTIME_SAFE;
    void process_processed_events_by_rt_thread_queue();
    // Worker thread: runs the afterRealTime of every event that came back,
    // without waiting
    void run_returned_events();

    std::unique_ptr<moodycamel::BlockingReaderWriterCircularBuffer<TAudioThreadMessageQueueEvent>> m_postedFromGuiThreadQueue;
    std::unique_ptr<moodycamel::BlockingReaderWriterCircularBuffer<TAudioThreadMessageQueueEvent>> m_postedFromRTThreadQueue;
    std::unique_ptr<moodycamel::BlockingReaderWriterCircularBuffer<TAudioThreadMessageQueueEvent>> m_processedByRTThreadQueue;

    TAudioThreadMessageQueueThread* m_TAudioThreadMessageQueueThread;
    // Dropped since the worker last reported them (the audio thread counts)
    std::atomic<int>  m_droppedRtEvents{0};
    // Dropped in this session, reported or not: the worker adds what it
    // reports (dropped_events_in_session())
    std::atomic<int64_t> m_droppedRtEventsTotal{0};
    std::atomic<bool> m_running{true};
    // stop() without a running audio thread: the worker skips what came back
    std::atomic<bool> m_stopAtOnce{false};

public slots:
    void trigger_batch_start() { emit batchTransactionStarted(); }
    void trigger_batch_finish() { emit batchTransactionFinished(); }

signals:
    void batchTransactionStarted();
    void batchTransactionFinished();
    // From the worker thread: count events were dropped since the last one
    void queueOverflowDetected(int count);
};

TAudioThreadMessageQueue& tsmp() T_REALTIME_SAFE;
