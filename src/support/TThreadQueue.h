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

/// The form of a queue (TThreadQueue's template parameter):
/// - Fixed: the capacity given at construction, allocated once; for the
///   real-time queues (TRealTimeMessenger).
/// - Growing: a capacity that grows; only where neither end is the audio
///   thread: the io queues (TIOMessages.h).
enum class TQueueForm { Fixed, Growing };

/// A queue that carries items from one thread, its producer, to one other
/// thread, its consumer, in the order they were posted, without a lock. The
/// messenger's queues are of this kind (TRealTimeMessenger, TIOMessages.h).
///
/// Built on moodycamel's queues; this type gives them Traverso's names,
/// says once which calls are real-time safe, and adds the measurement, the
/// count of posts and the wake's signal:
/// - Fixed: BlockingReaderWriterCircularBuffer
///   (cameron/readerwritercircularbuffer.h);
/// - Growing: ReaderWriterQueue (cameron/readerwriterqueue.h).
/// A call of the other form does not compile.
///
/// What callers may rely on (a redesign keeps this):
/// - One producer and one consumer (a rule of use). A second producer (or
///   consumer) on the same queue is a bug, not a case it handles: give each
///   pair of threads a queue of its own. The producer is a role: its thread
///   may change (a new audio driver brings a new audio thread), but only
///   after the old thread made its last call and with the change
///   synchronised (the old thread joined before the new one starts); never
///   two at a time. The same for the consumer.
/// - Order: the consumer takes the items in the order the producer posted
///   them.
/// - Fixed: its capacity is allocated in the constructor; nothing allocates
///   after. Growing: post() allocates when the producer's block is full and
///   the next one is the block the consumer still reads, so it can grow
///   while capacity() is above the fill; never while it holds fewer than the
///   capacity given; it never fails (out of memory aborts the program) and
///   never waits, and is never real-time.
/// - try_post() and try_retrieve() never wait. They are real-time safe when
///   moving a T is (a trivially copyable T: the marks follow it; Clang 20
///   and later warns at a real-time caller, TRealTime.h): in the audio
///   thread, try_retrieve() overwrites the caller's item, which must free
///   nothing. On a path that is not real-time a T that owns memory is fine:
///   the replies from io (TIOReplyQueue) carry TIOReply, which owns memory,
///   from the scheduler thread to the delivery thread.
/// - A Growing queue may carry its consumer's wake (borrowed: one consumer
///   sleeps on one wake for several sources); every post() signals it,
///   after the item is in. A Growing queue made without a wake signals
///   nothing. A Fixed queue cannot be given one.
/// - A Growing queue counts its posts (posted()); the count rises after the
///   item is in. A consumer that counts what it took can so tell another
///   thread when everything posted up to a moment has come through (the
///   messenger's wait_until_delivered()).
/// - post_waiting() waits: never in the audio thread. It, try_post(),
///   failed_pushes() and waited_pushes() exist on Fixed only; post() and
///   posted() on Growing only.
/// - Destruction: neither thread may still use the queue; items left in it
///   are destroyed with it.
///
/// The measurement:
/// - the highest fill seen after a post (high_water()); on a Fixed queue the
///   posts that found it full and failed (failed_pushes()) or waited
///   (waited_pushes()). Relaxed atomics the producer alone writes; any thread
///   reads them. On a Fixed queue the counting is a load and a store by the
///   producer: as real-time safe as try_post(). The fill is moodycamel's
///   size_approx(): a consumer that waits in pop_waiting_for() has already
///   taken one item's count, so while one waits the highest fill reads one
///   low (0 for a queue whose consumer always waits on it).
///
/// No Qt: it includes none, and its test uses none.
///
/// @tparam T the item: its move does not throw; trivially copyable for the
///         real-time calls.
/// @tparam Form Fixed or Growing (TQueueForm).
template <class T, TQueueForm Form = TQueueForm::Fixed>
class TThreadQueue
{
    static constexpr bool IsFixed = Form == TQueueForm::Fixed;

public:
    /// Makes a queue; a Growing one made so has no wake.
    /// Any thread.
    /// @param capacity Fixed: the most items it holds at a time; Growing: it
    ///        holds at least this many before it first grows.
    /// @pre capacity is at least 1 on a Fixed queue (not checked).
    explicit TThreadQueue(std::size_t capacity)
        : m_queue(capacity)
    {
    }

    /// Makes a Growing queue whose post() signals consumerWake.
    /// Any thread.
    /// @param capacity it holds at least this many before it first grows.
    /// @param consumerWake borrowed: it outlives the queue.
    /// @pre consumerWake is given (asserts).
    TThreadQueue(std::size_t capacity, TThreadWake* consumerWake)
        requires(!IsFixed)
        : m_queue(capacity)
        , m_consumerWake(consumerWake)
    {
        assert(consumerWake && "TThreadQueue: a wake to signal");
    }

