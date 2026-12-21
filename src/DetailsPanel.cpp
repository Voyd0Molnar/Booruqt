// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "DetailsPanel.h"

#include <QAction>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDesktopServices>
#include <QUrl>

// Draws the thumbnail as large as the room it gets, so that a low window
// makes the picture smaller instead of pushing it under the buttons.
class PreviewLabel : public QLabel {
public:
    using QLabel::QLabel;

    void setPreview(const QPixmap &preview)
    {
        clear();
        m_preview = preview;
        update();
    }
    bool hasPreview() const { return !m_preview.isNull(); }
    void setMessage(const QString &text)
    {
        m_preview = QPixmap();
        setText(text);
    }

    QSize sizeHint() const override { return {kSide, kSide}; }
    QSize minimumSizeHint() const override { return {120, 100}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_preview.isNull()) {
            // Wrapped here, not with setWordWrap(): that would tie the
            // label's height to its text, which a picture does not have.
            QPainter(this).drawText(rect(), int(Qt::AlignCenter) | Qt::TextWordWrap, text());
            return;
        }
        const QSize drawn = m_preview.size().scaled(size().boundedTo({kSide, kSide}), Qt::KeepAspectRatio);
        QRect target(QPoint(), drawn);
        target.moveCenter(rect().center());
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target, m_preview);
    }

private:
    static constexpr int kSide = 280;
    QPixmap m_preview;
};

DetailsPanel::DetailsPanel(QWidget *parent)
    : QWidget(parent)
{
    m_previewLabel = new PreviewLabel(this);
    m_previewLabel->setObjectName(QStringLiteral("detailsPreview"));
    m_previewLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    m_infoLabel = new QLabel(this);
    m_infoLabel->setWordWrap(true);

    m_tagsLabel = new QLabel(this);
    m_tagsLabel->setWordWrap(true);
    m_tagsLabel->setObjectName(QStringLiteral("detailsTagsLabel"));
    m_tagsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    m_tagsLabel->installEventFilter(this);
    connect(m_tagsLabel, &QLabel::linkActivated, this, [this](const QString &link) {
        emit tagActionRequested(tagFromLink(link), TagAction::Search);
    });
    connect(m_tagsLabel, &QLabel::linkHovered, this, [this](const QString &link) {
        m_hoveredTag = tagFromLink(link);
    });
    // Rich text for the colours; every tag in it is escaped (tagsHtml()).
    m_tagsLabel->setTextFormat(Qt::RichText);
    m_tagsLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    // Only the tags scroll; the picture and the buttons stay where they are.
    auto *tagsArea = new QScrollArea(this);
    tagsArea->setObjectName(QStringLiteral("detailsTags"));
    tagsArea->setFrameShape(QFrame::NoFrame);
    tagsArea->setWidgetResizable(true);
    tagsArea->setMinimumHeight(48);
    tagsArea->setWidget(m_tagsLabel);

    m_zoomButton = new QPushButton(tr("Powiększ"), this);
    m_openOriginalButton = new QPushButton(tr("Otwórz oryginał"), this);
    m_openPageButton = new QPushButton(tr("Strona posta"), this);
    m_downloadButton = new QPushButton(tr("Pobierz"), this);
    m_downloadButton->setObjectName(QStringLiteral("detailsDownload"));

    auto *buttonRow1 = new QHBoxLayout();
    buttonRow1->addWidget(m_zoomButton);
    buttonRow1->addWidget(m_downloadButton);

    auto *buttonRow2 = new QHBoxLayout();
    buttonRow2->addWidget(m_openOriginalButton);
    buttonRow2->addWidget(m_openPageButton);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_previewLabel);
    layout->addLayout(buttonRow1);
    layout->addLayout(buttonRow2);
    layout->addWidget(m_infoLabel);
    layout->addWidget(new QLabel(tr("<b>Tagi:</b>"), this));
    layout->addWidget(tagsArea, 1);

    connect(m_zoomButton, &QPushButton::clicked, this, [this]() {
        if (!m_hasPost)
            return;
        if (!viewerMedia(m_currentPost).url.isEmpty())
            emit zoomRequested(m_currentPost);
    });
    connect(m_openOriginalButton, &QPushButton::clicked, this, [this]() {
        if (m_hasPost && !m_currentPost.fileUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_currentPost.fileUrl));
    });
    connect(m_openPageButton, &QPushButton::clicked, this, [this]() {
        if (m_hasPost && !m_currentPost.postPageUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_currentPost.postPageUrl));
    });
    connect(m_downloadButton, &QPushButton::clicked, this, [this]() {
        if (m_hasPost)
            emit downloadRequested(m_currentPost);
    });

    clear();
}

