#include "i18n.h"
#include "longaction.h"
#include "mainwindow.h"
#include "files.h"
#include "shellmenu.h"
#include "indexswitches.h"
#include "windowsstandalone.h"
#include "menustatus.h"
#include "splitview.h"
#include "titlebar.h"
#include <QPainter>
#include <QStatusTipEvent>
#include "tooltips.h"
#include "menuhints.h"

#include <QMimeDatabase>
#include <QtEndian>
#include <QFrame>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <climits>
#include <utility>

#include <QAction>
#include <QPaintEvent>
#include <QApplication>
#include <algorithm>
#include <numeric>
#include <QClipboard>
#include <QComboBox>
#include <QAbstractItemView>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QCheckBox>
#include <QDockWidget>
#include <QFileSystemModel>
#include <QInputDialog>
#include <QTreeView>
#include <QSystemTrayIcon>
#include <QStandardPaths>
#include <QListWidget>
#include <QTreeWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QDropEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QActionGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QTextBrowser>
#include <QFormLayout>
#include <QSpinBox>
#include <QProcess>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QProgressDialog>
#include <QSaveFile>
#include <QTextStream>
#include <QHeaderView>
#include <QItemSelection>
#include <QRubberBand>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QScrollBar>
#include <QSplitter>
#include <QCompleter>
#include <QInputDialog>
#include <QStringListModel>
#include <QStyleHints>
#include <QTabBar>
#include <QToolButton>
#include <QStyleFactory>
#include "winstyle.h"
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QStatusBar>
#include <QTableView>
#include <QListView>
#include <QStyledItemDelegate>
#include <QUrl>

#include "behavior.h"
#include "bookmarkeditor.h"
#include "choices.h"
#include "filtereditor.h"
#include "bookmarksdialog.h"
#include "look.h"
#include "advancedsearch.h"
#include "filtersdialog.h"
#include "toolsdialogs.h"
#include "indexpages.h"
#include "editdialogs.h"
#include "historydialog.h"
#include "importdialog.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "previewpane.h"
#include "thumbnails.h"
#include "windowsclipboard.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QIconEngine>
#ifdef Q_OS_WIN
#include "glyphs.h"
#endif

#include "mainwindow_p.h"
#include "sidebar.h"
#include "spoken.h"

void MainWindow::setViewMode(int mode) { setThumbnailSize(Options::ThumbnailPresets[qBound(0, mode, 3)]); }

// One step of the size, 16 pixels: from details it goes to the size last used, and below the smallest back to details.
void MainWindow::stepViewMode(int by) {
    const int now = m_options.thumbnailSize;
    if (now == 0) {
        if (by > 0) setThumbnailSize(m_options.lastThumbnailSize);
        return;
    }
    const int next = now + by * Options::ThumbnailStep;
    setThumbnailSize(next < Options::MinThumbnail ? 0 : next);
}

void MainWindow::applyActions(const QStringList &actions) {
    int x = INT_MIN, y = INT_MIN, w = 0, h = 0;
    bool restartBackend = false;
    QStringList renamePaths, copyPaths, movePaths;
    for (const QString &a : actions) {
        const QString name = a.section(QLatin1Char('='), 0, 0);
        const QString value = a.contains(QLatin1Char('=')) ? a.section(QLatin1Char('='), 1) : QString();
        auto state = [this](Qt::WindowState flag, bool on) { setWindowState(on ? windowState() | flag : windowState() & ~flag); };
        if (name == QLatin1String("enable-result-omissions") || name == QLatin1String("disable-result-omissions")) {
            setOmitting(name == QLatin1String("enable-result-omissions"));
        } else if (name == QLatin1String("enable-temp-result-omissions") || name == QLatin1String("disable-temp-result-omissions")) {
            setOmittingTemporarily(name == QLatin1String("enable-temp-result-omissions"));
        } else if (name == QLatin1String("home")) {
            searchHome();
        } else if (name == QLatin1String("filelist")) {
            if (!value.isEmpty()) openFileList(value);
        } else if (name == QLatin1String("bookmark")) {
            for (const Bookmark &b : loadBookmarks())
                if (b.name.compare(value, Qt::CaseInsensitive) == 0) {
                    openBookmark(b);
                    break;
                }
        } else if (name == QLatin1String("sort-mix") || name == QLatin1String("no-sort-mix")) {
            const bool mix = name == QLatin1String("sort-mix");
            m_mixFiles = mix;
            if (m_mixAction) {
                const QSignalBlocker blocker(m_mixAction);
                m_mixAction->setChecked(mix);
            }
            applySortOptions();
        } else if (name == QLatin1String("secondary-sort") || name == QLatin1String("tertiary-sort")) {
            int column = 0, order = -1;
            if (!CommandLine::sortFor(value, &column, &order)) continue;
            const bool tertiary = name == QLatin1String("tertiary-sort");
            const int pending = tertiary ? m_tertiarySortDescending : m_secondarySortDescending;
            const bool descending =
                pending >= 0 ? pending == 1 : (order >= 0 ? order == 1 : CommandLine::sortDescendingByDefault(column));
            const int at = tertiary ? 1 : 0;
            while (m_thenSort.size() <= at) m_thenSort.append({ResultModel::Name, false});
            m_thenSort[at] = {column, descending};
            applySortOptions();
        } else if (name == QLatin1String("secondary-sort-ascending") || name == QLatin1String("secondary-sort-descending") ||
                   name == QLatin1String("tertiary-sort-ascending") || name == QLatin1String("tertiary-sort-descending")) {
            const bool tertiary = name.startsWith(QLatin1String("tertiary"));
            const bool descending = name.endsWith(QLatin1String("descending"));
            (tertiary ? m_tertiarySortDescending : m_secondarySortDescending) = descending ? 1 : 0;
            const int at = tertiary ? 1 : 0;
            if (m_thenSort.size() > at) {
                m_thenSort[at].second = descending;
                applySortOptions();
            }
        } else if (name == QLatin1String("columns") || name == QLatin1String("add-columns") ||
                   name == QLatin1String("remove-columns")) {
            // A list of Everything property names, separated by commas, semicolons or spaces.
            QString text = value;
            text.replace(QLatin1Char(','), QLatin1Char(' '));
            text.replace(QLatin1Char(';'), QLatin1Char(' '));
            QList<int> wanted;
            for (const QString &one : text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                const int column = CommandLine::columnForProperty(one);
                if (column >= 0 && !wanted.contains(column)) wanted.append(column);
            }
            QList<int> list;
            if (name == QLatin1String("columns")) {
                if (wanted.isEmpty()) continue;  // nothing named: leave the columns as they are
                list = wanted;
            } else {
                if (wanted.isEmpty()) continue;
                list = shownColumns();
                if (name == QLatin1String("add-columns")) {
                    for (int c : wanted)
                        if (!list.contains(c)) list.append(c);
                } else {
                    for (int c : wanted) list.removeAll(c);
                    if (list.isEmpty()) continue;  // the list keeps at least one column
                }
            }
            // For this window only, without saving the chosen columns to the settings.
            showColumns(list, false);
            updateWantProps();
        } else if (name == QLatin1String("select-most-run-result") || name == QLatin1String("select-last-run-result")) {
            m_pendingSelect = name;  // once the launch's search has its results, as the other selections
        } else if (name == QLatin1String("close-all") || name == QLatin1String("minimize-all") ||
                   name == QLatin1String("unminimize-all")) {
            // Every search window of this program, not just the one that took the request.
            for (QWidget *top : QApplication::topLevelWidgets()) {
                auto *window = qobject_cast<MainWindow *>(top);
                if (!window) continue;
                if (name == QLatin1String("close-all")) window->close();
                else if (name == QLatin1String("minimize-all")) window->showMinimized();
                else window->showAgain();
            }
        } else if (name == QLatin1String("maximize") || name == QLatin1String("no-maximize")) {
            state(Qt::WindowMaximized, name == QLatin1String("maximize"));
        } else if (name == QLatin1String("fullscreen") || name == QLatin1String("no-fullscreen")) {
            const bool full = name == QLatin1String("fullscreen");
            state(Qt::WindowFullScreen, full);
            // In full screen the menu follows -fullscreen-menu; leaving it puts the setting back.
            menuBar()->setVisible(full ? (m_fullscreenMenu && m_menuBarAction->isChecked()) : m_menuBarAction->isChecked());
            fitTopMargin(this);
            updateTitleBar();
        } else if (name == QLatin1String("fullscreen-menu") || name == QLatin1String("no-fullscreen-menu")) {
            m_fullscreenMenu = name == QLatin1String("fullscreen-menu");
            if (isFullScreen()) {
                menuBar()->setVisible(m_fullscreenMenu);
                fitTopMargin(this);
            }
        } else if (name == QLatin1String("minimize") || name == QLatin1String("unminimize")) {
            state(Qt::WindowMinimized, name == QLatin1String("minimize"));
        } else if (name == QLatin1String("on-top") || name == QLatin1String("no-on-top")) {
            setAlwaysOnTop(name == QLatin1String("on-top"));
        } else if (name == QLatin1String("x")) {
            x = value.toInt();
        } else if (name == QLatin1String("y")) {
            y = value.toInt();
        } else if (name == QLatin1String("width")) {
            w = value.toInt();
        } else if (name == QLatin1String("height")) {
            h = value.toInt();
        } else if (name == QLatin1String("menu") || name == QLatin1String("no-menu")) {
            const bool on = name == QLatin1String("menu");
            const QSignalBlocker blocker(m_menuBarAction);
            m_menuBarAction->setChecked(on);
            menuBar()->setVisible(on);
            fitTopMargin(this);
            updateTitleBar();
        } else if (name == QLatin1String("status-bar") || name == QLatin1String("no-status-bar")) {
            statusBar()->setVisible(name == QLatin1String("status-bar"));
        } else if (name == QLatin1String("filter-bar") || name == QLatin1String("no-filter-bar")) {
            m_filter->setVisible(name == QLatin1String("filter-bar"));
        } else if (name == QLatin1String("preview") || name == QLatin1String("no-preview")) {
            Options o = m_options;
            o.showPreview = name == QLatin1String("preview");
            applyOptions(o);
            // The pane shows the first result unless the launch selects another.
            if (o.showPreview && m_pendingSelect.isEmpty()) m_pendingSelect = QStringLiteral("select-top-result");
        } else if (name == QLatin1String("folders-sidebar") || name == QLatin1String("no-folders-sidebar")) {
            m_foldersDock->setVisible(name == QLatin1String("folders-sidebar"));
        } else if (name == QLatin1String("explore") || name == QLatin1String("explore-parent")) {
            // The folder (or the one the path is in) becomes the sidebar's selection, and what is in it the results.
            const QString folder = name == QLatin1String("explore") ? value : QFileInfo(value).absolutePath();
            if (!std::exchange(m_subfoldersAsked, false)) setFoldersSubfolders(false);
            if (auto *folders = qobject_cast<QFileSystemModel *>(m_folderTree->model())) {
                const QModelIndex at = folders->index(folder);
                if (at.isValid()) {
                    m_folderTree->setCurrentIndex(at);
                    m_folderTree->scrollTo(at);
                    m_folderSought = folders->filePath(at);
                }
            }
            showFolderContents(folder);
        } else if (name == QLatin1String("explore-expand")) {
            m_folderTree->expand(m_folderTree->currentIndex());
        } else if (name == QLatin1String("filelist-editor")) {
            openFileListEditor();
        } else if (name == QLatin1String("edit")) {
            auto *editor = new FileListEditor(this);
            editor->setAttribute(Qt::WA_DeleteOnClose);
            if (!editor->open(value)) setStatus(I18n::text("Could not open %1").arg(QDir::toNativeSeparators(value)), true);
            editor->show();
        } else if (name == QLatin1String("restore-previous-session")) {
            restorePreviousSession();
        } else if (name == QLatin1String("restore-session")) {
            // Everything's session file: its tabs, with a lone blank tab replaced as Restore Previous Session does.
            QFile file(value);
            const Importer::Plan plan = file.size() <= 4 * 1024 * 1024 && file.open(QIODevice::ReadOnly) ? Importer::sessionPlan(file.readAll()) : Importer::Plan();
            if (plan.tabs.isEmpty()) {
                setStatus(I18n::text("Could not open %1").arg(QDir::toNativeSeparators(value)), true);
            } else {
                saveTabState();
                const bool replaceBlank = m_states.size() == 1 && m_states[0].query.isEmpty();
                applyImport(plan, false, false, false, false, false, false, true);
                if (replaceBlank && m_states.size() > plan.tabs.size()) closeTab(0);
            }
        } else if (name == QLatin1String("local")) {
            // The local index, in place of a file list or an ETP server opened before (or by Options > Home).
            if (m_model->isRemote()) m_model->disconnectEtp();
            if (!m_fileListPath.isEmpty()) openFileList(QString());
        } else if (name == QLatin1String("is-relaunch-command")) {
            // What a click on the taskbar button does: the window is shown and brought to the front below.
        } else if (name == QLatin1String("command")) {
            // A number is one of Everything's command ids.
            bool number = false;
            const int n = value.trimmed().toInt(&number);
            if (!(number ? runNativeCommand(n) : runCommand(value))) setStatus(I18n::text("Not found: %1").arg(value), true);
        } else if (name == QLatin1String("restart")) {
            // main starts the program again once this one has stopped answering launches.
            qApp->setProperty("everywhereRestart", true);
            exitProgram();
        } else if (name == QLatin1String("debug")) {
            showDebugConsole();
        } else if (name == QLatin1String("verbose")) {
            DebugLog::setVerbose(true);
        } else if (name == QLatin1String("debug-log")) {
            startDebugLogging();
        } else if (name == QLatin1String("monitor-pause") || name == QLatin1String("monitor-resume") || name == QLatin1String("monitor-stop") ||
                   name == QLatin1String("monitor-start")) {
            // Index > Pause Updates and Stop Updating; resume and start are Update Indexes.
            const int mode = name == QLatin1String("monitor-pause") ? 1 : name == QLatin1String("monitor-stop") ? 2 : 0;
            if (m_updateActions[mode]) m_updateActions[mode]->setChecked(true);
            setUpdateMode(mode);
        } else if (name == QLatin1String("rescan-all") || name == QLatin1String("reindex")) {
            rescanAll();
        } else if (name == QLatin1String("connect")) {
            connectEtpTo(value);
        } else if (name == QLatin1String("enable-update-notification") || name == QLatin1String("disable-update-notification")) {
            // Options > General "Check for updates on startup", kept.
            Options kept = m_options;
            kept.checkUpdates = name == QLatin1String("enable-update-notification");
            keepOptions(kept);
        } else if (name == QLatin1String("ftp-links") || name == QLatin1String("drive-links") || name == QLatin1String("server-share-links") ||
                   name == QLatin1String("admin-server-share-links")) {
            // The link type of ETP results, for this connection and the next ones.
            m_etpLinkType = name == QLatin1String("drive-links") ? 1 : name == QLatin1String("server-share-links") ? 2 : name == QLatin1String("admin-server-share-links") ? 3 : 0;
        } else if (name == QLatin1String("explore-sub-folders") || name == QLatin1String("folders-sidebar-subfolders") || name == QLatin1String("no-explore-sub-folders") ||
                   name == QLatin1String("no-folders-sidebar-subfolders")) {
            // The folders sidebar searches the selected folder with or without what is in its subfolders.
            m_subfoldersAsked = true;
            setFoldersSubfolders(!name.startsWith(QLatin1String("no-")));
            if (!m_folderPath.isEmpty() && m_foldersDock->isHidden()) showFolderContents(m_folderPath);
        } else if (name == QLatin1String("filters-sidebar") || name == QLatin1String("no-filters-sidebar")) {
            m_filtersDock->setVisible(name == QLatin1String("filters-sidebar"));
        } else if (name == QLatin1String("bookmarks-sidebar") || name == QLatin1String("no-bookmarks-sidebar")) {
            m_bookmarksDock->setVisible(name == QLatin1String("bookmarks-sidebar"));
        } else if (name == QLatin1String("focus-search")) {
            m_search->setFocus();
        } else if (name == QLatin1String("focus-results")) {
            activeView()->setFocus();
        } else if (name.startsWith(QLatin1String("select"))) {
            m_pendingSelect = a;
        } else if (IndexSwitches::changesConfig(name)) {
            // -add-folder, -folders and the other index lists: everywhered.conf, read by the backend when it starts.
#ifdef Q_OS_WIN
            bool changed = false;
            QString error;
            if (!IndexSwitches::apply(name, value, &changed, &error)) setStatus(error, true);
            restartBackend = restartBackend || changed;
#else
            // The service indexes every mounted file system: only what it leaves out, the properties it keeps and the file lists beside them are lists
            // the administrator can set from here (asks for the password, as pkexec does); that restarts the service itself.
            if (name == QLatin1String("add-exclude-folder") || name == QLatin1String("exclude-folders") || name == QLatin1String("add-property") ||
                name == QLatin1String("properties") || name == QLatin1String("add-filelist") || name == QLatin1String("filelists")) {
                bool changed = false;
                QString error;
                if (!IndexSwitches::apply(name, value, &changed, &error)) setStatus(error, true);
            } else {
                setStatus(I18n::text("-%1 changes nothing here: the service indexes every mounted file system.").arg(name), true);
            }
#endif
        } else if (name == QLatin1String("create-usn-journal") || name == QLatin1String("delete-usn-journal")) {
            // As administrator: Windows asks the user first.
            QString error;
            const QStringList command = IndexSwitches::usnCommand(name, value, &error);
            const auto elevated = [&] {
                return m_elevated ? m_elevated(command, &error)
                                  : WindowsStandalone::elevate(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("everywhered.exe")), command, true, &error);
            };
            if (command.isEmpty() || !elevated() || !IndexSwitches::rememberUsn(name, value, &error)) setStatus(error, true);
            else restartBackend = true;
        } else if (name == QLatin1String("save-db") || name == QLatin1String("save-db-now")) {
            QString error;
            if (ev::Client::flushState(m_socketPath, &error)) setStatus(I18n::text("The index was saved"), false);
            else setStatus(error, true);
        } else if (name == QLatin1String("rescan")) {
            // The backend rescans its indexes whole; the one with this path is among them.
            rescanAll();
        } else if (name == QLatin1String("close")) {
            close();
        } else if (name == QLatin1String("exit")) {
            exitProgram();
        } else if (name == QLatin1String("rename") || name == QLatin1String("copyto") || name == QLatin1String("moveto")) {
            // One action per file named; the dialog opens once, below, with them all.
            if (!value.isEmpty()) (name == QLatin1String("rename") ? renamePaths : name == QLatin1String("copyto") ? copyPaths : movePaths) << value;
        } else if (name == QLatin1String("rename-list") || name == QLatin1String("copy-to-list") || name == QLatin1String("move-to-list")) {
            QString error;
            const QStringList listed = readPathList(value, &error);
            if (!error.isEmpty()) setStatus(error, true);
            (name == QLatin1String("rename-list") ? renamePaths : name == QLatin1String("copy-to-list") ? copyPaths : movePaths) << listed;
        }
    }
    if (w > 0 || h > 0) resize(w > 0 ? w : width(), h > 0 ? h : height());
    if (x != INT_MIN || y != INT_MIN) move(x != INT_MIN ? x : pos().x(), y != INT_MIN ? y : pos().y());
    if (restartBackend) emit backendRestartRequested();
    if (!renamePaths.isEmpty()) advancedRenamePaths(renamePaths);
    if (!copyPaths.isEmpty()) advancedTransferPaths(copyPaths, false);
    if (!movePaths.isEmpty()) advancedTransferPaths(movePaths, true);
}

