#include "settingsfile.h"
#include "resultsaccessible.h"
#include "selfinstall.h"
#include "sessionend.h"
#include "slowreads.h"
#include "i18n.h"
#include <QApplication>
#include <QSystemTrayIcon>
#include <QContextMenuEvent>
#include <QMessageBox>
#include <QStatusTipEvent>
#include <QDialogButtonBox>
#include <QLayout>
#include <QSpinBox>
#include <QStyleOptionViewItem>
#include <QToolTip>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDateTimeEdit>
#include <QStackedWidget>
#include <QLabel>
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QDir>
#include <QEventLoop>
#include <QIcon>
#include <QGuiApplication>
#include <QStyleHints>
#include <QPalette>
#include <QKeyEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QComboBox>
#include <QCompleter>
#include <QCheckBox>
#include <QScrollBar>
#include <QListView>
#include <QPushButton>
#include <QRadioButton>
#include <QGroupBox>
#include <QProgressBar>
#include <QProcess>
#include <memory>
#include <QMenuBar>
#include <QStatusBar>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QThread>
#include <QInputDialog>
#include <QTabBar>
#include <QTimer>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

#include "mainwindow.h"
#include "plaintext.h"
#include "drawing.h"
#include "windowsstandalone.h"
#include "shellintegration.h"
#include "updatecheck.h"
#include "winstyle.h"
#ifdef Q_OS_WIN
#include "everythingipc.h"
#include "pluginhost.h"
#include "stallrecord.h"
#include <cstring>
#include <windows.h>
#include <shellapi.h>
#endif
#include "splitview.h"
#include "titlebar.h"
#include <QSplitter>
#include <QStorageInfo>
#include <QToolButton>

#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QTableWidget>
#include <QJsonObject>
#include <functional>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QLocalSocket>
#include <QListWidget>
#include <QItemSelectionModel>
#include <QMenu>
#include <QDockWidget>
#include <QListWidget>
#include <QTreeWidget>
#include <QSettings>
#include <QScrollBar>
#include <QTableView>
#include <QClipboard>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QCryptographicHash>

#include <sys/stat.h>

#include "behavior.h"
#include "tooltips.h"
#include "choices.h"
#include "commandline.h"
#ifdef Q_OS_LINUX
#include "desktopsearch.h"
#endif
#include "hotkey.h"
#include "indexpages.h"
#include <tuple>
#include <vector>
#include <QElapsedTimer>
#include "bookmarkeditor.h"
#include "bookmarksdialog.h"
#include "advancedsearch.h"
#include "searchlists.h"
#include "toolsdialogs.h"
#include "editdialogs.h"
#include "filtersdialog.h"
#include "historydialog.h"
#include "filtereditor.h"
#include "importdialog.h"
#include "importer.h"
#include "look.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "previewpane.h"
#include "thumbnails.h"

// Qt's own test code uses this to send a key through the shortcuts, as the keyboard would.
extern Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k, Qt::KeyboardModifiers mods, const QString &text, bool autorep, ushort count);
#include "appicon.h"
#ifdef EVERYWHERE_WITH_TESTS
#include "tests/tests.h"
#endif

namespace {
void updateAppIcon() { QApplication::setWindowIcon(appIcon(isDarkTheme())); }

/// The value after `-name` or `--name`, read before Qt parses the arguments (for settings that
/// have to be in place before the application starts).
QByteArray commandLineValue(int argc, char **argv, const char *name) {
    const QByteArray single = QByteArray("-") + name;
    const QByteArray doubled = QByteArray("--") + name;
    for (int i = 1; i + 1 < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == single || arg == doubled) return QByteArray(argv[i + 1]);
    }
    return {};
}

/// Whether `-name` or `--name` is given, read before Qt parses the arguments.
bool commandLineFlag(int argc, char **argv, const char *name) {
    const QByteArray single = QByteArray("-") + name;
    const QByteArray doubled = QByteArray("--") + name;
    for (int i = 1; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "--") break;
        if (arg == single || arg == doubled) return true;
    }
    return false;
}
}  // namespace

int main(int argc, char **argv) {
    if (Drawing::asked(argc, argv)) return Drawing::draw(argc, argv);
#ifdef Q_OS_WIN
    // The plug-in host (decision 0005): this program again, in a process of its own, with no window. Its arguments are
    // the plug-ins' settings file and the DLLs to load, read as UTF-16 so any path works.
    if (argc > 2 && std::strcmp(argv[1], "--plugin-host") == 0) {
        int count = 0;
        LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &count);
        QStringList args;
        for (int i = 0; wide && i < count; ++i) args << QString::fromWCharArray(wide[i]);
        LocalFree(wide);
        return args.size() > 2 ? Plugins::runHost(args.mid(3), args.at(2)) : 2;
    }
#endif
#ifdef Q_OS_LINUX
    // KRunner and GNOME start this over D-Bus: no window.
    if (argc > 1 && std::strcmp(argv[1], "--desktop-search") == 0) {
        const QByteArray socket = commandLineValue(argc, argv, "socket");
        return DesktopSearch::run(argc, argv, socket.isEmpty() ? QStringLiteral("/run/everywhere/everywhere.sock") : QString::fromLocal8Bit(socket));
    }
