// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once

#include <QWidget>

class DownloadManager;
class QLabel;
class QProgressBar;
class QTimer;

// The downloads in the status bar: how far they are, with a button to cancel;
// afterwards how many failed, with a button to try those again.
class DownloadStatus : public QWidget {
    Q_OBJECT
public:
    explicit DownloadStatus(DownloadManager *downloads, QWidget *parent = nullptr);

    // Asks before the program closes with downloads still to do, and breaks
    // them off if the answer is yes. False: stay open.
    bool confirmClose(QWidget *parent);

private:
    void showProgress(int done, int total);
    void showFailures();

    DownloadManager *m_downloads;
    QWidget *m_progress;
    QLabel *m_progressText;
    QProgressBar *m_progressBar;
    QWidget *m_failures;
    QLabel *m_failuresText;
    // Runs while a download is too young to be worth a bar.
    QTimer *m_delay;
};
