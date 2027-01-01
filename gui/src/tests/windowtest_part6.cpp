// The window test, part 6: what Options > General adds to Windows (shortcuts, the folder menu item, the es: protocol, the
// EFU association) and Everything's switches that add or remove them. Everything goes to a registry key and a folder of
// the test's own, never the user's.
#include <ctime>
#include <QStackedWidget>
#include <QCheckBox>
#include <QKeyEvent>
#include <QGuiApplication>
#include <vector>
#include <QSystemTrayIcon>
#include <QItemSelectionModel>
#include <QTableView>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QApplication>
#include <QInputDialog>
#include <functional>
#include <memory>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QStandardPaths>
#include <QListWidget>
#include <QRadioButton>
#include <QRegularExpression>
#include <QComboBox>
#include <QUrl>
#include <QProcess>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <algorithm>
#include <atomic>
#include <functional>

#include "selfinstall.h"
#include "behavior.h"
#include "appsettings.h"
#include "commandline.h"
#include "mainwindow.h"
#include "indexpages.h"
#include "optionsdialog.h"
#include <QLabel>
#include "etpclient.h"
#include "protocol.h"
#include "resultmodel.h"
#include "serverpages.h"
#include "shellintegration.h"
#include "updatecheck.h"
#include "windowsproperties.h"
#include "windowtest_p.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// The answers of `everywhered`'s ETP server (etp.rs, whose own test checks them) to what the window's client sends: a
// login, the settings of a search, and two files on drive C:.
void serveEtpStandIn(QTcpServer &server, const std::atomic_int *more = nullptr) {
    if (!server.listen(QHostAddress::LocalHost)) return;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, more] {
        QTcpSocket *client = server.nextPendingConnection();
        QObject::connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        client->write("220 Everywhere\r\n");
        QObject::connect(client, &QTcpSocket::readyRead, client, [client, more] {
            while (client->canReadLine()) {
                const QByteArray line = client->readLine().trimmed();
                if (line.startsWith("USER ")) client->write(line == "USER etp-test" ? "331 Password required.\r\n" : "530 Not logged in.\r\n");
                else if (line.startsWith("PASS ")) client->write(line == "PASS etp-test" ? "230 Logged in.\r\n" : "530 Not logged in.\r\n");
                else if (line == "SITE EVERYTHING QUERY")
                    client->write("200-Query results\r\n RESULT_COUNT " + QByteArray::number(2 + (more ? more->load() : 0)) + "\r\n PATH C:\\work\r\n SIZE 10\r\n FILE Cargo.toml\r\n PATH C:\\work\r\n SIZE 20\r\n FILE rustfmt.toml\r\n200 End.\r\n");
                else client->write("200 OK\r\n");
            }
        });
    });
}
}  // namespace

void section67(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    using ShellIntegration::Item;
    check(ShellIntegration::searchFromUrl(QStringLiteral("es:foo%20bar")) == QStringLiteral("foo bar") &&
              ShellIntegration::searchFromUrl(QStringLiteral("ES://ext%3Atoml/")) == QStringLiteral("ext:toml") && ShellIntegration::searchFromUrl(QStringLiteral("plain")) == QStringLiteral("plain"),
          "an es: URL names a search: es: and the percent escapes are taken off");
    // Options > Advanced: "Show only modified settings" lists what differs from the defaults, and every setting without it.
    {
        Options changed;
        changed.rowHeight = 31;
        OptionsDialog dialog(changed, ctx.socket);
        QCheckBox *modified = nullptr;
        for (QCheckBox *box : dialog.findChildren<QCheckBox *>())
            if (box->text() == QStringLiteral("Show only &modified settings")) modified = box;
        QTableWidget *table = nullptr;
        for (QTableWidget *t : dialog.findChildren<QTableWidget *>())
            if (t->columnCount() == 2 && t->horizontalHeaderItem(0) && t->horizontalHeaderItem(0)->text() == QStringLiteral("Name")) table = t;
        auto listed = [&] {
            QStringList names;
            for (int row = 0; table && row < table->rowCount(); ++row) names << table->item(row, 0)->text();
            return names;
        };
        check(modified && !modified->isChecked(), "Options > Advanced starts with every setting, as in Everything");
        // The table is filled when the box changes (and when the page is shown).
        dialog.showPage(24);
        const QStringList every = listed();
        if (modified) modified->setChecked(true);
        const QStringList onlyModified = listed();
        if (!onlyModified.contains(QStringLiteral("options/rowHeight")) || onlyModified.contains(QStringLiteral("options/searchDelayMs")) || !every.contains(QStringLiteral("options/searchDelayMs")))
            std::printf("  modified settings: %lld listed, then %lld\n", static_cast<long long>(onlyModified.size()), static_cast<long long>(every.size()));
        check(modified && modified->isEnabled() && onlyModified.contains(QStringLiteral("options/rowHeight")) && !onlyModified.contains(QStringLiteral("options/searchDelayMs")) &&
                  every.contains(QStringLiteral("options/searchDelayMs")) && every.size() > onlyModified.size(),
              "Show only modified settings lists the settings changed from their defaults, and all of them when off");
    }
    // A page of an ETP server's list that has grown since: the client says that it is another list (#371).
    {
        QTcpServer growing;
        std::atomic_int more = 0;
        serveEtpStandIn(growing, &more);
        QList<quint64> versions;
        QEventLoop loop;
        std::unique_ptr<QThread> asks(QThread::create([&, port = growing.serverPort()] {
            EtpClient client({QStringLiteral("127.0.0.1"), QStringLiteral("etp-test"), QStringLiteral("etp-test"), port}, {});
            ev::Results page;
            QString error;
            for (int i = 0; i < 4; ++i) {
                if (i == 2) more = 1;
                if (client.search(QStringLiteral("toml"), i ? 0 : ev::Fresh, ev::SortName, 0, 2, &page, &error)) versions << page.version;
            }
        }));
        QObject::connect(asks.get(), &QThread::finished, &loop, &QEventLoop::quit);
        asks->start();
        loop.exec();
        asks->wait();
        check(versions.size() == 4 && versions[0] == versions[1] && versions[2] != versions[1] && versions[3] == versions[2], "a page of an ETP server's list that has another length by now counts as one of another list");
    }
    // Home > Index: an ETP server, with either link type; and -drive-links / -ftp-links with -connect. Against the ETP
    // server beside the test's backend, in windows of their own.
    int port = qEnvironmentVariableIntValue("EVERYWHERE_TEST_ETP_PORT");
    // The installed service has none that can be used here: a stand-in then, with files as a Windows server has them.
    std::unique_ptr<QTcpServer> standIn;
    if (port == 0) {
        standIn = std::make_unique<QTcpServer>();
        serveEtpStandIn(*standIn);
        port = standIn->serverPort();
    }
    if (port == 0) {
        std::printf("  (no ETP server beside the test's backend: Home's ETP server was not checked)\n");
    } else {
        const QString server = QStringLiteral("etp-test:etp-test@127.0.0.1:%1").arg(port);
        auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        // The first result's link in a window, once it is connected and has searched.
        auto firstLink = [&](MainWindow *other) {
            for (int i = 0; i < 300 && !other->model()->isRemote(); ++i) wait(100);
            if (!other->model()->isRemote()) return QStringLiteral("(not connected)");
            for (int i = 0; i < 50; ++i) {
                other->setQuery(QStringLiteral("ext:toml"));
                other->runSearch();
                for (int j = 0; j < 300 && other->model()->isSearching(); ++j) wait(100);
                if (const ev::Row *row = other->model()->rowCount() > 0 ? other->model()->waitForRow(0) : nullptr) return QString::fromUtf8(row->remoteUrl);
                wait(100);
            }
            return QStringLiteral("(no results)");
        };
        auto homeWindow = [&](int linkType) {
            Options home;
            home.homeIndex = 2;
            home.homeEtpServer = server;
            home.homeLinkType = linkType;
            home.save();
            MainWindow *other = window.createWindow();
            const QString link = firstLink(other);
            other->close();
            QCoreApplication::processEvents();
            return link;
        };
        const QString ftp = homeWindow(0), drive = homeWindow(1);
        Options().save();
        if (!ftp.startsWith(QLatin1String("ftp://127.0.0.1")) || !drive.startsWith(QLatin1String("file:///")))
            std::printf("  Home ETP server: FTP links '%s', drive links '%s'\n", qPrintable(ftp), qPrintable(drive));
        check(ftp.startsWith(QLatin1String("ftp://127.0.0.1")), "a new window searches the Home ETP server");
        check(ftp.startsWith(QLatin1String("ftp://")) && drive.startsWith(QLatin1String("file:///")) && drive.endsWith(QLatin1String(".toml")),
              "Home's link type gives FTP links or the server's own paths");
        MainWindow *other = window.createWindow();
        other->applyActions({QStringLiteral("drive-links"), QStringLiteral("connect=") + server});
        const QString switched = firstLink(other);
        other->close();
        QCoreApplication::processEvents();
        if (!switched.startsWith(QLatin1String("file:///"))) std::printf("  -drive-links: '%s'\n", qPrintable(switched));
        check(switched.startsWith(QLatin1String("file:///")), "-drive-links makes ETP results link to the server's own paths");
        // Section 63 checks these against Everywhere's own server where the backend runs one; the stand-in answers here.
        if (standIn) {
            QCommandLineParser parser;
            parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
            parser.addOptions(CommandLine::options());
            parser.parse({QStringLiteral("everywhere"), QStringLiteral("-connect"), server, QStringLiteral("-ftp-links")});
            MainWindow *w = window.createWindow();
            w->applyCommandLine(CommandLine::fromParser(parser));
            const QString link = firstLink(w);
            const auto remote = w->model()->remoteSettings();
            const bool connected = w->model()->isRemote() && remote.host == QStringLiteral("127.0.0.1") && remote.port == port && remote.user == QStringLiteral("etp-test");
            w->close();
            QCoreApplication::processEvents();
            if (!connected || !link.startsWith(QLatin1String("ftp://"))) std::printf("  -connect: connected %d, '%s'\n", connected, qPrintable(link));
            check(connected, "-connect connects to the ETP server with its user name, password and port");
            check(link.startsWith(QLatin1String("ftp://")), "-ftp-links: the results are FTP links");
        }
#ifdef Q_OS_WIN
        // ETP carries names, paths, sizes, dates and attributes only: a Windows property column stays empty (not
        // waiting), and sorting by it says it cannot be done over ETP.
        {
            const int property = WindowsProperties::column(QStringLiteral("System.Size"));
            MainWindow *w = window.createWindow();
            w->applyActions({QStringLiteral("connect=") + server});
            firstLink(w);
            w->showColumns({ResultModel::Name, property}, false);
            QString cell = QStringLiteral("...");
            for (int i = 0; i < 50 && cell == QLatin1String("..."); ++i) {
                cell = w->model()->index(0, property).data().toString();
                wait(100);
            }
            w->sortBy(property);
            for (int i = 0; i < 50 && w->model()->isSearching(); ++i) wait(100);
            wait(200);
            const QString said = w->statusText();
            w->close();
            QCoreApplication::processEvents();
            std::printf("  over ETP: property cell '%s', sorting says '%s'\n", qPrintable(cell), qPrintable(said));
            check(cell.isEmpty() && said.contains(QLatin1String("unavailable over ETP")),
                  "over ETP a Windows property column stays empty and sorting by it is said to be unavailable");
        }
#endif
        // The share link types: the server's C:/... as \\host\C\... or \\host\C$\... (the test server is this machine,
        // 127.0.0.1, so a path on a drive is expected).
        auto shareLink = [&](const QString &action) {
            MainWindow *w = window.createWindow();
            w->applyActions({action, QStringLiteral("connect=") + server});
            const QString link = firstLink(w);
            w->close();
            QCoreApplication::processEvents();
            return QUrl(link).toLocalFile();
        };
        const QString share = shareLink(QStringLiteral("server-share-links")), admin = shareLink(QStringLiteral("admin-server-share-links"));
        const QRegularExpression shareForm(QStringLiteral("^//127\\.0\\.0\\.1/[A-Z]/.+\\.toml$")), adminForm(QStringLiteral("^//127\\.0\\.0\\.1/[A-Z]\\$/.+\\.toml$"));
        if (!shareForm.match(share).hasMatch() || !adminForm.match(admin).hasMatch()) std::printf("  share links: '%s', '%s'\n", qPrintable(share), qPrintable(admin));
        check(shareForm.match(share).hasMatch(), "-server-share-links makes ETP results link to the server's shares named after the drive");
        check(adminForm.match(admin).hasMatch(), "-admin-server-share-links makes ETP results link to the server's administrative drive shares");
        // Results are found, but files cannot be opened: a share link to a share the server does not have is said in the
        // status bar. (Only when this machine has no share named after the drive, so nothing is opened.)
        if (!share.isEmpty() && QFileInfo::exists(share)) {
            std::printf("  (this machine shares %s: opening a missing share was not checked)\n", qPrintable(QFileInfo(share).path()));
        } else {
            MainWindow *w = window.createWindow();
            w->applyActions({QStringLiteral("server-share-links"), QStringLiteral("connect=") + server});
            firstLink(w);
            w->selectOnly(0);
            wait(300);  // the selection's own status line comes first
            // Double-click or Enter on a result: the view's activation, as for a user.
            const QModelIndex first = w->view()->model()->index(0, 0);
            emit w->view()->activated(first);
            const QString said = w->statusText();
            w->close();
            QCoreApplication::processEvents();
            if (!said.contains(QLatin1String("cannot be opened"))) std::printf("  opening a missing share: '%s'\n", qPrintable(said));
            check(first.isValid() && said.contains(QDir::toNativeSeparators(QStringLiteral("//127.0.0.1/"))) && said.contains(QLatin1String("check that the share exists on the server")),
                  "a result whose share the server does not have says so in the status bar instead of opening nothing");
        }
        // Home's link type offers all four.
        {
            OptionsDialog dialog(Options(), ctx.socket);
            auto *links = dialog.findChild<QComboBox *>(QStringLiteral("homeLinkType"));
            QStringList items;
            for (int i = 0; links && i < links->count(); ++i) items << links->itemText(i);
            check(items == QStringList({QStringLiteral("ftp://host/C:"), QStringLiteral("C:"), QStringLiteral("\\\\Server\\C"), QStringLiteral("\\\\Server\\C$")}),
                  "Home's link type offers ftp://host/C:, C:, \\\\Server\\C and \\\\Server\\C$");
        }
    }
#ifndef Q_OS_WIN
    // Linux: the same choices as desktop entries, a KDE service menu, a MIME type and mimeapps.list defaults, in the
    // test's own folder (ShellIntegration's data and config homes under the shortcut root).
    {
        const QString program = QCoreApplication::applicationFilePath();
        const QString shell = qApp->property("everywhereShortcutRoot").toString();
        auto text = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
        };
        const QString menuEntry = shell + QStringLiteral("/data/kio/servicemenus/everywhere-search.desktop");
        const QString urlEntry = shell + QStringLiteral("/data/applications/everywhere-url.desktop");
        const QString efuEntry = shell + QStringLiteral("/data/applications/everywhere-filelist.desktop");
        const QString efuType = shell + QStringLiteral("/data/mime/packages/everywhere-filelist.xml");
        const QString defaults = shell + QStringLiteral("/config/mimeapps.list");
        const QString startLink = ShellIntegration::shortcutPath(ShellIntegration::startMenuFolder()), desktopLink = ShellIntegration::shortcutPath(ShellIntegration::desktopFolder());
        auto noneThere = [&] {
            return !QFile::exists(startLink) && !QFile::exists(desktopLink) && !QFile::exists(menuEntry) && !QFile::exists(urlEntry) && !QFile::exists(efuEntry) && !QFile::exists(efuType);
        };
        Options on;
        on.startMenuShortcut = on.desktopShortcut = on.folderContextMenu = on.urlProtocol = on.efuAssociation = on.desktopSearch = true;
        window.applyOptions(on);
        QString arguments;
        check(ShellIntegration::shortcutTarget(startLink, &arguments) == program && arguments.isEmpty(), "Start menu shortcut makes a shortcut to Everywhere in the Start menu");
        check(ShellIntegration::shortcutTarget(desktopLink) == program && (QFile::permissions(desktopLink) & QFileDevice::ExeOwner), "Desktop shortcut makes a shortcut to Everywhere on the desktop");
        const QString menu = text(menuEntry);
        check(menu.contains(QLatin1String("MimeType=inode/directory;")) && menu.contains(QLatin1String("Name=Search Everywhere...")) &&
                  menu.contains(QStringLiteral("Exec=") + program + QStringLiteral(" -path %f")) && (QFile::permissions(menuEntry) & QFileDevice::ExeOwner) &&
                  ShellIntegration::installed(ShellIntegration::Item::FolderMenu, program),
              "the folder context menu item is Search Everywhere..., searching in the folder clicked");
        const QString chosen = text(defaults);
        check(text(urlEntry).contains(QLatin1String("MimeType=x-scheme-handler/es;")) && text(urlEntry).contains(QStringLiteral("Exec=") + program + QStringLiteral(" -url %u")) &&
                  chosen.contains(QLatin1String("x-scheme-handler/es=everywhere-url.desktop;")),
              "the es: URL protocol opens Everywhere with the URL");
        check(text(efuType).contains(QLatin1String("<glob pattern=\"*.efu\"/>")) && text(efuEntry).contains(QStringLiteral("Exec=") + program + QStringLiteral(" -filelist %f")) &&
                  chosen.contains(QLatin1String("application/x-everywhere-filelist=everywhere-filelist.desktop;")),
              "the EFU association opens a file list in Everywhere");
        const QString script = shell + QStringLiteral("/data/nautilus/scripts/Search Everywhere"), runner = shell + QStringLiteral("/data/krunner/dbusplugins/everywhere.desktop"),
                      busService = shell + QStringLiteral("/data/dbus-1/services/everywhere.DesktopSearch.service");
        check(text(script).startsWith(QLatin1String("#!/bin/sh\n")) && text(script).contains(QStringLiteral("exec '%1' -path \"$folder\"").arg(program)) &&
                  (QFile::permissions(script) & QFileDevice::ExeOwner),
              "GNOME Files gets the folder item as a script");
        check(text(busService).contains(QStringLiteral("Exec=") + program + QStringLiteral(" --desktop-search\n")) && text(runner).contains(QLatin1String("X-Plasma-DBusRunner-Service=everywhere.DesktopSearch\n")),
              "the desktop's own search is told where to ask");
        check(ShellIntegration::gnomeProviders(QStringLiteral("@as []\n"), true) == QStringLiteral("['everywhere.desktop']") &&
                  ShellIntegration::gnomeProviders(QStringLiteral("['a.desktop', 'everywhere.desktop']"), true) == QStringLiteral("['a.desktop', 'everywhere.desktop']") &&
                  ShellIntegration::gnomeProviders(QStringLiteral("['a.desktop', 'everywhere.desktop']"), false) == QStringLiteral("['a.desktop']") &&
                  ShellIntegration::gnomeProviders(QStringLiteral("['everywhere.desktop']"), false) == QStringLiteral("@as []"),
              "GNOME's list of search providers keeps the others");
        window.applyOptions(Options());
        check(noneThere() && !QFile::exists(script) && !QFile::exists(runner) && !QFile::exists(busService) && !text(defaults).contains(QLatin1String("everywhere-")), "unticking them takes the shortcuts and registrations away");

        // A copy of the program with the install switches, in a folder of its own.
        QTemporaryDir home;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("XDG_CONFIG_HOME"), home.filePath(QStringLiteral("config")));
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        env.insert(QStringLiteral("EVERYWHERE_TEST_SHORTCUT_ROOT"), home.filePath(QStringLiteral("shell")));
        auto run = [&](const QStringList &args) {
            QProcess p;
            p.setProcessEnvironment(env);
            p.start(program, args);
            if (!p.waitForFinished(60000)) {
                p.kill();
                p.waitForFinished(5000);
                return -2;
            }
            return p.exitCode();
        };
        // The session ends: once with nothing going on, once with a dialog open.
        for (const bool dialog : {false, true}) {
            const QString place = home.filePath(dialog ? QStringLiteral("ends-dialog") : QStringLiteral("ends"));
            QProcessEnvironment own = env;
            own.insert(QStringLiteral("XDG_CONFIG_HOME"), place);
            QProcess p;
            p.setProcessEnvironment(own);
            QStringList args = {QStringLiteral("-instance"), QStringLiteral("everywhere-ends-%1-%2").arg(QCoreApplication::applicationPid()).arg(dialog), QStringLiteral("--socket"), ctx.socket};
            if (dialog) args << QStringLiteral("-command") << QStringLiteral("Tools/Options...");
            p.start(program, args);
            p.waitForStarted(10000);
            p.waitForFinished(6000);  // time to come up
            const bool up = p.state() == QProcess::Running;
            const QString file = place + QStringLiteral("/Everywhere/Everywhere.conf");
            const bool before = QSettings(file, QSettings::IniFormat).contains(QStringLiteral("headerState"));
            p.terminate();
            const bool ended = p.waitForFinished(10000);
            if (!ended) p.kill();
            const QSettings saved(file, QSettings::IniFormat);
            check(up && !before && ended && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0 && saved.contains(QStringLiteral("headerState")) && saved.contains(QStringLiteral("size")),
                  dialog ? "the end of the session closes an open dialog and saves the settings" : "the end of the session saves the settings");
        }
        const QString cliShell = home.filePath(QStringLiteral("shell"));
        auto cliThere = [&](bool want) {
            const QStringList files = {QStringLiteral("/Programs/everywhere.desktop"), QStringLiteral("/Desktop/everywhere.desktop"), QStringLiteral("/config/autostart/everywhere.desktop"),
                                       QStringLiteral("/data/kio/servicemenus/everywhere-search.desktop"), QStringLiteral("/data/applications/everywhere-url.desktop"),
                                       QStringLiteral("/data/applications/everywhere-filelist.desktop")};
            for (const QString &f : files)
                if (QFile::exists(cliShell + f) != want) return false;
            return true;
        };
        auto kept = [&](bool want) {
            QSettings saved(home.filePath(QStringLiteral("config/Everywhere/Everywhere.conf")), QSettings::IniFormat);
            for (const char *key : {"folderContextMenu", "urlProtocol", "efuAssociation", "startMenuShortcut", "desktopShortcut", "startOnLogin"})
                if (saved.value(QStringLiteral("options/") + QLatin1String(key)).toBool() != want) return false;
            return true;
        };
        QStringList parts = {QStringLiteral("folder-context-menu"), QStringLiteral("url-protocol"), QStringLiteral("efu-association"), QStringLiteral("start-menu-shortcuts"),
                             QStringLiteral("desktop-shortcut"), QStringLiteral("run-on-system-startup")};
        auto switches = [&](const QString &form) {
            QStringList args;
            for (const QString &part : parts) args << QStringLiteral("-") + form + part;
            return args;
        };
        {
            SingleInstance listener;
            const QString name = QStringLiteral("everywhere-url-%1").arg(QCoreApplication::applicationPid());
            QList<CommandLine> got;
            QObject::connect(&listener, &SingleInstance::received, [&](const CommandLine &r) { got << r; });
            const bool listens = listener.listen(name);
            QProcess p;
            p.setProcessEnvironment(env);
            p.start(program, {QStringLiteral("-instance"), name, QStringLiteral("-url"), QStringLiteral("es:ext%3Atoml%20cargo")});
            for (int i = 0; i < 600 && got.isEmpty(); ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(50);
            }
            if (!p.waitForFinished(10000)) p.kill();
            const QString search = got.isEmpty() ? QStringLiteral("(nothing)") : got.first().search;
            if (search != QStringLiteral("ext:toml cargo")) std::printf("  -url: listening %d, search '%s'\n", listens, qPrintable(search));
            check(listens && !got.isEmpty() && got.first().hasSearch && search == QStringLiteral("ext:toml cargo"), "-url sets the search from an es: URL");
        }
        const int added = run(switches(QStringLiteral("install-current-user-")));
        const bool addedAll = added == 0 && cliThere(true);
        const bool keptOn = kept(true);
        if (!addedAll || !keptOn) std::printf("  install switches: exit %d, files %d, kept %d\n", added, cliThere(true), keptOn);
        check(addedAll && keptOn, "the -install-current-user- switches add the folder menu, es: URLs, EFU files, the shortcuts and the sign-in entry, and Options keeps them");
        const int removed = run(switches(QStringLiteral("uninstall-current-user-")));
        check(removed == 0 && cliThere(false) && kept(false), "and the -uninstall-current-user- switches take them out");
        const bool plainOn = run(switches(QStringLiteral("install-"))) == 0 && cliThere(true);
        const bool plainOff = run(switches(QStringLiteral("uninstall-"))) == 0 && cliThere(false);
        check(plainOn && plainOff, "-install- and -uninstall- without current-user do the same for this user");
        // -config, -safe-mode and -no-policy are program switches for one run. (-app-data and -no-app-data name Windows'
        // two settings places: on Linux the settings are always in the user's config folder.)
        auto placesOf = [&](const QStringList &args) {
            const QString out = home.filePath(QStringLiteral("places-run.txt"));
            QFile::remove(out);
            run(QStringList{QStringLiteral("--dump-places"), out} + args);
            QFile f(out);
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
        };
        const QString custom = home.filePath(QStringLiteral("custom settings.ini"));
        const QString usual = placesOf({}), configured = placesOf({QStringLiteral("-config"), custom});
        const bool wrote = run({QStringLiteral("-config"), custom, QStringLiteral("-install-current-user-efu-association")}) == 0 &&
                           QSettings(custom, QSettings::IniFormat).value(QStringLiteral("options/efuAssociation")).toBool();
        if (!configured.contains(custom) || !wrote) std::printf("  -config: places %s, written %d (usual: %s)\n", qPrintable(configured), wrote, qPrintable(usual));
        check(usual.contains(QStringLiteral("settings=") + QDir::cleanPath(home.filePath(QStringLiteral("config")))) && configured.contains(QStringLiteral("settings=") + custom) && wrote,
              "-config uses that settings file for this run");
        check(placesOf({QStringLiteral("-no-policy")}).contains(QStringLiteral("settings=")), "-no-policy is accepted (no group policies are read)");
        // -safe-mode: the shell is not asked for icons (no handler of another program is loaded); a run says it is on.
        const bool safeOn = placesOf({QStringLiteral("-safe-mode")}).contains(QStringLiteral("safe-mode=1")) && usual.contains(QStringLiteral("safe-mode=0"));
        qApp->setProperty("everywhereSafeMode", true);
        const bool noShellIcon = ResultModel::shellIcon(QStringLiteral("shell-icon.txt")).isNull();
        qApp->setProperty("everywhereSafeMode", QVariant());
        check(safeOn && noShellIcon, "-safe-mode does not ask the shell for icons");
    }
    // The program was everywhere-gui: the launchers made for that file beside the program follow the new name at start; one
    // that names a program elsewhere is left alone.
    {
        QTemporaryDir place;
        const QString oldProgram = place.filePath(QStringLiteral("everywhere-gui")), newProgram = place.filePath(QStringLiteral("everywhere"));
        const QString elsewhere = place.filePath(QStringLiteral("other/everywhere-gui"));
        const QString autostart = ShellIntegration::autostartFolder(), menu = ShellIntegration::startMenuFolder(), desktop = ShellIntegration::desktopFolder();
        auto runs = [](const QString &folder) {
            QFile file(QDir(folder).filePath(QStringLiteral("everywhere.desktop")));
            if (!file.open(QIODevice::ReadOnly)) return QString();
            for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n')))
                if (line.startsWith(QLatin1String("Exec="))) return line.mid(5);
            return QString();
        };
        const bool set = Behavior::setAutostart(autostart, oldProgram, true) && Behavior::setLauncher(menu, oldProgram, true) && Behavior::setLauncher(desktop, elsewhere, true);
        const QStringList failed = ShellIntegration::followRename(newProgram);
        const bool moved = runs(autostart) == newProgram && runs(menu) == newProgram, leftAlone = runs(desktop) == elsewhere;
        if (!moved || !leftAlone) std::printf("  renamed: sign-in '%s', menu '%s', desktop '%s'\n", qPrintable(runs(autostart)), qPrintable(runs(menu)), qPrintable(runs(desktop)));
        check(set && failed.isEmpty() && moved && leftAlone, "the launchers made for everywhere-gui follow the program to everywhere");
        Behavior::setAutostart(autostart, QString(), false);
        for (const QString &folder : {menu, desktop}) Behavior::setLauncher(folder, QString(), false);
    }
