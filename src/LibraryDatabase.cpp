// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "LibraryDatabase.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QDateTime>
#include <QJsonObject>
#include <QJsonDocument>
#include <QDebug>
#include <QStringList>
#include <QUrl>
#include <QRegularExpression>
#include <QSet>

namespace {

// Everything a post's row holds.
constexpr auto kPostColumns = "id, source, post_id, file_path, file_url, preview_url, rating, score, width, height, "
                              "source_url, post_page_url, tags, downloaded_at, original_tags, tag_categories";

constexpr int kSchemaVersion = 2;
// See LibraryDatabase::cappedTagCount().
constexpr int kTagCountCap = 1000;

QString escapeLike(QString value)
{
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('%'), QStringLiteral("\\%"));
    value.replace(QLatin1Char('_'), QStringLiteral("\\_"));
    return value;
}

// Search terms, each once: post_tags matches without case, so "Solo solo"
// would otherwise count twice and never be satisfied.
QStringList distinctTerms(const QString &tagQuery)
{
    QStringList terms;
    QStringList seen;
    for (const QString &term : tagQuery.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const QString lower = term.toLower();
        if (seen.contains(lower))
            continue;
        seen.append(lower);
        terms.append(term);
    }
    return terms;
}

Post postFromQuery(const QSqlQuery &q)
{
    Post p;
    p.libraryId = q.value(QStringLiteral("id")).toLongLong();
    p.sourceName = q.value(QStringLiteral("source")).toString();
    p.id = q.value(QStringLiteral("post_id")).toString();
    p.localFilePath = q.value(QStringLiteral("file_path")).toString();
    p.fileUrl = q.value(QStringLiteral("file_url")).toString();
    p.previewUrl = QUrl::fromLocalFile(p.localFilePath).toString();
    p.rating = q.value(QStringLiteral("rating")).toString();
    p.score = q.value(QStringLiteral("score")).toInt();
    p.width = q.value(QStringLiteral("width")).toInt();
    p.height = q.value(QStringLiteral("height")).toInt();
    p.artistSourceUrl = q.value(QStringLiteral("source_url")).toString();
    p.postPageUrl = q.value(QStringLiteral("post_page_url")).toString();
    p.tags = q.value(QStringLiteral("tags")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QJsonObject kinds = QJsonDocument::fromJson(q.value(QStringLiteral("tag_categories")).toByteArray()).object();
    for (auto it = kinds.constBegin(); it != kinds.constEnd(); ++it)
        p.tagCategories.insert(it.key(), it.value().toString());
    return p;
}

} // namespace

LibraryDatabase::LibraryDatabase()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);

    // A unique connection name (rather than the default "qt_sql_default_connection")
    // so this doesn't collide if the app ever opens a second QSqlDatabase elsewhere.
    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("blairqt_library"));
    m_db.setDatabaseName(dir + QStringLiteral("/library.sqlite3"));

    if (!m_db.open()) {
        qWarning() << "LibraryDatabase: failed to open" << m_db.databaseName() << m_db.lastError().text();
        return;
    }

    ensureSchema();
}

LibraryDatabase::~LibraryDatabase()
{
    if (m_db.isOpen())
        m_db.close();
}

bool LibraryDatabase::isOpen() const
{
    return m_db.isOpen();
}

