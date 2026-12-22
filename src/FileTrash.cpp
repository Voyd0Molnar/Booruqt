// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "FileTrash.h"

#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QThread>

#include <utility>

namespace {

std::function<bool(const QString &)> &replacement()
{
    static std::function<bool(const QString &)> function;
    return function;
}

// Inside a Flatpak Qt takes the sandbox's own data folder for the home one
// and would fill a trash nobody ever sees. gio asks the desktop instead.
void trashFromFlatpak(const QStringList &paths)
{
    constexpr int kAtOnce = 100;
    for (qsizetype i = 0; i < paths.size(); i += kAtOnce) {
        QProcess gio;
        gio.start(QStringLiteral("gio"), QStringList{QStringLiteral("trash"), QStringLiteral("--")} + paths.mid(i, kAtOnce));
        if (!gio.waitForStarted())
            return;
        gio.waitForFinished(60000);
    }
}

void moveOnce(const QStringList &paths)
{
    if (!replacement() && QFileInfo::exists(QStringLiteral("/.flatpak-info"))) {
        trashFromFlatpak(paths);
        return;
    }
    for (const QString &path : paths) {
        if (replacement())
            replacement()(path);
        else
            QFile::moveToTrash(path);
    }
}

} // namespace

namespace FileTrash {

QStringList moveToTrash(const QStringList &paths)
{
#ifdef Q_OS_WIN
    // Windows refuses while another thread or program has the file open - its
    // thumbnail being decoded, an antivirus scan - which is over in a moment.
    constexpr int kAttempts = 5;
#else
    constexpr int kAttempts = 1;
#endif
    QStringList left = paths;
    for (int attempt = 0; attempt < kAttempts && !left.isEmpty(); ++attempt) {
        if (attempt > 0)
            QThread::msleep(100);
        moveOnce(left);
        // The disk has the last word, whatever the calls returned.
        left.removeIf([](const QString &path) { return !QFile::exists(path); });
    }
    return left;
}

void replaceForTests(std::function<bool(const QString &)> trash)
{
    replacement() = std::move(trash);
}

} // namespace FileTrash
