// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests the thread role (TThreadRole.h) and TCrossThreadValue
// (TCrossThreadValue.h).
// - A thread's role is its own: set on one thread, None on another.
// - publish() and observe(): what the writer wrote before a publish is seen
//   by an observer that sees the published value (two threads, also under
//   TSan: the data is plain memory, ordered only by the value).
// - my_value() gives the writer its own value; add() counts from the writer.
// - store_before() and observe_after(): a value stored before its publishing
//   value's publish() is seen with it (two threads, also under TSan).
// - The role asserts fire in Debug when publish(), my_value(), add() or store_before()
//   run on a thread without the writer's role (a child process each).
// - The write permit (TCrossThreadHeldValue.h): only the owner hands over and
//   takes back; after the handover only the holder writes; a publishing value of
//   another permit of the same group asserts.
// - The held array (TCrossThreadHeldValue.h): every value starts at the
//   given initial value; operator[] gives each its own value; two arrays on
//   one permit both follow its handover.

#include "TCrossThreadHeldValue.h"
#include "TCrossThreadValue.h"
#include "TThreadRole.h"
#include "test_death.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

static void test_roles()
{
#ifdef NDEBUG
    t_set_thread_role(TThreadRole::GUI);
    check(t_thread_role() == TThreadRole::None, "roles: Release keeps no role");
    return;
#endif
    t_set_thread_role(TThreadRole::GUI);
    TThreadRole other = TThreadRole::GUI;
    std::thread thread([&] { other = t_thread_role(); });
    thread.join();
    check(t_thread_role() == TThreadRole::GUI && other == TThreadRole::None, "roles: a thread's role is its own");
    t_set_thread_role(TThreadRole::RT);
    check(t_thread_role() == TThreadRole::RT, "roles: set again, as the audio thread does every cycle");
    t_set_thread_role(TThreadRole::None);
}

// The writer fills plain data, then publishes how much; the observer reads
// only what it saw published
static void test_publish_and_observe()
{
    constexpr int Count = 200000;
    std::vector<int> data(Count, -1);
    TCrossThreadValue<int, TThreadRole::IO> written{0};
    long wrong = 0;

    std::thread writer([&] {
        t_set_thread_role(TThreadRole::IO);
        for (int i = 0; i < Count; ++i) {
            data[std::size_t(i)] = i * 3;
            written.publish(i + 1);
        }
        check(written.my_value() == Count, "values: my_value() gives the writer its own value");
    });
    std::thread observer([&] {
        t_set_thread_role(TThreadRole::GUI);
        int seen = 0;
        while (seen < Count) {
            const int now = written.observe();
            for (int i = seen; i < now; ++i) {
                wrong += data[std::size_t(i)] != i * 3;
            }
            seen = now;
        }
    });
    writer.join();
    observer.join();
    check(wrong == 0, "values: what the writer wrote before a publish is seen with it");
}

static void test_add()
{
    TCrossThreadValue<std::uint64_t, TThreadRole::RT> frames{0};
    std::thread audio([&] {
        t_set_thread_role(TThreadRole::RT);
        for (int cycle = 0; cycle < 1000; ++cycle) {
            frames.add(64);
        }
    });
    audio.join();
    check(frames.observe() == 64000, "values: add() counts on the writer's thread, observe() reads the sum");
}

// The writer stores a value before its publishing value's publish(); the
// observer that sees the publishing value sees the stored value
static void test_store_before_and_observe_after()
{
    constexpr int Count = 100000;
    TCrossThreadValue<int, TThreadRole::IO> stored{0};
    TCrossThreadValue<int, TThreadRole::IO> count{0};
    long wrong = 0;
    std::thread writer([&] {
        t_set_thread_role(TThreadRole::IO);
        for (int i = 1; i <= Count; ++i) {
            stored.store_before(count, i * 7);
            count.publish(i);
        }
    });
    std::thread observer([&] {
        int seen = 0;
        while (seen < Count) {
            const int now = count.observe();
            if (now > seen) {
                // The stored value is the one of now or a later round
                wrong += stored.observe_after(count) < now * 7;
                seen = now;
            }
        }
    });
    writer.join();
    observer.join();
    check(wrong == 0, "publishing value: a value stored before it is seen with its publish");
}