void LibraryDatabase::ensureSchema()
{
    QSqlQuery q(m_db);

    q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS posts ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  source TEXT NOT NULL,"
        "  post_id TEXT NOT NULL,"
        "  file_path TEXT NOT NULL UNIQUE,"
        "  file_url TEXT,"
        "  preview_url TEXT,"
        "  rating TEXT,"
        "  score INTEGER,"
        "  width INTEGER,"
        "  height INTEGER,"
        "  source_url TEXT,"
        "  post_page_url TEXT,"
        "  tags TEXT,"
        "  downloaded_at TEXT NOT NULL,"
        "  original_tags TEXT,"
        "  tag_categories TEXT"
        ")"));

    // Added after schema 2 without a version bump: the column is optional
    // for every older reader, which simply does not see it.
    // tag_categories likewise (1.3.0): a JSON object, tag -> kind.
    bool hasOriginalTags = false;
    bool hasTagCategories = false;
    q.exec(QStringLiteral("PRAGMA table_info(posts)"));
    while (q.next()) {
        if (q.value(1).toString() == QStringLiteral("original_tags"))
            hasOriginalTags = true;
        if (q.value(1).toString() == QStringLiteral("tag_categories"))
            hasTagCategories = true;
    }
    q.finish();
    if (!hasOriginalTags && !q.exec(QStringLiteral("ALTER TABLE posts ADD COLUMN original_tags TEXT")))
        qWarning() << "LibraryDatabase: adding original_tags failed:" << q.lastError().text();
    if (!hasTagCategories && !q.exec(QStringLiteral("ALTER TABLE posts ADD COLUMN tag_categories TEXT")))
        qWarning() << "LibraryDatabase: adding tag_categories failed:" << q.lastError().text();

    // Entries of files that went to the trash; see trashPost(). The columns
    // of posts, less its constraints.
    const QStringList trash = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS trashed_posts ("
                       "  id INTEGER, source TEXT, post_id TEXT, file_path TEXT PRIMARY KEY, file_url TEXT,"
                       "  preview_url TEXT, rating TEXT, score INTEGER, width INTEGER, height INTEGER,"
                       "  source_url TEXT, post_page_url TEXT, tags TEXT, downloaded_at TEXT,"
                       "  original_tags TEXT, tag_categories TEXT, trashed_at TEXT NOT NULL)"),
        QStringLiteral("DELETE FROM trashed_posts WHERE julianday(trashed_at) < julianday('now') - %1").arg(kTrashDays),
    };
    for (const QString &statement : trash) {
        if (!q.exec(statement))
            qWarning() << "LibraryDatabase: trash table:" << q.lastError().text();
    }

    q.exec(QStringLiteral("PRAGMA user_version"));
    const int version = q.next() ? q.value(0).toInt() : 0;
    // A statement still open keeps tables locked, and the migration below
    // drops one.
    q.finish();
    if (version < kSchemaVersion) {
        if (!migrateToTagTable())
            qWarning() << "LibraryDatabase: migration to schema" << kSchemaVersion << "failed";
    }
}

bool LibraryDatabase::migrateToTagTable()
{
    if (!m_db.transaction())
        return false;

    QSqlQuery q(m_db);
    // NOCASE: "Solo" and "solo" are one tag, as they are for the blacklist.
    // The primary key also serves "posts having tag X" lookups.
    const QStringList statements = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS post_tags ("
                       "  post_id INTEGER NOT NULL,"
                       "  tag TEXT NOT NULL COLLATE NOCASE,"
                       "  PRIMARY KEY (tag, post_id)"
                       ") WITHOUT ROWID"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS post_tags_by_post ON post_tags(post_id)"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS posts_by_source_post ON posts(source, post_id)"),
        QStringLiteral("DROP TRIGGER IF EXISTS posts_ai"),
        QStringLiteral("DROP TRIGGER IF EXISTS posts_ad"),
        QStringLiteral("DROP TRIGGER IF EXISTS posts_au"),
        QStringLiteral("DROP TABLE IF EXISTS posts_fts"),
        QStringLiteral("DELETE FROM post_tags"),
    };
    for (const QString &statement : statements) {
        if (!q.exec(statement)) {
            qWarning() << "LibraryDatabase: migration step failed:" << statement << q.lastError().text();
            m_db.rollback();
            return false;
        }
    }

    // Fill post_tags from the tags every existing post already carries.
    QSqlQuery rows(m_db);
    if (!rows.exec(QStringLiteral("SELECT id, tags FROM posts"))) {
        m_db.rollback();
        return false;
    }
    while (rows.next()) {
        if (!replaceTags(rows.value(0).toLongLong(), rows.value(1).toString())) {
            m_db.rollback();
            return false;
        }
    }

    if (!q.exec(QStringLiteral("PRAGMA user_version = %1").arg(kSchemaVersion))) {
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}