#endif
    // -app-data, -no-app-data and -config say where the settings are for this run: read before anything reads them.
    // (-app-data and -no-app-data are for Windows' two places; on Linux the settings are always in the user's config folder.)
    if (WindowsStandalone::enabled) {
        if (commandLineFlag(argc, argv, "app-data")) WindowsStandalone::setSettingsPlace(1);
        else if (commandLineFlag(argc, argv, "no-app-data")) WindowsStandalone::setSettingsPlace(0);
    }
    {
        const QByteArray config = commandLineValue(argc, argv, "config");
        if (!config.isEmpty()) AppSettings::file() = QDir::cleanPath(QFileInfo(QString::fromLocal8Bit(config)).absoluteFilePath());
    }
    if (WindowsStandalone::enabled)
        WindowsStandalone::configureSettings(QFileInfo(QString::fromLocal8Bit(argv[0])).absolutePath());
    // The scale chosen in Options is read before the application starts: Qt takes it from the environment.
    {
        // With the format set above (an INI file on Windows): this constructor alone always reads the native one, the registry,
        // where nothing is saved, so the scale was never applied on Windows.
        const std::unique_ptr<QSettings> stored = AppSettings::file().isEmpty()
                                                      ? std::make_unique<QSettings>(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Everywhere"), QStringLiteral("Everywhere"))
                                                      : std::make_unique<QSettings>(AppSettings::file(), QSettings::IniFormat);
        int scale = stored->value(QStringLiteral("options/uiScalePercent"), 100).toInt();
        // -zoom overrides it for this run, read before Qt starts as the scale has to be.
        bool ok = false;
        const int asked = commandLineValue(argc, argv, "zoom").toInt(&ok);
        if (ok && asked >= 75 && asked <= 200) scale = asked;
        if (scale != 100 && scale >= 75 && scale <= 200 && qEnvironmentVariableIsEmpty("QT_SCALE_FACTOR"))
            qputenv("QT_SCALE_FACTOR", QByteArray::number(scale / 100.0));
    }
#ifdef Q_OS_WIN
    StallApplication app(argc, argv);
#else
    QApplication app(argc, argv);
#endif
    ResultsAccessible::install();
    PlainText::install();
    DebugLog::install();
    QApplication::setApplicationName(QStringLiteral("Everywhere"));
    QApplication::setOrganizationName(QStringLiteral("Everywhere"));
#ifdef EVERYWHERE_VERSION
    QApplication::setApplicationVersion(QStringLiteral(EVERYWHERE_VERSION));
#endif
    if (WindowsStandalone::enabled) {
        const QString directory = QCoreApplication::applicationDirPath();
        WindowsStandalone::configureSettings(directory);
        if (WindowsStandalone::portableSettings(directory)) {
            Thumbnails::setCacheFolder(QDir(directory).filePath(QStringLiteral("thumbnails")));
            // The index, journal, run history and the servers' settings (%LOCALAPPDATA%\Everywhere for the window and
            // its backend, which inherits this) are kept beside the program with the settings.
            qputenv("LOCALAPPDATA", QDir::toNativeSeparators(directory).toLocal8Bit());
        }
    }
    updateAppIcon();
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &app, [] { updateAppIcon(); });

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Everywhere file search"));
    // Everything's options are single-dash words (-sort, -filter, -new-tab): read them as such.
    parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsLongOptions);
    parser.addHelpOption();
    QCommandLineOption socketOption({QStringLiteral("socket")}, QStringLiteral("Service socket."), QStringLiteral("path"),
                                    QStringLiteral("/run/everywhere/everywhere.sock"));
    QCommandLineOption shotOption({QStringLiteral("screenshot")}, QStringLiteral("Save a picture of the window and exit."),
                                  QStringLiteral("file"));
    QCommandLineOption searchShotOption({QStringLiteral("screenshot-search")}, QStringLiteral("Save pictures of the search box, empty and with text, and of the tab bar (FILE gets -empty, -text, -tabs, -status, -clear and -history added), and exit. No service is needed."),
                                        QStringLiteral("file"));
    QCommandLineOption testOption({QStringLiteral("selftest")}, QStringLiteral("Check the GUI against the service and exit."));
    QCommandLineOption windowTestOption({QStringLiteral("windowtest")}, QStringLiteral("Drive the window against the service and exit."));
    QCommandLineOption randomTestOption({QStringLiteral("randomtest")}, QStringLiteral("Use the window by chance (tools/window-random.sh)."), QStringLiteral("seconds,seed[,folder]"));
    randomTestOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption rubbishTestOption({QStringLiteral("rubbishtest")}, QStringLiteral("Give the window damaged answers and files (tools/window-rubbish.sh)."), QStringLiteral("seconds,seed[,part]"));
    rubbishTestOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption transferTestOption({QStringLiteral("transfertest")}, QStringLiteral("Copy or move the first path to the second as the window does (tools/service-vm.sh copies)."), QStringLiteral("copy|move"));
    transferTestOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption dialogShotOption({QStringLiteral("screenshot-dialog")}, QStringLiteral("Save a picture of a window (journal, runhistory or advancedsort) as NAME:FILE and exit."), QStringLiteral("name:file"));
    QCommandLineOption optionsShotOption({QStringLiteral("screenshot-options")}, QStringLiteral("Save a picture of the Options dialog (FILE or FILE:PAGE) and exit."), QStringLiteral("file"));
    QCommandLineOption bookmarkShotOption({QStringLiteral("screenshot-bookmark")}, QStringLiteral("Save a picture of the New Bookmark dialog and exit."), QStringLiteral("file"));
    QCommandLineOption filterShotOption({QStringLiteral("screenshot-filter")}, QStringLiteral("Save a picture of the Edit Filter dialog and exit."), QStringLiteral("file"));
    QCommandLineOption importDryOption({QStringLiteral("import-report")}, QStringLiteral("Say what File > Import Everything Settings would find in this file or folder (with drives as E:=/mnt/music;...), and exit."), QStringLiteral("path[,drives]"));
    QCommandLineOption newWindowOption({QStringLiteral("new-window")}, QStringLiteral("Open a window of its own instead of handing the search to the one already open."));
    QCommandLineOption dumpMenusOption({QStringLiteral("dump-menus")}, QStringLiteral("Write the menu bar as JSON (one line per entry: path, text, keys) to FILE and exit."), QStringLiteral("file"));
    // For the window test, on the real platform: whether Show tray icon puts the icon in the tray and takes it away.
    QCommandLineOption dumpTrayOption({QStringLiteral("dump-tray")}, QStringLiteral("Write whether the tray icon follows Show tray icon to FILE and exit."), QStringLiteral("file"));
    dumpTrayOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption dumpIconsOption({QStringLiteral("dump-icons")}, QStringLiteral("Write how many different shell icons a few file types have to FILE and exit."), QStringLiteral("file"));
    dumpIconsOption.setFlags(QCommandLineOption::HiddenFromHelp);
    // For the window test: where this copy keeps its settings and its data (portable-settings moves both).
    QCommandLineOption dumpPlacesOption({QStringLiteral("dump-places")}, QStringLiteral("Write where the settings and the data are kept to FILE and exit."), QStringLiteral("file"));
    dumpPlacesOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption dumpCommandsOption({QStringLiteral("dump-commands")}, QStringLiteral("Write the commands that can have keys (id, title, default keys, one per line, tab separated) to FILE and exit."), QStringLiteral("file"));
    QCommandLineOption dumpLanguagesOption({QStringLiteral("dump-languages")}, QStringLiteral("Write the language list (code, label, installed or download) to FILE and exit."), QStringLiteral("file"));
    dumpLanguagesOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption zoomOption({QStringLiteral("zoom")}, QStringLiteral("UI scale in percent for this run, 75 to 200."),
                                  QStringLiteral("percent"));
    QCommandLineOption languageOption({QStringLiteral("language")}, QStringLiteral("Language for this run, by language id such as en or de."),
                                      QStringLiteral("id"));
    QCommandLineOption questionMarkOption({QStringLiteral("question-mark")}, QStringLiteral("Show this command line help."));
    QCommandLineOption waitOption({QStringLiteral("wait")}, QStringLiteral("Wait for the running window to exit before returning."));
    QCommandLineOption firstInstanceOption({QStringLiteral("first-instance")},
                                           QStringLiteral("Only start the window if none is running already."));
    QCommandLineOption noFirstInstanceOption({QStringLiteral("no-first-instance")},
                                             QStringLiteral("Only give the request to a window that is already running."));
    QCommandLineOption instanceOption({QStringLiteral("instance")},
                                      QStringLiteral("Use this name for the running window (the default is one per user)."),
                                      QStringLiteral("name"));
    // Everything's program switches for this run: where the settings and the database are, and how they are used.
    QCommandLineOption configOption({QStringLiteral("config")}, QStringLiteral("Use this settings file for this run."), QStringLiteral("filename"));
    QCommandLineOption appDataOption({QStringLiteral("app-data")}, QStringLiteral("Keep settings and data in %APPDATA% for this run."));
    QCommandLineOption noAppDataOption({QStringLiteral("no-app-data")}, QStringLiteral("Keep settings and data beside the program for this run."));
    QCommandLineOption dbOption({QStringLiteral("db")}, QStringLiteral("Load and save the index database in this file."), QStringLiteral("filename"));
    QCommandLineOption readOnlyOption({QStringLiteral("read-only")}, QStringLiteral("Load the index database without saving it."));
    QCommandLineOption noDbOption({QStringLiteral("no-db")}, QStringLiteral("Neither load nor save the index database."));
    QCommandLineOption loadDelayOption({QStringLiteral("load-delay")}, QStringLiteral("Wait up to this long for the index database to be there before loading it."), QStringLiteral("milliseconds"));
    QCommandLineOption safeModeOption({QStringLiteral("safe-mode")}, QStringLiteral("Show plain file and folder icons, without asking the shell for each type's icon."));
    QCommandLineOption noPolicyOption({QStringLiteral("no-policy")}, QStringLiteral("Ignore group policies (Everywhere reads none)."));
    // Everything's setup switches: the program copies itself to a folder, or takes itself or this user's files away.
    QCommandLineOption installOption({QStringLiteral("install")}, QStringLiteral("Copy the program to this folder and start it there."), QStringLiteral("path"));
    QCommandLineOption installOptionsOption({QStringLiteral("install-options")}, QStringLiteral("With -install: the command line options the copy is started with."), QStringLiteral("options"));
    QCommandLineOption installConfigOption({QStringLiteral("install-config")}, QStringLiteral("With -install: the settings file the copy starts with."), QStringLiteral("filename"));
    QCommandLineOption installLanguageOption({QStringLiteral("install-language")}, QStringLiteral("With -install: the copy's language, by Windows language id in decimal (1031 for German)."), QStringLiteral("id"));
    QCommandLineOption uninstallOption({QStringLiteral("uninstall")}, QStringLiteral("Take the program out of the folder given after it (this program's own when none)."));
    QCommandLineOption uninstallUserOption({QStringLiteral("uninstall-user")}, QStringLiteral("Remove this user's settings and data."));
    if (WindowsStandalone::enabled)
        parser.addOptions({installOption, installOptionsOption, installConfigOption, installLanguageOption, uninstallOption, uninstallUserOption});
    // Everything's service and administrator switches. The first eight do what they say and exit (0 when it was done);
    // Windows asks for elevation when the account needs it.
    QCommandLineOption installServiceOption({QStringLiteral("install-service")}, QStringLiteral("Install and start the Everywhere service, then exit."));
    QCommandLineOption uninstallServiceOption({QStringLiteral("uninstall-service")}, QStringLiteral("Stop and remove the Everywhere service, then exit."));
    QCommandLineOption startServiceOption({QStringLiteral("start-service")}, QStringLiteral("Start the Everywhere service, then exit."));
    QCommandLineOption stopServiceOption({QStringLiteral("stop-service")}, QStringLiteral("Stop the Everywhere service, then exit."));
    QCommandLineOption enableIndexAsAdminOption({QStringLiteral("enable-index-as-admin")}, QStringLiteral("Index in a separate process running as administrator from now on, then exit."));
    QCommandLineOption disableIndexAsAdminOption({QStringLiteral("disable-index-as-admin")}, QStringLiteral("Stop indexing in a process running as administrator, then exit."));
    QCommandLineOption enableRunAsAdminOption({QStringLiteral("enable-run-as-admin")}, QStringLiteral("Run Everywhere as administrator from now on, then exit."));
    QCommandLineOption disableRunAsAdminOption({QStringLiteral("disable-run-as-admin")}, QStringLiteral("Stop running Everywhere as administrator, then exit."));
    QCommandLineOption adminOption({QStringLiteral("admin")}, QStringLiteral("Run as administrator this time."));
    QCommandLineOption indexAsAdminOption({QStringLiteral("index-as-admin")}, QStringLiteral("Index in a separate process running as administrator this time."));
    if (WindowsStandalone::enabled)
        parser.addOptions({installServiceOption, uninstallServiceOption, startServiceOption, stopServiceOption, enableIndexAsAdminOption,
                           disableIndexAsAdminOption, enableRunAsAdminOption, disableRunAsAdminOption, adminOption, indexAsAdminOption});
    // For finding out why the window stops answering on somebody's computer (stallrecord.h).
    QCommandLineOption recordStallsOption({QStringLiteral("record-stalls")}, QStringLiteral("Note in %LOCALAPPDATA%\\Everywhere\\stalls.txt when the window does not answer, and where it was then."));
    recordStallsOption.setFlags(QCommandLineOption::HiddenFromHelp);
    if (WindowsStandalone::enabled) parser.addOption(recordStallsOption);
    if (WindowsStandalone::enabled)
        parser.addOptions({configOption, appDataOption, noAppDataOption, dbOption, readOnlyOption, noDbOption, loadDelayOption, safeModeOption, noPolicyOption});
    else
        parser.addOptions({configOption, safeModeOption, noPolicyOption});
    parser.addOptions({socketOption, bookmarkShotOption, filterShotOption, importDryOption, newWindowOption, shotOption, searchShotOption, dumpMenusOption, dumpTrayOption, dumpIconsOption, dumpPlacesOption, dumpCommandsOption, dumpLanguagesOption, testOption, windowTestOption, randomTestOption, rubbishTestOption, transferTestOption, optionsShotOption, dialogShotOption, zoomOption, languageOption, questionMarkOption, waitOption, firstInstanceOption, noFirstInstanceOption, instanceOption});
    QCommandLineOption elevationRequested(QStringLiteral("elevation-requested"));
    elevationRequested.setFlags(QCommandLineOption::HiddenFromHelp);
    if (WindowsStandalone::enabled) parser.addOption(elevationRequested);
    // Answer Everything's window-message IPC under this instance name (empty for the default one); for trying it out.
    QCommandLineOption everythingIpcOption(QStringLiteral("everything-ipc-instance"), QStringLiteral("Answer Everything's window IPC as this instance."), QStringLiteral("name"));
    everythingIpcOption.setFlags(QCommandLineOption::HiddenFromHelp);
    if (WindowsStandalone::enabled) parser.addOption(everythingIpcOption);
    // What the sign-in entry passes: with the tray icon and background running on, the window stays hidden.
    QCommandLineOption startupOption(QStringLiteral("startup"));
    startupOption.setFlags(QCommandLineOption::HiddenFromHelp);
    if (WindowsStandalone::enabled) parser.addOption(startupOption);
    // The search, its options and the window switches, in Everything's names (CommandLine::options).
    parser.addOptions(CommandLine::options());
    // Everything's switches that add Everywhere to Windows for this user, or take it out: -install-url-protocol,
    // -uninstall-current-user-desktop-shortcut and the like. They do it, keep the choice in Options, and exit.
    const char *const systemParts[] = {"folder-context-menu", "url-protocol", "efu-association", "start-menu-shortcuts", "desktop-shortcut", "run-on-system-startup"};
    QList<QPair<QString, int>> systemSwitches;  // switch, part (index into systemParts); "install" or "uninstall" is in the name
