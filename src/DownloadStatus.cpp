// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "DownloadStatus.h"
#include "DownloadManager.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>

DownloadStatus::DownloadStatus(DownloadManager *downloads, QWidget *parent)
    : QWidget(parent), m_downloads(downloads)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    m_progress = new QWidget(this);
    m_progress->setObjectName(QStringLiteral("downloadProgress"));
    auto *progressLayout = new QHBoxLayout(m_progress);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    m_progressText = new QLabel(m_progress);
    m_progressText->setObjectName(QStringLiteral("downloadProgressText"));
    m_progressBar = new QProgressBar(m_progress);
    m_progressBar->setTextVisible(false);
    m_progressBar->setFixedWidth(120);
    auto *cancel = new QPushButton(tr("Anuluj"), m_progress);
    cancel->setObjectName(QStringLiteral("cancelDownloads"));
    cancel->setToolTip(tr("Zatrzymuje pobieranie. Zapisane już pliki zostają."));
    progressLayout->addWidget(m_progressText);
    progressLayout->addWidget(m_progressBar);
    progressLayout->addWidget(cancel);
    layout->addWidget(m_progress);

    m_failures = new QWidget(this);
    m_failures->setObjectName(QStringLiteral("downloadFailures"));
    auto *failuresLayout = new QHBoxLayout(m_failures);
    failuresLayout->setContentsMargins(0, 0, 0, 0);
    m_failuresText = new QLabel(m_failures);
    m_failuresText->setObjectName(QStringLiteral("downloadFailuresText"));
    auto *retry = new QPushButton(tr("Ponów"), m_failures);
    retry->setObjectName(QStringLiteral("retryDownloads"));
    retry->setToolTip(tr("Pobiera jeszcze raz tylko to, co się nie udało."));
    auto *dismiss = new QToolButton(m_failures);
    dismiss->setObjectName(QStringLiteral("dismissFailures"));
    dismiss->setText(QStringLiteral("×"));
    dismiss->setAutoRaise(true);
    dismiss->setToolTip(tr("Ukryj"));
    dismiss->setAccessibleName(tr("Ukryj"));
    failuresLayout->addWidget(m_failuresText);
    failuresLayout->addWidget(retry);
    failuresLayout->addWidget(dismiss);
    layout->addWidget(m_failures);

    // Room for the buttons at all times, so the window does not jump.
    setMinimumHeight(qMax(m_progress->sizeHint().height(), m_failures->sizeHint().height()));
    m_progress->hide();
    m_failures->hide();

    // A picture that is here in a moment needs no bar.
    m_delay = new QTimer(this);
    m_delay->setSingleShot(true);
    m_delay->setInterval(400);
    connect(m_delay, &QTimer::timeout, m_progress, &QWidget::show);

    connect(cancel, &QPushButton::clicked, downloads, &DownloadManager::cancelAll);
    connect(retry, &QPushButton::clicked, downloads, &DownloadManager::retryFailed);
    connect(dismiss, &QToolButton::clicked, downloads, &DownloadManager::forgetFailures);
    connect(downloads, &DownloadManager::progressChanged, this, &DownloadStatus::showProgress);
    connect(downloads, &DownloadManager::failuresChanged, this, &DownloadStatus::showFailures);
}

void DownloadStatus::showProgress(int done, int total)
{
    if (total == 0) {
        m_delay->stop();
        m_progress->hide();
    } else {
        m_progressText->setText(tr("Pobieranie: %1 z %2").arg(done).arg(total));
        m_progressBar->setMaximum(total);
        m_progressBar->setValue(done);
        if (m_progress->isHidden() && !m_delay->isActive())
            m_delay->start();
    }
    showFailures();
}

void DownloadStatus::showFailures()
{
    // Told once, at the end: while the rest downloads there is the bar.
    const QList<DownloadManager::Failure> &failures = m_downloads->failures();
    const bool busy = m_downloads->runningCount() + m_downloads->queuedCount() > 0;
    if (failures.isEmpty() || busy) {
        m_failures->hide();
        return;
    }

    m_failuresText->setText(tr("Pobrano: %1, nieudane: %2").arg(m_downloads->savedCount()).arg(failures.size()));
    constexpr qsizetype kListed = 12;
    QStringList lines;
    for (const DownloadManager::Failure &failure : failures.first(qMin(kListed, failures.size()))) {
        lines << QStringLiteral("%1 #%2: %3").arg(failure.post.sourceName, failure.post.id, failure.reason)
                     .toHtmlEscaped();
    }
    if (failures.size() > kListed)
        lines << QStringLiteral("…");
    m_failuresText->setToolTip(QStringLiteral("<p>") + lines.join(QStringLiteral("<br>")) + QStringLiteral("</p>"));
    m_failures->show();
}

bool DownloadStatus::confirmClose(QWidget *parent)
{
    const int left = m_downloads->runningCount() + m_downloads->queuedCount();
    if (left > 0 && QMessageBox::question(parent, tr("Pobieranie trwa"),
            tr("Do pobrania zostało plików: %1. Przerwać pobieranie i zamknąć program?").arg(left),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        return false;
    }
    m_downloads->cancelAll();
    return true;
}