bool LibraryDatabase::replaceTags(qint64 rowId, const QString &tags)
{
    QSqlQuery remove(m_db);
    remove.prepare(QStringLiteral("DELETE FROM post_tags WHERE post_id = :post_id"));
    remove.bindValue(QStringLiteral(":post_id"), rowId);
    if (!remove.exec()) {
        qWarning() << "LibraryDatabase: clearing tags failed:" << remove.lastError().text();
        return false;
    }

    QSqlQuery insert(m_db);
    // OR IGNORE: the same tag twice (or in two cases) is one row.
    insert.prepare(QStringLiteral("INSERT OR IGNORE INTO post_tags (post_id, tag) VALUES (:post_id, :tag)"));
    for (const QString &tag : tags.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        insert.bindValue(QStringLiteral(":post_id"), rowId);
        insert.bindValue(QStringLiteral(":tag"), tag);
        if (!insert.exec()) {
            qWarning() << "LibraryDatabase: inserting tag failed:" << insert.lastError().text();
            return false;
        }
    }
    return true;
}

void LibraryDatabase::addOrUpdatePost(const Post &post, const QString &filePath)
{
    if (!m_db.isOpen())
        return;

    const QString tags = post.tags.join(QLatin1Char(' '));

    if (!m_db.transaction()) {
        qWarning() << "LibraryDatabase: could not start a transaction:" << m_db.lastError().text();
        return;
    }

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO posts (source, post_id, file_path, file_url, preview_url, rating, score, "
        "                   width, height, source_url, post_page_url, tags, downloaded_at, tag_categories) "
        "VALUES (:source, :post_id, :file_path, :file_url, :preview_url, :rating, :score, "
        "        :width, :height, :source_url, :post_page_url, :tags, :downloaded_at, :tag_categories) "
        "ON CONFLICT(file_path) DO UPDATE SET "
        "  source=excluded.source, post_id=excluded.post_id, file_url=excluded.file_url, "
        "  preview_url=excluded.preview_url, rating=excluded.rating, score=excluded.score, "
        "  width=excluded.width, height=excluded.height, source_url=excluded.source_url, "
        "  post_page_url=excluded.post_page_url, downloaded_at=excluded.downloaded_at, "
        // Kinds known once stay known when a later download has none.
        "  tag_categories=COALESCE(excluded.tag_categories, posts.tag_categories), "
        // Tags the user edited stay; what the site says now becomes the
        // originals they can go back to.
        "  tags=CASE WHEN posts.original_tags IS NULL THEN excluded.tags ELSE posts.tags END, "
        "  original_tags=CASE WHEN posts.original_tags IS NULL THEN NULL ELSE excluded.tags END"));

    q.bindValue(QStringLiteral(":source"), post.sourceName);
    q.bindValue(QStringLiteral(":post_id"), post.id);
    q.bindValue(QStringLiteral(":file_path"), filePath);
    q.bindValue(QStringLiteral(":file_url"), post.fileUrl);
    q.bindValue(QStringLiteral(":preview_url"), post.previewUrl);
    q.bindValue(QStringLiteral(":rating"), post.rating);
    q.bindValue(QStringLiteral(":score"), post.score);
    q.bindValue(QStringLiteral(":width"), post.width);
    q.bindValue(QStringLiteral(":height"), post.height);
    q.bindValue(QStringLiteral(":source_url"), post.artistSourceUrl);
    q.bindValue(QStringLiteral(":post_page_url"), post.postPageUrl);
    q.bindValue(QStringLiteral(":tags"), tags);
    q.bindValue(QStringLiteral(":downloaded_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (post.tagCategories.isEmpty()) {
        q.bindValue(QStringLiteral(":tag_categories"), QVariant(QMetaType::fromType<QString>()));
    } else {
        QJsonObject kinds;
        for (auto it = post.tagCategories.constBegin(); it != post.tagCategories.constEnd(); ++it)
            kinds.insert(it.key(), it.value());
        q.bindValue(QStringLiteral(":tag_categories"),
                    QString::fromUtf8(QJsonDocument(kinds).toJson(QJsonDocument::Compact)));
    }

    if (!q.exec()) {
        qWarning() << "LibraryDatabase: insert failed:" << q.lastError().text();
        m_db.rollback();
        return;
    }

    // An upsert that updated an existing row reports no new rowid, so look
    // the row up by the key it was matched on.
    QSqlQuery idQuery(m_db);
    idQuery.prepare(QStringLiteral("SELECT id, tags FROM posts WHERE file_path = :file_path"));
    idQuery.bindValue(QStringLiteral(":file_path"), filePath);
    if (!idQuery.exec() || !idQuery.next()) {
        qWarning() << "LibraryDatabase: inserted row not found:" << idQuery.lastError().text();
        m_db.rollback();
        return;
    }

    if (!replaceTags(idQuery.value(0).toLongLong(), idQuery.value(1).toString())) {
        m_db.rollback();
        return;
    }
    m_db.commit();
}