[[maybe_unused]] static bool exits_cleanly(void (*body)())
{
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        prctl(PR_SET_DUMPABLE, 0);
        std::freopen("/dev/null", "w", stderr);
        body();
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

[[maybe_unused]] static bool aborts(void (*body)())
{
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        // An abort is the expected outcome: no core dump, no assert text,
        // and not RealtimeSanitizer's stop (test_death.h)
        death_test_child_begins();
        prctl(PR_SET_DUMPABLE, 0);
        std::freopen("/dev/null", "w", stderr);
        body();
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

// A held array: its values, and two arrays that share one permit
static void test_held_array()
{
    struct Slots;
    t_set_thread_role(TThreadRole::IO);
    TCrossThreadWritePermit<Slots> permit(TThreadRole::IO, TThreadRole::RT);
    TCrossThreadHeldArray<std::int64_t, Slots> numbers(5, permit, -1);
    TCrossThreadHeldArray<std::uint32_t, Slots> frames(5, permit, 2048);

    bool initial = true;
    for (std::size_t i = 0; i < 5; ++i) {
        initial = initial && numbers[i].observe() == -1 && frames[i].observe() == 2048;
    }
    check(initial, "held array: every value starts at the initial value");

    for (std::size_t i = 0; i < 5; ++i) {
        numbers[i].publish(std::int64_t(i) * 10);
    }
    bool own = true;
    for (std::size_t i = 0; i < 5; ++i) {
        own = own && numbers[i].observe() == std::int64_t(i) * 10 && frames[i].observe() == 2048;
    }
    const TCrossThreadHeldArray<std::int64_t, Slots>& constNumbers = numbers;
    check(own && constNumbers[3].observe() == 30, "held array: operator[] gives each value its own, the other array untouched");

    // The holder writes both arrays, a value of one stored before a value of
    // the other's publish(); the owner sees both after it takes the permit back
    permit.hand_over();
    std::thread holder([&] {
        t_set_thread_role(TThreadRole::RT);
        frames[2].store_before(numbers[2], 1000);
        numbers[2].publish(77);
    });
    holder.join();
    permit.take_back();
    check(numbers[2].observe() == 77 && frames[2].observe_after(numbers[2]) == 1000,
          "held array: two arrays on one permit, written by the holder after the handover");
    t_set_thread_role(TThreadRole::None);

#ifndef NDEBUG
    check(aborts([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadWritePermit<Slots> permit(TThreadRole::IO, TThreadRole::RT);
              TCrossThreadHeldArray<std::int64_t, Slots> numbers(2, permit, 0);
              TCrossThreadHeldArray<std::uint32_t, Slots> frames(2, permit, 0);
              permit.hand_over();
              frames[1].publish(1);
          }),
          "held array: the owner writing the second array after the handover asserts");
#endif
}

static void test_role_asserts()
{
#ifdef NDEBUG
    std::printf("role asserts: skipped (no asserts in this build)\n");
#else
    check(aborts([] {
              t_set_thread_role(TThreadRole::GUI);
              TCrossThreadValue<int, TThreadRole::RT> value{0};
              value.publish(1);
          }),
          "role asserts: publish() from another role asserts");
    check(aborts([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadValue<int, TThreadRole::RT> value{0};
              (void)value.my_value();
          }),
          "role asserts: my_value() from another role asserts");
    check(aborts([] {
              TCrossThreadValue<int, TThreadRole::RT> value{0};
              (void)value.add(1);
          }),
          "role asserts: add() from a thread with no role asserts");
    check(!aborts([] {
              t_set_thread_role(TThreadRole::GUI);
              TCrossThreadValue<int, TThreadRole::RT> value{0};
              (void)value.observe();
          }),
          "role asserts: observe() from any thread does not");
    check(aborts([] {
              t_set_thread_role(TThreadRole::GUI);
              TCrossThreadValue<int, TThreadRole::RT> value{0};
              TCrossThreadValue<int, TThreadRole::RT> publishing{0};
              value.store_before(publishing, 1);
          }),
          "role asserts: store_before() from another role asserts");

    // The write permit
    struct Side;
    check(aborts([] {
              t_set_thread_role(TThreadRole::RT);
              TCrossThreadWritePermit<Side> permit(TThreadRole::IO, TThreadRole::RT);
              permit.hand_over();
          }),
          "permits: hand_over() from another role than the owner's asserts");
    check(aborts([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadWritePermit<Side> permit(TThreadRole::IO, TThreadRole::RT);
              permit.hand_over();
              t_set_thread_role(TThreadRole::RT);
              permit.take_back();
          }),
          "permits: take_back() from another role than the owner's asserts");
    check(aborts([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadWritePermit<Side> permit(TThreadRole::IO, TThreadRole::RT);
              TCrossThreadHeldValue<int, Side> value(permit, 0);
              permit.hand_over();
              value.publish(1);
          }),
          "permits: the owner writing after the handover asserts");
    check(exits_cleanly([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadWritePermit<Side> permit(TThreadRole::IO, TThreadRole::RT);
              TCrossThreadHeldValue<int, Side> value(permit, 0);
              value.publish(1);
              permit.hand_over();
              t_set_thread_role(TThreadRole::RT);
              value.publish(value.my_value() + 1);
              t_set_thread_role(TThreadRole::IO);
              permit.take_back();
              value.publish(3);
          }),
          "permits: the owner, then the holder, then the owner again write without an assert");
    check(aborts([] {
              t_set_thread_role(TThreadRole::IO);
              TCrossThreadWritePermit<Side> one(TThreadRole::IO, TThreadRole::RT);
              TCrossThreadWritePermit<Side> other(TThreadRole::IO, TThreadRole::RT);
              TCrossThreadHeldValue<int, Side> value(one, 0);
              TCrossThreadHeldValue<int, Side> publishing(other, 0);
              value.store_before(publishing, 1);
          }),
          "permits: a publishing value of another permit of the same group asserts");
#endif
}

int main()
{
    test_roles();
    test_publish_and_observe();
    test_add();
    test_store_before_and_observe_after();
    test_held_array();
    test_role_asserts();

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
