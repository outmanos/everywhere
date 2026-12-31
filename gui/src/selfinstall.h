// Everything's setup switches, done by the program itself: -install copies it to a folder, -uninstall takes it out of one,
// -uninstall-user removes this user's settings and data.
#pragma once

#include <QString>
#include <QStringList>

namespace SelfInstall {

// The program's own files in `folder`, as paths relative to it: everything but settings, data, logs, build leftovers and
// the installer's uninstaller.
QStringList programFiles(const QString &folder);
// Copies the program's files from `from` into `to`, made if missing. False with `error` set when a file could not be copied.
bool install(const QString &from, const QString &to, QString *error);
// The settings file a copy of the program in `folder` uses: beside it with portable-settings, else under `appData`.
QString settingsFileFor(const QString &folder, const QString &appData);
// -install-config: the file becomes the settings of the copy in `folder`.
bool installConfig(const QString &config, const QString &folder, const QString &appData, QString *error);
// -install-language: Everything's language id (a Windows LCID in decimal, 1031 for German) as a language code here
// ("de_DE"); empty when it names none.
QString languageForId(int id);
bool installLanguage(int id, const QString &folder, const QString &appData, QString *error);
// -uninstall: takes the program out of `folder`. A folder the installer filled is handed to its uninstaller; otherwise this
// user's shortcuts and registrations for the program there go, and so do its files (`ownFolder`'s list). When `folder` is
// the running program's own, the files go once it has exited. False with `error` set on failure.
bool uninstall(const QString &folder, const QString &ownFolder, QString *error);
// -uninstall-user: this user's settings and data (`appData`\Everywhere, `localAppData`\Everywhere, and the folder beside
// the program when it keeps them there).
bool uninstallUser(const QString &appData, const QString &localAppData, const QString &programFolder, QString *error);

}  // namespace SelfInstall
