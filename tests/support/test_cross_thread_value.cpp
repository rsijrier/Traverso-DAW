// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Tests the thread role (TThreadRole.h) and TCrossThreadValue
// (TCrossThreadValue.h).
// - A thread's role is its own: set on one thread, None on another.
// - publish() and observe(): what the writer wrote before a publish is seen
//   by an observer that sees the published value (two threads, also under
//   TSan: the data is plain memory, ordered only by the value).
// - own() gives the writer its own value; add() counts from the writer.
// - The role asserts fire in Debug when publish(), own() or add() run on a
//   thread without the writer's role (a child process each).

#include "TCrossThreadValue.h"
#include "TThreadRole.h"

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
    t_set_thread_role(TThreadRole::Gui);
    check(t_thread_role() == TThreadRole::None, "roles: Release keeps no role");
    return;
#endif
    t_set_thread_role(TThreadRole::Gui);
    TThreadRole other = TThreadRole::Gui;
    std::thread thread([&] { other = t_thread_role(); });
    thread.join();
    check(t_thread_role() == TThreadRole::Gui && other == TThreadRole::None, "roles: a thread's role is its own");
    t_set_thread_role(TThreadRole::Rt);
    check(t_thread_role() == TThreadRole::Rt, "roles: set again, as the audio thread does every cycle");
    t_set_thread_role(TThreadRole::None);
}

// The writer fills plain data, then publishes how much; the observer reads
// only what it saw published
static void test_publish_and_observe()
{
    constexpr int Count = 200000;
    std::vector<int> data(Count, -1);
    TCrossThreadValue<int, TThreadRole::Io> written{0};
    long wrong = 0;

    std::thread writer([&] {
        t_set_thread_role(TThreadRole::Io);
        for (int i = 0; i < Count; ++i) {
            data[std::size_t(i)] = i * 3;
            written.publish(i + 1);
        }
        check(written.own() == Count, "values: own() gives the writer its own value");
    });
    std::thread observer([&] {
        t_set_thread_role(TThreadRole::Gui);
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
    TCrossThreadValue<std::uint64_t, TThreadRole::Rt> frames{0};
    std::thread audio([&] {
        t_set_thread_role(TThreadRole::Rt);
        for (int cycle = 0; cycle < 1000; ++cycle) {
            frames.add(64);
        }
    });
    audio.join();
    check(frames.observe() == 64000, "values: add() counts on the writer's thread, observe() reads the sum");
}

[[maybe_unused]] static bool aborts(void (*body)())
{
    std::fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        // An abort is the expected outcome: no core dump, no assert text
        prctl(PR_SET_DUMPABLE, 0);
        std::freopen("/dev/null", "w", stderr);
        body();
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

static void test_role_asserts()
{
#ifdef NDEBUG
    std::printf("role asserts: skipped (no asserts in this build)\n");
#else
    check(aborts([] {
              t_set_thread_role(TThreadRole::Gui);
              TCrossThreadValue<int, TThreadRole::Rt> value{0};
              value.publish(1);
          }),
          "role asserts: publish() from another role asserts");
    check(aborts([] {
              t_set_thread_role(TThreadRole::Io);
              TCrossThreadValue<int, TThreadRole::Rt> value{0};
              (void)value.own();
          }),
          "role asserts: own() from another role asserts");
    check(aborts([] {
              TCrossThreadValue<int, TThreadRole::Rt> value{0};
              (void)value.add(1);
          }),
          "role asserts: add() from a thread with no role asserts");
    check(!aborts([] {
              t_set_thread_role(TThreadRole::Gui);
              TCrossThreadValue<int, TThreadRole::Rt> value{0};
              (void)value.observe();
          }),
          "role asserts: observe() from any thread does not");
#endif
}

int main()
{
    test_roles();
    test_publish_and_observe();
    test_add();
    test_role_asserts();

    std::printf("%s\n", failures == 0 ? "all ok" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
