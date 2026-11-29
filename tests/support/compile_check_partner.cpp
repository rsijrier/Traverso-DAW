// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

// A compile check of the partner verbs (TCrossThreadValue.h,
// TCrossThreadHeldValue.h): a value rides only on a partner with the same
// writer. ctest builds it five times: with PARTNER_OK it must compile (so
// the file itself is right); each other variant must fail on the partner
// call (observe_via() or stage() with a partner of another group or role).

#include "TCrossThreadHeldValue.h"
#include "TCrossThreadValue.h"

struct SideA;
struct SideB;

int main()
{
    TCrossThreadWritePermit<SideA> permitA(TThreadRole::Io, TThreadRole::Rt);
    TCrossThreadWritePermit<SideB> permitB(TThreadRole::Io, TThreadRole::Rt);
    TCrossThreadHeldValue<int, SideA> value(permitA, 0);
    TCrossThreadHeldValue<int, SideA> sameSide(permitA, 0);
    TCrossThreadHeldValue<int, SideB> otherSide(permitB, 0);
    TCrossThreadValue<int, TThreadRole::Io> io{0};
    TCrossThreadValue<int, TThreadRole::Io> sameRole{0};
    TCrossThreadValue<int, TThreadRole::Rt> otherRole{0};
    (void)sameSide;
    (void)otherSide;
    (void)sameRole;
    (void)otherRole;
#if defined(PARTNER_OK)
    (void)value.observe_via(sameSide);
    value.stage(1, sameSide);
    (void)io.observe_via(sameRole);
    io.stage(1, sameRole);
#elif defined(PARTNER_OBSERVE_OTHER_GROUP)
    (void)value.observe_via(otherSide);
#elif defined(PARTNER_STAGE_OTHER_GROUP)
    value.stage(1, otherSide);
#elif defined(PARTNER_OBSERVE_OTHER_ROLE)
    (void)io.observe_via(otherRole);
#elif defined(PARTNER_STAGE_OTHER_ROLE)
    io.stage(1, otherRole);
#endif
    return 0;
}
