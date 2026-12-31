// Fonts and colors (Options > Fonts and Colors): per theme, per part of the window, per state of the part.
// Everything is kept as text in one map, `Options::look`, under keys like "dark/list/selected/bg".
#pragma once

#include <QColor>
#include <QFont>
#include <QList>
#include <QMap>
#include <QString>

namespace Look {

using Map = QMap<QString, QString>;

struct State {
    const char *id;
    const char *title;
};
struct Part {
    const char *id;
    const char *title;
    QList<State> states;
};

// The parts that can be customized, "all" (applies to the others unless they say otherwise) first.
const QList<Part> &parts();

// "dark/list/selected/bg". Properties: fg, bg (a #rrggbb color), bold ("1" or "0"). A part's font is under the state "font".
QString key(const QString &theme, const QString &part, const QString &state, const QString &prop);
// The color set for a part in a state; invalid when none is. The Normal state of a part falls back to the one of "all".
QColor color(const Map &look, const QString &theme, const QString &part, const QString &state, const QString &prop);
// -1 when not set, else 0 or 1.
int bold(const Map &look, const QString &theme, const QString &part, const QString &state);
// The part's own font, or the one given; the Normal state's bold is applied.
QFont font(const Map &look, const QString &theme, const QString &part, const QFont &base);
QColor accent(const Map &look, const QString &theme);

// Style sheets that carry the choices into the widgets. Empty when nothing is set (but for the mouseover rule).
QString listStyleSheet(const Map &look, const QString &theme, bool mouseover);
QString searchStyleSheet(const Map &look, const QString &theme);
QString statusStyleSheet(const Map &look, const QString &theme);
// The colors and bold of a part with one state (a sidebar, the tabs...) for the widgets matching `selector`; empty when nothing is set.
QString partStyleSheet(const Map &look, const QString &theme, const QString &part, const QString &selector);

QString colorText(const QColor &c);
// A bounded #rrggbb value, normalized to lowercase; empty for invalid/default colors.
QString hexColorText(const QString &text);

}  // namespace Look
