// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once

#include <QString>
#include <QStringList>

#include <functional>

// Moves files to the system's trash.
namespace FileTrash {

// Returns the files that are still where they were: there is no trash for
// their drive, or no permission.
QStringList moveToTrash(const QStringList &paths);

// The tests must not fill the trash of whoever runs them. The function gets
// one path and says whether it took the file; an empty one restores the
// system's trash.
void replaceForTests(std::function<bool(const QString &)> trash);

} // namespace FileTrash
