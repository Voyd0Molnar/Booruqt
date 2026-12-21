// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QWidget>
#include <QPixmap>
#include "Post.h"

class QLabel;
class QPushButton;
class PreviewLabel;

// Side panel: preview, tags, rating, and quick actions for a clicked post.
class DetailsPanel : public QWidget {
    Q_OBJECT
public:
    explicit DetailsPanel(QWidget *parent = nullptr);

    void showPost(const Post &post, const QPixmap &preview);
    // A thumbnail that arrived after the post was shown.
    void updatePreview(const Post &post, const QPixmap &preview);
    // The download button says when the file is already here.
    void setDownloadText(const QString &text);
    bool hasPost() const { return m_hasPost; }
    const Post &currentPost() const { return m_currentPost; }
    // Tag kinds that arrived after the post was shown; ignored when the panel
    // has moved on to another post.
    void updateTagCategories(const Post &post);
    void clear();

    // The tags as rich text: grouped by kind (artist, copyright, character,
    // species, general, meta, lore), each kind but general in its colour.
    static QString tagsHtml(const Post &post, bool darkBackground);

signals:
    void zoomRequested(Post post);
    void downloadRequested(Post post);

private:
    void showTags();
    bool isShown(const Post &post) const;

    PreviewLabel *m_previewLabel;
    QLabel *m_infoLabel;
    QLabel *m_tagsLabel;
    QPushButton *m_openOriginalButton;
    QPushButton *m_openPageButton;
    QPushButton *m_zoomButton;
    QPushButton *m_downloadButton;

    Post m_currentPost;
    bool m_hasPost = false;
};
