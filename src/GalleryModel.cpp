// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "GalleryModel.h"

#include <algorithm>

GalleryModel::GalleryModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int GalleryModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_posts.size();
}

QVariant GalleryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_posts.size())
        return {};

    const Post &post = m_posts.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
        return post.tags.join(QStringLiteral(" "));
    case Qt::ToolTipRole:
        return post.tags.join(QStringLiteral(", "));
    // value(), not at(): a desync between the parallel vectors must not be
    // undefined behaviour in a paint path.
    case ThumbnailRole:
        return m_thumbnails.value(index.row());
    case ThumbnailRequestedRole:
        return m_requested.value(index.row());
    case DownloadMarkRole:
        return int(m_marks.value(index.row()));
    default:
        return {};
    }
}

Qt::ItemFlags GalleryModel::flags(const QModelIndex &index) const
{
    const Qt::ItemFlags flags = QAbstractListModel::flags(index);
    return m_draggable && index.isValid() ? flags | Qt::ItemIsDragEnabled : flags;
}

QPixmap GalleryModel::thumbnailAt(int row) const
{
    if (row < 0 || row >= m_thumbnails.size())
        return {};
    return m_thumbnails.at(row);
}

void GalleryModel::clear()
{
    beginResetModel();
    m_posts.clear();
    m_thumbnails.clear();
    m_requested.clear();
    m_marks.clear();
    endResetModel();
}

void GalleryModel::appendPosts(const QVector<Post> &posts)
{
    if (posts.isEmpty())
        return;
    const int first = m_posts.size();
    const int last = first + posts.size() - 1;
    beginInsertRows(QModelIndex(), first, last);
    m_posts += posts;
    m_thumbnails.resize(m_posts.size());
    m_requested.resize(m_posts.size());
    m_marks.resize(m_posts.size());
    endInsertRows();
}

void GalleryModel::setThumbnail(int row, const QPixmap &pixmap)
{
    if (row < 0 || row >= m_thumbnails.size())
        return;
    m_thumbnails[row] = pixmap;
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx, {ThumbnailRole});
}

void GalleryModel::setPostTags(int row, const QStringList &tags)
{
    if (row < 0 || row >= m_posts.size())
        return;
    m_posts[row].tags = tags;
    const QModelIndex changed = index(row);
    emit dataChanged(changed, changed);
}

void GalleryModel::setPostTagCategories(int row, const QHash<QString, QString> &categories)
{
    if (row < 0 || row >= m_posts.size())
        return;
    m_posts[row].tagCategories = categories;
}

void GalleryModel::setDownloadMark(int row, DownloadMark mark)
{
    if (row < 0 || row >= m_marks.size() || m_marks.at(row) == mark)
        return;
    m_marks[row] = mark;
    const QModelIndex changed = index(row);
    emit dataChanged(changed, changed, {DownloadMarkRole});
}

void GalleryModel::setDownloadMark(const Post &post, DownloadMark mark)
{
    for (int row = 0; row < m_posts.size(); ++row) {
        if (m_posts.at(row).id == post.id && m_posts.at(row).sourceName == post.sourceName)
            setDownloadMark(row, mark);
    }
}

void GalleryModel::forgetDownloadMarks()
{
    // Without dataChanged(): the old marks stay on screen until the rows in
    // view are looked up again, which follows at once.
    m_marks.fill(DownloadMark::Unknown);
}

void GalleryModel::markThumbnailRequested(int row)
{
    if (row < 0 || row >= m_requested.size())
        return;
    m_requested[row] = true;
}

void GalleryModel::removeRows(const QList<int> &rows)
{
    QList<int> sorted = rows;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    for (int row : sorted) {
        if (row < 0 || row >= m_posts.size())
            continue;
        beginRemoveRows(QModelIndex(), row, row);
        m_posts.removeAt(row);
        m_thumbnails.removeAt(row);
        m_requested.removeAt(row);
        m_marks.removeAt(row);
        endRemoveRows();
    }
}

void GalleryModel::resetMissingThumbnails()
{
    for (int row = 0; row < m_requested.size(); ++row) {
        if (m_thumbnails.at(row).isNull())
            m_requested[row] = false;
    }
}

void GalleryModel::requestThumbnailsAgain()
{
    m_requested.fill(false);
}