QVector<Post> LibraryDatabase::search(const QString &tagQuery, int limit, qint64 beforeId,
                                      const QString &dirFilter, bool includeSubdirs,
                                      Sort sort, int offset, quint32 seed,
                                      const QString &tagPrefix) const
{
    QVector<Post> results;
    if (!m_db.isOpen())
        return results;

    // "-tag" leaves out the posts that have the tag. A few real tags begin
    // with "-" too ("-_-"); one the library knows is searched for as it is.
    QStringList terms;
    QStringList excluded;
    for (const QString &term : distinctTerms(tagQuery.trimmed())) {
        // A "-" whose tag is still to come asks for nothing yet.
        if (term == QLatin1String("-") && cappedTagCount(term) == 0)
            continue;
        if (term.size() > 1 && term.startsWith(QLatin1Char('-')) && cappedTagCount(term) == 0)
            excluded.append(term.mid(1));
        else
            terms.append(term);
    }

    // The folder as a prefix ending in "/", so "/lib" does not match "/library".
    QString dirPrefix;
    if (!dirFilter.isEmpty()) {
        dirPrefix = QDir::cleanPath(dirFilter);
        if (!dirPrefix.endsWith(QLatin1Char('/')))
            dirPrefix += QLatin1Char('/');
    }

    // With tags, the search walks the rows of one of them - the rarest, so
    // the walk is short - newest post first, and keeps the posts that also
    // have every other term. post_tags is keyed (tag, post_id), so for one
    // tag its rows already come in post order: a page is read off the top
    // without collecting and sorting every match first. Starting from the
    // rarest matters as much: a common tag in front would be walked row by
    // row in search of the few posts that also carry the rare one.
    QStringList ordered = terms;
    if (ordered.size() > 1) {
        int rarest = 0;
        int rarestCount = -1;
        for (int i = 0; i < ordered.size(); ++i) {
            const int uses = cappedTagCount(ordered.at(i));
            if (rarestCount < 0 || uses < rarestCount) {
                rarest = i;
                rarestCount = uses;
            }
        }
        ordered.move(rarest, 0);
    }

    // Without tags the id is the posts table's own; with them it is read
    // from the tag row the walk is on.
    const QString idColumn = ordered.isEmpty() ? QStringLiteral("posts.id") : QStringLiteral("first.post_id");

    QStringList where;
    if (!ordered.isEmpty())
        where << QStringLiteral("first.tag = :tag0");
    const bool keyed = sort == Sort::Newest;
    if (keyed && beforeId > 0)
        where << idColumn + QStringLiteral(" < :before_id");
    for (int i = 1; i < ordered.size(); ++i) {
        where << QStringLiteral("EXISTS (SELECT 1 FROM post_tags WHERE tag = :tag%1 AND post_id = first.post_id)")
                     .arg(i);
    }
    if (!excluded.isEmpty()) {
        // Collected once for all the tags. Asking for each tag at each post
        // took a minute with a long blacklist pasted into the filter.
        QStringList names;
        for (int i = 0; i < excluded.size(); ++i)
            names << QStringLiteral(":not%1").arg(i);
        where << idColumn + QStringLiteral(" NOT IN (SELECT post_id FROM post_tags WHERE tag IN (")
                     + names.join(QLatin1Char(',')) + QStringLiteral("))");
    }
    if (!tagPrefix.isEmpty()) {
        where << idColumn + QStringLiteral(" IN (SELECT post_id FROM post_tags WHERE tag LIKE :tag_prefix ESCAPE '\\')");
    }
    if (!dirPrefix.isEmpty()) {
        // substr() instead of LIKE: LIKE ignores ASCII case, and on Linux
        // "Art/" and "art/" are different folders. Both sides without "//":
        // files downloaded into a folder set as "/pictures/" were stored so.
        where << QStringLiteral("substr(replace(posts.file_path, '//', '/'), 1, length(replace(:dir_a, '//', '/')))"
                                " = replace(:dir_b, '//', '/')");
        if (!includeSubdirs) {
            where << QStringLiteral("instr(substr(replace(posts.file_path, '//', '/'),"
                                    " length(replace(:dir_c, '//', '/')) + 1), '/') = 0");
        }
    }

    // CROSS JOIN fixes the order of the two tables: SQLite would otherwise be
    // free to start from posts and look every one of them up in post_tags.
    QString sql = ordered.isEmpty()
        ? QStringLiteral("SELECT posts.* FROM posts")
        : QStringLiteral("SELECT posts.* FROM post_tags AS first CROSS JOIN posts ON posts.id = first.post_id");
    if (!where.isEmpty())
        sql += QStringLiteral(" WHERE ") + where.join(QStringLiteral(" AND "));
    switch (sort) {
    case Sort::Newest:
        sql += QStringLiteral(" ORDER BY ") + idColumn + QStringLiteral(" DESC");
        break;
    case Sort::Oldest:
        sql += QStringLiteral(" ORDER BY ") + idColumn + QStringLiteral(" ASC");
        break;
    case Sort::Score:
        sql += QStringLiteral(" ORDER BY COALESCE(posts.score, 0) DESC, ") + idColumn + QStringLiteral(" DESC");
        break;
    case Sort::Resolution:
        sql += QStringLiteral(" ORDER BY COALESCE(posts.width, 0) * COALESCE(posts.height, 0) DESC, ")
            + idColumn + QStringLiteral(" DESC");
        break;
    case Sort::Random:
        // A square modulo a prime scatters the ids however small they or the
        // seed are; the same seed gives the same order on every page. Both
        // factors stay below 2^31, so the product fits SQLite's integers.
        sql += QStringLiteral(" ORDER BY ((%1 * 48271 + :seed_a) % 2147483647)"
                              " * ((%1 * 48271 + :seed_b) % 2147483647) % 2147483647, %1").arg(idColumn);
        break;
    }
    sql += QStringLiteral(" LIMIT :limit");
    if (!keyed)
        sql += QStringLiteral(" OFFSET :offset");

    QSqlQuery q(m_db);
    q.prepare(sql);
    if (keyed && beforeId > 0)
        q.bindValue(QStringLiteral(":before_id"), beforeId);
    if (!keyed)
        q.bindValue(QStringLiteral(":offset"), qMax(0, offset));
    if (sort == Sort::Random) {
        q.bindValue(QStringLiteral(":seed_a"), qint64(seed));
        q.bindValue(QStringLiteral(":seed_b"), qint64(seed));
    }
    if (!tagPrefix.isEmpty())
        q.bindValue(QStringLiteral(":tag_prefix"), escapeLike(tagPrefix) + QLatin1Char('%'));
    for (int i = 0; i < ordered.size(); ++i)
        q.bindValue(QStringLiteral(":tag%1").arg(i), ordered.at(i));
    for (int i = 0; i < excluded.size(); ++i)
        q.bindValue(QStringLiteral(":not%1").arg(i), excluded.at(i));
    if (!dirPrefix.isEmpty()) {
        q.bindValue(QStringLiteral(":dir_a"), dirPrefix);
        q.bindValue(QStringLiteral(":dir_b"), dirPrefix);
        if (!includeSubdirs)
            q.bindValue(QStringLiteral(":dir_c"), dirPrefix);
    }
    q.bindValue(QStringLiteral(":limit"), limit);

    if (!q.exec()) {
        qWarning() << "LibraryDatabase: search failed:" << q.lastError().text();
        return results;
    }

    while (q.next())
        results.append(postFromQuery(q));
    return results;
}

