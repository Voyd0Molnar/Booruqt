// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "LibraryTab.h"
#include "Blacklist.h"
#include "DownloadManager.h"
#include "FileTrash.h"
#include "FolderAccessGuard.h"
#include "GalleryModel.h"
#include "GalleryView.h"
#include "LibraryDatabase.h"
#include "LibraryImport.h"
#include "Paging.h"
#include "TagLineEdit.h"
#include "ThumbnailLoader.h"
#include "AnimatedThumbnails.h"

#include <QAbstractItemView>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFileSystemModel>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QDrag>
#include <QMouseEvent>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QStringListModel>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kLibraryPageSize = 300;
constexpr int kFilterDelayMs = 300;
// Stands for "every folder" where a folder below the main one is named.
const QString kAllFolders = QStringLiteral("*");
constexpr int kTagSuggestDelayMs = 120;
// Downloads of one batch finish one after another; the list is read once.
constexpr int kLibraryRefreshDelayMs = 500;

// A path as typed: "~" is the home folder, surrounding spaces and quotes
// (pasted from a file manager) go.
QString expandedPath(const QString &typed)
{
    QString path = typed.trimmed();
    if (path.size() >= 2 && ((path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')))
                             || (path.startsWith(QLatin1Char('\'')) && path.endsWith(QLatin1Char('\''))))) {
        path = path.mid(1, path.size() - 2).trimmed();
    }
    if (path == QStringLiteral("~"))
        path = QDir::homePath();
    else if (path.startsWith(QStringLiteral("~/")))
        path = QDir::homePath() + path.mid(1);
    return path.isEmpty() ? path : QDir::cleanPath(QDir::fromNativeSeparators(path));
}

// rename() fails across filesystems; falls back to copy + remove.
bool moveFileOnce(const QString &from, const QString &to)
{
    if (QFile::rename(from, to))
        return true;
    if (!QFile::copy(from, to))
        return false;
    if (QFile::remove(from))
        return true;
    QFile::remove(to);
    return false;
}

// Windows refuses to move a file another thread or program has open for
// that moment - this tab decoding its thumbnail, an antivirus scan - so a
// failed move is tried again a few times before the file counts as skipped.
bool moveFile(const QString &from, const QString &to)
{
    constexpr int kAttempts = 5;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
        if (attempt > 0)
            QThread::msleep(100);
        if (moveFileOnce(from, to))
            return true;
        if (!QFile::exists(from))
            return false; // nothing to wait for
    }
    return false;
}

// A grid whose pictures can be dragged into other programs. They get copies:
// moving the file out would leave the library with an entry for nothing.
class DragOutView : public QListView {
public:
    DragOutView(const LibraryTab *tab, QWidget *parent) : QListView(parent), m_tab(tab) {}

protected:
    void startDrag(Qt::DropActions) override
    {
        QMimeData *files = m_tab->selectedFiles();
        if (!files)
            return;
        auto *drag = new QDrag(this);
        drag->setMimeData(files);
        const QPixmap picture = currentIndex().data(GalleryModel::ThumbnailRole).value<QPixmap>();
        if (!picture.isNull())
            drag->setPixmap(picture.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        drag->exec(Qt::CopyAction);
    }

private:
    const LibraryTab *m_tab;
};

} // namespace

LibraryTab::LibraryTab(LibraryDatabase *library, DownloadManager *downloadManager, QWidget *parent)
    : QWidget(parent),
      m_library(library),
      m_downloadManager(downloadManager)
{
    buildUi();
    setupTagCompleter();
    m_libraryAnimations = new AnimatedThumbnails(m_libraryView, m_libraryModel, this);

    // The loader starts at the default cell; a slider change resizes it.
    m_libraryThumbnailLoader->setTargetSize(GalleryView::thumbnailSizeForCell(
        QSize(GalleryView::kDefaultThumbnailSize, GalleryView::kDefaultThumbnailSize)));

    connect(m_libraryThumbnailLoader, &ThumbnailLoader::thumbnailReady, this, &LibraryTab::onLibraryThumbnailReady);
    connect(m_libraryView->verticalScrollBar(), &QScrollBar::valueChanged,
            this, &LibraryTab::requestVisibleLibraryThumbnails);
    connect(m_libraryView, &QListView::customContextMenuRequested,
            this, &LibraryTab::showLibraryContextMenu);
    connect(m_libraryView, &QListView::clicked, this, &LibraryTab::onLibraryClicked);
    // Searching again on purpose deals a new random order; the library
    // refreshing itself after a download keeps the one on screen.
    const auto searchAnew = [this]() {
        m_librarySeed = QRandomGenerator::global()->generate();
        searchTypedTags();
    };
    connect(m_libraryTagsEdit, &QLineEdit::returnPressed, this, searchAnew);
    // activated, not currentIndexChanged: picking "random" again deals again.
    connect(m_librarySortCombo, &QComboBox::activated, this, [this, searchAnew]() {
        QSettings().setValue(QStringLiteral("librarySort"), m_librarySortCombo->currentData().toInt());
        searchAnew();
    });
    connect(m_newFolderButton, &QPushButton::clicked, this, [this]() { createLibraryFolder(QString()); });
    connect(m_importButton, &QPushButton::clicked, this, &LibraryTab::chooseFilesToImport);
    // Files and folders dropped on the grid are imported too.
    m_libraryView->viewport()->setAcceptDrops(true);
    m_libraryView->viewport()->installEventFilter(this);
    connect(m_sidebarButton, &QToolButton::toggled, this, [this](bool shown) {
        QSettings().setValue(QStringLiteral("librarySidebar"), shown);
        m_libraryFolderPane->setVisible(shown);
        updateSidebarButton();
    });
    connect(m_libraryFolderTree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        m_currentFolder = item->data(0, Qt::UserRole).toString();
        updateSidebarButton();
        searchLibrary();
    });
    connect(m_libraryFolderTree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) {
        m_expandedFolders.insert(item->data(0, Qt::UserRole).toString());
    });
    connect(m_libraryFolderTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *item) {
        m_expandedFolders.remove(item->data(0, Qt::UserRole).toString());
    });
    connect(m_libraryFolderTree, &QTreeWidget::customContextMenuRequested,
            this, &LibraryTab::showFolderContextMenu);

    // More posts are read as the end comes near, and until the view is full.
    connect(m_libraryView->verticalScrollBar(), &QScrollBar::valueChanged, this, &LibraryTab::fillViewSoon);
    connect(m_libraryView->verticalScrollBar(), &QScrollBar::rangeChanged, this, &LibraryTab::fillViewSoon);

    // The list follows the tags being typed, after a pause in typing.
    m_libraryFilterTimer = new QTimer(this);
    m_libraryFilterTimer->setSingleShot(true);
    m_libraryFilterTimer->setInterval(kFilterDelayMs);
    connect(m_libraryFilterTimer, &QTimer::timeout, this, &LibraryTab::searchLibrary);

    m_thumbnailReloadTimer = new QTimer(this);
    m_thumbnailReloadTimer->setSingleShot(true);
    m_thumbnailReloadTimer->setInterval(GalleryView::kThumbnailReloadDelayMs);
    connect(m_thumbnailReloadTimer, &QTimer::timeout, this, [this]() {
        GalleryView::reloadThumbnails(m_libraryView, m_libraryModel, m_libraryThumbnailLoader);
    });

    m_libraryRefreshTimer = new QTimer(this);
    m_libraryRefreshTimer->setSingleShot(true);
    m_libraryRefreshTimer->setInterval(kLibraryRefreshDelayMs);
    connect(m_libraryRefreshTimer, &QTimer::timeout, this, &LibraryTab::refreshIfLibraryChanged);

    // Delete key removes selected library items, scoped to focus.
    auto *deleteShortcut = new QShortcut(QKeySequence::Delete, m_libraryView);
    deleteShortcut->setContext(Qt::WidgetShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, &LibraryTab::deleteSelectedLibraryItems);
}

void LibraryTab::start()
{
    m_restoreTimer = new QTimer(this);
    m_restoreTimer->setSingleShot(true);
    m_restoreTimer->setInterval(300);
    connect(m_restoreTimer, &QTimer::timeout, this, &LibraryTab::showWhatCameBack);
    takeBackFromTrash();
    populateLibraryFolders();
    searchLibrary();
}

void LibraryTab::applyThumbnailSize(int value)
{
    const QSize size(value, value);
    if (m_librarySizeSlider->value() != value) {
        const QSignalBlocker blocker(m_librarySizeSlider);
        m_librarySizeSlider->setValue(value);
    }
    const QSize thumbnailSize = GalleryView::thumbnailSizeForCell(size);
    // Thumbnails already shown were decoded for the old size: too small ones
    // would stay blurred, too large ones would be scaled on every repaint.
    if (thumbnailSize != m_libraryThumbnailLoader->targetSize() && m_libraryModel->rowCount() > 0)
        m_thumbnailReloadTimer->start();
    m_libraryThumbnailLoader->setTargetSize(thumbnailSize);
    GalleryView::setCellSize(m_libraryView, size);
    requestVisibleLibraryThumbnails();
}