#ifdef Q_OS_WIN
    const bool systemParts_ = WindowsStandalone::enabled;
    const QList<const char *> forms = {"install-%1", "install-current-user-%1", "uninstall-%1", "uninstall-current-user-%1", "install-all-users-%1", "uninstall-all-users-%1"};
#else
    // On Linux for this user only (the freedesktop places in ShellIntegration); for all users is the packager's.
    const bool systemParts_ = true;
    const QList<const char *> forms = {"install-%1", "install-current-user-%1", "uninstall-%1", "uninstall-current-user-%1"};
#endif
    if (systemParts_) {
        for (int part = 0; part < 6; ++part)
            for (const char *form : forms) {
                const QString name = QString::fromLatin1(form).arg(QString::fromLatin1(systemParts[part]));
                systemSwitches.append({name, part});
                parser.addOption(QCommandLineOption(name, QStringLiteral("Add or remove Everywhere's %1 for %2.")
                                                              .arg(QString::fromLatin1(systemParts[part]).replace(QLatin1Char('-'), QLatin1Char(' ')),
                                                                   name.contains(QLatin1String("all-users")) ? QStringLiteral("all users") : QStringLiteral("this user"))));
            }
    }
    parser.process(app);
    // -question-mark is Everything's spelling of the command line help.
    if (parser.isSet(questionMarkOption)) parser.showHelp(0);
    if (WindowsStandalone::enabled) {
        // The backend this window starts reads these from its environment (DatabaseUse in everywhered).
        if (parser.isSet(dbOption))
            qputenv("EVERYWHERE_DB", QDir::toNativeSeparators(QFileInfo(parser.value(dbOption)).absoluteFilePath()).toLocal8Bit());
        if (parser.isSet(noDbOption)) qputenv("EVERYWHERE_NO_DB", "1");
        if (parser.isSet(readOnlyOption)) qputenv("EVERYWHERE_DB_READ_ONLY", "1");
        if (parser.isSet(loadDelayOption)) qputenv("EVERYWHERE_LOAD_DELAY", QByteArray::number(parser.value(loadDelayOption).toUInt()));
    }
    if (parser.isSet(safeModeOption)) app.setProperty("everywhereSafeMode", true);
    {
        bool asked = false, forThisUser = false;
        QStringList failed;
        Options saved = Options::load();
        const QString program = QCoreApplication::applicationFilePath();
        for (const auto &[name, part] : std::as_const(systemSwitches)) {
            if (!parser.isSet(name)) continue;
            asked = true;
            const bool on = name.startsWith(QLatin1String("install"));
            // The all-users forms change the machine's places; Options shows this user's, so it is left as it was.
            const bool allUsers = name.contains(QLatin1String("all-users"));
            Options ignored;
            Options &choice = allUsers ? ignored : saved;
            forThisUser |= !allUsers;
            ShellIntegration::setAllUsers(allUsers);
            QString why;
            bool ok = true;
            switch (part) {
            case 0: ok = ShellIntegration::setInstalled(ShellIntegration::Item::FolderMenu, on, program, &why); choice.folderContextMenu = on; break;
            case 1: ok = ShellIntegration::setInstalled(ShellIntegration::Item::UrlProtocol, on, program, &why); choice.urlProtocol = on; break;
            case 2: ok = ShellIntegration::setInstalled(ShellIntegration::Item::EfuAssociation, on, program, &why); choice.efuAssociation = on; break;
            case 3: ok = ShellIntegration::setShortcut(ShellIntegration::shortcutPath(ShellIntegration::startMenuFolder()), program, QString(), on, &why); choice.startMenuShortcut = on; break;
            case 4: ok = ShellIntegration::setShortcut(ShellIntegration::shortcutPath(ShellIntegration::desktopFolder()), program, QString(), on, &why); choice.desktopShortcut = on; break;
            default:
#ifdef Q_OS_WIN
                ok = Behavior::setRunEntry(ShellIntegration::runKey(), QStringLiteral("Everywhere"), Behavior::signInCommand(program), on);
#else
                ok = Behavior::setAutostart(ShellIntegration::autostartFolder(), program, on);
#endif
                choice.startOnLogin = on;
                break;
            }
            ShellIntegration::setAllUsers(false);
            if (!ok && allUsers) why += QStringLiteral(" (for all users the program must run as administrator)");
            if (!ok) failed << QStringLiteral("-%1: %2").arg(name, why.isEmpty() ? QStringLiteral("failed") : why.trimmed());
        }
        if (asked) {
            if (forThisUser) saved.save();
            for (const QString &line : std::as_const(failed)) std::fprintf(stderr, "%s\n", qPrintable(line));
            return failed.isEmpty() ? 0 : 1;
        }
    }
