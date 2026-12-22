// Copyright (c) 2026 re-v0
// SPDX-License-Identifier: MPL-2.0
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#include "DialogButtonTexts.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QEvent>
#include <QPushButton>

namespace {

// The buttons this program uses. Null for any other.
const char *textOf(QDialogButtonBox::StandardButton button)
{
    switch (button) {
    case QDialogButtonBox::Ok: return "OK";
    case QDialogButtonBox::Cancel: return "Cancel";
    case QDialogButtonBox::Close: return "Close";
    case QDialogButtonBox::Yes: return "&Yes";
    case QDialogButtonBox::No: return "&No";
    default: return nullptr;
    }
}

} // namespace

bool DialogButtonTexts::eventFilter(QObject *watched, QEvent *event)
{
    // Polish comes before the dialog is laid out, so the width is right from
    // the start; Show catches a text that was set after it.
    if (event->type() == QEvent::Polish || event->type() == QEvent::Show) {
        if (auto *button = qobject_cast<QPushButton *>(watched)) {
            auto *box = qobject_cast<QDialogButtonBox *>(button->parentWidget());
            if (const char *text = box ? textOf(box->standardButton(button)) : nullptr)
                button->setText(QCoreApplication::translate("QPlatformTheme", text));
        }
    }
    return QObject::eventFilter(watched, event);
}
