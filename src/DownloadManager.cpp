// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

#include "DownloadManager.h"
#include "SiteAccess.h"
#include "NetworkLog.h"
#include "LibraryDatabase.h"
#include "FolderAccessGuard.h"
#include "AppInfo.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QRegularExpression>
#include <QSaveFile>

#include <utility>

#ifdef Q_OS_WIN
#define NOMINMAX // windows.h would otherwise define min()/max() macros
#include <windows.h>
#endif

// Unix hides the sidecar by the leading dot in its name; Windows ignores
// the dot and needs the hidden attribute, without which every image would
// get a visible .txt neighbour in Explorer.
void DownloadManager::writeSidecar(const QString &path, const QStringList &tags)
{
#ifdef Q_OS_WIN
    // Windows refuses to truncate an existing hidden file for writing.
    QFile::remove(path);
#endif
    QFile sidecar(path);
    if (!sidecar.open(QIODevice::WriteOnly))
        return;
    sidecar.write(tags.join(QLatin1Char(' ')).toUtf8());
    sidecar.close();
#ifdef Q_OS_WIN
    const QString nativePath = QDir::toNativeSeparators(path);
    SetFileAttributesW(reinterpret_cast<const wchar_t *>(nativePath.utf16()), FILE_ATTRIBUTE_HIDDEN);
#endif
}

DownloadManager::DownloadManager(LibraryDatabase *library, QObject *parent)
    : QObject(parent), m_manager(new QNetworkAccessManager(this)), m_library(library)
{
}

void DownloadManager::setDownloadDir(const QString &dir)
{
    // Cleaned: a setting written as "/pictures/" would otherwise give every
    // file a "//" in its path, and paths that differ from the same folder's
    // as the library compares them.
    m_downloadDir = dir.isEmpty() ? dir : QDir::cleanPath(dir);
    // Setting it is itself the explicit-consent action; auto-grant.
    FolderAccessGuard::addAllowedFolder(dir);
}

QString DownloadManager::sidecarPathFor(const QString &imagePath)
{
    const QFileInfo fi(imagePath);
    return fi.absolutePath() + QLatin1Char('/') + QLatin1Char('.') + fi.fileName() + QStringLiteral(".txt");
}

QString DownloadManager::targetFilePath(const Post &post) const
{
    // The extension, source and id all come from the site or a plugin, and
    // a "/" in any of them would point the file into a folder that does not
    // exist.
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9_.-]"));

    QString ext = QFileInfo(QUrl(post.fileUrl).path()).suffix();
    if (ext.isEmpty() || ext.size() > 5)
        ext = post.fileExtension;
    if (ext.isEmpty() || ext.size() > 5)
        ext = QStringLiteral("jpg");
    ext.replace(unsafe, QStringLiteral("_"));
    const QString safeSource = QString(post.sourceName).replace(unsafe, QStringLiteral("_"));
    const QString safeId = QString(post.id).replace(unsafe, QStringLiteral("_"));
    const QString fileName = QStringLiteral("%1_%2.%3").arg(safeSource, safeId, ext);
    return QDir(m_downloadDir).filePath(fileName);
}

DownloadManager::State DownloadManager::stateOf(const Post &post) const
{
    if (m_library) {
        const QString knownPath = m_library->pathForPost(post.sourceName, post.id);
        if (!knownPath.isEmpty() && QFile::exists(knownPath))
            return State::Saved;
    }
    const QString path = targetFilePath(post);
    if (m_inFlight.contains(path))
        return State::Running;
    return QFile::exists(path) ? State::Saved : State::Missing;
}

QString DownloadManager::buttonText(State state)
{
    switch (state) {
    case State::Running: return tr("Pobieranie...");
    case State::Saved: return tr("Pobrano");
    case State::Missing: break;
    }
    return tr("Pobierz");
}

