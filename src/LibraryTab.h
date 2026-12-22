// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include "LibraryDatabase.h"
#include "ViewerNavigation.h"

#include <QWidget>
#include <QModelIndex>
#include <QPixmap>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "Post.h"

class QFileSystemWatcher;
class QComboBox;
class QPushButton;
class QListView;
class QSlider;
class QLabel;
class QToolButton;
class QTreeWidget;
class QCompleter;
class QStringListModel;
class QShowEvent;
class QTimer;
class QMimeData;
class DownloadManager;
class GalleryModel;
class ThumbnailLoader;
class AnimatedThumbnails;
class TagLineEdit;

// The "Biblioteka" tab: browses the downloaded posts by tag and by folder,
// and moves, deletes and relocates their files.
//
// The library database and the download manager belong to MainWindow, which
// outlives the tab.
class LibraryTab : public QWidget, public BrowsableGallery {
    Q_OBJECT
public:
    LibraryTab(LibraryDatabase *library, DownloadManager *downloadManager, QWidget *parent = nullptr);

    QListView *browseView() const override { return m_libraryView; }
    GalleryModel *browseModel() const override { return m_libraryModel; }
    void showRow(int row) override;
    bool canLoadMoreRows() const override;
    void loadMoreRows() override;
    void searchTag(const QString &tag) override;
    void addTagToSearch(const QString &tag, bool exclude) override;

    // Lists the folders and reads the first page of the library.
    void start();

    // The files of the selected posts, as dragged to another program; null
    // when none of them is on disk.
    QMimeData *selectedFiles() const;

    // Creates the download folder if it is not there.
    void ensureDownloadFolder();

    // Shows a size chosen on either tab. Emits nothing.
    void applyThumbnailSize(int value);
    // Video and GIF posts move in the grid (see AnimatedThumbnails).
    void setAnimatedThumbnails(bool enabled);

public slots:
    void searchLibrary();
    // Asks for pictures and videos anywhere on the computer and imports
    // copies of them into the folder chosen above the grid.
    void chooseFilesToImport();
    // The import itself, after the question for tags (askForTags) or
    // without it. Folders count with their subfolders.
    void importPaths(const QStringList &paths, bool askForTags = true);
    // A download has put a file into the library. The list is read again:
    // right away while it is untouched (nothing selected, not scrolled), or
    // else the next time the tab is shown, so that a selection the user is
    // working with is not thrown away under their hands.
    void noteLibraryChanged();
    // Asks for a new download folder - typed in, or picked with "Browse..."
    // - and offers to move the library there.
    void chooseDownloadDir();
    // Makes dir the download folder. Library files already found in it (moved
    // there by hand) are linked to again; for those still in the old folder
    // it offers to move them along.
    void changeDownloadDir(const QString &dir);

signals:
    // The user moved this tab's thumbnail size slider.
    void thumbnailSizeChanged(int value);
    void postClicked(const Post &post, const QPixmap &preview);
    // A page of the library was read.
    void loadingFinished();
    // Posts were deleted, or lie elsewhere now: the details panel may show one
    // that is no longer where it says.
    void postsDeleted();

protected:
    // Lets Enter start a search instead of being eaten by the suggestion list.
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool event(QEvent *event) override;

private slots:
    void loadMoreLibrary();
    void loadAheadIfNeeded();
    // Thumbnails for what is in view, and more posts where there is room.
    void fillViewSoon();
    void onLibraryThumbnailReady(int row, QPixmap pixmap);
    void requestVisibleLibraryThumbnails();
    void onLibraryClicked(const QModelIndex &index);
    void showLibraryContextMenu(const QPoint &pos);
    void deleteSelectedLibraryItems();
    void showFolderContextMenu(const QPoint &pos);
    void moveSelectedLibraryItems(const QString &targetFolderName);
    // A dialog for the tags of the post in row; the first edit keeps the
    // original tags, which the dialog can bring back.
    void editLibraryPostTags(int row);
    // Every selected post with edited tags gets its original tags back.
    void revertSelectedLibraryTags();

