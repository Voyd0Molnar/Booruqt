// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// Searches kept under a name: the tags and the sources they ran on, so
// "neon_genesis_evangelion -comic" on three boorus is one click away.
// Stored in the settings, in the order they were saved.
namespace SavedSearches {

struct Entry {
    QString name;
    QString query;
    QStringList sources;
};

QVector<Entry> all();

// Saving under a name that exists replaces that entry in place.
void save(const Entry &entry);
void remove(const QString &name);

} // namespace SavedSearches
