// What Options > General puts into Windows for the user: Start menu and desktop shortcuts, the "Search Everywhere..."
// folder menu item, the es: URL protocol and the .efu file association. All for the current user (HKEY_CURRENT_USER and
// the user's own folders); nothing needs administrator rights.
//
// A test points these at a registry key and a folder of its own (the application properties "everywhereRegistryRoot" and
// "everywhereShortcutRoot", or for a copy of the program EVERYWHERE_TEST_REGISTRY_ROOT and EVERYWHERE_TEST_SHORTCUT_ROOT),
// so it never changes the user's real ones.
#pragma once

#include <QString>
#include <QStringList>

namespace ShellIntegration {

// DesktopSearch is Linux only: the program answers KRunner and GNOME's overview (desktopsearch.h).
enum class Item {
    FolderMenu,
    UrlProtocol,
    EfuAssociation,
#ifndef Q_OS_WIN
    DesktopSearch,
#endif
};

// For all users instead of this one (Everything's -install-all-users-... switches): HKEY_LOCAL_MACHINE, the common Start
// menu and the public desktop, which need administrator rights. A test's places stay under its own roots (the same key
// under HKEY_LOCAL_MACHINE, AllUsers\Programs and AllUsers\Desktop in its shortcut folder).
void setAllUsers(bool on);
bool allUsers();
// A test's registry key under HKEY_CURRENT_USER ("" for the real places).
QString registryRoot();
// The registry key, under HKEY_CURRENT_USER, that file types and protocols are registered in ("Software\Classes").
QString classesKey();
// The key of the programs started at sign-in, with its hive, as QSettings names it.
QString runKey();
// The folders the Start menu and desktop shortcuts go in.
QString startMenuFolder();
QString desktopFolder();
// Linux: the folder of the launchers started at login (~/.config/autostart; under a test's shortcut folder in a test).
QString autostartFolder();
// The full path of the shortcut in one of those folders.
QString shortcutPath(const QString &folder);

// Registers or removes an item for `program`. Removing leaves alone what another program registered.
bool setInstalled(Item item, bool on, const QString &program, QString *error = nullptr);
// Whether the item is registered for `program`.
bool installed(Item item, const QString &program);
// The command Windows runs for the item ("" when it is not registered).
QString command(Item item);

// GNOME's list of search providers that are off until chosen, as gsettings prints it ("['a.desktop']" or "@as []"), with
// this program's put in or taken out.
QString gnomeProviders(const QString &printed, bool on);

// Makes or removes a shortcut (.lnk) to `program` with these arguments.
bool setShortcut(const QString &linkPath, const QString &program, const QString &arguments, bool on, QString *error = nullptr);
// What a shortcut points to, and with which arguments ("" when there is none).
QString shortcutTarget(const QString &linkPath, QString *arguments = nullptr);

// The window's program was everywhere-gui(.exe) before it was everywhere(.exe). What Options > General put in place
// for the old file beside `program` (sign-in entry, shortcuts or launchers, folder menu, es: protocol, .efu
// association) is pointed at `program`; nothing else is touched. Returns what could not be changed.
#ifdef Q_OS_WIN
inline constexpr char OldProgramName[] = "everywhere-gui.exe";
#else
inline constexpr char OldProgramName[] = "everywhere-gui";
#endif
QStringList followRename(const QString &program);
#ifdef Q_OS_WIN
// The folders of a place that Explorer names by a class ("::{...}"): a library's, the Recycle Bin's. None for one that is
// everything (This PC) or nothing on a drive (Network, Control Panel).
QStringList foldersOf(const QString &place);
#endif
// The search an es: URL names: "es:" and percent escapes taken off ("es:foo%20bar" is "foo bar").
QString searchFromUrl(const QString &url);

}  // namespace ShellIntegration
