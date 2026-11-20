// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// What it is for: the queue between two threads (TRealTimeQueue.h) keeps
// the order, loses nothing, says when it is full or empty, is real-time
// safe for a trivially copyable item only, and measures its highest fill and
// its failed and waiting pushes. No Qt. Run it under TSan too.

#include "TRealTimeQueue.h"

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
static_assert(noexcept(std::declval<TRealTimeQueue<int>&>().try_push(0)));
static_assert(noexcept(std::declval<TRealTimeQueue<int>&>().try_pop(std::declval<int&>())));
static_assert(!noexcept(std::declval<TRealTimeQueue<std::unique_ptr<int>>&>().try_push(std::unique_ptr<int>())));
static_assert(!noexcept(std::declval<TRealTimeQueue<std::unique_ptr<int>>&>().try_pop(std::declval<std::unique_ptr<int>&>())));

int main()
{
    // Empty: nothing to take, the item stays as it was; a wait ends at its
    // deadline
    {
        TRealTimeQueue<int> queue(4);
        int item = 7;
        check(!queue.try_pop(item) && item == 7, "empty: try_pop() takes nothing and leaves the item");
        const auto start = std::chrono::steady_clock::now();
        check(!queue.pop_waiting_for(item, std::chrono::milliseconds(5)) && item == 7, "empty: the wait ends without an item");
        check(std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(4), "empty: the wait lasted until its deadline");
    }

    // Full: try_push() says so, the item stays the caller's; one taken
    // makes room for one
    {
        TRealTimeQueue<std::unique_ptr<int>> queue(3);
        check(queue.capacity() >= 3, "full: the capacity holds at least what was asked");
        int pushed = 0;
        while (queue.try_push(std::make_unique<int>(pushed))) {
            ++pushed;
        }
        check(pushed == int(queue.capacity()) && queue.size_approx() == queue.capacity(), "full: as many as its capacity");
        std::unique_ptr<int> refused = std::make_unique<int>(99);
        check(!queue.try_push(std::move(refused)) && refused && *refused == 99, "full: try_push() refuses, the item stays the caller's");
        std::unique_ptr<int> first;
        check(queue.try_pop(first) && first && *first == 0, "full: the first in comes out first");
        check(queue.try_push(std::move(refused)), "full: one taken makes room for one");
    }

    // Two threads, 200000 items: in the order pushed, none lost, none twice.
    // The producer pushes without waiting and retries when full; the consumer
    // waits with a deadline
    {
        constexpr std::int64_t count = 200000;
        TRealTimeQueue<Pair> queue(64);
        std::atomic<std::int64_t> refusals{0};
        std::thread producer([&queue, &refusals] {
            for (std::int64_t i = 0; i < count; ++i) {
                while (!queue.try_push(Pair{i, 2 * i})) {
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
        check(!queue.try_pop(extra), "two threads: none twice, none left");
        std::printf("two threads: the producer found the queue full %lld times\n", static_cast<long long>(refusals.load()));
    }

    // push_waiting(): the producer waits while the queue is full, until the
    // consumer takes one
    {
        TRealTimeQueue<int> queue(1);
        int filled = 0;
        while (queue.try_push(int(filled))) {
            ++filled;
        }
        std::atomic<bool> pushed{false};
        std::thread producer([&queue, &pushed] {
            queue.push_waiting(42);
            pushed.store(true);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(!pushed.load(), "push_waiting(): waits while full");
        int item = -1;
        check(queue.try_pop(item) && item == 0, "push_waiting(): the consumer takes the first");
        producer.join();
        check(pushed.load(), "push_waiting(): then the waiting push goes in");
        bool last = false;
        while (queue.try_pop(item)) {
            last = item == 42;
        }
        check(last, "push_waiting(): its item comes last");
    }

    // The measurement: the highest fill after a push, the failed and the
    // waiting pushes; the consumer's pops do not lower the mark
    {
        TRealTimeQueue<int> queue(2);
        check(queue.high_water() == 0 && queue.failed_pushes() == 0 && queue.waited_pushes() == 0,
              "measurement: a new queue has none");
        check(queue.try_push(1) && queue.high_water() == 1, "measurement: one pushed, the mark is 1");
        check(queue.try_push(2) && queue.high_water() == 2, "measurement: two pushed, the mark is 2");
        check(!queue.try_push(3) && queue.failed_pushes() == 1, "measurement: a push on a full queue counts as failed");
        int item = 0;
        check(queue.try_pop(item) && queue.try_pop(item) && queue.high_water() == 2, "measurement: pops keep the mark");
        check(queue.try_push(4) && queue.high_water() == 2 && queue.failed_pushes() == 1,
              "measurement: a later lower fill keeps the mark");
        queue.push_waiting(5);
        check(queue.waited_pushes() == 0, "measurement: a push_waiting() with room does not count as waiting");
        std::thread producer([&queue] { queue.push_waiting(6); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        check(queue.try_pop(item), "measurement: the consumer makes room");
        producer.join();
        check(queue.waited_pushes() == 1 && queue.failed_pushes() == 1, "measurement: the push that waited counts once");
    }

    if (failures > 0) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
