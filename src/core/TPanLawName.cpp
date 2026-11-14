// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TPanLawName.h"

QString pan_law_name(TPanLaw law)
{
    return law == TPanLaw::EqualPower ? QStringLiteral("equalpower") : QStringLiteral("legacy");
}

TPanLaw pan_law_from_name(const QString& name)
{
    return name == QLatin1String("equalpower") ? TPanLaw::EqualPower : TPanLaw::Legacy;
}
