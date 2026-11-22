// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "TThreadWake.h"
#include "cameron/readerwritercircularbuffer.h"
#include "cameron/readerwriterqueue.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <type_traits>
#include <utility>

// What it is for: the queue that carries items from one thread to one other
// thread, in the order they were pushed, without a lock. The messenger's
// queues are of this kind (TRealTimeMessenger).
//
// Where it comes from: moodycamel's queues, used as they are; this type
// gives them Traverso's names and says once which calls are real-time safe.
// Two forms, the template parameter (TQueueForm):
// - Fixed: BlockingReaderWriterCircularBuffer (cameron/readerwritercircularbuffer.h),
//   its capacity allocated in the constructor. The real-time queues.
// - Growing: ReaderWriterQueue (cameron/readerwriterqueue.h), which grows
//   when it is full. Only where neither end is the audio thread: the io
//   queues.
// The names follow the form, so the wrong call does not compile.
//
// The rules:
// - One producer and one consumer. A second producer (or consumer) on the
//   same queue is a bug, not a case it handles: give each pair of threads a
//   queue of its own. "The producer" is a role: the thread may change (a new
//   audio driver brings a new audio thread), never two at a time.
// - Fixed: capacity allocated in the constructor; nothing allocates after.
//   Growing: post() allocates when the queue is full, never fails and never
//   waits; it is never real-time.
// - try_post() and try_retrieve() never wait. They are real-time safe when moving
//   a T is (a trivially copyable T, the compiler checks it): in the audio
//   thread, try_retrieve() overwrites the caller's item, which must free nothing.
//   On a path that is not real-time a T that owns memory is fine: the
//   replies from io (TIOReplyQueue) carry TIOReply (a std::function and a
//   vector) from the io thread to the delivery thread.
// - A Growing queue may carry its consumer's wake (borrowed: one consumer
//   sleeps on one wake for several sources); a successful post() signals
//   it. The real-time queues have none: a Fixed queue cannot be given one.
// - post_waiting() and pop_waiting_for() wait: never in the audio thread.
//   They, try_post(), failed_pushes() and waited_pushes() exist on Fixed
//   only; post() on Growing only.
//
// The measurement, its only logic of its own: the
// highest fill seen after a push (high_water()), and on a Fixed queue the
// pushes that found it full and failed (failed_pushes()) or waited
// (waited_pushes()). On a Growing queue capacity() is what it has grown to.
// Relaxed atomics the producer alone writes; any thread reads them.
// A Growing queue also counts its posts (posted()), with release after the
// item is in: a consumer that counts what it took can tell another thread
// when everything posted up to a moment has come through (the messenger's
// wait_until_delivered()). Real-time
// safe on the producer's side as the push is. The fill is moodycamel's
// size_approx(): a consumer that waits in pop_waiting_for() has already
// taken one item's count, so while one waits the mark reads one low (0 for
// a queue whose consumer always waits on it).
//
// Not Qt: it builds and is tested without Qt.
//
// The form of a queue (its template parameter): Fixed, the capacity given
// at construction, allocated once; Growing, a capacity that grows
enum class TQueueForm { Fixed, Growing };

template <class T, TQueueForm Form = TQueueForm::Fixed>
class TThreadQueue
{
    static constexpr bool IsFixed = Form == TQueueForm::Fixed;

public:
    // Any thread, once. capacity: Fixed, the most items it holds at a time;
    // Growing, the items it holds before it first grows
    explicit TThreadQueue(std::size_t capacity)
        : m_queue(capacity)
    {
    }

    // Any thread, once. A Growing queue whose post() signals consumerWake.
    // consumerWake: borrowed, not null; it outlives the queue
    TThreadQueue(std::size_t capacity, TThreadWake* consumerWake)
        requires(!IsFixed)
        : m_queue(capacity)
        , m_consumerWake(consumerWake)
    {
        assert(consumerWake && "TThreadQueue: a wake to signal");
    }

    TThreadQueue(const TThreadQueue&) = delete;
    TThreadQueue& operator=(const TThreadQueue&) = delete;

