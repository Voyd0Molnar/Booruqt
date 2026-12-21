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

class QColor;
class QLabel;
class QPoint;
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
    // species, general, meta, lore), each kind but general in its colour and
    // those in the text's. Each is a link; tagFromLink() reads its target.
    static QString tagsHtml(const Post &post, bool darkBackground, const QColor &text);
    static QString tagFromLink(const QString &link);

    // What a click on a tag (Search) or its menu asks for.
    enum class TagAction { Search, Add, Exclude, Blacklist };

signals:
    void zoomRequested(Post post);
    void downloadRequested(Post post);
    void tagActionRequested(const QString &tag, DetailsPanel::TagAction action);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    // The tags' colours are part of their text.
    void changeEvent(QEvent *event) override;

private:
    void showTags();
    // The tag at this point of the label, or an empty string.
    QString tagAt(const QPoint &pos);
    void showTagMenu(const QString &tag, const QPoint &globalPos);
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
    // What the label said last about the link under the mouse; see tagAt().
    QString m_hoveredTag;
};
