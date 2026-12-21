// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "E621Source.h"
#include "../AppInfo.h"

#include <utility>
#include <QUrl>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

E621Source::E621Source(QString name, QString baseUrl)
    : m_name(std::move(name)), m_baseUrl(std::move(baseUrl))
{
}

QNetworkRequest E621Source::buildSearchRequest(const QString &tags, int page, int perPage) const
{
    QUrl url(m_baseUrl + QStringLiteral("/posts.json"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("tags"), queryValue(tags));
    query.addQueryItem(QStringLiteral("page"), QString::number(page));
    query.addQueryItem(QStringLiteral("limit"), QString::number(perPage));
    url.setQuery(query);

    QNetworkRequest req(url);
    // e621 requires a descriptive UA identifying the application; a generic
    // browser-looking UA gets requests throttled/blocked by their API rules.
    req.setHeader(QNetworkRequest::UserAgentHeader, blairqtUserAgent());
    return req;
}

static QStringList flattenTagCategories(const QJsonObject &tagsObj)
{
    QStringList all;
    for (auto it = tagsObj.constBegin(); it != tagsObj.constEnd(); ++it) {
        for (const QJsonValue &tag : it.value().toArray())
            all.append(tag.toString());
    }
    return all;
}

// e621 has answered in two ways. Until late 2026: {"posts": [...]}, each
// post with "file", "preview" and "sample" ({"url": ...}), tags by category
// and the score at the top. Since: a bare array, the files under "files"
// ("original" with "url", "preview" and "sample" with "jpg"/"webp"), tags as
// one list and the score under "stats". Both are read.
static QString fileAddress(const QJsonObject &part)
{
    for (const char *key : {"url", "jpg", "webp"}) {
        const QString value = part.value(QLatin1String(key)).toString();
        if (!value.isEmpty())
            return value;
    }
    return {};
}

QVector<Post> E621Source::parseSearchResponse(const QByteArray &data) const
{
    QVector<Post> posts;
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    QJsonArray arr;
    if (doc.isArray())
        arr = doc.array();
    else if (doc.isObject())
        arr = doc.object().value(QStringLiteral("posts")).toArray();
    else
        return posts;

    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        Post p;
        p.id = QString::number(o.value(QStringLiteral("id")).toInteger());
        p.sourceName = m_name;
        const QJsonValue tags = o.value(QStringLiteral("tags"));
        if (tags.isArray()) {
            for (const QJsonValue &tag : tags.toArray())
                p.tags.append(tag.toString());
        } else {
            p.tags = flattenTagCategories(tags.toObject());
        }
        p.rating = o.value(QStringLiteral("rating")).toString();
        const QJsonObject stats = o.value(QStringLiteral("stats")).toObject();
        const QJsonValue score = stats.contains(QStringLiteral("score")) ? stats.value(QStringLiteral("score"))
                                                                         : o.value(QStringLiteral("score"));
        // {"up", "down", "total"}, or the total alone.
        p.score = score.isObject() ? score.toObject().value(QStringLiteral("total")).toInt() : score.toInt();

        const QJsonObject files = o.value(QStringLiteral("files")).toObject();
        const auto part = [&](const char *now, const char *before) {
            const QJsonObject inFiles = files.value(QLatin1String(now)).toObject();
            return inFiles.isEmpty() ? o.value(QLatin1String(before)).toObject() : inFiles;
        };
        const QJsonObject file = part("original", "file");
        const QJsonObject preview = part("preview", "preview");
        const QJsonObject sample = part("sample", "sample");

        p.width = file.value(QStringLiteral("width")).toInt();
        p.height = file.value(QStringLiteral("height")).toInt();
        p.fileUrl = fileAddress(file);
        p.previewUrl = fileAddress(preview);
        p.sampleUrl = fileAddress(sample);
        const QString ext = files.value(QStringLiteral("meta")).toObject().value(QStringLiteral("ext")).toString();
        if (!ext.isEmpty())
            p.fileExtension = ext;

        const QJsonArray sources = o.value(QStringLiteral("sources")).toArray();
        if (!sources.isEmpty())
            p.artistSourceUrl = sources.first().toString();

        p.postPageUrl = m_baseUrl + QStringLiteral("/posts/") + p.id;

        if (p.previewUrl.isEmpty())
            p.previewUrl = p.sampleUrl.isEmpty() ? p.fileUrl : p.sampleUrl;
        if (!p.fileUrl.isEmpty() || !p.previewUrl.isEmpty())
            posts.append(p);
    }
    return posts;
}

QNetworkRequest E621Source::buildTagCategoriesRequest(const QStringList &tags) const
{
    if (tags.isEmpty())
        return QNetworkRequest();
    // One page holds them all: the API's largest page is 320 and posts carry
    // far fewer tags than that.
    const QStringList asked = tags.mid(0, 320);
    QUrl url(m_baseUrl + QStringLiteral("/tags.json"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("search[name]"), queryValue(asked.join(QLatin1Char(','))));
    query.addQueryItem(QStringLiteral("limit"), QString::number(asked.size()));
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, blairqtUserAgent());
    return req;
}

QHash<QString, QString> E621Source::parseTagCategories(const QByteArray &data) const
{
    // e621's numbers: 0 general, 1 artist, 2 contributor, 3 copyright,
    // 4 character, 5 species, 6 invalid, 7 meta, 8 lore.
    static const QHash<int, QString> kinds = {
        {0, QStringLiteral("general")}, {1, QStringLiteral("artist")}, {2, QStringLiteral("artist")},
        {3, QStringLiteral("copyright")}, {4, QStringLiteral("character")}, {5, QStringLiteral("species")},
        {7, QStringLiteral("meta")}, {8, QStringLiteral("lore")},
    };
    QHash<QString, QString> categories;
    for (const QJsonValue &v : QJsonDocument::fromJson(data).array()) {
        const QJsonObject o = v.toObject();
        const QString name = o.value(QStringLiteral("name")).toString();
        const QString kind = kinds.value(o.value(QStringLiteral("category")).toInt(-1));
        if (!name.isEmpty() && !kind.isEmpty())
            categories.insert(name, kind);
    }
    return categories;
}

QNetworkRequest E621Source::buildTagSuggestRequest(const QString &prefix) const
{
    QUrl url(m_baseUrl + QStringLiteral("/tags/autocomplete.json"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("search[name_matches]"), queryValue(prefix));
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, blairqtUserAgent());
    return req;
}

QStringList E621Source::parseTagSuggestions(const QByteArray &data) const
{
    QStringList tags;
    for (const QJsonValue &v : QJsonDocument::fromJson(data).array()) {
        const QString name = v.toObject().value(QStringLiteral("name")).toString();
        if (!name.isEmpty())
            tags.append(name);
    }
    return tags;
}