#else
    const QString program = QCoreApplication::applicationFilePath();
    const QString root = ShellIntegration::registryRoot();
    if (root.isEmpty()) {
        check(false, "the test has a registry key of its own");
        return;
    }
    auto removeKey = [](const QString &key) { RegDeleteTreeW(HKEY_CURRENT_USER, reinterpret_cast<const wchar_t *>(key.utf16())); RegDeleteKeyW(HKEY_CURRENT_USER, reinterpret_cast<const wchar_t *>(key.utf16())); };
    auto same = [](const QString &a, const QString &b) { return QDir::cleanPath(QDir::fromNativeSeparators(a)).compare(QDir::cleanPath(QDir::fromNativeSeparators(b)), Qt::CaseInsensitive) == 0; };

    // The Options: each choice makes its shortcut or registration, and unticking takes it away.
    {
        Options on;
        on.startMenuShortcut = on.desktopShortcut = on.folderContextMenu = on.urlProtocol = on.efuAssociation = true;
        window.applyOptions(on);
        const QString startLink = ShellIntegration::shortcutPath(ShellIntegration::startMenuFolder()), desktopLink = ShellIntegration::shortcutPath(ShellIntegration::desktopFolder());
        const QString startTarget = ShellIntegration::shortcutTarget(startLink), desktopTarget = ShellIntegration::shortcutTarget(desktopLink);
        const QString exe = QLatin1Char('"') + QDir::toNativeSeparators(program) + QLatin1Char('"');
        const QString folderMenu = ShellIntegration::command(Item::FolderMenu), url = ShellIntegration::command(Item::UrlProtocol), efu = ShellIntegration::command(Item::EfuAssociation);
        const bool menuText = QSettings(QStringLiteral("HKEY_CURRENT_USER\\") + ShellIntegration::classesKey() + QStringLiteral("\\Folder\\shell\\Search Everywhere..."), QSettings::NativeFormat)
                                  .value(QStringLiteral("Default")).toString() == QStringLiteral("Search Everywhere...");
        const bool urlMarked = QSettings(QStringLiteral("HKEY_CURRENT_USER\\") + ShellIntegration::classesKey() + QStringLiteral("\\es"), QSettings::NativeFormat).contains(QStringLiteral("URL Protocol"));
        window.applyOptions(Options());
        const bool gone = !QFile::exists(startLink) && !QFile::exists(desktopLink) && ShellIntegration::command(Item::FolderMenu).isEmpty() &&
                          ShellIntegration::command(Item::UrlProtocol).isEmpty() && ShellIntegration::command(Item::EfuAssociation).isEmpty();
        if (!same(startTarget, program) || !same(desktopTarget, program))
            std::printf("  shortcuts: start menu '%s', desktop '%s'\n", qPrintable(startTarget), qPrintable(desktopTarget));
        check(same(startTarget, program), "Start menu shortcut makes a shortcut to Everywhere in the Start menu");
        check(same(desktopTarget, program), "Desktop shortcut makes a shortcut to Everywhere on the desktop");
        if (folderMenu != exe + QStringLiteral(" -path \"%1\"") || url != exe + QStringLiteral(" -url \"%1\"") || efu != exe + QStringLiteral(" -filelist \"%1\""))
            std::printf("  registered: folder '%s', es: '%s', .efu '%s'\n", qPrintable(folderMenu), qPrintable(url), qPrintable(efu));
        check(folderMenu == exe + QStringLiteral(" -path \"%1\"") && menuText, "the folder context menu item is Search Everywhere..., searching in the folder clicked");
        check(url == exe + QStringLiteral(" -url \"%1\"") && urlMarked, "the es: URL protocol opens Everywhere with the URL");
        check(efu == exe + QStringLiteral(" -filelist \"%1\""), "the EFU association opens a file list in Everywhere");
        check(gone, "unticking them takes the shortcuts and registrations away");
    }

    // The program was everywhere-gui.exe: what was set up for that file beside the program follows the new name at start,
    // keeping a shortcut's arguments; what names a program elsewhere is left alone.
    {
        QTemporaryDir place;
        const QString oldExe = QDir::toNativeSeparators(place.filePath(QStringLiteral("everywhere-gui.exe")));
        const QString newExe = QDir::toNativeSeparators(place.filePath(QStringLiteral("everywhere.exe")));
        const QString elsewhere = QDir::toNativeSeparators(place.filePath(QStringLiteral("other/everywhere-gui.exe")));
        for (const QString &exe : {oldExe, newExe}) QFile(exe).open(QIODevice::WriteOnly);
        const QString startLink = ShellIntegration::shortcutPath(ShellIntegration::startMenuFolder());
        const bool set = ShellIntegration::setInstalled(Item::FolderMenu, true, oldExe) && ShellIntegration::setInstalled(Item::UrlProtocol, true, oldExe) &&
                         ShellIntegration::setInstalled(Item::EfuAssociation, true, elsewhere) &&
                         Behavior::setRunEntry(ShellIntegration::runKey(), QStringLiteral("Everywhere"), Behavior::signInCommand(oldExe), true) &&
                         ShellIntegration::setShortcut(startLink, oldExe, QStringLiteral("-s notes"), true);
        const QStringList failed = ShellIntegration::followRename(newExe);
        QString arguments;
        const bool moved = ShellIntegration::installed(Item::FolderMenu, newExe) && ShellIntegration::installed(Item::UrlProtocol, newExe) &&
                           QSettings(ShellIntegration::runKey(), QSettings::NativeFormat).value(QStringLiteral("Everywhere")).toString() == Behavior::signInCommand(newExe) &&
                           same(ShellIntegration::shortcutTarget(startLink, &arguments), newExe) && arguments == QStringLiteral("-s notes");
        const bool leftAlone = ShellIntegration::installed(Item::EfuAssociation, elsewhere);
        if (!moved || !failed.isEmpty())
            std::printf("  renamed: folder '%s', es: '%s', failed '%s'\n", qPrintable(ShellIntegration::command(Item::FolderMenu)), qPrintable(ShellIntegration::command(Item::UrlProtocol)),
                        qPrintable(failed.join(QStringLiteral("; "))));
        check(set && failed.isEmpty() && moved && leftAlone, "the sign-in entry, shortcuts and registrations made for everywhere-gui.exe follow the program to everywhere.exe");
        ShellIntegration::setInstalled(Item::FolderMenu, false, newExe);
        ShellIntegration::setInstalled(Item::UrlProtocol, false, newExe);
        ShellIntegration::setInstalled(Item::EfuAssociation, false, elsewhere);
        Behavior::setRunEntry(ShellIntegration::runKey(), QStringLiteral("Everywhere"), QString(), false);
        ShellIntegration::setShortcut(startLink, newExe, QString(), false);

        // The folder menu item was in two other places until 1.0.0: at the start it moves, and another program's stays.
        const QString classes = QStringLiteral("HKEY_CURRENT_USER\\") + ShellIntegration::classesKey();
        const QString oldName = QStringLiteral("Everywhere"), newName = QStringLiteral("Search Everywhere..."), mine = QLatin1Char('"') + newExe + QStringLiteral("\" -path \"%1\""), others = QStringLiteral("\"C:\\other\\program.exe\" \"%1\"");
        auto keyOf = [&](const char *type, const QString &name) { return classes + QLatin1Char('\\') + QLatin1String(type) + QStringLiteral("\\shell\\") + name + QStringLiteral("\\command"); };
        auto itemOf = [&](const char *type, const QString &name) { return QSettings(keyOf(type, name), QSettings::NativeFormat).value(QStringLiteral("Default")).toString(); };
        auto put = [&](const char *type, const QString &what) { QSettings(keyOf(type, oldName), QSettings::NativeFormat).setValue(QStringLiteral("Default"), what); };
        put("Directory", mine);
        put("Drive", mine);
        put("Directory\\Background", mine);
        const bool quiet = ShellIntegration::followRename(newExe).isEmpty();
        check(quiet && ShellIntegration::installed(Item::FolderMenu, newExe) && itemOf("Folder", newName) == mine && !itemOf("Directory\\Background", newName).isEmpty() &&
                  itemOf("Directory", oldName).isEmpty() && itemOf("Directory\\Background", oldName).isEmpty() && itemOf("Drive", oldName).isEmpty(),
              "the folder context menu item of 1.0.0 moves to where Everything's is, and is there once");
        ShellIntegration::setInstalled(Item::FolderMenu, false, newExe);
        put("Directory", others);
        ShellIntegration::followRename(newExe);
        check(itemOf("Folder", newName).isEmpty() && itemOf("Directory", oldName) == others, "another program's item in the old place is left alone");
        removeKey(ShellIntegration::classesKey() + QStringLiteral("\\Directory\\shell\\Everywhere"));
    }

    // Copies of the program: -url hands the running one a search, and the install switches add and remove for this user.
    QTemporaryDir home;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("APPDATA"), QDir::toNativeSeparators(home.filePath(QStringLiteral("Roaming"))));
    env.insert(QStringLiteral("LOCALAPPDATA"), QDir::toNativeSeparators(home.filePath(QStringLiteral("Local"))));
    env.insert(QStringLiteral("QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES"), QStringLiteral("1"));
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    const QString cliRoot = root + QStringLiteral("-cli");
    env.insert(QStringLiteral("EVERYWHERE_TEST_REGISTRY_ROOT"), cliRoot);
    env.insert(QStringLiteral("EVERYWHERE_TEST_SHORTCUT_ROOT"), QDir::toNativeSeparators(home.filePath(QStringLiteral("shell"))));
    auto run = [&](const QStringList &args) {
        QProcess p;
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(home.path());
        QEventLoop loop;
        QObject::connect(&p, &QProcess::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        p.start(program, args);
        loop.exec();
        if (p.state() != QProcess::NotRunning) {
            p.kill();
            p.waitForFinished(5000);
            return -2;
        }
        const QString errors = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        if (!errors.isEmpty()) std::printf("  %s\n", qPrintable(errors));
        return p.exitCode();
    };
    {
        SingleInstance listener;
        const QString name = QStringLiteral("everywhere-url-%1").arg(QCoreApplication::applicationPid());
        QList<CommandLine> got;
        QObject::connect(&listener, &SingleInstance::received, [&](const CommandLine &r) { got << r; });
        const bool listens = listener.listen(name);
        run({QStringLiteral("-instance"), name, QStringLiteral("-url"), QStringLiteral("es:ext%3Atoml%20cargo")});
        for (int i = 0; i < 600 && got.isEmpty(); ++i) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            QThread::msleep(50);
        }
        const QString search = got.isEmpty() ? QStringLiteral("(nothing)") : got.first().search;
        if (search != QStringLiteral("ext:toml cargo")) std::printf("  -url: listening %d, search '%s'\n", listens, qPrintable(search));
        check(listens && !got.isEmpty() && got.first().hasSearch && search == QStringLiteral("ext:toml cargo"), "-url sets the search from an es: URL");
    }
    {
        const QStringList parts = {QStringLiteral("folder-context-menu"), QStringLiteral("url-protocol"), QStringLiteral("efu-association"),
                                   QStringLiteral("start-menu-shortcuts"), QStringLiteral("desktop-shortcut"), QStringLiteral("run-on-system-startup")};
        auto all = [&](const QString &form) {
            QStringList args;
            for (const QString &part : parts) args << QStringLiteral("-") + form.arg(part);
            return args;
        };
        // What the copy did, read from its key and folder.
        const QVariant own = qApp->property("everywhereRegistryRoot"), ownShortcuts = qApp->property("everywhereShortcutRoot");
        auto state = [&] {
            qApp->setProperty("everywhereRegistryRoot", cliRoot);
            qApp->setProperty("everywhereShortcutRoot", home.filePath(QStringLiteral("shell")));
            QStringList present;
            if (ShellIntegration::installed(Item::FolderMenu, program)) present << parts[0];
            if (ShellIntegration::installed(Item::UrlProtocol, program)) present << parts[1];
            if (ShellIntegration::installed(Item::EfuAssociation, program)) present << parts[2];
            if (same(ShellIntegration::shortcutTarget(ShellIntegration::shortcutPath(ShellIntegration::startMenuFolder())), program)) present << parts[3];
            if (same(ShellIntegration::shortcutTarget(ShellIntegration::shortcutPath(ShellIntegration::desktopFolder())), program)) present << parts[4];
            if (QSettings(ShellIntegration::runKey(), QSettings::NativeFormat).value(QStringLiteral("Everywhere")).toString().contains(QStringLiteral("--startup"))) present << parts[5];
            qApp->setProperty("everywhereRegistryRoot", own);
            qApp->setProperty("everywhereShortcutRoot", ownShortcuts);
            return present;
        };
        const int installed = run(all(QStringLiteral("install-current-user-%1")));
        const QStringList afterInstall = state();
        const bool remembered = QSettings(home.filePath(QStringLiteral("Roaming/Everywhere/Everywhere.ini")), QSettings::IniFormat).value(QStringLiteral("options/urlProtocol")).toBool();
        const int removed = run(all(QStringLiteral("uninstall-current-user-%1")));
        const QStringList afterRemove = state();
        const int again = run(all(QStringLiteral("install-%1")));
        const QStringList plain = state();
        run(all(QStringLiteral("uninstall-%1")));
        const QStringList plainGone = state();
        if (afterInstall != parts || !afterRemove.isEmpty() || plain != parts || !plainGone.isEmpty())
            std::printf("  install switches: exit %d, %d, %d; after install [%s], after uninstall [%s], plain [%s] then [%s]\n", installed, removed, again,
                        qPrintable(afterInstall.join(QLatin1Char(','))), qPrintable(afterRemove.join(QLatin1Char(','))), qPrintable(plain.join(QLatin1Char(','))), qPrintable(plainGone.join(QLatin1Char(','))));
        check(installed == 0 && afterInstall == parts && remembered, "the -install-current-user- switches add the folder menu, es: URLs, EFU files, the shortcuts and the sign-in entry, and Options keeps them");
        check(removed == 0 && afterRemove.isEmpty(), "and the -uninstall-current-user- switches take them out");
        check(again == 0 && plain == parts && plainGone.isEmpty(), "-install- and -uninstall- without current-user do the same for this user");
    }
    removeKey(cliRoot);
    removeKey(root);

    // Store settings and data in %APPDATA%: unticked, the settings go beside the program (portable-settings marks it), and
    // back when ticked again. A program folder and an %APPDATA% of the test's own.
    {
        QTemporaryDir place;
        const QString programDir = place.filePath(QStringLiteral("program")), appData = place.filePath(QStringLiteral("appdata")),
                      localData = place.filePath(QStringLiteral("local"));
        QDir().mkpath(programDir);
        QDir().mkpath(appData + QStringLiteral("/Everywhere"));
        QDir().mkpath(localData + QStringLiteral("/Everywhere"));
        {
            QFile index(localData + QStringLiteral("/Everywhere/index-manual.db"));
            if (index.open(QIODevice::WriteOnly)) index.write("index");
        }
        {
            QFile ini(appData + QStringLiteral("/Everywhere/Everywhere.ini"));
            if (ini.open(QIODevice::WriteOnly)) ini.write("[test]\nkept=1\n");
        }
        const QVariant ownProgram = qApp->property("everywhereProgramFolder"), ownAppData = qApp->property("everywhereAppData"),
                       ownLocal = qApp->property("everywhereLocalAppData");
        qApp->setProperty("everywhereProgramFolder", programDir);
        qApp->setProperty("everywhereAppData", appData);
        qApp->setProperty("everywhereLocalAppData", localData);
        auto applyStore = [&](bool inAppData) {
            OptionsDialog dialog(Options(), ctx.socket);
            auto *box = dialog.findChild<QCheckBox *>(QStringLiteral("generalStoreData"));
            const bool was = box && box->isEnabled() && box->isChecked();
            if (box) box->setChecked(inAppData);
            QCoreApplication::processEvents();
            if (auto *buttons = dialog.findChild<QDialogButtonBox *>()) buttons->button(QDialogButtonBox::Apply)->click();
            return was;
        };
        const bool startedInAppData = applyStore(false);
        const bool dataBeside = QFile::exists(programDir + QStringLiteral("/Everywhere/index-manual.db"));
        QFile::remove(localData + QStringLiteral("/Everywhere/index-manual.db"));
        const bool portable = QFile::exists(programDir + QStringLiteral("/portable-settings")) &&
                              QSettings(programDir + QStringLiteral("/Everywhere/Everywhere.ini"), QSettings::IniFormat).value(QStringLiteral("test/kept")).toInt() == 1;
        const bool shownBeside = !applyStore(true);
        const bool back = !QFile::exists(programDir + QStringLiteral("/portable-settings")) && QFile::exists(appData + QStringLiteral("/Everywhere/Everywhere.ini"));
        const bool dataBack = QFile::exists(localData + QStringLiteral("/Everywhere/index-manual.db")) && !QFile::exists(appData + QStringLiteral("/Everywhere/index-manual.db"));
        qApp->setProperty("everywhereProgramFolder", ownProgram);
        qApp->setProperty("everywhereAppData", ownAppData);
        qApp->setProperty("everywhereLocalAppData", ownLocal);
        check(dataBeside && dataBack, "and the index, journal and run history go with them, back to %LOCALAPPDATA%");
        if (!startedInAppData || !portable || !shownBeside || !back)
            std::printf("  store settings: started in APPDATA %d, moved beside %d, shown so %d, back %d\n", startedInAppData, portable, shownBeside, back);
        check(startedInAppData && portable && shownBeside && back, "Store settings and data in %APPDATA% moves the settings beside the program and back");
    }
    // -safe-mode, on the real platform (the offscreen one has no shell icons): the shell gives types icons of their own, and
    // with -safe-mode it is not asked.
    {
        auto icons = [&](const QStringList &more) {
            QProcess p;
            QProcessEnvironment real = env;
            real.remove(QStringLiteral("QT_QPA_PLATFORM"));
            p.setProcessEnvironment(real);
            p.setWorkingDirectory(home.path());
            QFile::remove(home.filePath(QStringLiteral("icons.txt")));
            p.start(program, QStringList{QStringLiteral("--dump-icons"), QStringLiteral("icons.txt")} + more);
            p.waitForFinished(60000);
            QFile out(home.filePath(QStringLiteral("icons.txt")));
            return out.open(QIODevice::ReadOnly) ? QString::fromUtf8(out.readAll()).trimmed() : QString();
        };
        const QString usual = icons({}), safe = icons({QStringLiteral("-safe-mode")});
        const int usualCount = usual.mid(6).toInt();
        if (usualCount < 3 || safe != QStringLiteral("icons=0")) std::printf("  -safe-mode: usually %s, safe %s\n", qPrintable(usual), qPrintable(safe));
        check(usual.startsWith(QLatin1String("icons=")) && usualCount >= 3 && safe == QStringLiteral("icons=0"),
              "-safe-mode does not ask the shell for icons");
    }
    // Show tray icon, on the real platform (the offscreen one of this test has no tray): a copy of the program turns it on and
    // off and says what the tray did.
    {
        QProcess p;
        QProcessEnvironment real = env;
        real.remove(QStringLiteral("QT_QPA_PLATFORM"));
        p.setProcessEnvironment(real);
        p.setWorkingDirectory(home.path());
        p.start(program, {QStringLiteral("--dump-tray"), QStringLiteral("tray.txt")});
        p.waitForFinished(60000);
        QFile out(home.filePath(QStringLiteral("tray.txt")));
        const QString said = out.open(QIODevice::ReadOnly) ? QString::fromUtf8(out.readAll()).trimmed() : QString();
        if (said.startsWith(QLatin1String("available=0"))) {
            std::printf("  (no system tray on this desktop: Show tray icon was not checked)\n");
        } else {
            if (said != QStringLiteral("available=1 shown=1 gone=1")) std::printf("  tray: %s\n", qPrintable(said));
            check(said == QStringLiteral("available=1 shown=1 gone=1"), "Show tray icon puts the icon in the system tray, and takes it away");
        }
    }
    // Options > Indexes: the database location, the per-user file name and the journal go to the backend's config file
    // (the test backend's own, under the test's %LOCALAPPDATA%), and its other lines stay.
    {
        const QString config = IndexPages::excludeConfigPath();
        auto read = [&] {
            QFile in(config);
            return in.open(QIODevice::ReadOnly) ? QString::fromUtf8(in.readAll()) : QString();
        };
        const QString before = read();
        QTemporaryDir place;
        auto applyIndexes = [&](const QString &location, bool multiUser, bool journal, const QString &size) {
            OptionsDialog dialog(Options(), ctx.socket);
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("indexesPage"));
            if (!page) return false;
            page->findChild<QLineEdit *>(QStringLiteral("databaseLocation"))->setText(location);
            page->findChild<QCheckBox *>(QStringLiteral("multiUserDatabase"))->setChecked(multiUser);
            page->findChild<QCheckBox *>(QStringLiteral("enableJournal"))->setChecked(journal);
            page->findChild<QLineEdit *>(QStringLiteral("journalSize"))->setText(size);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return false;
            apply->click();
            return true;
        };
        const QString folder = QDir::toNativeSeparators(place.path());
        const bool set = applyIndexes(folder, true, false, QStringLiteral("128"));
        const QString written = read();
        const bool cleared = applyIndexes(QString(), false, true, QStringLiteral("65536"));
        const QString after = read();
        const bool keptOthers = !before.contains(QLatin1String("etp-port")) || (written.contains(QLatin1String("etp-port")) && after.contains(QLatin1String("etp-port")));
        if (!set || !written.contains(QStringLiteral("database-location = ") + folder) || !written.contains(QLatin1String("multi-user-database = yes")) ||
            !written.contains(QLatin1String("journal = no")) || !written.contains(QLatin1String("journal-max-size = 128")))
            std::printf("  Indexes page wrote: %s\n", qPrintable(written));
        check(set && written.contains(QStringLiteral("database-location = ") + folder) && written.contains(QLatin1String("multi-user-database = yes")) && keptOthers,
              "the database location and multi-user file name go to the backend's config file");
        check(set && written.contains(QLatin1String("journal = no")) && written.contains(QLatin1String("journal-max-size = 128")), "Enable journal and its maximum size go to the backend's config file");
        check(cleared && !after.contains(QLatin1String("database-location")) && !after.contains(QLatin1String("journal")) && keptOthers,
              "and the defaults take their lines out again, keeping the others");
        // The fast sorts chosen on the page.
        auto applyFast = [&](bool on) {
            OptionsDialog dialog(Options(), ctx.socket);
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("indexesPage"));
            if (!page) return false;
            page->findChild<QCheckBox *>(QStringLiteral("fast:size"))->setChecked(on);
            page->findChild<QCheckBox *>(QStringLiteral("fast:date-modified"))->setChecked(on);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return false;
            apply->click();
            return true;
        };
        const bool fastSet = applyFast(true);
        const bool fastWritten = read().contains(QLatin1String("fast-sort = size, date-modified"));
        const bool fastCleared = applyFast(false) && !read().contains(QLatin1String("fast-sort"));
        check(fastSet && fastWritten && fastCleared, "the fast sorts chosen on the Indexes page go to the backend's config file, and come out again");
        // Index recent changes: off writes recent-changes = no and restarts the backend; on takes the line out.
        auto applyRecent = [&](bool on) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("indexesPage"));
            auto *box = page ? page->findChild<QCheckBox *>(QStringLiteral("indexRecentChanges")) : nullptr;
            if (!box || !box->isEnabled()) return -1;
            box->setChecked(on);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        const int recentOff = applyRecent(false);
        const bool recentWritten = read().contains(QLatin1String("recent-changes = no"));
        const int recentOn = applyRecent(true);
        const bool recentCleared = !read().contains(QLatin1String("recent-changes"));
        if (recentOff != 1 || !recentWritten || recentOn != 1 || !recentCleared) std::printf("  Index recent changes: off %d written %d on %d cleared %d\n", recentOff, recentWritten, recentOn, recentCleared);
        check(recentOff == 1 && recentWritten && recentOn == 1 && recentCleared,
              "Index recent changes goes to the backend's config file and restarts it, and back on takes the line out");
        // Index date created, date accessed and attributes: off writes the line, greys out the field's fast sort and
        // restarts the backend; on takes the line out again.
        auto applyFields = [&](bool on, bool *fastGreyed) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("indexesPage"));
            if (!page) return -1;
            for (const char *key : {"size", "date-modified", "date-created", "date-accessed", "attributes"}) {
                auto *box = page->findChild<QCheckBox *>(QStringLiteral("index:") + QLatin1String(key));
                if (!box || !box->isEnabled()) return -1;
                box->setChecked(on);
            }
            QCoreApplication::processEvents();
            auto *fast = page->findChild<QCheckBox *>(QStringLiteral("fast:date-created"));
            if (fastGreyed) *fastGreyed = fast && !fast->isEnabled();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        bool greyed = false;
        const int fieldsOff = applyFields(false, &greyed);
        const QString offText = read();
        const bool fieldsWritten = offText.contains(QLatin1String("index-date-created = no")) && offText.contains(QLatin1String("index-date-accessed = no")) &&
                                   offText.contains(QLatin1String("index-attributes = no"));
        const bool smallestWritten = offText.contains(QLatin1String("index-size = no")) && offText.contains(QLatin1String("index-date-modified = no"));
        const int fieldsOn = applyFields(true, nullptr);
        const bool fieldsCleared = !read().contains(QLatin1String("index-"));
        if (fieldsOff != 1 || !fieldsWritten || !greyed || fieldsOn != 1 || !fieldsCleared)
            std::printf("  Index fields: off %d written %d greyed %d on %d cleared %d\n", fieldsOff, fieldsWritten, greyed, fieldsOn, fieldsCleared);
        check(fieldsOff == 1 && fieldsWritten && greyed && fieldsOn == 1 && fieldsCleared,
              "Index date created, date accessed and attributes go to the backend's config file through Apply, grey out their fast sorts, and back on take the lines out");
        check(fieldsOff == 1 && smallestWritten && fieldsOn == 1 && fieldsCleared,
              "Index file size and Index date modified can be turned off too (the smallest memory recipe), and back on take the lines out");
    }
    // A copy of the program with portable-settings beside it keeps its settings there.
    {
        QTemporaryDir place;
        const QString copy = place.filePath(QStringLiteral("everywhere.exe"));
        QFile::copy(program, copy);
        { QFile marker(place.filePath(QStringLiteral("portable-settings"))); marker.open(QIODevice::WriteOnly); }
        QProcess p;
        QProcessEnvironment local = env;
        local.insert(QStringLiteral("EVERYWHERE_TEST_REGISTRY_ROOT"), root + QStringLiteral("-portable"));
        p.setProcessEnvironment(local);
        p.start(copy, {QStringLiteral("-install-current-user-efu-association")});
        p.waitForFinished(60000);
        QProcess places;
        places.setProcessEnvironment(local);
        places.start(copy, {QStringLiteral("--dump-places"), place.filePath(QStringLiteral("places.txt"))});
        places.waitForFinished(60000);
        QFile placesFile(place.filePath(QStringLiteral("places.txt")));
        const QString where = placesFile.open(QIODevice::ReadOnly) ? QString::fromUtf8(placesFile.readAll()) : QString();
        const QString folder = QDir::cleanPath(place.path());
        if (!where.contains(QStringLiteral("data=") + folder + QStringLiteral("/Everywhere"))) std::printf("  portable places: %s\n", qPrintable(where));
        check(where.contains(QStringLiteral("settings=") + folder + QStringLiteral("/Everywhere/Everywhere.ini"), Qt::CaseInsensitive) &&
                  where.contains(QStringLiteral("data=") + folder + QStringLiteral("/Everywhere"), Qt::CaseInsensitive),
              "a copy with portable-settings keeps its index and data beside it too");
        removeKey(root + QStringLiteral("-portable"));
        const bool beside = QSettings(place.filePath(QStringLiteral("Everywhere/Everywhere.ini")), QSettings::IniFormat).value(QStringLiteral("options/efuAssociation")).toBool();
        const bool notInAppData = !QSettings(home.filePath(QStringLiteral("Roaming/Everywhere/Everywhere.ini")), QSettings::IniFormat).value(QStringLiteral("options/efuAssociation")).toBool();
        check(beside && notInAppData, "a copy with portable-settings beside it keeps its settings in its own folder");
        // -app-data, -no-app-data and -config for one run, whatever portable-settings says.
        auto placesOf = [&](const QStringList &args) {
            const QString out = place.filePath(QStringLiteral("places-run.txt"));
            QFile::remove(out);
            QProcess run;
            run.setProcessEnvironment(local);
            run.start(copy, QStringList{QStringLiteral("--dump-places"), out} + args);
            run.waitForFinished(60000);
            QFile f(out);
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
        };
        const QString appData = QDir::cleanPath(QDir::fromNativeSeparators(local.value(QStringLiteral("APPDATA"))));
        const QString localData = QDir::cleanPath(QDir::fromNativeSeparators(local.value(QStringLiteral("LOCALAPPDATA"))));
        const QString inAppData = placesOf({QStringLiteral("-app-data")});
        if (!inAppData.contains(appData, Qt::CaseInsensitive)) std::printf("  -app-data places: %s\n", qPrintable(inAppData));
        check(!appData.isEmpty() && inAppData.contains(QStringLiteral("settings=") + appData + QStringLiteral("/Everywhere/Everywhere.ini"), Qt::CaseInsensitive) &&
                  inAppData.contains(QStringLiteral("data=") + localData + QStringLiteral("/Everywhere"), Qt::CaseInsensitive),
              "-app-data keeps settings and data in %APPDATA% for this run");
        QFile::remove(place.filePath(QStringLiteral("portable-settings")));
        const QString usual = placesOf({});
        const QString besideRun = placesOf({QStringLiteral("-no-app-data")});
        if (!besideRun.contains(folder, Qt::CaseInsensitive)) std::printf("  -no-app-data places: %s\n", qPrintable(besideRun));
        check(usual.contains(QStringLiteral("settings=") + appData, Qt::CaseInsensitive) &&
                  besideRun.contains(QStringLiteral("settings=") + folder + QStringLiteral("/Everywhere/Everywhere.ini"), Qt::CaseInsensitive) &&
                  besideRun.contains(QStringLiteral("data=") + folder + QStringLiteral("/Everywhere"), Qt::CaseInsensitive),
              "-no-app-data keeps settings and data beside the program for this run");
        const QString custom = folder + QStringLiteral("/custom settings.ini");
        const QString configured = placesOf({QStringLiteral("-config"), custom});
        QProcess written;
        QProcessEnvironment configEnv = local;
        configEnv.insert(QStringLiteral("EVERYWHERE_TEST_REGISTRY_ROOT"), root + QStringLiteral("-config"));
        written.setProcessEnvironment(configEnv);
        written.start(copy, {QStringLiteral("-config"), custom, QStringLiteral("-install-current-user-efu-association")});
        written.waitForFinished(60000);
        removeKey(root + QStringLiteral("-config"));
        const bool inCustom = QSettings(custom, QSettings::IniFormat).value(QStringLiteral("options/efuAssociation")).toBool();
        if (!configured.contains(custom, Qt::CaseInsensitive) || !inCustom) std::printf("  -config: places %s, written %d\n", qPrintable(configured), inCustom);
        check(configured.contains(QStringLiteral("settings=") + custom, Qt::CaseInsensitive) && inCustom, "-config uses that settings file for this run");
        // -no-policy: Everywhere reads no group policies, so there is nothing to ignore; the switch is taken and the run goes on.
        check(placesOf({QStringLiteral("-no-policy")}).contains(QStringLiteral("settings=")), "-no-policy is accepted (no group policies are read)");
    }
    // The setup switches, on copies with folders of their own.
    {
        check(SelfInstall::languageForId(1031) == QStringLiteral("de_DE") && SelfInstall::languageForId(1033) == QStringLiteral("en_US") &&
                  SelfInstall::languageForId(9242) == QStringLiteral("sr_Latn_RS") && SelfInstall::languageForId(0).isEmpty(),
              "Everything's language ids are language codes here");
        const QString release = QFileInfo(program).absolutePath();
        const QStringList files = SelfInstall::programFiles(release);
        const bool noLeftovers = std::none_of(files.begin(), files.end(), [](const QString &f) { return f.endsWith(QLatin1String(".o")) || f.endsWith(QLatin1String(".cpp")); });
        check(files.contains(QStringLiteral("everywhere.exe")) && files.contains(QStringLiteral("everywhered.exe")) && files.contains(QStringLiteral("es.exe")) && noLeftovers,
              "the program's files are its programs and libraries, without build leftovers");
        QTemporaryDir setup;
        const QString base = QDir::cleanPath(setup.path());
        QProcessEnvironment mine = env;
        mine.insert(QStringLiteral("APPDATA"), QDir::toNativeSeparators(base + QStringLiteral("/Roaming")));
        mine.insert(QStringLiteral("LOCALAPPDATA"), QDir::toNativeSeparators(base + QStringLiteral("/Local")));
        mine.insert(QStringLiteral("EVERYWHERE_TEST_SHORTCUT_ROOT"), QDir::toNativeSeparators(base + QStringLiteral("/shell")));
        mine.insert(QStringLiteral("EVERYWHERE_TEST_REGISTRY_ROOT"), root + QStringLiteral("-setup"));
        const QString instance = QStringLiteral("everywhere-wt-setup-%1").arg(QCoreApplication::applicationPid());
        auto run = [&](const QString &exe, const QStringList &args) {
            QProcess p;
            p.setProcessEnvironment(mine);
            p.setWorkingDirectory(base);
            p.setProcessChannelMode(QProcess::MergedChannels);
            p.start(exe, args);
            if (!p.waitForFinished(120000)) p.kill();
            const QString said = QString::fromLocal8Bit(p.readAll()).trimmed();
            if (p.exitCode() != 0) std::printf("  %s: exit %d %s\n", qPrintable(args.join(QLatin1Char(' '))), p.exitCode(), qPrintable(said));
            return p.exitCode();
        };
        auto waitFor = [](const std::function<bool()> &done) {
            for (int i = 0; i < 150 && !done(); ++i) QThread::msleep(200);
            return done();
        };
        // -install with a settings file, a language and options for the copy, which is started there.
        const QString given = base + QStringLiteral("/given.ini");
        {
            QSettings s(given, QSettings::IniFormat);
            s.setValue(QStringLiteral("options/titleFormat"), QStringLiteral("from given"));
        }
        const QString target = base + QStringLiteral("/Installed Here");
        const QString placesFile = base + QStringLiteral("/installed-places.txt");
        const int installed = run(program, {QStringLiteral("-instance"), instance, QStringLiteral("-install"), target, QStringLiteral("-install-config"), given,
                                            QStringLiteral("-install-language"), QStringLiteral("1031"), QStringLiteral("-install-options"),
                                            QStringLiteral("--dump-places \"%1\"").arg(QDir::toNativeSeparators(placesFile))});
        const bool started = waitFor([&] { return QFileInfo(placesFile).size() > 0; });
        QFile placesIn(placesFile);
        const QString places = placesIn.open(QIODevice::ReadOnly) ? QString::fromUtf8(placesIn.readAll()) : QString();
        const QString settingsFile = base + QStringLiteral("/Roaming/Everywhere/Everywhere.ini");
        const QSettings installedSettings(settingsFile, QSettings::IniFormat);
        const bool copied = QFileInfo(target + QStringLiteral("/everywhere.exe")).isFile() && QFileInfo(target + QStringLiteral("/everywhered.exe")).isFile() &&
                            !QFileInfo::exists(target + QStringLiteral("/main.o"));
        check(installed == 0 && copied, "-install copies the program to that folder");
        if (!started || !places.contains(settingsFile, Qt::CaseInsensitive)) std::printf("  -install-options: started %d, places %s\n", started, qPrintable(places));
        check(started && places.contains(QStringLiteral("settings=") + settingsFile, Qt::CaseInsensitive), "-install-options are what the installed copy is started with");
        check(installedSettings.value(QStringLiteral("options/titleFormat")).toString() == QStringLiteral("from given"), "-install-config gives the installed copy that settings file");
        check(installedSettings.value(QStringLiteral("options/language")).toString() == QStringLiteral("de_DE"), "-install-language sets the installed copy's language");
        // -uninstall <path>: the copy's shortcut goes, and its files.
        run(target + QStringLiteral("/everywhere.exe"), {QStringLiteral("-install-current-user-desktop-shortcut")});
        const QString link = ShellIntegration::shortcutPath(base + QStringLiteral("/shell/Desktop"));
        const bool linked = QFileInfo(link).isFile();
        const int removed = run(program, {QStringLiteral("-instance"), instance, QStringLiteral("-uninstall"), target});
        if (!linked || QFileInfo::exists(link) || QFileInfo::exists(target)) std::printf("  -uninstall: linked %d, link left %d, folder left %d\n", linked, QFileInfo::exists(link), QFileInfo::exists(target));
        check(linked && removed == 0 && !QFileInfo::exists(link) && !QFileInfo::exists(target), "-uninstall takes the program and its shortcuts out of that folder");
        // -uninstall alone: the program's own folder, once it has exited.
        const QString second = base + QStringLiteral("/Second");
        QFile::remove(placesFile);
        run(program, {QStringLiteral("-instance"), instance, QStringLiteral("-install"), second, QStringLiteral("-install-options"),
                      QStringLiteral("--dump-places \"%1\"").arg(QDir::toNativeSeparators(placesFile))});
        waitFor([&] { return QFileInfo(placesFile).size() > 0; });
        const bool secondThere = QFileInfo(second + QStringLiteral("/everywhere.exe")).isFile();
        const int self = run(second + QStringLiteral("/everywhere.exe"), {QStringLiteral("-instance"), instance, QStringLiteral("-uninstall")});
        const bool selfGone = waitFor([&] { return !QFileInfo::exists(second); });
        if (!secondThere || !selfGone) std::printf("  -uninstall alone: installed %d, gone %d\n", secondThere, selfGone);
        check(secondThere && self == 0 && selfGone, "-uninstall with no folder takes the program out of its own folder");
        // -uninstall-user: this user's settings and data.
        QDir().mkpath(base + QStringLiteral("/Local/Everywhere"));
        QFile(base + QStringLiteral("/Local/Everywhere/runs.db")).open(QIODevice::WriteOnly);
        const bool hadUser = QFileInfo::exists(settingsFile) && QFileInfo::exists(base + QStringLiteral("/Local/Everywhere/runs.db"));
        const int user = run(program, {QStringLiteral("-instance"), instance, QStringLiteral("-uninstall-user")});
        check(hadUser && user == 0 && !QFileInfo::exists(base + QStringLiteral("/Roaming/Everywhere")) && !QFileInfo::exists(base + QStringLiteral("/Local/Everywhere")) &&
                  QFileInfo::exists(base + QStringLiteral("/Roaming")),
              "-uninstall-user removes this user's settings and data");
        removeKey(root + QStringLiteral("-setup"));
    }
