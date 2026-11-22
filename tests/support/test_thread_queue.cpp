// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: the queue between two threads (TThreadQueue.h) keeps
// the order, loses nothing, says when it is full or empty, is real-time
// safe for a trivially copyable item only, and measures its highest fill and
// its failed and waiting pushes. Its Growing form grows instead of being
// full, and each form has only its own names. No Qt. Run it under TSan too.

#include "TThreadQueue.h"
#include "TThreadWake.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>

static int failures = 0;

static void check(bool ok, const char* what)
{
    if (!ok) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

// A message of two fields, as the messenger's
struct Pair
{
    std::int64_t number{0};
    std::int64_t twice{0};
};

// Real-time safe for a trivially copyable item, not for one that frees
static_assert(noexcept(std::declval<TThreadQueue<int>&>().try_post(0)));
static_assert(noexcept(std::declval<TThreadQueue<int>&>().try_retrieve(std::declval<int&>())));
static_assert(!noexcept(std::declval<TThreadQueue<std::unique_ptr<int>>&>().try_post(std::unique_ptr<int>())));
static_assert(!noexcept(std::declval<TThreadQueue<std::unique_ptr<int>>&>().try_retrieve(std::declval<std::unique_ptr<int>&>())));

// The names follow the form, so the wrong call does not compile. Concepts:
// a requires-expression outside a template is a hard error, not false
template <class Q> concept CanPost = requires(Q q) { q.post(1); };
template <class Q> concept CanTryPost = requires(Q q) { q.try_post(1); };
template <class Q> concept CanPostWaiting = requires(Q q) { q.post_waiting(1); };
template <class Q> concept CountsFailedPushes = requires(const Q q) { q.failed_pushes(); };
template <class Q> concept CountsWaitedPushes = requires(const Q q) { q.waited_pushes(); };
template <class Q> concept CountsPosts = requires(const Q q) { q.posted(); };
using FixedQueue = TThreadQueue<int, TQueueForm::Fixed>;
using GrowingQueue = TThreadQueue<int, TQueueForm::Growing>;
static_assert(!CanPost<FixedQueue> && CanPost<GrowingQueue>);
static_assert(CanTryPost<FixedQueue> && !CanTryPost<GrowingQueue>);
static_assert(CanPostWaiting<FixedQueue> && !CanPostWaiting<GrowingQueue>);
static_assert(CountsFailedPushes<FixedQueue> && !CountsFailedPushes<GrowingQueue>);
static_assert(CountsWaitedPushes<FixedQueue> && !CountsWaitedPushes<GrowingQueue>);
static_assert(!CountsPosts<FixedQueue> && CountsPosts<GrowingQueue>);
// The consumer's wake: on the Growing form only
static_assert(std::is_constructible_v<GrowingQueue, std::size_t, TThreadWake*>);
static_assert(!std::is_constructible_v<FixedQueue, std::size_t, TThreadWake*>);

int main()
{
    // Empty: nothing to take, the item stays as it was; a wait ends at its
    // deadline
    {
        TThreadQueue<int> queue(4);
        int item = 7;
        check(!queue.try_retrieve(item) && item == 7, "empty: try_retrieve() takes nothing and leaves the item");
        const auto start = std::chrono::steady_clock::now();
        check(!queue.pop_waiting_for(item, std::chrono::milliseconds(5)) && item == 7, "empty: the wait ends without an item");
        check(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(4), "empty: the wait lasted until its deadline");
    }

    // Full: try_post() says so, the item stays the caller's; one taken
    // makes room for one
    {
        TThreadQueue<std::unique_ptr<int>> queue(3);
        check(queue.capacity() >= 3, "full: the capacity holds at least what was asked");
        int pushed = 0;
        while (queue.try_post(std::make_unique<int>(pushed))) {
            ++pushed;
        }
        check(pushed == int(queue.capacity()) && queue.size_approx() == queue.capacity(), "full: as many as its capacity");
        std::unique_ptr<int> refused = std::make_unique<int>(99);
        check(!queue.try_post(std::move(refused)) && refused && *refused == 99, "full: try_post() refuses, the item stays the caller's");
        std::unique_ptr<int> first;
        check(queue.try_retrieve(first) && first && *first == 0, "full: the first in comes out first");
        check(queue.try_post(std::move(refused)), "full: one taken makes room for one");
    }

    // Two threads, 200000 items: in the order pushed, none lost, none twice.
    // The producer pushes without waiting and retries when full; the consumer
    // waits with a deadline
    {
        constexpr std::int64_t count = 200000;
        TThreadQueue<Pair> queue(64);
        std::atomic<std::int64_t> refusals{0};
        std::thread producer([&queue, &refusals] {
            for (std::int64_t i = 0; i < count; ++i) {
                while (!queue.try_post(Pair{i, 2 * i})) {
                    refusals.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::yield();
                }
            }
        });
        std::int64_t expected = 0;
        bool inOrder = true;
        bool whole = true;
        int stalls = 0;
        while (expected < count && stalls < 1000) {
            Pair item;
            if (!queue.pop_waiting_for(item, std::chrono::milliseconds(10))) {
                ++stalls;
                continue;
            }
            inOrder = inOrder && item.number == expected;
            whole = whole && item.twice == 2 * item.number;
            ++expected;
        }
        producer.join();
        Pair extra;
        check(expected == count, "two threads: every item came");
        check(inOrder, "two threads: in the order pushed");
        check(whole, "two threads: each item whole");
        check(!queue.try_retrieve(extra), "two threads: none twice, none left");
        std::printf("two threads: the producer found the queue full %lld times\n", static_cast<long long>(refusals.load()));
    }

    // post_waiting(): the producer waits while the queue is full, until the
    // consumer takes one
    {
        TThreadQueue<int> queue(1);
        int filled = 0;
        while (queue.try_post(int(filled))) {
            ++filled;
        }
        std::atomic<bool> pushed{false};
        std::thread producer([&queue, &pushed] {
            queue.post_waiting(42);
            pushed.store(true);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(!pushed.load(), "post_waiting(): waits while full");
        int item = -1;
        check(queue.try_retrieve(item) && item == 0, "post_waiting(): the consumer takes the first");
        producer.join();
        check(pushed.load(), "post_waiting(): then the waiting push goes in");
        bool last = false;
        while (queue.try_retrieve(item)) {
            last = item == 42;
        }
        check(last, "post_waiting(): its item comes last");
    }

    // The measurement: the highest fill after a push, the failed and the
    // waiting pushes; the consumer's pops do not lower the mark
    {
        TThreadQueue<int> queue(2);
        check(queue.high_water() == 0 && queue.failed_pushes() == 0 && queue.waited_pushes() == 0,
              "measurement: a new queue has none");
        check(queue.try_post(1) && queue.high_water() == 1, "measurement: one pushed, the mark is 1");
        check(queue.try_post(2) && queue.high_water() == 2, "measurement: two pushed, the mark is 2");
        check(!queue.try_post(3) && queue.failed_pushes() == 1, "measurement: a push on a full queue counts as failed");
        int item = 0;
        check(queue.try_retrieve(item) && queue.try_retrieve(item) && queue.high_water() == 2, "measurement: pops keep the mark");
        check(queue.try_post(4) && queue.high_water() == 2 && queue.failed_pushes() == 1,
              "measurement: a later lower fill keeps the mark");
        queue.post_waiting(5);
        check(queue.waited_pushes() == 0, "measurement: a post_waiting() with room does not count as waiting");
        std::thread producer([&queue] { queue.post_waiting(6); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(queue.try_retrieve(item), "measurement: the consumer makes room");
        producer.join();
        check(queue.waited_pushes() == 1 && queue.failed_pushes() == 1, "measurement: the push that waited counts once");
    }

    // Growing: posted() counts every post; taking does not lower it
    {
        GrowingQueue queue(2);
        check(queue.posted() == 0, "posted(): a new queue has none");
        for (int i = 0; i < 5; ++i) {
            queue.post(int(i));
        }
        int item = 0;
        check(queue.try_retrieve(item) && queue.posted() == 5, "posted(): five posts, past its first capacity; a take keeps the count");
    }

    // Growing: a post into a full queue grows it; the order kept, nothing
    // lost, the mark follows the fill
    {
        GrowingQueue queue(4);
        const std::size_t first = queue.capacity();
        constexpr int Count = 1000;
        for (int i = 0; i < Count; ++i) {
            queue.post(int(i));
        }
        check(queue.capacity() >= std::size_t(Count) && queue.capacity() > first, "growing: a full queue grew");
        check(queue.high_water() == std::size_t(Count), "growing: the mark is the fill");
        bool inOrder = true;
        int item = -1;
        for (int i = 0; i < Count; ++i) {
            inOrder = inOrder && queue.try_retrieve(item) && item == i;
        }
        check(inOrder, "growing: every item, in the order posted");
        check(!queue.try_retrieve(item) && item == Count - 1, "growing: then empty, the item left as it was");
        check(queue.high_water() == std::size_t(Count), "growing: retrieving keeps the mark");
    }

    // Growing with an item that owns memory, posted from another thread
    {
        TThreadQueue<std::unique_ptr<int>, TQueueForm::Growing> queue(2);
        constexpr int Count = 300;
        std::thread producer([&queue] {
            for (int i = 0; i < Count; ++i) {
                queue.post(std::make_unique<int>(i));
            }
        });
        producer.join();
        bool inOrder = true;
        for (int i = 0; i < Count; ++i) {
            std::unique_ptr<int> item;
            inOrder = inOrder && queue.try_retrieve(item) && item && *item == i;
        }
        check(inOrder, "growing: items that own memory, from another thread, in order");
    }

    // The wake in the queue: a consumer that sleeps on its wake is woken by
    // a post alone. The deadline only says that the wake did not come
    {
        TThreadWake wake;
        GrowingQueue queue(4, &wake);
        std::atomic<bool> woken{false};
        int item = -1;
        std::thread consumer([&] {
            woken = wake.wait_for(std::chrono::seconds(5));
            queue.try_retrieve(item);
        });
        // A delay in the test only, so the consumer sleeps before the post;
        // it looks for no state
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        queue.post(7);
        consumer.join();
        check(woken.load(), "wake: a post alone wakes the consumer");
        check(item == 7, "wake: the woken consumer finds the item");
    }

    // Growing, two threads at once: every post signals the wake, the consumer
    // sleeps on it and takes what came, in order, none lost
    {
        TThreadWake wake;
        GrowingQueue queue(4, &wake);
        constexpr int Count = 20000;
        std::thread producer([&queue] {
            for (int i = 0; i < Count; ++i) {
                queue.post(int(i));
            }
        });
        int next = 0;
        bool inOrder = true;
        while (next < Count) {
            if (wake.wait_and_take_all_for(std::chrono::seconds(5)) == 0) {
                break;
            }
            int item = -1;
            while (queue.try_retrieve(item)) {
                inOrder = inOrder && item == next;
                ++next;
            }
        }
        producer.join();
        check(next == Count && inOrder, "wake: two threads, every item in order, woken by the posts");
    }

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
