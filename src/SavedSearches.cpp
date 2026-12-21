// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "SavedSearches.h"

#include <QSettings>
#include <QVariantMap>

namespace {

constexpr auto kKey = "savedSearches";

void store(const QVector<SavedSearches::Entry> &entries)
{
    QVariantList list;
    for (const auto &entry : entries) {
        QVariantMap map;
        map.insert(QStringLiteral("name"), entry.name);
        map.insert(QStringLiteral("query"), entry.query);
        map.insert(QStringLiteral("sources"), entry.sources);
        list.append(map);
    }
    QSettings().setValue(QLatin1String(kKey), list);
}

} // namespace

namespace SavedSearches {

QVector<Entry> all()
{
    QVector<Entry> entries;
    const QVariantList list = QSettings().value(QLatin1String(kKey)).toList();
    for (const QVariant &value : list) {
        const QVariantMap map = value.toMap();
        Entry entry{map.value(QStringLiteral("name")).toString().trimmed(),
                    map.value(QStringLiteral("query")).toString().trimmed(),
                    map.value(QStringLiteral("sources")).toStringList()};
        if (!entry.name.isEmpty())
            entries.append(entry);
    }
    return entries;
}

void save(const Entry &entry)
{
    Entry cleaned{entry.name.trimmed(), entry.query.trimmed(), entry.sources};
    if (cleaned.name.isEmpty())
        return;
    QVector<Entry> entries = all();
    for (Entry &existing : entries) {
        if (existing.name == cleaned.name) {
            existing = cleaned;
            store(entries);
            return;
        }
    }
    entries.append(cleaned);
    store(entries);
}

void remove(const QString &name)
{
    QVector<Entry> entries = all();
    entries.removeIf([&name](const Entry &entry) { return entry.name == name; });
    store(entries);
}

} // namespace SavedSearches
