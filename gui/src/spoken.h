#pragma once

#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QToolButton>
#include <QWidget>

#include "i18n.h"

// The name a screen reader says for a control it finds no label for: `source` in the user's language, without the access
// key and the colon a label has. `part` tells apart controls that share a label.
inline void setSpokenName(QWidget *widget, const QString &source, const QString &part = {}) {
    auto plain = [](QString text) {
        text.remove(QLatin1Char('&'));
        while (text.endsWith(QLatin1Char(':'))) text.chop(1);
        return text;
    };
    const QString name = plain(I18n::text(source)) + (part.isEmpty() ? QString() : QStringLiteral(", ") + plain(I18n::text(part)));
    widget->setAccessibleName(name);
    // The box for a shortcut hands the keyboard to a line inside it, which is then what is read.
    if (qobject_cast<QKeySequenceEdit *>(widget))
        for (QLineEdit *line : widget->findChildren<QLineEdit *>()) line->setAccessibleName(name);
}

// Gives the line the button that empties it, which Qt leaves without a name.
inline void addClearButton(QLineEdit *line) {
    line->setClearButtonEnabled(true);
    for (QToolButton *button : line->findChildren<QToolButton *>()) setSpokenName(button, QStringLiteral("Clear the search"));
}
