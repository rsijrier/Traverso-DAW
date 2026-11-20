// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TRealTime.h"
#include "cameron/readerwritercircularbuffer.h"

#include <chrono>
#include <cstddef>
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
// - try_push() and try_pop() never wait. They are real-time safe when moving
//   a T is (a trivially copyable T, the compiler checks it): try_pop()
//   overwrites the caller's item, which must free nothing.
// - push_waiting() and pop_waiting_for() wait: never in the audio thread.
//
// Not Qt: it builds and is tested without Qt.
template <class T>
class TRealTimeQueue
{
public:
    // Any thread, once. capacity: the most items it holds at a time
    explicit TRealTimeQueue(std::size_t capacity)
        : m_queue(capacity)
    {
    }

    TRealTimeQueue(const TRealTimeQueue&) = delete;
    TRealTimeQueue& operator=(const TRealTimeQueue&) = delete;

    // The producer. False when the queue is full: the item stays the
    // caller's. Real-time safe by contract (no allocation, no wait; it wakes
    // the consumer's semaphore when that one sleeps) for a trivially
    // copyable T
    bool try_push(T&& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
    {
        bool pushed = false;
        T_REALTIME_SAFE_BY_CONTRACT(pushed = m_queue.try_enqueue(std::move(item));)
        return pushed;
    }

    // The producer, never the audio thread. Waits while the queue is full
    void push_waiting(T&& item) T_BLOCKING
    {
        m_queue.wait_enqueue(std::move(item));
    }

    // The consumer. False when the queue is empty: item is left as it was.
    // Real-time safe by contract for a trivially copyable T
    bool try_pop(T& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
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

private:
    moodycamel::BlockingReaderWriterCircularBuffer<T> m_queue;
};