// A text file with one path per line (-rename-list, -copy-to-list, -move-to-list): blank lines are skipped, quotes
// around a path dropped, and a relative path is taken from the list's folder.
QStringList MainWindow::readPathList(const QString &file, QString *error) {
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error) *error = QStringLiteral("Could not open %1: %2").arg(QDir::toNativeSeparators(file), in.errorString());
        return {};
    }
    const QDir folder = QFileInfo(file).absoluteDir();
    QStringList out;
    for (QString line : QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.size() >= 2 && line.startsWith(QLatin1Char('"')) && line.endsWith(QLatin1Char('"'))) line = line.mid(1, line.size() - 2);
        if (!line.isEmpty()) out << QDir::cleanPath(folder.absoluteFilePath(line));
    }
    return out;
}

void MainWindow::takeRequest(const CommandLine &received) {
    CommandLine r = received;
    // What was asked to go must not come back, nor open a window first ("Open a new window" for every launch asks for one).
    const bool going = std::ranges::any_of(QStringList{"close", "close-all", "minimize-all", "exit", "restart"}, [&r](const QString &away) { return r.actions.contains(away); });
    if (r.actions.removeAll(QStringLiteral("new-window")) > 0 && !going) {
        MainWindow *other = createWindow();
        if (!r.isEmpty()) {
            QString why;
            if (!other->applyCommandLine(r, &why)) other->showMessage(why);
        }
        if (!other->model()->isSearching()) other->runSearch();
        other->bringToFront(received.activation);
        return;
    }
    // A key for "toggle window" hides the window that is in front instead of showing it.
    if (r.actions.contains(QStringLiteral("toggle-window")) && isVisible() && isActiveWindow() && !isMinimized()) {
        hide();
        return;
    }
    // The window to close is the one in front, or one that can be seen.
    if (r.actions.contains(QStringLiteral("close")) && !isActiveWindow()) {
        MainWindow *seen = isVisible() ? this : nullptr;
        for (QWidget *top : QApplication::topLevelWidgets())
            if (auto *window = qobject_cast<MainWindow *>(top); window && window->isVisible() && (!seen || window->isActiveWindow())) seen = window;
        if (seen && seen != this) return seen->takeRequest(r);
    }
    if (!r.isEmpty()) {
        QString why;
        CommandLine request = r;
        if (options().openSearchesInTabs && r.hasSearch) request.newTab = true;
        if (!applyCommandLine(request, &why)) showMessage(why);
    }
    if (going) return;
    show();
    // A launch that minimizes, maximizes or fills the screen has set the state already.
    if (r.actions.isEmpty()) showAgain();
    else setWindowState(windowState() & ~(r.actions.contains(QStringLiteral("minimize")) ? Qt::WindowNoState : Qt::WindowMinimized));
    bringToFront(received.activation);
}

// On Wayland a window takes the focus only with a token the desktop gave to what the user did, here the launch that asks for
// this window. Qt reads it from the environment, where a program finds its own.
void MainWindow::bringToFront(const QString &token) {
    if (!token.isEmpty()) qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
    raise();
    activateWindow();
    // Used now; the programs this one starts must not find it.
    if (!token.isEmpty()) qunsetenv("XDG_ACTIVATION_TOKEN");
}

// Focuses and selects the result a launch asked for, once the list is there.
void MainWindow::runPendingSelect() {
    const QString what = std::exchange(m_pendingSelect, QString());
    const int rows = m_model->rowCount();
    if (what.isEmpty() || rows == 0) return;
    if (what == QLatin1String("select-top-result")) selectOnly(0);
    else if (what == QLatin1String("select-bottom-result")) selectOnly(rows - 1);
    else if (what == QLatin1String("select-random-result")) selectOnly(static_cast<int>(QRandomGenerator::global()->bounded(static_cast<quint32>(rows))));
    else if (what.startsWith(QLatin1String("select="))) jumpTo(what.mid(7));
    else if (what == QLatin1String("select-most-run-result") || what == QLatin1String("select-last-run-result")) focusRunResult(what == QLatin1String("select-most-run-result"));
    else return;
    if (m_view->currentIndex().isValid()) activeView()->scrollTo(m_view->currentIndex());
    activeView()->setFocus();
}

void MainWindow::showContextMenuAtCurrent() {
    const QModelIndex at = m_view->currentIndex();
    if (!at.isValid()) return;
    showContextMenu(activeView()->visualRect(at).center());
}

// A search that was entered becomes a stop for Back and Forward, whether or not suggestions are kept. The empty search
// is one too, and always the first: a window starts there, so Back can clear the box (#165).
void MainWindow::noteSearch() {
    const QString text = m_search->text().trimmed();
    if (m_navAt < 0) {
        m_nav = {QString()};
        m_navAt = 0;
    }
    if (m_nav.value(m_navAt) == text) return updateHistoryActions();
    while (m_nav.size() > m_navAt + 1) m_nav.removeLast();
    m_nav.append(text);
    if (m_nav.size() > 100) m_nav.removeFirst();
    m_navAt = m_nav.size() - 1;
    updateHistoryActions();
}

void MainWindow::searchBack() {
    noteSearch();  // what is in the box now is a stop too, so Forward can come back to it
    if (m_navAt <= 0) return;
    m_search->setText(m_nav[--m_navAt]);
}

void MainWindow::searchForward() {
    noteSearch();
    if (m_navAt >= m_nav.size() - 1) return;
    m_search->setText(m_nav[++m_navAt]);
}

// Home: the search, filter and view that Options > Home names (what is "(Use last value)" stays as it is).
void MainWindow::searchHome() {
    noteSearch();
    if (!m_options.homeSearchLast) m_search->setText(m_options.homeSearch);
    if (!m_options.homeFilterLast && m_filter->count() > 0) {
        int at = 0;
        for (int i = 0; i < m_filter->count(); ++i)
            if (!m_options.homeFilter.isEmpty() && m_filter->itemText(i) == m_options.homeFilter) at = i;
        setFilter(at);
    }
    applyHomeView();
}

// The columns, view and index of Options > Home.
void MainWindow::applyHomeView() {
    if (!m_options.homeColumnsLast) showColumns(m_options.homeColumns, true);
    if (m_options.homeView >= 0) setThumbnailSize(m_options.homeView == 0 ? 0 : qBound(static_cast<int>(Options::MinThumbnail), m_options.homeView, static_cast<int>(Options::MaxThumbnail)));
    if (!m_options.homeSortLast) {
        m_sortColumn = m_options.sortColumn;
        m_sortOrder = static_cast<Qt::SortOrder>(m_options.sortOrder);
        m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    }
    if (m_options.homeIndex == 0 && !m_fileListPath.isEmpty()) openFileList(QString());
    else if (m_options.homeIndex == 1 && !m_options.homeFileList.isEmpty() && m_options.homeFileList != m_fileListPath) openFileList(m_options.homeFileList);
    else if (m_options.homeIndex == 2 && !m_options.homeEtpServer.isEmpty() && !m_model->isRemote()) {
        m_etpLinkType = m_options.homeLinkType;
        connectEtpTo(m_options.homeEtpServer);
    }
}

void MainWindow::showSearchHistory(bool all) {
    m_search->setFocus();
    // Without "Always show search suggestions" the box has no drop-down of its own; it is borrowed for this one.
    if (!m_search->completer()) m_search->setCompleter(m_completer);
    QCompleter *completer = m_search->completer();
#ifdef Q_OS_WIN
    // Nothing to list is said, not shown as nothing happening.
    if (all && (m_history.isEmpty() || !m_options.historyEnabled)) {
        QMenu empty(this);
        QAction *note = empty.addAction(m_options.historyEnabled ? I18n::text("No searches yet") : I18n::text("Search history is off. Turn it on in Options > History."));
        note->setEnabled(false);
        connect(&empty, &QMenu::aboutToHide, this, [this] { m_historyHidden.start(); });
        empty.exec(m_search->mapToGlobal(QPoint(m_search->width() - empty.sizeHint().width(), m_search->height())));
        return;
    }
#endif
    if (!completer || m_history.isEmpty() || !m_options.historyEnabled) return;
    completer->setCompletionPrefix(all ? QString() : m_search->text());
    // The list opens with no row current: the box keeps what is typed until a row is chosen.
    completer->complete();
}

