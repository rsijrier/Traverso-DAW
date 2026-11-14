// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// Headless test of the pan law's name in the project file
// (TPanLawName.h): the names, and that a missing or unknown name is Legacy,
// so an older project keeps how it sounded.

#include "TPanLawName.h"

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
    check(pan_law_name(TPanLaw::EqualPower) == "equalpower" && pan_law_name(TPanLaw::Legacy) == "legacy",
          "the law's names in the project file");
    check(pan_law_from_name("equalpower") == TPanLaw::EqualPower, "equalpower reads back");
    check(pan_law_from_name("legacy") == TPanLaw::Legacy, "legacy reads back");
    check(pan_law_from_name(QString()) == TPanLaw::Legacy, "no pan law in the file: Legacy");
    check(pan_law_from_name("something else") == TPanLaw::Legacy, "an unknown pan law: Legacy");

    if (failures) {
        std::printf("%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all pan law name tests passed\n");
    return 0;
}