void DetailsPanel::showPost(const Post &post, const QPixmap &preview)
{
    m_currentPost = post;
    m_hasPost = true;

    if (!preview.isNull())
        m_previewLabel->setPreview(preview);
    else
        m_previewLabel->setMessage(tr("(brak podglądu)"));

    // The label is rich text; values from a site or a plugin are escaped so
    // a "<" in them is shown, not parsed as markup.
    m_infoLabel->setText(tr("<b>%1</b> #%2<br>%3x%4 &middot; ocena: %5 &middot; rating: %6")
        .arg(post.sourceName.toHtmlEscaped(), post.id.toHtmlEscaped())
        .arg(post.width).arg(post.height)
        .arg(post.score)
        .arg(post.rating.isEmpty() ? tr("?") : post.rating.toHtmlEscaped()));

    showTags();

    m_openOriginalButton->setEnabled(!post.fileUrl.isEmpty());
    m_openPageButton->setEnabled(!post.postPageUrl.isEmpty());
    m_zoomButton->setEnabled(!viewerMedia(post).url.isEmpty());
    // Downloading needs the full file; without it the manager only errors out.
    m_downloadButton->setEnabled(!post.fileUrl.isEmpty());
}

bool DetailsPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_tagsLabel && event->type() == QEvent::ContextMenu) {
        const auto *menuEvent = static_cast<QContextMenuEvent *>(event);
        // Beside a tag the label's own menu copies the selected text.
        const QString tag = menuEvent->reason() == QContextMenuEvent::Mouse ? tagAt(menuEvent->pos()) : QString();
        if (!tag.isEmpty()) {
            showTagMenu(tag, menuEvent->globalPos());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void DetailsPanel::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_hasPost)
        showTags();
}