#endif
}

// Options > HTTP Server and ETP/FTP Server: what the pages write to the backend's config file (the test backend's own),
// and that Apply asks for the backend to restart with it. The servers' own behavior is checked by the backend's tests.
void section68(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    // Check for updates: versions compared part by part, the latest release read from GitHub's answer (here a server of
    // the test's own), and Everything's switches turn the option on and off.
    {
        check(UpdateCheck::isNewer(QStringLiteral("v1.2.10"), QStringLiteral("1.2.9")) && !UpdateCheck::isNewer(QStringLiteral("1.2"), QStringLiteral("1.2.0")) &&
                  !UpdateCheck::isNewer(QStringLiteral("v0.9"), QStringLiteral("1.0")) && UpdateCheck::isNewer(QStringLiteral("1.0.1-rc1"), QStringLiteral("1.0")) &&
                  UpdateCheck::isNewer(QStringLiteral("0.1"), QString()) && !UpdateCheck::isNewer(QStringLiteral("draft"), QStringLiteral("1.0")),
              "release versions are compared part by part");
        QTcpServer server;
        QByteArray tag = "v99.0.0";
        QObject::connect(&server, &QTcpServer::newConnection, [&] {
            while (QTcpSocket *client = server.nextPendingConnection()) {
                QObject::connect(client, &QTcpSocket::readyRead, client, [client, &tag] {
                    client->readAll();
                    const QByteArray body = "{\"tag_name\":\"" + tag + "\",\"draft\":false,\"prerelease\":false}";
                    client->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    client->disconnectFromHost();
                });
                QObject::connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            }
        });
        const bool listening = server.listen(QHostAddress::LocalHost, 0);
        const QByteArray was = qgetenv("EVERYWHERE_UPDATE_URL");
        qputenv("EVERYWHERE_UPDATE_URL", QStringLiteral("http://127.0.0.1:%1/latest").arg(server.serverPort()).toUtf8());
        auto ask = [&](const QString &current) {
            QString found = QStringLiteral("(no answer)");
            QEventLoop loop;
            UpdateCheck::check(&ctx.window, current, [&](const QString &newer) {
                found = newer;
                loop.quit();
            });
            QTimer::singleShot(15000, &loop, &QEventLoop::quit);
            loop.exec();
            return found;
        };
        const QString newer = ask(QStringLiteral("1.0.0"));
        tag = "v0.5.0";
        const QString none = ask(QStringLiteral("1.0.0"));
        if (was.isEmpty()) qunsetenv("EVERYWHERE_UPDATE_URL");
        else qputenv("EVERYWHERE_UPDATE_URL", was);
        if (newer != QStringLiteral("99.0.0") || !none.isEmpty()) std::printf("  update check: listening %d, newer '%s', older '%s'\n", listening, qPrintable(newer), qPrintable(none));
        check(listening && newer == QStringLiteral("99.0.0") && none.isEmpty(), "Check for updates finds a newer release, and says nothing when there is none");
        ctx.window.applyActions({QStringLiteral("enable-update-notification")});
        const bool turnedOn = ctx.window.options().checkUpdates;
        ctx.window.applyActions({QStringLiteral("disable-update-notification")});
        check(turnedOn && !ctx.window.options().checkUpdates && !Options::load().checkUpdates, "-enable-update-notification and -disable-update-notification set Check for updates on startup");
    }
#ifndef Q_OS_WIN
    // A date with the year last is read as this account's locale writes dates: the C library says how it writes April 3.
    {
        std::tm april = {};
        april.tm_year = 126;
        april.tm_mon = 3;
        april.tm_mday = 3;
        april.tm_wday = 5;
        char text[64] = {};
        std::strftime(text, sizeof text, "%x", &april);
        const QStringList parts = QString::fromLocal8Bit(text).split(QRegularExpression(QStringLiteral("\\D+")), Qt::SkipEmptyParts);
        april.tm_mday = 4;
        std::strftime(text, sizeof text, "%x", &april);
        const QStringList next = QString::fromLocal8Bit(text).split(QRegularExpression(QStringLiteral("\\D+")), Qt::SkipEmptyParts);
        // The part that changed with the day comes first or it does not.
        const bool dayFirst = parts.value(0) != next.value(0);
        ev::Client client(ctx.socket);
        auto count = [&](const QString &query) {
            ev::Results found;
            QString why;
            return client.search(query, ev::Fresh, ev::SortName, 0, 0, 0, &found, &why) ? qint64(found.total) : qint64(-1);
        };
        const qint64 march = count(QStringLiteral("dm:2026-03-04")), aprilCount = count(QStringLiteral("dm:2026-04-03")), asked = count(QStringLiteral("dm:3/4/2026"));
        std::printf("  dm:3/4/2026 finds %lld, March 4 %lld, April 3 %lld, the day %s\n", static_cast<long long>(asked), static_cast<long long>(march),
                    static_cast<long long>(aprilCount), dayFirst ? "first" : "second");
        check(asked >= 0 && asked == (dayFirst ? aprilCount : march), "on Linux 3/4/2026 is April 3 where the locale writes the day first, and March 4 elsewhere");
    }
    // On Linux the pages change the service's file as the administrator (pkexec es -set-server-settings, asked when
    // applied, so not here): the fields can be edited, but the service never sends files, so download stays off.
    if (!QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty()) {
        OptionsDialog dialog(Options(), ctx.socket);
        QWidget *http = dialog.findChild<QWidget *>(QStringLiteral("httpPage")), *etp = dialog.findChild<QWidget *>(QStringLiteral("etpPage"));
        auto *enabled = http ? http->findChild<QCheckBox *>(QStringLiteral("httpEnabled")) : nullptr;
        auto *download = etp ? etp->findChild<QCheckBox *>(QStringLiteral("etpDownload")) : nullptr;
        auto *log = http ? http->findChild<QLineEdit *>(QStringLiteral("httpLog")) : nullptr;
        check(http && etp && http->property("serverEditable").toBool() && enabled && enabled->isEnabled() && download && !download->isEnabled() &&
                  !download->isChecked() && log && log->placeholderText() == QStringLiteral("/var/lib/everywhere/http.log"),
              "on Linux the server pages can be changed by an administrator, file download stays off, and logs go to the service's folder");
        // Options > Indexes: the fields and fast sorts go to the service's file through the same administrator route. A
        // program of the test's own stands in for pkexec and records the command and the lines it was given.
        QTemporaryDir scratch;
        const QString adminLog = scratch.filePath(QStringLiteral("admin.log")), runner = scratch.filePath(QStringLiteral("admin.sh"));
        QFile script(runner);
        if (script.open(QIODevice::WriteOnly)) {
            script.write(QStringLiteral("#!/bin/sh\nshift\n{ echo \"$@\"; cat; } > '%1'\n").arg(adminLog).toUtf8());
            script.close();
            script.setPermissions(script.permissions() | QFileDevice::ExeUser);
        }
        qputenv("EVERYWHERE_TEST_ADMIN_COMMAND", runner.toUtf8());
        QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("indexesPage"));
        QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
        auto given = [&](const std::function<void()> &change) {
            QFile::remove(adminLog);
            change();
            QCoreApplication::processEvents();
            if (!apply->isEnabled()) return QString();
            apply->click();
            QFile in(adminLog);
            return in.open(QIODevice::ReadOnly) ? QString::fromUtf8(in.readAll()) : QString();
        };
        const QString dated = given([&] {
            etp->findChild<QLineEdit *>(QStringLiteral("etpUser"))->setText(QStringLiteral("someone"));
            etp->findChild<QLineEdit *>(QStringLiteral("etpPassword"))->setText(QStringLiteral("pw"));
            auto *dates = etp->findChild<QComboBox *>(QStringLiteral("etpDates"));
            dates->setCurrentIndex(dates->findData(QStringLiteral("month-first")));
        });
        const QString undated = given([&] { etp->findChild<QComboBox *>(QStringLiteral("etpDates"))->setCurrentIndex(0); });
        if (!dated.contains(QLatin1String("etp-dates"))) std::printf("  server lines: %s\n", qPrintable(dated));
        check(dated.startsWith(QLatin1String("-set-server-settings")) && dated.contains(QLatin1String("etp-dates = month-first\n")) && !undated.isEmpty() &&
                  !undated.contains(QLatin1String("etp-dates")),
              "a server page gives how dates in searches are read to the administrator command, and nothing for the system's way");
        auto box = [&](const char *name) { return page->findChild<QCheckBox *>(QString::fromLatin1(name)); };
        const QStringList names = {QStringLiteral("size"), QStringLiteral("extension"), QStringLiteral("date-modified"), QStringLiteral("date-created"),
                                   QStringLiteral("date-accessed"), QStringLiteral("attributes")};
        const QString one = given([&] {
            box("index:date-accessed")->setChecked(false);
            box("fast:extension")->setChecked(false);
        });
        const bool greyed = !box("fast:date-accessed")->isEnabled();
        const QString none = given([&] { for (const QString &name : names) page->findChild<QCheckBox *>(QStringLiteral("fast:") + name)->setChecked(false); });
        const QString back = given([&] {
            box("index:date-accessed")->setChecked(true);
            for (const QString &name : names) page->findChild<QCheckBox *>(QStringLiteral("fast:") + name)->setChecked(true);
        });
        // The journal and the recent changes, on the same page.
        auto *size = page->findChild<QLineEdit *>(QStringLiteral("journalSize"));
        const QString quiet = given([&] {
            box("enableJournal")->setChecked(false);
            box("indexRecentChanges")->setChecked(false);
            size->setText(QStringLiteral("128"));
        });
        const QString loud = given([&] {
            box("enableJournal")->setChecked(true);
            box("indexRecentChanges")->setChecked(true);
            size->setText(QStringLiteral("65536"));
        });
        // Options > Properties: the list, the folder, file and size settings, and what is Windows' own.
        QWidget *props = dialog.findChild<QWidget *>(QStringLiteral("propertiesPage"));
        auto *listed = props->findChild<QListWidget *>(QStringLiteral("propIndexed"));
        const int all = listed->count();
        const QString limits = given([&] {
            props->findChild<QLineEdit *>(QStringLiteral("propExcludeFolders"))->setText(QStringLiteral("/home/*/old"));
            props->findChild<QLineEdit *>(QStringLiteral("propOnlyFiles"))->setText(QStringLiteral("*.mp3;*.flac"));
            props->findChild<QSpinBox *>(QStringLiteral("propMaxSize"))->setValue(64);
        });
        const QString two = given([&] {
            while (listed->count() > 2) delete listed->item(2);
            listed->setCurrentRow(1);
            props->findChild<QCheckBox *>(QStringLiteral("propFolders"))->setChecked(false);
        });
        // Options > File Lists: a list added goes to the same command, with a changed Properties page in one go.
        auto *lists = dialog.findChild<QListWidget *>(QStringLiteral("extraFileLists"));
        const int had = lists->count();
        const QString listGiven = given([&] { lists->addItem(QStringLiteral("/mnt/backup/disk 1.efu")); });
        const QString bothGiven = given([&] {
            delete lists->takeItem(had);
            props->findChild<QSpinBox *>(QStringLiteral("propMaxSize"))->setValue(65);
        });
        check(listGiven.startsWith(QStringLiteral("-set-store-settings file-list\n")) && listGiven.endsWith(QStringLiteral("file-list = /mnt/backup/disk 1.efu\n")) &&
                  bothGiven.section(QLatin1Char('\n'), 0, 0).endsWith(QStringLiteral(" properties-exclude-files file-list")) && !bothGiven.contains(QStringLiteral("disk 1.efu")) &&
                  dialog.findChild<QPushButton *>(QStringLiteral("extraFileListAdd"))->isEnabled(),
              "on Linux the File Lists page gives the lists in the index to the administrator command, together with a changed Properties page");
        qunsetenv("EVERYWHERE_TEST_ADMIN_COMMAND");
        const QString propsCommand = QStringLiteral("-set-store-settings indexed-properties property-folders property-no-files properties-max-size properties-only-folders "
                                                    "properties-exclude-folders properties-only-files properties-exclude-files\n");
        const QString limitLines = QStringLiteral("properties-exclude-folders = /home/*/old\nproperties-only-files = *.mp3;*.flac\nproperties-max-size = 64\n");
        const QStringList titles = IndexPages::propertyTitles();
        const QString listLines = QStringLiteral("indexed-properties = %1; %2\nproperty-folders = %1\n").arg(titles.value(0), titles.value(1));
        if (limits != propsCommand + limitLines || two != propsCommand + limitLines + listLines) std::printf("  limits: %s\n  two: %s\n", qPrintable(limits), qPrintable(two));
        check(all == titles.size() && limits == propsCommand + limitLines,
              "on Linux the Properties page lists every property and gives the folder, file and size settings to the administrator command");
        check(two == propsCommand + limitLines + listLines, "and a shorter list, with the properties kept for folders");
        auto off = [&](const char *name) { return !props->findChild<QCheckBox *>(QString::fromLatin1(name))->isEnabled(); };
        check(off("propSkipNotIndexed") && off("propSkipRecall") && off("propFastSort") && props->findChild<QCheckBox *>(QStringLiteral("propFastSort"))->isChecked(),
              "what only Windows files have cannot be set there, and Fast sort shows as always on");
        const QString command = QStringLiteral("-set-store-settings journal journal-max-size recent-changes fast-sort index-date-created index-date-accessed index-attributes index-size index-date-modified\n");
        if (one.isEmpty() || none.isEmpty() || back != command) std::printf("  one: %s\n  none: %s\n  back: %s\n", qPrintable(one), qPrintable(none), qPrintable(back));
        check(one == command + QStringLiteral("index-date-accessed = no\nfast-sort = size, date-modified, date-created, attributes\n") && greyed &&
                  none == command + QStringLiteral("index-date-accessed = no\nfast-sort = none\n"),
              "on Linux the Indexes page gives the fields left out and the fast sorts chosen to the administrator command, and greys out a left-out field's fast sort");
        check(quiet == command + QStringLiteral("recent-changes = no\njournal = no\njournal-max-size = 128\n") && loud == command,
              "on Linux the journal, its largest size and the recent changes go to the administrator command, and their defaults take the lines out");
        check(back == command, "and all of them back on leaves no such line in the service's file");
    } else {
        std::printf("  (pkexec is not installed: the server pages only show the service's file)\n");
    }
