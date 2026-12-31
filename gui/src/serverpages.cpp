#include "serverpages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>

#include "i18n.h"
#include "indexpages.h"
#include "tooltips.h"
#include "windowsstandalone.h"
#include "spoken.h"

namespace ServerPages {
namespace {

// The key = value lines of the configuration file.
QMap<QString, QString> readConfig() {
    QMap<QString, QString> out;
    QFile conf(IndexPages::excludeConfigPath());
    if (!conf.open(QIODevice::ReadOnly | QIODevice::Text)) return out;
    while (!conf.atEnd()) {
        const QString line = IndexPages::withoutComment(QString::fromUtf8(conf.readLine()));
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) out.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
    return out;
}

// On Linux the service's file is root's: the page changes it through pkexec, when there is one.
bool linuxAdministrator() {
#ifdef Q_OS_LINUX
    return !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
#else
    return false;
#endif
}

bool yes(const QString &value) {
    return value == QLatin1String("yes") || value == QLatin1String("true") || value == QLatin1String("1") || value == QLatin1String("on");
}

// One server's page: `prefix` is "http" or "etp", the start of its keys and of its widgets' names.
QWidget *serverPage(const QString &prefix, const QString &title, int defaultPort) {
    const bool onLinux = linuxAdministrator();
    const bool editable = WindowsStandalone::enabled || onLinux;
    const QMap<QString, QString> config = readConfig();
    auto value = [&](const char *key) { return config.value(prefix + QLatin1Char('-') + QLatin1String(key)); };
    auto *w = new QWidget;
    w->setObjectName(prefix + QStringLiteral("Page"));
    auto *f = new QFormLayout(w);
    auto named = [&](QWidget *widget, const char *name) {
        widget->setObjectName(prefix + QLatin1String(name));
        widget->setEnabled(editable);
        return widget;
    };
    const bool hasPort = !value("port").isEmpty();
    auto *enabled = static_cast<QCheckBox *>(named(new QCheckBox(I18n::text("&Enable %1").arg(title)), "Enabled"));
    enabled->setChecked(hasPort && (value("enabled").isEmpty() || yes(value("enabled"))));
    f->addRow(enabled);
    auto *bind = static_cast<QLineEdit *>(named(new QLineEdit(value("bind")), "Bind"));
    bind->setPlaceholderText(QStringLiteral("127.0.0.1"));
    Tooltips::set(bind, I18n::text("The address to listen on. Empty: this computer only. 0.0.0.0: every network."), QStringLiteral("options/") + prefix + QStringLiteral("Bind"));
    f->addRow(I18n::text("&Listen on:"), bind);
    auto *port = static_cast<QSpinBox *>(named(new QSpinBox, "Port"));
    port->setRange(1, 65535);
    port->setValue(hasPort ? value("port").toInt() : defaultPort);
    f->addRow(I18n::text("&Port:"), port);
    auto *user = static_cast<QLineEdit *>(named(new QLineEdit(value("user")), "User"));
    if (onLinux)
        Tooltips::set(user, I18n::text("An account on this computer: the server shows what that account can see, and asks for this password."),
                      QStringLiteral("options/") + prefix + QStringLiteral("User"));
    f->addRow(I18n::text("&Username:"), user);
    auto *password = static_cast<QLineEdit *>(named(new QLineEdit, "Password"));
    password->setEchoMode(QLineEdit::Password);
    // The file keeps only the password's SHA-256; a password typed here replaces it. On Linux the hash is in a file only
    // root reads (#108), and this one only says a password is set: "keep" asks `es` to leave the hash as it is.
    const bool passwordSet = !value("password-sha256").isEmpty() || !value("password-set").isEmpty();
    w->setProperty("savedHash", !value("password-sha256").isEmpty() ? value("password-sha256") : (passwordSet ? QStringLiteral("keep") : QString()));
    if (passwordSet) password->setPlaceholderText(I18n::text("(unchanged)"));
    f->addRow(I18n::text("Pass&word:"), password);
    if (prefix == QLatin1String("etp")) {
        auto *welcome = static_cast<QLineEdit *>(named(new QLineEdit(value("welcome")), "Welcome"));
        Tooltips::set(welcome, I18n::text("The welcome message: %n starts a new line, %v is the version."), QStringLiteral("options/etpWelcome"));
        f->addRow(I18n::text("Wel&come message:"), welcome);
    }
    auto *logOn = static_cast<QCheckBox *>(named(new QCheckBox(I18n::text("Enable lo&gging")), "LogOn"));
    logOn->setChecked(!value("log").isEmpty());
    f->addRow(logOn);
    auto *log = static_cast<QLineEdit *>(named(new QLineEdit(value("log")), "Log"));
    // The Linux service writes its logs as its own user, which may write only its state folder.
    const QString logFolder = onLinux ? QStringLiteral("/var/lib/everywhere") : QFileInfo(IndexPages::excludeConfigPath()).absolutePath();
    log->setPlaceholderText(QDir::toNativeSeparators(logFolder + QLatin1Char('/') + prefix + QStringLiteral(".log")));
    f->addRow(I18n::text("Log &file:"), log);
    auto *logMax = static_cast<QSpinBox *>(named(new QSpinBox, "LogMax"));
    logMax->setRange(1, 1 << 20);
    logMax->setSuffix(QStringLiteral(" KB"));
    logMax->setValue(value("log-max-size").isEmpty() ? 4096 : value("log-max-size").toInt());
    f->addRow(I18n::text("&Maximum size:"), logMax);
    if (prefix == QLatin1String("http")) {
        auto *home = static_cast<QLineEdit *>(named(new QLineEdit(value("home")), "Home"));
        Tooltips::set(home, I18n::text("A folder of your own web pages, served beside the search page."), QStringLiteral("options/httpHome"));
        setSpokenName(home, QStringLiteral("&Home:"));
        auto *row = new QHBoxLayout;
        row->addWidget(home, 1);
        auto *browse = named(new QPushButton(I18n::text("&Browse...")), "HomeBrowse");
        QObject::connect(static_cast<QPushButton *>(browse), &QPushButton::clicked, home, [home] {
            const QString folder = QFileDialog::getExistingDirectory(home, I18n::text("Home"), home->text());
            if (!folder.isEmpty()) home->setText(QDir::toNativeSeparators(folder));
        });
        row->addWidget(browse);
        f->addRow(I18n::text("&Home:"), row);
        auto *page = static_cast<QLineEdit *>(named(new QLineEdit(value("default-page")), "DefaultPage"));
        page->setPlaceholderText(QStringLiteral("index.html"));
        Tooltips::set(page, I18n::text("The page of the home folder shown at the server's address. Empty: the search page."), QStringLiteral("options/httpDefaultPage"));
        f->addRow(I18n::text("&Default page:"), page);
    }
    // A browser or an ETP client cannot say how its user writes dates.
    auto *dates = static_cast<QComboBox *>(named(new QComboBox, "Dates"));
    dates->addItem(I18n::text("System default"), QString());
    dates->addItem(I18n::text("Day first"), QStringLiteral("day-first"));
    dates->addItem(I18n::text("Month first"), QStringLiteral("month-first"));
    dates->setCurrentIndex(qMax(0, dates->findData(value("dates"))));
    Tooltips::set(dates, I18n::text("How dates in searches are read: 3/4/2026 is 3 April with the day first."), QStringLiteral("options/") + prefix + QStringLiteral("Dates"));
    f->addRow(I18n::text("D&ates in searches:"), dates);
    // Files are sent only by the window's own backend, which runs as the user; the service never sends them.
    const bool sends = WindowsStandalone::enabled;
    auto *download = static_cast<QCheckBox *>(named(new QCheckBox(I18n::text("Allow file &download")), "Download"));
    download->setEnabled(sends);
    download->setChecked(sends && yes(value("allow-file-download")));
    Tooltips::set(download,
                  sends ? I18n::text("Let a signed-in client download the files of the index. Only files you can open are sent.")
                        : I18n::text("The service searches; it never sends the files it finds."),
                  QStringLiteral("options/") + prefix + QStringLiteral("Download"));
    f->addRow(download);
    const QString file = QDir::toNativeSeparators(IndexPages::excludeConfigPath());
    auto *note = new QLabel(onLinux    ? I18n::text("Applied by restarting the service, which asks for an administrator's password. Kept in %1.").arg(file)
                            : editable ? I18n::text("Applied by restarting the index. Kept in %1.").arg(file)
                                       : I18n::text("Set by the administrator in %1, then the service is restarted.").arg(file));
    note->setWordWrap(true);
    note->setEnabled(false);
    f->addRow(note);
    w->setProperty("serverEditable", editable);
    return w;
}

QWidget *pageOf(QWidget *root, const QString &prefix) {
    const QString name = prefix + QStringLiteral("Page");
    return root->objectName() == name ? root : root->findChild<QWidget *>(name);
}

QStringList keysOf(const QString &prefix) {
    QStringList keys;
    for (const char *key : {"port", "enabled", "bind", "user", "password-sha256", "welcome", "log", "log-max-size", "home", "default-page",
                            "allow-file-download", "dates"})
        keys << prefix + QLatin1Char('-') + QLatin1String(key);
    return keys;
}

// The lines for what a page shows; a typed password becomes its SHA-256.
QString linesOf(QWidget *page, const QString &prefix) {
    auto edit = [&](const char *name) {
        auto *e = page->findChild<QLineEdit *>(prefix + QLatin1String(name));
        return e ? e->text().trimmed() : QString();
    };
    auto number = [&](const char *name) { return page->findChild<QSpinBox *>(prefix + QLatin1String(name))->value(); };
    auto box = [&](const char *name) { return page->findChild<QCheckBox *>(prefix + QLatin1String(name))->isChecked(); };
    QString out;
    auto line = [&](const char *key, const QString &value) {
        if (!value.isEmpty()) out += QStringLiteral("%1-%2 = %3\n").arg(prefix, QLatin1String(key), value);
    };
    const bool on = box("Enabled");
    // A server never turned on writes nothing; one turned off keeps its settings for next time.
    if (!on && page->property("savedLines").toString().isEmpty() && edit("User").isEmpty() && edit("Password").isEmpty()) return QString();
    line("port", QString::number(number("Port")));
    line("enabled", on ? QStringLiteral("yes") : QStringLiteral("no"));
    line("bind", edit("Bind"));
    const QString user = edit("User");
    line("user", user);
    const QString typed = page->findChild<QLineEdit *>(prefix + QStringLiteral("Password"))->text();
    const QString hash = !typed.isEmpty() ? QString::fromLatin1(QCryptographicHash::hash(typed.toUtf8(), QCryptographicHash::Sha256).toHex())
                                          : (user.isEmpty() ? QString() : page->property("savedHash").toString());
    line("password-sha256", hash);
    line("welcome", edit("Welcome"));
    if (box("LogOn")) {
        const QString path = edit("Log").isEmpty() ? page->findChild<QLineEdit *>(prefix + QStringLiteral("Log"))->placeholderText() : QDir::toNativeSeparators(edit("Log"));
        line("log", path);
        if (number("LogMax") != 4096) line("log-max-size", QString::number(number("LogMax")));
    }
    line("home", edit("Home").isEmpty() ? QString() : QDir::toNativeSeparators(edit("Home")));
    line("default-page", edit("DefaultPage"));
    line("dates", page->findChild<QComboBox *>(prefix + QStringLiteral("Dates"))->currentData().toString());
    if (box("Download")) line("allow-file-download", QStringLiteral("yes"));
    return out;
}

}  // namespace

QWidget *http() {
    QWidget *w = serverPage(QStringLiteral("http"), I18n::text("HTTP server"), 80);
    w->setProperty("savedLines", linesOf(w, QStringLiteral("http")));
    return w;
}

QWidget *etp() {
    QWidget *w = serverPage(QStringLiteral("etp"), I18n::text("ETP/FTP server"), 21);
    w->setProperty("savedLines", linesOf(w, QStringLiteral("etp")));
    return w;
}

bool changed(QWidget *root) {
    for (const QString &prefix : {QStringLiteral("http"), QStringLiteral("etp")}) {
        QWidget *page = pageOf(root, prefix);
        if (page && page->property("serverEditable").toBool() && linesOf(page, prefix) != page->property("savedLines").toString()) return true;
    }
    return false;
}

bool apply(QWidget *root, QString *error) {
    for (const QString &prefix : {QStringLiteral("http"), QStringLiteral("etp")}) {
        QWidget *page = pageOf(root, prefix);
        if (!page || !page->property("serverEditable").toBool()) continue;
        const QString lines = linesOf(page, prefix);
        if (lines == page->property("savedLines").toString()) continue;
        const bool on = page->findChild<QCheckBox *>(prefix + QStringLiteral("Enabled"))->isChecked();
        const QString user = page->findChild<QLineEdit *>(prefix + QStringLiteral("User"))->text().trimmed();
        if (on && prefix == QLatin1String("etp") && (user.isEmpty() || !lines.contains(QLatin1String("etp-password-sha256")))) {
            if (error) *error = I18n::text("The ETP/FTP server needs a username and a password.");
            return false;
        }
        if (on && !user.isEmpty() && !lines.contains(prefix + QStringLiteral("-password-sha256"))) {
            if (error) *error = I18n::text("A username needs a password.");
            return false;
        }
        const QString bind = page->findChild<QLineEdit *>(prefix + QStringLiteral("Bind"))->text().trimmed();
        if (!bind.isEmpty() && QHostAddress(bind).isNull()) {
            if (error) *error = I18n::text("\"%1\" is not an address.").arg(bind);
            return false;
        }
        for (const char *name : {"Log", "Home"}) {
            auto *e = page->findChild<QLineEdit *>(prefix + QLatin1String(name));
            if (e && !e->text().trimmed().isEmpty() && QDir::isRelativePath(e->text().trimmed())) {
                if (error) *error = I18n::text("\"%1\" is not a full path.").arg(e->text().trimmed());
                return false;
            }
        }
        if (linuxAdministrator()) {
            // A refusal or a failed restart is shown by the command; the file is then as it was.
            if (!IndexPages::applyServerSettings(prefix, lines, root)) {
                if (error) *error = I18n::text("The server settings were not changed.");
                return false;
            }
        } else if (!IndexPages::writeConfigLines(keysOf(prefix), lines, error)) {
            return false;
        }
        page->setProperty("savedLines", lines);
        if (!page->findChild<QLineEdit *>(prefix + QStringLiteral("Password"))->text().isEmpty()) {
            page->setProperty("savedHash", QStringLiteral("%1").arg(lines.section(prefix + QStringLiteral("-password-sha256 = "), 1).section(QLatin1Char('\n'), 0, 0)));
            page->findChild<QLineEdit *>(prefix + QStringLiteral("Password"))->clear();
        }
    }
    return true;
}

}  // namespace ServerPages
