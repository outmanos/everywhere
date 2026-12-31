#include "hotkey.h"

#include <QFile>
#include <QHash>
#include <QKeySequence>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>

namespace Hotkey {

namespace {
const QString GnomeSchema = QStringLiteral("org.gnome.settings-daemon.plugins.media-keys");
const QString GnomePath = QStringLiteral("/org/gnome/settings-daemon/plugins/media-keys/custom-keybindings/everywhere/");
const QString DesktopFile = QStringLiteral("everywhere.desktop");

// A call to Plasma's shortcut service. busctl comes with systemd, which runs the service of this program too.
Step plasma(const QStringList &arguments) {
    return {QStringLiteral("busctl"), QStringList{QStringLiteral("--user"), QStringLiteral("call"), QStringLiteral("org.kde.kglobalaccel"), QStringLiteral("/kglobalaccel"),
                                                  QStringLiteral("org.kde.KGlobalAccel")} + arguments};
}

QString plasmaAction(const QString &slot) { return slot.isEmpty() ? QStringLiteral("_launch") : slot; }

// How Plasma names an action: the program's desktop file, the action, and both as shown.
QStringList plasmaId(const QString &action) {
    return {QStringLiteral("4"), DesktopFile, action, QStringLiteral("Everywhere"), action == QLatin1String("_launch") ? QStringLiteral("Everywhere") : action};
}

// The key as Qt's number, which is what Plasma keeps; empty if the text is not one key.
QString plasmaKey(const QString &portable) {
    const QKeySequence seq = QKeySequence::fromString(portable, QKeySequence::PortableText);
    return seq.count() == 1 ? QString::number(seq[0].toCombined()) : QString();
}
}  // namespace

Holder plasmaHolder(const QString &printed) {
    // a(ssssssaiai) 1 "action" "Action's name" "component" "Component's name" ...
    static const QRegularExpression quoted(QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\""));
    QStringList texts;
    for (auto it = quoted.globalMatch(printed); it.hasNext() && texts.size() < 4;) texts << it.next().captured(1);
    if (texts.size() < 4) return {};
    return {texts[2], texts[0], texts[3] == texts[1] ? texts[3] : QStringLiteral("%1: %2").arg(texts[3], texts[1])};
}

Step plasmaAsk(const QString &portable) { return plasma({QStringLiteral("getGlobalShortcutsByKey"), QStringLiteral("i"), plasmaKey(portable)}); }

Step plasmaClear(const QString &action) {
    return plasma(QStringList{QStringLiteral("setForeignShortcutKeys"), QStringLiteral("asa(ai)")} + plasmaId(action) + QStringList{QStringLiteral("0")});
}

QString desktopName() {
    const QString raw = QProcessEnvironment::systemEnvironment().value(QStringLiteral("XDG_CURRENT_DESKTOP")).toLower();
    // "ubuntu:GNOME" and "X-Cinnamon" name the desktop in different places.
    for (const QString &part : raw.split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
        const QString p = part.startsWith(QLatin1String("x-")) ? part.mid(2) : part;
        if (p == QLatin1String("gnome") || p == QLatin1String("kde") || p == QLatin1String("xfce") || p == QLatin1String("cinnamon") ||
            p == QLatin1String("mate") || p == QLatin1String("budgie") || p == QLatin1String("lxqt") || p == QLatin1String("deepin"))
            return p;
    }
    return raw.section(QLatin1Char(':'), 0, 0);
}

QString desktopBinding(const QString &portable) {
    const QKeySequence seq = QKeySequence::fromString(portable, QKeySequence::PortableText);
    if (seq.count() != 1) return {};
    const QKeyCombination combo = seq[0];
    const Qt::KeyboardModifiers mods = combo.keyboardModifiers();
    QString out;
    if (mods & Qt::ControlModifier) out += QStringLiteral("<Control>");
    if (mods & Qt::AltModifier) out += QStringLiteral("<Alt>");
    if (mods & Qt::ShiftModifier) out += QStringLiteral("<Shift>");
    if (mods & Qt::MetaModifier) out += QStringLiteral("<Super>");
    const QString key = QKeySequence(combo.key()).toString(QKeySequence::PortableText).toLower();
    if (key.isEmpty()) return {};
    // Names desktops use for keys written out in words: "Space" stays "space", "Return" is "Return".
    static const QHash<QString, QString> names = {{QStringLiteral("space"), QStringLiteral("space")}, {QStringLiteral("return"), QStringLiteral("Return")},
                                                  {QStringLiteral("tab"), QStringLiteral("Tab")},     {QStringLiteral("esc"), QStringLiteral("Escape")},
                                                  {QStringLiteral("del"), QStringLiteral("Delete")},   {QStringLiteral("ins"), QStringLiteral("Insert")}};
    return out + names.value(key, key);
}