void LibraryTab::noteLibraryChanged()
{
    m_libraryChanged = true;
    m_libraryRefreshTimer->start();
}

void LibraryTab::refreshIfLibraryChanged()
{
    if (!m_libraryChanged)
        return;
    // Reading the list again drops the selection and scrolls to the top.
    const bool untouched = !m_libraryView->selectionModel()->hasSelection()
        && m_libraryView->verticalScrollBar()->value() == 0;
    // Hidden: showEvent() reads it. Being worked with: it stays marked for
    // showEvent() or the next search.
    if (!isVisible() || !untouched)
        return;
    populateLibraryFolders();
    searchLibrary();
}

bool LibraryTab::takeBackFromTrash()
{
    if (!m_library)
        return false;
    const QStringList files = m_library->restoreTrashed();
    for (const QString &file : files) {
        // A file manager hides the sidecar in the trash, so it is easily left
        // behind there.
        const QString sidecar = DownloadManager::sidecarPathFor(file);
        const QStringList tags = m_library->tagState(file).tags;
        if (!tags.isEmpty() && !QFile::exists(sidecar) && FolderAccessGuard::isAllowed(sidecar))
            DownloadManager::writeSidecar(sidecar, tags);
    }
    watchForRestoredFiles();
    return !files.isEmpty();
}

void LibraryTab::showWhatCameBack()
{
    if (!takeBackFromTrash())
        return;
    // At once, even if that scrolls to the top: the user has just restored
    // the file and looks for it.
    m_libraryChanged = true;
    if (isVisible()) {
        populateLibraryFolders();
        searchLibrary();
    }
}

void LibraryTab::watchForRestoredFiles()
{
    // Not on Windows, where a watched folder cannot be renamed or deleted;
    // there the files are looked for when the window is active again.
#ifndef Q_OS_WIN
    if (!m_library)
        return;
    QSet<QString> folders;
    for (const QString &path : m_library->trashedPaths())
        folders.insert(QFileInfo(path).absolutePath());
    if (folders.isEmpty() && !m_restoreWatcher)
        return;
    if (!m_restoreWatcher) {
        m_restoreWatcher = new QFileSystemWatcher(this);
        connect(m_restoreWatcher, &QFileSystemWatcher::directoryChanged, m_restoreTimer, qOverload<>(&QTimer::start));
    }
    QStringList drop;
    for (const QString &watched : m_restoreWatcher->directories()) {
        if (!folders.remove(watched))
            drop.append(watched);
    }
    folders.removeIf([](const QString &folder) { return !QFileInfo::exists(folder); });
    if (!drop.isEmpty())
        m_restoreWatcher->removePaths(drop);
    if (!folders.isEmpty())
        m_restoreWatcher->addPaths(folders.values());
#endif
}

bool LibraryTab::event(QEvent *event)
{
    // Back from the file manager, perhaps, where the trash is. Unlike
    // ActivationChange this one reaches the widgets inside the window.
    if (event->type() == QEvent::WindowActivate && m_restoreTimer)
        m_restoreTimer->start();
    return QWidget::event(event);
}

void LibraryTab::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (takeBackFromTrash())
        m_libraryChanged = true;
    // Folders may have been made or removed in a file manager meanwhile.
    const QString folder = m_currentFolder;
    populateLibraryFolders();
    if (m_libraryChanged || m_currentFolder != folder)
        searchLibrary();
    fillViewSoon();
}

void LibraryTab::setupTagCompleter()
{
    // setWidget() instead of QLineEdit::setCompleter(): only the tag being
    // typed gets replaced, not the whole line. Arrow keys work in the popup.
    m_libraryTagSuggestModel = new QStringListModel(this);
    m_libraryTagCompleter = new QCompleter(m_libraryTagSuggestModel, this);
    m_libraryTagCompleter->setCaseSensitivity(Qt::CaseInsensitive);
    m_libraryTagCompleter->setCompletionMode(QCompleter::PopupCompletion);
    m_libraryTagCompleter->setWidget(m_libraryTagsEdit);
    connect(m_libraryTagCompleter, QOverload<const QString &>::of(&QCompleter::activated), this,
            [this](const QString &tag) { m_libraryTagsEdit->acceptCompletion(tag); });
    connect(m_libraryTagsEdit, &QLineEdit::textEdited, this, &LibraryTab::onLibraryTagsEdited);

    m_libraryTagSuggestTimer = new QTimer(this);
    m_libraryTagSuggestTimer->setSingleShot(true);
    m_libraryTagSuggestTimer->setInterval(kTagSuggestDelayMs);
    connect(m_libraryTagSuggestTimer, &QTimer::timeout, this, &LibraryTab::showLibraryTagSuggestions);

    // Installed after QCompleter's own filter, so this one sees keys first.
    m_libraryTagCompleter->popup()->installEventFilter(this);
}

