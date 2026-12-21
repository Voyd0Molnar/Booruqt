// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "GalleryView.h"
#include "GalleryModel.h"
#include "ThumbnailLoader.h"

#include <QCoreApplication>
#include <QListView>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QUrl>

namespace {

// The delegate draws the thumbnail inside this margin of its cell.
constexpr int kCellMargin = 4;

// Where a cell draws its thumbnail: as large as fits, centered.
QRect pictureRect(const QRect &cell, const QSize &pixmapSize)
{
    const QRect target = cell.adjusted(kCellMargin, kCellMargin, -kCellMargin, -kCellMargin);
    const QSize fitted = pixmapSize.scaled(target.size(), Qt::KeepAspectRatio);
    return QRect(QPoint(target.x() + (target.width() - fitted.width()) / 2,
                        target.y() + (target.height() - fitted.height()) / 2), fitted);
}

// The disc in the picture's corner: a tick on green for a file that is here,
// an arrow for one on its way. The ring keeps it apart from any picture.
void paintDownloadMark(QPainter *painter, const QRect &picture, const QPalette &palette, bool saved)
{
    const qreal side = qBound(16, picture.width() / 9, 24);
    const QRectF disc(picture.right() - side - 3, picture.bottom() - side - 3, side, side);
    painter->setPen(QPen(palette.color(QPalette::Base), 2));
    painter->setBrush(saved ? QColor(0x2e, 0x8b, 0x57) : palette.color(QPalette::Button));
    painter->drawEllipse(disc);

    painter->setPen(QPen(saved ? QColor(Qt::white) : palette.color(QPalette::ButtonText), side / 9,
                         Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const auto at = [&disc](qreal x, qreal y) {
        return QPointF(disc.x() + x * disc.width(), disc.y() + y * disc.height());
    };
    if (saved) {
        painter->drawPolyline(QPolygonF({at(0.29, 0.52), at(0.44, 0.67), at(0.72, 0.36)}));
    } else {
        painter->drawLine(at(0.5, 0.26), at(0.5, 0.72));
        painter->drawPolyline(QPolygonF({at(0.31, 0.53), at(0.5, 0.72), at(0.69, 0.53)}));
    }
}

// Paints each cell as a fixed-size, letterboxed, centered thumbnail.
class ThumbnailDelegate : public QStyledItemDelegate {
public:
    explicit ThumbnailDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    void setCellSize(const QSize &size) { m_cellSize = size; }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return m_cellSize;
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);

        const QRect cellRect = option.rect;
        if (option.state & QStyle::State_Selected)
            painter->fillRect(cellRect, option.palette.highlight());
        else
            painter->fillRect(cellRect, option.palette.base());

        const QPixmap pixmap = index.data(GalleryModel::ThumbnailRole).value<QPixmap>();
        if (!pixmap.isNull()) {
            // Thumbnails arrive at the size of the cell, so this is normally
            // a plain copy. Only between a change of the cell size and the
            // arrival of the re-decoded thumbnail is one stretched, and then
            // by the painter: no scaled copy is built on every repaint.
            const QRect picture = pictureRect(cellRect, pixmap.size());
            if (picture.size() == pixmap.size()) {
                painter->drawPixmap(picture.topLeft(), pixmap);
            } else {
                painter->setRenderHint(QPainter::SmoothPixmapTransform);
                painter->drawPixmap(picture, pixmap);
            }
            const auto mark = GalleryModel::DownloadMark(index.data(GalleryModel::DownloadMarkRole).toInt());
            if (mark == GalleryModel::DownloadMark::Running || mark == GalleryModel::DownloadMark::Saved)
                paintDownloadMark(painter, picture, option.palette, mark == GalleryModel::DownloadMark::Saved);
        } else {
            painter->setPen(option.palette.color(QPalette::Disabled, QPalette::Text));
            painter->drawText(cellRect, Qt::AlignCenter, QCoreApplication::translate("GalleryView", "..."));
        }

        painter->restore();
    }

private:
    QSize m_cellSize{GalleryView::kDefaultThumbnailSize, GalleryView::kDefaultThumbnailSize};
};

} // namespace

namespace GalleryView {

QSize thumbnailSizeForCell(const QSize &cell)
{
    return cell - QSize(2 * kCellMargin, 2 * kCellMargin);
}

void configure(QListView *view)
{
    view->setViewMode(QListView::IconMode);
    view->setResizeMode(QListView::Adjust);
    view->setMovement(QListView::Static);
    view->setUniformItemSizes(true);
    view->setSpacing(4);
    view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view->setContextMenuPolicy(Qt::CustomContextMenu);

    const QSize cellSize(kDefaultThumbnailSize, kDefaultThumbnailSize);
    auto *delegate = new ThumbnailDelegate(view);
    delegate->setCellSize(cellSize);
    view->setItemDelegate(delegate);
    view->setGridSize(cellSize);
}

void setCellSize(QListView *view, const QSize &size)
{
    view->setGridSize(size);
    // Safe: configure() installed exactly this delegate; it has no Q_OBJECT
    // to cast with.
    static_cast<ThumbnailDelegate *>(view->itemDelegate())->setCellSize(size);
    view->doItemsLayout();
}

bool isOnPicture(const QListView *view, const QPoint &pos)
{
    const QModelIndex index = view->indexAt(pos);
    const QPixmap pixmap = index.data(GalleryModel::ThumbnailRole).value<QPixmap>();
    return !pixmap.isNull() && pictureRect(view->visualRect(index), pixmap.size()).contains(pos);
}

// Rows are laid out in model order, so their tops never decrease going down
// the model: a binary search finds the first visible row and the loop stops
// at the first row below the viewport. The cost is the visible rows, not the
// whole model, which matters with autoscroll running every 40 ms over
// thousands of rows.
QVector<int> visibleRows(const QListView *view, const GalleryModel *model)
{
    const int rowCount = model->rowCount();
    const int viewportHeight = view->viewport()->height();

    int low = 0;
    int high = rowCount;
    while (low < high) {
        const int mid = low + (high - low) / 2;
        if (view->visualRect(model->index(mid)).bottom() < 0)
            low = mid + 1;
        else
            high = mid;
    }

    QVector<int> rows;
    for (int row = low; row < rowCount; ++row) {
        if (view->visualRect(model->index(row)).top() > viewportHeight)
            break;
        rows.append(row);
    }
    return rows;
}

void requestVisibleRows(QListView *view, GalleryModel *model, ThumbnailLoader *loader)
{
    const QVector<int> rows = visibleRows(view, model);
    for (const int row : rows) {
        if (model->index(row).data(GalleryModel::ThumbnailRequestedRole).toBool())
            continue;
        model->markThumbnailRequested(row);
        loader->request(row, QUrl(model->postAt(row).previewUrl));
    }
}

void reloadThumbnails(QListView *view, GalleryModel *model, ThumbnailLoader *loader)
{
    // In-flight requests still carry the old size.
    loader->cancelAll();
    model->requestThumbnailsAgain();
    requestVisibleRows(view, model, loader);
}

} // namespace GalleryView
