// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "ISource.h"

// Danbooru-flavor API: posts.json?tags=...&page=N&limit=M
// Covers: Danbooru itself, and any Danbooru-engine mirror.
class DanbooruSource : public ISource {
public:
    DanbooruSource(QString name, QString baseUrl);

    QString name() const override { return m_name; }
    QString flavor() const override { return QStringLiteral("danbooru"); }
    QString baseUrl() const override { return m_baseUrl; }

    QNetworkRequest buildSearchRequest(const QString &tags, int page, int perPage) const override;
    QVector<Post> parseSearchResponse(const QByteArray &data) const override;
    // Verified live: "rating:g" does not count toward the two-tag limit of
    // an account without a login. Danbooru's "s" is "sensitive", not safe.
    QString safeOnlyTerms() const override { return QStringLiteral("rating:g"); }
    bool isSafePost(const Post &post) const override
    {
        const QString r = post.rating.trimmed().toLower();
        return r == QStringLiteral("g") || r == QStringLiteral("general");
    }

    QNetworkRequest buildTagSuggestRequest(const QString &prefix) const override;
    QStringList parseTagSuggestions(const QByteArray &data) const override;

private:
    QString m_name;
    QString m_baseUrl;
};
