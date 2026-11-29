// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// A compile check of store_before() and observe_after() (TCrossThreadValue.h,
// TCrossThreadHeldValue.h): a value is carried only by a publishing value with the same
// writer. ctest builds it five times: with PUBLISHING_VALUE_OK it must compile (so
// the file itself is right); each other variant must fail on the call
// (observe_after() or store_before() with a publishing value of another group or role).

#include "TCrossThreadHeldValue.h"
#include "TCrossThreadValue.h"

struct SideA;
struct SideB;

int main()
{
    TCrossThreadWritePermit<SideA> permitA(TThreadRole::IO, TThreadRole::RT);
    TCrossThreadWritePermit<SideB> permitB(TThreadRole::IO, TThreadRole::RT);
    TCrossThreadHeldValue<int, SideA> value(permitA, 0);
    TCrossThreadHeldValue<int, SideA> sameSide(permitA, 0);
    TCrossThreadHeldValue<int, SideB> otherSide(permitB, 0);
    TCrossThreadValue<int, TThreadRole::IO> io{0};
    TCrossThreadValue<int, TThreadRole::IO> sameRole{0};
    TCrossThreadValue<int, TThreadRole::RT> otherRole{0};
    (void)sameSide;
    (void)otherSide;
    (void)sameRole;
    (void)otherRole;
#if defined(PUBLISHING_VALUE_OK)
    (void)value.observe_after(sameSide);
    value.store_before(sameSide, 1);
    (void)io.observe_after(sameRole);
    io.store_before(sameRole, 1);
#elif defined(PUBLISHING_VALUE_OBSERVE_OTHER_GROUP)
    (void)value.observe_after(otherSide);
#elif defined(PUBLISHING_VALUE_STORE_OTHER_GROUP)
    value.store_before(otherSide, 1);
#elif defined(PUBLISHING_VALUE_OBSERVE_OTHER_ROLE)
    (void)io.observe_after(otherRole);
#elif defined(PUBLISHING_VALUE_STORE_OTHER_ROLE)
    io.store_before(otherRole, 1);
#endif
    return 0;
}
