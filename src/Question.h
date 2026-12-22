// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once

#include <QMessageBox>
#include <QString>

// Asks a yes/no question; true for "Yes". onEnter is the button that Enter
// presses: No wherever a "Yes" cannot be taken back.
//
// Use this and not QMessageBox::question(): there KDE's theme puts up a dialog
// of its own, which forgets the default button, and Enter says "Yes".
bool askYesNo(QWidget *parent, const QString &title, const QString &text,
              QMessageBox::StandardButton onEnter = QMessageBox::Yes);
