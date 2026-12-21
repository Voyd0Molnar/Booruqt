// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "ImageViewerDialog.h"
#include "SiteAccess.h"
#include "AppInfo.h"
#include "Post.h"

#include <QLabel>
#include <QScrollArea>
#include <QCheckBox>
#include <QToolButton>
#include <QPushButton>
#include <QShortcut>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QScreen>
#include <QGuiApplication>
#include <QImageReader>
#include <QMovie>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QMediaPlayer>
#include <QVideoWidget>
#include <QVideoSink>
#include <QVideoFrame>

namespace {

QNetworkRequest mediaRequest(const QString &url)
{
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::UserAgentHeader, blairqtUserAgent());
    // Aborts after 30 s without data, not after 30 s in total.
    req.setTransferTimeout(30000);
    return req;
}

} // namespace

ImageViewerDialog::ImageViewerDialog(const QString &url, bool video, const QString &title, QWidget *parent)
    : QDialog(parent), m_network(new QNetworkAccessManager(this))
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);

    m_imageLabel = new QLabel(this);
    m_imageLabel->setAlignment(Qt::AlignCenter);
    m_imageLabel->setText(tr("Wczytywanie..."));

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidget(m_imageLabel);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setAlignment(Qt::AlignCenter);

    // Beside the picture, not over it: a video is drawn in a native window
    // of its own, which would cover them.
    const auto makeArrow = [this](const QString &name, const QString &label, const QString &arrow) {
        auto *button = new QToolButton(this);
        button->setObjectName(name);
        // Text takes the theme's colour; an icon could be black on black.
        button->setText(arrow);
        QFont large = button->font();
        large.setPointSizeF(large.pointSizeF() * 2.5);
        button->setFont(large);
        button->setAutoRaise(true);
        button->setToolTip(label);
        button->setAccessibleName(label);
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        button->hide();
        return button;
    };
    m_previousButton = makeArrow(QStringLiteral("viewerPrevious"), tr("Poprzedni (←)"), QStringLiteral("‹"));
    m_nextButton = makeArrow(QStringLiteral("viewerNext"), tr("Następny (→)"), QStringLiteral("›"));
    connect(m_previousButton, &QToolButton::clicked, this, &ImageViewerDialog::previousRequested);
    connect(m_nextButton, &QToolButton::clicked, this, &ImageViewerDialog::nextRequested);
    // Shortcuts rather than key events, which the scroll area would take.
    connect(new QShortcut(Qt::Key_Left, this), &QShortcut::activated, this, &ImageViewerDialog::previousRequested);
    connect(new QShortcut(Qt::Key_Right, this), &QShortcut::activated, this, &ImageViewerDialog::nextRequested);

    m_fitCheck = new QCheckBox(tr("Dopasuj do okna"), this);
    m_fitCheck->setChecked(true);
    connect(m_fitCheck, &QCheckBox::toggled, this, &ImageViewerDialog::onFitToggled);

    m_downloadButton = new QPushButton(this);
    m_downloadButton->setObjectName(QStringLiteral("viewerDownload"));
    // Enter in a dialog presses its default button; nothing here should
    // start a download that way.
    m_downloadButton->setAutoDefault(false);
    m_downloadButton->hide();
    connect(m_downloadButton, &QPushButton::clicked, this, &ImageViewerDialog::downloadRequested);

    auto *mediaRow = new QHBoxLayout();
    m_mediaLayout = new QVBoxLayout();
    m_mediaLayout->addWidget(m_scrollArea, 1);
    mediaRow->addWidget(m_previousButton);
    mediaRow->addLayout(m_mediaLayout, 1);
    mediaRow->addWidget(m_nextButton);

    auto *bottomRow = new QHBoxLayout();
    bottomRow->addWidget(m_fitCheck);
    bottomRow->addStretch(1);
    bottomRow->addWidget(m_downloadButton);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(mediaRow, 1);
    layout->addLayout(bottomRow);

    resize(800, 600);
    showMedia(url, video);
}

