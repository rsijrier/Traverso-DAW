// SPDX-FileCopyrightText: 2026 Remon Sijrier
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "TPanLaw.h"

#include <QString>

// What it is for: the pan law's name in the project file (Project/Properties,
// "panlaw"), and back.
//
// Why here and not in dsp: this is project-file serialisation and needs Qt
// (QString); the law itself (TPanLaw.h, pan_gains()) stays plain C++ in dsp.
//
// A missing or unknown name is Legacy: an older project keeps how it sounded.
QString pan_law_name(TPanLaw law);
TPanLaw pan_law_from_name(const QString& name);