// The suggestions in the order Options > History asks for: newest search, most often searched, or by text.
void MainWindow::refreshHistoryModel() {
    QStringList list = m_options.historyEnabled ? m_history : QStringList();
    if (m_options.historySort == 1)
        std::stable_sort(list.begin(), list.end(), [this](const QString &a, const QString &b) { return m_searchStats.value(a).count > m_searchStats.value(b).count; });
    else if (m_options.historySort == 2)
        std::stable_sort(list.begin(), list.end(), [](const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    m_historyModel->setStringList(list);
}

// Forgets the searches made longer ago than Options > History keeps them (searches with no date are kept).
void MainWindow::pruneHistory() {
    if (!m_options.historyDaysOn) return;
    const qint64 oldest = QDateTime::currentSecsSinceEpoch() - qint64(m_options.historyDays) * 86400;
    bool changed = false;
    for (int i = static_cast<int>(m_history.size()) - 1; i >= 0; --i) {
        const qint64 last = m_searchStats.value(m_history[i]).last;
        if (last > 0 && last < oldest) {
            m_searchStats.remove(m_history[i]);
            m_history.removeAt(i);
            changed = true;
        }
    }
    if (changed) {
        keepHistory();
    }
}

// What was run longer ago than Options > History keeps it is forgotten by the service.
void MainWindow::pruneRunHistory() {
    if (qApp->property("isolatedGuiTest").toBool()) return;
    QString policyError;
    const quint32 days = m_options.keepRunHistory && m_options.runHistoryDaysOn ? quint32(m_options.runHistoryDays) : 0;
    if (ev::Client::setRunRetention(m_socketPath, days, &policyError)) { m_model->refreshRuns(); return; }
    if (!days) return;
    const qint64 oldest = (QDateTime::currentSecsSinceEpoch() - qint64(m_options.runHistoryDays) * 86400 + 11644473600LL) * 10000000LL;
    QString error;
    if (RunHistoryDialog::forget(m_socketPath, oldest, &error) > 0) m_model->refreshRuns();
}

void MainWindow::clearRunHistory() {
    QString error;
    const bool cleared = RunHistoryDialog::forgetAll(m_socketPath, &error);
    setStatus(cleared ? I18n::text("Run history cleared") : error, !cleared);
    m_model->refreshRuns();
}

void MainWindow::clearSearchHistory() {
    m_nav.clear();
    m_navAt = -1;
    m_history.clear();
    m_searchStats.clear();
    refreshHistoryModel();
    keepHistory();
    updateHistoryActions();
    setStatus(I18n::text("Search history cleared"), false);
}

void MainWindow::findSearchHistory() { runHistoryDialog(false); }
void MainWindow::organizeSearchHistory() { runHistoryDialog(true); }

void MainWindow::runHistoryDialog(bool organize) {
    HistoryDialog dialog(m_history, m_searchStats, organize, this, m_options.historySort);
    if (dialog.exec() != QDialog::Accepted) return;
    m_history = dialog.history();
    m_searchStats = dialog.stats();
    while (m_history.size() > m_options.historyKeep) m_searchStats.remove(m_history.takeLast());
    refreshHistoryModel();
    keepHistory();
    if (!dialog.chosen().isEmpty()) {
        noteSearch();
        m_search->setText(dialog.chosen());
        rememberSearch();
    }
}

// Whether the icon or the text of a cell is there, or a few pixels beside it.
bool MainWindow::onContents(const QPoint &at) const {
    const QModelIndex index = m_view->indexAt(at);
    if (!index.isValid()) return false;
    const auto near = [&](bool icon) {
        const QRect rect = contentsOf(m_view, index, icon);
        return rect.isValid() && at.x() >= rect.left() - 4 && at.x() <= rect.right() + 4;
    };
    return (index.column() == ResultModel::Name && near(true)) || (!index.data(Qt::DisplayRole).toString().isEmpty() && near(false));
}

// The mouse in the details view, as in Everything (measured 2027-01-02): a press on the icon or on text, of any column, and a move drags the
// file, and so does one anywhere on a row that is selected; a press beside the text of a row that is not and a move selects the rows passed;
// a press on empty space draws a rectangle that selects the rows it touches, as in the thumbnail view. (Qt starts a file drag from a press
// on any row at once, so selecting needs drag off.)
bool MainWindow::detailsMouse(QMouseEvent *event) {
    QWidget *viewport = m_view->viewport();
    const QPoint pos = event->position().toPoint();
    QHeaderView *header = m_view->horizontalHeader();
    const int count = m_model->rowCount();
    const int top = count > 0 ? m_view->rowViewportPosition(0) : 0;
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        if (event->button() != Qt::LeftButton) return false;
        if (m_view->indexAt(pos).isValid()) {
            if (event->modifiers() & Qt::ShiftModifier) return false;
            // Qt's own press decides what the click does to the selection; this is the state it finds.
            m_view->setDragEnabled(m_view->selectionModel()->isSelected(m_view->indexAt(pos)) || onContents(pos));
            return false;
        }
        // Empty space: a rectangle.
        m_view->setFocus();
        m_rubbing = true;
        m_rubberOrigin = QPoint(pos.x() + header->offset(), pos.y() - top);
        const bool add = event->modifiers() & Qt::ControlModifier;
        m_rubberBase = add ? m_view->selectionModel()->selection() : QItemSelection();
        if (!add) m_view->selectionModel()->clearSelection();
        if (!m_rubber) m_rubber = new QRubberBand(QRubberBand::Rectangle, viewport);
        if (!m_rubberScroll) {
            // Past the top or bottom of the list, the list scrolls (faster the farther the mouse is), and the rectangle
            // follows it, as in Everything.
            m_rubberScroll = new QTimer(this);
            m_rubberScroll->setInterval(40);
            connect(m_rubberScroll, &QTimer::timeout, this, [this] {
                QWidget *area = m_view->viewport();
                const int y = m_rubberPos.y();
                const int beyond = y < 0 ? y : y >= area->height() ? y - area->height() + 1 : 0;
                if (!m_rubbing || beyond == 0) {
                    m_rubberScroll->stop();
                    return;
                }
                QScrollBar *bar = m_view->verticalScrollBar();
                const int step = qMax(1, bar->singleStep()) * (1 + qAbs(beyond) / 20);
                bar->setValue(bar->value() + (beyond < 0 ? -step : step));
                QMouseEvent move(QEvent::MouseMove, QPointF(m_rubberPos), area->mapToGlobal(QPointF(m_rubberPos)), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                detailsMouse(&move);
            });
        }
        return true;
    }
    case QEvent::MouseMove: {
        if (!m_rubbing) return false;
        m_rubberPos = pos;
        if ((pos.y() < 0 || pos.y() >= viewport->height()) && !m_rubberScroll->isActive()) m_rubberScroll->start();
        const QRect rect = QRect(QPoint(m_rubberOrigin.x() - header->offset(), m_rubberOrigin.y() + top), pos).normalized();
        m_rubber->setGeometry(rect.intersected(viewport->rect()));
        m_rubber->show();
        m_view->selectionModel()->select(m_rubberBase, QItemSelectionModel::ClearAndSelect);
        // The rows are as wide as the columns: the rectangle has to reach them, and to reach a row.
        const bool reaches = count > 0 && rect.left() < header->length() - header->offset() && rect.bottom() >= top && rect.top() < m_view->rowViewportPosition(count - 1) + m_view->rowHeight(count - 1);
        if (reaches) {
            auto rowAt = [&](int y) {
                const int row = m_view->rowAt(y);
                return row >= 0 ? row : (y < top ? 0 : count - 1);
            };
            const int first = rowAt(rect.top()), last = rowAt(rect.bottom());
            m_view->selectionModel()->select(QItemSelection(m_model->index(first, 0), m_model->index(last, ResultModel::ColumnCount - 1)),
                                             QItemSelectionModel::Select | QItemSelectionModel::Rows);
            m_anchor = m_model->index(first, 0);
        }
        return true;
    }
    case QEvent::MouseButtonRelease:
        m_view->setDragEnabled(true);
        if (m_rubbing) {
            m_rubbing = false;
            if (m_rubber) m_rubber->hide();
            if (m_rubberScroll) m_rubberScroll->stop();
            return true;
        }
        return false;
    default: return false;
    }
}

void MainWindow::resizePreset(int preset) {
    if (isFullScreen() || isMaximized()) showNormal();
    switch (preset) {
    case 1: resize(512, 398); break;
    case 2: resize(640, 497); break;
    case 3: resize(768, 597); break;
    default: resize(qMax(sizeHint().width(), 640), qMax(sizeHint().height(), 400)); break;
    }
}

// The list is asked for at once: the look at what changed, which would ask too, comes only a second later.
void MainWindow::newWindow() { createWindow()->runSearch(); }

MainWindow *MainWindow::createWindow(bool shown) {
    // One program, one process: the new window shares this one's service connection and settings.
    auto *window = new MainWindow(m_socketPath, nullptr, true);
    window->setAttribute(Qt::WA_DeleteOnClose);
    // What only the first window is wired to (the indexed folder, the Everything IPC switch) is asked of it.
    connect(window, &MainWindow::indexFolderRequested, this, &MainWindow::indexFolderRequested);
    connect(window, &MainWindow::indexFixedDrivesRequested, this, &MainWindow::indexFixedDrivesRequested);
    connect(window, &MainWindow::indexVolumeRequested, this, &MainWindow::indexVolumeRequested);
    connect(window, &MainWindow::everythingIpcChanged, this, &MainWindow::everythingIpcChanged);
    if (shown) window->show();
    return window;
}

void MainWindow::showShortcutHelp() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Keyboard Shortcuts"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *tree = new QTreeWidget;
    setSpokenName(tree, QStringLiteral("Keyboard shortcuts"));
    tree->setHeaderLabels({I18n::text("Command"), I18n::text("Keys")});
    tree->setRootIsDecorated(false);
    for (const auto &c : m_commands) {
        QStringList keys;
        for (const QKeySequence &k : c.second->shortcuts()) keys << k.toString(QKeySequence::NativeText);
        if (!keys.isEmpty()) tree->addTopLevelItem(new QTreeWidgetItem({c.first.title, keys.join(QStringLiteral(", "))}));
    }
    tree->resizeColumnToContents(0);
    layout->addWidget(tree);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(520, 520);
    dialog.exec();
}

void MainWindow::cutFilesToClipboard() {
    const QStringList paths = actionPaths();
    if (paths.isEmpty()) return;
#ifdef Q_OS_WIN
    // A cut is the same native clipboard with the move drop effect; Explorer pastes a move.
    QString clipboardError;
    if (WindowsClipboard::copyFiles(paths, true, &clipboardError)) return;
#endif
    copyPathsToClipboard(paths);
    QMimeData *mime = const_cast<QMimeData *>(QApplication::clipboard()->mimeData());
    if (!mime || !mime->hasUrls()) return;
    // Both file managers' ways of saying "move these when pasted".
    QByteArray gnome = "cut";
    for (const QUrl &u : mime->urls()) gnome += "\n" + u.toEncoded();
    auto *copy = new QMimeData;
    for (const QString &f : mime->formats()) copy->setData(f, mime->data(f));
    copy->setData(QStringLiteral("x-special/gnome-copied-files"), gnome);
    copy->setData(QStringLiteral("application/x-kde-cutselection"), "1");
    QApplication::clipboard()->setMimeData(copy);
}

void MainWindow::pasteFiles() {
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasUrls()) return;
    QStringList sources;
    for (const QUrl &u : mime->urls())
        if (u.isLocalFile()) sources << Files::fromUrl(u);
    if (sources.isEmpty()) return;
    const bool chosen = m_targetActive || hasSelection();
    const QList<ev::Row> rows = firstRows(1);
    if (chosen && rows.isEmpty()) return;  // (it could not be read, which was said)
    // Into the selected folder, or the folder a selected file is in; with nothing selected, into the
    // folder the copied file itself is in, so a paste right after a copy makes Windows' " - Copy".
    QString folder;
    if (!rows.isEmpty()) {
        const ev::Row &row = rows.first();
        folder = ev::decodePath(row.isDir() ? row.path : row.parent());
    } else {
        folder = QFileInfo(sources.first()).absolutePath();
    }
    const bool move = mime->data(QStringLiteral("application/x-kde-cutselection")) == "1" ||
                      mime->data(QStringLiteral("x-special/gnome-copied-files")).startsWith("cut")
#ifdef Q_OS_WIN
                      || WindowsClipboard::isCutSelection()
#endif
        ;
    const Behavior::PasteResult result = transfer(folder, sources, move, true);
    if (move && result.done > 0) QApplication::clipboard()->clear();
}

// Copies or moves the items into a folder, notes it for Undo, and says what happened.
Behavior::PasteResult MainWindow::transfer(const QString &folder, const QStringList &sources, bool move, bool nativePaste) {
    Behavior::PasteResult result;
    if (!reachable(QStringList(sources) << folder)) return result;
    const QDateTime began = QDateTime::currentDateTime();
    {
        LongAction progress(this, move ? I18n::text("Moving...") : I18n::text("Copying..."), sources.size());
        const auto next = [&progress] { return progress.next(); };
        const auto step = [&progress](const QString &name, qint64 done, qint64 size) { return progress.within(name, done, size); };
        result = nativePaste ? Behavior::pasteClipboardInto(folder, sources, move, next, step) : Behavior::pasteInto(folder, sources, move, next, step);
    }
    if (!result.made.isEmpty()) pushUndo(move ? QStringLiteral("move") : QStringLiteral("copy"), move, result.made, false, began);
    QString text = (move ? I18n::text("Moved: %1") : I18n::text("Copied: %1")).arg(result.done) + QStringLiteral(" (%1)").arg(folder);
    if (!result.skipped.isEmpty()) {
        text += QStringLiteral("; ") + I18n::text("Left alone: %1").arg(Behavior::few(result.skipped, QStringLiteral("; ")));
        QMessageBox::warning(this, move ? I18n::name("Move") : I18n::name("&Copy"), Behavior::few(result.skipped, QStringLiteral("\n")));
    }
    setStatus(text, !result.skipped.isEmpty());
    refreshKeepingSelection();
    return result;
}

// Edit > Copy to Folder and Move to Folder.
void MainWindow::transferSelected(bool move) {
    // The paths are taken first: the rows may be gone when the dialog closes.
    const QStringList sources = actionPaths();
    if (sources.isEmpty()) return;
    const QString folder = QFileDialog::getExistingDirectory(this, move ? QStringLiteral("Move To") : QStringLiteral("Copy To"));
    if (folder.isEmpty()) return;
    transfer(folder, sources, move);
}

void MainWindow::invertSelection() {
    const int total = m_model->rowCount();
    if (total == 0) return;
    ev::Ranges sel = selectedRanges();
    std::sort(sel.begin(), sel.end());
    const int last = ResultModel::ColumnCount - 1;
    QItemSelection out;
    quint32 next = 0;
    for (const auto &range : std::as_const(sel)) {
        if (range.first > next) out.select(m_model->index(static_cast<int>(next), 0), m_model->index(static_cast<int>(range.first) - 1, last));
        next = qMax(next, range.second + 1);
    }
    if (next < static_cast<quint32>(total)) out.select(m_model->index(static_cast<int>(next), 0), m_model->index(total - 1, last));
    m_view->selectionModel()->select(out, QItemSelectionModel::ClearAndSelect);
}

// A result's row, asking for its page if it is not here and waiting (briefly) for a search under way to end first.
// `ending`: the program is ending (Exit was chosen while this waited), so no loop waits any more. Going on would make timers
// as fast as it can, hundreds of thousands, which Qt then takes a minute to clear away.
const ev::Row *MainWindow::rowWaiting(int row, bool *ending) {
    m_model->row(row);
    // (A page from before a refresh is on screen until it is here again, but other files may be in its rows.)
    const ev::Row *r = m_model->loadedRow(row);
    if (r) return r;
    // Pages are not served while a search is under way: wait for it (briefly), then ask for the page.
    QElapsedTimer settling;
    settling.start();
    while (m_model->isSearching() && settling.elapsed() < 3000) {
        QEventLoop pause;
        QTimer::singleShot(20, &pause, &QEventLoop::quit);
        if (pause.exec() != 0) {
            *ending = true;
            return nullptr;
        }
    }
    m_model->row(row);
    r = m_model->loadedRow(row);
    if (!r && !m_model->isSearching()) r = m_model->waitForRow(row, ending);
    return r;
}