int LibraryDatabase::cappedTagCount(const QString &tag) const
{
    // Only "which term is the rarest" is asked, so counting stops early: a
    // tag on half the library is not counted through.
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM (SELECT 1 FROM post_tags WHERE tag = :tag LIMIT :cap)"));
    q.bindValue(QStringLiteral(":tag"), tag);
    q.bindValue(QStringLiteral(":cap"), kTagCountCap);
    if (q.exec() && q.next())
        return q.value(0).toInt();
    return kTagCountCap;
}

QString LibraryDatabase::pathForPost(const QString &source, const QString &postId) const
{
    if (!m_db.isOpen())
        return {};
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT file_path FROM posts WHERE source = :source AND post_id = :post_id LIMIT 1"));
    q.bindValue(QStringLiteral(":source"), source);
    q.bindValue(QStringLiteral(":post_id"), postId);
    if (q.exec() && q.next())
        return q.value(0).toString();
    return {};
}

namespace {

// Whitespace-separated, each tag once (ignoring case, as search does).
QStringList cleanTags(const QStringList &tags)
{
    QStringList clean;
    QSet<QString> seen;
    for (const QString &entry : tags) {
        for (const QString &tag : entry.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts)) {
            if (!seen.contains(tag.toLower())) {
                seen.insert(tag.toLower());
                clean.append(tag);
            }
        }
    }
    return clean;
}