bool LibraryTab::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_libraryView->viewport()) {
        if (event->type() == QEvent::Resize)
            fillViewSoon();
        const auto localPaths = [](const QMimeData *mime) {
            QStringList paths;
            if (mime && mime->hasUrls()) {
                for (const QUrl &url : mime->urls()) {
                    if (url.isLocalFile())
                        paths.append(url.toLocalFile());
                }
            }
            return paths;
        };
        // Dragging over the empty part of a cell still selects.
        if (event->type() == QEvent::MouseButtonPress)
            m_libraryView->setDragEnabled(
                GalleryView::isOnPicture(m_libraryView, static_cast<QMouseEvent *>(event)->position().toPoint()));
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto *drag = static_cast<QDragMoveEvent *>(event);
            // Its own pictures on their way out: they are in the library.
            if (drag->source() == m_libraryView) {
                drag->ignore();
                return true;
            }
            if (!localPaths(drag->mimeData()).isEmpty()) {
                drag->setDropAction(Qt::CopyAction);
                drag->accept();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto *drop = static_cast<QDropEvent *>(event);
            const QStringList paths = localPaths(drop->mimeData());
            if (!paths.isEmpty()) {
                drop->setDropAction(Qt::CopyAction);
                drop->accept();
                // After the drop has ended: the question would otherwise
                // open while the file manager still waits for an answer.
                QTimer::singleShot(0, this, [this, paths]() { importPaths(paths); });
                return true;
            }
        }
    }
    if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            // With no row highlighted the list has nothing to accept, so the
            // keypress belongs to the search rather than to the completer.
            if (watched == m_libraryTagCompleter->popup()
                && !m_libraryTagCompleter->popup()->currentIndex().isValid()) {
                m_libraryTagCompleter->popup()->hide();
                m_libraryTagsEdit->clearSuggestion();
                searchTypedTags();
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

QMimeData *LibraryTab::selectedFiles() const
{
    QModelIndexList selected = m_libraryView->selectionModel()->selectedIndexes();
    std::sort(selected.begin(), selected.end());
    QList<QUrl> urls;
    for (const QModelIndex &index : std::as_const(selected)) {
        const QString path = m_libraryModel->postAt(index.row()).localFilePath;
        if (QFile::exists(path))
            urls.append(QUrl::fromLocalFile(path));
    }
    if (urls.isEmpty())
        return nullptr;
    auto *files = new QMimeData;
    files->setUrls(urls);
    return files;
}

void LibraryTab::searchTag(const QString &tag)
{
    m_libraryTagsEdit->clearSuggestion();
    m_libraryTagsEdit->setText(tag);
    searchTypedTags();
}

void LibraryTab::addTagToSearch(const QString &tag, bool exclude)
{
    searchTag(TagLineEdit::withTag(m_libraryTagsEdit->text(), tag, exclude));
}

void LibraryTab::searchTypedTags()
{
    m_libraryFilterTimer->stop();
    // A suggestion arriving now would cover the results.
    m_libraryTagSuggestTimer->stop();
    m_followTyping = false;
    searchLibrary();
}

void LibraryTab::onLibraryTagsEdited()
{
    m_followTyping = true;
    m_libraryFilterTimer->start();

    const QString token = m_libraryTagsEdit->currentToken();
    if (token.size() < 2 || !m_library) {
        m_libraryTagSuggestTimer->stop();
        m_libraryTagCompleter->popup()->hide();
        return;
    }
    m_libraryTagSuggestTimer->start();
}

void LibraryTab::showLibraryTagSuggestions()
{
    // Read again: the text may have changed while the timer ran.
    const QString token = m_libraryTagsEdit->currentToken();
    if (token.size() < 2 || !m_library)
        return;
    QStringList tags = m_library->suggestTags(token, 10);
    if (tags.isEmpty() && token.size() > 2 && token.startsWith(QLatin1Char('-'))) {
        tags = m_library->suggestTags(token.mid(1), 10);
        for (QString &tag : tags)
            tag.prepend(QLatin1Char('-'));
    }
    showTagSuggestions(m_libraryTagCompleter, tags, token);
}

void LibraryTab::buildUi()
{
    m_libraryModel = new GalleryModel(this);
    m_libraryModel->setDraggable(true);
    // Library thumbnails are local files: nothing to cache.
    m_libraryThumbnailLoader = new ThumbnailLoader(this, /*useDiskCache=*/false);

    auto *rootLayout = new QVBoxLayout(this);

    auto *topBar = new QHBoxLayout();
    // A word, not an icon: not every platform has an icon theme.
    m_sidebarButton = new QToolButton(this);
    m_sidebarButton->setObjectName(QStringLiteral("librarySidebarButton"));
    m_sidebarButton->setCheckable(true);
    m_sidebarButton->setToolTip(tr("Pokaż albo schowaj listę folderów"));
    topBar->addWidget(m_sidebarButton);
    m_libraryTagsEdit = new TagLineEdit(this);
    m_libraryTagsEdit->setObjectName(QStringLiteral("libraryTagsEdit"));
    m_libraryTagsEdit->setPlaceholderText(tr("filtruj po tagach (puste = wszystko)..."));
    topBar->addWidget(m_libraryTagsEdit, 1);
    m_librarySortCombo = new QComboBox(this);
    m_librarySortCombo->setObjectName(QStringLiteral("librarySortCombo"));
    m_librarySortCombo->addItem(tr("Najnowsze"), int(LibraryDatabase::Sort::Newest));
    m_librarySortCombo->addItem(tr("Najstarsze"), int(LibraryDatabase::Sort::Oldest));
    m_librarySortCombo->addItem(tr("Najwyżej oceniane"), int(LibraryDatabase::Sort::Score));
    m_librarySortCombo->addItem(tr("Największa rozdzielczość"), int(LibraryDatabase::Sort::Resolution));
    m_librarySortCombo->addItem(tr("Losowo"), int(LibraryDatabase::Sort::Random));
    m_librarySortCombo->setToolTip(tr("Kolejność wyników w bibliotece"));
    {
        const int saved = m_librarySortCombo->findData(QSettings().value(QStringLiteral("librarySort"), 0).toInt());
        m_librarySortCombo->setCurrentIndex(saved < 0 ? 0 : saved);
    }
    m_librarySeed = QRandomGenerator::global()->generate();
    topBar->addWidget(m_librarySortCombo);
    m_importButton = new QPushButton(tr("Importuj pliki..."), this);
    m_importButton->setObjectName(QStringLiteral("importButton"));
    m_importButton->setToolTip(tr("Kopiuje obrazy i wideo z dowolnego miejsca do wybranego folderu biblioteki. "
                                  "Pliki i foldery można też upuścić na siatkę."));
    topBar->addWidget(m_importButton);
    rootLayout->addLayout(topBar);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_libraryFolderPane = new QWidget(splitter);
    auto *paneLayout = new QVBoxLayout(m_libraryFolderPane);
    paneLayout->setContentsMargins(0, 0, 0, 0);
    m_libraryFolderTree = new QTreeWidget(m_libraryFolderPane);
    m_libraryFolderTree->setObjectName(QStringLiteral("libraryFolders"));
    m_libraryFolderTree->setColumnCount(2);
    m_libraryFolderTree->setHeaderHidden(true);
    m_libraryFolderTree->header()->setStretchLastSection(false);
    m_libraryFolderTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_libraryFolderTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_libraryFolderTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_newFolderButton = new QPushButton(tr("Nowy folder..."), m_libraryFolderPane);
    paneLayout->addWidget(m_libraryFolderTree, 1);
    paneLayout->addWidget(m_newFolderButton);
    m_libraryFolderPane->setMinimumWidth(120);
    splitter->addWidget(m_libraryFolderPane);

    m_libraryView = new DragOutView(this, splitter);
    // The object names are for the tests, which find the widgets by them.
    m_libraryView->setObjectName(QStringLiteral("libraryView"));
    m_libraryView->setModel(m_libraryModel);
    GalleryView::configure(m_libraryView);
    splitter->addWidget(m_libraryView);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setCollapsible(0, false); // the button hides it
    splitter->setSizes({190, 700});
    rootLayout->addWidget(splitter, 1);
    const bool sidebar = QSettings().value(QStringLiteral("librarySidebar"), true).toBool();
    m_sidebarButton->setChecked(sidebar);
    m_libraryFolderPane->setVisible(sidebar);
    updateSidebarButton();

    m_libraryStatusLabel = new QLabel(this);
    m_libraryStatusLabel->setObjectName(QStringLiteral("libraryStatusLabel"));
    m_libraryStatusLabel->setWordWrap(true);
    m_librarySizeSlider = new QSlider(Qt::Horizontal, this);
    m_librarySizeSlider->setRange(120, 400);
    m_librarySizeSlider->setValue(GalleryView::kDefaultThumbnailSize);
    m_librarySizeSlider->setFixedWidth(140);
    m_librarySizeSlider->setToolTip(tr("Rozmiar miniatur"));
    m_librarySizeSlider->setAccessibleName(tr("Rozmiar miniatur"));
    connect(m_librarySizeSlider, &QSlider::valueChanged, this, &LibraryTab::thumbnailSizeChanged);
    auto *bottomBar = new QHBoxLayout();
    bottomBar->addWidget(m_libraryStatusLabel, 1);
    bottomBar->addWidget(m_librarySizeSlider);
    rootLayout->addLayout(bottomBar);
}

void LibraryTab::chooseDownloadDir()
{
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("downloadDirDialog"));
    dialog.setWindowTitle(tr("Folder pobierania"));
    dialog.resize(560, 0);
    auto *layout = new QVBoxLayout(&dialog);
    auto *label = new QLabel(tr("Główny folder biblioteki - tu trafiają pobrane pliki:"), &dialog);
    layout->addWidget(label);

    auto *row = new QHBoxLayout();
    auto *edit = new QLineEdit(QDir::toNativeSeparators(m_downloadManager->downloadDir()), &dialog);
    edit->setObjectName(QStringLiteral("downloadDirEdit"));
    edit->setClearButtonEnabled(true);
    // Folders are suggested while typing.
    auto *folders = new QFileSystemModel(&dialog);
    folders->setFilter(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Drives);
    folders->setRootPath(QString());
    auto *completer = new QCompleter(folders, &dialog);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    edit->setCompleter(completer);
    auto *browse = new QPushButton(tr("Przeglądaj..."), &dialog);
    row->addWidget(edit, 1);
    row->addWidget(browse);
    layout->addLayout(row);
    label->setBuddy(edit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);

    connect(browse, &QPushButton::clicked, &dialog, [&dialog, edit]() {
        const QString picked = QFileDialog::getExistingDirectory(&dialog, tr("Folder pobierania"),
                                                                 expandedPath(edit->text()));
        if (!picked.isEmpty())
            edit->setText(QDir::toNativeSeparators(picked));
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    // Checked before the dialog closes, so a mistyped path can be corrected.
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, edit]() {
        const QString path = expandedPath(edit->text());
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) {
            QMessageBox::warning(&dialog, tr("Folder pobierania"),
                tr("Podaj pełną ścieżkę folderu, na przykład %1.")
                    .arg(QDir::toNativeSeparators(QDir::homePath() + QStringLiteral("/Pictures/blairqt"))));
            return;
        }
        const QFileInfo info(path);
        if (info.exists() && !info.isDir()) {
            QMessageBox::warning(&dialog, tr("Folder pobierania"),
                tr("%1 to plik, nie folder.").arg(QDir::toNativeSeparators(path)));
            return;
        }
        if (!info.exists()) {
            if (QMessageBox::question(&dialog, tr("Folder pobierania"),
                    tr("Folder %1 nie istnieje. Utworzyć go?").arg(QDir::toNativeSeparators(path)),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes) {
                return;
            }
            if (!QDir().mkpath(path)) {
                QMessageBox::warning(&dialog, tr("Folder pobierania"),
                    tr("Nie można utworzyć folderu %1.").arg(QDir::toNativeSeparators(path)));
                return;
            }
        }
        edit->setText(QDir::toNativeSeparators(path));
        dialog.accept();
    });

    if (dialog.exec() != QDialog::Accepted)
        return;
    changeDownloadDir(expandedPath(edit->text()));
}

