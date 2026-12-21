// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "ViewerNavigation.h"
#include "ImageViewerDialog.h"
#include "DownloadManager.h"
#include "GalleryModel.h"

#include <QItemSelectionModel>
#include <QListView>
#include <QTimer>

ViewerNavigation::ViewerNavigation(ImageViewerDialog *viewer, const Post &post, DownloadManager *downloads,
                                   BrowsableGallery *gallery, const QModelIndex &index)
    : QObject(viewer), m_viewer(viewer), m_downloads(downloads), m_gallery(gallery), m_index(index), m_post(post)
{
    connect(viewer, &ImageViewerDialog::downloadRequested, this, [this]() {
        m_downloads->download(m_post);
        refreshDownloadButton();
    });
    connect(downloads, &DownloadManager::downloadFinished, this, &ViewerNavigation::refreshDownloadButton);
    // Also when it is cancelled, or downloaded as one of many.
    connect(downloads, &DownloadManager::stateChanged, this, [this](const Post &post) {
        if (post.id == m_post.id)
            refreshDownloadButton();
    });

    if (m_gallery && m_index.isValid()) {
        connect(viewer, &ImageViewerDialog::previousRequested, this, [this]() { step(-1); });
        connect(viewer, &ImageViewerDialog::nextRequested, this, [this]() { step(1); });

        GalleryModel *model = m_gallery->browseModel();
        // Queued: the model and its tab are still in the middle of the change.
        connect(model, &GalleryModel::rowsInserted, this, [this]() {
            const bool advance = m_waiting;
            m_waiting = false;
            if (advance)
                step(1);
            else
                updateState();
        }, Qt::QueuedConnection);
        connect(model, &GalleryModel::rowsRemoved, this, &ViewerNavigation::updateState, Qt::QueuedConnection);
        connect(model, &GalleryModel::modelReset, this, [this]() {
            m_waiting = false;
            updateState();
        }, Qt::QueuedConnection);
    }
    updateState();
}

int ViewerNavigation::rowFrom(int row, int direction) const
{
    const GalleryModel *model = m_gallery->browseModel();
    for (row += direction; row >= 0 && row < model->rowCount(); row += direction) {
        // A post without any address has nothing to show.
        if (!viewerMedia(model->postAt(row)).url.isEmpty())
            return row;
    }
    return -1;
}

void ViewerNavigation::step(int direction)
{
    if (!m_index.isValid())
        return;
    const int row = rowFrom(m_index.row(), direction);
    if (row >= 0) {
        m_waiting = false;
        show(row);
    } else if (direction > 0 && !m_waiting && m_gallery->canLoadMoreRows()) {
        m_waiting = true;
        updateState();
        m_gallery->loadMoreRows();
    }
}

void ViewerNavigation::show(int row)
{
    GalleryModel *model = m_gallery->browseModel();
    m_index = model->index(row, 0);
    m_post = model->postAt(row);

    QListView *view = m_gallery->browseView();
    QItemSelectionModel *selection = view->selectionModel();
    // Several posts picked for a download stay picked; a single selection
    // moves along.
    selection->setCurrentIndex(m_index, selection->selectedIndexes().size() > 1
                                            ? QItemSelectionModel::NoUpdate
                                            : QItemSelectionModel::ClearAndSelect);
    view->scrollTo(m_index);
    m_gallery->showRow(row);

    const MediaLink media = viewerMedia(m_post);
    m_viewer->showMedia(media.url, media.video);
    updateState();
}

void ViewerNavigation::loadingFinished()
{
    if (!m_waiting)
        return;
    // Rows that did arrive are announced by the model, queued after this.
    QTimer::singleShot(0, this, [this]() {
        m_waiting = false;
        updateState();
    });
}

void ViewerNavigation::updateState()
{
    QString title = QStringLiteral("%1 #%2").arg(m_post.sourceName, m_post.id);
    if (m_gallery && m_index.isValid()) {
        const int row = m_index.row();
        title += QStringLiteral(" · %1 / %2").arg(row + 1).arg(m_gallery->browseModel()->rowCount());
        if (m_waiting)
            title = tr("Wczytywanie następnej strony...");
        m_viewer->setNavigation(rowFrom(row, -1) >= 0,
                                !m_waiting && (rowFrom(row, 1) >= 0 || m_gallery->canLoadMoreRows()));
    } else if (m_gallery) {
        m_viewer->setNavigation(false, false);
    }
    m_viewer->setWindowTitle(title);
    refreshDownloadButton();
}

void ViewerNavigation::refreshDownloadButton()
{
    // Downloading needs the full file.
    m_viewer->setDownloadText(m_post.fileUrl.isEmpty()
                                  ? QString()
                                  : DownloadManager::buttonText(m_downloads->stateOf(m_post)));
}
