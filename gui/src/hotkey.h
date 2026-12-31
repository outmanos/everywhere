// A key that brings Everywhere up from anywhere. A program cannot grab such a key by itself in a portable
// way (Wayland has no such thing), so the desktop is asked to: where it has a command line for that, the key
// is registered as a custom shortcut that runs this program (a second start hands over to the open window);
// everywhere else the desktop's own keyboard settings are opened, where the user presses the key.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace Hotkey {

struct Step {
    QString program;
    QStringList arguments;
    bool operator==(const Step &o) const { return program == o.program && arguments == o.arguments; }
};

// The desktop in use, lowercase ("kde", "gnome", "xfce"...), from XDG_CURRENT_DESKTOP; empty if unknown.
QString desktopName();
// What the desktop calls a key: "Ctrl+Alt+E" as "<Control><Alt>e". Empty if the text is not one key.
QString desktopBinding(const QString &portable);
// The commands that register `portable` as a shortcut running `command`, for a desktop that can be told so
// from a command line (GNOME and those that share its settings, XFCE, KDE Plasma). `existing` is what gsettings printed
// for the list of custom shortcuts, e.g. "['/org/.../custom0/']" or "@as []". Empty when the desktop is not one of them.
// Plasma runs the installed everywhere.desktop, or its action named by `slot`, and not `command`.
// `slot` names a second or third key ("new-window", "toggle-window") so that it does not replace the first.
QList<Step> registerSteps(const QString &desktop, const QString &portable, const QString &command, const QString &existing, const QString &slot = QString());
// What has a key on Plasma, from what busctl printed for getGlobalShortcutsByKey: the program's desktop file, its
// action, and the name to show. All empty when the key is free.
struct Holder {
    QString component, action, name;
};
Holder plasmaHolder(const QString &printed);
// Asks Plasma what has `portable`, and takes an action's key away.
Step plasmaAsk(const QString &portable);
Step plasmaClear(const QString &action);
// The command that opens the desktop's keyboard settings; its program is empty if none is known.
Step settingsCommand(const QString &desktop);
// Registers the key now (running the commands, with a short time limit each). `message` says what happened, or
// what to do by hand. True if the desktop was told.
bool registerNow(const QString &portable, const QString &command, QString *message, const QString &slot = QString());
// Opens the desktop's keyboard settings. False (and `message` says what to do) if it cannot be found.
bool openSettings(QString *message);

}  // namespace Hotkey