#ifdef Q_OS_WIN
    if (parser.isSet(installOption) || parser.isSet(uninstallOption) || parser.isSet(uninstallUserOption)) {
        const QString own = QCoreApplication::applicationDirPath();
        const QString appData = WindowsStandalone::appDataFolder(), localData = WindowsStandalone::localAppDataFolder();
        auto absolute = [](const QString &path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); };
        // The running program has its files open and would write its settings back: it is asked to exit first.
        auto stopRunning = [&] {
            const QString name = parser.isSet(instanceOption) && !parser.value(instanceOption).isEmpty() ? parser.value(instanceOption) : SingleInstance::defaultName();
            CommandLine exit;
            exit.actions << QStringLiteral("exit");
            if (!SingleInstance::forward(name, exit)) return;
            for (int i = 0; i < 100; ++i) {
                QLocalSocket probe;
                probe.connectToServer(SingleInstance::address(name));
                if (!probe.waitForConnected(200)) break;
                probe.abort();
                QThread::msleep(200);
            }
        };
        QString why;
        bool ok = true;
        if (parser.isSet(installOption)) {
            const QString target = absolute(parser.value(installOption));
            ok = SelfInstall::install(own, target, &why);
            if (ok && parser.isSet(installConfigOption)) ok = SelfInstall::installConfig(absolute(parser.value(installConfigOption)), target, appData, &why);
            if (ok && parser.isSet(installLanguageOption)) ok = SelfInstall::installLanguage(parser.value(installLanguageOption).toInt(), target, appData, &why);
            if (ok && !QProcess::startDetached(QDir(target).filePath(QStringLiteral("everywhere.exe")), QProcess::splitCommand(parser.value(installOptionsOption)), target)) {
                ok = false;
                why = QStringLiteral("Cannot start the copy in %1").arg(QDir::toNativeSeparators(target));
            }
        } else if (parser.isSet(uninstallOption)) {
            const QString given = parser.positionalArguments().value(0);
            stopRunning();
            ok = SelfInstall::uninstall(given.isEmpty() ? own : absolute(given), own, &why);
        } else {
            stopRunning();
            ok = SelfInstall::uninstallUser(appData, localData, own, &why);
        }
        if (!ok) std::fprintf(stderr, "%s\n", qPrintable(why));
        return ok ? 0 : 1;
    }
    {
        using WindowsStandalone::Mode;
        QString why;
        int code = -2;  // -2: none of these switches
        // Does it here, or again as administrator when Windows says this account may not.
        auto orElevated = [&](bool done, bool denied, const QString &flag) {
            if (done) return 0;
            if (!denied || WindowsStandalone::isElevated()) return 1;
            const int elevated = WindowsStandalone::runElevatedAndWait({flag}, &why);
            return elevated < 0 ? 1 : elevated;
        };
        if (parser.isSet(installServiceOption)) {
            code = WindowsStandalone::installService(&why) ? 0 : 1;
        } else if (parser.isSet(uninstallServiceOption)) {
            code = WindowsStandalone::uninstallService(&why) ? 0 : 1;
        } else if (parser.isSet(startServiceOption) || parser.isSet(stopServiceOption)) {
            const bool start = parser.isSet(startServiceOption);
            const auto result = WindowsStandalone::controlService(start, &why);
            code = orElevated(result == WindowsStandalone::ControlResult::Done, result == WindowsStandalone::ControlResult::Denied,
                              start ? QStringLiteral("-start-service") : QStringLiteral("-stop-service"));
        } else {
            // The indexing mode is a file beside the program: under Program Files only an administrator may write it.
            const struct { const QCommandLineOption *option; Mode mode; bool enable; const char *flag; } modes[] = {
                {&enableIndexAsAdminOption, Mode::Helper, true, "-enable-index-as-admin"},
                {&disableIndexAsAdminOption, Mode::Helper, false, "-disable-index-as-admin"},
                {&enableRunAsAdminOption, Mode::Administrator, true, "-enable-run-as-admin"},
                {&disableRunAsAdminOption, Mode::Administrator, false, "-disable-run-as-admin"}};
            for (const auto &entry : modes) {
                if (!parser.isSet(*entry.option)) continue;
                const Mode installed = WindowsStandalone::installedMode();
                // Turning one off goes back to indexing as this user; it leaves another mode alone.
                const bool unchanged = entry.enable ? installed == entry.mode : installed != entry.mode;
                const bool written = unchanged || WindowsStandalone::writeIndexingMode(entry.enable ? entry.mode : Mode::Manual);
                code = orElevated(written, !written, QString::fromLatin1(entry.flag));
                if (!written && code != 0 && why.isEmpty()) why = I18n::text("The indexing mode could not be saved.");
                break;
            }
        }
        if (code != -2) {
            if (code != 0 && !why.isEmpty()) std::fprintf(stderr, "%s\n", qPrintable(why));
            return code;
        }
    }
