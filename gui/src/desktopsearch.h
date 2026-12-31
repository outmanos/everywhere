// Everywhere's results in the desktop's own search: KRunner in KDE Plasma (org.kde.krunner1) and GNOME's overview
// (org.gnome.Shell.SearchProvider2). The desktop starts `everywhere --desktop-search` over D-Bus when it searches, with
// no window; it asks the service as the user, like the window does, and ends after a few idle minutes.
#pragma once

#include <QString>

namespace DesktopSearch {

inline constexpr char BusName[] = "everywhere.DesktopSearch";
// The bytes of a path as the plain text a result is named by, and back; the path may not be valid UTF-8.
QString idOf(const QByteArray &path);
QByteArray pathOf(const QString &id);
int run(int argc, char **argv, const QString &socket);

}  // namespace DesktopSearch
