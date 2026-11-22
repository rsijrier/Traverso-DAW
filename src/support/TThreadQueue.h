// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "cameron/readerwritercircularbuffer.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

// What it is for: the queue that carries items from one thread to one other
// thread, in the order they were pushed, without a lock. The messenger's
// queues are of this kind (TRealTimeMessenger).
//
// Where it comes from: moodycamel's BlockingReaderWriterCircularBuffer
// (cameron/readerwritercircularbuffer.h), used as it is; this type gives it
// Traverso's names and says once which calls are real-time safe.
//
// The rules:
// - One producer and one consumer. A second producer (or consumer) on the
//   same queue is a bug, not a case it handles: give each pair of threads a
//   queue of its own. "The producer" is a role: the thread may change (a new
//   audio driver brings a new audio thread), never two at a time.
// - Fixed capacity, allocated in the constructor; nothing allocates after.
// - try_post() and try_retrieve() never wait. They are real-time safe when moving
//   a T is (a trivially copyable T, the compiler checks it): in the audio
//   thread, try_retrieve() overwrites the caller's item, which must free nothing.
//   On a path that is not real-time a T that owns memory is fine: the io
//   scheduler's outbox carries TIOReply (a std::function and a vector) from
//   the io thread to the delivery thread.
// - post_waiting() and pop_waiting_for() wait: never in the audio thread.
//
// The measurement, its only logic of its own: the
// highest fill seen after a push (high_water()), the pushes that found the
// queue full and failed (failed_pushes()) or waited (waited_pushes()).
// Relaxed atomics the producer alone writes; any thread reads them. Real-time
// safe on the producer's side as the push is. The fill is moodycamel's
// size_approx(): a consumer that waits in pop_waiting_for() has already
// taken one item's count, so while one waits the mark reads one low (0 for
// a queue whose consumer always waits on it).
//
// Not Qt: it builds and is tested without Qt.
//
// The form of a queue (its template parameter): Fixed, the capacity given
// at construction, allocated once
enum class TQueueForm { Fixed };

template <class T, TQueueForm Form = TQueueForm::Fixed>
class TThreadQueue
{
public:
    // Any thread, once. capacity: the most items it holds at a time
    explicit TThreadQueue(std::size_t capacity)
        : m_queue(capacity)
    {
    }

    TThreadQueue(const TThreadQueue&) = delete;
    TThreadQueue& operator=(const TThreadQueue&) = delete;

    // The producer. False when the queue is full: the item stays the
    // caller's. Real-time safe by contract (no allocation, no wait; it wakes
    // the consumer's semaphore when that one sleeps) for a trivially
    // copyable T
    bool try_post(T&& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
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
    {
        // A failed try leaves the item as it was
        if (!m_queue.try_enqueue(std::move(item))) {
            m_waitedPushes.store(m_waitedPushes.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            m_queue.wait_enqueue(std::move(item));
        }
        note_fill();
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
    {
        return m_queue.wait_dequeue_timed(item, timeout);
    }

    // Any thread. The number of items, approximate while the other side works
    std::size_t size_approx() const { return m_queue.size_approx(); }
    std::size_t capacity() const { return m_queue.max_capacity(); }

    // Any thread. The measurement (the class comment)
    std::size_t high_water() const { return m_highWater.load(std::memory_order_relaxed); }
    std::uint64_t failed_pushes() const { return m_failedPushes.load(std::memory_order_relaxed); }
    std::uint64_t waited_pushes() const { return m_waitedPushes.load(std::memory_order_relaxed); }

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

    moodycamel::BlockingReaderWriterCircularBuffer<T> m_queue;
    std::atomic<std::size_t> m_highWater{0};
    std::atomic<std::uint64_t> m_failedPushes{0};
    std::atomic<std::uint64_t> m_waitedPushes{0};
};