QSet<QString> tagSet(const QStringList &tags)
{
    QSet<QString> set;
    for (const QString &tag : tags)
        set.insert(tag.toLower());
    return set;
}

} // namespace

LibraryDatabase::TagState LibraryDatabase::tagState(const QString &filePath) const
{
    TagState state;
    if (!m_db.isOpen())
        return state;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT tags, original_tags FROM posts WHERE file_path = :file_path"));
    q.bindValue(QStringLiteral(":file_path"), filePath);
    if (!q.exec() || !q.next())
        return state;
    state.found = true;
    state.tags = q.value(0).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    state.edited = !q.value(1).isNull();
    state.originalTags = state.edited ? q.value(1).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                      : state.tags;
    return state;
}

bool LibraryDatabase::writeTags(const QString &filePath, const QStringList &tags, const QVariant &originalTags)
{
    if (!m_db.transaction())
        return false;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE posts SET tags = :tags, original_tags = :original WHERE file_path = :file_path"));
    q.bindValue(QStringLiteral(":tags"), tags.join(QLatin1Char(' ')));
    q.bindValue(QStringLiteral(":original"), originalTags);
    q.bindValue(QStringLiteral(":file_path"), filePath);
    QSqlQuery idQuery(m_db);
    idQuery.prepare(QStringLiteral("SELECT id FROM posts WHERE file_path = :file_path"));
    idQuery.bindValue(QStringLiteral(":file_path"), filePath);
    if (!q.exec() || !idQuery.exec() || !idQuery.next()
        || !replaceTags(idQuery.value(0).toLongLong(), tags.join(QLatin1Char(' ')))) {
        qWarning() << "LibraryDatabase: writing tags failed:" << q.lastError().text();
        m_db.rollback();
        return false;
    }
    return m_db.commit();
}

bool LibraryDatabase::setPostTags(const QString &filePath, const QStringList &tags, QStringList *stored)
{
    const TagState state = tagState(filePath);
    if (!state.found)
        return false;
    const QStringList clean = cleanTags(tags);
    // Back to the originals, in whatever order: no edit left to remember.
    const bool original = tagSet(clean) == tagSet(state.originalTags);
    const QStringList result = original ? state.originalTags : clean;
    const QVariant originals = original ? QVariant(QMetaType(QMetaType::QString))
                                        : QVariant(state.originalTags.join(QLatin1Char(' ')));
    if (!writeTags(filePath, result, originals))
        return false;
    if (stored)
        *stored = result;
    return true;
}

bool LibraryDatabase::revertPostTags(const QString &filePath, QStringList *stored)
{
    const TagState state = tagState(filePath);
    if (!state.found)
        return false;
    if (state.edited && !writeTags(filePath, state.originalTags, QVariant(QMetaType(QMetaType::QString))))
        return false;
    if (stored)
        *stored = state.originalTags;
    return true;
}

