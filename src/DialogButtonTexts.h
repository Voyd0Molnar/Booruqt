// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once

#include <QObject>

// "Yes", "No", "OK"... on Qt's dialogs come from the desktop's theme, and
// KDE's speaks the language of the system, not the one chosen in this
// program. Installed on the application, this puts the program's own texts
// (context QPlatformTheme in translations/) on those buttons.
class DialogButtonTexts : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
};