#else
    const QString config = IndexPages::excludeConfigPath();
    auto read = [&] {
        QFile in(config);
        return in.open(QIODevice::ReadOnly) ? QString::fromUtf8(in.readAll()) : QString();
    };
    const QString original = read();
    QTemporaryDir place;
    const QString log = QDir::toNativeSeparators(place.filePath(QStringLiteral("http.log"))), home = QDir::toNativeSeparators(place.path());
    // Changes a page, applies, and says whether the backend was asked to restart.
    auto applyPage = [&](const QString &prefix, const std::function<void(QWidget *)> &set) {
        OptionsDialog dialog(Options(), ctx.socket);
        int restarts = 0;
        QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
        QWidget *page = dialog.findChild<QWidget *>(prefix + QStringLiteral("Page"));
        if (!page) return -1;
        set(page);
        QCoreApplication::processEvents();
        QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
        if (!apply->isEnabled()) return -2;
        apply->click();
        return restarts;
    };
    const int httpOn = applyPage(QStringLiteral("http"), [&](QWidget *page) {
        page->findChild<QCheckBox *>(QStringLiteral("httpEnabled"))->setChecked(true);
        page->findChild<QSpinBox *>(QStringLiteral("httpPort"))->setValue(18666);
        page->findChild<QLineEdit *>(QStringLiteral("httpUser"))->setText(QStringLiteral("web"));
        page->findChild<QLineEdit *>(QStringLiteral("httpPassword"))->setText(QStringLiteral("pw"));
        page->findChild<QCheckBox *>(QStringLiteral("httpLogOn"))->setChecked(true);
        page->findChild<QLineEdit *>(QStringLiteral("httpLog"))->setText(log);
        page->findChild<QSpinBox *>(QStringLiteral("httpLogMax"))->setValue(128);
        page->findChild<QLineEdit *>(QStringLiteral("httpHome"))->setText(home);
        page->findChild<QLineEdit *>(QStringLiteral("httpDefaultPage"))->setText(QStringLiteral("index.html"));
        auto *dates = page->findChild<QComboBox *>(QStringLiteral("httpDates"));
        dates->setCurrentIndex(dates->findData(QStringLiteral("day-first")));
    });
    const QString on = read();
    const QString hash = QString::fromLatin1(QCryptographicHash::hash("pw", QCryptographicHash::Sha256).toHex());
    const bool written = on.contains(QLatin1String("http-port = 18666")) && on.contains(QLatin1String("http-enabled = yes")) && on.contains(QLatin1String("http-user = web")) &&
                         on.contains(QStringLiteral("http-password-sha256 = ") + hash) && on.contains(QStringLiteral("http-log = ") + log) &&
                         on.contains(QLatin1String("http-log-max-size = 128")) && on.contains(QStringLiteral("http-home = ") + home) && on.contains(QLatin1String("http-default-page = index.html"));
    if (httpOn != 1 || !written) std::printf("  HTTP page (%d): %s\n", httpOn, qPrintable(on));
    check(httpOn == 1 && written, "the HTTP Server page writes the port, login, log and home folder to the backend's config file and restarts the index");
    check(on.contains(QLatin1String("http-dates = day-first")) && !on.contains(QLatin1String("etp-dates")), "and how dates in a browser's searches are read, when that is not the system's way");
    check(on.contains(QLatin1String("etp-port")) && !on.contains(QLatin1String("etp-enabled")), "and leaves the ETP server's lines alone");
    // Off keeps the settings for next time; the password stays as its hash without being typed again.
    const int httpOff = applyPage(QStringLiteral("http"), [](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("httpEnabled"))->setChecked(false); });
    const QString off = read();
    check(httpOff == 1 && off.contains(QLatin1String("http-enabled = no")) && off.contains(QLatin1String("http-port = 18666")) && off.contains(QStringLiteral("http-password-sha256 = ") + hash),
          "Enable HTTP server off turns the page off and keeps its settings");
    // ETP: off and on again, and refused without a password.
    const int etpOff = applyPage(QStringLiteral("etp"), [](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("etpEnabled"))->setChecked(false); });
    const bool etpWasOff = read().contains(QLatin1String("etp-enabled = no"));
    const int etpOn = applyPage(QStringLiteral("etp"), [](QWidget *page) {
        page->findChild<QCheckBox *>(QStringLiteral("etpEnabled"))->setChecked(true);
        page->findChild<QLineEdit *>(QStringLiteral("etpWelcome"))->setText(QStringLiteral("Hello%nfrom %v"));
    });
    const QString etp = read();
    check(etpOff == 1 && etpWasOff && etpOn == 1 && etp.contains(QLatin1String("etp-enabled = yes")) && etp.contains(QLatin1String("etp-welcome = Hello%nfrom %v")) &&
              etp.contains(QLatin1String("etp-password-sha256")),
          "the ETP/FTP Server page turns the server off and on and sets its welcome message");
    {
        OptionsDialog dialog(Options(), ctx.socket);
        QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("etpPage"));
        page->findChild<QLineEdit *>(QStringLiteral("etpUser"))->clear();
        QString why;
        check(!ServerPages::apply(&dialog, &why) && !why.isEmpty() && read() == etp, "an ETP/FTP server without a username and password is refused");
    }
    // Allow file download: the window's own backend runs as the user, so it may send files (decision 0007).
    {
        const int downloadOn = applyPage(QStringLiteral("etp"), [](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("etpDownload"))->setChecked(true); });
        const int httpDownloadOn = applyPage(QStringLiteral("http"), [](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("httpDownload"))->setChecked(true); });
        const QString withDownload = read();
        const int downloadOff = applyPage(QStringLiteral("etp"), [](QWidget *page) { page->findChild<QCheckBox *>(QStringLiteral("etpDownload"))->setChecked(false); });
        const QString without = read();
        check(downloadOn == 1 && httpDownloadOn == 1 && withDownload.contains(QLatin1String("etp-allow-file-download = yes")) &&
                  withDownload.contains(QLatin1String("http-allow-file-download = yes")) && downloadOff == 1 &&
                  !without.contains(QLatin1String("etp-allow-file-download")) && without.contains(QLatin1String("http-allow-file-download = yes")),
              "Allow file download on the HTTP and ETP/FTP Server pages goes to the backend's config file, and off takes it out");
    }
    // Options > Indexes > Folders and File Lists: the folders and lists read into the index.
    {
        const QString folder = QDir::toNativeSeparators(place.filePath(QStringLiteral("more"))), list = QDir::toNativeSeparators(place.filePath(QStringLiteral("a.efu")));
        auto applyExtra = [&](bool add) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            auto *folders = dialog.findChild<QListWidget *>(QStringLiteral("extraFolders"));
            auto *lists = dialog.findChild<QListWidget *>(QStringLiteral("extraFileLists"));
            if (!folders || !lists) return -1;
            if (add) {
                auto *item = new QListWidgetItem(folder, folders);
                item->setData(Qt::UserRole + 1, true);
                item->setData(Qt::UserRole + 2, 0);
                folders->setCurrentItem(item);
                dialog.findChild<QCheckBox *>(QStringLiteral("extraFolderMonitor"))->setChecked(false);
                dialog.findChild<QRadioButton *>(QStringLiteral("extraFolderEvery"))->setChecked(true);
                dialog.findChild<QSpinBox *>(QStringLiteral("extraFolderMinutes"))->setValue(30);
                dialog.findChild<QSpinBox *>(QStringLiteral("extraFolderBuffer"))->setValue(256);
                dialog.findChild<QCheckBox *>(QStringLiteral("extraFolderRescanFull"))->setChecked(false);
                dialog.findChild<QCheckBox *>(QStringLiteral("extraFolderFast"))->setChecked(true);
                lists->addItem(list);
            } else {
                folders->clear();
                lists->clear();
            }
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        const int added = applyExtra(true);
        const QString with = read();
        const int removed = applyExtra(false);
        const QString without = read();
        if (added != 1 || !with.contains(QStringLiteral("folder = %1 | no-monitor | rescan 30").arg(folder))) std::printf("  Folders page (%d): %s\n", added, qPrintable(with));
        check(added == 1 && with.contains(QStringLiteral("folder = %1 | no-monitor | rescan 30").arg(folder)) && with.contains(QStringLiteral("file-list = ") + list),
              "the Folders and File Lists pages add a folder, its monitoring and rescan, and a file list to the index's settings");
        check(added == 1 && with.contains(QStringLiteral("folder = %1 | no-monitor | rescan 30 | buffer 256 | no-rescan-on-full | fast-rescan").arg(folder)),
              "the Folders page saves a folder's buffer size, Rescan on full buffer and Fast rescan");
        const bool gone = !without.contains(QRegularExpression(QStringLiteral("^(folder|file-list) ="), QRegularExpression::MultilineOption));
        if (removed != 1 || !gone) std::printf("  Folders page removal (%d): %s\n", removed, qPrintable(without));
        check(removed == 1 && gone, "and removing them takes their lines out");
        {
            OptionsDialog dialog(Options(), ctx.socket);
            dialog.show();
            auto *folders = dialog.findChild<QWidget *>(QStringLiteral("extraFoldersBox"));
            auto *stack = dialog.findChild<QStackedWidget *>();
            for (QWidget *page = folders; page && stack; page = page->parentWidget())
                if (stack->indexOf(page) >= 0) { stack->setCurrentWidget(page); break; }
            for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
            QStringList squashed;
            for (QWidget *control : folders->findChildren<QWidget *>())
                if (control->isVisible() && (qobject_cast<QAbstractButton *>(control) || qobject_cast<QComboBox *>(control)) && control->height() < control->minimumSizeHint().height())
                    squashed << QStringLiteral("%1 %2 of %3").arg(control->objectName()).arg(control->height()).arg(control->minimumSizeHint().height());
            if (!squashed.isEmpty()) std::printf("  %s; the stack %d of %d, the page %d (for its width %d)\n", qPrintable(squashed.join(QStringLiteral(", "))), stack->height(), stack->minimumSizeHint().height(), stack->currentWidget()->minimumSizeHint().height(), stack->currentWidget()->heightForWidth(stack->width()));
            check(squashed.isEmpty(), "every control of the Folders page has its full height; the page scrolls");
        }
        // Add Custom..., Index subfolders, a day and an hour, and Rescan Now.
        const QString typed = QStringLiteral("Q:\\not there"), start = read();
        QString custom;
        bool refused = false, shown = false, asked = false;
        for (const bool first : {true, false}) {
            OptionsDialog dialog(Options(), ctx.socket);
            QStringList mounts;
            QObject::connect(&dialog, &OptionsDialog::rescanMountRequested, [&](const QString &path) { mounts << path; });
            auto *folders = dialog.findChild<QListWidget *>(QStringLiteral("extraFolders"));
            auto *at = dialog.findChild<QRadioButton *>(QStringLiteral("extraFolderAt"));
            auto *day = dialog.findChild<QComboBox *>(QStringLiteral("extraFolderAtDay")), *hour = dialog.findChild<QComboBox *>(QStringLiteral("extraFolderAtHour"));
            auto *subfolders = dialog.findChild<QCheckBox *>(QStringLiteral("extraFolderSubfolders"));
            auto *add = dialog.findChild<QPushButton *>(QStringLiteral("extraFolderAddCustom")), *now = dialog.findChild<QPushButton *>(QStringLiteral("extraFolderRescanNow"));
            if (!folders || !at || !day || !hour || !subfolders || !add || !now) break;
            if (first) {
                QTimer::singleShot(0, [&] {
                    auto *box = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                    if (!box) return;
                    QPushButton *ok = box->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                    box->setTextValue(QStringLiteral("not a path"));
                    refused = !ok->isEnabled();
                    box->setTextValue(typed);
                    if (ok->isEnabled()) ok->click();
                    else box->reject();
                });
                add->click();
                if (folders->count() != 1) break;
                subfolders->setChecked(false);
                at->setChecked(true);
                day->setCurrentIndex(day->findData(QStringLiteral("sunday")));
                hour->setCurrentIndex(hour->findText(QStringLiteral("04:00")));
                QCoreApplication::processEvents();
                dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
                custom = read();
            } else {
                folders->setCurrentRow(0);
                shown = at->isChecked() && !subfolders->isChecked() && day->currentData() == QLatin1String("sunday") && hour->currentText() == QLatin1String("04:00") && day->isEnabled();
                now->click();
                asked = mounts == QStringList{typed};
            }
        }
        {
            QFile out(config);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) out.write(start.toUtf8());
        }
        if (!custom.contains(QStringLiteral("folder = %1 | at sunday 04:00 | no-subfolders").arg(typed)) || !refused || !shown || !asked)
            std::printf("  Add Custom (%d %d %d): %s\n", refused, shown, asked, qPrintable(custom));
        check(refused && custom.contains(QStringLiteral("folder = %1 | at sunday 04:00 | no-subfolders").arg(typed)),
              "Add Custom... takes a typed folder, and Index subfolders and a day and an hour are saved with it");
        check(shown && asked, "and shown again; Rescan Now asks for that folder");
    }
    // The volume pages: the selected volume's settings and the volumes included automatically.
    {
        QString drive;
        auto applyVolumes = [&](bool set) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            auto *ntfs = dialog.findChild<QListWidget *>(QStringLiteral("volumes:ntfs"));
            if (!ntfs || ntfs->count() == 0) return -1;
            ntfs->setCurrentRow(0);
            drive = ntfs->item(0)->data(Qt::UserRole).toString().left(2).toUpper();
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeInclude:ntfs"))->setChecked(!set);
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeMonitor:ntfs"))->setChecked(!set);
            dialog.findChild<QCheckBox *>(QStringLiteral("autoFixed:refs"))->setChecked(set);
            dialog.findChild<QCheckBox *>(QStringLiteral("autoRemovable:fat"))->setChecked(set);
            dialog.findChild<QCheckBox *>(QStringLiteral("autoNetwork"))->setChecked(set);
            // Everything's defaults: offline NTFS volumes are removed, the others' stay.
            dialog.findChild<QCheckBox *>(QStringLiteral("autoRemove:ntfs"))->setChecked(!set);
            dialog.findChild<QCheckBox *>(QStringLiteral("autoRemove:network"))->setChecked(set);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        const int set = applyVolumes(true);
        const QString with = read();
        const int cleared = applyVolumes(false);
        const QString without = read();
        const bool written = with.contains(QStringLiteral("volume = %1 | exclude | no-monitor").arg(drive)) && with.contains(QLatin1String("auto-include-fixed = refs")) &&
                             with.contains(QLatin1String("auto-include-removable = fat")) && with.contains(QLatin1String("auto-include-network = yes"));
        if (set == -1) {
            std::printf("  (no NTFS volume here: the volume pages were not checked)\n");
        } else {
            if (set != 1 || !written) std::printf("  volume pages (%d): %s\n", set, qPrintable(with));
            check(set == 1 && written, "the NTFS, ReFS, FAT and Network Drives pages save a volume's settings and the volumes included automatically");
            check(cleared == 1 && !without.contains(QLatin1String("volume =")) && !without.contains(QLatin1String("auto-include")), "and back to the defaults their lines go");
            check(with.contains(QLatin1String("auto-remove-offline = network")) && !without.contains(QLatin1String("auto-remove-offline")),
                  "Automatically remove offline volumes is saved per kind, and Everything's default (NTFS only) needs no line");
        }
    }
    // FAT and Network Drives: a volume's change buffer, Rescan on full buffer, Update and (network) Fast rescan. Q: stands
    // for a volume of the kind, which this machine need not have; the page keeps the line of a volume it does not list
    // (a drive not connected), so the file is put back by hand afterwards.
    for (const QString &kind : {QStringLiteral("fat"), QStringLiteral("network")}) {
        const QString start = read();
        QString mount;
        auto applyWatch = [&](bool at) {
            OptionsDialog dialog(Options(), ctx.socket);
            auto *list = dialog.findChild<QListWidget *>(QStringLiteral("volumes:") + kind);
            if (!list) return -1;
            auto *item = new QListWidgetItem(QStringLiteral("Q:\\"), list);
            item->setData(Qt::UserRole, QStringLiteral("Q:/"));
            list->setCurrentItem(item);
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeInclude:") + kind)->setChecked(true);
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeMonitor:") + kind)->setChecked(true);
            dialog.findChild<QSpinBox *>(QStringLiteral("volumeBuffer:") + kind)->setValue(128);
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeRescanFull:") + kind)->setChecked(false);
            dialog.findChild<QCheckBox *>(QStringLiteral("volumeUpdate:") + kind)->setChecked(true);
            dialog.findChild<QSpinBox *>(QStringLiteral("volumeUpdateMinutes:") + kind)->setValue(45);
            if (auto *fast = dialog.findChild<QCheckBox *>(QStringLiteral("volumeFast:") + kind)) fast->setChecked(true);
            if (at) {
                dialog.findChild<QCheckBox *>(QStringLiteral("volumeAt:") + kind)->setChecked(true);
                auto *hour = dialog.findChild<QComboBox *>(QStringLiteral("volumeAt:%1:Hour").arg(kind));
                hour->setCurrentIndex(hour->findText(QStringLiteral("23:00")));
                QObject::connect(&dialog, &OptionsDialog::rescanMountRequested, [&](const QString &path) { mount = path; });
                dialog.findChild<QPushButton *>(QStringLiteral("volumeRescanNow:") + kind)->click();
            }
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return 1;
        };
        auto putBack = [&] {
            QFile out(config);
            if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) out.write(start.toUtf8());
        };
        const int set = applyWatch(false);
        const QString with = read();
        putBack();
        const int scheduled = applyWatch(true);
        const QString timed = read();
        putBack();
        const bool hourOnly = timed.contains(QStringLiteral("| at day 23:00")) && !timed.contains(QStringLiteral("| update"));
        if (scheduled != 1 || !hourOnly || mount != QLatin1String("Q:/")) std::printf("  %s at an hour (%d, %s): %s\n", qPrintable(kind), scheduled, qPrintable(mount), qPrintable(timed));
        check(scheduled == 1 && hourOnly && mount == QLatin1String("Q:/"),
              qPrintable(QStringLiteral("a volume of the %1 page is read again at an hour instead of after an interval, and by Rescan Now").arg(kind)));
        const QString line = kind == QLatin1String("network") ? QStringLiteral("volume = Q: | buffer 128 | no-rescan-on-full | update 45 | fast-rescan")
                                                              : QStringLiteral("volume = Q: | buffer 128 | no-rescan-on-full | update 45");
        if (set != 1 || !with.contains(line)) std::printf("  %s watch settings (%d): %s\n", qPrintable(kind), set, qPrintable(with));
        check(set == 1 && with.contains(line),
              qPrintable(kind == QLatin1String("network") ? QStringLiteral("the Network Drives page saves a drive's buffer size, Rescan on full buffer, Fast rescan and Update")
                                                          : QStringLiteral("the FAT page saves a volume's buffer size, Rescan on full buffer and Update")));
    }
    // NTFS: the selected volume's USN journal. Apply saves the setting and asks for the backend's elevated command, which
    // the test takes instead of running it (no real volume is changed).
    {
        QList<QStringList> asked;
        QString drive;
        auto applyUsn = [&](bool on) {
            OptionsDialog dialog(Options(), ctx.socket);
            dialog.setElevatedRunner([&](const QStringList &command, QString *) {
                asked << command;
                return true;
            });
            auto *ntfs = dialog.findChild<QListWidget *>(QStringLiteral("volumes:ntfs"));
            if (!ntfs || ntfs->count() == 0) return -1;
            ntfs->setCurrentRow(0);
            drive = ntfs->item(0)->data(Qt::UserRole).toString().left(2).toUpper();
            dialog.findChild<QCheckBox *>(QStringLiteral("usnEnable:ntfs"))->setChecked(on);
            if (on) {
                dialog.findChild<QSpinBox *>(QStringLiteral("usnMax:ntfs"))->setValue(16384);
                dialog.findChild<QSpinBox *>(QStringLiteral("usnDelta:ntfs"))->setValue(2048);
                dialog.findChild<QCheckBox *>(QStringLiteral("usnRecent:ntfs"))->setChecked(true);
            }
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return 1;
        };
        const int on = applyUsn(true);
        const QString with = read();
        const QList<QStringList> enabling = asked;
        asked.clear();
        const int off = applyUsn(false);
        const QString without = read();
        if (on == -1) {
            std::printf("  (no NTFS volume here: the USN journal page was not checked)\n");
        } else {
            const QString line = QStringLiteral("usn = %1 | max 16384 | delta 2048 | recent").arg(drive);
            const QStringList enable = {QStringLiteral("--usn-journal"), drive, QStringLiteral("enable"), QStringLiteral("16384"), QStringLiteral("2048")};
            if (on != 1 || !with.contains(line) || enabling != QList<QStringList>({enable}))
                std::printf("  USN page (%d): %s; asked %s\n", on, qPrintable(with), qPrintable(enabling.value(0).join(QLatin1Char(' '))));
            check(on == 1 && with.contains(line) && enabling == QList<QStringList>({enable}),
                  "Enable USN Journal saves the volume's journal sizes and asks the backend, as administrator, to turn it on");
            check(off == 1 && !without.contains(QLatin1String("usn =")) &&
                      asked == QList<QStringList>({{QStringLiteral("--usn-journal"), drive, QStringLiteral("disable")}}),
                  "and turning it off asks the backend to turn the journal off");
        }
    }
    // Network Indexes: a server, its login, the folders taken, the remap and the refresh.
    {
        auto applyNetwork = [&](bool add) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            auto *servers = dialog.findChild<QListWidget *>(QStringLiteral("networkIndexes"));
            if (!servers) return -1;
            if (add) {
                auto *item = new QListWidgetItem(QStringLiteral("server.example:2121"), servers);
                item->setData(Qt::UserRole + 10, 0);
                servers->setCurrentItem(item);
                dialog.findChild<QLineEdit *>(QStringLiteral("networkUser"))->setText(QStringLiteral("ann"));
                dialog.findChild<QLineEdit *>(QStringLiteral("networkPassword"))->setText(QStringLiteral("pw"));
                dialog.findChild<QLineEdit *>(QStringLiteral("networkOnly"))->setText(QStringLiteral("C:\\Data"));
                dialog.findChild<QLineEdit *>(QStringLiteral("networkMap"))->setText(QStringLiteral("C:\\Data=Z:\\Data"));
                dialog.findChild<QSpinBox *>(QStringLiteral("networkMinutes"))->setValue(15);
                dialog.findChild<QCheckBox *>(QStringLiteral("networkMonitor"))->setChecked(true);
            } else {
                servers->clear();
            }
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        const int added = applyNetwork(true);
        const QString with = read();
        const int removed = applyNetwork(false);
        const QString line = QStringLiteral("network-index = server.example:2121 | user ann | password pw | only C:\\Data | map C:\\Data=Z:\\Data | refresh 15");
        if (added != 1 || !with.contains(line)) std::printf("  Network Indexes page (%d): %s\n", added, qPrintable(with));
        check(added == 1 && with.contains(line), "the Network Indexes page adds an ETP server with its login, folders, remap and refresh");
        check(removed == 1 && !read().contains(QLatin1String("network-index")), "and removing it takes its line out");
    }
    // Properties: which files the background reader reads tags from.
    {
        auto applyProps = [&](bool set) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("propertiesPage"));
            if (!page) return -1;
            page->findChild<QLineEdit *>(QStringLiteral("propOnlyFolders"))->setText(set ? QStringLiteral("C:\\Music") : QString());
            page->findChild<QLineEdit *>(QStringLiteral("propExcludeFolders"))->setText(set ? QStringLiteral("C:\\Music\\Old") : QString());
            page->findChild<QLineEdit *>(QStringLiteral("propOnlyFiles"))->setText(set ? QStringLiteral("*.mp3;*.flac") : QString());
            page->findChild<QLineEdit *>(QStringLiteral("propExcludeFiles"))->setText(set ? QStringLiteral("*.tmp") : QString());
            page->findChild<QCheckBox *>(QStringLiteral("propSkipNotIndexed"))->setChecked(set);
            page->findChild<QCheckBox *>(QStringLiteral("propSkipRecall"))->setChecked(!set);
            page->findChild<QSpinBox *>(QStringLiteral("propMaxSize"))->setValue(set ? 64 : 0);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        const int set = applyProps(true);
        const QString with = read();
        const int cleared = applyProps(false);
        const QString without = read();
        const bool written = with.contains(QLatin1String("properties-only-folders = C:\\Music")) && with.contains(QLatin1String("properties-exclude-folders = C:\\Music\\Old")) &&
                             with.contains(QLatin1String("properties-only-files = *.mp3;*.flac")) && with.contains(QLatin1String("properties-exclude-files = *.tmp")) &&
                             with.contains(QLatin1String("properties-skip-not-indexed = yes")) && with.contains(QLatin1String("properties-skip-recall = no")) &&
                             with.contains(QLatin1String("properties-max-size = 64"));
        if (set != 1 || !written) std::printf("  Properties page (%d): %s\n", set, qPrintable(with));
        check(set == 1 && written, "the Properties page says which files the tags are read from: folders, names, size, offline and unindexed files");
        check(cleared == 1 && !without.contains(QLatin1String("properties-")), "and its defaults take the lines out");
    }
    // Properties: the list of indexed properties, each for files and folders and with a fast sort, through Apply.
    {
        auto withPage = [&](const std::function<void(QWidget *, QListWidget *)> &change) {
            OptionsDialog dialog(Options(), ctx.socket);
            int restarts = 0;
            QObject::connect(&dialog, &OptionsDialog::backendRestartRequested, [&] { ++restarts; });
            QWidget *page = dialog.findChild<QWidget *>(QStringLiteral("propertiesPage"));
            auto *list = page ? page->findChild<QListWidget *>(QStringLiteral("propIndexed")) : nullptr;
            if (!list) return -1;
            change(page, list);
            QCoreApplication::processEvents();
            QPushButton *apply = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply);
            if (!apply->isEnabled()) return -2;
            apply->click();
            return restarts;
        };
        auto select = [](QListWidget *list, const QString &title) {
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->text() == title) list->setCurrentRow(i);
        };
        const QStringList all = IndexPages::propertyTitles();
        int listed = -1;
        const int fast = withPage([&](QWidget *page, QListWidget *list) {
            listed = list->count();
            select(list, QStringLiteral("Title"));
            page->findChild<QCheckBox *>(QStringLiteral("propFastSort"))->setChecked(true);
        });
        const QString withFast = read();
        check(listed == all.size() && fast == 1 && withFast.contains(QLatin1String("property-fast-sort = Title")) && !withFast.contains(QLatin1String("indexed-properties")),
              "the Properties page lists every property by default, and Fast sort is kept for the selected one");
        bool folderBoxOn = true, addOffWhenFull = false, addOnAfterRemove = false, addOffAgain = false;
        const int changed = withPage([&](QWidget *page, QListWidget *list) {
            auto *addButton = page->findChild<QPushButton *>(QStringLiteral("propAdd"));
            addOffWhenFull = !addButton->isEnabled() && !addButton->toolTip().isEmpty();
            select(list, QStringLiteral("Title"));
            page->findChild<QPushButton *>(QStringLiteral("propRemove"))->click();
            addOnAfterRemove = addButton->isEnabled();
            QTimer::singleShot(0, [] {
                if (auto *pick = qobject_cast<QInputDialog *>(QApplication::activeModalWidget()); pick && pick->objectName() == QLatin1String("propAddDialog")) {
                    pick->setTextValue(QStringLiteral("Title"));
                    pick->accept();
                }
            });
            page->findChild<QPushButton *>(QStringLiteral("propAdd"))->click();
            folderBoxOn = page->findChild<QCheckBox *>(QStringLiteral("propFolders"))->isChecked();
            addOffAgain = !addButton->isEnabled();
        });
        check(addOffWhenFull && addOnAfterRemove && addOffAgain, "Add is off, saying why, while every property is listed, and on once one is removed");
        const QString edited = read();
        QStringList rest = all;
        rest.removeAll(QStringLiteral("Title"));
        const bool written = edited.contains(QStringLiteral("indexed-properties = %1; Title").arg(rest.join(QStringLiteral("; ")))) &&
                             edited.contains(QStringLiteral("property-folders = %1").arg(rest.join(QStringLiteral("; ")))) && !edited.contains(QLatin1String("property-fast-sort"));
        if (changed != 1 || !written) std::printf("  Properties list (%d): %s\n", changed, qPrintable(edited));
        check(changed == 1 && written && !folderBoxOn, "Remove and Add change the list; an added property is for files, not folders, until checked");
        bool reloaded = false;
        withPage([&](QWidget *page, QListWidget *list) {
            select(list, QStringLiteral("Title"));
            reloaded = list->count() == all.size() && !page->findChild<QCheckBox *>(QStringLiteral("propFolders"))->isChecked() &&
                       page->findChild<QCheckBox *>(QStringLiteral("propFiles"))->isChecked();
            if (!reloaded)
                std::printf("  Properties page: %lld of %lld listed, Title %s, folders %d, files %d\n", static_cast<long long>(list->count()), static_cast<long long>(all.size()),
                            list->currentItem() ? qPrintable(list->currentItem()->text()) : "(none)", page->findChild<QCheckBox *>(QStringLiteral("propFolders"))->isChecked(),
                            page->findChild<QCheckBox *>(QStringLiteral("propFiles"))->isChecked());
            select(list, QStringLiteral("Width"));
            if (!page->findChild<QCheckBox *>(QStringLiteral("propFolders"))->isChecked()) std::printf("  Properties page: Width is not for folders\n");
            reloaded = reloaded && page->findChild<QCheckBox *>(QStringLiteral("propFolders"))->isChecked();
        });
        check(reloaded, "and the page shows the saved list and each property's settings again");
        // Every property the reader keeps is listed (Mood, Beats Per Minute...), each with a column and so a fast sort.
        bool moodListed = false;
        const int moodFast = withPage([&](QWidget *page, QListWidget *list) {
            moodListed = !list->findItems(QStringLiteral("Mood"), Qt::MatchExactly).isEmpty() && !list->findItems(QStringLiteral("Beats Per Minute"), Qt::MatchExactly).isEmpty();
            select(list, QStringLiteral("Mood"));
            if (auto *box = page->findChild<QCheckBox *>(QStringLiteral("propFastSort")); box->isEnabled()) box->setChecked(true);
        });
        check(moodListed && moodFast == 1 && read().contains(QLatin1String("property-fast-sort = Mood")),
              "every property the reader keeps is listed (Mood, Beats Per Minute), and each can have a fast sort");
    }
    // The test backend's file as it was.
    QFile restore(config);
    if (restore.open(QIODevice::WriteOnly | QIODevice::Truncate)) restore.write(original.toUtf8());
