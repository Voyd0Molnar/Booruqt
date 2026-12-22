// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "Question.h"

bool askYesNo(QWidget *parent, const QString &title, const QString &text, QMessageBox::StandardButton onEnter)
{
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::No, parent);
    box.setDefaultButton(onEnter);
    // The option is new in Qt 6.6. macOS keeps its own alerts.
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0) && !defined(Q_OS_MACOS)
    box.setOption(QMessageBox::Option::DontUseNativeDialog);
#endif
    return box.exec() == QMessageBox::Yes;
}
