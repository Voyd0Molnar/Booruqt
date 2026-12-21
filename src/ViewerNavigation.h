// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QObject>
#include <QPersistentModelIndex>
#include "Post.h"

class QListView;
class GalleryModel;
class ImageViewerDialog;
class DownloadManager;

// A thumbnail grid the viewer can walk through: both tabs are one.
class BrowsableGallery {
public:
    virtual ~BrowsableGallery() = default;

    virtual QListView *browseView() const = 0;
    virtual GalleryModel *browseModel() const = 0;
    // Shows the row's post in the details panel, as a click on it does.
    virtual void showRow(int row) = 0;
    // More rows may follow the last one. loadMoreRows() asks for them; they
    // arrive as rows inserted into the model, at once or later. The tab then
    // tells ViewerNavigation::loadingFinished(), with or without new rows.
    virtual bool canLoadMoreRows() const = 0;
    virtual void loadMoreRows() = 0;
    // Tags picked in the details panel: look for this one alone, or add it
    // to the search on screen (exclude: as "-tag").
    virtual void searchTag(const QString &tag) = 0;
    virtual void addTagToSearch(const QString &tag, bool exclude) = 0;
};

// Walks an open viewer through the grid its post was opened from, in the
// order shown there. The grid's selection and the details panel follow. Lives
// as long as the viewer, whose child it is.
//
// When the list changes under it (a new search), the picture stays and the
// arrows go grey: there is no "next" to a post that is no longer listed.
class ViewerNavigation : public QObject {
    Q_OBJECT
public:
    // gallery may be null, or index invalid: then there is nothing to walk
    // through, and only the download button works.
    ViewerNavigation(ImageViewerDialog *viewer, const Post &post, DownloadManager *downloads,
                     BrowsableGallery *gallery, const QModelIndex &index);

public slots:
    // The gallery finished loading; if it brought no rows, stop waiting.
    void loadingFinished();
    // The post may have been downloaded or deleted since.
    void refreshDownloadButton();

private:
    void step(int direction);
    // The nearest row in that direction the viewer can show, or -1.
    int rowFrom(int row, int direction) const;
    void show(int row);
    void updateState();

    ImageViewerDialog *m_viewer;
    DownloadManager *m_downloads;
    BrowsableGallery *m_gallery;
    QPersistentModelIndex m_index;
    Post m_post;
    // Waiting for the rows after the last one.
    bool m_waiting = false;
};
