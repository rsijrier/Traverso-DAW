// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of cycle_follows() (TCycleFollows.h): none before, the same
// number, the next number, a gap, an earlier number.

#include "TCycleFollows.h"

#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

int main()
{
    check(!cycle_follows(std::nullopt, 0) && !cycle_follows(std::nullopt, 42), "none before: the first cycle does not follow");
    check(cycle_follows(41, 41), "the same number follows (a late driver wakeup)");
    check(cycle_follows(41, 42), "the next number follows");
    check(!cycle_follows(41, 43) && !cycle_follows(41, 1000), "a gap does not follow");
    check(!cycle_follows(41, 40), "an earlier number does not follow");
    check(cycle_follows(UINT64_MAX - 1, UINT64_MAX), "the next number at the top of the range follows");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all cycle follows tests passed\n");
    return 0;
}