#endif
}

#ifdef Q_OS_WIN
#include "pluginhost.h"
#endif

// Everything plug-ins (decision 0005): the test plug-ins tools/plugins/build.ps1 makes, in the test's own settings folder.
void section69(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
#ifdef Q_OS_WIN
    const QString built = qEnvironmentVariable("EVERYWHERE_PLUGINS_DIR");
    if (built.isEmpty() || !QFileInfo::exists(built + QStringLiteral("/test_plugin.dll"))) {
        std::printf("skip: plug-ins (EVERYWHERE_PLUGINS_DIR names no folder with tools/plugins/build.ps1's DLLs)\n");
        return;
    }
    const QString folder = Plugins::folders().value(1);
    QDir().mkpath(folder);
    for (const QString &name : {QStringLiteral("test_plugin.dll"), QStringLiteral("needs_more.dll")}) {
        QFile::remove(folder + QLatin1Char('/') + name);
        QFile::copy(built + QLatin1Char('/') + name, folder + QLatin1Char('/') + name);
    }
    QFile::remove(Plugins::settingsFile());
    Plugins::Manager manager;
    OptionsDialog dialog(Options(), ctx.socket);
    auto *enable = dialog.findChild<QCheckBox *>(QStringLiteral("pluginsEnable"));
    auto *list = dialog.findChild<QListWidget *>(QStringLiteral("pluginsList"));
    auto *enableOne = dialog.findChild<QCheckBox *>(QStringLiteral("pluginsEnableOne"));
    auto *description = dialog.findChild<QLineEdit *>(QStringLiteral("pluginsDescription"));
    auto row = [list](const QString &file) {
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole + 1).toString().endsWith(file, Qt::CaseInsensitive)) return i;
        return -1;
    };
    check(enable && list && enableOne && description && enable->isEnabled() && enable->isChecked() && list->count() == 2 && row(QStringLiteral("test_plugin.dll")) >= 0 && !enableOne->isChecked(),
          "Options > Plug-ins lists the DLLs in the plug-in folder, each off until turned on, with plug-ins enabled");
    if (!list || list->count() != 2) return;
    list->setCurrentRow(row(QStringLiteral("test_plugin.dll")));
    enableOne->setChecked(true);
    list->setCurrentRow(row(QStringLiteral("needs_more.dll")));
    enableOne->setChecked(true);
    Options o = dialog.options();
    check(o.pluginsEnabled && o.pluginsOn.size() == 2, "Enable plug-in turns the selected DLL on, kept by name and hash");
    manager.apply(o.pluginsEnabled, o.pluginsOn);
    const bool ready = manager.waitReady(15000);
    Plugins::Loaded test, more;
    for (const Plugins::Loaded &l : manager.loaded()) (l.path.endsWith(QStringLiteral("test_plugin.dll"), Qt::CaseInsensitive) ? test : more) = l;
    check(ready && manager.running() && test.loaded && test.name == QStringLiteral("Everywhere Test Plug-in") && test.author == QStringLiteral("Everywhere") && test.version == QStringLiteral("1.0"),
          "a plug-in turned on loads in the plug-in host and says its name, author and version");
    check(!more.loaded && more.missing.contains(QStringLiteral("everywhere_test_no_such_function")) && !more.error.isEmpty(),
          "a plug-in that needs a host function Everywhere does not have is listed with what it needs, and not loaded");
    QCoreApplication::processEvents();
    list->setCurrentRow(row(QStringLiteral("test_plugin.dll")));
    check(list->currentItem() && list->currentItem()->text().startsWith(QStringLiteral("Everywhere Test Plug-in")) && description->text() == QStringLiteral("Counts its starts.") && enableOne->isChecked(),
          "the Plug-ins page shows a loaded plug-in's name and description");
    manager.stop();
    auto starts = [] { return QSettings(Plugins::settingsFile(), QSettings::IniFormat).value(QStringLiteral("test_plugin.dll/starts")).toInt(); };
    const int first = starts();
    manager.apply(true, o.pluginsOn);
    manager.waitReady(15000);
    manager.stop();
    check(first == 1 && starts() == 2, "a plug-in's settings are saved when the host stops and read when it starts again");
    QStringList off = o.pluginsOn;
    off.removeIf([](const QString &k) { return k.startsWith(QStringLiteral("test_plugin.dll|")); });
    manager.apply(true, off);
    manager.waitReady(15000);
    bool listed = false;
    for (const Plugins::Loaded &l : manager.loaded()) listed |= l.path.endsWith(QStringLiteral("test_plugin.dll"), Qt::CaseInsensitive);
    manager.apply(false, o.pluginsOn);
    check(!listed && !manager.running(), "a plug-in turned off does not run, and with plug-ins disabled no host runs");
    qApp->setProperty("everywhereSafeMode", true);
    manager.apply(true, o.pluginsOn);
    const bool safe = !manager.running();
    qApp->setProperty("everywhereSafeMode", false);
    check(safe, "-safe-mode runs no plug-ins");
    {
        QFile dll(folder + QStringLiteral("/test_plugin.dll"));
        if (dll.open(QIODevice::Append)) dll.write("x");
    }
    bool replacedOn = true;
    for (const Plugins::Found &f : Plugins::discover(o.pluginsOn))
        if (f.fileName == QStringLiteral("test_plugin.dll")) replacedOn = f.on;
    check(!replacedOn, "a DLL that changed is off again until turned on");
    manager.stop();
    for (const QString &name : {QStringLiteral("test_plugin.dll"), QStringLiteral("needs_more.dll")}) QFile::remove(folder + QLatin1Char('/') + name);

    // #99: voidtools' HTTP server plug-in, built from its sources, runs in the host and answers from this index.
    if (!QFileInfo::exists(built + QStringLiteral("/http_server.dll"))) {
        std::printf("skip: the HTTP server plug-in (tools/plugins/build.ps1 builds it from voidtools' source)\n");
        return;
    }
    QFile::copy(built + QStringLiteral("/http_server.dll"), folder + QStringLiteral("/http_server.dll"));
    quint16 port = 0;
    {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0)) port = probe.serverPort();
    }
    {
        QSettings ini(Plugins::settingsFile(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("http_server.dll"));
        ini.setValue(QStringLiteral("enabled"), 1);
        ini.setValue(QStringLiteral("port"), port);
        ini.setValue(QStringLiteral("bindings"), QStringLiteral("127.0.0.1"));
        ini.setValue(QStringLiteral("allow_file_download"), 1);
        ini.setValue(QStringLiteral("logging_enabled"), 0);
        ini.endGroup();
    }
    // A file in a folder of its own, for the backend to index.
    QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/plugin-http-XXXXXX"));
    const QString tag = QStringLiteral("zqxhttpplugin%1").arg(QDateTime::currentMSecsSinceEpoch());
    const QString probeFile = place.path() + QLatin1Char('/') + tag + QStringLiteral(".txt");
    {
        QFile f(probeFile);
        if (f.open(QIODevice::WriteOnly)) f.write("served by the plug-in\n");
    }
    QStringList httpOn;
    for (const Plugins::Found &f : Plugins::discover({}))
        if (f.fileName == QStringLiteral("http_server.dll")) httpOn << f.key();
    manager.setSocket(ctx.socket);
    manager.apply(true, httpOn);
    manager.waitReady(15000);
    Plugins::Loaded http;
    for (const Plugins::Loaded &l : manager.loaded())
        if (l.path.endsWith(QStringLiteral("http_server.dll"), Qt::CaseInsensitive)) http = l;
    check(http.loaded && http.missing.isEmpty() && http.name == QStringLiteral("HTTP server"),
          "voidtools' HTTP server plug-in loads in the plug-in host with every host function it asks for");
    // One request as a browser makes it; the plug-in closes the connection after the answer.
    auto get = [&port](const QString &path) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (!socket.waitForConnected(3000)) return QByteArray();
        socket.write("GET " + QUrl(path).toEncoded() + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");
        QByteArray answer;
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 10000 && (socket.state() == QAbstractSocket::ConnectedState || socket.bytesAvailable())) {
            socket.waitForReadyRead(500);
            answer += socket.readAll();
        }
        const qsizetype body = answer.indexOf("\r\n\r\n");
        return body < 0 ? answer : answer.mid(body + 4);
    };
    QByteArray found;
    for (int i = 0; i < 60 && !found.contains(tag.toUtf8()); ++i) {
        found = get(QStringLiteral("/?search=%1&j=1&path_column=1").arg(tag));
        if (!found.contains(tag.toUtf8())) QThread::msleep(500);
    }
    const QByteArray nativeFolder = QDir::toNativeSeparators(place.path()).toUtf8().replace("\\", "\\\\");
    check(found.contains("\"totalResults\":1") && found.contains(tag.toUtf8() + ".txt") && found.contains(nativeFolder),
          "the HTTP server plug-in finds a file through the db_query host functions, with its folder");
    const QString urlFolder = QLatin1Char('/') + QDir::fromNativeSeparators(place.path());
    const QByteArray listing = get(urlFolder + QStringLiteral("?j=1"));
    check(listing.contains(tag.toUtf8() + ".txt"), "the HTTP server plug-in lists a folder through the db_find host functions");
    check(get(urlFolder + QLatin1Char('/') + tag + QStringLiteral(".txt")) == "served by the plug-in\n",
          "the HTTP server plug-in downloads a file the index has");
    check(get(urlFolder + QStringLiteral("/not-in-the-index-") + tag + QStringLiteral(".txt")).contains("404"),
          "the HTTP server plug-in answers 404 for a path the index does not have");

    // Its own Options page, made by the plug-in in the host process inside a window of this one.
    Plugins::PageInfo httpPage;
    for (const Plugins::PageInfo &pg : manager.pages())
        if (pg.plugin.endsWith(QStringLiteral("http_server.dll"), Qt::CaseInsensitive)) httpPage = pg;
    check(httpPage.id >= 0 && httpPage.name == QStringLiteral("HTTP server"), "the HTTP server plug-in adds its Options page");
    QWidget pageHost;
    pageHost.setAttribute(Qt::WA_NativeWindow);
    pageHost.resize(560, 480);
    pageHost.show();
    QCoreApplication::processEvents();
    bool applyAsked = false;
    QObject::connect(&manager, &Plugins::Manager::pageApplyEnabled, &pageHost, [&applyAsked] { applyAsked = true; });
    const QSize px = pageHost.size() * pageHost.devicePixelRatioF();
    auto colorref = [](const QColor &c) { return static_cast<quint32>(c.red() | (c.green() << 8) | (c.blue() << 16)); };
    const QJsonObject loadedPage = manager.request(QStringLiteral("load %1 %2 %3 %4 %5 %6")
                                                       .arg(httpPage.id)
                                                       .arg(static_cast<quint64>(pageHost.winId()))
                                                       .arg(px.width())
                                                       .arg(px.height())
                                                       .arg(colorref(pageHost.palette().color(QPalette::Window)))
                                                       .arg(colorref(pageHost.palette().color(QPalette::WindowText)))
                                                       .arg(colorref(pageHost.palette().color(QPalette::Base)))
                                                       .arg(colorref(pageHost.palette().color(QPalette::Text))));
    const HWND pageWindow = reinterpret_cast<HWND>(static_cast<quintptr>(loadedPage.value(QStringLiteral("hwnd")).toInteger()));
    struct Control {
        HWND hwnd;
        QString cls, text;
        RECT rect;
    };
    QList<Control> controls;
    EnumChildWindows(
        pageWindow,
        [](HWND h, LPARAM l) -> BOOL {
            wchar_t cls[64] = {}, text[256] = {};
            GetClassNameW(h, cls, 64);
            GetWindowTextW(h, text, 256);
            RECT r{};
            GetWindowRect(h, &r);
            reinterpret_cast<QList<Control> *>(l)->append({h, QString::fromWCharArray(cls), QString::fromWCharArray(text), r});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&controls));
    for (int i = 0; i < 10; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    const bool applyAtLoad = applyAsked;
    HWND portEdit = nullptr;
    bool enableBox = false, laidOut = true;
    for (const Control &c : controls) {
        if (c.cls.compare(QStringLiteral("Edit"), Qt::CaseInsensitive) == 0 && c.text == QString::number(port)) portEdit = c.hwnd;
        enableBox |= c.cls.compare(QStringLiteral("Button"), Qt::CaseInsensitive) == 0 && c.text == QStringLiteral("Enable HTTP server");
        laidOut &= c.rect.right > c.rect.left && c.rect.bottom > c.rect.top;
    }
    check(loadedPage.value(QStringLiteral("ok")).toBool() && IsWindow(pageWindow) && GetAncestor(pageWindow, GA_PARENT) == reinterpret_cast<HWND>(pageHost.winId()) &&
              enableBox && portEdit && laidOut && controls.size() > 20,
          "the HTTP server plug-in's page shows its settings in a window of the Options dialog, laid out");
    // A picture of the page as the screen shows it, for a look by eye.
    if (const QString shot = qEnvironmentVariable("EVERYWHERE_PLUGIN_PAGE_SHOT"); !shot.isEmpty()) {
        pageHost.raise();
        pageHost.activateWindow();
        // From the screen, as shown: the page's controls are windows of another process.
        auto grab = [](QWidget &w, const QString &file) {
            for (int i = 0; i < 100; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            // Windows draws the whole window, the other process's child windows included, as the screen would show it.
            const HWND hwnd = reinterpret_cast<HWND>(w.winId());
            RECT r{};
            GetClientRect(hwnd, &r);
            HDC screen = GetDC(nullptr);
            HDC dc = CreateCompatibleDC(screen);
            HBITMAP bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
            HGDIOBJ old = SelectObject(dc, bitmap);
            PrintWindow(hwnd, dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
            SelectObject(dc, old);
            QImage::fromHBITMAP(bitmap).save(file);
            DeleteObject(bitmap);
            DeleteDC(dc);
            ReleaseDC(nullptr, screen);
        };
        grab(pageHost, shot);
        // And on the dark theme's colors (Fusion's dark window, text and edit colors).
        QWidget darkHost;
        darkHost.setAttribute(Qt::WA_NativeWindow);
        darkHost.resize(560, 480);
        darkHost.show();
        QCoreApplication::processEvents();
        const QJsonObject dark = manager.request(QStringLiteral("load %1 %2 %3 %4 %5 %6 %7 %8")
                                                     .arg(httpPage.id)
                                                     .arg(static_cast<quint64>(darkHost.winId()))
                                                     .arg(px.width())
                                                     .arg(px.height())
                                                     .arg(colorref(QColor(0x20, 0x20, 0x20)))
                                                     .arg(colorref(QColor(0xff, 0xff, 0xff)))
                                                     .arg(colorref(QColor(0x2d, 0x2d, 0x2d)))
                                                     .arg(colorref(QColor(0xff, 0xff, 0xff))));
        darkHost.raise();
        darkHost.activateWindow();
        grab(darkHost, QString(shot).replace(QStringLiteral(".png"), QStringLiteral("-dark.png")));
        // The page again in the light window, for the checks below.
        manager.request(QStringLiteral("kill %1").arg(httpPage.id));
        const QJsonObject again = manager.request(QStringLiteral("load %1 %2 %3 %4 %5 %6 %7 %8")
                                                      .arg(httpPage.id)
                                                      .arg(static_cast<quint64>(pageHost.winId()))
                                                      .arg(px.width())
                                                      .arg(px.height())
                                                      .arg(colorref(pageHost.palette().color(QPalette::Window)))
                                                      .arg(colorref(pageHost.palette().color(QPalette::WindowText)))
                                                      .arg(colorref(pageHost.palette().color(QPalette::Base)))
                                                      .arg(colorref(pageHost.palette().color(QPalette::Text))));
        portEdit = nullptr;
        EnumChildWindows(
            reinterpret_cast<HWND>(static_cast<quintptr>(again.value(QStringLiteral("hwnd")).toInteger())),
            [](HWND h, LPARAM l) -> BOOL {
                wchar_t cls[16] = {};
                GetClassNameW(h, cls, 16);
                if (_wcsicmp(cls, L"Edit") == 0 && !*reinterpret_cast<HWND *>(l) && GetWindowTextLengthW(h) > 0 && GetDlgCtrlID(h)) {
                    // The port is the only edit holding just digits.
                    wchar_t t[16] = {};
                    GetWindowTextW(h, t, 16);
                    if (wcsspn(t, L"0123456789") == wcslen(t)) *reinterpret_cast<HWND *>(l) = h;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&portEdit));
        Q_UNUSED(dark);
    }
    quint16 newPort = 0;
    {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0)) newPort = probe.serverPort();
    }
    if (portEdit) SendMessageW(portEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(QString::number(newPort).toStdWString().c_str()));
    for (int i = 0; i < 50 && !applyAsked; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    check(applyAsked && !applyAtLoad, "a change on a plug-in's page enables Apply, and loading it does not");
    manager.request(QStringLiteral("save %1").arg(httpPage.id));
    const int savedPort = QSettings(Plugins::settingsFile(), QSettings::IniFormat).value(QStringLiteral("http_server.dll/port")).toInt();
    port = newPort;
    check(savedPort == newPort && get(QStringLiteral("/?search=%1&j=1").arg(tag)).contains(tag.toUtf8()),
          "saving a plug-in's page keeps its settings in Plugins.ini and the plug-in uses them (the server moves to the new port)");
    manager.request(QStringLiteral("kill %1").arg(httpPage.id));
    QCoreApplication::processEvents();
    check(!IsWindow(pageWindow), "closing a plug-in's page takes its window away");
    manager.stop();
    QFile::remove(folder + QStringLiteral("/http_server.dll"));

    // The ETP server plug-in, searched with Everywhere's own ETP client.
    if (!QFileInfo::exists(built + QStringLiteral("/etp_server.dll"))) {
        std::printf("skip: the ETP server plug-in (tools/plugins/build.ps1 builds it from voidtools' source)\n");
        return;
    }
    QFile::copy(built + QStringLiteral("/etp_server.dll"), folder + QStringLiteral("/etp_server.dll"));
    quint16 etpPort = 0;
    {
        QTcpServer probe;
        if (probe.listen(QHostAddress::LocalHost, 0)) etpPort = probe.serverPort();
    }
    {
        QSettings ini(Plugins::settingsFile(), QSettings::IniFormat);
        ini.beginGroup(QStringLiteral("etp_server.dll"));
        ini.setValue(QStringLiteral("enabled"), 1);
        ini.setValue(QStringLiteral("port"), etpPort);
        ini.setValue(QStringLiteral("bindings"), QStringLiteral("127.0.0.1"));
        ini.setValue(QStringLiteral("logging_enabled"), 0);
        ini.endGroup();
    }
    QStringList etpOn;
    for (const Plugins::Found &f : Plugins::discover({}))
        if (f.fileName == QStringLiteral("etp_server.dll")) etpOn << f.key();
    manager.apply(true, etpOn);
    manager.waitReady(15000);
    Plugins::Loaded etp;
    for (const Plugins::Loaded &l : manager.loaded())
        if (l.path.endsWith(QStringLiteral("etp_server.dll"), Qt::CaseInsensitive)) etp = l;
    check(etp.loaded && etp.missing.isEmpty() && etp.name == QStringLiteral("ETP server"),
          "voidtools' ETP server plug-in loads in the plug-in host with every host function it asks for");
    EtpConnection connection;
    connection.host = QStringLiteral("127.0.0.1");
    connection.port = etpPort;
    connection.linkType = 1;
    ev::Client remote(QString{});
    QString etpError;
    ev::Results etpFound;
    const bool connected = remote.connectEtp(connection, std::make_shared<std::atomic_bool>(false), &etpError);
    const bool searched = connected && remote.search(tag, ev::Fresh, ev::SortName, 0, 0, 10, &etpFound, &etpError);
    check(searched && etpFound.total == 1 && etpFound.rows.size() == 1 && etpFound.rows.first().path.endsWith((tag + QStringLiteral(".txt")).toUtf8()),
          "Everywhere's ETP client finds a file through the ETP server plug-in and the db_query host functions");
    if (!searched) std::printf("  ETP: %s\n", qPrintable(etpError));
    remote.disconnectEtp();
    manager.stop();
    QFile::remove(folder + QStringLiteral("/etp_server.dll"));
#endif
}

extern Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k, Qt::KeyboardModifiers mods, const QString &text, bool autorep, ushort count);

// #95: Ctrl+A after the window comes back from the tray selects the search text, not the results.
void section70(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    // A key as the keyboard sends it: the shortcut override first, then the key press if no shortcut took it.
    // The offscreen platform does not always make the window active, and then nothing has the application's focus:
    // the key goes to the window's own focus widget, where the window put it, as it would once activated.
    auto press = [&window](int key, Qt::KeyboardModifiers mods, const QString &text = QString()) {
        QWidget *to = QApplication::focusWidget();
        if (!to && QGuiApplication::platformName() == QStringLiteral("offscreen")) to = window.focusWidget();
        if (!to) return QStringLiteral("(no focus)");
        const QString name = QString::fromLatin1(to->metaObject()->className()) + QLatin1Char(' ') + to->objectName();
        if (qt_sendShortcutOverrideEvent(to, 0, key, mods, text, false, 1)) return name;
        QKeyEvent down(QEvent::KeyPress, key, mods, text);
        QApplication::sendEvent(to, &down);
        QKeyEvent up(QEvent::KeyRelease, key, mods, text);
        QApplication::sendEvent(to, &up);
        return name;
    };
    const QString before = window.searchBox()->text();
    window.searchBox()->clear();
    window.show();
    QApplication::processEvents();
    if (window.view()->model()->rowCount() > 1) window.selectOnly(0);
    window.hide();
    QApplication::processEvents();
    for (const int reason : {int(QSystemTrayIcon::DoubleClick), -1}) {
        if (reason == -1) {
            // A second launch, or the Show Window hotkey.
            window.hide();
            QApplication::processEvents();
            window.hotkeyPressed(1);
        } else {
            window.trayActivated(reason);
        }
        for (int i = 0; i < 20; ++i) QApplication::processEvents();
        window.searchBox()->clear();
        press(Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
        press(Qt::Key_B, Qt::NoModifier, QStringLiteral("b"));
        const int selectedBefore = window.view()->selectionModel()->selectedRows().size();
        const QString to = press(Qt::Key_A, Qt::ControlModifier);
        const int selectedAfter = window.view()->selectionModel()->selectedRows().size();
        std::printf("focus %s, search \"%s\" selected \"%s\", rows selected %d then %d\n", qPrintable(to), qPrintable(window.searchBox()->text()),
                    qPrintable(window.searchBox()->selectedText()), selectedBefore, selectedAfter);
        check(window.searchBox()->text() == QStringLiteral("ab") && window.searchBox()->selectedText() == QStringLiteral("ab") && selectedAfter == selectedBefore,
              reason == -1 ? "after a second launch shows the window, typing and Ctrl+A act on the search box, not the results"
                           : "after the tray icon shows the window, typing and Ctrl+A act on the search box, not the results");
    }
#ifdef Q_OS_WIN
    // The same through Windows' own input, on the real desktop: keys go where Windows sends them, as from a keyboard.
    if (QGuiApplication::platformName() == QStringLiteral("windows")) {
        auto send = [](std::initializer_list<std::pair<WORD, bool>> keys) {
            std::vector<INPUT> in;
            for (const auto &[vk, up] : keys) {
                INPUT i{};
                i.type = INPUT_KEYBOARD;
                i.ki.wVk = vk;
                i.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
                in.push_back(i);
            }
            SendInput(UINT(in.size()), in.data(), sizeof(INPUT));
            for (int k = 0; k < 30; ++k) {
                QApplication::processEvents();
                QThread::msleep(5);
            }
        };
        const Options kept = window.options();
        for (const bool focusSearch : {true, false}) {
        // With Focus search on activate off, the focus comes back where it was when the window was hidden: here the search box.
        Options o = kept;
        o.focusSearchOnActivate = focusSearch;
        window.applyOptions(o);
        window.searchBox()->setFocus();
        window.hide();
        QApplication::processEvents();
        window.trayActivated(QSystemTrayIcon::DoubleClick);
        for (int i = 0; i < 50; ++i) {
            QApplication::processEvents();
            QThread::msleep(10);
        }
        window.searchBox()->clear();
        const bool front = GetForegroundWindow() == reinterpret_cast<HWND>(window.winId());
        send({{'X', false}, {'X', true}, {'Y', false}, {'Y', true}});
        const int selectedBefore = window.view()->selectionModel()->selectedRows().size();
        send({{VK_CONTROL, false}, {'A', false}, {'A', true}, {VK_CONTROL, true}});
        QWidget *focus = QApplication::focusWidget();
        std::printf("native (focus search on activate %d): foreground %d, focus %s, search \"%s\" selected \"%s\", rows selected %d then %d\n", int(focusSearch), int(front),
                    focus ? focus->metaObject()->className() : "(none)", qPrintable(window.searchBox()->text()), qPrintable(window.searchBox()->selectedText()),
                    selectedBefore, int(window.view()->selectionModel()->selectedRows().size()));
        if (front)
            check(window.searchBox()->text().compare(QStringLiteral("xy"), Qt::CaseInsensitive) == 0 && window.searchBox()->selectedText() == window.searchBox()->text() &&
                      int(window.view()->selectionModel()->selectedRows().size()) == selectedBefore,
                  "with Windows' own key input after the tray shows the window, Ctrl+A selects the search text, not the results");
        else std::printf("skip: the window did not come to the front, so Windows' key input goes elsewhere\n");
        }
        window.applyOptions(kept);
        // As in Everything 1.5: Down goes from the search box to the results, where Ctrl+A selects every row and typing
        // jumps to a name, leaving the search text alone.
        window.searchBox()->setFocus();
        window.searchBox()->clear();
        for (int i = 0; i < 200 && window.view()->model()->rowCount() < 3; ++i) {
            QApplication::processEvents();
            QThread::msleep(10);
        }
        const int rows = window.view()->model()->rowCount();
        send({{VK_DOWN, false}, {VK_DOWN, true}});
        const bool inList = QApplication::focusWidget() == window.view();
        send({{VK_CONTROL, false}, {'A', false}, {'A', true}, {VK_CONTROL, true}});
        const int all = window.view()->selectionModel()->selectedRows().size();
        std::printf("grid: %d rows, focus in list %d, Ctrl+A selected %d of %d\n", rows, int(inList), all, int(window.view()->model()->rowCount()));
        // The list may still be filling: every row it has now.
        check(rows >= 3 && inList && all == window.view()->model()->rowCount() && window.searchBox()->text().isEmpty(),
              "Down in the search box goes to the results, where Ctrl+A selects every row");
        // A letter some name starts with, other than the current row's.
        auto nameOf = [&window](int r) {
            const ev::Row *row = window.model()->waitForRow(r);
            return row ? QString::fromUtf8(row->name()) : QString();
        };
        const int from = window.view()->currentIndex().row();
        const QString fromFirst = nameOf(from).left(1).toLower();
        std::printf("grid: current row %d \"%s\", first rows \"%s\" \"%s\"\n", from, qPrintable(nameOf(from)), qPrintable(nameOf(0)), qPrintable(nameOf(1)));
        QChar letter;
        int target = -1;
        for (int r = 0; r < 20000 && r < window.view()->model()->rowCount() && target < 0; ++r) {
            const QString name = nameOf(r);
            if (r != from && !name.isEmpty() && name[0].isLetter() && name[0].unicode() < 128 && name.left(1).toLower() != fromFirst) {
                letter = name[0].toUpper();
                target = r;
            }
        }
        if (target >= 0) {
            send({{WORD(letter.unicode()), false}, {WORD(letter.unicode()), true}});
            const QString landed = nameOf(window.view()->currentIndex().row());
            std::printf("grid: typed %c (row %d of %d), current row %d \"%s\", search \"%s\", jump \"%s\", focus %s\n", char(letter.unicode()), target, window.view()->model()->rowCount(), window.view()->currentIndex().row(),
                        qPrintable(landed), qPrintable(window.searchBox()->text()), qPrintable(window.jumpText()), QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "none");
            check(landed.startsWith(letter, Qt::CaseInsensitive) && window.searchBox()->text().isEmpty(), "typing in the results jumps to a name and leaves the search alone");
        }
    }
#endif
    window.view()->setFocus();
    press(Qt::Key_A, Qt::ControlModifier);
    check(window.view()->model()->rowCount() < 2 || window.view()->selectionModel()->selectedRows().size() == window.view()->model()->rowCount(),
          "Ctrl+A with the results focused selects every row");
    window.searchBox()->setText(before);
}

#include "choices.h"
#include "editdialogs.h"
#include "windowsproperties.h"
#include <QHeaderView>

void section71(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    ResultModel *model = ctx.model;
    const auto &settle = ctx.settle;
#ifdef Q_OS_WIN
    // Windows Property System properties as result columns (#35): listed in the picker under their own category,
    // shown with values the service asks Windows for, and sorted by.
    {
        SelectPropertyDialog picker(Choices::propertyRows(), 0, &window, true, true);
        auto *table = picker.table();
        int author = -1, size = -1;
        for (int r = 0; r < table->rowCount(); ++r) {
            const QString canonical = table->item(r, 2)->text();
            if (canonical == QStringLiteral("System.Author")) author = table->item(r, 0)->data(Qt::UserRole).toInt();
            if (canonical == QStringLiteral("System.Size")) size = table->item(r, 0)->data(Qt::UserRole).toInt();
        }
        const int authorColumn = WindowsProperties::choiceColumn(author);
        check(author >= WindowsProperties::ChoiceBase && size >= WindowsProperties::ChoiceBase && ResultModel::isWindowsPropertyColumn(authorColumn) &&
                  WindowsProperties::nameOf(authorColumn) == QStringLiteral("System.Author") && WindowsProperties::column(QStringLiteral("System.Author")) == authorColumn,
              "the property picker lists Windows Property System properties, and a chosen one becomes a column");

        QTemporaryDir dir(indexedTestFolder() + QStringLiteral("/ev-propcol-XXXXXX"));
        const QString tag = QFileInfo(dir.path()).fileName();
        for (const auto &[name, bytes] : QList<QPair<QString, int>>{{QStringLiteral("a"), 300}, {QStringLiteral("b"), 200}, {QStringLiteral("c"), 100}}) {
            QFile file(dir.path() + QLatin1Char('/') + tag + QLatin1Char('-') + name + QStringLiteral(".dat"));
            if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(bytes, 'x'));
        }
        const QList<int> columnsBefore = window.shownColumns();
        const int sortBefore = window.sortColumn();
        const int column = WindowsProperties::choiceColumn(size);
        window.showColumns({ResultModel::Name, column}, true);
        window.setQuery(tag + QStringLiteral(" ext:dat"));
        settle([&] { window.sortBy(ResultModel::Name); });
        for (int i = 0; i < 300 && model->rowCount() != 3; ++i) {
            QThread::msleep(100);
            settle([&] { window.runSearch(); });
        }
        auto cells = [&] {
            QStringList out;
            for (int wait = 0; wait < 100; ++wait) {
                out.clear();
                for (int r = 0; r < model->rowCount(); ++r) out << model->index(r, column).data().toString();
                if (!out.contains(QStringLiteral("..."))) break;
                settle([] { QThread::msleep(20); });
            }
            return out;
        };
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < model->rowCount(); ++r) if (const ev::Row *row = model->waitForRow(r)) out << QString::fromUtf8(row->name()).section(QLatin1Char('-'), -1);
            return out;
        };
        const QStringList byName = cells();
        std::printf("  property column \"%s\": %s\n", qPrintable(model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString()), qPrintable(byName.join(QLatin1Char(','))));
        check(!window.view()->horizontalHeader()->isSectionHidden(column) && model->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString() == WindowsProperties::displayName(QStringLiteral("System.Size")) &&
                  byName == QStringList({QStringLiteral("300"), QStringLiteral("200"), QStringLiteral("100")}),
              "a Windows property column shows the property's name and each result's value");
        settle([&] { window.sortBy(column); window.setSortOrder(Qt::AscendingOrder); });
        const QStringList ascending = names();
        settle([&] { window.setSortOrder(Qt::DescendingOrder); });
        const QStringList descending = names();
        std::printf("  sorted by the property: %s then %s\n", qPrintable(ascending.join(QLatin1Char(','))), qPrintable(descending.join(QLatin1Char(','))));
        check(ascending == QStringList({QStringLiteral("c.dat"), QStringLiteral("b.dat"), QStringLiteral("a.dat")}) &&
                  descending == QStringList({QStringLiteral("a.dat"), QStringLiteral("b.dat"), QStringLiteral("c.dat")}),
              "results sort by a Windows property column, both ways");
        // As a "then by" key of an Advanced Sort: all three have the same extension, so the property decides.
        settle([&] { window.setAdvancedSort({{ResultModel::Extension, false}, {column, true}}); });
        const QStringList thenDescending = names();
        settle([&] { window.setAdvancedSort({{ResultModel::Extension, false}, {column, false}}); });
        const QStringList thenAscending = names();
        std::printf("  then by the property: %s then %s\n", qPrintable(thenDescending.join(QLatin1Char(','))), qPrintable(thenAscending.join(QLatin1Char(','))));
        check(thenDescending == QStringList({QStringLiteral("a.dat"), QStringLiteral("b.dat"), QStringLiteral("c.dat")}) &&
                  thenAscending == QStringList({QStringLiteral("c.dat"), QStringLiteral("b.dat"), QStringLiteral("a.dat")}),
              "a Windows property column orders results as a then-by key of an Advanced Sort");
        // By its canonical name: the -columns switch and the columns: search function.
        const int authorShown = WindowsProperties::column(QStringLiteral("System.Author"));
        settle([&] { window.applyActions({QStringLiteral("columns=name,system.author")}); });
        const QList<int> fromSwitch = window.shownColumns();
        settle([&] { window.showColumns({ResultModel::Name}, false); window.setQuery(QStringLiteral("columns:name;System.Size ") + tag + QStringLiteral(" ext:dat")); window.runSearch(); });
        const QList<int> fromSearch = window.shownColumns();
        check(fromSwitch == QList<int>({ResultModel::Name, authorShown}) && fromSearch == QList<int>({ResultModel::Name, column}),
              "-columns and columns: show Windows properties by their canonical names");
        // File > Properties opens Windows' own Properties sheet (a window of this process titled after the file), as
        // Everything does, not the window's small dialog. (Not offscreen: there the shell gives no sheet, and the test would
        // wait in the small dialog for ever.)
        if (QGuiApplication::platformName() != QLatin1String("windows")) {
            std::printf("  (the Properties sheet needs the platform \"windows\": not tried)\n");
        } else {
            settle([&] { window.setQuery(tag + QStringLiteral(" ext:dat")); window.sortBy(ResultModel::Name); window.setSortOrder(Qt::AscendingOrder); });
            window.selectOnly(0);
            const std::wstring wanted = (tag + QStringLiteral("-a.dat")).toStdWString();
            struct Find { const std::wstring *wanted; HWND found = nullptr; } find{&wanted};
            auto look = [&] {
                find.found = nullptr;
                EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
                    auto *f = reinterpret_cast<Find *>(data);
                    DWORD pid = 0;
                    GetWindowThreadProcessId(hwnd, &pid);
                    wchar_t title[512] = {};
                    GetWindowTextW(hwnd, title, 512);
                    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && std::wstring(title).find(*f->wanted) != std::wstring::npos) {
                        f->found = hwnd;
                        return FALSE;
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&find));
                return find.found != nullptr;
            };
            QTimer::singleShot(0, &window, [&] { window.showProperties(); });
            bool shown = false;
            for (int i = 0; i < 100 && !(shown = look()); ++i) {
                QCoreApplication::processEvents();
                QThread::msleep(50);
            }
            wchar_t title[512] = {};
            if (shown) GetWindowTextW(find.found, title, 512);
            std::printf("  Properties: %s\n", shown ? qPrintable(QString::fromWCharArray(title)) : "(no sheet)");
            const bool dialog = QApplication::activeModalWidget() != nullptr;
            if (dialog) QApplication::activeModalWidget()->close();
            if (shown) PostMessageW(find.found, WM_CLOSE, 0, 0);
            for (int i = 0; i < 40 && look(); ++i) QThread::msleep(50);
            check(shown && !dialog, "File > Properties opens Windows' Properties sheet of the selected file");
        }
        settle([&] { window.sortBy(sortBefore); window.setSortOrder(Qt::AscendingOrder); window.showColumns(columnsBefore, true); });
    }
