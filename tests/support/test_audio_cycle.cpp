// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of TAudioCycle::continues() (TAudioCycle.h): the first call,
// the same number, the next number, a gap, an earlier number, the top of the
// range; each call remembers its cycle for the next.

#include "TAudioCycle.h"

#include <cstdint>
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char* what)
{
    std::printf("%s: %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) {
        ++failures;
    }
}

// A TAudioCycle that last processed cycle
static TAudioCycle processed_in(cycle_t cycle)
{
    TAudioCycle audioCycle;
    audioCycle.continues(cycle);
    return audioCycle;
}

int main()
{
    {
        TAudioCycle first;
        TAudioCycle other;
        check(!first.continues(0) && !other.continues(42), "the first call: not processed before");
    }
    {
        TAudioCycle audioCycle = processed_in(41);
        check(audioCycle.continues(41), "the same number counts (a late driver wakeup)");
    }
    {
        TAudioCycle audioCycle = processed_in(41);
        check(audioCycle.continues(42), "the next number: processed in the previous cycle");
    }
    {
        TAudioCycle gap = processed_in(41);
        TAudioCycle far = processed_in(41);
        check(!gap.continues(43) && !far.continues(1000), "a gap: not processed in the previous cycle");
    }
    {
        TAudioCycle audioCycle = processed_in(41);
        check(!audioCycle.continues(40), "an earlier number: not");
    }
    {
        TAudioCycle audioCycle = processed_in(UINT64_MAX - 1);
        check(audioCycle.continues(UINT64_MAX), "the next number at the top of the range counts");
    }
    {
        // 41, a gap to 43, then 44: the gap breaks it once, 44 follows 43
        TAudioCycle audioCycle = processed_in(41);
        const bool afterGap = audioCycle.continues(43);
        const bool afterThat = audioCycle.continues(44);
        check(!afterGap && afterThat, "each call remembers its cycle, also after a gap");
    }

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all audio cycle tests passed\n");
    return 0;
}