bool LibraryDatabase::hasFile(const QString &filePath) const
{
    if (!m_db.isOpen() || filePath.isEmpty())
        return false;
    const QString clean = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    const QString canonical = QFileInfo(filePath).canonicalFilePath();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT 1 FROM posts WHERE file_path IN (:given, :clean, :canonical) "
        "OR replace(file_path, '//', '/') IN (:clean2, :canonical2) LIMIT 1"));
    q.bindValue(QStringLiteral(":given"), filePath);
    q.bindValue(QStringLiteral(":clean"), clean);
    q.bindValue(QStringLiteral(":canonical"), canonical);
    q.bindValue(QStringLiteral(":clean2"), clean);
    q.bindValue(QStringLiteral(":canonical2"), canonical);
    return q.exec() && q.next();
}

QStringList LibraryDatabase::suggestTags(const QString &prefix, int limit) const
{
    if (!m_db.isOpen() || prefix.isEmpty())
        return {};

    // LIKE on a NOCASE column can use the primary key's index.
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT tag, COUNT(*) AS uses FROM post_tags "
        "WHERE tag LIKE :pattern ESCAPE '\\' "
        "GROUP BY tag ORDER BY uses DESC, tag LIMIT :limit"));
    q.bindValue(QStringLiteral(":pattern"), escapeLike(prefix) + QLatin1Char('%'));
    q.bindValue(QStringLiteral(":limit"), limit);
    if (!q.exec()) {
        qWarning() << "LibraryDatabase: tag suggestions failed:" << q.lastError().text();
        return {};
    }

    QStringList tags;
    while (q.next())
        tags.append(q.value(0).toString());
    return tags;
}

QStringList LibraryDatabase::filePaths() const
{
    QStringList paths;
    if (!m_db.isOpen())
        return paths;
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    if (q.exec(QStringLiteral("SELECT file_path FROM posts"))) {
        while (q.next())
            paths.append(q.value(0).toString());
    }
    return paths;
}

int LibraryDatabase::count() const
{
    if (!m_db.isOpen())
        return 0;
    QSqlQuery q(QStringLiteral("SELECT COUNT(*) FROM posts"), m_db);
    if (q.next())
        return q.value(0).toInt();
    return 0;
}

void LibraryDatabase::removePost(const QString &filePath)
{
    deletePost(filePath, false);
}

void LibraryDatabase::trashPost(const QString &filePath)
{
    deletePost(filePath, true);
}

QStringList LibraryDatabase::trashedPaths() const
{
    QStringList paths;
    if (!m_db.isOpen())
        return paths;
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("SELECT file_path FROM trashed_posts"));
    while (q.next())
        paths.append(q.value(0).toString());
    return paths;
}

QStringList LibraryDatabase::restoreTrashed()
{
    QStringList back = trashedPaths();
    back.removeIf([](const QString &path) { return !QFileInfo::exists(path); });
    if (back.isEmpty() || !m_db.transaction())
        return {};

    QSqlQuery q(m_db);
    QStringList restored;
    for (const QString &filePath : std::as_const(back)) {
        // Downloaded or imported anew meanwhile: that entry stands.
        q.prepare(QStringLiteral("INSERT OR IGNORE INTO posts (%1) SELECT %1 FROM trashed_posts "
                                 "WHERE file_path = :file_path").arg(QLatin1String(kPostColumns)));
        q.bindValue(QStringLiteral(":file_path"), filePath);
        bool ok = q.exec();
        const bool inserted = ok && q.numRowsAffected() > 0;
        if (inserted) {
            q.prepare(QStringLiteral("SELECT id, tags FROM posts WHERE file_path = :file_path"));
            q.bindValue(QStringLiteral(":file_path"), filePath);
            ok = q.exec() && q.next();
            if (ok) {
                const qint64 id = q.value(0).toLongLong();
                const QString tags = q.value(1).toString();
                q.finish();
                ok = replaceTags(id, tags);
            }
        }
        if (ok) {
            q.prepare(QStringLiteral("DELETE FROM trashed_posts WHERE file_path = :file_path"));
            q.bindValue(QStringLiteral(":file_path"), filePath);
            ok = q.exec();
        }
        if (!ok) {
            qWarning() << "LibraryDatabase: restoring failed:" << q.lastError().text();
            m_db.rollback();
            return {};
        }
        if (inserted)
            restored.append(filePath);
    }
    return m_db.commit() ? restored : QStringList();
}