// Goes to the nth result, or the nth file or folder (kind 1 or 2) in the list.
bool MainWindow::goToResult(int number, int kind) {
    const int total = m_model->rowCount();
    if (number < 1 || number > total) return false;
    int row = number - 1;
    if (kind != 0) {
        const bool finding = std::exchange(m_finding, true);
        const auto settled = qScopeGuard([&] { m_finding = finding; });
        QElapsedTimer clock;
        clock.start();
        int seen = 0;
        row = -1;
        quint64 list = m_model->list();
        for (int r = 0; r < m_model->rowCount() && clock.elapsed() < 4000; ++r) {
            bool ending = false;
            const ev::Row *x = rowWaiting(r, &ending);
            if (ending) return false;
            if (list != m_model->list()) {  // replaced meanwhile: from the start
                list = m_model->list();
                seen = 0;
                r = -1;
                continue;
            }
            if (x && x->isDir() == (kind == 2) && ++seen == number) {
                row = r;
                break;
            }
        }
        if (row < 0) {
            setStatus(I18n::text("Not found: %1").arg(number), true);
            return false;
        }
    }
    selectOnly(row);
    activeView()->scrollTo(m_model->index(row, 0), QAbstractItemView::PositionAtCenter);
    return true;
}

void MainWindow::goToDialog() {
    if (m_model->rowCount() == 0) return;
    GoToDialog dialog(m_model->rowCount(), this, qMax(1, activeView()->currentIndex().row() + 1));
    if (dialog.exec() == QDialog::Accepted) goToResult(dialog.number(), dialog.kind());
}

void MainWindow::showFindBar() {
    m_findBar->show();
    if (m_search->hasFocus() && m_findBar->text().isEmpty() && m_search->hasSelectedText()) m_findBar->setText(m_search->selectedText());
    m_findBar->focusText();
    onFindChanged();
}

void MainWindow::hideFindBar() {
    m_findBar->hide();
    m_nameDelegate->setFind(QString(), false, false);
    activeView()->viewport()->update();
    activeView()->setFocus();
}

void MainWindow::onFindChanged() {
    const bool on = m_findBar->isVisible() && m_findBar->highlightAll();
    m_nameDelegate->setFind(on ? m_findBar->text() : QString(), m_findBar->matchCase(), m_findBar->matchDiacritics(), m_findBar->wholeWords());
    activeView()->viewport()->update();
    if (m_findBar->isVisible() && !m_findBar->text().isEmpty()) findStep(true, true);
}

// Finds the next (or previous) result with the text of the Find bar in its name, from the current one, round the end.
// Results that have not arrived are asked for; a long search stops after a couple of seconds.
bool MainWindow::findStep(bool forward, bool includeCurrent) {
    const QString needle = m_findBar ? m_findBar->text() : QString();
    int total = m_model->rowCount();
    if (needle.isEmpty() || total == 0) return false;
    int start = activeView()->currentIndex().isValid() ? activeView()->currentIndex().row() : -1;
    if (start < 0) {
        start = 0;
        includeCurrent = true;
    }
    QElapsedTimer clock;
    clock.start();
    // Fetching rows lets events run: the periodic refresh must not replace the list under the scan.
    // One may begin while another waits (typing on in the Find bar): the flag is put back to what it was.
    const bool finding = std::exchange(m_finding, true);
    const auto settled = qScopeGuard([&] { m_finding = finding; });
    quint64 list = m_model->list();
    for (int n = includeCurrent ? 0 : 1; n <= total; ++n) {
        const int row = ((forward ? start + n : start - n) % total + total) % total;
        bool ending = false;
        const ev::Row *r = rowWaiting(row, &ending);
        if (ending) return false;
        if (list != m_model->list()) {  // replaced meanwhile: from the start
            list = m_model->list();
            total = m_model->rowCount();
            if (total == 0) return false;
            start = qMin(start, total - 1);
            n = includeCurrent ? -1 : 0;
            continue;
        }
        if (r && !EditDialogs::findRanges(ev::decodePath(r->name()), needle, m_findBar->matchCase(), m_findBar->matchDiacritics(), m_findBar->wholeWords()).isEmpty()) {
            selectOnly(row);
            activeView()->scrollTo(m_model->index(row, 0), QAbstractItemView::EnsureVisible);
            setStatus(I18n::text("Found at result %1").arg(row + 1), false);
            return true;
        }
        if (clock.elapsed() > 2500) {
            setStatus(I18n::text("Looked at %1 results without finding %2").arg(QLocale().toString(n)).arg(needle), true);
            return false;
        }
    }
    setStatus(I18n::text("Not found: %1").arg(needle), true);
    return false;
}

void MainWindow::setFileTimeDialog() {
    // The paths are taken first: the rows may be gone when the dialog closes.
    const QStringList paths = actionPaths();
    if (paths.isEmpty()) return;
    SetFileTimeDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) return;
    int done = 0;
    QStringList failed;
    LongAction progress(this, I18n::text("Setting the dates..."), paths.size());
    for (const QString &path : paths) {
        if (!progress.next()) break;
        QString error;
        if (SetFileTimeDialog::apply(path, dialog.plan(), &error)) ++done;
        else failed << QFileInfo(path).fileName() + QStringLiteral(" (") + error + QLatin1Char(')');
    }
    setStatus(failed.isEmpty() ? I18n::text("Dates set: %1").arg(done) : I18n::text("Could not set the dates of: %1").arg(Behavior::few(failed)), !failed.isEmpty());
    refreshKeepingSelection();
}

// Renames files in their folders, one name each; what already exists is left alone. Noted for Undo.
int MainWindow::renameFiles(const QStringList &paths, const QStringList &newNames) {
    QStringList left;
    const int renamed = renameTogether(paths, newNames, &left);
    setStatus(left.isEmpty() ? I18n::text("Renamed: %1").arg(renamed) : I18n::text("Renamed: %1").arg(renamed) + QStringLiteral("; ") + I18n::text("Left alone: %1").arg(Behavior::few(left)), !left.isEmpty());
    refreshKeepingSelection();
    return renamed;
}

void MainWindow::advancedRename() {
    advancedRenamePaths(hasSelection() ? actionPaths(100000) : QStringList());
}

void MainWindow::advancedRenamePaths(const QStringList &paths) {
    AdvancedRenameDialog dialog(paths, false, QStringLiteral("Rename - Everywhere"), QStringLiteral("rename"), this);
    if (dialog.exec() == QDialog::Accepted) renameFiles(paths, dialog.newNames());
}

// Advanced Copy and Move: the formats apply to the whole path, so the new format says where each item goes (folders
// that are not there are made). What is already there is left alone. Noted for Undo as a copy or a move.
void MainWindow::advancedTransfer(bool move) {
    advancedTransferPaths(hasSelection() ? actionPaths(100000) : QStringList(), move);
}

void MainWindow::advancedTransferPaths(const QStringList &paths, bool move) {
    AdvancedRenameDialog dialog(paths, true, move ? QStringLiteral("Move To - Everywhere") : QStringLiteral("Copy To - Everywhere"), move ? QStringLiteral("move") : QStringLiteral("copy"), this);
    if (dialog.exec() != QDialog::Accepted) return;
    const QStringList targets = dialog.newNames();
    QList<QPair<QString, QString>> made;
    QStringList skipped;
    const QDateTime began = QDateTime::currentDateTime();
    LongAction progress(this, move ? I18n::text("Moving...") : I18n::text("Copying..."), paths.size());
    Files::Originals originals;
    Files::Transfer ending;
    ending.step = [&progress](const QString &name, qint64 done, qint64 size) { return progress.within(name, done, size); };
    // What is in a folder that is moved too goes along when that is where it is to be, and before the folder does otherwise.
    QList<int> turns(paths.size());
    std::iota(turns.begin(), turns.end(), 0);
    if (move) std::stable_sort(turns.begin(), turns.end(), [&](int a, int b) { return paths[a].count(QLatin1Char('/')) > paths[b].count(QLatin1Char('/')); });
    QHash<QString, int> places;
    if (move)
        for (int i = 0; i < paths.size(); ++i) places.insert(paths[i], i);
    const auto goesAlong = [&](int i) {
        const QString &path = paths[i];
        for (qsizetype slash = path.lastIndexOf(QLatin1Char('/')); slash > 0; slash = path.lastIndexOf(QLatin1Char('/'), slash - 1))
            if (const auto folder = places.constFind(path.first(slash)); folder != places.cend()) return targets[i] == targets[*folder] + path.sliced(slash);
        return false;
    };
    for (int i : std::as_const(turns)) {
        if (!progress.next()) break;
        if (targets[i].isEmpty() || targets[i] == paths[i] || goesAlong(i)) continue;
        bool ok = false;
        QString why;
        const bool isDir = Files::isFolder(paths[i]);
        if (!Files::exists(targets[i]) && Files::makeFolders(QFileInfo(targets[i]).absolutePath()) && !(isDir && targets[i].startsWith(paths[i] + QLatin1Char('/')))) {
            Files::Transfer how;
            how.step = [&progress](const QString &name, qint64 done, qint64 size) { return progress.within(name, done, size); };
            how.originals = &originals;
            ok = move ? Files::move(paths[i], targets[i], &how) : Files::copy(paths[i], targets[i], &how);
            if (how.cancelled) break;
            if (ok) skipped << how.leftOut;
            why = how.error;
        }
        if (ok) made.append({paths[i], targets[i]});
        else if (!why.isEmpty()) skipped << why;
        else skipped << QFileInfo(paths[i]).fileName();
    }
    skipped << originals.remove(ending);
    if (!made.isEmpty()) pushUndo(move ? QStringLiteral("move") : QStringLiteral("copy"), move, made, false, began);
    setStatus((move ? I18n::text("Moved: %1") : I18n::text("Copied: %1")).arg(made.size()) + (skipped.isEmpty() ? QString() : QStringLiteral("; ") + I18n::text("Left alone: %1").arg(Behavior::few(skipped))), !skipped.isEmpty());
    refreshKeepingSelection();
}

void MainWindow::showProperties() { showPropertiesOf(firstRows()); }

void MainWindow::showPropertiesOf(const QList<ev::Row> &rows) {
    if (rows.isEmpty()) return;
#ifdef Q_OS_WIN
    // As Everything: Windows' own Properties sheet. The window's small dialog stays for what is not on this machine
    // (an ETP server's results, a file list's items that are not found here).
    if (!m_model->isRemote()) {
        QStringList paths;
        for (const ev::Row &row : rows) paths << ev::decodePath(row.path);
        if (ShellMenu::properties(paths)) return;
    }
#endif
    QDialog dialog(this);
    auto *form = new QFormLayout(&dialog);
    if (rows.size() == 1) {
        const ev::Row &r = rows.first();
        dialog.setWindowTitle(QStringLiteral("Properties: %1").arg(ev::decodePath(r.name())));
        form->addRow(QStringLiteral("Name"), new QLabel(ev::decodePath(r.name())));
        form->addRow(QStringLiteral("Location"), new QLabel(ResultModel::displayPath(ev::decodePath(r.parent()))));
        form->addRow(QStringLiteral("Type"), new QLabel(r.isDir() ? QStringLiteral("Folder") : QStringLiteral("File")));
        form->addRow(QStringLiteral("Size"), new QLabel(r.size || !r.isDir() ? QStringLiteral("%1 (%2 bytes)").arg(ResultModel::formatSize(r.size), QLocale().toString(r.size)) : QStringLiteral("-")));
        form->addRow(QStringLiteral("Modified"), new QLabel(ResultModel::formatTime(r.mtime)));
        form->addRow(QStringLiteral("Created"), new QLabel(ResultModel::formatTime(r.created)));
        form->addRow(QStringLiteral("Accessed"), new QLabel(ResultModel::formatTime(r.accessed)));
        form->addRow(QStringLiteral("Attributes"), new QLabel(ResultModel::formatAttributes(r.attrs)));
    } else {
        quint64 total = 0;
        int folders = 0;
        for (const ev::Row &r : rows) {
            total += r.size;
            folders += r.isDir();
        }
        dialog.setWindowTitle(QStringLiteral("Properties"));
        form->addRow(QStringLiteral("Items"), new QLabel(I18n::text("%1 (%2 folders, %3 files)").arg(QLocale().toString(rows.size()), QLocale().toString(folders), QLocale().toString(rows.size() - folders))));
        form->addRow(QStringLiteral("Total size"), new QLabel(I18n::text("%1 (%2 bytes)").arg(ResultModel::formatSize(total), QLocale().toString(total))));
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    dialog.exec();
}

void MainWindow::rememberSearch(bool count) {
    noteSearch();
    const QString text = m_search->text().trimmed();
    if (text.isEmpty() || !m_options.historyEnabled) return;
    m_history.removeAll(text);
    m_history.prepend(text);
    SearchStat &stat = m_searchStats[text];
    if (count || stat.count == 0) ++stat.count;
    if (count || stat.last == 0) stat.last = QDateTime::currentSecsSinceEpoch();
    while (m_history.size() > m_options.historyKeep) m_searchStats.remove(m_history.takeLast());
    refreshHistoryModel();
    keepHistory();
}

void MainWindow::rebuildFilters() {
    const QSignalBlocker blocker(m_filter);
    const int keep = m_filter->currentIndex();
    m_filter->clear();
    for (const Filter &f : m_options.filters) m_filter->addItem(f.name, f.query);
    m_filter->setCurrentIndex(qBound(0, keep, qMax(0, m_filter->count() - 1)));
    if (m_filterList) {
        const QSignalBlocker listBlocker(m_filterList);
        m_filterList->clear();
        for (const Filter &f : m_options.filters) {
            auto *item = new QListWidgetItem(f.name);
            if (!f.key.isEmpty()) item->setToolTip(f.key);
            m_filterList->addItem(item);
        }
        m_filterList->setCurrentRow(m_filter->currentIndex());
    }
    if (!m_filterMenu) return;  // the menus are not made yet; applyOptions comes back here
    // The menu entries carry the keys. A key two filters share would fire neither, so only the first keeps it.
    qDeleteAll(m_filterActions);
    m_filterActions.clear();
    QSet<QString> used;
    for (int i = 0; i < m_options.filters.size(); ++i) {
        const Filter &f = m_options.filters[i];
        auto *a = new QAction(f.name, this);
        // A filter with menu-separator: in its search is a line in the menu, as in Everything.
        a->setSeparator(Behavior::hasModifier(f.query, QStringLiteral("menu-separator")));
        a->setCheckable(true);
        // An and-filter: or or-filter: filter is turned on and off beside the chosen one, as in Everything.
        const bool extra = Behavior::hasModifier(f.query, QStringLiteral("and-filter")) || Behavior::hasModifier(f.query, QStringLiteral("or-filter"));
        if (!m_filterGroup) m_filterGroup = new QActionGroup(this);
        if (!extra) a->setActionGroup(m_filterGroup);
        const QString key = f.key.trimmed();
        if (!key.isEmpty() && !used.contains(key)) {
            used.insert(key);
            a->setShortcut(QKeySequence::fromString(key, QKeySequence::PortableText));
        }
        // The shortcut of the filter already in use goes back to Everything, as in Everything itself.
        connect(a, &QAction::triggered, this, [this, i, extra] {
            if (extra) {
                if (m_extraFilters.contains(i)) m_extraFilters.remove(i);
                else m_extraFilters.insert(i);
                m_filterActions[i]->setChecked(m_extraFilters.contains(i));
                runSearch();
                return;
            }
            if (i != 0 && m_filter->currentIndex() == i) setFilter(0);
            else setFilter(i);
        });
        m_filterMenu->addAction(a);
        m_filterActions.append(a);
    }
    const int now = m_filter->currentIndex();
    for (auto it = m_extraFilters.begin(); it != m_extraFilters.end();) it = *it < m_filterActions.size() && !m_filterActions[*it]->actionGroup() ? std::next(it) : m_extraFilters.erase(it);
    for (int i = 0; i < m_filterActions.size(); ++i) m_filterActions[i]->setChecked(i == now || m_extraFilters.contains(i));
}

QString MainWindow::filterText() const {
    QStringList parts, ors;
    const QString chosen = m_filter->currentData().toString().trimmed();
    if (!chosen.isEmpty()) parts << chosen;
    QList<int> extras = m_extraFilters.values();
    std::sort(extras.begin(), extras.end());
    for (int i : extras) {
        if (i >= m_options.filters.size() || i == m_filter->currentIndex()) continue;
        const QString query = m_options.filters[i].query.trimmed();
        if (Behavior::hasModifier(query, QStringLiteral("or-filter"))) ors << QStringLiteral("<%1>").arg(query);
        else parts << QStringLiteral("<%1>").arg(query);
    }
    if (ors.size() == 1) parts << ors.first();
    else if (ors.size() > 1) parts << QStringLiteral("<%1>").arg(ors.join(QStringLiteral(" | ")));
    return parts.join(QLatin1Char(' '));
}

bool MainWindow::filterBoxIsLeft() const { return m_bar->indexOf(m_filter) < m_bar->indexOf(m_search); }

QKeySequence MainWindow::filterKey(int index) const {
    return index >= 0 && index < m_filterActions.size() ? m_filterActions[index]->shortcut() : QKeySequence();
}

// Shows or hides the filter bar or the status bar, and keeps the choice.
void MainWindow::setBarVisible(bool filterBar, bool on) {
    Options o = m_options;
    (filterBar ? o.showFilterBar : o.showStatusBar) = on;
    keepOptions(o);
}

void MainWindow::stepFilter(int by) {
    const int n = m_filter->count();
    if (n > 0) setFilter((m_filter->currentIndex() + by + n) % n);
}

// Changes the filter that is in use, or adds one made from the window's search.
bool MainWindow::editFilter(int index) {
    if (index < 0 || index >= m_options.filters.size()) return false;
    FilterEditor editor(m_options.filters[index], this);
    editor.setWindowTitle(QStringLiteral("Edit Filter"));
    if (editor.exec() != QDialog::Accepted) return false;
    const int active = m_filter->currentIndex();
    applyFilterSettings(-1);
    Options o = m_options;
    o.filters[index] = editor.filter();
    keepOptions(o);
    applyFilterSettings(active);
    if (active == index) searchLive();
    return true;
}

void MainWindow::addFilter() {
    Filter start;
    start.query = m_search->text().trimmed();
    start.name = start.query.isEmpty() ? QStringLiteral("New Filter") : start.query;
    FilterEditor editor(start, this);
    editor.setWindowTitle(QStringLiteral("Add to Filters"));
    if (editor.exec() != QDialog::Accepted) return;
    Options o = m_options;
    o.filters.append(editor.filter());
    keepOptions(o);
}

namespace {
// The arrows go through the list while the keyboard stays in the box above it.
class ArrowsToList final : public QObject {
public:
    ArrowsToList(QWidget *box, QWidget *list) : QObject(box), m_list(list) { box->installEventFilter(this); }
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() != QEvent::KeyPress) return false;
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key != Qt::Key_Up && key != Qt::Key_Down && key != Qt::Key_PageUp && key != Qt::Key_PageDown) return false;
        QCoreApplication::sendEvent(m_list, event);
        return true;
    }

