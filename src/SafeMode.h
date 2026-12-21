// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QSettings>

// "Safe content only": every search asks its site for safe ratings where the
// site can be asked, and whatever comes back without a safe rating - an
// unknown one included - is hidden. Off by default.
namespace SafeMode {

inline bool enabled()
{
    return QSettings().value(QStringLiteral("safeOnly"), false).toBool();
}

inline void setEnabled(bool on)
{
    QSettings().setValue(QStringLiteral("safeOnly"), on);
}

} // namespace SafeMode
