// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QDialog>
#include <QString>
#include <QPixmap>
#include <QByteArray>
#include <QBuffer>
#include <memory>

class QLabel;
class QVBoxLayout;
class QScrollArea;
class QCheckBox;
class QToolButton;
class QPushButton;
class QNetworkAccessManager;
class QNetworkReply;
class QResizeEvent;
class QMovie;
class QMediaPlayer;
class QVideoWidget;
class QTemporaryFile;

// Non-modal zoom viewer for a single post. Multi-frame files (GIF, animated
// WebP) play instead of showing a frozen first frame. A video plays at once,
// in a loop and without sound; there are no player controls.
//
// The dialog only shows what it is given. Stepping to the next post and
// downloading are asked for with signals, which ViewerNavigation answers.
class ImageViewerDialog : public QDialog {
    Q_OBJECT
public:
    // video: play url as a video rather than decode it as an image.
    ImageViewerDialog(const QString &url, bool video, const QString &title, QWidget *parent = nullptr);
    // Defined in the .cpp: unique_ptr needs QMovie complete to destroy it,
    // and the video player must stop before its file is deleted.
    ~ImageViewerDialog() override;

    // Replaces what is shown. The window keeps its size and place, and
    // whatever was still loading is dropped.
    void showMedia(const QString &url, bool video);

    // The arrows are hidden until this is first called.
    void setNavigation(bool hasPrevious, bool hasNext);
    // An empty text hides the button.
    void setDownloadText(const QString &text);

signals:
    void previousRequested();
    void nextRequested();
    void downloadRequested();

protected:
    void resizeEvent(QResizeEvent *event) override;

private slots:
    void onFitToggled(bool fit);

private:
    void loadImage(const QString &url);
    void showData(const QByteArray &data);
    bool startAnimation();
    void resizeToContent();
    void updateDisplayedImage();

    void loadVideo(const QString &url);
    void playVideo(const QUrl &file);
    void showMessage(const QString &text);
    // Stops loading and playing, and lets go of the data and the files.
    void dropMedia();

    QNetworkAccessManager *m_network;
    QVBoxLayout *m_mediaLayout;
    QScrollArea *m_scrollArea;
    QLabel *m_imageLabel;
    QCheckBox *m_fitCheck;
    QToolButton *m_previousButton;
    QToolButton *m_nextButton;
    QPushButton *m_downloadButton;

    QNetworkReply *m_imageReply = nullptr;
    bool m_video = false;
    // The window takes the size of the first picture only: one that changed
    // with every step would jump around the screen.
    bool m_sized = false;

    QPixmap m_fullPixmap;
    // QMovie streams from this buffer, so it must die before the buffer does.
    // Hence an owning pointer declared last - not a child of this dialog,
    // whose children are destroyed only after these members are gone.
    QByteArray m_data;
    QBuffer m_buffer;
    QSize m_contentSize;
    std::unique_ptr<QMovie> m_movie;

    // A remote video is downloaded into this file first, so the request
    // carries the site's cookie and User-Agent (SiteAccess) like any other.
    QNetworkReply *m_videoReply = nullptr;
    std::unique_ptr<QTemporaryFile> m_videoFile;
    QMediaPlayer *m_player = nullptr;
    QVideoWidget *m_videoWidget = nullptr;
};