void LibraryTab::changeDownloadDir(const QString &newDir)
{
    const QString oldDir = m_downloadManager->downloadDir();
    const QString dir = QDir::cleanPath(newDir);
    if (dir.isEmpty())
        return;

    const QString oldCanonical = QDir(oldDir).canonicalPath();
    const QString newCanonical = QDir(dir).canonicalPath();
    const bool sameDir = oldCanonical == newCanonical;
    // One folder inside the other would copy the tree into itself.
    const bool nested = !sameDir && !oldCanonical.isEmpty() && !newCanonical.isEmpty()
        && (newCanonical.startsWith(oldCanonical + QLatin1Char('/'))
            || oldCanonical.startsWith(newCanonical + QLatin1Char('/')));

    // The library's files of the old folder: still there (they can be moved
    // along), or already in the new one, at the same place under it (moved
    // by hand: only their entries need the new path).
    QVector<Post> oldPosts;
    QVector<QPair<QString, QString>> foundMoved;
    if (!sameDir && m_library && m_library->isOpen()) {
        const QDir oldRoot(oldDir);
        const QDir newRoot(dir);
        const QVector<Post> indexed = m_library->search(QString(), -1, 0, oldDir, /*includeSubdirs=*/true);
        for (const Post &post : indexed) {
            if (QFile::exists(post.localFilePath)) {
                oldPosts.append(post);
                continue;
            }
            const QString there = newRoot.filePath(oldRoot.relativeFilePath(QDir::cleanPath(post.localFilePath)));
            if (QFile::exists(there))
                foundMoved.append({post.localFilePath, there});
        }
    }
    if (nested)
        oldPosts.clear();

    if (nested) {
        QMessageBox::information(this, tr("Folder pobierania"),
            tr("Jeden z folderów zawiera się w drugim, więc pliki nie zostaną przeniesione. "
               "Folder pobierania zostanie zmieniony, a dotychczasowe pliki zostaną na miejscu."));
    }

    bool moveLibrary = false;
    if (!oldPosts.isEmpty()) {
        moveLibrary = QMessageBox::question(this, tr("Folder pobierania"),
            tr("W starym folderze jest %1 plik(ów) z biblioteki. Przenieść je razem z podfolderami "
               "i tagami do nowego folderu?\n\nNie - pliki zostaną w starym miejscu i będą widoczne "
               "tylko w \"(wszystkie foldery)\".").arg(oldPosts.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
    }

    m_downloadManager->setDownloadDir(dir);
    QSettings settings;
    settings.setValue(QStringLiteral("downloadDir"), dir);

    QStringList messages;
    if (!foundMoved.isEmpty()) {
        m_library->updatePostPaths(foundMoved);
        messages.append(tr("Podpięto %1 plik(ów) biblioteki, które już były w nowym folderze.").arg(foundMoved.size()));
    }
    if (moveLibrary)
        messages.append(relocateLibrary(oldDir, dir, oldPosts));

    ensureDownloadFolder();
    populateLibraryFolders();
    searchLibrary();
    if (!messages.isEmpty())
        m_libraryStatusLabel->setText(messages.join(QLatin1Char(' ')));
}

QString LibraryTab::relocateLibrary(const QString &oldDir, const QString &newDir, const QVector<Post> &posts)
{
    const QDir oldRoot(oldDir);
    const QDir newRoot(newDir);

    // Recreates every subfolder, including empty ones.
    QDirIterator it(oldDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        newRoot.mkpath(oldRoot.relativeFilePath(it.filePath()));
    }

    QProgressDialog progress(tr("Przenoszenie biblioteki..."), tr("Anuluj"), 0, posts.size(), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);

    // Path updates are written in batches: one transaction per file meant
    // one disk sync per file. Batches stay small so that a crash mid-move
    // leaves at most this many index entries behind the files on disk.
    constexpr int kPathBatchSize = 100;
    QVector<QPair<QString, QString>> pendingPaths;

    int moved = 0;
    int skipped = 0;
    for (int i = 0; i < posts.size(); ++i) {
        progress.setValue(i);
        if (progress.wasCanceled())
            break;

        const QString oldPath = posts.at(i).localFilePath;
        const QString newPath = newRoot.filePath(oldRoot.relativeFilePath(oldPath));
        QDir().mkpath(QFileInfo(newPath).absolutePath());
        if (QFile::exists(newPath) || !moveFile(oldPath, newPath)) {
            ++skipped;
            continue;
        }

        const QString oldSidecar = DownloadManager::sidecarPathFor(oldPath);
        if (QFile::exists(oldSidecar))
            moveFile(oldSidecar, DownloadManager::sidecarPathFor(newPath));
        pendingPaths.append({oldPath, newPath});
        if (pendingPaths.size() >= kPathBatchSize) {
            m_library->updatePostPaths(pendingPaths);
            pendingPaths.clear();
        }
        ++moved;
    }
    m_library->updatePostPaths(pendingPaths);
    progress.setValue(posts.size());

    return skipped == 0
        ? tr("Przeniesiono %1 plik(ów) do %2.").arg(moved).arg(newDir)
        : tr("Przeniesiono %1 plik(ów) do %2, %3 pominiętych (plik już istnieje, brak pliku lub błąd zapisu).")
              .arg(moved).arg(newDir).arg(skipped);
}

void LibraryTab::ensureDownloadFolder()
{
    const QString dir = m_downloadManager->downloadDir();
    if (!dir.isEmpty())
        QDir().mkpath(dir);
}

void LibraryTab::searchLibrary()
{
    fetchLibraryPage(/*append=*/false);
}

LibraryDatabase::Sort LibraryTab::librarySort() const
{
    return static_cast<LibraryDatabase::Sort>(m_librarySortCombo->currentData().toInt());
}

void LibraryTab::loadMoreLibrary()
{
    fetchLibraryPage(/*append=*/true);
}

void LibraryTab::fillViewSoon()
{
    // Once the view is laid out. Before the tab was ever shown it is a few
    // pixels large, and only the first post seemed to need its thumbnail.
    QTimer::singleShot(0, this, [this]() {
        if (!isVisible())
            return;
        requestVisibleLibraryThumbnails();
        loadAheadIfNeeded();
    });
}

void LibraryTab::loadAheadIfNeeded()
{
    // Not laid out while hidden: the view would seem to have room for all.
    if (!m_moreInLibrary || !isVisible())
        return;
    const QScrollBar *bar = m_libraryView->verticalScrollBar();
    if (bar->value() >= bar->maximum() - bar->pageStep())
        loadMoreLibrary();
}

void LibraryTab::readTagFilter()
{
    const QString text = m_libraryTagsEdit->text();
    m_tagFilter = text.trimmed();
    m_tagPrefix.clear();
    if (!m_followTyping || m_libraryTagsEdit->currentToken().isEmpty())
        return;
    // The tag the caret is in is still being typed: any tag beginning with it
    // counts. One letter alone says too little to filter by.
    const int cursor = m_libraryTagsEdit->cursorPosition();
    const int start = cursor - int(m_libraryTagsEdit->currentToken().size());
    int end = text.indexOf(QLatin1Char(' '), cursor);
    if (end < 0)
        end = text.size();
    const QString word = text.mid(start, end - start);
    // A tag to leave out counts once it is complete: hiding everything that
    // begins with "-co" on the way to "-comic" would only flicker.
    if (word.startsWith(QLatin1Char('-')))
        return;
    m_tagFilter = QString(text.left(start) + text.mid(end)).simplified();
    if (word.size() > 1)
        m_tagPrefix = word;
}

void LibraryTab::fetchLibraryPage(bool append)
{
    if (!m_library || !m_library->isOpen()) {
        m_libraryStatusLabel->setText(tr("Baza biblioteki niedostępna."));
        return;
    }

    // Emptying the grid moves its scroll bar: no page may be asked for then.
    m_moreInLibrary = false;
    if (!append) {
        m_libraryLastId = 0;
        m_libraryOffset = 0;
        m_libraryThumbnailLoader->cancelAll();
        m_libraryModel->clear();
        // The new rows are requested at the current size from the start.
        m_thumbnailReloadTimer->stop();
        m_libraryChanged = false;
        m_libraryRefreshTimer->stop();
        m_libraryFilterTimer->stop();
        readTagFilter();
    }

    // Folder filter runs in SQL, so it isn't limited to the newest page.
    QString dirFilter;
    if (m_currentFolder != kAllFolders)
        dirFilter = m_downloadManager->downloadDir() + QLatin1Char('/') + m_currentFolder;

    // Library posts come from several sources; cache each one's rules.
    const bool filtering = Blacklist::appliesToLibrary();
    QHash<QString, QStringList> rulesBySource;

    int hidden = 0;
    int fetched = 0;
    QVector<Post> visible;
    // A batch the blacklist empties completely would add no row to
    // scroll to, so keep reading batches until something shows up or rows run out.
    for (int batch = 0; batch < kMaxAutoLoadChain; ++batch) {
        const QVector<Post> posts = m_library->search(m_tagFilter, kLibraryPageSize, m_libraryLastId,
                                                      dirFilter, /*includeSubdirs=*/true, librarySort(),
                                                      m_libraryOffset, m_librarySeed, m_tagPrefix);
        fetched = posts.size();
        if (fetched == 0)
            break;
        // The cursor follows the raw rows, so filtered-out posts aren't re-read.
        m_libraryLastId = posts.last().libraryId;
        m_libraryOffset += fetched;

        for (const Post &post : posts) {
            if (!filtering) {
                visible.append(post);
                continue;
            }
            if (!rulesBySource.contains(post.sourceName))
                rulesBySource.insert(post.sourceName, Blacklist::effectiveTags(post.sourceName));
            if (Blacklist::blocks(post, rulesBySource.value(post.sourceName)))
                ++hidden;
            else
                visible.append(post);
        }

        if (!visible.isEmpty() || fetched < kLibraryPageSize)
            break;
    }
    // A full last batch means the database still has rows below the cursor.
    m_moreInLibrary = fetched == kLibraryPageSize;

    m_libraryModel->appendPosts(visible);

    QString status = tr("Biblioteka: %1 wyników (z %2 pobranych łącznie)")
        .arg(m_libraryModel->rowCount()).arg(m_library->count());
    if (hidden > 0)
        status += QLatin1Char(' ') + tr("- ukryto %1 przez czarną listę").arg(hidden);
    m_libraryStatusLabel->setText(status);

    requestVisibleLibraryThumbnails();
    emit loadingFinished();
}

void LibraryTab::populateLibraryFolders()
{
    // How many posts lie in each folder, its subfolders included.
    QHash<QString, int> counts;
    const QString root = QDir::cleanPath(m_downloadManager->downloadDir()) + QLatin1Char('/');
    const QStringList paths = m_library ? m_library->filePaths() : QStringList();
    for (QString path : paths) {
        if (path.contains(QStringLiteral("//")))
            path = QDir::cleanPath(path);
        if (!path.startsWith(root))
            continue;
        for (qsizetype slash = path.lastIndexOf(QLatin1Char('/')); slash > root.size();
             slash = path.lastIndexOf(QLatin1Char('/'), slash - 1))
            ++counts[path.mid(root.size(), slash - root.size())];
    }

    const QSignalBlocker blocker(m_libraryFolderTree);
    m_libraryFolderTree->clear();
    const auto addItem = [this](QTreeWidgetItem *parent, const QString &name, const QString &folder, int count) {
        auto *item = new QTreeWidgetItem({name, QString::number(count)});
        item->setData(0, Qt::UserRole, folder);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(0, name);
        if (parent)
            parent->addChild(item);
        else
            m_libraryFolderTree->addTopLevelItem(item);
        return item;
    };
    QHash<QString, QTreeWidgetItem *> items;
    items.insert(kAllFolders, addItem(nullptr, tr("(wszystkie foldery)"), kAllFolders, int(paths.size())));
    for (const QString &folder : libraryFolderNames()) {
        const qsizetype slash = folder.lastIndexOf(QLatin1Char('/'));
        items.insert(folder, addItem(slash < 0 ? nullptr : items.value(folder.left(slash)),
                                     folder.mid(slash + 1), folder, counts.value(folder)));
    }
    for (auto it = items.cbegin(); it != items.cend(); ++it)
        it.value()->setExpanded(m_expandedFolders.contains(it.key()));

    // A folder deleted meanwhile, or left behind with the old download folder.
    if (!items.contains(m_currentFolder))
        m_currentFolder = kAllFolders;
    m_libraryFolderTree->setCurrentItem(items.value(m_currentFolder)); // opens its parents
    updateSidebarButton();
}

void LibraryTab::updateSidebarButton()
{
    // Hidden, the list cannot show that only one folder is in view.
    m_sidebarButton->setText(m_sidebarButton->isChecked() || m_currentFolder == kAllFolders
                                 ? tr("Foldery") : tr("Foldery: %1").arg(m_currentFolder));
}

void LibraryTab::selectLibraryFolder(const QString &folder)
{
    QTreeWidgetItemIterator it(m_libraryFolderTree);
    for (; *it; ++it) {
        if ((*it)->data(0, Qt::UserRole).toString() == folder) {
            m_libraryFolderTree->setCurrentItem(*it); // lists its posts, too
            m_libraryFolderTree->scrollToItem(*it);
            return;
        }
    }
}

QStringList LibraryTab::libraryFolderNames() const
{
    // Recursive: returns every nested subfolder, not just direct children.
    const QString downloadDir = m_downloadManager->downloadDir();
    QDir root(downloadDir);
    QStringList names;
    QDirIterator it(downloadDir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        names.append(root.relativeFilePath(it.filePath()));
    }
    // Every folder comes after the one it is in.
    names.sort(Qt::CaseInsensitive);
    std::stable_sort(names.begin(), names.end(), [](const QString &a, const QString &b) {
        return a.count(QLatin1Char('/')) < b.count(QLatin1Char('/'));
    });
    return names;
}

QString LibraryTab::selectedFolderPath() const
{
    const QString downloadDir = m_downloadManager->downloadDir();
    return m_currentFolder == kAllFolders ? downloadDir : downloadDir + QLatin1Char('/') + m_currentFolder;
}

void LibraryTab::chooseFilesToImport()
{
    QStringList patterns;
    for (const QByteArray &format : QImageReader::supportedImageFormats())
        patterns.append(QStringLiteral("*.") + QString::fromLatin1(format));
    for (const QString &video : {QStringLiteral("webm"), QStringLiteral("mp4"), QStringLiteral("m4v"),
                                 QStringLiteral("mov"), QStringLiteral("mkv"), QStringLiteral("avi")})
        patterns.append(QStringLiteral("*.") + video);
    const QString filter = tr("Obrazy i wideo (%1)").arg(patterns.join(QLatin1Char(' ')))
        + QStringLiteral(";;") + tr("Wszystkie pliki (*)");
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Importuj pliki do biblioteki"),
        QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), filter);
    if (!files.isEmpty())
        importPaths(files);
}