#else
    Q_UNUSED(window); Q_UNUSED(model); Q_UNUSED(settle);
#endif
}

#include "i18n.h"
#include "optionsdialog.h"
#include <QLabel>

void section72(WindowTestContext &ctx) {
    [[maybe_unused]] const auto &check = ctx.check;
    // Translations drafted with AI (#64): a catalog lists the texts a fluent speaker has not read, and Options > General
    // shows them with a way to suggest better wording. Needs the catalogs (gui/translations/build_catalogs.py) beside
    // the program.
    if (!I18n::catalogs().contains(QStringLiteral("fr_FR"))) {
        std::printf("  (no fr_FR catalog beside the program: the drafted-translation checks were not run)\n");
        return;
    }
    const auto drafted = I18n::draftedTexts(QStringLiteral("fr_FR"));
    bool listed = false;
    for (const auto &[english, now] : drafted)
        listed |= english == QStringLiteral("Show paths with backslashes") && now == QStringLiteral("Afficher les chemins avec des barres obliques inverses");
    check(listed && I18n::draftedTexts(QStringLiteral("en_US")).isEmpty(), "a catalog lists its texts drafted with AI, with their translation");
    // What the translation guide asks of a translation, for every text of every catalog: the same placeholders (the
    // order of %1 and %2 is the translator's, the set is not), the same new lines, tabs and back-slashes, a quotation
    // mark (of the language's own kind: «», „“, 「」) where the English quotes, and a mnemonic (&) where the English has one.
    {
        const QRegularExpression placeholder(QStringLiteral("%L?[1-9]\\d*|\\$[a-z]|%[sd]"));
        const auto marks = [&placeholder](const QString &text) {
            QStringList found;
            for (auto match = placeholder.globalMatch(text); match.hasNext();) found << match.next().captured();
            found.sort();
            return found;
        };
        int texts = 0, badPlaceholders = 0, badEscapes = 0, noMnemonic = 0;
        QStringList examples;
        for (const QString &code : I18n::catalogs().keys())
            for (const auto &[english, now] : I18n::draftedTexts(code)) {
                ++texts;
                bool bad = false;
                if (marks(english) != marks(now)) ++badPlaceholders, bad = true;
                static const QString quotes = QString::fromUtf8("\"“”„‟«»‹›‘’‚‛「」『』《》〈〉＂＇'");
                const auto hasQuote = [](const QString &text) { return std::any_of(text.begin(), text.end(), [](QChar c) { return quotes.contains(c); }); };
                if (english.contains(QLatin1Char('"')) && !hasQuote(now)) ++badEscapes, bad = true;
                for (const QChar c : {QLatin1Char('\n'), QLatin1Char('\t'), QLatin1Char('\\'), QLatin1Char('\r')})
                    if (english.count(c) != now.count(c)) {
                        ++badEscapes;
                        bad = true;
                        break;
                    }
                // An `&&` is a literal ampersand, not a mnemonic.
                QString plain = english;
                plain.replace(QStringLiteral("&&"), QString());
                if (plain.contains(QLatin1Char('&')) && !now.contains(QLatin1Char('&'))) ++noMnemonic, bad = true;
                if (bad && examples.size() < 6) examples << code + QLatin1String(": ") + english + QLatin1String(" -> ") + now;
            }
        std::printf("  catalog texts: %d, placeholders differ %d, escapes differ %d, mnemonic missing %d\n", texts, badPlaceholders, badEscapes, noMnemonic);
        for (const QString &example : examples) std::printf("    %s\n", qPrintable(example));
        check(texts > 1000 && badPlaceholders == 0, "every translation keeps the placeholders of its English text, in any order");
        check(texts > 1000 && badEscapes == 0, "every translation keeps the new lines, tabs, back-slashes and quotation marks of its English text");
        check(texts > 1000 && noMnemonic == 0, "every translation keeps a menu key (&) where the English text has one");
    }
    // Every language of Everything's list ships a catalog of its own: the menus and Options read in it (the English
    // variants differ only in spelling, so they need just a catalog).
    QStringList lacking;
    for (const I18n::Language &each : I18n::languages(I18n::catalogs())) {
        if (each.code == QLatin1String("en_US")) continue;
        QTranslator catalog;
        const bool loaded = catalog.load(I18n::catalogs().value(each.code));
        const bool english = each.code.startsWith(QLatin1String("en_"));
        const auto translated = [&catalog](const char *source) {
            const QString text = catalog.translate("Everywhere", source);
            return !text.isEmpty() && text != QLatin1String(source);
        };
        if (!loaded || (!english && !(translated("&Search") && translated("Show paths with backslashes") &&
                                      translated("Improve Translation"))))
            lacking << each.code;
    }
    std::printf("  languages without a translated catalog: %s\n", qPrintable(lacking.join(QLatin1Char(' '))));
    check(lacking.isEmpty() && I18n::languages(I18n::catalogs()).size() >= 50,
          "every language Everything offers has its own catalog beside the program, translating the menus and Options");
    Options options;
    options.language = QStringLiteral("fr_FR");
    OptionsDialog dialog(options, ctx.socket);
    auto *improve = dialog.findChild<QPushButton *>(QStringLiteral("generalImproveTranslation"));
    auto *hint = dialog.findChild<QLabel *>(QStringLiteral("generalLanguageHint"));
    auto *language = dialog.findChild<QComboBox *>(QStringLiteral("generalLanguage"));
    if (language) language->setCurrentIndex(language->findData(QStringLiteral("fr_FR")));
    const bool offered = improve && improve->isEnabled() && hint && hint->text().contains(QString::number(drafted.size()));
    int rows = -1;
    bool suggestOff = false, suggestOn = false;
    if (improve) {
        QTimer::singleShot(0, [&] {
            auto *shown = QApplication::activeModalWidget();
            if (!shown || shown->objectName() != QLatin1String("improveTranslation")) return;
            auto *table = shown->findChild<QTableWidget *>(QStringLiteral("draftedTexts"));
            auto *suggest = shown->findChild<QPushButton *>(QStringLiteral("suggestWording"));
            if (table && suggest) {
                rows = table->rowCount();
                suggestOff = !suggest->isEnabled();
                table->selectRow(0);
                suggestOn = suggest->isEnabled();
            }
            qobject_cast<QDialog *>(shown)->reject();
        });
        improve->click();
    }
    std::printf("  drafted fr_FR texts: %lld, listed %d\n", static_cast<long long>(drafted.size()), rows);
    check(offered && rows == drafted.size() && suggestOff && suggestOn,
          "Options > General offers Improve Translation for a drafted language, listing its drafted texts to suggest better wording for");
    if (language) language->setCurrentIndex(language->findData(QStringLiteral("en_US")));
    check(improve && !improve->isEnabled() && hint && hint->text().isEmpty(), "and not for a language with nothing drafted");
}