    TThreadQueue(const TThreadQueue&) = delete;
    TThreadQueue& operator=(const TThreadQueue&) = delete;

    /// Posts item; returns false when the queue is full: the item stays the
    /// caller's, and the post is counted (failed_pushes()). Real-time safe by
    /// contract for a trivially copyable T: no allocation, no wait; at most
    /// one system call: it posts the queue's own semaphore when the consumer
    /// sleeps in pop_waiting_for(). Fixed only.
    /// The producer's thread.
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

    /// Posts item, waiting while the queue is full (counted once per post
    /// that had to wait: waited_pushes()). Fixed only.
    /// The producer's thread, never the audio thread.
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

    /// Posts item; never fails and never waits: when the producer's block is
    /// full and no free block follows, the queue grows (it allocates); when
    /// that block cannot be allocated, it aborts. Then it counts the post (posted()) and signals the consumer's
    /// wake, if it has one. Growing only.
    /// The producer's thread, never a real-time thread.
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

    /// Takes the next item into item; returns false when the queue is empty,
    /// and item is left as it was. Real-time safe by contract for a
    /// trivially copyable T; on a Fixed queue it posts the queue's own
    /// semaphore when the producer sleeps in post_waiting() (one system call,
    /// no wait).
    /// The consumer's thread.
    bool try_retrieve(T& item) T_REALTIME_SAFE_IF(std::is_trivially_copyable_v<T>)
    {
        bool popped = false;
        T_REALTIME_SAFE_BY_CONTRACT(popped = m_queue.try_dequeue(item);)
        return popped;
    }

    /// Takes the next item into item, waiting for one about timeout (the
    /// deadline is on the wall clock: a clock set back lengthens the wait);
    /// returns false when none came, and item is left as it was. Fixed only.
    /// The consumer's thread, never the audio thread.
    /// @pre timeout is not negative (not checked): a negative one waits
    ///      without a limit.
    template <class Rep, class Period>
    bool pop_waiting_for(T& item, std::chrono::duration<Rep, Period> timeout) T_BLOCKING
        requires IsFixed
    {
        return m_queue.wait_dequeue_timed(item, timeout);
    }

    /// Returns the number of items, approximate while the other side works.
    /// On a Growing queue moodycamel promises it for the producer and the
    /// consumer only; a third reader reads atomics behind acquire fences, and
    /// blocks are never removed (read, not tested).
    /// Any thread.
    std::size_t size_approx() const { return m_queue.size_approx(); }
    /// Returns the capacity: Fixed, the one given; Growing, the room of the
    /// blocks it has now: at least the one given. A third
    /// reader of a Growing queue: as size_approx().
    /// Any thread.
    std::size_t capacity() const { return m_queue.max_capacity(); }

    // The measurement (the class comment)
    /// Returns the highest fill seen after a post.
    /// Any thread.
    std::size_t high_water() const { return m_highWater.load(std::memory_order_relaxed); }
    /// Returns the posts that found the queue full and failed (try_post()).
    /// Fixed only.
    /// Any thread.
    std::uint64_t failed_pushes() const
        requires IsFixed
    {
        return m_failedPushes.load(std::memory_order_relaxed);
    }
    /// Returns the posts that found the queue full and waited
    /// (post_waiting()). Fixed only.
    /// Any thread.
    std::uint64_t waited_pushes() const
        requires IsFixed
    {
        return m_waitedPushes.load(std::memory_order_relaxed);
    }
    /// Returns the posts so far, with acquire: the items counted are in the
    /// queue, or taken. Growing only.
    /// Any thread.
    std::uint64_t posted() const
        requires(!IsFixed)
    {
        return m_posted.load(std::memory_order_acquire);
    }

private:
    /// Notes the fill after a post, if it is the highest yet. A load and a
    /// store, no read-modify-write: the producer is its only writer.
    /// The producer's thread.
    void note_fill() T_REALTIME_SAFE
    {
        std::size_t fill = 0;
        // Real-time safe by contract: atomic reads only, no system call: one
        // on a Fixed queue, a walk over the blocks on a Growing one
        T_REALTIME_SAFE_BY_CONTRACT(fill = m_queue.size_approx();)
        if (fill > m_highWater.load(std::memory_order_relaxed)) {
            m_highWater.store(fill, std::memory_order_relaxed);
        }
    }

    std::conditional_t<IsFixed, moodycamel::BlockingReaderWriterCircularBuffer<T>, moodycamel::ReaderWriterQueue<T>>
        m_queue;
    std::atomic<std::size_t> m_highWater{0};
    TThreadWake* m_consumerWake{nullptr};           ///< Growing only: the consumer's wake, nullptr when it has none
    std::atomic<std::uint64_t> m_posted{0};         ///< Growing only: its posts (posted())
    std::atomic<std::uint64_t> m_failedPushes{0};   ///< Fixed only: the Growing form neither fails nor waits
    std::atomic<std::uint64_t> m_waitedPushes{0};   ///< Fixed only
};