private:
    QWidget *m_list;
};
}  // namespace

// Find Filter and Find Bookmark: a table of what there is, narrowed by the text typed; Enter picks the one chosen.
int MainWindow::pickSearch(const QString &title, const QString &listName, const QList<NamedSearch> &all, const std::function<void(QLineEdit *)> &help, bool folders) {
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *edit = new QLineEdit;
    edit->setClearButtonEnabled(true);
    help(edit);
    auto *label = new QLabel(I18n::text("&Search:"));
    label->setBuddy(edit);
    auto *line = new QHBoxLayout;
    line->addWidget(label);
    line->addWidget(edit, 1);
    auto *table = new QTreeWidget;
    table->setHeaderLabels({I18n::text("Name"), I18n::text("Search"), I18n::text("Macro"), I18n::text("Key")});
    table->setObjectName(QStringLiteral("namedSearches"));
    table->setRootIsDecorated(false);
    table->setUniformRowHeights(true);
    table->setColumnWidth(0, 180);
    table->setColumnWidth(1, 220);
    setSpokenName(edit, QStringLiteral("Search"));
    setSpokenName(table, listName);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addLayout(line);
    // The folders of the bookmarks, beside them: one shows what is in it, at any depth.
    QTreeWidget *tree = nullptr;
    if (folders) {
        tree = new QTreeWidget;
        tree->setObjectName(QStringLiteral("namedFolders"));
        tree->setHeaderHidden(true);
        setSpokenName(tree, QStringLiteral("Folders"));
        auto *top = new QTreeWidgetItem(tree, {I18n::text("Bookmarks")});
        QHash<QString, QTreeWidgetItem *> made{{QString(), top}};
        for (const NamedSearch &one : all) {
            QString path;
            for (const QString &part : one.folder.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
                QTreeWidgetItem *above = made.value(path);
                path += part + QLatin1Char('/');
                if (made.contains(path)) continue;
                auto *item = new QTreeWidgetItem(above, {part});
                item->setData(0, Qt::UserRole, path);
                made.insert(path, item);
            }
        }
        tree->expandAll();
        tree->setCurrentItem(top);
        auto *split = new QSplitter;
        split->addWidget(tree);
        split->addWidget(table);
        split->setStretchFactor(1, 1);
        split->setSizes({150, 470});
        layout->addWidget(split, 1);
    } else {
        layout->addWidget(table, 1);
    }
    layout->addWidget(buttons);
    dialog.resize(folders ? 720 : 620, 380);
    const auto fill = [&] {
        table->clear();
        const QString needle = edit->text().trimmed();
        for (const NamedSearch &one : all) {
            const auto has = [&needle](const QString &text) { return text.contains(needle, Qt::CaseInsensitive); };
            if (!has(one.name) && !has(one.query) && !has(one.macro)) continue;
            if (tree && tree->currentItem() && !(one.folder + QLatin1Char('/')).startsWith(tree->currentItem()->data(0, Qt::UserRole).toString())) continue;
            auto *item = new QTreeWidgetItem(table, {one.name, one.query, one.macro, one.key});
            item->setData(0, Qt::UserRole, one.index);
        }
        if (table->topLevelItemCount() > 0) table->setCurrentItem(table->topLevelItem(0));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(table->currentItem());
    };
    fill();
    connect(edit, &QLineEdit::textChanged, &dialog, fill);
    if (tree) connect(tree, &QTreeWidget::currentItemChanged, &dialog, fill);
    connect(table, &QTreeWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    new ArrowsToList(edit, table);
    edit->setFocus();
    if (dialog.exec() != QDialog::Accepted || !table->currentItem()) return -1;
    return table->currentItem()->data(0, Qt::UserRole).toInt();
}

void MainWindow::findFilter() {
    QList<NamedSearch> all;
    for (int i = 0; i < m_options.filters.size(); ++i) {
        const Filter &f = m_options.filters[i];
        all.append({f.name, f.query, f.macro, f.key, i});
    }
    const int chosen = pickSearch(I18n::name("Find Filter..."), QStringLiteral("Filters"), all, [](QLineEdit *edit) {
        Tooltips::set(edit, QStringLiteral("Find a filter by its name or search text."), QStringLiteral("findFilter/search"), 1025);
    });
    if (chosen >= 0) setFilter(chosen);
}

// E0's search-edit menu has its own text editing actions, rather than file operations.
void MainWindow::showSearchMenu(const QPoint &global) {
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("searchEditMenu"));
    auto add = [&](QMenu *parent, const QString &caption, int id, const std::function<void()> &run) {
        const int tab = caption.indexOf(QLatin1Char('\t'));
        const QString translated = tab < 0 ? I18n::text(caption) : I18n::text(caption.left(tab)) + caption.mid(tab);
        QAction *action = parent->addAction(translated, this, run);
        action->setData(id);
        return action;
    };
    add(&menu, QStringLiteral("&Undo"), 41163, [this] { m_search->undo(); })->setEnabled(m_search->isUndoAvailable());
    menu.addSeparator();
    add(&menu, QStringLiteral("Cu&t"), 41164, [this] { m_search->cut(); })->setEnabled(m_search->hasSelectedText());
    add(&menu, QStringLiteral("&Copy"), 41165, [this] { m_search->copy(); })->setEnabled(m_search->hasSelectedText());
    const bool canPaste = !QApplication::clipboard()->text().isEmpty();
    add(&menu, QStringLiteral("&Paste"), 41166, [this] { m_search->paste(); })->setEnabled(canPaste);
    add(&menu, QStringLiteral("Paste &Without Punctuation"), 42027, [this] { pasteIntoSearch(1); })->setEnabled(canPaste);
    add(&menu, QStringLiteral("&Delete"), 41168, [this] { m_search->insert(QString()); })->setEnabled(m_search->hasSelectedText());
    menu.addSeparator();
    add(&menu, QStringLiteral("Select &All"), 41169, [this] { m_search->selectAll(); })->setEnabled(!m_search->text().isEmpty());
    menu.addSeparator();
    QMenu *operators = menu.addMenu(I18n::text("Search Operator"));
    auto insert = [this](const QString &before, const QString &after, bool keepSelection) {
        const QString selected = m_search->selectedText();
        const int start = m_search->hasSelectedText() ? m_search->selectionStart() : m_search->cursorPosition();
        m_search->insert(before + (keepSelection ? selected : QString()) + after);
        if (before == QStringLiteral("<") || before == QStringLiteral("\""))
            m_search->setCursorPosition(start + before.size() + (keepSelection ? selected.size() : 0));
        m_search->setFocus();
    };
    add(operators, QStringLiteral("AND\tspace"), 41195, [insert] { insert(QString(), QStringLiteral(" "), true); });
    add(operators, QStringLiteral("OR\t|"), 41196, [insert] { insert(QString(), QStringLiteral(" | "), true); });
    add(operators, QStringLiteral("NOT\t!"), 41197, [insert] { insert(QStringLiteral("!"), QString(), true); });
    add(operators, QStringLiteral("Group\t< >"), 41198, [insert] { insert(QStringLiteral("<"), QStringLiteral(">"), true); });
    add(operators, QStringLiteral("Quote\t\" \""), 41199, [insert] { insert(QStringLiteral("\""), QStringLiteral("\""), true); });
    QMenu *modifiers = menu.addMenu(I18n::text("Search Modifier"));
    const struct { const char *caption; const char *prefix; int id; } mods[] = {
        {"Match Case", "case:", 41177}, {"Match Diacritics", "diacritics:", 41178}, {"Match Whole Words", "ww:", 41179}, {"Match Path", "path:", 41180},
        {nullptr, nullptr, 0}, {"Match Prefix", "prefix:", 41190}, {"Match Suffix", "suffix:", 41191}, {"Ignore Punctuation", "nopunc:", 41192}, {"Ignore White-space", "nows:", 41193},
        {nullptr, nullptr, 0}, {"Regular Expressions", "regex:", 41194}};
    for (const auto &entry : mods) {
        if (!entry.caption) { modifiers->addSeparator(); continue; }
        const QString prefix = QString::fromLatin1(entry.prefix);
        add(modifiers, QString::fromLatin1(entry.caption) + QLatin1Char('\t') + prefix, entry.id, [insert, prefix] { insert(prefix, QString(), true); });
    }
    QMenu *functions = menu.addMenu(I18n::text("Search Function"));
    add(functions, QStringLiteral("Content Search\tcontent:"), 41170, [insert] { insert(QStringLiteral("content:"), QString(), false); });
    add(functions, QStringLiteral("Located in..."), 41171, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Folder"));
        if (!folder.isEmpty()) m_search->insert(QLatin1Char('"') + ResultModel::displayFolder(folder) + QLatin1Char('"'));
    });
    const struct { const char *caption; const char *prefix; int id; } bounds[] = {
        {"Date Modified Before", "dm:<", 41172}, {"Date Modified After", "dm:>", 41173}, {"Size Smaller Than", "size:<", 41174}, {"Size Larger Than", "size:>", 41175}};
    for (const auto &entry : bounds) {
        const QString prefix = QString::fromLatin1(entry.prefix);
        add(functions, QString::fromLatin1(entry.caption) + QLatin1Char('\t') + prefix, entry.id, [insert, prefix] { insert(prefix, QString(), false); });
    }
    functions->addSeparator();
    add(functions, QStringLiteral("Property Search..."), 41176, [this] { searchProperty(); });
    add(&menu, QStringLiteral("Advanced Search..."), 40069, [this] { advancedSearch(); });
    menu.exec(global);
}

void MainWindow::searchProperty() {
    auto rows = Choices::propertyRows();
#ifdef Q_OS_WIN
    const int skipped = -1; // Windows answers `type:` from the registry's associations.
#else
    const int skipped = ResultModel::Type; // Elsewhere the service cannot search the platform's type description yet.
    rows.removeAt(skipped);
#endif
    SelectPropertyDialog dialog(rows, 0, this);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedRow() < 0) return;
    const int row = dialog.selectedRow();
    const int column = skipped >= 0 && row >= skipped ? row + 1 : row;
    QString prefix = ResultModel::columnTitle(column).toLower().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (column == ResultModel::Path) prefix = QStringLiteral("location");
    if (column == ResultModel::BitRate) prefix = QStringLiteral("audio-bit-rate");
    if (column == ResultModel::FileListFilename) prefix = QStringLiteral("file-list-name");
    m_search->insert(prefix + QLatin1Char(':'));
    m_search->setFocus();
}

// What a right click on the filter box offers, as in Everything.
void MainWindow::showFilterMenu(const QPoint &global) {
    QMenu menu(this); menu.setObjectName(QStringLiteral("filterBoxMenu"));
    menu.addAction(I18n::text("Edit..."), this, [this] { editFilter(m_filter->currentIndex()); });
    menu.addSeparator();
    menu.addAction(I18n::text("Add to Filters..."), this, &MainWindow::addFilter);
    menu.addAction(I18n::text("Find Filter..."), this, &MainWindow::findFilter);
    menu.addAction(I18n::text("Organize Filters..."), this, [this] { organizeFilters(); });
    menu.addSeparator();
    // Only the first filter, the one that adds nothing, as in Everything; the rest are in the box.
    if (!m_options.filters.isEmpty()) {
        QAction *a = menu.addAction(m_options.filters.first().name);
        a->setCheckable(true);
        a->setChecked(m_filter->currentIndex() == 0);
        auto *group = new QActionGroup(&menu);
        group->addAction(a);
        connect(a, &QAction::triggered, this, [this] { setFilter(0); });
    }
    menu.addSeparator();
    menu.addAction(m_options.filterBoxLeft ? QStringLiteral("Move Filter Bar to Right") : QStringLiteral("Move Filter Bar to Left"), this, [this] {
        Options o = m_options;
        o.filterBoxLeft = !o.filterBoxLeft;
        keepOptions(o);
    });
    menu.addSeparator();
    menu.addAction(m_filterBarAction);
    menu.addAction(m_statusBarAction);
    menu.addSeparator();
    menu.addAction(m_bookmarksDock->toggleViewAction());
    menu.addAction(m_filtersDock->toggleViewAction());
    menu.addAction(m_previewAction);
    menu.exec(global);
}