    // The producer. False when the queue is full: the item stays the
    // caller's. Real-time safe by contract (no allocation, no wait; it wakes
    // the consumer's semaphore when that one sleeps) for a trivially
    // copyable T
    bool try_post(T&& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
        requires IsFixed
    {
        bool pushed = false;
        T_REALTIME_SAFE_BY_CONTRACT(pushed = m_queue.try_enqueue(std::move(item));)
        if (pushed) {
            note_fill();
        } else {
            m_failedPushes.store(m_failedPushes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        }
        return pushed;
    }

    // The producer, never the audio thread. Waits while the queue is full
    // (counted once per push that had to wait)
    void post_waiting(T&& item) T_BLOCKING
        requires IsFixed
    {
        // A failed try leaves the item as it was
        if (!m_queue.try_enqueue(std::move(item))) {
            m_waitedPushes.store(m_waitedPushes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            m_queue.wait_enqueue(std::move(item));
        }
        note_fill();
    }

    // The producer of a Growing queue, never real-time. Never fails and never
    // waits: a full queue grows (it allocates)
    void post(T&& item) T_BLOCKING
        requires(!IsFixed)
    {
        if (!m_queue.enqueue(std::move(item))) {
            // Its block could not be allocated: out of memory, nothing
            // sensible can follow
            std::abort();
        }
        note_fill();
        // The producer is its only writer: a load and a store. Release: a
        // thread that reads the count sees the item in the queue
        m_posted.store(m_posted.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        // After the post, so a woken consumer finds the item
        if (m_consumerWake) {
            m_consumerWake->signal();
        }
    }

    // The consumer. False when the queue is empty: item is left as it was.
    // Real-time safe by contract for a trivially copyable T
    bool try_retrieve(T& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
    {
        bool popped = false;
        T_REALTIME_SAFE_BY_CONTRACT(popped = m_queue.try_dequeue(item);)
        return popped;
    }

    // The consumer, never the audio thread. Waits for an item at most
    // timeout; false when none came
    template <class Rep, class Period>
    bool pop_waiting_for(T& item, std::chrono::duration<Rep, Period> timeout) T_BLOCKING
        requires IsFixed
    {
        return m_queue.wait_dequeue_timed(item, timeout);
    }

    // Any thread. The number of items, approximate while the other side works
    std::size_t size_approx() const { return m_queue.size_approx(); }
    // Fixed: the capacity given; Growing: what it has grown to
    std::size_t capacity() const { return m_queue.max_capacity(); }

    // Any thread. The measurement (the class comment)
    std::size_t high_water() const { return m_highWater.load(std::memory_order_relaxed); }
    std::uint64_t failed_pushes() const
        requires IsFixed
    {
        return m_failedPushes.load(std::memory_order_relaxed);
    }
    std::uint64_t waited_pushes() const
        requires IsFixed
    {
        return m_waitedPushes.load(std::memory_order_relaxed);
    }
    // Any thread. The posts so far (Growing only), with acquire: the items
    // counted are in the queue, or taken
    std::uint64_t posted() const
        requires(!IsFixed)
    {
        return m_posted.load(std::memory_order_acquire);
    }

private:
    // The producer, after a push: the fill now, if it is the highest yet. A
    // load and a store, no read-modify-write: the producer is its only writer
    void note_fill() T_REALTIME_SAFE
    {
        std::size_t fill = 0;
        // Real-time safe by contract: an atomic read
        T_REALTIME_SAFE_BY_CONTRACT(fill = m_queue.size_approx();)
        if (fill > m_highWater.load(std::memory_order_relaxed)) {
            m_highWater.store(fill, std::memory_order_relaxed);
        }
    }

    std::conditional_t<IsFixed, moodycamel::BlockingReaderWriterCircularBuffer<T>, moodycamel::ReaderWriterQueue<T>>
        m_queue;
    std::atomic<std::size_t> m_highWater{0};
    // Growing only: the consumer's wake, nullptr when it has none
    TThreadWake* m_consumerWake{nullptr};
    // Growing only: its posts (posted())
    std::atomic<std::uint64_t> m_posted{0};
    // Fixed only (the Growing form neither fails nor waits)
    std::atomic<std::uint64_t> m_failedPushes{0};
    std::atomic<std::uint64_t> m_waitedPushes{0};
};