void DownloadManager::download(const Post &post)
{
    // Asked for again, so whatever went wrong before no longer counts.
    forgetFailure(post);

    if (post.fileUrl.isEmpty()) {
        fail(post, QString(), tr("post nie ma pełnego pliku (fileUrl puste)"));
        return;
    }

    // Already downloaded, possibly moved into a subfolder since.
    if (m_library) {
        const QString knownPath = m_library->pathForPost(post.sourceName, post.id);
        if (!knownPath.isEmpty() && QFile::exists(knownPath)) {
            m_library->addOrUpdatePost(post, knownPath);
            emit stateChanged(post, State::Saved);
            resetSavedCount();
            emit downloadFinished(knownPath, true, true, QString());
            return;
        }
    }

    // The download folder is an allowed one by definition - choosing it grants
    // it - so it is created again if it has vanished since. Before the check
    // below: the guard cannot place a file whose folder does not exist.
    if (!QDir().mkpath(m_downloadDir)) {
        fail(post, QString(),
            tr("nie można utworzyć folderu pobierania %1").arg(m_downloadDir));
        return;
    }

    const QString path = targetFilePath(post);
    if (!FolderAccessGuard::isAllowed(path)) {
        NetworkLog::instance().log(QStringLiteral("  -> REFUSED: %1 is outside the allowed folders").arg(path));
        fail(post, QString(),
            tr("folder pobierania jest poza dozwolonym zakresem dostępu"));
        return;
    }

    if (QFile::exists(path)) {
        // Already on disk - re-index it in case the DB predates it.
        if (m_library)
            m_library->addOrUpdatePost(post, path);
        emit stateChanged(post, State::Saved);
        resetSavedCount();
        emit downloadFinished(path, true, true, QString());
        return;
    }

    // A second click while the first download still runs or waits: both
    // would write the same file.
    if (m_inFlight.contains(path)) {
        NetworkLog::instance().log(QStringLiteral("  -> already downloading %1").arg(path));
        return;
    }

    m_inFlight.insert(path);
    m_queue.append({post, path});
    ++m_batchTotal;
    emit stateChanged(post, State::Running);
    emit progressChanged(m_batchDone, m_batchTotal);
    startQueued();
}

void DownloadManager::cancelAll()
{
    // Taken out first: abort() ends each reply right here, and what listens
    // to the signals below must find nothing left to start.
    const QList<Queued> waiting = std::exchange(m_queue, {});
    const QHash<QNetworkReply *, Queued> running = std::exchange(m_replies, {});
    for (const Queued &item : waiting)
        m_inFlight.remove(item.path);
    for (auto it = running.cbegin(); it != running.cend(); ++it) {
        it.key()->abort();
        m_inFlight.remove(it.value().path);
        --m_running;
    }
    const int count = int(waiting.size() + running.size());
    if (count == 0)
        return;
    NetworkLog::instance().log(QStringLiteral("  -> %1 download(s) cancelled").arg(count));
    m_batchTotal = 0;
    m_batchDone = 0;
    for (const Queued &item : waiting)
        emit stateChanged(item.post, State::Missing);
    for (const Queued &item : running)
        emit stateChanged(item.post, State::Missing);
    emit progressChanged(0, 0);
    emit cancelled(count);
    resetSavedCount();
}

void DownloadManager::retryFailed()
{
    // One by one from the front: each leaves the list as it is asked for, and
    // comes back at the end if it fails at once.
    for (qsizetype left = m_failures.size(); left > 0 && !m_failures.isEmpty(); --left) {
        const Post post = m_failures.first().post;
        download(post);
    }
}

void DownloadManager::forgetFailures()
{
    if (m_failures.isEmpty())
        return;
    m_failures.clear();
    resetSavedCount();
    emit failuresChanged();
}

void DownloadManager::forgetFailure(const Post &post)
{
    const auto removed = m_failures.removeIf([&post](const Failure &failure) {
        return failure.post.id == post.id && failure.post.sourceName == post.sourceName;
    });
    if (removed > 0)
        emit failuresChanged();
}

void DownloadManager::resetSavedCount()
{
    if (m_inFlight.isEmpty() && m_failures.isEmpty())
        m_saved = 0;
}

void DownloadManager::fail(const Post &post, const QString &path, const QString &reason)
{
    m_failures.append({post, reason});
    if (!path.isEmpty())
        finish(post, path, State::Missing);
    emit failuresChanged();
    emit downloadFinished(QString(), false, false, reason);
}

void DownloadManager::finish(const Post &post, const QString &path, State state)
{
    m_inFlight.remove(path);
    ++m_batchDone;
    if (state == State::Saved)
        ++m_saved;
    if (m_inFlight.isEmpty()) {
        m_batchDone = 0;
        m_batchTotal = 0;
    }
    emit stateChanged(post, state);
    emit progressChanged(m_batchDone, m_batchTotal);
    resetSavedCount();
}