void LibraryDatabase::deletePost(const QString &filePath, bool keepAside)
{
    if (!m_db.isOpen())
        return;
    if (!m_db.transaction())
        return;

    // Also when not kept: an entry from an earlier deletion of a file with
    // this path must not come back with the next one.
    QSqlQuery aside(m_db);
    aside.prepare(QStringLiteral("DELETE FROM trashed_posts WHERE file_path = :file_path"));
    aside.bindValue(QStringLiteral(":file_path"), filePath);
    bool ok = aside.exec();
    if (ok && keepAside) {
        aside.prepare(QStringLiteral("INSERT INTO trashed_posts (%1, trashed_at) SELECT %1, :now FROM posts "
                                     "WHERE file_path = :file_path").arg(QLatin1String(kPostColumns)));
        aside.bindValue(QStringLiteral(":now"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
        aside.bindValue(QStringLiteral(":file_path"), filePath);
        ok = aside.exec();
    }
    if (!ok) // the entry goes all the same, it only cannot come back
        qWarning() << "LibraryDatabase: keeping aside failed:" << aside.lastError().text();

    QSqlQuery tags(m_db);
    tags.prepare(QStringLiteral(
        "DELETE FROM post_tags WHERE post_id IN (SELECT id FROM posts WHERE file_path = :file_path)"));
    tags.bindValue(QStringLiteral(":file_path"), filePath);

    QSqlQuery post(m_db);
    post.prepare(QStringLiteral("DELETE FROM posts WHERE file_path = :file_path"));
    post.bindValue(QStringLiteral(":file_path"), filePath);

    if (!tags.exec() || !post.exec()) {
        qWarning() << "LibraryDatabase: delete failed:" << tags.lastError().text() << post.lastError().text();
        m_db.rollback();
        return;
    }
    m_db.commit();
}

bool LibraryDatabase::movePath(const QString &oldPath, const QString &newPath)
{
    // post_tags is keyed by row id, which a path change keeps.
    QSqlQuery exact(m_db);
    exact.prepare(QStringLiteral("UPDATE posts SET file_path = :new_path WHERE file_path = :old_path"));
    exact.bindValue(QStringLiteral(":new_path"), newPath);
    exact.bindValue(QStringLiteral(":old_path"), oldPath);
    if (!exact.exec()) {
        qWarning() << "LibraryDatabase: update path failed:" << exact.lastError().text();
        return false;
    }
    if (exact.numRowsAffected() > 0)
        return true;
    // The path as the caller built it may differ in a "//" from the one
    // stored (a download folder once set as "/pictures/").
    QSqlQuery loose(m_db);
    loose.prepare(QStringLiteral("UPDATE posts SET file_path = :new_path"
                                 " WHERE replace(file_path, '//', '/') = replace(:old_path, '//', '/')"));
    loose.bindValue(QStringLiteral(":new_path"), newPath);
    loose.bindValue(QStringLiteral(":old_path"), oldPath);
    if (!loose.exec())
        qWarning() << "LibraryDatabase: update path failed:" << loose.lastError().text();
    // Not fatal: the same file indexed twice leaves the second row as it was.
    return true;
}

void LibraryDatabase::updatePostPath(const QString &oldPath, const QString &newPath)
{
    if (!m_db.isOpen())
        return;
    movePath(oldPath, newPath);
}

bool LibraryDatabase::updatePostPaths(const QVector<QPair<QString, QString>> &moves)
{
    if (moves.isEmpty())
        return true;
    if (!m_db.isOpen())
        return false;
    if (!m_db.transaction()) {
        qWarning() << "LibraryDatabase: could not start a transaction:" << m_db.lastError().text();
        return false;
    }

    for (const QPair<QString, QString> &move : moves) {
        if (!movePath(move.first, move.second)) {
            m_db.rollback();
            return false;
        }
    }
    if (m_db.commit())
        return true;
    m_db.rollback();
    return false;
}
