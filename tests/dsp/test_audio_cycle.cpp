// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TAudioCycle::processed_in_previous() (TAudioCycle.h):
// none before, the same number, the next number, a gap, an earlier number.

#include "TAudioCycle.h"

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
    check(!TAudioCycle::processed_in_previous(std::nullopt, 0) && !TAudioCycle::processed_in_previous(std::nullopt, 42), "none before: the first cycle was not processed before");
    check(TAudioCycle::processed_in_previous(41, 41), "the same number counts (a late driver wakeup)");
    check(TAudioCycle::processed_in_previous(41, 42), "the next number: processed in the previous cycle");
    check(!TAudioCycle::processed_in_previous(41, 43) && !TAudioCycle::processed_in_previous(41, 1000), "a gap: not processed in the previous cycle");
    check(!TAudioCycle::processed_in_previous(41, 40), "an earlier number: not");
    check(TAudioCycle::processed_in_previous(UINT64_MAX - 1, UINT64_MAX), "the next number at the top of the range counts");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all audio cycle tests passed\n");
    return 0;
}