void DownloadManager::startQueued()
{
    while (m_running < kMaxParallel && !m_queue.isEmpty()) {
        const Queued next = m_queue.takeFirst();
        start(next.post, next.path);
    }
}

void DownloadManager::start(const Post &post, const QString &path)
{
    // QSaveFile writes to a temporary file next to the target and renames it
    // only on commit(). A crash or a broken connection therefore leaves no
    // half file behind that a later QFile::exists() would take as done.
    auto *file = new QSaveFile(path);
    if (!file->open(QIODevice::WriteOnly)) {
        delete file;
        fail(post, path, tr("nie można zapisać %1").arg(path));
        return;
    }

    NetworkLog::instance().log(QStringLiteral("GET %1 (download)").arg(post.fileUrl));

    QNetworkRequest req{QUrl(post.fileUrl)};
    req.setHeader(QNetworkRequest::UserAgentHeader, blairqtUserAgent());
    // Set only now, when the request is really sent.
    req.setTransferTimeout(m_transferTimeoutMs);

    QNetworkReply *reply = SiteAccess::get(m_manager, req);
    file->setParent(reply); // deleted together with the reply
    ++m_running;
    m_replies.insert(reply, {post, path});

    // Written as it arrives, so a large video is never held in memory whole.
    connect(reply, &QNetworkReply::readyRead, reply, [reply, file]() {
        const QByteArray chunk = reply->readAll();
        if (file->write(chunk) != chunk.size()) {
            // Disk full or similar: stop instead of downloading into nothing.
            file->cancelWriting();
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::finished, this, [this, reply, file, path, post]() {
        reply->deleteLater();
        if (!m_replies.remove(reply)) {
            // cancelAll() has settled everything else. The file goes now, not
            // with the reply: only Linux keeps an unfinished one without a
            // name, elsewhere it is there for everyone to see.
            disconnect(reply, &QNetworkReply::readyRead, nullptr, nullptr);
            delete file;
            return;
        }
        // The slot goes to the next one in the queue, however this one ended.
        --m_running;
        startQueued();

        if (file->error() != QFileDevice::NoError) {
            NetworkLog::instance().log(QStringLiteral("  -> ERROR writing %1: %2").arg(path, file->errorString()));
            fail(post, path, tr("nie można zapisać %1").arg(path));
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            file->cancelWriting();
            const QString refused = SiteAccess::refusedRedirect(reply);
            const QString reason = refused.isEmpty()
                ? reply->errorString()
                : tr("przekierowanie na inną stronę (%1) odrzucone").arg(QUrl(refused).host());
            NetworkLog::instance().log(QStringLiteral("  -> ERROR downloading: %1").arg(reason));
            fail(post, path, reason);
            return;
        }

        // A Cloudflare challenge or a login page arrives as 200 OK too.
        const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString().toLower();
        if (contentType.startsWith(QStringLiteral("text/html"))) {
            file->cancelWriting();
            NetworkLog::instance().log(QStringLiteral("  -> REFUSED: %1 answered with a web page (%2)")
                .arg(post.fileUrl, contentType));
            fail(post, path, tr("serwer zwrócił stronę WWW zamiast pliku (Cloudflare albo wymagane logowanie?)"));
            return;
        }

        // Normally readyRead has taken everything; this catches the rest.
        const QByteArray rest = reply->readAll();
        if (!rest.isEmpty() && file->write(rest) != rest.size())
            file->cancelWriting();
        // No picture is empty; a site that answers with nothing is broken.
        if (file->error() == QFileDevice::NoError && file->size() == 0) {
            file->cancelWriting();
            NetworkLog::instance().log(QStringLiteral("  -> REFUSED: %1 answered with an empty file").arg(post.fileUrl));
            fail(post, path, tr("serwer zwrócił pusty plik"));
            return;
        }
        if (!file->commit()) {
            NetworkLog::instance().log(QStringLiteral("  -> ERROR writing %1: %2").arg(path, file->errorString()));
            fail(post, path, tr("nie można zapisać %1").arg(path));
            return;
        }

        if (!post.tags.isEmpty())
            writeSidecar(sidecarPathFor(path), post.tags);

        if (m_library)
            m_library->addOrUpdatePost(post, path);

        NetworkLog::instance().log(QStringLiteral("  -> saved %1 (%2 bytes)").arg(path).arg(QFileInfo(path).size()));
        finish(post, path, State::Saved);
        emit downloadFinished(path, true, false, QString());
    });
}