void LibraryTab::importPaths(const QStringList &paths, bool askForTags)
{
    if (paths.isEmpty() || !m_library)
        return;
    const QString target = selectedFolderPath();

    QStringList tags;
    if (askForTags) {
        bool ok = false;
        const QString text = QInputDialog::getText(this, tr("Importuj pliki do biblioteki"),
            tr("Kopie trafią do: %1\nOryginały zostaną na swoim miejscu.\n\n"
               "Tagi dla wszystkich importowanych plików (opcjonalnie, oddzielone spacjami):")
                .arg(QDir::toNativeSeparators(target)),
            QLineEdit::Normal, QString(), &ok);
        if (!ok)
            return;
        tags = text.split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    }

    QGuiApplication::setOverrideCursor(Qt::WaitCursor);
    const LibraryImport::Result result = LibraryImport::importPaths(m_library, paths, target,
                                                                    m_downloadManager->downloadDir(), tags);
    QGuiApplication::restoreOverrideCursor();

    populateLibraryFolders();
    searchLibrary();

    QStringList parts;
    parts.append(tr("Zaimportowano %1 plik(ów) do %2.").arg(result.imported).arg(QDir::toNativeSeparators(target)));
    if (result.alreadyInLibrary > 0)
        parts.append(tr("%1 już było w bibliotece.").arg(result.alreadyInLibrary));
    if (result.notMedia > 0)
        parts.append(tr("%1 pominiętych - to nie obraz ani wideo.").arg(result.notMedia));
    if (!result.errors.isEmpty())
        parts.append(tr("Błędy: %1. Pierwszy: %2").arg(result.errors.size()).arg(result.errors.first()));
    m_libraryStatusLabel->setText(parts.join(QLatin1Char(' ')));
}

void LibraryTab::showFolderContextMenu(const QPoint &pos)
{
    const QTreeWidgetItem *item = m_libraryFolderTree->itemAt(pos);
    const QString folder = item ? item->data(0, Qt::UserRole).toString() : kAllFolders;
    QMenu menu(this);
    if (folder == kAllFolders) {
        connect(menu.addAction(tr("Nowy folder...")), &QAction::triggered, this,
                [this]() { createLibraryFolder(QString()); });
    } else {
        connect(menu.addAction(tr("Nowy podfolder...")), &QAction::triggered, this,
                [this, folder]() { createLibraryFolder(folder); });
        connect(menu.addAction(tr("Zmień nazwę...")), &QAction::triggered, this,
                [this, folder]() { renameLibraryFolder(folder); });
        menu.addSeparator();
        connect(menu.addAction(tr("Usuń folder...")), &QAction::triggered, this,
                [this, folder]() { deleteLibraryFolder(folder); });
    }
    menu.exec(m_libraryFolderTree->viewport()->mapToGlobal(pos));
}