QString DetailsPanel::tagAt(const QPoint &pos)
{
    // A label tells which link the mouse enters, not which one is at a point,
    // and says nothing when its text changes under a resting mouse: the arrow
    // keys in the viewer do that. So: out of the label and back in.
    m_hoveredTag.clear();
    for (const QPoint &point : {QPoint(-1, -1), pos}) {
        QMouseEvent move(QEvent::MouseMove, point, m_tagsLabel->mapToGlobal(point), Qt::NoButton, Qt::NoButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(m_tagsLabel, &move);
    }
    return m_hoveredTag;
}

void DetailsPanel::showTagMenu(const QString &tag, const QPoint &globalPos)
{
    // By value: the menu runs an event loop in which the mouse moves on.
    QMenu menu(this);
    const auto add = [&](const QString &text, TagAction action) {
        connect(menu.addAction(text), &QAction::triggered, this,
                [this, tag, action]() { emit tagActionRequested(tag, action); });
    };
    // "&" in a menu text marks a shortcut key.
    const QString shown = QString(tag).replace(QLatin1Char('&'), QStringLiteral("&&"));
    add(tr("Szukaj \"%1\"").arg(shown), TagAction::Search);
    add(tr("Dodaj do wyszukiwania"), TagAction::Add);
    add(tr("Wyklucz z wyszukiwania"), TagAction::Exclude);
    menu.addSeparator();
    add(tr("Dodaj do czarnej listy"), TagAction::Blacklist);
    connect(menu.addAction(tr("Kopiuj tag")), &QAction::triggered, this,
            [tag]() { QGuiApplication::clipboard()->setText(tag); });
    menu.exec(globalPos);
}

void DetailsPanel::showTags()
{
    if (m_currentPost.tags.isEmpty()) {
        m_tagsLabel->setText(tr("(brak tagów)").toHtmlEscaped());
        return;
    }
    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    m_tagsLabel->setText(tagsHtml(m_currentPost, dark, palette().color(QPalette::WindowText)));
}

bool DetailsPanel::isShown(const Post &post) const
{
    return m_hasPost && post.sourceName == m_currentPost.sourceName && post.id == m_currentPost.id;
}

void DetailsPanel::updatePreview(const Post &post, const QPixmap &preview)
{
    if (isShown(post) && !preview.isNull() && !m_previewLabel->hasPreview())
        m_previewLabel->setPreview(preview);
}

void DetailsPanel::setDownloadText(const QString &text)
{
    m_downloadButton->setText(text);
}

void DetailsPanel::updateTagCategories(const Post &post)
{
    if (!isShown(post))
        return;
    m_currentPost.tagCategories = post.tagCategories;
    showTags();
}

QString DetailsPanel::tagFromLink(const QString &link)
{
    return QUrl::fromPercentEncoding(link.mid(link.indexOf(QLatin1Char(':')) + 1).toUtf8());
}

QString DetailsPanel::tagsHtml(const Post &post, bool darkBackground, const QColor &text)
{
    // Percent-encoded, so nothing in a tag can end the attribute.
    const auto linked = [](const QString &tag, const QString &colour) {
        return QStringLiteral("<a href=\"tag:%1\" style=\"color:%2;text-decoration:none\">").arg(
                   QString::fromLatin1(QUrl::toPercentEncoding(tag)), colour)
            + tag.toHtmlEscaped() + QStringLiteral("</a>");
    };
    struct Kind {
        const char *name;
        const char *onDark;
        const char *onLight;
    };
    // Danbooru's and e621's own colours, lightened for a dark background.
    static const Kind kinds[] = {
        {"artist", "#ff8a8b", "#c00004"},   {"copyright", "#c797ff", "#a800aa"},
        {"character", "#35c64a", "#00ab2c"}, {"species", "#f08a5d", "#c0451b"},
        {"general", nullptr, nullptr},       {"meta", "#ead084", "#b37400"},
        {"lore", "#a9d47a", "#4f7a1f"},
    };
    QStringList parts;
    QStringList placed;
    for (const Kind &kind : kinds) {
        const bool general = qstrcmp(kind.name, "general") == 0;
        for (const QString &tag : post.tags) {
            const QString tagKind = post.tagCategories.value(tag);
            // Tags of no known kind sit with the general ones.
            const bool here = tagKind == QLatin1String(kind.name) || (general && tagKind.isEmpty());
            if (!here || placed.contains(tag))
                continue;
            placed.append(tag);
            const char *colour = darkBackground ? kind.onDark : kind.onLight;
            parts.append(linked(tag, colour ? QString::fromLatin1(colour) : text.name()));
        }
    }
    // A kind this list does not name: still shown, as general.
    for (const QString &tag : post.tags) {
        if (!placed.contains(tag))
            parts.append(linked(tag, text.name()));
    }
    return parts.join(QStringLiteral(", "));
}

void DetailsPanel::clear()
{
    m_hasPost = false;
    m_previewLabel->setMessage(tr("Kliknij obraz w galerii, aby zobaczyć szczegóły."));
    m_infoLabel->clear();
    m_tagsLabel->clear();
    m_openOriginalButton->setEnabled(false);
    m_openPageButton->setEnabled(false);
    m_zoomButton->setEnabled(false);
    m_downloadButton->setEnabled(false);
    m_downloadButton->setText(tr("Pobierz"));
}