    void onLibraryTagsEdited();
    void showLibraryTagSuggestions();
    void refreshIfLibraryChanged();

private:
    void buildUi();
    void setupTagCompleter();
    void fetchLibraryPage(bool append);
    // Enter: the tags as they stand, each one whole.
    void searchTypedTags();
    // Sets m_tagFilter and m_tagPrefix from the tag field.
    void readTagFilter();
    LibraryDatabase::Sort librarySort() const;
    void populateLibraryFolders();
    QStringList libraryFolderNames() const;
    void updateSidebarButton();
    // Folders are named by their path below the download folder.
    void selectLibraryFolder(const QString &folder);
    // A checked name, or empty when cancelled, refused or unchanged.
    QString askFolderName(const QString &title, const QString &current);
    void createLibraryFolder(const QString &parent);
    // The library's entries follow; so does the choice in the list.
    void renameLibraryFolder(const QString &folder);
    void deleteLibraryFolder(const QString &folderName);
    // Where an import goes: the folder chosen in the list. "All folders"
    // means the main one.
    QString selectedFolderPath() const;
    // Moves indexed files and subfolders; returns a status message.
    // Shows the tags now stored for the file in its sidecar, the grid and
    // the details panel.
    void applyEditedTags(const QString &path, const QStringList &tags);
    QString relocateLibrary(const QString &oldDir, const QString &newDir, const QVector<Post> &posts);

    // Not owned.
    LibraryDatabase *m_library;
    DownloadManager *m_downloadManager;

    // Browses downloaded posts via the same gallery machinery as the search tab.
    GalleryModel *m_libraryModel = nullptr;
    ThumbnailLoader *m_libraryThumbnailLoader = nullptr;
    QListView *m_libraryView = nullptr;
    AnimatedThumbnails *m_libraryAnimations = nullptr;
    TagLineEdit *m_libraryTagsEdit;
    // Second view of the same setting, kept in sync with the search tab's.
    QSlider *m_librarySizeSlider = nullptr;
    QLabel *m_libraryStatusLabel;
    // Paging cursor: rows below this database id are still unread. 0 = start.
    qint64 m_libraryLastId = 0;
    int m_libraryOffset = 0;
    bool m_moreInLibrary = false;
    // What the rows in view were searched with; further pages use the same.
    QString m_tagFilter;
    QString m_tagPrefix;
    // Set while tags are typed, until Enter: the last one may be unfinished.
    bool m_followTyping = false;
    QTimer *m_libraryFilterTimer = nullptr;
    quint32 m_librarySeed = 1;
    QComboBox *m_librarySortCombo = nullptr;

    // The real folders on disk, beside the grid. "*" = all of them.
    QToolButton *m_sidebarButton;
    QWidget *m_libraryFolderPane;
    QTreeWidget *m_libraryFolderTree;
    QString m_currentFolder = QStringLiteral("*");
    QSet<QString> m_expandedFolders;
    QPushButton *m_newFolderButton;
    QPushButton *m_importButton;

    // Tag autocomplete from the already-downloaded tags.
    QCompleter *m_libraryTagCompleter = nullptr;
    QStringListModel *m_libraryTagSuggestModel = nullptr;
    // The query waits for a pause in typing: it counts every row of every
    // tag with that prefix, which on a large library is felt per keystroke.
    QTimer *m_libraryTagSuggestTimer = nullptr;

    // Runs once the thumbnail size has stopped changing.
    QTimer *m_thumbnailReloadTimer = nullptr;

    // Files arrived since the list was read; see noteLibraryChanged().
    bool m_libraryChanged = false;
    // Takes files that came back from the trash into the library again.
    // True if there were any.
    bool takeBackFromTrash();
    // The same, and shows them if the tab is open.
    void showWhatCameBack();
    // Watches the folders that files went to the trash from.
    void watchForRestoredFiles();
    QFileSystemWatcher *m_restoreWatcher = nullptr;
    QTimer *m_restoreTimer = nullptr;
    QTimer *m_libraryRefreshTimer = nullptr;
};