QList<Step> registerSteps(const QString &desktop, const QString &portable, const QString &command, const QString &existing, const QString &slot) {
    const QString binding = desktopBinding(portable);
    if (binding.isEmpty() || command.isEmpty()) return {};
    if (desktop == QLatin1String("gnome") || desktop == QLatin1String("budgie") || desktop == QLatin1String("deepin")) {
        // The list of custom shortcuts is a text like "['/a/', '/b/']" or "@as []"; ours is added once.
        QStringList paths;
        const int open = existing.indexOf(QLatin1Char('['));
        const int close = existing.lastIndexOf(QLatin1Char(']'));
        if (open >= 0 && close > open) {
            for (QString p : existing.mid(open + 1, close - open - 1).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                p = p.trimmed();
                if (p.size() >= 2 && (p.startsWith(QLatin1Char('\'')) || p.startsWith(QLatin1Char('"')))) p = p.mid(1, p.size() - 2);
                if (!p.isEmpty()) paths << p;
            }
        }
        // The first key keeps the old path; another (new window, toggle) has one of its own.
        const QString path = slot.isEmpty() ? GnomePath : GnomePath.chopped(1) + QLatin1Char('-') + slot + QLatin1Char('/');
        if (!paths.contains(path)) paths << path;
        QStringList quoted;
        for (const QString &p : paths) quoted << QStringLiteral("'%1'").arg(p);
        const QString schema = GnomeSchema + QStringLiteral(".custom-keybinding:") + path;
        return {{QStringLiteral("gsettings"), {QStringLiteral("set"), schema, QStringLiteral("name"), slot.isEmpty() ? QStringLiteral("Everywhere") : QStringLiteral("Everywhere (%1)").arg(slot)}},
                {QStringLiteral("gsettings"), {QStringLiteral("set"), schema, QStringLiteral("command"), command}},
                {QStringLiteral("gsettings"), {QStringLiteral("set"), schema, QStringLiteral("binding"), binding}},
                {QStringLiteral("gsettings"), {QStringLiteral("set"), GnomeSchema, QStringLiteral("custom-keybindings"), QStringLiteral("[%1]").arg(quoted.join(QStringLiteral(", ")))}}};
    }
    if (desktop == QLatin1String("xfce")) {
        QString xfce = binding;
        xfce.replace(QStringLiteral("<Control>"), QStringLiteral("<Primary>"));
        return {{QStringLiteral("xfconf-query"),
                 {QStringLiteral("-c"), QStringLiteral("xfce4-keyboard-shortcuts"), QStringLiteral("-p"), QStringLiteral("/commands/custom/") + xfce,
                  QStringLiteral("-n"), QStringLiteral("-t"), QStringLiteral("string"), QStringLiteral("-s"), command}}};
    }
    if (desktop == QLatin1String("kde")) {
        const QStringList id = plasmaId(plasmaAction(slot));
        // One key, as a sequence of four.
        return {plasma(QStringList{QStringLiteral("doRegister"), QStringLiteral("as")} + id),
                plasma(QStringList{QStringLiteral("setForeignShortcutKeys"), QStringLiteral("asa(ai)")} + id +
                       QStringList{QStringLiteral("1"), QStringLiteral("4"), plasmaKey(portable), QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")})};
    }
    return {};
}

Step settingsCommand(const QString &desktop) {
    if (desktop == QLatin1String("kde")) return {QStringLiteral("systemsettings"), {QStringLiteral("kcm_keys")}};
    if (desktop == QLatin1String("gnome") || desktop == QLatin1String("budgie") || desktop == QLatin1String("unity"))
        return {QStringLiteral("gnome-control-center"), {QStringLiteral("keyboard")}};
    if (desktop == QLatin1String("xfce")) return {QStringLiteral("xfce4-keyboard-settings"), {}};
    if (desktop == QLatin1String("cinnamon")) return {QStringLiteral("cinnamon-settings"), {QStringLiteral("keyboard")}};
    if (desktop == QLatin1String("mate")) return {QStringLiteral("mate-keyboard-properties"), {}};
    if (desktop == QLatin1String("lxqt")) return {QStringLiteral("lxqt-config-globalkeyshortcuts"), {}};
    return {};
}

namespace {
// Runs one command with a time limit; true if it finished and succeeded. `out` gets what it printed.
bool run(const Step &step, QString *out, QString *why) {
    if (QStandardPaths::findExecutable(step.program).isEmpty()) {
        *why = QStringLiteral("%1 is not installed").arg(step.program);
        return false;
    }
    QProcess p;
    p.start(step.program, step.arguments);
    if (!p.waitForFinished(5000)) {
        p.kill();
        *why = QStringLiteral("%1 did not answer").arg(step.program);
        return false;
    }
    if (out) *out = QString::fromUtf8(p.readAllStandardOutput());
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        *why = QStringLiteral("%1 failed: %2").arg(step.program, QString::fromUtf8(p.readAllStandardError()).trimmed());
        return false;
    }
    return true;
}
}  // namespace

bool registerNow(const QString &portable, const QString &command, QString *message, const QString &slot) {
    const QString desktop = desktopName();
    if (desktopBinding(portable).isEmpty()) {
        *message = QStringLiteral("That is not a key the desktop can be given. Use one key with Ctrl, Alt, Shift or Meta, such as Ctrl+Alt+Space.");
        return false;
    }
    QString existing;
    QString why;
    const bool gnomeLike = desktop == QLatin1String("gnome") || desktop == QLatin1String("budgie") || desktop == QLatin1String("deepin");
    if (gnomeLike && !run({QStringLiteral("gsettings"), {QStringLiteral("get"), GnomeSchema, QStringLiteral("custom-keybindings")}}, &existing, &why)) {
        *message = why;
        return false;
    }
    QList<Step> steps = registerSteps(desktop, portable, command, existing, slot);
    const bool isPlasma = desktop == QLatin1String("kde");
    if (isPlasma) {
        // Plasma runs what the installed desktop file says; without it (or with an older one) the key would do nothing.
        QFile file(QStandardPaths::locate(QStandardPaths::ApplicationsLocation, DesktopFile));
        const bool there = file.open(QIODevice::ReadOnly) && (slot.isEmpty() || file.readAll().contains("[Desktop Action " + slot.toUtf8() + ']'));
        QString printed;
        if (!there || !run(plasmaAsk(portable), &printed, &why)) {
            steps.clear();
        } else if (const Holder holder = plasmaHolder(printed); holder.component == DesktopFile && holder.action != plasmaAction(slot)) {
            steps.prepend(plasmaClear(holder.action));  // it moves from one of this program's keys to another
        } else if (!holder.component.isEmpty() && holder.component != DesktopFile) {
            *message = QStringLiteral("%1 is taken already (%2). Choose another key, or free it in the desktop's keyboard settings.").arg(portable, holder.name);
            return false;
        }
    }
    if (steps.isEmpty()) {
        // A desktop that cannot be told from a command line: its own prompt is where the key is set.
        QString how;
        if (openSettings(&how)) {
            *message = QStringLiteral("Opened the desktop's keyboard settings. %1 (%2)").arg(how, portable);
            return true;
        }
        *message = QStringLiteral("This desktop (%1) cannot be told from here. %2 The key: %3; the command: %4.")
                       .arg(desktop.isEmpty() ? QStringLiteral("unknown") : desktop, how, portable, command);
        return false;
    }
    for (const Step &s : steps)
        if (!run(s, nullptr, &why)) {
            *message = why;
            return false;
        }
    if (isPlasma) {
        QString printed;
        const bool kept = run(plasmaAsk(portable), &printed, &why) && plasmaHolder(printed).component == DesktopFile;
        *message = kept ? QStringLiteral("%1 is registered with the desktop.").arg(portable) : QStringLiteral("The desktop did not take %1.").arg(portable);
        return kept;
    }
    *message = QStringLiteral("%1 now brings Everywhere up (the desktop may need a moment, or a new login).").arg(portable);
    return true;
}

bool openSettings(QString *message) {
    const QString desktop = desktopName();
    const Step s = settingsCommand(desktop);
    if (s.program.isEmpty() || QStandardPaths::findExecutable(s.program).isEmpty()) {
        *message = QStringLiteral("Open your desktop's keyboard settings and add a shortcut for the command everywhere.");
        return false;
    }
    if (!QProcess::startDetached(s.program, s.arguments)) {
        *message = QStringLiteral("Could not start %1.").arg(s.program);
        return false;
    }
    *message = desktop == QLatin1String("kde")
                   ? QStringLiteral("In Shortcuts, choose Add New > Application, pick Everywhere, then press the key you want.")
                   : QStringLiteral("Add a custom shortcut that runs everywhere, then press the key you want.");
    return true;
}

}  // namespace Hotkey