ImageViewerDialog::~ImageViewerDialog()
{
    // Members go before children: stop the player while its file still
    // exists. On Windows an open file cannot be deleted.
    dropMedia();
}

void ImageViewerDialog::dropMedia()
{
    for (QNetworkReply **reply : {&m_imageReply, &m_videoReply}) {
        if (!*reply)
            continue;
        disconnect(*reply, nullptr, this, nullptr);
        (*reply)->abort();
        (*reply)->deleteLater();
        *reply = nullptr;
    }
    if (m_player) {
        m_player->stop();
        m_player->setSource(QUrl());
        delete m_player;
        m_player = nullptr;
    }
    m_videoFile.reset();
    m_imageLabel->clear();
    m_movie.reset();
    m_buffer.close();
    m_data.clear();
    m_fullPixmap = QPixmap();
    m_contentSize = QSize();
}

void ImageViewerDialog::showMedia(const QString &url, bool video)
{
    dropMedia();
    m_video = video;
    // A video always fits the window.
    m_fitCheck->setVisible(!video);
    showMessage(tr("Wczytywanie..."));
    if (video)
        loadVideo(url);
    else
        loadImage(url);
}

void ImageViewerDialog::setNavigation(bool hasPrevious, bool hasNext)
{
    m_previousButton->show();
    m_nextButton->show();
    m_previousButton->setEnabled(hasPrevious);
    m_nextButton->setEnabled(hasNext);
}

void ImageViewerDialog::setDownloadText(const QString &text)
{
    m_downloadButton->setText(text);
    m_downloadButton->setVisible(!text.isEmpty());
}

void ImageViewerDialog::loadImage(const QString &url)
{
    m_imageReply = SiteAccess::get(m_network, mediaRequest(url));
    connect(m_imageReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_imageReply;
        m_imageReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_imageLabel->setText(tr("Błąd wczytywania: %1").arg(reply->errorString()));
            return;
        }
        showData(reply->readAll());
    });
}

void ImageViewerDialog::showData(const QByteArray &data)
{
    m_data = data;
    if (startAnimation())
        return;

    if (!m_fullPixmap.loadFromData(m_data)) {
        m_imageLabel->setText(tr("Nie udało się zdekodować obrazu."));
        return;
    }

    m_contentSize = m_fullPixmap.size();
    resizeToContent();
    updateDisplayedImage();
}

bool ImageViewerDialog::startAnimation()
{
    QBuffer probe(&m_data);
    probe.open(QIODevice::ReadOnly);
    QImageReader reader(&probe);
    if (!reader.supportsAnimation() || reader.imageCount() <= 1)
        return false;

    m_buffer.setBuffer(&m_data);
    m_buffer.open(QIODevice::ReadOnly);
    m_movie = std::make_unique<QMovie>(&m_buffer, QByteArray());
    if (!m_movie->isValid()) {
        m_movie.reset();
        m_buffer.close();
        return false; // fall back to showing the first frame as a still
    }

    m_movie->jumpToFrame(0);
    m_contentSize = m_movie->currentImage().size();
    m_imageLabel->setMovie(m_movie.get());
    m_movie->start();

    resizeToContent();
    updateDisplayedImage();
    return true;
}

void ImageViewerDialog::loadVideo(const QString &url)
{
    const QUrl parsed(url);
    if (parsed.isLocalFile()) {
        playVideo(parsed);
        return;
    }

    // The extension helps the decoder guess the container.
    QString suffix = QFileInfo(parsed.path()).suffix().toLower();
    if (!isVideoExtension(suffix))
        suffix.clear();
    QString name = QDir::tempPath() + QStringLiteral("/blairqt-XXXXXX");
    if (!suffix.isEmpty())
        name += QLatin1Char('.') + suffix;
    m_videoFile = std::make_unique<QTemporaryFile>(name);
    if (!m_videoFile->open()) {
        showMessage(tr("Nie udało się utworzyć pliku tymczasowego: %1").arg(m_videoFile->errorString()));
        return;
    }

    m_videoReply = SiteAccess::get(m_network, mediaRequest(url));
    // Written as it arrives: a video can be large.
    connect(m_videoReply, &QNetworkReply::readyRead, this, [this]() {
        const QByteArray chunk = m_videoReply->readAll();
        if (m_videoFile->write(chunk) != chunk.size())
            m_videoReply->abort();
    });
    connect(m_videoReply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0)
            m_imageLabel->setText(tr("Wczytywanie... %1%").arg(received * 100 / total));
    });
    connect(m_videoReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_videoReply;
        m_videoReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            showMessage(tr("Błąd wczytywania: %1").arg(reply->errorString()));
            return;
        }
        m_videoFile->write(reply->readAll());
        m_videoFile->close();
        playVideo(QUrl::fromLocalFile(m_videoFile->fileName()));
    });
}