void MainWindow::showFilterSidebarMenu(int index, const QPoint &global, bool pane) {
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("filterSidebarMenu"));
    auto command = [&](const QString &caption, int id, const std::function<void()> &run) {
        QAction *action = menu.addAction(caption, this, run);
        action->setData(id);
        static const QMap<int, QString> help = {
            {40222, QStringLiteral("Edit this filter.")}, {40309, QStringLiteral("Copy this filter's search expression.")},
            {40310, QStringLiteral("Delete this filter after confirmation.")}, {40067, QStringLiteral("Save the current search as a filter.")},
            {40147, QStringLiteral("Find and apply a named filter.")}, {40068, QStringLiteral("Edit filters, their order, macros and shortcuts.")},
            {40116, QStringLiteral("Use the Everything filter.")}};
        action->setStatusTip(help.value(id));
        return action;
    };
    if (index >= 0 && index < m_options.filters.size()) {
        command(QStringLiteral("&Edit..."), 40222, [this, index] { if (editFilter(index)) setFilter(index); });
        menu.addSeparator();
        command(QStringLiteral("&Copy"), 40309, [this, index] { QApplication::clipboard()->setText(m_options.filters[index].query); });
        menu.addSeparator();
        QAction *remove = command(QStringLiteral("&Delete"), 40310, [this, index] {
            if (index < 1 || index >= m_options.filters.size()) return;
            if (QMessageBox::question(this, I18n::name("&Delete"), I18n::text("Are you sure you want to delete this filter?") + QStringLiteral("\n\n") + m_options.filters[index].name,
                                      QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes) != QMessageBox::Yes) return;
            const int active = m_filter->currentIndex();
            applyFilterSettings(-1);
            Options o = m_options;
            o.filters.removeAt(index);
            keepOptions(o);
            const int chosen = active == index ? 0 : active > index ? active - 1 : active;
            { const QSignalBlocker blocker(m_filter); m_filter->setCurrentIndex(chosen); }
            syncFilterViews();
            updateTabTitle(m_currentTab);
            applyFilterSettings(chosen);
            searchLive();
        });
        // E1 currently uses the first filter as its reserved Everything entry.
        remove->setEnabled(index > 0);
        if (index == 0) remove->setStatusTip(QStringLiteral("The reserved Everything filter cannot be deleted in this build."));
        menu.addSeparator();
    }
    command(QStringLiteral("Add to Filters..."), 40067, [this] { addFilter(); });
    command(QStringLiteral("Find Filter..."), 40147, [this] { findFilter(); });
    command(QStringLiteral("Organize Filters..."), 40068, [this] { organizeFilters(); });
    menu.addSeparator();
    QAction *everything = command(QStringLiteral("Everything"), 40116, [this] { setFilter(0); });
    everything->setCheckable(true);
    auto *group = new QActionGroup(&menu); group->addAction(everything);
    everything->setChecked(m_filter->currentIndex() == 0);
    if (pane) {
        auto forward = [&](QAction *source, int id) {
            QAction *action = menu.addAction(source->text());
            action->setData(id);
            action->setCheckable(source->isCheckable()); action->setChecked(source->isChecked()); action->setEnabled(source->isEnabled());
            action->setStatusTip(source->statusTip());
            connect(action, &QAction::triggered, source, &QAction::trigger);
        };
        menu.addSeparator();
        forward(m_filterBarAction, 40035); forward(m_statusBarAction, 40039);
        menu.addSeparator();
        forward(m_foldersDock->toggleViewAction(), 40192); forward(m_bookmarksDock->toggleViewAction(), 40303); forward(m_filtersDock->toggleViewAction(), 40195); forward(m_previewAction, 40055);
    }
    menu.exec(global);
}

void MainWindow::placeFilterBox() {
    // The search box takes the room; the filter list is at one end of the bar.
    m_bar->removeWidget(m_filter);
    m_bar->insertWidget(m_options.filterBoxLeft ? 0 : 1, m_filter);
}

// Remembers every menu entry and the keys it started with, so Options can list them and put them back.
void MainWindow::registerCommands() {
    auto plain = [](QString text) {
        text.remove(QLatin1Char('&'));
        return text;
    };
    for (QAction *top : menuBar()->actions()) {
        QMenu *menu = top->menu();
        if (!menu) continue;
        const QString group = plain(top->text());
        for (QAction *a : menu->actions()) {
            if (a->isSeparator() || a->menu() || a->text().isEmpty() || m_historyTrail.contains(a) || m_filterActions.contains(a)) continue;
            // Bookmark entries are rebuilt when the menu opens; their keys belong to the bookmark editor.
            if (menu == m_bookmarkMenu && a != m_addBookmarkAction && a != m_findBookmarkAction && a != m_organizeBookmarksAction) continue;
            QStringList defaults;
            for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
            m_commands.append({{group + QLatin1Char('/') + plain(a->text()), plain(group + QStringLiteral(": ") + a->text()), defaults}, a});
        }
    }
    // The keys for the last closed tab and window: their menu text is the search, so they get fixed names here.
    const QPair<QAction *, QString> reopen[] = {{m_reopenTabAction, QStringLiteral("Restore Recently Closed Tab")}, {m_reopenWindowAction, QStringLiteral("Restore Recently Closed Window")}};
    for (const auto &[a, name] : reopen)
        if (a) m_commands.append({{QStringLiteral("History/") + name, QStringLiteral("History: ") + name, {a->shortcut().toString(QKeySequence::PortableText)}}, a});
    if (m_rescanMenu && !m_commandMenus.contains({m_rescanMenu, QStringLiteral("Indexes/Rescan/")})) m_commandMenus.append({m_rescanMenu, QStringLiteral("Indexes/Rescan/")});
    for (const auto &[menu, prefix] : std::as_const(m_commandMenus))
        for (QAction *a : menu->actions()) {
            // A note in a menu is no command; Stop Debug Logging is one, though off until logging starts.
            if (a->isSeparator() || a->menu() || a->text().isEmpty() || (!a->isEnabled() && a != m_stopLogAction)) continue;
            QStringList defaults;
            for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
            m_commands.append({{prefix + plain(a->text()), plain(prefix.left(prefix.indexOf(QLatin1Char('/'))) + QStringLiteral(": ") + prefix.mid(prefix.indexOf(QLatin1Char('/')) + 1).chopped(1) + QStringLiteral(" > ") + a->text()), defaults}, a});
        }
    for (const auto &[group, a] : std::as_const(m_hiddenGroups)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        // "Result List/Hot Item" and "Copy": the title says "Result List: Hot Item > Copy".
        const int slash = static_cast<int>(group.indexOf(QLatin1Char('/')));
        const QString title = slash < 0 ? group + QStringLiteral(": ") + a->text() : group.left(slash) + QStringLiteral(": ") + group.mid(slash + 1) + QStringLiteral(" > ") + a->text();
        m_commands.append({{group + QLatin1Char('/') + plain(a->text()), plain(title), defaults}, a});
    }
    for (QAction *a : std::as_const(m_hiddenBookmarks)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("Bookmarks/") + plain(a->text()), plain(QStringLiteral("Bookmarks: ") + a->text()), defaults}, a});
    }
    for (QAction *a : std::as_const(m_hiddenSearch)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("Search/") + plain(a->text()), plain(QStringLiteral("Search: ") + a->text()), defaults}, a});
    }
    for (QAction *a : std::as_const(m_hiddenView)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("View/") + plain(a->text()), plain(QStringLiteral("View: ") + a->text()), defaults}, a});
    }
    // Edit > Advanced is a menu of its own, but its commands are Edit's.
    if (m_advancedMenu)
        for (QAction *a : m_advancedMenu->actions()) {
            if (a->isSeparator()) continue;
            QStringList defaults;
            for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
            m_commands.append({{QStringLiteral("Edit/") + plain(a->text()), plain(QStringLiteral("Edit: ") + a->text()), defaults}, a});
        }
    for (QAction *a : std::as_const(m_hiddenEdit)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("Edit/") + plain(a->text()), plain(QStringLiteral("Edit: ") + a->text()), defaults}, a});
    }
    for (QAction *a : std::as_const(m_hiddenFile)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("File/") + plain(a->text()), plain(QStringLiteral("File: ") + a->text()), defaults}, a});
    }
    for (QAction *a : std::as_const(m_hiddenHistory)) {
        QStringList defaults;
        for (const QKeySequence &k : a->shortcuts()) defaults << k.toString(QKeySequence::PortableText);
        m_commands.append({{QStringLiteral("History/") + plain(a->text()), plain(QStringLiteral("History: ") + a->text()), defaults}, a});
    }
    // Everything's keys for the commands whose keys work in the result list or the search box only.
    static const QMap<QString, QString> scoped = {
#include "keyscopes.inc"
    };
    for (auto &c : m_commands)
        if (scoped.contains(c.first.id)) c.first.defaults = scoped.value(c.first.id).split(QLatin1Char(';'), Qt::SkipEmptyParts);
}

QList<CommandInfo> MainWindow::commands() const {
    QList<CommandInfo> out;
    for (const auto &c : m_commands) out.append(c.first);
    return out;
}

bool MainWindow::runCommand(const QString &id) {
    for (const auto &c : m_commands)
        if (c.first.id == id) {
            if (!c.second->isEnabled()) return false;
            c.second->trigger();
            return true;
        }
    return false;
}

