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
 * rtTask runs in the audio thread. afterRealTime does NOT run
 * in the GUI thread: it runs in the message queue worker thread, after the
 * audio thread processed rtTask (or directly, for events posted by the audio
 * thread via post_after_real_time()).
 *
 * afterRealTime may therefore only:
 * - free plain memory that nobody else references any more (this keeps freeing
 *   out of both the audio thread and the GUI thread)
 * - emit signals; Qt delivers them queued to receivers living in the GUI thread
 * - hand work to an io-scheduler, whose requests take any thread
 *   (TIOScheduler::end_input(): a batch's step, TRecordingSession)
 *
 * It must not call GUI or model functions directly, and must not delete
 * QObjects that live in the GUI thread. Such objects have to be deleted in the
 * GUI thread, e.g. by calling deleteLater() on them.
 *
 * The order: the queues are first in, first out. An event posted after a
 * TRtTransaction closed comes after that transaction's batch, in the audio
 * thread and in the worker; that is how "after the audio thread applied
 * it" is said (an event whose callback emits a signal, a queued slot in the
 * GUI continues). Never post an event of your own while a transaction is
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
     * rtTask runs in the audio thread: a TRealTimeClosure, whose type checks
     * at compile time that it is real-time safe. afterRealTime becomes a
     * TAfterRealTimeClosure (it passes through the audio thread, which may drop it) and
     * runs afterwards in the message queue worker thread, not in the GUI
     * thread. See
     * TAudioThreadMessageQueueEvent for what afterRealTime may and may not do.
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
    // Called from the audio thread. event.afterRealTime runs in the
    // message queue worker thread, see TAudioThreadMessageQueueEvent.
    void post_after_real_time(TAudioThreadMessageQueueEvent &&event) T_REALTIME_SAFE;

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