QString LibraryTab::askFolderName(const QString &title, const QString &current)
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, title, tr("Nazwa folderu:"),
                                               QLineEdit::Normal, current, &ok).trimmed();
    if (!ok || name.isEmpty() || name == current)
        return {};
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
        QMessageBox::warning(this, title, tr("Nazwa folderu nie może zawierać \"/\" ani \"\\\"."));
        return {};
    }
    // Hidden, it would vanish from the list; "." and ".." are no names.
    if (name.startsWith(QLatin1Char('.'))) {
        QMessageBox::warning(this, title, tr("Nazwa folderu nie może zaczynać się od kropki."));
        return {};
    }
    return name;
}

void LibraryTab::createLibraryFolder(const QString &parent)
{
    const QString name = askFolderName(tr("Nowy folder"), QString());
    if (name.isEmpty())
        return;

    const QString relativePath = parent.isEmpty() ? name : parent + QLatin1Char('/') + name;
    const QString fullTargetPath = m_downloadManager->downloadDir() + QLatin1Char('/') + relativePath;
    if (!FolderAccessGuard::isAllowed(fullTargetPath)) {
        QMessageBox::warning(this, tr("Nowy folder"), tr("Ta lokalizacja jest poza dozwolonym zakresem dostępu."));
        return;
    }
    QDir(m_downloadManager->downloadDir()).mkpath(relativePath);
    populateLibraryFolders();
    selectLibraryFolder(relativePath);
}

void LibraryTab::renameLibraryFolder(const QString &folder)
{
    const QString title = tr("Zmień nazwę folderu");
    const qsizetype slash = folder.lastIndexOf(QLatin1Char('/'));
    const QString oldName = folder.mid(slash + 1);
    const QString name = askFolderName(title, oldName);
    if (name.isEmpty())
        return;

    const QString renamed = folder.left(slash + 1) + name;
    const QDir root(m_downloadManager->downloadDir());
    const QString oldPath = root.filePath(folder);
    const QString newPath = root.filePath(renamed);
    if (!FolderAccessGuard::isAllowed(oldPath) || !FolderAccessGuard::isAllowed(newPath)) {
        QMessageBox::warning(this, title, tr("Ta lokalizacja jest poza dozwolonym zakresem dostępu."));
        return;
    }
    // Asked by name: where case does not matter, "cats" exists as "Cats", and
    // changing just that is fine. An empty folder of the new name would
    // otherwise be replaced without a word.
    const QStringList siblings = QFileInfo(oldPath).dir().entryList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    const bool onlyCase = name.compare(oldName, Qt::CaseInsensitive) == 0;
    if (siblings.contains(name) || (!onlyCase && QFileInfo::exists(newPath))) {
        QMessageBox::warning(this, title, tr("Folder \"%1\" już istnieje.").arg(name));
        return;
    }

    // Read before the move; its entries follow the folder, or it moves back.
    const QDir oldRoot(oldPath);
    QVector<QPair<QString, QString>> moves;
    if (m_library) {
        QSet<QString> targets;
        const QVector<Post> posts = m_library->search(QString(), -1, 0, oldPath, /*includeSubdirs=*/true);
        for (const Post &post : posts) {
            const QString target = newPath + QLatin1Char('/')
                + oldRoot.relativeFilePath(QDir::cleanPath(post.localFilePath));
            moves.append({post.localFilePath, target});
            targets.insert(target);
        }
        // Entries of files that once lay in a folder of the new name.
        const QVector<Post> stale = m_library->search(QString(), -1, 0, newPath, /*includeSubdirs=*/true);
        for (const Post &post : stale) {
            if (!onlyCase && targets.contains(QDir::cleanPath(post.localFilePath)))
                m_library->removePost(post.localFilePath);
        }
    }

    // Nothing here may hold a file in it: on Windows that stops the rename.
    m_libraryThumbnailLoader->cancelAll();
    m_libraryModel->clear();
    m_moreInLibrary = false;
    m_libraryAnimations->refresh();

    bool done = QDir().rename(oldPath, newPath);
    // Windows: a thumbnail being read keeps the folder for that moment.
    for (int attempt = 0; !done && attempt < 4 && QFileInfo::exists(oldPath); ++attempt) {
        QThread::msleep(100);
        done = QDir().rename(oldPath, newPath);
    }
    if (done && m_library && !m_library->updatePostPaths(moves)) {
        QDir().rename(newPath, oldPath);
        done = false;
    }
    if (!done) {
        searchLibrary();
        QMessageBox::warning(this, title,
            tr("Nie udało się zmienić nazwy folderu \"%1\". Może jest w użyciu albo brakuje uprawnień.").arg(folder));
        return;
    }

    const auto follow = [&folder, &renamed](const QString &path) {
        return path == folder || path.startsWith(folder + QLatin1Char('/')) ? renamed + path.mid(folder.size()) : path;
    };
    m_currentFolder = follow(m_currentFolder);
    QSet<QString> expanded;
    for (const QString &path : std::as_const(m_expandedFolders))
        expanded.insert(follow(path));
    m_expandedFolders = expanded;
    populateLibraryFolders();
    searchLibrary();
    // The details panel may show a post by its old path.
    emit postsDeleted();
    m_libraryStatusLabel->setText(tr("Zmieniono nazwę folderu \"%1\" na \"%2\".").arg(folder, renamed));
}