// Everything's numeric command ids, as its SDK publishes them (EVERYTHING_IPC_ID_* in everything_ipc.h), for -command.
// Mode 0 runs the command, 1 turns a checkable one on and 2 turns it off (Everything's "show", "enable" and
// "no toggle" ids). Ids with no command here are left out and do nothing.
namespace {
struct NativeCommand { int number; const char *id; int mode; };
const NativeCommand NativeCommands[] = {
    {40001, "File/New Window", 0}, {40004, "Tools/Connect to ETP Server...", 0}, {40005, "Tools/Options...", 0}, {40006, "File/Exit", 0},
    {40010, "File/New Window", 0}, {40011, "File/Close Window", 0}, {40012, "File/Export...", 0}, {40013, "File/Exit", 0},
    {40014, "File/Open File List...", 0}, {40015, "File/Close File List", 0},
    {40020, "Edit/Cut", 0}, {40021, "Edit/Copy", 0}, {40022, "Edit/Paste", 0}, {40023, "Edit/Select All", 0}, {40029, "Edit/Invert Selection", 0},
    {40030, "View/Zoom/Zoom In", 0}, {40031, "View/Zoom/Zoom Out", 0}, {40032, "View/Zoom/Reset", 0}, {40034, "View/Fullscreen", 0},
    {40035, "View/Filters", 0}, {40036, "View/Refresh", 0}, {40037, "View/Sort By/Ascending", 0}, {40038, "View/Sort By/Descending", 0},
    {40039, "View/Status Bar", 0}, {40040, "History/Back", 0}, {40041, "History/Forward", 0}, {40042, "View/On Top/Never", 0},
    {40043, "View/On Top/Always", 0}, {40044, "View/Window Size/Auto Fit", 0}, {40045, "View/Window Size/Small", 0},
    {40046, "View/Window Size/Medium", 0}, {40047, "View/Window Size/Large", 0}, {40048, "View/On Top/While Searching", 0},
    {40049, "History/Home", 0}, {40050, "View/Toggle LTR/RTL direction", 0}, {40051, "View/Details", 0}, {40052, "View/Medium Thumbnails", 0},
    {40053, "View/Large Thumbnails", 0}, {40054, "View/Extra Large Thumbnails", 0}, {40055, "View/Preview", 0},
    {40057, "View/Increase Thumbnail Size", 0}, {40058, "View/Decrease Thumbnail Size", 0},
    {40060, "Search/Match Case", 0}, {40061, "Search/Match Whole Words", 0}, {40062, "Search/Match Path", 0}, {40063, "Search/Regular Expressions", 0},
    {40066, "Search/Match Diacritics", 0}, {40067, "Search/Add to Filters...", 0}, {40068, "Search/Organize Filters...", 0},
    {40069, "Search/Advanced Search...", 0}, {40072, "Tools/Connect to ETP Server...", 0}, {40073, "Tools/Disconnect from ETP Server", 0},
    {40074, "Tools/Options...", 0}, {40075, "Tools/Debug/Console", 0}, {40076, "Tools/File List Editor...", 0},
    {40080, "Help/Everywhere Help", 0}, {40081, "Help/Everywhere Website", 0}, {40082, "Help/Check for Updates...", 0}, {40083, "Help/About Everywhere", 0},
    {40084, "Help/Search Syntax", 0}, {40085, "Help/Command Line Options", 0}, {40086, "Help/Regular Expression Syntax", 0}, {40087, "Help/Donate", 0},
    {40090, "Bookmarks/Add to Bookmarks...", 0}, {40091, "Bookmarks/Organize Bookmarks...", 0},
    {40096, "View/Filters", 1}, {40097, "View/Filters", 2}, {40098, "View/Preview", 1}, {40099, "View/Preview", 2},
    {40100, "View/Status Bar", 1}, {40101, "View/Status Bar", 2}, {40102, "View/Details", 1}, {40103, "View/Medium Thumbnails", 1},
    {40104, "View/Large Thumbnails", 1}, {40105, "View/Extra Large Thumbnails", 1},
    {40106, "Search/Match Case", 1}, {40107, "Search/Match Whole Words", 1}, {40108, "Search/Match Path", 1}, {40109, "Search/Regular Expressions", 1},
    {40110, "Search/Match Diacritics", 1}, {40111, "Search/Match Case", 2}, {40112, "Search/Match Whole Words", 2}, {40113, "Search/Match Path", 2},
    {40114, "Search/Regular Expressions", 2}, {40115, "Search/Match Diacritics", 2},
    {41000, "File/Open", 0}, {41002, "File/Open Path", 0}, {41003, "File/Open Path", 0}, {41004, "File/Delete", 0}, {41005, "File/Delete Permanently", 0},
    {41006, "File/Rename", 0}, {41007, "File/Copy Full Path", 0}, {41008, "File/Copy Path", 0}, {41009, "File/Properties", 0}, {41010, "Result List/Focus Result List", 0},
    {41011, "File/Copy Name", 0}, {41012, "Result List/Size All Columns to Fit", 0},
    {41018, "Result List/Item Down", 0}, {41019, "Result List/Item Up", 0}, {41020, "Result List/Page Up", 0}, {41021, "Result List/Page Down", 0},
    {41022, "Result List/Start of List", 0}, {41023, "Result List/End of List", 0}, {41024, "Result List/Item Down Extend", 0},
    {41025, "Result List/Item Up Extend", 0}, {41026, "Result List/Page Up Extend", 0}, {41027, "Result List/Page Down Extend", 0},
    {41028, "Result List/Start of List Extend", 0}, {41029, "Result List/End of List Extend", 0}, {41030, "Result List/Focus Down", 0},
    {41031, "Result List/Focus Up", 0}, {41032, "Result List/Focus Page Up", 0}, {41033, "Result List/Focus Page Down", 0},
    {41034, "Result List/Focus Start of List", 0}, {41035, "Result List/Focus End of List", 0},
    {41036, "Result List/Scroll Left or Thumbnail Left", 0}, {41037, "Result List/Scroll Right or Thumbnail Right", 0},
    {41038, "Result List/Scroll Page Left or Thumbnail Focus Left", 0}, {41039, "Result List/Scroll Page Right or Thumbnail Focus Right", 0},
    {41040, "Result List/Select Focus", 0}, {41041, "Result List/Toggle Focus Selection", 0}, {41046, "Result List/Context Menu", 0},
    {41048, "File/Open New", 0}, {41049, "File/Open With", 0}, {41050, "File/Edit", 0}, {41051, "File/Play", 0}, {41052, "File/Print", 0},
    {41054, "File/Print To", 0}, {41055, "File/Run As", 0}, {41056, "File/Open With Default Verb", 0},
    {41057, "File/Open Selection and Close Everywhere", 0}, {41058, "Result List/Focus Down Extend", 0}, {41059, "Result List/Focus Up Extend", 0},
    {41060, "Result List/Focus Page Up Extend", 0}, {41061, "Result List/Focus Page Down Extend", 0},
    {41062, "Result List/Focus Start of List Extend", 0}, {41063, "Result List/Focus End of List Extend", 0},
    {41064, "File/Read Extended Information", 0}, {41065, "File/Create Shortcut", 0}, {41066, "Result List/Size All Columns to Fit Window", 0},
    {41067, "File/Copy as CSV", 0}, {41068, "File/Set Run Count...", 0}, {41070, "Result List/Left Extend", 0}, {41071, "Result List/Right Extend", 0},
    {41072, "Result List/Focus Left Extend", 0}, {41073, "Result List/Focus Right Extend", 0},
    {41074, "Result List/Focus Highest Run Count Result", 0}, {41075, "Result List/Focus Last Run Result", 0},
    {41076, "File/Open Selection and do not Close Everywhere", 0}, {41083, "Result List/Scroll Left", 0}, {41084, "Result List/Scroll Right", 0},
    {41085, "Result List/Scroll Page Left", 0}, {41086, "Result List/Scroll Page Right", 0},
    {41300, "View/Sort By/Name", 0}, {41301, "View/Sort By/Path", 0}, {41302, "View/Sort By/Size", 0}, {41303, "View/Sort By/Extension", 0},
    {41304, "View/Sort By/Type", 0}, {41305, "View/Sort By/Date Modified", 0}, {41306, "View/Sort By/Date Created", 0},
    {41307, "View/Sort By/Attributes", 0}, {41308, "View/Sort By/File List Name", 0}, {41309, "View/Sort By/Run Count", 0},
    {41310, "View/Sort By/Date Recently Changed", 0}, {41311, "View/Sort By/Date Accessed", 0}, {41312, "View/Sort By/Date Run", 0},
    {41401, "Result List/Toggle Path Column", 0}, {41402, "Result List/Toggle Size Column", 0}, {41403, "Result List/Toggle Extension Column", 0},
    {41404, "Result List/Toggle Type Column", 0}, {41405, "Result List/Toggle Date Modified Column", 0},
    {41406, "Result List/Toggle Date Created Column", 0}, {41407, "Result List/Toggle Attributes Column", 0},
    {41408, "Result List/Toggle File List Filename Column", 0}, {41409, "Result List/Toggle Run Count Column", 0},
    {41410, "Result List/Toggle Date Recently Changed Column", 0}, {41411, "Result List/Toggle Date Accessed Column", 0},
    {41412, "Result List/Toggle Date Run Column", 0},
    {41500, "File/Custom Verb 1", 0}, {41501, "File/Custom Verb 2", 0}, {41502, "File/Custom Verb 3", 0}, {41503, "File/Custom Verb 4", 0},
    {41504, "File/Custom Verb 5", 0}, {41505, "File/Custom Verb 6", 0}, {41506, "File/Custom Verb 7", 0}, {41507, "File/Custom Verb 8", 0},
    {41508, "File/Custom Verb 9", 0}, {41509, "File/Custom Verb 10", 0}, {41510, "File/Custom Verb 11", 0}, {41511, "File/Custom Verb 12", 0},
    {41700, "Tools/File List Editor...", 0}, {41701, "File/Open File List...", 0}, {41800, "Indexes/Rescan/Rescan All", 0}, {41801, "Index/Force Rebuild", 0},
    {42000, "Search Edit/Focus Search Edit", 0}, {42019, "Search Edit/Delete Previous Word", 0}, {42020, "Search Edit/Auto Complete Search", 0},
    {42021, "Search Edit/Show Search History", 0}, {42022, "Search Edit/Show All Search History", 0},
};
// 40116 to 40123 toggle a built-in filter (a second time goes back to Everything); 40124 to 40130 only select one.
const char *const NativeFilters[] = {"Everything", "Audio", "Compressed", "Document", "Executable", "Folder", "Image", "Video"};
}  // namespace

QString MainWindow::nativeCommandId(int number) {
    for (const NativeCommand &c : NativeCommands)
        if (c.number == number) return QString::fromLatin1(c.id);
    return {};
}

bool MainWindow::commandChecked(const QString &id) const {
    for (const auto &c : m_commands)
        if (c.first.id == id) return c.second->isChecked();
    return false;
}

bool MainWindow::runNativeCommand(int number) {
    if ((number >= 40116 && number <= 40123) || (number >= 40124 && number <= 40130)) {
        const bool toggle = number <= 40123;
        int index = m_filter->findText(QString::fromLatin1(NativeFilters[toggle ? number - 40116 : number - 40123]), Qt::MatchFixedString);
        if (index < 0 && number == 40122) index = m_filter->findText(QStringLiteral("Picture"), Qt::MatchFixedString);
        if (index < 0) return false;
        setFilter(toggle && m_filter->currentIndex() == index ? 0 : index);
        return true;
    }
    // 45000 and up: the filters in their order (0 is the first); 44000 and up: the bookmarks in their order, folders not counted.
    if (number >= 45000 && number < 46000) {
        if (number - 45000 >= m_filter->count()) return false;
        setFilter(number - 45000);
        return true;
    }
    if (number >= 44000 && number < 45000) {
        int n = number - 44000;
        for (const Bookmark &b : loadBookmarks())
            if (b.kind == 0 && n-- == 0) { openBookmark(b); return true; }
        return false;
    }
    for (const NativeCommand &c : NativeCommands) {
        if (c.number != number) continue;
        if (c.mode == 0) return runCommand(QString::fromLatin1(c.id));
        for (const auto &command : m_commands) {
            if (command.first.id != QLatin1String(c.id)) continue;
            QAction *a = command.second;
            if (!a->isEnabled()) return false;
            if (a->isChecked() != (c.mode == 1)) a->trigger();
            return true;
        }
        return false;
    }
    return false;
}

QList<QKeySequence> MainWindow::scopeKeys(KeyScope scope) const {
    QList<QKeySequence> out;
    const QWidget *w = scope == KeyScope::SearchEdit ? static_cast<const QWidget *>(m_search) : static_cast<const QWidget *>(m_view);
    for (QAction *a : w->actions())
        if (m_scopeActions.contains(a)) out.append(a->shortcut());
    return out;
}

QString MainWindow::commandForKey(const QKeySequence &key, const QWidget *where) const {
    // A key of the place itself (the result list, the search box) wins over one that works anywhere.
    QAction *target = nullptr;
    for (QAction *a : where->actions())
        if (m_scopeTargets.contains(a) && a->shortcut() == key) target = m_scopeTargets.value(a);
    for (const auto &c : m_commands) {
        if (!target && c.second->shortcuts().contains(key)) target = c.second;
        if (target && c.second == target) return c.first.id;
    }
    return {};
}

QKeySequence MainWindow::shortcutOf(const QString &id) const {
    for (const auto &c : m_commands)
        if (c.first.id == id) return c.second->shortcut();
    return {};
}

// Gives each command the keys the user chose, or the ones it began with. A key that works anywhere goes on the
// command; one for the result list or the search box goes on a second action in that widget, which runs the command.
void MainWindow::applyShortcuts(const QMap<QString, QString> &changed) {
    qDeleteAll(m_scopeActions);
    m_scopeActions.clear();
    m_scopeTargets.clear();
    auto textsOf = [&](const CommandInfo &info) {
        return changed.contains(info.id) ? changed.value(info.id).split(QLatin1Char(';'), Qt::SkipEmptyParts) : info.defaults;
    };
    auto place = [this](QAction *action, const QKeySequence &key, bool resultList, bool searchEdit, bool elsewhere = false) {
        auto *proxy = new QAction(this);
        proxy->setShortcut(key);
        proxy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        if (searchEdit) m_search->addAction(proxy);
        if (resultList) {
            m_view->addAction(proxy);
            if (m_grid) m_grid->addAction(proxy);
        }
        if (elsewhere)
            for (QWidget *w : {static_cast<QWidget *>(m_foldersDock), static_cast<QWidget *>(m_filtersDock), static_cast<QWidget *>(m_bookmarksDock), static_cast<QWidget *>(m_preview)})
                if (w) w->addAction(proxy);
        connect(proxy, &QAction::triggered, this, [action] {
            if (action->isEnabled()) action->trigger();
        });
        m_scopeActions.append(proxy);
        m_scopeTargets.insert(proxy, action);
    };
    // A key a command has in one place wins there over a command that has it everywhere (Ctrl+Space toggles a row
    // in the list and shows suggestions in the box): the other command then gets it everywhere else.
    QSet<QKeySequence> inList, inBox;
    for (const auto &[info, action] : m_commands)
        for (const QString &t : textsOf(info)) {
            const KeyBinding b = KeyBinding::parse(t);
            if (b.scope == KeyScope::ResultList) inList.insert(b.key);
            else if (b.scope == KeyScope::SearchEdit) inBox.insert(b.key);
        }
    for (const auto &[info, action] : m_commands) {
        QList<QKeySequence> keys;
        for (const QString &t : textsOf(info)) {
            const KeyBinding b = KeyBinding::parse(t);
            if (b.key.isEmpty()) continue;
            if (b.scope == KeyScope::Global) {
                const bool list = inList.contains(b.key), box = inBox.contains(b.key);
                // Shift+Del deletes the files selected in the list: not from a sidebar, where that is not in sight.
                const bool elsewhere = b.key[0].key() != Qt::Key_Delete;
                if (!list && !box) keys.append(b.key);
                else if (elsewhere || !list || !box) place(action, b.key, !list, !box, elsewhere);
                continue;
            }
            place(action, b.key, b.scope == KeyScope::ResultList, b.scope == KeyScope::SearchEdit);
        }
        action->setShortcutContext(Qt::WindowShortcut);
        action->setShortcuts(keys);
    }
    freeMenuLetters();
}

// Alt and a letter that is a command's own key (Alt+D goes to the search box) runs the command, as in Everything, and
// not a menu that has this letter in the language in use: the menu gets another letter of its name, or none (#432).
void MainWindow::freeMenuLetters() {
    QSet<QChar> taken;
    for (const auto &[info, action] : std::as_const(m_commands))
        for (const QKeySequence &key : action->shortcuts())
            if (key.count() == 1 && key[0].keyboardModifiers() == Qt::AltModifier && key[0].key() < 0x10000) taken.insert(QChar(static_cast<char16_t>(key[0].key())).toUpper());
    const auto letterAt = [](const QString &text) { const int at = static_cast<int>(text.indexOf(QLatin1Char('&'))); return at >= 0 && at + 1 < text.size() ? at + 1 : -1; };
    QList<QPair<QAction *, QString>> menus;
    QSet<QChar> others;
    for (QAction *top : menuBar()->actions()) {
        const QString source = top->property("everywhereSourceText").toString();
        if (source.isEmpty()) continue;
        const QString text = I18n::text(source);
        menus.append({top, text});
        if (const int at = letterAt(text); at > 0 && !taken.contains(text[at].toUpper())) others.insert(text[at].toUpper());
    }
    for (auto &[top, text] : menus) {
        if (const int at = letterAt(text); at > 0 && taken.contains(text[at].toUpper())) {
            // Some languages write the letter behind the name: "(&D)".
            const bool behind = at >= 2 && text[at - 2] == QLatin1Char('(');
            if (behind) text = text.left(at - 2).trimmed();
            else text.remove(at - 1, 1);
            for (int i = 0; i < text.size() && !behind; ++i) {
                const QChar letter = text[i].toUpper();
                if (!letter.isLetter() || taken.contains(letter) || others.contains(letter)) continue;
                others.insert(letter);
                text.insert(i, QLatin1Char('&'));
                break;
            }
        }
        if (top->text() != text) top->setText(text);
    }
}

// The Filters and Bookmarks sidebars: docks on the left, hidden until the View menu shows them. A click on a
// filter picks it; a click on a bookmark opens it in the current tab.
// The menu entries and the sidebar show the filter the box has.
void MainWindow::syncFilterViews() {
    const int now = m_filter->currentIndex();
    for (int i = 0; i < m_filterActions.size(); ++i) m_filterActions[i]->setChecked(i == now);
    if (m_filterList && m_filterList->currentRow() != now) {
        const QSignalBlocker listBlocker(m_filterList);
        m_filterList->setCurrentRow(now);
    }
}

