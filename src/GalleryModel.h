// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QAbstractListModel>
#include <QVector>
#include <QPixmap>
#include "Post.h"

class GalleryModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        ThumbnailRole = Qt::UserRole + 1,
        ThumbnailRequestedRole,
        DownloadMarkRole,
    };

    // The mark on a thumbnail whose file is here or on its way. Unknown until
    // the row comes into view: finding out costs a look at the disk.
    enum class DownloadMark { Unknown, None, Running, Saved };

    explicit GalleryModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

    Qt::ItemFlags flags(const QModelIndex &index) const override;

    // Whether the posts can be dragged out of the grid; not by default.
    void setDraggable(bool draggable) { m_draggable = draggable; }

    void clear();
    void appendPosts(const QVector<Post> &posts);
    const Post &postAt(int row) const { return m_posts.at(row); }
    // After the post's tags were edited in the library.
    void setPostTags(int row, const QStringList &tags);
    void setPostTagCategories(int row, const QHash<QString, QString> &categories);
    QPixmap thumbnailAt(int row) const;
    void setThumbnail(int row, const QPixmap &pixmap);
    void markThumbnailRequested(int row);
    void setDownloadMark(int row, DownloadMark mark);
    // For every row that shows this post; merged sources may list it twice.
    void setDownloadMark(const Post &post, DownloadMark mark);
    // Files may have come or gone: every row is to be looked up again.
    void forgetDownloadMarks();
    // Sorts descending internally to avoid index-shifting bugs.
    void removeRows(const QList<int> &rows);
    // Rows still waiting for a thumbnail become requestable again. For use
    // after the loader's in-flight requests were cancelled.
    void resetMissingThumbnails();
    // Every row becomes requestable again and keeps showing the thumbnail it
    // has until the new one arrives. For use after the thumbnail size changed.
    void requestThumbnailsAgain();

private:
    QVector<Post> m_posts;
    // View state lives here, not in Post: a Post stays plain data that is
    // safe to build off the GUI thread, unlike QPixmap. Invariant: all four
    // vectors always have the same size - only clear(), appendPosts() and
    // removeRows() may resize them, and each touches all four.
    QVector<QPixmap> m_thumbnails;
    QVector<bool> m_requested;
    QVector<DownloadMark> m_marks;
    bool m_draggable = false;
};
