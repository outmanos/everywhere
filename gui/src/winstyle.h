#pragma once

#include <QString>

// The application's widget style. On Windows the style Qt provides is wrapped with the sizes and spacing its Windows styles
// leave out (cramped buttons, a menu bar much taller than its text, a small search box); elsewhere the named style is used as is.
namespace WinStyle {

// Windows has one native style: Qt's Windows platform style, wrapped with the sizes and spacing its
// Windows styles leave out (cramped buttons, a menu bar much taller than its text, a small search box).
// It has no dark, so in dark (chosen, or the system's when the theme follows it) the Qt "windows11" style
// is used instead; it is a Qt-drawn style, not the native Windows one. Elsewhere the desktop chooses the
// style and this does nothing.
void install(bool dark);
// Whether Windows' apps are in dark mode (Settings > Personalization > Colors, "app mode"). False elsewhere.
bool systemDark();

}  // namespace WinStyle