void ImageViewerDialog::playVideo(const QUrl &file)
{
    if (!m_videoWidget) {
        m_videoWidget = new QVideoWidget(this);
        m_videoWidget->setAspectRatioMode(Qt::KeepAspectRatio);
        m_mediaLayout->addWidget(m_videoWidget, 1);
        // The first frame tells the size the window should open at.
        connect(m_videoWidget->videoSink(), &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame &frame) {
            if (!m_video || !m_contentSize.isEmpty() || frame.size().isEmpty())
                return;
            m_contentSize = frame.size();
            resizeToContent();
        });
    }

    m_player = new QMediaPlayer(this);
    // No audio output is set, so nothing is ever heard.
    m_player->setVideoOutput(m_videoWidget);
    m_player->setLoops(QMediaPlayer::Infinite);

    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &text) {
        showMessage(tr("Nie udało się odtworzyć wideo: %1").arg(text));
    });
    // Some backends ignore setLoops() (FFmpeg in Qt 6.4): start over by hand.
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if (status == QMediaPlayer::EndOfMedia) {
            m_player->setPosition(0);
            m_player->play();
        }
    });
    m_scrollArea->hide();
    m_videoWidget->show();
    m_player->setSource(file);
    m_player->play();
}

void ImageViewerDialog::showMessage(const QString &text)
{
    if (m_videoWidget)
        m_videoWidget->hide();
    m_scrollArea->show();
    m_imageLabel->setText(text);
}

void ImageViewerDialog::resizeToContent()
{
    // Opens at the content's own size, capped to ~85% of the screen.
    if (m_contentSize.isEmpty() || m_sized)
        return;
    m_sized = true;
    if (const QScreen *screen = QGuiApplication::primaryScreen()) {
        const QSize available = screen->availableSize();
        const QSize maxSize = available * 0.85;
        int arrows = 0;
        if (!m_nextButton->isHidden())
            arrows = m_previousButton->sizeHint().width() + m_nextButton->sizeHint().width();
        resize(m_contentSize.boundedTo(maxSize).grownBy({40, 60, 40 + arrows, 60})
                   .boundedTo(available - QSize(20, 60))); // room for the title bar
        // It grew from its opening place, perhaps past the bottom edge.
        const QRect area = screen->availableGeometry();
        const int below = frameGeometry().bottom() - area.bottom();
        if (below > 0 && area.contains(frameGeometry().topLeft()))
            move(x(), qMax(area.top(), y() - below));
    }
}

void ImageViewerDialog::updateDisplayedImage()
{
    // A video scales itself (QVideoWidget, KeepAspectRatio).
    if (m_contentSize.isEmpty() || m_video)
        return;

    const QSize target = m_fitCheck->isChecked()
        ? m_contentSize.scaled(m_scrollArea->viewport()->size(), Qt::KeepAspectRatio)
        : m_contentSize;

    if (m_movie) {
        m_movie->setScaledSize(target);
        return;
    }

    m_imageLabel->setPixmap(target == m_contentSize
        ? m_fullPixmap
        : m_fullPixmap.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void ImageViewerDialog::onFitToggled(bool)
{
    updateDisplayedImage();
}

void ImageViewerDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    if (m_fitCheck && m_fitCheck->isChecked())
        updateDisplayedImage();
}
