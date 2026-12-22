// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QHash>
#include <QSet>
#include "Post.h"

class QNetworkAccessManager;
class QNetworkReply;
class LibraryDatabase;

// Downloads post images, indexes them, writes a hidden tags sidecar.
//
// At most kMaxParallel downloads run at once; the rest wait here, not inside
// Qt. Qt would also hold back whatever exceeds its six connections per host,
// but a request's timeout already runs while it waits there, so the tail of
// a large batch used to time out without ever having been sent.
class DownloadManager : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxParallel = 6;

    explicit DownloadManager(LibraryDatabase *library, QObject *parent = nullptr);

    void setDownloadDir(const QString &dir);
    QString downloadDir() const { return m_downloadDir; }

    void download(const Post &post);

    // Drops everything waiting and breaks off what is running. Files already
    // saved stay; an unfinished one leaves nothing behind. Says nothing
    // through downloadFinished(): nothing failed.
    void cancelAll();

    // The posts whose download failed, until they are saved after all, asked
    // for again or forgotten. A cancelled download has not failed.
    struct Failure {
        Post post;
        QString reason;
    };
    const QList<Failure> &failures() const { return m_failures; }
    // The files saved since the last time nothing was left to do or to retry.
    int savedCount() const { return m_saved; }
    void retryFailed();
    void forgetFailures();

    // Whether the post's file is already here or on its way, for the label
    // of the buttons that download it.
    enum class State { Missing, Running, Saved };
    State stateOf(const Post &post) const;
    static QString buttonText(State state);

    // A download is given up after this long without receiving anything.
    // 30 s by default.
    void setTransferTimeout(int milliseconds) { m_transferTimeoutMs = milliseconds; }

    // Downloads running right now, and those waiting for a free slot.
    int runningCount() const { return m_running; }
    int queuedCount() const { return int(m_queue.size()); }

    // So callers deleting an image can find its sidecar too.
    static QString sidecarPathFor(const QString &imagePath);
    // Writes the hidden tags sidecar: the tags on one line, space-separated.
    static void writeSidecar(const QString &path, const QStringList &tags);

signals:
    // path is empty on failure; skipped means it already existed.
    void downloadFinished(QString path, bool ok, bool skipped, QString error);
    // What stateOf() says about the post has changed.
    void stateChanged(const Post &post, DownloadManager::State state);
    // How many of the files asked for are through, saved or not. Counted from
    // the moment the first one was queued; 0 of 0 once nothing is left.
    void progressChanged(int done, int total);
    // failures() has changed.
    void failuresChanged();
    // After cancelAll(): how many files it stopped.
    void cancelled(int count);

private:
    struct Queued {
        Post post;
        QString path;
    };

    QString targetFilePath(const Post &post) const;
    void startQueued();
    void start(const Post &post, const QString &path);
    // One queued file is through; its path is free again.
    void finish(const Post &post, const QString &path, State state);
    // The same for one that is not saved. The path is empty if it never got
    // as far as the queue.
    void fail(const Post &post, const QString &path, const QString &reason);
    void forgetFailure(const Post &post);
    // Starts counting anew once nothing is left to do or to retry.
    void resetSavedCount();

    QNetworkAccessManager *m_manager;
    LibraryDatabase *m_library;
    QString m_downloadDir;
    // Target paths of downloads running or waiting.
    QSet<QString> m_inFlight;
    QList<Queued> m_queue;
    int m_running = 0;
    // The requests of the running downloads, for cancelAll().
    QHash<QNetworkReply *, Queued> m_replies;
    int m_batchTotal = 0;
    int m_batchDone = 0;
    QList<Failure> m_failures;
    int m_saved = 0;
    int m_transferTimeoutMs = 30000;
};