void LibraryTab::deleteLibraryFolder(const QString &folderName)
{
    if (folderName.isEmpty() || folderName == kAllFolders)
        return;

    const QString downloadDir = m_downloadManager->downloadDir();
    const QString folderPath = QDir(downloadDir).filePath(folderName);
    if (!FolderAccessGuard::isAllowed(folderPath)) {
        QMessageBox::warning(this, tr("Usuń folder"), tr("Ta lokalizacja jest poza dozwolonym zakresem dostępu."));
        return;
    }
    QDir dir(folderPath);
    if (!dir.exists())
        return;

    // Refuses to recurse; delete subfolders first.
    const QStringList subfolders = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    if (!subfolders.isEmpty()) {
        QMessageBox::warning(this, tr("Usuń folder"),
            tr("Folder \"%1\" zawiera podfoldery (%2) - usuń je najpierw.")
                .arg(folderName, subfolders.join(QStringLiteral(", "))));
        return;
    }

    // Hidden tag sidecars don't count toward "this folder has files" - only
    // the real images do; sidecars just follow their image when it moves.
    const QStringList entries = dir.entryList(QDir::Files, QDir::Name);
    QStringList visibleFiles;
    for (const QString &entry : entries) {
        if (!entry.startsWith(QLatin1Char('.')))
            visibleFiles.append(entry);
    }

    const QString question = visibleFiles.isEmpty()
        ? tr("Usunąć pusty folder \"%1\"?").arg(folderName)
        : tr("Folder \"%1\" zawiera %2 plik(ów). Zostaną przeniesione do folderu głównego, "
             "a pusty folder zostanie usunięty. Kontynuować?").arg(folderName).arg(visibleFiles.size());

    if (QMessageBox::question(this, tr("Usuń folder"), question,
                               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    int skipped = 0;
    for (const QString &fileName : visibleFiles) {
        const QString oldPath = QDir(folderPath).filePath(fileName);
        const QString newPath = QDir(downloadDir).filePath(fileName);
        if (QFile::exists(newPath)) {
            ++skipped; // leave it behind rather than clobber/lose it silently
            continue;
        }
        // moveFile(): a subfolder can be a different mount than the root.
        if (!moveFile(oldPath, newPath)) {
            ++skipped; // counted, so the message below does not overstate
            continue;
        }

        const QString oldSidecar = DownloadManager::sidecarPathFor(oldPath);
        if (QFile::exists(oldSidecar))
            moveFile(oldSidecar, DownloadManager::sidecarPathFor(newPath));
        if (m_library)
            m_library->updatePostPath(oldPath, newPath);
    }

    // Only succeeds if truly empty; a moved-file collision blocks removal.
    const bool removed = dir.rmdir(folderPath);

    if (removed && m_currentFolder == folderName) {
        const qsizetype slash = folderName.lastIndexOf(QLatin1Char('/'));
        m_currentFolder = slash < 0 ? kAllFolders : folderName.left(slash);
    }

    populateLibraryFolders();
    searchLibrary();

    if (!removed && skipped > 0) {
        m_libraryStatusLabel->setText(tr("Nie udało się usunąć folderu \"%1\" - %2 plik(ów) nie dało się przenieść.")
            .arg(folderName).arg(skipped));
    } else if (!removed) {
        // Nothing was skipped, so what blocks rmdir is leftover hidden files
        // (a tag sidecar whose image is already gone).
        dir.refresh();
        const QStringList leftover = dir.entryList(QDir::Files | QDir::Hidden, QDir::Name);
        m_libraryStatusLabel->setText(tr("Nie udało się usunąć folderu \"%1\" - zostało w nim %2 ukrytych plików.")
            .arg(folderName).arg(leftover.size()));
    } else if (!visibleFiles.isEmpty()) {
        m_libraryStatusLabel->setText(tr("Usunięto folder \"%1\", przeniesiono %2 plik(ów) do folderu głównego.")
            .arg(folderName).arg(visibleFiles.size() - skipped));
    } else {
        m_libraryStatusLabel->setText(tr("Usunięto pusty folder \"%1\".").arg(folderName));
    }
}

void LibraryTab::moveSelectedLibraryItems(const QString &targetFolderName)
{
    const QModelIndexList selected = m_libraryView->selectionModel()->selectedIndexes();
    if (selected.isEmpty())
        return;

    const QString downloadDir = m_downloadManager->downloadDir();
    const QString targetDir = targetFolderName.isEmpty() ? downloadDir : QDir(downloadDir).filePath(targetFolderName);
    if (!FolderAccessGuard::isAllowed(targetDir)) {
        m_libraryStatusLabel->setText(tr("Ta lokalizacja jest poza dozwolonym zakresem dostępu."));
        return;
    }
    QDir().mkpath(targetDir);

    int moved = 0;
    int skipped = 0;
    for (const QModelIndex &idx : selected) {
        const Post &post = m_libraryModel->postAt(idx.row());
        if (post.localFilePath.isEmpty())
            continue;

        const QFileInfo fi(post.localFilePath);
        const QString newPath = QDir(targetDir).filePath(fi.fileName());
        // Compared cleaned: a stored path may carry a "//".
        if (QDir::cleanPath(newPath) == QDir::cleanPath(post.localFilePath))
            continue; // already there

        if (QFile::exists(newPath)) {
            ++skipped; // don't clobber an existing file with the same name
            continue;
        }
        // moveFile(): the target folder can be a different mount.
        if (!moveFile(post.localFilePath, newPath)) {
            ++skipped;
            continue;
        }

        const QString oldSidecar = DownloadManager::sidecarPathFor(post.localFilePath);
        if (QFile::exists(oldSidecar))
            moveFile(oldSidecar, DownloadManager::sidecarPathFor(newPath));

        if (m_library)
            m_library->updatePostPath(post.localFilePath, newPath);
        ++moved;
    }

    populateLibraryFolders();
    searchLibrary();

    m_libraryStatusLabel->setText(skipped > 0
        ? tr("Przeniesiono %1 plik(ów), %2 pominiętych (plik już istnieje w celu albo błąd zapisu).").arg(moved).arg(skipped)
        : tr("Przeniesiono %1 plik(ów).").arg(moved));
}

void LibraryTab::onLibraryThumbnailReady(int row, QPixmap pixmap)
{
    if (!pixmap.isNull())
        m_libraryModel->setThumbnail(row, pixmap);
}

void LibraryTab::requestVisibleLibraryThumbnails()
{
    GalleryView::requestVisibleRows(m_libraryView, m_libraryModel, m_libraryThumbnailLoader);
    m_libraryAnimations->refresh();
}

void LibraryTab::setAnimatedThumbnails(bool enabled)
{
    m_libraryAnimations->setEnabled(enabled);
}

void LibraryTab::onLibraryClicked(const QModelIndex &index)
{
    if (!index.isValid())
        return;
    emit postClicked(m_libraryModel->postAt(index.row()), m_libraryModel->thumbnailAt(index.row()));
}

void LibraryTab::showRow(int row)
{
    onLibraryClicked(m_libraryModel->index(row, 0));
}

bool LibraryTab::canLoadMoreRows() const
{
    return m_moreInLibrary;
}

void LibraryTab::loadMoreRows()
{
    loadMoreLibrary();
}

void LibraryTab::showLibraryContextMenu(const QPoint &pos)
{
    const QModelIndex clicked = m_libraryView->indexAt(pos);
    if (!clicked.isValid())
        return;

    if (!m_libraryView->selectionModel()->isSelected(clicked))
        m_libraryView->selectionModel()->select(clicked, QItemSelectionModel::ClearAndSelect);

    const Post post = m_libraryModel->postAt(clicked.row());
    const int selectedCount = m_libraryView->selectionModel()->selectedIndexes().size();

    QMenu menu(this);
    if (!post.localFilePath.isEmpty()) {
        QAction *openFileAction = menu.addAction(tr("Otwórz plik"));
        const QString path = post.localFilePath;
        connect(openFileAction, &QAction::triggered, this, [path]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });

        QAction *showInManagerAction = menu.addAction(tr("Pokaż w menedżerze plików"));
        const QString folder = QFileInfo(path).absolutePath();
        connect(showInManagerAction, &QAction::triggered, this, [folder]() {
            QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
        });

        menu.addSeparator();

        // Not for a video: there is no image in it to copy.
        if (!clipboardImageUrl(post).isEmpty()) {
            QAction *copyImageAction = menu.addAction(tr("Kopiuj obraz do schowka"));
            connect(copyImageAction, &QAction::triggered, this, [path]() {
                const QImage image(path);
                if (!image.isNull())
                    QGuiApplication::clipboard()->setImage(image);
            });
        }

        QAction *copyPathAction = menu.addAction(tr("Kopiuj ścieżkę pliku"));
        connect(copyPathAction, &QAction::triggered, this, [path]() {
            QGuiApplication::clipboard()->setText(path);
        });

        QMenu *moveMenu = menu.addMenu(tr("Przenieś do... (%1)").arg(selectedCount));
        QAction *rootAction = moveMenu->addAction(tr("Folder główny"));
        connect(rootAction, &QAction::triggered, this, [this]() { moveSelectedLibraryItems(QString()); });
        const QStringList folders = libraryFolderNames();
        if (!folders.isEmpty())
            moveMenu->addSeparator();
        for (const QString &folderName : folders) {
            QAction *folderAction = moveMenu->addAction(folderName);
            connect(folderAction, &QAction::triggered, this, [this, folderName]() {
                moveSelectedLibraryItems(folderName);
            });
        }
        moveMenu->addSeparator();
        QAction *newFolderMoveAction = moveMenu->addAction(tr("Nowy folder..."));
        connect(newFolderMoveAction, &QAction::triggered, this, [this]() {
            bool ok = false;
            const QString name = QInputDialog::getText(this, tr("Nowy folder"), tr("Nazwa folderu:"),
                                                        QLineEdit::Normal, QString(), &ok).trimmed();
            if (ok && !name.isEmpty())
                moveSelectedLibraryItems(name);
        });
    }
    if (m_library && !post.localFilePath.isEmpty() && selectedCount == 1) {
        QAction *editTagsAction = menu.addAction(tr("Edytuj tagi..."));
        editTagsAction->setObjectName(QStringLiteral("editTagsAction"));
        const int row = clicked.row();
        connect(editTagsAction, &QAction::triggered, this, [this, row]() { editLibraryPostTags(row); });
    }
    if (m_library) {
        int edited = 0;
        for (const QModelIndex &index : m_libraryView->selectionModel()->selectedIndexes()) {
            const QString path = m_libraryModel->postAt(index.row()).localFilePath;
            if (!path.isEmpty() && m_library->tagState(path).edited)
                ++edited;
        }
        if (edited > 0) {
            QAction *revertAction = menu.addAction(tr("Przywróć oryginalne tagi (%1)").arg(edited));
            revertAction->setObjectName(QStringLiteral("revertTagsAction"));
            connect(revertAction, &QAction::triggered, this, &LibraryTab::revertSelectedLibraryTags);
        }
    }
    if (!post.tags.isEmpty()) {
        QAction *copyTagsAction = menu.addAction(tr("Kopiuj tagi"));
        const QString tagsText = post.tags.join(QLatin1Char(' '));
        connect(copyTagsAction, &QAction::triggered, this, [tagsText]() {
            QGuiApplication::clipboard()->setText(tagsText);
        });
    }
    if (!post.postPageUrl.isEmpty()) {
        QAction *openPageAction = menu.addAction(tr("Otwórz stronę posta w przeglądarce"));
        const QString url = post.postPageUrl;
        connect(openPageAction, &QAction::triggered, this, [url]() {
            QDesktopServices::openUrl(QUrl(url));
        });
    }

    menu.addSeparator();
    QAction *deleteAction = menu.addAction(tr("Usuń z dysku i biblioteki (%1)").arg(selectedCount));
    connect(deleteAction, &QAction::triggered, this, &LibraryTab::deleteSelectedLibraryItems);

    menu.exec(m_libraryView->viewport()->mapToGlobal(pos));
}

void LibraryTab::editLibraryPostTags(int row)
{
    if (!m_library || row < 0 || row >= m_libraryModel->rowCount())
        return;
    const QString path = m_libraryModel->postAt(row).localFilePath;
    const LibraryDatabase::TagState state = m_library->tagState(path);
    if (!state.found) {
        m_libraryStatusLabel->setText(tr("Tego pliku nie ma już w bibliotece."));
        return;
    }

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("editTagsDialog"));
    dialog.setWindowTitle(tr("Edytuj tagi - %1").arg(QFileInfo(path).fileName()));
    dialog.resize(520, 380);
    auto *layout = new QVBoxLayout(&dialog);

    layout->addWidget(new QLabel(tr("Tagi oddzielone spacjami (podkreślnik łączy słowa jednego tagu):"), &dialog));
    auto *edit = new QPlainTextEdit(state.tags.join(QLatin1Char(' ')), &dialog);
    edit->setObjectName(QStringLiteral("tagsEdit"));
    layout->addWidget(edit, 1);

    // The originals stay in view while editing: what is being changed.
    auto *originalLabel = new QLabel(&dialog);
    originalLabel->setObjectName(QStringLiteral("originalTagsLabel"));
    originalLabel->setWordWrap(true);
    originalLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    const QString originalText = state.originalTags.isEmpty()
        ? tr("(brak)") : state.originalTags.join(QLatin1Char(' '));
    originalLabel->setTextFormat(Qt::RichText);
    originalLabel->setText(QStringLiteral("<b>%1</b> %2")
        .arg(tr("Oryginalne tagi:").toHtmlEscaped(), originalText.toHtmlEscaped()));
    layout->addWidget(originalLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QPushButton *restore = buttons->addButton(tr("Przywróć oryginalne"), QDialogButtonBox::ResetRole);
    restore->setObjectName(QStringLiteral("restoreOriginalButton"));
    const QString originalJoined = state.originalTags.join(QLatin1Char(' '));
    const auto updateRestore = [edit, restore, originalJoined]() {
        restore->setEnabled(edit->toPlainText().simplified() != originalJoined);
    };
    updateRestore();
    connect(edit, &QPlainTextEdit::textChanged, &dialog, updateRestore);
    connect(restore, &QPushButton::clicked, &dialog, [edit, originalJoined]() {
        edit->setPlainText(originalJoined);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    edit->setFocus();

    if (dialog.exec() != QDialog::Accepted)
        return;

    // OK without a change writes nothing and reports nothing.
    if (edit->toPlainText().simplified() == state.tags.join(QLatin1Char(' ')))
        return;

    QStringList stored;
    if (!m_library->setPostTags(path, {edit->toPlainText()}, &stored)) {
        m_libraryStatusLabel->setText(tr("Nie udało się zapisać tagów."));
        return;
    }
    applyEditedTags(path, stored);
    const bool edited = m_library->tagState(path).edited;
    m_libraryStatusLabel->setText(edited
        ? tr("Zapisano tagi (%1). Oryginalne zostały zachowane.").arg(stored.size())
        : tr("Tagi są znów oryginalne (%1).").arg(stored.size()));
}

void LibraryTab::revertSelectedLibraryTags()
{
    if (!m_library)
        return;
    int reverted = 0;
    for (const QModelIndex &index : m_libraryView->selectionModel()->selectedIndexes()) {
        const QString path = m_libraryModel->postAt(index.row()).localFilePath;
        if (path.isEmpty() || !m_library->tagState(path).edited)
            continue;
        QStringList stored;
        if (m_library->revertPostTags(path, &stored)) {
            applyEditedTags(path, stored);
            ++reverted;
        }
    }
    m_libraryStatusLabel->setText(tr("Przywrócono oryginalne tagi: %1.").arg(reverted));
}

void LibraryTab::applyEditedTags(const QString &path, const QStringList &tags)
{
    // Other tools (and a later import) read the sidecar: it follows the
    // edit, but only where one already is and only inside allowed folders.
    const QString sidecar = DownloadManager::sidecarPathFor(path);
    if (QFile::exists(sidecar) && FolderAccessGuard::isAllowed(sidecar))
        DownloadManager::writeSidecar(sidecar, tags);

    // By path, not by row: the grid may have been read again meanwhile.
    for (int row = 0; row < m_libraryModel->rowCount(); ++row) {
        if (m_libraryModel->postAt(row).localFilePath != path)
            continue;
        m_libraryModel->setPostTags(row, tags);
        // Rewrites the details panel, which may show this post's old tags.
        emit postClicked(m_libraryModel->postAt(row), m_libraryModel->thumbnailAt(row));
        break;
    }
}

void LibraryTab::deleteSelectedLibraryItems()
{
    // Kept as paths: rows may shift while the questions below are open.
    QStringList paths;
    for (const QModelIndex &index : m_libraryView->selectionModel()->selectedIndexes())
        paths.append(m_libraryModel->postAt(index.row()).localFilePath);
    if (paths.isEmpty())
        return;

    if (QMessageBox::question(this, tr("Usuń z biblioteki"),
            tr("Przenieść %1 plik(ów) do kosza i usunąć z biblioteki?").arg(paths.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        return;
    }

    // Only the actual disk write is allow-list-gated - a stale/orphaned DB row
    // (file already gone, or outside the allow-list) must still be removable,
    // since that's just our own index, not a filesystem write.
    QStringList toTrash;
    // Files outside the allowed folders: their index entry goes, they stay.
    int leftOnDisk = 0;
    for (const QString &path : std::as_const(paths)) {
        if (path.isEmpty() || !QFile::exists(path))
            continue;
        if (FolderAccessGuard::isAllowed(path))
            toTrash.append(path);
        else
            ++leftOnDisk;
    }

    // A file that stays on disk keeps its row: dropping only the index entry
    // would hide a file the user believes is gone.
    QStringList kept = FileTrash::moveToTrash(toTrash);
    const QStringList noTrash = kept;
    int failed = 0;
    if (!kept.isEmpty() && QMessageBox::question(this, tr("Usuń z biblioteki"),
            tr("Nie udało się przenieść do kosza plików: %1. Usunąć je trwale? Tej operacji nie można cofnąć.")
                .arg(kept.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) {
        kept.removeIf([](const QString &path) { return QFile::remove(path); });
        failed = int(kept.size());
    }

    // The tags follow the picture into the trash, so both can come back.
    QStringList sidecars;
    for (const QString &path : std::as_const(toTrash)) {
        const QString sidecar = DownloadManager::sidecarPathFor(path);
        if (!kept.contains(path) && QFile::exists(sidecar))
            sidecars.append(sidecar);
    }
    for (const QString &sidecar : FileTrash::moveToTrash(sidecars))
        QFile::remove(sidecar);

    const QSet<QString> keptPaths(kept.cbegin(), kept.cend());
    const QSet<QString> trashed = QSet<QString>(toTrash.cbegin(), toTrash.cend())
        .subtract(QSet<QString>(noTrash.cbegin(), noTrash.cend()));
    QSet<QString> gone;
    for (const QString &path : std::as_const(paths)) {
        if (keptPaths.contains(path))
            continue;
        gone.insert(path);
        if (!m_library || path.isEmpty())
            continue;
        // Only a file from the trash may come back; one that merely left the
        // library is still in its place.
        if (trashed.contains(path))
            m_library->trashPost(path);
        else
            m_library->removePost(path);
    }
    QList<int> rows;
    for (int row = 0; row < m_libraryModel->rowCount(); ++row) {
        if (gone.contains(m_libraryModel->postAt(row).localFilePath))
            rows.append(row);
    }

    watchForRestoredFiles();

    m_libraryModel->removeRows(rows);
    // Pending thumbnails are keyed by row, and removeRows() just shifted the
    // rows: drop them and request again for the new positions.
    m_libraryThumbnailLoader->cancelAll();
    m_libraryModel->resetMissingThumbnails();
    requestVisibleLibraryThumbnails();
    QString status = tr("Usunięto %1 plik(ów) (%2 wszystkich w bibliotece).")
        .arg(gone.size() - leftOnDisk).arg(m_library ? m_library->count() : 0);
    if (failed > 0)
        status += QLatin1Char(' ') + tr("%1 nie dało się usunąć (brak uprawnień?).").arg(failed);
    // Without this the user would take a file that is still there for gone.
    if (leftOnDisk > 0) {
        status += QLatin1Char(' ') + tr("%1 usunięto tylko z biblioteki - plik został na dysku, "
                                        "bo leży poza dozwolonymi folderami.").arg(leftOnDisk);
    }
    m_libraryStatusLabel->setText(status);
    populateLibraryFolders();
    emit postsDeleted();
}