void MainWindow::makeSidebars(QMenu *viewMenu) {
    m_filtersDock = new Sidebar(QStringLiteral("filtersDock"), this);
    m_filterList = new QListWidget;
    m_filterList->setFrameShape(QFrame::NoFrame);
    m_filterList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_filterList->installEventFilter(this);
    m_filterList->viewport()->installEventFilter(this);
    connect(m_filterList, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        showFilterSidebarMenu(m_filterList->indexAt(at).row(), m_filterList->viewport()->mapToGlobal(at));
    });
    m_filtersDock->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_filtersDock, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        showFilterSidebarMenu(-1, m_filtersDock->mapToGlobal(at), true);
    });
    m_filtersDock->setWidget(m_filterList);
    addDockWidget(Qt::LeftDockWidgetArea, m_filtersDock);
    m_filtersDock->installEventFilter(this);
    m_filtersDock->hide();
    // Applying a filter can rebuild this list. Wait until the mouse/key event has returned.
    auto activate = [this](int row) {
        QTimer::singleShot(0, this, [this, row] {
            if (row >= 0 && row < m_filter->count() && m_filterList->currentRow() == row && row != m_filter->currentIndex()) setFilter(row);
        });
    };
    connect(m_filterList, &QListWidget::currentRowChanged, this, activate);
    // A context-clicked row is already highlighted, so clicking or pressing Enter may not change currentRow.
    connect(m_filterList, &QListWidget::itemClicked, this, [this, activate] { activate(m_filterList->currentRow()); });
    connect(m_filterList, &QListWidget::itemActivated, this, [this, activate] { activate(m_filterList->currentRow()); });

    m_bookmarksDock = new Sidebar(QStringLiteral("bookmarksDock"), this);
    m_bookmarkTree = new QTreeWidget;
    m_bookmarkTree->setHeaderHidden(true);
    m_bookmarkTree->setFrameShape(QFrame::NoFrame);
    m_bookmarkSearch = new QLineEdit;
    m_bookmarkSearch->setClearButtonEnabled(true);
    m_bookmarkSearch->setPlaceholderText(I18n::text("Search"));
    Tooltips::set(m_bookmarkSearch, QStringLiteral("Find a bookmark by its name or search text."), QStringLiteral("findBookmark/search"), 1090);
    auto *bookmarkPane = new QWidget;
    auto *bookmarkColumn = new QVBoxLayout(bookmarkPane);
    bookmarkColumn->setContentsMargins(0, 0, 0, 0);
    bookmarkColumn->setSpacing(0);
    bookmarkColumn->addWidget(m_bookmarkSearch);
    bookmarkColumn->addWidget(m_bookmarkTree, 1);
    m_bookmarksDock->setWidget(bookmarkPane);
    connect(m_bookmarkSearch, &QLineEdit::textChanged, this, &MainWindow::narrowBookmarkTree);
    m_bookmarkTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_bookmarkTree, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &at) { showBookmarkSidebarMenu(m_bookmarkTree->itemAt(at), m_bookmarkTree->viewport()->mapToGlobal(at)); });
    addDockWidget(Qt::LeftDockWidgetArea, m_bookmarksDock);
    m_bookmarksDock->hide();
    connect(m_bookmarkTree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        const QVariant at = item->data(0, Qt::UserRole);
        if (!at.isValid()) return;  // a folder: it opens and closes
        const QList<Bookmark> all = loadBookmarks();
        if (at.toInt() >= 0 && at.toInt() < all.size()) openBookmark(all[at.toInt()]);
    });
    // The Folders sidebar: the folders of the machine as a tree; the search is for what is in the ones chosen.
    m_foldersDock = new Sidebar(QStringLiteral("foldersDock"), this);
    auto *folderModel = new FolderTreeModel(m_foldersDock);
    folderModel->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot);
#ifdef Q_OS_WIN
    const QString top;  // the drives ("/" is the drive the program runs from)
#else
    const QString top = QStringLiteral("/");
#endif
    folderModel->setRootPath(top);
    m_folderTree = new QTreeView;
    m_folderTree->setModel(folderModel);
    m_folderTree->setRootIndex(folderModel->index(top));
    m_folderTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (int c = 1; c < folderModel->columnCount(); ++c) m_folderTree->setColumnHidden(c, true);
    m_folderTree->setHeaderHidden(true);
    m_folderTree->setFrameShape(QFrame::NoFrame);
    auto *folderPane = new QWidget;
    auto *folderColumn = new QVBoxLayout(folderPane);
    folderColumn->setContentsMargins(0, 0, 0, 0);
    folderColumn->setSpacing(0);
    folderColumn->addWidget(m_folderTree, 1);
    m_subfoldersBox = new QCheckBox(I18n::text("Include subfolders"));
    m_subfoldersBox->setObjectName(QStringLiteral("includeSubfolders"));
    m_subfoldersBox->setChecked(m_foldersSubfolders);
    auto *boxRow = new QHBoxLayout;
    boxRow->setContentsMargins(8, 4, 8, 4);
    boxRow->addWidget(m_subfoldersBox);
    folderColumn->addLayout(boxRow);
    m_foldersDock->setWidget(folderPane);
    connect(m_subfoldersBox, &QCheckBox::toggled, this, &MainWindow::setFoldersSubfolders);
    m_folderTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_folderTree, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &at) { showFolderSidebarMenu(m_folderTree->indexAt(at), m_folderTree->viewport()->mapToGlobal(at)); });
    addDockWidget(Qt::LeftDockWidgetArea, m_foldersDock);
    m_foldersDock->hide();
    connect(m_folderTree->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this, folderModel] {
        if (m_choosingFolders) return;
        m_folders.clear();
        for (const QModelIndex &at : m_folderTree->selectionModel()->selectedRows()) m_folders << folderModel->filePath(at);
        if (!m_foldersDock->isHidden()) m_debounce.start();
    });
    connect(folderModel, &QFileSystemModel::directoryLoaded, this, [this, folderModel](const QString &read) {
        if (m_folderSought.isEmpty()) return;
        const QModelIndex at = folderModel->index(m_folderSought);
        if (at.isValid()) m_folderTree->scrollTo(at);
        if (!at.isValid() || QFileInfo(m_folderSought).path() == read) m_folderSought.clear();
    });
    connect(m_folderTree, &QTreeView::pressed, this, [this] { m_folderSought.clear(); });
    // Folders chosen in a sidebar that does not show narrow nothing. (Not when the whole window goes to the tray.)
    connect(m_foldersDock, &QDockWidget::visibilityChanged, this, [this] {
        if (m_foldersShown == !m_foldersDock->isHidden()) return;
        m_foldersShown = !m_foldersShown;
        if (m_foldersShown) showChosenFolders();
        if (!m_folders.isEmpty()) m_debounce.start();
    });
    for (QAbstractItemView *list : {static_cast<QAbstractItemView *>(m_folderTree), static_cast<QAbstractItemView *>(m_filterList), static_cast<QAbstractItemView *>(m_bookmarkTree)}) Sidebar::spaceRows(list);
    // From the top: Folders, Filters, Bookmarks, as in Everything.
    for (QDockWidget *dock : {m_foldersDock, m_filtersDock, m_bookmarksDock}) addDockWidget(Qt::LeftDockWidgetArea, dock);
    QAction *folders = m_foldersDock->toggleViewAction();
    folders->setText(QStringLiteral("&Folders"));
    viewMenu->addAction(folders);
    QAction *bookmarks = m_bookmarksDock->toggleViewAction();
    bookmarks->setText(QStringLiteral("Bookm&arks"));
    bookmarks->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_2));
    viewMenu->addAction(bookmarks);
    QAction *filters = m_filtersDock->toggleViewAction();
    filters->setText(QStringLiteral("Filter&s"));
    filters->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_1));
    viewMenu->addAction(filters);
}

// Search > Advanced Search: the fields of E0's dialog make the search; its filter is chosen too.
void MainWindow::advancedSearch() {
    QStringList filters;
    for (const Filter &f : m_options.filters) filters << f.name;
    AdvancedSearchDialog dialog(filters, m_filter->currentIndex(), this, m_search->text());
    if (dialog.exec() != QDialog::Accepted) return;
    noteSearch();
    if (dialog.filterIndex() != m_filter->currentIndex()) m_filter->setCurrentIndex(dialog.filterIndex());
    setQuery(dialog.query());
    runSearch();
    rememberSearch();
}

// The menu of a folder in the Folders sidebar, as in Everything.
void MainWindow::showFolderSidebarMenu(const QModelIndex &at, const QPoint &global) {
    if (!at.isValid()) return;
    auto *folders = static_cast<QFileSystemModel *>(m_folderTree->model());
    const QString path = folders->filePath(at);
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("folderSidebarMenu"));
    const bool open = m_folderTree->isExpanded(at);
    menu.setDefaultAction(menu.addAction(open ? I18n::text("&Collapse") : I18n::text("&Expand"), this, [this, open, where = QPersistentModelIndex(at)] { m_folderTree->setExpanded(where, !open); }));
    menu.defaultAction()->setEnabled(folders->hasChildren(at));
    menu.addSeparator();
    // Search has everything below the folder, Explore what is directly in it.
    const auto show = [this, path](bool below) {
        setFoldersSubfolders(below);
        showFolderContents(path);
    };
    menu.addAction(I18n::text("Search in Everywhere"), this, [show] { show(true); });
    menu.addAction(I18n::text("Explore in Everywhere"), this, [show] { show(false); });
    menu.addSeparator();
    menu.addAction(I18n::text("P&roperties"), this, [this, path] {
        if (!reachable(QStringList{path})) return;
        const QFileInfo info(path);
        const auto fileTime = [](const QDateTime &t) { return t.isValid() ? (t.toMSecsSinceEpoch() + 11644473600000LL) * 10000 : 0; };
        ev::Row row;
        row.path = ev::encodePath(QDir::cleanPath(path));
        row.flags = ev::FlagDir;
        row.attrs = 0x10;
        row.mtime = fileTime(info.lastModified());
        row.created = fileTime(info.birthTime());
        row.accessed = fileTime(info.lastRead());
        showPropertiesOf({row});
    });
    menu.exec(global);
}

void MainWindow::showFolderContents(const QString &path) {
    if (path.isEmpty()) return;
    if (!m_foldersDock->isHidden()) {
        m_folders = {path};
        showChosenFolders();
        runSearch();
        return;
    }
    m_folderPath = path;
    noteSearch();
    setQuery(QStringLiteral("%1:\"%2\"").arg(m_foldersSubfolders ? QStringLiteral("infolder") : QStringLiteral("parent"), ResultModel::displayPath(path)));
    runSearch();
    rememberSearch();
}

void MainWindow::setFoldersSubfolders(bool on) {
    if (m_foldersSubfolders == on) return;
    m_foldersSubfolders = on;
    const QSignalBlocker blocker(m_subfoldersBox);
    m_subfoldersBox->setChecked(on);
    if (!m_folders.isEmpty() && !m_foldersDock->isHidden()) m_debounce.start();
}

// The folders of the tab are chosen in the sidebar's tree, if it shows.
void MainWindow::showChosenFolders() {
    {
        const QSignalBlocker blocker(m_subfoldersBox);
        m_subfoldersBox->setChecked(m_foldersSubfolders);
    }
    if (m_foldersDock->isHidden() || !reachable(m_folders)) return;
    m_choosingFolders = true;
    const auto *folders = static_cast<QFileSystemModel *>(m_folderTree->model());
    QItemSelection chosen;
    QModelIndex first;
    for (const QString &path : std::as_const(m_folders))
        if (const QModelIndex at = folders->index(path); at.isValid()) {
            chosen.select(at, at);
            if (!first.isValid()) first = at;
        }
    m_folderTree->selectionModel()->setCurrentIndex(first, QItemSelectionModel::NoUpdate);
    m_folderTree->selectionModel()->select(chosen, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (first.isValid()) m_folderTree->scrollTo(first);
    m_folderSought = first.isValid() ? folders->filePath(first) : QString();
    m_choosingFolders = false;
}

// The names of the folders that narrow the search, for the title and the tab: "one|two".
QString MainWindow::foldersTitle(const QStringList &folders) const {
    if (m_foldersDock->isHidden()) return {};
    QStringList names;
    for (const QString &path : folders.mid(0, 10)) {
        const QString name = QFileInfo(QDir::cleanPath(path)).fileName();
        names << (name.isEmpty() ? ResultModel::displayPath(path) : name);
    }
    return names.join(QLatin1Char('|'));
}

// What the folders chosen in the sidebar add to the search.
QString MainWindow::foldersTerm() const {
    if (m_folders.isEmpty() || m_foldersDock->isHidden()) return {};
    QStringList terms;
    for (const QString &path : m_folders)
        terms << QStringLiteral("%1:\"%2\"").arg(m_foldersSubfolders ? QStringLiteral("infolder") : QStringLiteral("parent"), ResultModel::displayPath(path));
    return terms.size() == 1 ? terms.first() : QStringLiteral("<%1>").arg(terms.join(QLatin1Char('|')));
}

void MainWindow::buildSortMenu(QMenu *menu) {
    auto *group = new QActionGroup(this);
    const struct { const char *title; int column; int key; } sorts[] = {
        {"Name", ResultModel::Name, Qt::Key_1},         {"Path", ResultModel::Path, Qt::Key_2},
        {"Size", ResultModel::Size, Qt::Key_3},         {"Extension", ResultModel::Extension, Qt::Key_4},
        {"Type", ResultModel::Type, Qt::Key_5},         {"Date Modified", ResultModel::Modified, Qt::Key_6},
        {"Date Created", ResultModel::Created, Qt::Key_7}, {"Date Accessed", ResultModel::Accessed, 0},
        {"Attributes", ResultModel::Attributes, Qt::Key_8}, {"Run Count", ResultModel::RunCount, 0}};
    for (const auto &sort : sorts) {
        QAction *a = menu->addAction(QString::fromLatin1(sort.title));
        a->setCheckable(true);
        a->setActionGroup(group);
        if (sort.key) a->setShortcut(QKeySequence(Qt::CTRL | sort.key));
        const int column = sort.column;
        connect(a, &QAction::triggered, this, [this, column] { sortBy(column); });
        m_sortActions[column] = a;
    }
    menu->addSeparator();
    menu->addAction(QStringLiteral("&Randomize"), this, [this] {
        m_randomOrder = true;
        m_thenSort.clear();
        applySortOptions();
        m_view->horizontalHeader()->setSortIndicatorShown(false);
        refreshKeepingSelection();
    });
    menu->addAction(QStringLiteral("&Other..."), this, &MainWindow::sortByOther);
    menu->addAction(QStringLiteral("Advanced &Sort..."), this, &MainWindow::advancedSort);
    menu->addSeparator();
    m_mixAction = menu->addAction(QStringLiteral("&Mix Files and Folders"));
    m_mixAction->setCheckable(true);
    m_mixAction->setChecked(m_mixFiles);
    connect(m_mixAction, &QAction::triggered, this, [this](bool on) { setMixFiles(on); });
    menu->addSeparator();
    auto *order = new QActionGroup(this);
    m_ascendingAction = menu->addAction(QStringLiteral("&Ascending"), this, [this] { setSortOrder(Qt::AscendingOrder); });
    m_descendingAction = menu->addAction(QStringLiteral("&Descending"), this, [this] { setSortOrder(Qt::DescendingOrder); });
    for (QAction *a : {m_ascendingAction, m_descendingAction}) {
        a->setCheckable(true);
        a->setActionGroup(order);
    }
    connect(menu, &QMenu::aboutToShow, this, [this] {
        for (auto it = m_sortActions.begin(); it != m_sortActions.end(); ++it) it.value()->setChecked(!m_randomOrder && it.key() == m_sortColumn);
        m_ascendingAction->setChecked(m_sortOrder == Qt::AscendingOrder);
        m_descendingAction->setChecked(m_sortOrder == Qt::DescendingOrder);
    });
}