#endif
    const QString language = parser.isSet(languageOption)
                                 ? parser.value(languageOption)
                                 : AppSettings().value(QStringLiteral("options/language"), Options().language).toString();
    if (!parser.isSet(testOption) && !parser.isSet(windowTestOption) && !parser.isSet(dumpCommandsOption))
        I18n::install(app, language);
    if (parser.isSet(dumpPlacesOption)) {
        QFile out(parser.value(dumpPlacesOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        out.write(QStringLiteral("settings=%1\ndata=%2\nsafe-mode=%3\n")
                      .arg(QDir::cleanPath(AppSettings().fileName()), QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + QStringLiteral("/Everywhere")),
                           app.property("everywhereSafeMode").toBool() ? QStringLiteral("1") : QStringLiteral("0"))
                      .toUtf8());
        return 0;
    }
    if (parser.isSet(dumpIconsOption)) {
        // For the window test, on the real platform: what the result list's icons get from the shell (none with -safe-mode).
        QFile out(parser.value(dumpIconsOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        QList<QImage> seen;
        for (const char *suffix : {"txt", "png", "zip", "html", "bat", "mp3", "pdf", "ini"}) {
            const QIcon icon = ResultModel::shellIcon(QStringLiteral("shell-icon.") + QLatin1String(suffix));
            const QImage image = icon.isNull() ? QImage() : icon.pixmap(16).toImage();
            if (!image.isNull() && !seen.contains(image)) seen << image;
        }
        out.write(QStringLiteral("icons=%1\n").arg(seen.size()).toUtf8());
        return 0;
    }
    if (parser.isSet(dumpLanguagesOption)) {
        QFile out(parser.value(dumpLanguagesOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        const auto installed = I18n::catalogs();
        for (const auto &entry : I18n::languages(installed)) {
            const QString status = entry.code.startsWith(QLatin1String("en_")) ? QStringLiteral("built-in")
                : installed.contains(entry.code) ? QStringLiteral("installed") : QStringLiteral("download");
            out.write((entry.code + QLatin1Char('\t') + entry.label + QLatin1Char('\t') + status + QLatin1Char('\n')).toUtf8());
        }
        return 0;
    }

    // What the command line asks of the window.
    const CommandLine request = CommandLine::fromParser(parser);
    const QStringList queries = parser.values(QStringLiteral("s"));
    const bool empty = request.isEmpty();

    QString socket = parser.value(socketOption);
    if (parser.isSet(filterShotOption)) {
        Filter start;
        start.name = QStringLiteral("Everything");
        FilterEditor editor(start);
        editor.setWindowTitle(QStringLiteral("Edit Filter"));
        editor.show();
        return editor.grab().save(parser.value(filterShotOption)) ? 0 : 1;
    }
    if (parser.isSet(bookmarkShotOption)) {
        Bookmark start;
        start.name = QStringLiteral("New Bookmark");
        start.filterName = QStringLiteral("Folder");
        BookmarkEditor editor(start, {QStringLiteral("Everything"), QStringLiteral("Audio"), QStringLiteral("Folder")}, {ResultModel::Name, ResultModel::Size, ResultModel::Path, ResultModel::Modified});
        editor.show();
        const bool saved = editor.grab().save(parser.value(bookmarkShotOption));
        return saved ? 0 : 1;
    }
    if (parser.isSet(importDryOption)) {
        const QString given = parser.value(importDryOption);
        const Importer::Plan plan = Importer::plan({given.section(QLatin1Char(','), 0, 0)}, Importer::PathMap::parse(given.section(QLatin1Char(','), 1)), Options::load(), {});
        for (const QString &line : plan.notes) std::printf("%s\n", qPrintable(line));
        std::printf("filters %lld, bookmarks %lld, searches %lld, run history %lld, tabs %lld, settings %d, keys %d\n", static_cast<long long>(plan.filters.size()),
                    static_cast<long long>(plan.bookmarks.size()), static_cast<long long>(plan.history.size()), static_cast<long long>(plan.runs.size()),
                    static_cast<long long>(plan.tabs.size()), plan.settingsChanged, plan.keysChanged);
        for (const Filter &f : plan.filters) std::printf("  filter %s [%s] %s\n", qPrintable(f.name), qPrintable(f.key), qPrintable(f.query.left(40)));
        for (const QString &h : plan.history) std::printf("  search %s\n", qPrintable(h));
        for (const auto &r : plan.runs) std::printf("  run %s x%u\n", qPrintable(r.path), r.count);
        for (const TabState &t : plan.tabs) std::printf("  tab %s\n", qPrintable(t.query));
        return 0;
    }
#ifdef EVERYWHERE_WITH_TESTS
    if (parser.isSet(testOption)) return selfTest(socket);
    if (parser.isSet(randomTestOption)) return randomTest(socket, parser.value(randomTestOption));
    if (parser.isSet(transferTestOption)) return transferTest(parser.value(transferTestOption), parser.positionalArguments());
    if (parser.isSet(rubbishTestOption)) return rubbishTest(parser.value(rubbishTestOption));
    if (parser.isSet(windowTestOption)) {
        // On Windows the window has no service at a fixed address: the test starts a backend as a normal start
        // does, through the installed service when it runs (the whole machine), else indexing the current folder.
        std::unique_ptr<WindowsStandalone::Backend> backend;
        // The backend keeps its index, journal, properties and run history under %LOCALAPPDATA%\Everywhere: the test's
        // own backend keeps them in a folder of its own, not beside the user's (tests use their own state).
        // It starts from a copy of the saved index, so the first search does not wait for a scan.
        QTemporaryDir backendData;
        if (WindowsStandalone::enabled && backendData.isValid()) {
            const QString real = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + QStringLiteral("/Everywhere");
            const QString own = backendData.path() + QStringLiteral("/Everywhere");
            QDir().mkpath(own);
            for (const QString &name : QDir(real).entryList({QStringLiteral("index-*.db"), QStringLiteral("index-*.names"), QStringLiteral("index-*.props")}, QDir::Files))
                QFile::copy(real + QLatin1Char('/') + name, own + QLatin1Char('/') + name);
            // The backend also runs an ETP server on a free port, for the window's own ETP client to connect to.
            QTcpServer probe;
            if (probe.listen(QHostAddress::LocalHost, 0)) {
                const quint16 etpPort = probe.serverPort();
                probe.close();
                QFile config(own + QStringLiteral("/everywhered.conf"));
                if (config.open(QIODevice::WriteOnly)) {
                    const QByteArray hash = QCryptographicHash::hash("etp-test", QCryptographicHash::Sha256).toHex();
                    config.write("etp-port = " + QByteArray::number(etpPort) + "\netp-user = etp-test\netp-password-sha256 = " + hash + "\n");
                    config.close();
                    qputenv("EVERYWHERE_TEST_ETP_PORT", QByteArray::number(etpPort));
                }
            }
            qputenv("LOCALAPPDATA", QDir::toNativeSeparators(backendData.path()).toLocal8Bit());
        }
        if (WindowsStandalone::enabled && !parser.isSet(socketOption)) {
            backend = std::make_unique<WindowsStandalone::Backend>();
            // EVERYWHERE_TEST_FOLDER: index that folder with this build's backend instead (the service runs its own installed copy).
            const QString folder = qEnvironmentVariable("EVERYWHERE_TEST_FOLDER");
            const bool service = folder.isEmpty() && WindowsStandalone::serviceRunning();
            QString error;
            if (!backend->start(service ? WindowsStandalone::Mode::Service : WindowsStandalone::Mode::Manual, service ? QString() : folder.isEmpty() ? QDir::currentPath() : folder, &error)) {
                std::printf("FAIL: the test could not start an index backend: %s\n", qPrintable(error));
                return 1;
            }
            socket = backend->socket();
        }
        return windowTest(socket);
    }
#else
    if (parser.isSet(testOption) || parser.isSet(windowTestOption) || parser.isSet(randomTestOption)) {
        std::fputs("This build was made without the tests (the dev and release profiles). Build the rc profile to run them.\n", stderr);
        return 2;
    }
#endif

    if (parser.isSet(dialogShotOption)) {
        const QString which = parser.value(dialogShotOption).section(QLatin1Char(':'), 0, 0), file = parser.value(dialogShotOption).section(QLatin1Char(':'), 1);
        std::unique_ptr<QDialog> dialog;
        QString error;
        if (which == QLatin1String("journal")) {
            dialog = std::make_unique<IndexJournalDialog>(socket);
        } else if (which == QLatin1String("runhistory")) {
            QList<RunHistoryDialog::Entry> entries;
            RunHistoryDialog::load(socket, &entries, &error);
            dialog = std::make_unique<RunHistoryDialog>(socket, entries);
        } else if (which == QLatin1String("advancedsort")) {
            dialog = std::make_unique<AdvancedSortDialog>(QList<QPair<int, QString>>{{0, QStringLiteral("Name")}, {2, QStringLiteral("Size")}}, QList<QPair<int, bool>>{{0, false}, {2, true}});
        } else {
            return 1;
        }
        dialog->show();
        QCoreApplication::processEvents();
        const bool saved = dialog->grab().save(file);
        std::printf("%s %s\n", saved ? "saved" : "could not save", qPrintable(file));
        return saved ? 0 : 1;
    }
    if (parser.isSet(optionsShotOption)) {
        // The style and color scheme the window would apply from these settings, so the picture is the dialog people see.
        const Options look = Options::load();
        WinStyle::install(look.colorScheme == Options::SchemeDark || (look.colorScheme == Options::SchemeSystem && WinStyle::systemDark()));
        QGuiApplication::styleHints()->setColorScheme(look.colorScheme == Options::SchemeLight  ? Qt::ColorScheme::Light
                                                      : look.colorScheme == Options::SchemeDark ? Qt::ColorScheme::Dark
                                                                                                : Qt::ColorScheme::Unknown);
        OptionsDialog dialog(look, socket);
        dialog.show();
        dialog.showPage(parser.value(optionsShotOption).section(QLatin1Char(':'), 1).toInt());
        // The page takes its place in the scroll area with the events that wait.
        for (int i = 0; i < 10; ++i) QCoreApplication::processEvents();
        const QString file = parser.value(optionsShotOption).section(QLatin1Char(':'), 0, 0);
        if (qEnvironmentVariableIsSet("EVERYWHERE_DEBUG_SIZE"))
            std::printf("options dialog: size %dx%d, smallest %dx%d, preferred %dx%d | ", dialog.width(), dialog.height(), dialog.minimumSizeHint().width(), dialog.minimumSizeHint().height(), dialog.sizeHint().width(), dialog.sizeHint().height());
        const bool saved = dialog.grab().save(file);
        std::printf("%s %s\n", saved ? "saved" : "could not save", qPrintable(file));
        return saved ? 0 : 1;
    }

    // One window per user: a second launch hands its request to the first and quits.
    const bool testing = parser.isSet(shotOption) || parser.isSet(searchShotOption) || parser.isSet(dumpMenusOption) || parser.isSet(dumpCommandsOption) || parser.isSet(dumpTrayOption);
    // Windows: Everywhere lives in the tray unless told otherwise. Settings saved before that became the default say "off"
    // because off was the default, so they are moved over once.
    if (WindowsStandalone::enabled && !testing && !parser.isSet(testOption) && !parser.isSet(windowTestOption)) {
        AppSettings stored;
        if (!stored.contains(QStringLiteral("windows/trayByDefault"))) {
            stored.setValue(QStringLiteral("options/runInBackground"), true);
            stored.setValue(QStringLiteral("options/showTrayIcon"), true);
            stored.setValue(QStringLiteral("windows/trayByDefault"), true);
            stored.sync();
        }
    }
    auto indexingMode = WindowsStandalone::installedMode();
    // -admin and -index-as-admin choose for this run only; the saved mode is left as it is.
    if (WindowsStandalone::enabled && parser.isSet(adminOption)) indexingMode = WindowsStandalone::Mode::Administrator;
    else if (WindowsStandalone::enabled && parser.isSet(indexAsAdminOption)) indexingMode = WindowsStandalone::Mode::Helper;
    const bool administrator = WindowsStandalone::isElevated();
    if (!testing && !parser.isSet(socketOption) && indexingMode == WindowsStandalone::Mode::Administrator && !administrator) {
        QString error;
        if (parser.isSet(elevationRequested)) {
            error = I18n::text("The search window did not receive administrator privileges.");
        } else {
            QStringList arguments = QCoreApplication::arguments().mid(1);
            arguments.prepend(QStringLiteral("--elevation-requested"));
            if (WindowsStandalone::elevate(QCoreApplication::applicationFilePath(), arguments, false, &error)) return 0;
        }
        QMessageBox::warning(nullptr, I18n::text("Everywhere Index"), error);
        return 1;
    }
    // A new window is a window of the running program, not another program: the request says so and the first one opens it.
    const bool wantsNewWindow = parser.isSet(newWindowOption) || Options::load().newWindowOnRun;
    const bool alone = administrator;
    const QString instanceName = parser.isSet(instanceOption) && !parser.value(instanceOption).isEmpty()
                                     ? parser.value(instanceOption)
                                     : SingleInstance::defaultName();
    // The window title's $i: the name given with -instance, empty for the default instance.
    if (parser.isSet(instanceOption)) app.setProperty("everywhereInstance", parser.value(instanceOption));
    if (!testing && !alone) {
        const auto isRunning = [&instanceName] {
            QLocalSocket probe;
            probe.connectToServer(SingleInstance::address(instanceName));
            return probe.waitForConnected(300);
        };
        CommandLine handed = request;
        handed.activation = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
        if (wantsNewWindow) handed.actions.prepend(QStringLiteral("new-window"));
        // -first-instance runs only when none is up; -no-first-instance only hands the request over.
        if (isRunning() && parser.isSet(firstInstanceOption)) return 0;
        if (!isRunning() && parser.isSet(noFirstInstanceOption)) return 0;
        if (SingleInstance::forward(instanceName, handed)) {
            // -wait: stay until the window that took the request is gone.
            if (parser.isSet(waitOption)) {
                while (true) {
                    QLocalSocket probe;
                    probe.connectToServer(SingleInstance::address(instanceName));
                    if (!probe.waitForConnected(200)) break;
                    probe.abort();
                    QThread::msleep(200);
                }
            }
            return 0;
        }
        // -exit with nothing running: there is nothing to end, and no window to open for it.
        if (request.actions.contains(QStringLiteral("exit"))) return 0;
    }

#ifdef Q_OS_WIN
    if (const QString asked = qEnvironmentVariable("EVERYWHERE_STALLS"); !asked.isEmpty()) app.record(asked);
    else if (parser.isSet(recordStallsOption)) app.record(QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath(QStringLiteral("Everywhere/stalls.txt")));
#endif

    std::unique_ptr<WindowsStandalone::Backend> standalone;
    QString indexedFolder, standaloneError;
    // A window picture of results (--screenshot) needs the index too, so it starts the backend as a normal launch does.
    if (WindowsStandalone::enabled && (!testing || parser.isSet(shotOption)) && !parser.isSet(socketOption)) {
        standalone = std::make_unique<WindowsStandalone::Backend>();
        indexedFolder = AppSettings().value(QStringLiteral("windows/indexedFolder")).toString();
        socket = standalone->socket();
        // A picture waits for the index; the window shows at once and says "Loading..." until it is there.
        if (testing) standalone->start(indexingMode, indexedFolder, &standaloneError);
    }
    std::function<void(const QString &)> indexLoaded;
    if (standalone && !testing)
        standalone->begin(indexingMode, indexedFolder, [&indexLoaded](const QString &error) { if (indexLoaded) indexLoaded(error); });
    MainWindow window(socket);
#ifdef Q_OS_WIN
    if (standalone) standalone->unread = [&window](const QString &what) { window.showMessage(what); };
    // Programs written for Everything (Start11 among them) find it by a window and ask it through window messages.
    // Off unless the Options checkbox (or the switch) asks, and it never takes the name of a running Everything.
    // The instance name is for a copy running beside an Everything that keeps the default name.
    std::unique_ptr<EverythingIpc> everythingIpc;
    QString everythingIpcError;
    const QString everythingInstance = parser.isSet(everythingIpcOption) ? parser.value(everythingIpcOption)
                                                                         : AppSettings().value(QStringLiteral("windows/everythingIpcInstance")).toString();
    auto setEverythingIpc = [&](bool on, bool report) {
        if (!on) {
            everythingIpc.reset();
            return;
        }
        if (everythingIpc) return;
        auto server = std::make_unique<EverythingIpc>(socket);
        // Everything_Exit: the program exits, as with -exit.
        QObject::connect(server.get(), &EverythingIpc::exitRequested, &window, [&window] {
            CommandLine exit;
            exit.actions << QStringLiteral("exit");
            window.applyCommandLine(exit);
        });
        QString error;
        if (server->start(everythingInstance, &error)) everythingIpc = std::move(server);
        else if (error.isEmpty()) return;  // another window of this program already answers
        else if (report) QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
        else everythingIpcError = error;
    };
    if (!testing) setEverythingIpc(parser.isSet(everythingIpcOption) || window.options().everythingIpc, false);
    QObject::connect(&window, &MainWindow::everythingIpcChanged, &app, [&](bool on) { setEverythingIpc(on, true); });
    // A running Everything keeps its name, and that is expected whenever both are installed, so starting up says so in the status line
    // instead of in a box that has to be dismissed at every launch. (Turning the option on in Options still answers with a box.)
    if (!everythingIpcError.isEmpty())
        QTimer::singleShot(0, &window, [&window, everythingIpcError] { window.showMessage(everythingIpcError); });
    // Everything plug-ins (decision 0005) run in a host process of their own, started for the ones turned on. None with -safe-mode
    // or in a window test, which starts its own.
    Plugins::Manager plugins;
    plugins.setSocket(socket);
#endif
    // Options > General: a newer release is said in the status line, once, when there is one.
    if (!testing && window.options().checkUpdates)
        UpdateCheck::check(&window, QCoreApplication::applicationVersion(), [&window](const QString &newer) {
            if (!newer.isEmpty()) window.showMessage(I18n::text("Everywhere %1 is available: %2").arg(newer, MainWindow::projectUrl(QStringLiteral("releases")).toString()), false);
        });
    if (standalone) {
        // Options changed the backend's config file (the servers, the database, the journal): it reads it when it starts.
        QObject::connect(&window, &MainWindow::backendRestartRequested, &app, [&] {
            QString error;
            if (!standalone->start(indexingMode, indexedFolder, &error)) QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
            else window.showMessage(I18n::text("The index restarted with the new settings."), false);
        });
        auto setFolder = [&](const QString &folder) {
            QString error;
            if (!standalone->start(indexingMode, folder, &error)) {
                QString restoreError;
                standalone->start(indexingMode, indexedFolder, &restoreError);
                QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
                return;
            }
            standaloneError.clear();
            indexedFolder = folder;
            AppSettings settings;
            settings.setValue(QStringLiteral("windows/indexedFolder"), folder);
            settings.sync();
            if (settings.status() != QSettings::NoError)
                QMessageBox::warning(&window, I18n::text("Everywhere Index"),
                                     I18n::text("The indexed folder could not be saved in the settings directory."));
            window.runSearch();
        };
        auto chooseFolder = [&, setFolder] {
            // Wine's shell dialog can leave a valid typed folder in the filename field.
            QFileDialog::Options options = QFileDialog::ShowDirsOnly;
            if (WindowsStandalone::runningUnderWine()) options |= QFileDialog::DontUseNativeDialog;
            const QString folder = QFileDialog::getExistingDirectory(
                &window, I18n::text("Choose Indexed Folder..."),
                indexedFolder.isEmpty() ? QDir::homePath() : indexedFolder, options);
            if (!folder.isEmpty()) setFolder(folder);
        };
        QObject::connect(&window, &MainWindow::indexFolderRequested, &app, chooseFolder);
        QObject::connect(&window, &MainWindow::indexFixedDrivesRequested, &app, [setFolder] { setFolder(QString()); });
        QObject::connect(&window, &MainWindow::indexVolumeRequested, &app, setFolder);
        QObject::connect(&window, &MainWindow::indexingModeRequested, &app, [&](int requested, bool removeService) {
            const auto chosen = requested == 3 ? WindowsStandalone::Mode::Service
                : requested == 2 ? WindowsStandalone::Mode::Administrator
                : requested == 1 ? WindowsStandalone::Mode::Helper
                : WindowsStandalone::Mode::Manual;
            const auto previous = WindowsStandalone::installedMode();
            // Everything's service checkbox: unchecked stops and uninstalls the service.
            if (removeService && WindowsStandalone::serviceInstalled()) {
                standalone->stop();
                QString removeError;
                if (!WindowsStandalone::uninstallService(&removeError)) {
                    QMessageBox::warning(&window, I18n::text("Everywhere Index"), removeError);
                    QString restartError;
                    standalone->start(previous, indexedFolder, &restartError);
                    return;
                }
                if (chosen == previous) {
                    QString restartError;
                    if (!standalone->start(previous, indexedFolder, &restartError))
                        QMessageBox::warning(&window, I18n::text("Everywhere Index"), restartError);
                    else
                        window.runSearch();
                    return;
                }
            }
            if (chosen == WindowsStandalone::Mode::Service && (!WindowsStandalone::serviceInstalled() || !WindowsStandalone::serviceRunning())) {
                const auto answer = QMessageBox::question(
                    &window, I18n::text("Everywhere Index"),
                    I18n::text("The Everywhere service is not installed or not running. Install and start it now?\n\nWindows will ask for administrator approval. The service keeps its own copy of the program under ProgramData."),                    QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
                if (answer != QMessageBox::Yes) return;
                QString installError;
                if (!WindowsStandalone::installService(&installError)) {
                    QMessageBox::warning(&window, I18n::text("Everywhere Index"), installError);
                    return;
                }
            }
            if (!WindowsStandalone::writeIndexingMode(chosen)) {
                QMessageBox::warning(&window, I18n::text("Everywhere Index"), I18n::text("The indexing mode could not be saved."));
                return;
            }
            if (chosen == WindowsStandalone::Mode::Administrator && !WindowsStandalone::isElevated()) {
                // In this mode the whole window runs elevated, so it restarts elevated like Everything does.
                QString error;
                if (WindowsStandalone::elevate(QCoreApplication::applicationFilePath(),
                                               QCoreApplication::arguments().mid(1), false, &error)) {
                    QCoreApplication::quit();
                } else {
                    WindowsStandalone::writeIndexingMode(previous);
                    QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
                }
                return;
            }
            QString error;
            if (!standalone->start(chosen, indexedFolder, &error)) {
                WindowsStandalone::writeIndexingMode(previous);
                QString ignored;
                standalone->start(previous, indexedFolder, &ignored);
                QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
                return;
            }
            indexingMode = chosen;
            window.runSearch();
        });
        QObject::connect(&window, &MainWindow::serviceInstallRequested, &app, [&] {
            if (QMessageBox::question(&window, I18n::text("Everywhere Index"),
                                      I18n::text("Install or update the Everywhere service now?"),
                                      QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
                return;
            QString error;
            if (!WindowsStandalone::installService(&error)) {
                QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
                return;
            }
            QMessageBox::information(&window, I18n::text("Everywhere Index"),
                                     I18n::text("The Everywhere service is installed and running."));
            if (indexingMode == WindowsStandalone::Mode::Service) {
                QString restartError;
                if (standalone->start(WindowsStandalone::Mode::Service, indexedFolder, &restartError))
                    window.runSearch();
                else
                    QMessageBox::warning(&window, I18n::text("Everywhere Index"), restartError);
            }
        });
        // Plug-ins ask the index as soon as they start, so they start when it is there.
        indexLoaded = [&](const QString &error) {
#ifdef Q_OS_WIN
            plugins.apply(window.options().pluginsEnabled, window.options().pluginsOn);
#endif
            if (!error.isEmpty()) QMessageBox::warning(&window, I18n::text("Everywhere Index"), error);
        };
        QTimer::singleShot(0, &window, [&] {
            if (!standaloneError.isEmpty())
                QMessageBox::warning(&window, I18n::text("Everywhere Index"), standaloneError);
        });
    }
    QString problem;
    if (!empty && !window.applyCommandLine(request, &problem)) std::fprintf(stderr, "everywhere: %s\n", qPrintable(problem));
    // Each search given after the first opens a tab of its own.
    for (int i = 1; i < queries.size(); ++i) {
        CommandLine more;
        more.hasSearch = true;
        more.search = queries[i];
        more.newTab = true;
        window.applyCommandLine(more);
    }
    if (parser.isSet(dumpCommandsOption)) {
        QFile out(parser.value(dumpCommandsOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        for (const CommandInfo &c : window.commands()) out.write((c.id + QLatin1Char('\t') + c.title + QLatin1Char('\t') + c.defaults.join(QStringLiteral(", ")) + QLatin1Char('\n')).toUtf8());
        return 0;
    }
    if (parser.isSet(dumpTrayOption)) {
        QFile out(parser.value(dumpTrayOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        Options o = window.options();
        o.showTrayIcon = true;
        window.applyOptions(o);
        QCoreApplication::processEvents();
        const bool shown = window.trayIcon() && window.trayIcon()->isVisible();
        o.showTrayIcon = false;
        window.applyOptions(o);
        QCoreApplication::processEvents();
        const bool gone = window.trayIcon() == nullptr;
        out.write(QStringLiteral("available=%1 shown=%2 gone=%3").arg(QSystemTrayIcon::isSystemTrayAvailable()).arg(shown).arg(gone).toUtf8() + '\n');
        return 0;
    }
    if (parser.isSet(dumpMenusOption)) {
        QFile out(parser.value(dumpMenusOption));
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
        std::function<void(QMenu *, const QString &)> walk = [&](QMenu *menu, const QString &prefix) {
            if (menu->menuAction()) emit menu->aboutToShow();
            int n = 0;
            for (QAction *a : menu->actions()) {
                QStringList keys;
                for (const QKeySequence &k : a->shortcuts()) keys << k.toString(QKeySequence::PortableText);
                const QString path = prefix + QString::number(n++);
                QJsonObject o{{QStringLiteral("path"), path}, {QStringLiteral("text"), a->isSeparator() ? QString() : a->text()}, {QStringLiteral("separator"), a->isSeparator()},
                              {QStringLiteral("submenu"), a->menu() != nullptr}, {QStringLiteral("keys"), keys.join(QStringLiteral(", "))}, {QStringLiteral("checkable"), a->isCheckable()}};
                out.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
                if (a->menu()) walk(a->menu(), path + QLatin1Char('.'));
            }
        };
        int top = 0;
        for (QAction *a : window.menuBar()->actions()) {
            const QString path = QString::number(top++);
            QJsonObject o{{QStringLiteral("path"), path}, {QStringLiteral("text"), a->text()}, {QStringLiteral("separator"), false}, {QStringLiteral("submenu"), true}, {QStringLiteral("keys"), QString()}, {QStringLiteral("checkable"), false}};
            out.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
            if (a->menu()) walk(a->menu(), path + QLatin1Char('.'));
        }
        return 0;
    }
    window.runSearch();
#ifdef Q_OS_UNIX
    // What was searched for, bookmarks, servers' passwords and small pictures of files are this account's own, also where home
    // folders are open to others. (A link leads to a folder that is the user's to arrange.)
    if (!testing)
        for (const auto place : {QStandardPaths::GenericConfigLocation, QStandardPaths::GenericCacheLocation}) {
            const QString folder = QStandardPaths::writableLocation(place) + QStringLiteral("/Everywhere");
            if (!QDir().mkpath(folder) || QFileInfo(folder).isSymLink()) continue;
            const QFile::Permissions had = QFile::permissions(folder), own = had & (QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            if (had & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther)) QFile::setPermissions(folder, own);
        }
#endif
    SingleInstance instance;
    if (!testing && !administrator && instance.listen(instanceName)) {
        QObject::connect(&instance, &SingleInstance::received, &window, [&window](const CommandLine &received) { window.takeRequest(received); });
        // The program was everywhere: what Options > General made for that file beside this one points here now.
        const QStringList unmoved = ShellIntegration::followRename(QCoreApplication::applicationFilePath());
        if (!unmoved.isEmpty()) window.showMessage(unmoved.join(QLatin1Char(' ')));
        // A read-only home folder, or a file of root's after `sudo everywhere`: better said than found out at the next start.
        QTimer::singleShot(1500, &window, [&window] { window.checkSettingsFile(); });
    }
    // Started at sign-in, the window stays hidden when the tray icon is there to bring it back.
    const bool quietStart = WindowsStandalone::enabled && !testing &&
                            Behavior::startsHidden(parser.isSet(startupOption), window.options().showTrayIcon,
                                                   window.options().runInBackground, QSystemTrayIcon::isSystemTrayAvailable());
    if (!quietStart) window.show();
    // EVERYWHERE_TIMES=<when it was started, in milliseconds since 1970> (tools/bench/window-times.py): prints how long it took until
    // the window was there and until it showed rows, and the same for showing it again after it was hidden, and ends.
    if (const qint64 started = qEnvironmentVariable("EVERYWHERE_TIMES").toLongLong(); started > 0) {
        std::printf("shown %lld\n", static_cast<long long>(QDateTime::currentMSecsSinceEpoch() - started));
        QObject::connect(window.model(), &ResultModel::searchFinished, &app, [&window, &app, started] {
            window.view()->viewport()->repaint();
            std::printf("rows %lld\n", static_cast<long long>(QDateTime::currentMSecsSinceEpoch() - started));
            QTimer::singleShot(1000, &app, [&window, &app] {
                window.hide();
                QTimer::singleShot(1000, &app, [&window, &app] {
                    QElapsedTimer again;
                    again.start();
                    window.show();
                    QCoreApplication::processEvents();
                    window.view()->viewport()->repaint();
                    std::printf("again %lld\n", static_cast<long long>(again.elapsed()));
                    std::fflush(stdout);
                    QTimer::singleShot(1000, &app, [&app] { app.quit(); });
                });
            });
        }, Qt::SingleShotConnection);
    }
    if (parser.isSet(searchShotOption)) {
        const QString file = parser.value(searchShotOption);
        QTimer::singleShot(800, &app, [&window, file, &app] {
            QWidget *box = window.searchBox();
            const QString base = file.endsWith(QLatin1String(".png")) ? file.chopped(4) : file;
            // Without the focus: a hidden window gets it or not depending on timing, and the box draws its focus line only with it,
            // which made the pictures differ from run to run.
            box->setFocusPolicy(Qt::NoFocus);
            box->clearFocus();
            bool saved = box->grab().save(base + QStringLiteral("-empty.png"));
            for (QToolButton *button : window.searchBox()->findChildren<QToolButton *>())
                if (button->defaultAction() == window.searchIconAction()) std::printf("search icon with no text: indicator %d, tooltip \"%s\", mouse events kept %d ", button->property("indicator").toBool() ? 1 : 0, qPrintable(button->toolTip()), button->testAttribute(Qt::WA_TransparentForMouseEvents) ? 0 : 1);
            window.setQuery(QStringLiteral("abc"));
            QTimer::singleShot(300, &app, [&window, base, &app, saved] {
                bool both = saved && window.searchBox()->grab().save(base + QStringLiteral("-text.png"));
                for (QToolButton *button : window.searchBox()->findChildren<QToolButton *>())
                    if (button->defaultAction() == window.searchIconAction()) std::printf("with text: indicator %d, tooltip \"%s\" ", button->property("indicator").toBool() ? 1 : 0, qPrintable(button->toolTip()));
                // The clear button as it looks under the mouse (the attribute is what the mouse would set).
                for (QToolButton *button : window.searchBox()->findChildren<QToolButton *>()) button->setAttribute(Qt::WA_UnderMouse, true);
                window.searchBox()->update();
                both = window.searchBox()->grab().save(base + QStringLiteral("-hover.png")) && both;
                for (QToolButton *button : window.searchBox()->findChildren<QToolButton *>()) button->setAttribute(Qt::WA_UnderMouse, false);
                // The tab bar, with two tabs so it shows.
                Options shown = window.options();
                shown.alwaysShowTabs = true;
                window.applyOptions(shown);
                window.newTab();
                QTimer::singleShot(400, &app, [&window, base, &app, both] {
                    bool all = both;
                    if (auto *tabs = window.findChild<QTabBar *>()) all = tabs->grab().save(base + QStringLiteral("-tabs.png")) && all;
                    all = window.statusBar()->grab().save(base + QStringLiteral("-status.png")) && all;
                    if (qEnvironmentVariableIsSet("EVERYWHERE_DEBUG_STATUS")) {
                        std::printf("status bar %dx%d margins %d,%d,%d,%d | ", window.statusBar()->width(), window.statusBar()->height(), window.statusBar()->contentsMargins().left(), window.statusBar()->contentsMargins().top(), window.statusBar()->contentsMargins().right(), window.statusBar()->contentsMargins().bottom());
                        for (QWidget *w : window.statusBar()->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) std::printf("  %s y=%d h=%d %s | ", w->metaObject()->className(), w->y(), w->height(), w->isVisible() ? "visible" : "hidden");
                    }
                    // The top of the window: the menu, the tabs and the search box.
                    window.resize(900, 520);
                    QCoreApplication::processEvents();
                    all = window.grab().copy(0, 0, window.grab().width(), window.grab().height() / 3).save(base + QStringLiteral("-top.png")) && all;
                    // The menu bar with its first item highlighted (the one under the mouse).
                    if (!window.menuBar()->actions().isEmpty()) {
                        window.menuBar()->setActiveAction(window.menuBar()->actions().first());
                        QCoreApplication::processEvents();
                        all = window.menuBar()->grab().save(base + QStringLiteral("-menuhover.png")) && all;
                        window.menuBar()->setActiveAction(nullptr);
                    }
                    // The same with every icon button under the mouse, to compare their squares.
                    QList<QWidget *> hovered;
                    for (QAbstractButton *b : window.findChildren<QAbstractButton *>()) {
                        const QByteArray name = b->metaObject()->className();
                        if (name == "CloseButton" || name == "QLineEditIconButton" || b->property("iconButton").toBool()) hovered << b;
                    }
                    // The window is on the real desktop: whatever the real pointer is over (once the scroll bar, drawn
                    // wide with its arrows) is taken out from under it, so only these buttons look hovered.
                    for (QWidget *w : window.findChildren<QWidget *>()) w->setAttribute(Qt::WA_UnderMouse, hovered.contains(w));
                    window.update();
                    QCoreApplication::processEvents();
                    all = window.grab().save(base + QStringLiteral("-hoverall.png")) && all;
                    for (QWidget *b : hovered) b->setAttribute(Qt::WA_UnderMouse, false);
                    // A field with Qt's own clear button, as the Options and other dialogs have.
                    auto *probe = new QLineEdit;
                    probe->setClearButtonEnabled(true);
                    probe->setText(QStringLiteral("abc"));
                    probe->resize(260, 32);
                    probe->show();
                    // The button fades in; wait for it.
                    QTimer::singleShot(700, &app, [&window, probe, base, &app, all] {
                        bool done = probe->grab().save(base + QStringLiteral("-clear.png")) && all;
                        // What the chevron of the search box shows (the history, or a note that there is none): the popup is
                        // picked up while it is open, since showing it waits until it is closed.
                        QTimer::singleShot(500, &app, [base] {
                            if (QWidget *popup = QApplication::activePopupWidget()) {
                                popup->grab().save(base + QStringLiteral("-history.png"));
                                popup->close();
                            }
                        });
                        window.showSearchHistory(true);
                        std::printf("%s %s\n", done ? "saved" : "could not save", qPrintable(base));
                        app.exit(done ? 0 : 1);
                    });
                });
            });
        });
    }
    if (parser.isSet(shotOption)) {
        const QString file = parser.value(shotOption);
        // Wait for the search to finish and the first rows to arrive, then take the picture.
        const int wait = parser.isSet(QStringLiteral("preview")) ? 1500 : 500;
        auto tries = std::make_shared<int>(0);
        QObject::connect(window.model(), &ResultModel::searchFinished, &app, [&window, file, &app, wait, tries](bool ok, const QString &, qint64) {
            // On Windows the index may still be filling when the first search ends: search again for a few seconds until there are rows.
            if (WindowsStandalone::enabled && ok && window.model()->rowCount() == 0 && ++*tries <= 12) {
                QTimer::singleShot(1000, &window, [&window] { window.runSearch(); });
                return;
            }
            QTimer::singleShot(wait, &app, [&window, file, &app, ok] {
                // EVERYWHERE_SHOT_SELECT=1 selects the first row first, to show the status bar with a selection.
                if (ok && qEnvironmentVariableIsSet("EVERYWHERE_SHOT_SELECT") && window.model()->rowCount() > 0) window.selectOnly(0);
                // EVERYWHERE_SHOT_DRAG=quick|selected|rubber: with the mouse events a person's hand would send, from row 2 to row 5 (quick: pressed on a
                // row that is not selected and moved, so rows are selected; selected: row 2 is selected and the mouse let go first, then pressed and
                // moved, so Qt starts to drag the files and the run stays in its drag loop; rubber: pressed on the empty space at the right of the
                // columns and moved to the left over the rows).
                // EVERYWHERE_SHOT_PANES=1: splits right, then down, and walks the panes with the window-manager commands, then opens a
                // window with this layout; says which pane is the working one after each step, and how many panes the new window has.
                if (ok && qEnvironmentVariableIsSet("EVERYWHERE_SHOT_PANES")) {
                    auto step = [&](const char *id) {
                        const bool ran = window.runCommand(QString::fromLatin1(id));
                        QCoreApplication::processEvents();
                        std::printf("%s: ran %d, panes %d, working %d, tabs here %d | ", id, ran ? 1 : 0, window.paneCount(), window.hostPaneIndex(), window.tabCount());
                    };
                    step("Split View/Split Right");
                    step("Split View/Split Down");
                    step("Split View/Focus Pane Left");
                    step("Split View/Focus Pane Right");
                    step("Split View/Focus Pane Up");
                    step("Split View/Focus Pane Down");
                    step("Split View/Focus Pane Left");
                    const int before = static_cast<int>(QApplication::topLevelWidgets().size());
                    window.newWindowWithLayout();
                    QCoreApplication::processEvents();
                    for (QWidget *w : QApplication::topLevelWidgets())
                        if (auto *other = qobject_cast<MainWindow *>(w); other && other != &window)
                            std::printf("new window: panes %d, working %d, top-level widgets %d -> %d", other->paneCount(), other->hostPaneIndex(), before, static_cast<int>(QApplication::topLevelWidgets().size()));
                    std::puts("");
                }
                // EVERYWHERE_SHOT_DROP=1: drops a folder (the program's own) on the search box, the search box with Ctrl, the menu bar,
                // the first tab and the tab bar beside the tabs, as Explorer would, and says what each did (tabs and the search).
                if (ok && qEnvironmentVariableIsSet("EVERYWHERE_SHOT_DROP")) {
                    auto *mime = new QMimeData;
                    mime->setUrls({QUrl::fromLocalFile(QCoreApplication::applicationDirPath())});
                    auto dropOn = [&](QWidget *target, const QPoint &at, Qt::KeyboardModifiers mods, const char *what) {
                        QDragEnterEvent enter(at, Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, mods);
                        QCoreApplication::sendEvent(target, &enter);
                        QDropEvent drop(QPointF(at), Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, mods);
                        QCoreApplication::sendEvent(target, &drop);
                        QCoreApplication::processEvents();
                        std::printf("%s: accepted %d, tabs %d, current %d, search %s | ", what, drop.isAccepted() ? 1 : 0, window.tabCount(), window.currentTab(), qPrintable(window.query()));
                    };
                    Options shown = window.options();
                    shown.alwaysShowTabs = true;
                    window.applyOptions(shown);
                    auto *tabs = window.findChild<QTabBar *>();
                    dropOn(window.searchBox(), QPoint(20, 10), Qt::NoModifier, "search box");
                    dropOn(window.searchBox(), QPoint(20, 10), Qt::ControlModifier, "search box with Ctrl");
                    dropOn(window.menuBar(), QPoint(300, 8), Qt::NoModifier, "menu bar");
                    window.setQuery(QStringLiteral("abc"));
                    dropOn(tabs, tabs->tabRect(0).center(), Qt::ControlModifier, "first tab with Ctrl");
                    QWidget *row = tabs->parentWidget();
                    dropOn(row, QPoint(row->width() - 30, tabs->geometry().center().y()), Qt::NoModifier, "beside the tabs");
                    std::puts("");
                }
                if (ok && qEnvironmentVariableIsSet("EVERYWHERE_SHOT_DRAG") && window.model()->rowCount() > 5) {
                    QTableView *table = window.findChild<QTableView *>();
                    const QString mode = qEnvironmentVariable("EVERYWHERE_SHOT_DRAG");
                    QWidget *viewport = table->viewport();
                    auto spot = [&](int row) { return QPoint(60, table->visualRect(table->model()->index(row, ResultModel::Name)).center().y()); };
                    auto send = [&](QEvent::Type type, const QPoint &p, Qt::MouseButtons buttons) {
                        QMouseEvent event(type, QPointF(p), viewport->mapToGlobal(QPointF(p)), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
                        QCoreApplication::sendEvent(viewport, &event);
                        QCoreApplication::processEvents();
                    };
                    QPoint start = spot(1);
                    if (mode == QLatin1String("rubber")) start = QPoint(viewport->width() - 4, spot(1).y());
                    if (mode == QLatin1String("preselected")) window.selectOnly(1);
                    if (mode == QLatin1String("selected")) {
                        send(QEvent::MouseButtonPress, start, Qt::LeftButton);
                        send(QEvent::MouseButtonRelease, start, Qt::NoButton);
                        QElapsedTimer pause;
                        pause.start();
                        while (pause.elapsed() < 700) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                        std::printf("after the first click: %d selected, row 2 selected: %d ", static_cast<int>(table->selectionModel()->selectedRows().size()), table->selectionModel()->isSelected(table->model()->index(1, ResultModel::Name)) ? 1 : 0);
                    }
                    send(QEvent::MouseButtonPress, start, Qt::LeftButton);
                    for (int row = 2; row <= 4; ++row) send(QEvent::MouseMove, mode == QLatin1String("rubber") ? QPoint(viewport->width() - 4 - row * 60, spot(row).y()) : spot(row), Qt::LeftButton);
                    if (qEnvironmentVariableIsSet("EVERYWHERE_SHOT_RUBBER")) window.grab().save(file + QStringLiteral(".drag.png"));
                    send(QEvent::MouseButtonRelease, spot(4), Qt::NoButton);
                    std::printf("%s: %d rows selected, drag enabled again: %d", qPrintable(mode), static_cast<int>(table->selectionModel()->selectedRows().size()), table->dragEnabled() ? 1 : 0);
                }
                const bool saved = ok && window.grab().save(file);
                std::printf("%s %s\n", saved ? "saved" : "could not save", qPrintable(file));
                app.exit(saved ? 0 : 1);
            });
        });
    }
    SessionEnd::follow(&window);
    const int code = app.exec();
    // -restart: the next copy starts once this one no longer answers launches, under the same name.
    if (app.property("everywhereRestart").toBool()) {
        instance.stop();
        QStringList again;
        if (parser.isSet(instanceOption)) again << QStringLiteral("-instance") << parser.value(instanceOption);
        QProcess::startDetached(QCoreApplication::applicationFilePath(), again);
    }
    // A thread that waits for a drive which does not answer cannot be ended otherwise.
    if (!SlowReads::allDone(1000)) {
        instance.stop();
        QSettings().sync();
        std::fflush(nullptr);
        std::_Exit(code);
    }
    return code;
}

