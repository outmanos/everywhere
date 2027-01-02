#include "slowreads.h"
#include "settingsfile.h"
#include "files.h"
#include "i18n.h"
#include "longaction.h"
#include "mainwindow.h"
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
#include <QStatusBar>
#include <QTableView>
#include <QListView>
#include <QStyledItemDelegate>
#include <QUrl>

#include "behavior.h"
#include "bookmarkeditor.h"
#include "choices.h"
#include "windowsproperties.h"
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

// The properties an Advanced Sort can use: the ones the service can order by with more than one key.
static const QList<int> &advancedSortColumns() {
    static const QList<int> columns = {ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Extension, ResultModel::Modified, ResultModel::Created,
                                       ResultModel::Accessed, ResultModel::Changed, ResultModel::Attributes, ResultModel::RecentlyChanged};
    return columns;
}

bool MainWindow::canSortFurther(int column) const {
    return advancedSortColumns().contains(column) ||
           (column >= ResultModel::WindowsProperty0 && column <= ResultModel::WindowsPropertyLast && !WindowsProperties::nameOf(column).isEmpty());
}

void MainWindow::advancedSort() {
    // The index's own columns, and the Windows properties shown as columns (the service reads those per result).
    QList<int> columns = advancedSortColumns();
    for (int c = ResultModel::WindowsProperty0; c <= ResultModel::WindowsPropertyLast; ++c)
        if (!WindowsProperties::nameOf(c).isEmpty() && !m_view->isColumnHidden(c)) columns.append(c);
    QList<QPair<int, QString>> choices;
    for (int c : columns) choices.append({c, m_model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString()});
    QList<QPair<int, bool>> current;
    if (!m_randomOrder && columns.contains(m_sortColumn)) {
        current.append({m_sortColumn, m_sortOrder == Qt::DescendingOrder});
        current += m_thenSort;
    }
    AdvancedSortDialog dialog(choices, current, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto keys = dialog.keys();
    if (!keys.isEmpty()) setAdvancedSort(keys);
}

void MainWindow::setAdvancedSort(const QList<QPair<int, bool>> &keys) {
    if (keys.isEmpty()) return;
    m_randomOrder = false;
    m_sortColumn = keys.first().first;
    m_sortOrder = keys.first().second ? Qt::DescendingOrder : Qt::AscendingOrder;
    m_thenSort = keys.mid(1, 2);
    applySortOptions();
    m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    refreshKeepingSelection();
}

void MainWindow::setMixFiles(bool mix) {
    m_mixFiles = mix;
    // A sort-mix: term that has left the search must not put its old value back on the next run.
    m_viewTemp.mix.reset();
    AppSettings().setValue(QStringLiteral("mixFiles"), mix);
    if (m_mixAction) {
        const QSignalBlocker block(m_mixAction);
        m_mixAction->setChecked(mix);
    }
    applySortOptions();
    refreshKeepingSelection();
}

// Tells the service the order beyond the key of the search.
void MainWindow::applySortOptions() {
    QList<QPair<quint8, bool>> then;
    for (const auto &k : m_thenSort) then.append({ResultModel::sortKeyOf(k.first), k.second});
    ev::Client::setSortOptions(m_mixFiles, then);
    // This window's lists have it for themselves: another window sets another for the program.
    m_sortOptions = ev::Client::packSortOptions(m_mixFiles, then);
    m_model->setSortOverride(m_sortOptions);
}

void MainWindow::sortByOther() {
    SelectPropertyDialog dialog(Choices::propertyRows(), m_sortColumn, this, false, true);
    if (dialog.exec() == QDialog::Accepted && dialog.selectedRow() >= 0) { const int column = WindowsProperties::choiceColumn(dialog.selectedRow()); if (column >= 0) sortBy(column); }
}

void MainWindow::setSortOrder(Qt::SortOrder order) {
    m_sortOrder = order;
    m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    refreshKeepingSelection();
}

QString MainWindow::sortProperties() const {
    // The properties are named on the connection before the search that sorts by them: one line per key, the
    // search's own first, then each "then by" key the service takes, empty where a key is not a property.
    auto nameOf = [](int column) { return ResultModel::isWindowsPropertyColumn(column) ? WindowsProperties::nameOf(column) : QString(); };
    QStringList names{nameOf(m_sortColumn)};
    for (const auto &k : m_thenSort.mid(0, 2)) names << nameOf(k.first);
    while (names.size() > 1 && names.last().isEmpty()) names.removeLast();
    // Never null: that would mean the property of whichever window searched last.
    return names == QStringList{QString()} ? QStringLiteral("") : names.join(QLatin1Char('\n'));
}

quint8 MainWindow::sortKey() const {
    if (m_randomOrder) return static_cast<quint8>(ev::SortRandom);
    ev::Client::setSortProperty(sortProperties());
    return ResultModel::sortKeyOf(m_sortColumn);
}

void MainWindow::setMenuBarShown(bool on) {
    const QSignalBlocker blocker(m_menuBarAction);
    m_menuBarAction->setChecked(on);
    menuBar()->setVisible(on);
    fitTopMargin(this);
    AppSettings().setValue(QStringLiteral("menuBarVisible"), on);
    updateTitleBar();
}

void MainWindow::updateTitleBar() {
    if (!m_titleBar) return;
    const bool want = m_options.menuBarInTitleBar && m_menuBarAction && m_menuBarAction->isChecked();
    setFrameWindowFlag(Qt::FramelessWindowHint, want);
    m_titleBar->setShowTitle(m_options.titleBarShowsTitle);
    m_titleBar->setIntegrated(want);
    m_grips->setActive(want);
    const int edge = want && !isMaximized() && !isFullScreen() ? 1 : 0;
    setContentsMargins(edge, edge, edge, edge);
    update();
}

void MainWindow::retranslate() {
    static_cast<Sidebar *>(m_foldersDock)->setTitle(I18n::text("Folders"), I18n::text("Close"));
    static_cast<Sidebar *>(m_bookmarksDock)->setTitle(I18n::text("Bookmarks"), I18n::text("Close"));
    static_cast<Sidebar *>(m_filtersDock)->setTitle(I18n::text("Filters"), I18n::text("Close"));
    for (const auto &action : std::as_const(m_translatedActions)) {
        if (!action) continue;
        action->setText(I18n::text(action->property("everywhereSourceText").toString()));
        action->setStatusTip(I18n::text(action->property("everywhereSourceTip").toString()));
    }
    freeMenuLetters();
    if (m_trayMenu && m_trayMenu->defaultAction())
        m_trayMenu->defaultAction()->setText(I18n::text("&Show Window"));
    m_subfoldersBox->setText(I18n::text("Include subfolders"));
    m_search->setPlaceholderText(I18n::text("Search"));
    m_searchHistoryArrow->setToolTip(I18n::text("Search history"));
    updateSearchIcon();
    m_newTab->setToolTip(I18n::text("New tab (Ctrl+T)"));
    m_detailsButton->setToolTip(I18n::text("Details"));
    m_thumbsButton->setToolTip(I18n::text("Thumbnails"));
    m_loadingLabel->setText(I18n::text("Loading..."));
    m_omitLabel->setText(I18n::text("OMIT"));
    m_tempOmitLabel->setText(I18n::text("TEMP OMIT"));
    setSpokenName(m_search, QStringLiteral("Search"));
    setSpokenName(m_tabs, QStringLiteral("Tabs"));
    setSpokenName(m_newTab, QStringLiteral("New tab"));
    setSpokenName(m_filter, QStringLiteral("Filter"));
    for (QWidget *list : {static_cast<QWidget *>(m_view), static_cast<QWidget *>(m_grid)}) setSpokenName(list, QStringLiteral("Results"));
    setSpokenName(m_detailsButton, QStringLiteral("Details"));
    setSpokenName(m_thumbsButton, QStringLiteral("Thumbnails"));
    setSpokenName(m_filterList, QStringLiteral("Filters"));
    setSpokenName(m_bookmarkTree, QStringLiteral("Bookmarks"));
    setSpokenName(m_bookmarkSearch, QStringLiteral("Search"));
    setSpokenName(m_folderTree, QStringLiteral("Folders"));
    m_progress->setToolTip(I18n::text("Double-click to cancel the search"));
    for (int i = 0; i < m_tabs->count() && i < m_states.size(); ++i)
        if (i == m_currentTab) updateTabTitle(i);
        else m_tabs->setTabText(i, tabTitleFor(m_states[i]));
    emit m_model->headerDataChanged(Qt::Horizontal, 0, ResultModel::ColumnCount - 1);
    // (Also the one the working pane keeps for when another is worked in.)
    for (PaneInfo *pane : std::as_const(m_panes))
        if (pane->mirror) {
            pane->mirror->retranslate();
            emit pane->mirror->model()->headerDataChanged(Qt::Horizontal, 0, ResultModel::ColumnCount - 1);
        }
    refreshMirrors();
    if (!m_model->isSearching() && m_tabs->count()) updateSelectionStatus();
}

void MainWindow::changeEvent(QEvent *event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_thumbsButton) updateControlIcons();
    if (event->type() == QEvent::LanguageChange && !m_translatedActions.isEmpty()) {
        const QVariant language = qApp->property("everywhereLanguageChoice");
        if (language.isValid()) m_options.language = language.toString();
        retranslate();
    }
    // What changed while nobody looked.
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) refreshIfChanged();
    if (event->type() == QEvent::ActivationChange && m_titleBar) m_titleBar->setWindowActive(isActiveWindow());
    if (event->type() == QEvent::ActivationChange && m_options.closeOnDeactivate && !isActiveWindow()) {
        // Not for this program's own dialogs and menus, which are active by then, nor while something is dragged out.
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !isMinimized() && !QApplication::activeWindow() && !QApplication::activePopupWidget() && !QApplication::activeModalWidget() &&
                QGuiApplication::mouseButtons() == Qt::NoButton)
                close();
        });
    }
    if (event->type() == QEvent::WindowStateChange && m_titleBar) {
        m_titleBar->syncWindowState();
        const int edge = m_titleBar->integrated() && !isMaximized() && !isFullScreen() ? 1 : 0;
        setContentsMargins(edge, edge, edge, edge);
    }
}

void MainWindow::paintEvent(QPaintEvent *event) {
    if (testAttribute(Qt::WA_TranslucentBackground)) {
        QPainter painter(this);
        painter.fillRect(event->rect(), palette().window());
    }
    QMainWindow::paintEvent(event);
    // A frameless window without a decoration plugin needs its own outline.
    if (m_titleBar && m_titleBar->integrated() && !m_titleBar->hasThemedFrame() && !isMaximized() && !isFullScreen()) {
        QPainter p(this);
        p.setPen(palette().color(QPalette::Mid));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

// Where the menu bar can be brought back from, as E0 has it on its toolbar and status bar.
void MainWindow::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    menu.addAction(m_menuBarAction);
    menu.addAction(m_filterBarAction);
    menu.addAction(m_statusBarAction);
    menu.exec(event->globalPos());
}

void MainWindow::setOnTopMode(int mode) {
    m_onTopMode = mode;
    AppSettings().setValue(QStringLiteral("onTopMode"), mode);
    if (m_onTopActions.contains(mode)) m_onTopActions[mode]->setChecked(true);
    updateOnTop();
}

void MainWindow::updateOnTop() {
    // on-top: or no-on-top: in the search decides while it is there.
    if (m_viewTemp.onTop) {
        if (windowFlags().testFlag(Qt::WindowStaysOnTopHint) != *m_viewTemp.onTop) setAlwaysOnTop(*m_viewTemp.onTop);
        return;
    }
    setAlwaysOnTop(m_onTopMode == 1 || (m_onTopMode == 2 && (m_model->isSearching() || m_model->isLoading())));
}

void MainWindow::refreshBookmarkTree(const QList<Bookmark> &bookmarks) {
    m_bookmarkTree->clear();
    QHash<QString, QTreeWidgetItem *> folders;
    for (int i = 0; i < bookmarks.size(); ++i) {
        const Bookmark &b = bookmarks[i];
        QTreeWidgetItem *parent = nullptr;
        QString path;
        for (const QString &part : b.folder.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            path += part + QLatin1Char('/');
            QTreeWidgetItem *folder = folders.value(path);
            if (!folder) {
                folder = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_bookmarkTree);
                folder->setText(0, part);
                folders.insert(path, folder);
                folder->setExpanded(true);
            }
            parent = folder;
        }
        if (b.kind == 1) {
            const QString key = path + b.name + QLatin1Char('/');
            if (!folders.contains(key)) {
                auto *folder = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_bookmarkTree);
                folder->setText(0, b.name); folders.insert(key, folder);
            }
            continue;
        }
        if (b.kind == 2) continue;
        auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_bookmarkTree);
        item->setText(0, b.name);
        item->setToolTip(0, Tooltips::plain(b.state.query));
        item->setData(0, Qt::UserRole + 1, b.state.query);
        item->setData(0, Qt::UserRole, i);
    }
    narrowBookmarkTree();
}

// Leaves the bookmarks with the typed text in their name or search, and the folders that have one; a folder that has it
// in its name keeps all of its own.
void MainWindow::narrowBookmarkTree() {
    const QString text = m_bookmarkSearch->text().trimmed();
    const std::function<bool(QTreeWidgetItem *, bool)> look = [&](QTreeWidgetItem *item, bool all) {
        const bool bookmark = item->data(0, Qt::UserRole).isValid();
        all |= item->text(0).contains(text, Qt::CaseInsensitive);
        bool shown = all || (bookmark && item->data(0, Qt::UserRole + 1).toString().contains(text, Qt::CaseInsensitive));
        for (int i = 0; i < item->childCount(); ++i) shown |= look(item->child(i), all);
        item->setHidden(!shown);
        return shown;
    };
    for (int i = 0; i < m_bookmarkTree->topLevelItemCount(); ++i) look(m_bookmarkTree->topLevelItem(i), text.isEmpty());
}

void MainWindow::editBookmark(int index) {
    QList<Bookmark> all = loadBookmarks();
    if (index < 0 || index >= all.size()) return;
    QStringList filters;
    for (int i = 0; i < m_filter->count(); ++i) filters << m_filter->itemText(i);
    BookmarkEditor editor(all[index], filters, shownColumns(), this);
    if (editor.exec() != QDialog::Accepted || editor.bookmark().name.isEmpty()) return;
    all[index] = editor.bookmark();
    saveBookmarks(all);
    rebuildBookmarkMenu();
}

// The menu of the Bookmarks sidebar: what can be done with the bookmark under the mouse, and the commands of the Bookmarks menu.
void MainWindow::showBookmarkSidebarMenu(QTreeWidgetItem *item, const QPoint &global) {
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("bookmarkSidebarMenu"));
    if (item && item->data(0, Qt::UserRole).isValid()) {
        const int index = item->data(0, Qt::UserRole).toInt();
        menu.setDefaultAction(menu.addAction(I18n::text("&Open"), this, [this, index] {
            const QList<Bookmark> all = loadBookmarks();
            if (index >= 0 && index < all.size()) openBookmark(all[index]);
        }));
        menu.addAction(I18n::text("&Edit..."), this, [this, index] { editBookmark(index); });
        menu.addSeparator();
    }
    menu.addAction(I18n::text("Add to Bookmarks..."), this, &MainWindow::addBookmark);
    menu.addAction(I18n::text("Find Bookmark..."), this, &MainWindow::findBookmark);
    menu.addAction(I18n::text("Organize Bookmarks..."), this, &MainWindow::organizeBookmarks);
    menu.exec(global);
}

// Searches the file at `path` as a list instead of the machine; an empty path goes back to the machine.
void MainWindow::openFileList(const QString &path) { m_model->useFileList(path); }

void MainWindow::rebuildRecentFileLists() {
    m_recentListsMenu->clear();
    const QStringList recent = AppSettings().value(QStringLiteral("recentFileLists")).toStringList();
    for (const QString &path : recent) m_recentListsMenu->addAction(QString(path).replace(QLatin1Char('&'), QStringLiteral("&&")), this, [this, path] { openFileList(path); });
    if (!recent.isEmpty()) {
        m_recentListsMenu->addSeparator();
        m_recentListsMenu->addAction(QStringLiteral("Clear Recent File Lists"), this, [this] {
            AppSettings().remove(QStringLiteral("recentFileLists"));
            rebuildRecentFileLists();
        });
    }
    m_recentListsMenu->setEnabled(!recent.isEmpty());
}

QList<int> MainWindow::selectedRowNumbers(int cap) const {
    QList<int> out;
    for (const auto &range : selectedRanges())
        for (quint32 row = range.first; row <= range.second; ++row) {
            if (out.size() >= cap) return out;
            out.append(static_cast<int>(row));
        }
    return out;
}

// The columns on show, left to right.
QList<int> MainWindow::visibleColumns() const {
    QList<int> out;
    QHeaderView *header = m_view->horizontalHeader();
    for (int v = 0; v < header->count(); ++v) {
        const int logical = header->logicalIndex(v);
        if (!header->isSectionHidden(logical)) out << logical;
    }
    return out;
}

QString MainWindow::columnText(int row, int column) const { return m_model->data(m_model->index(row, column), Qt::DisplayRole).toString(); }

// Commands E0 has that have no place in its menus: more ways to copy, tabs by number, omissions, searching from a result.
void MainWindow::makeExtraCommands() {
    auto add = [this](QList<QAction *> &into, const QString &name, std::function<void()> run) {
        auto *a = new QAction(name, this);
        connect(a, &QAction::triggered, this, [run] { run(); });
        addAction(a);
        into.append(a);
        return a;
    };
    add(m_hiddenFile, QStringLiteral("Copy Path"), [this] { copySelectedAs(1); });
    add(m_hiddenFile, QStringLiteral("Copy Path With Quotes"), [this] { copySelectedAs(2); });
    add(m_hiddenFile, QStringLiteral("Copy Full Path With Quotes"), [this] { copySelectedAs(3); });
    add(m_hiddenFile, QStringLiteral("Copy Full Path With Forward Slashes"), [this] { copySelectedAs(4); });
    add(m_hiddenFile, QStringLiteral("Copy as CSV"), [this] { copySelectedAs(5); });
    add(m_hiddenFile, QStringLiteral("Copy as TSV"), [this] { copyProperty(-1); });
    add(m_hiddenFile, QStringLiteral("Clear Run Count"), [this] { setRunCount(0, actionRows(10000)); });
    add(m_hiddenFile, QStringLiteral("Clear Recent File Lists"), [this] {
        AppSettings().remove(QStringLiteral("recentFileLists"));
        rebuildRecentFileLists();
    });
    add(m_hiddenFile, QStringLiteral("Duplicate Tab"), [this] { duplicateTab(m_currentTab); });
    add(m_hiddenFile, QStringLiteral("Move Tab to New Window"), [this] { moveTabToNewWindow(m_host->id, m_currentTab); });
    for (int i = 1; i <= 10; ++i) add(m_hiddenFile, QStringLiteral("Select Tab %1").arg(i), [this, i] { setCurrentTab(i - 1); });
    add(m_hiddenFile, QStringLiteral("Omit"), [this] { omitSelected(false, false); });
    add(m_hiddenFile, QStringLiteral("Omit Extension"), [this] { omitSelected(true, false); });
    add(m_hiddenFile, QStringLiteral("Temporarily Omit"), [this] { omitSelected(false, true); });
    add(m_hiddenFile, QStringLiteral("Temporarily Omit Extension"), [this] { omitSelected(true, true); });
    add(m_hiddenFile, QStringLiteral("Search in Everywhere (New Tab)"), [this] { searchFromResult(false, 1); });
    add(m_hiddenFile, QStringLiteral("Search in Everywhere (New Window)"), [this] { searchFromResult(false, 2); });
    add(m_hiddenFile, QStringLiteral("Search Path in Everywhere"), [this] { searchFromResult(true, 0); });
    add(m_hiddenFile, QStringLiteral("Search Path in Everywhere (New Tab)"), [this] { searchFromResult(true, 1); });
    add(m_hiddenFile, QStringLiteral("Search Path in Everywhere (New Window)"), [this] { searchFromResult(true, 2); });
    for (const bool path : {false, true})
        for (const int where : {0, 1, 2}) {
            const QString name = QStringLiteral("Explore %1in Everywhere%2").arg(path ? QStringLiteral("Path ") : QString(), where == 1 ? QStringLiteral(" (New Tab)") : where == 2 ? QStringLiteral(" (New Window)") : QString());
            add(m_hiddenFile, name, [this, path, where] { searchFromResult(path, where, true); });
        }
    add(m_hiddenFile, QStringLiteral("Delete (Permanently)"), [this] { deleteSelected(true); })->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Delete));
    add(m_hiddenFile, QStringLiteral("Copy Column Value"), [this] { copyColumnValue(false); });
    add(m_hiddenFile, QStringLiteral("Copy Hot Column Value"), [this] { copyColumnValue(true); });
    add(m_hiddenFile, QStringLiteral("Open With Default Verb"), [this] { openSelected(); });
    add(m_hiddenFile, QStringLiteral("Open With Open Verb"), [this] { openSelected(); });
    add(m_hiddenFile, QStringLiteral("Open Selection and Close Everywhere"), [this] {
        const bool was = m_options.closeWindowOnOpen;
        m_options.closeWindowOnOpen = true;
        openSelected();
        m_options.closeWindowOnOpen = was;
    });
    add(m_hiddenFile, QStringLiteral("Open Selection and do not Close Everywhere"), [this] {
        const bool was = m_options.closeWindowOnOpen;
        m_options.closeWindowOnOpen = false;
        openSelected();
        m_options.closeWindowOnOpen = was;
    });
    makeTargetCommands();
    makeWindowCommands();
    add(m_hiddenFile, QStringLiteral("Play"), [this] { openSelected(); });
    add(m_hiddenFile, QStringLiteral("Reindex Properties"), [this] { readExtendedInformation(); });
    add(m_hiddenFile, QStringLiteral("Print"), [this] {
        const QList<ev::Row> rows = firstRows();
        if (!reachable(rows)) return;
        for (const ev::Row &row : rows) {
            if (row.isDir()) continue;
            const QString path = ev::decodePath(row.path);
#ifdef Q_OS_WIN
            // What prints this kind of file; not every kind has something.
            const QString program = QFileInfo(path).fileName();
            const bool started = Files::verb(QStringLiteral("print"), path);
#else
            const QString program = QStringLiteral("lp");
            const bool started = Files::start(program, {path});
#endif
            if (!started) {
                setStatus(I18n::text("Could not start %1").arg(program), true);
                return;
            }
        }
    });
    add(m_hiddenFile, QStringLiteral("Open With"), [this] {
        // The paths are taken first: the rows may be gone when the dialog closes.
        QStringList paths;
        for (const ev::Row &row : firstRows(10)) paths << ev::decodePath(row.path);
        if (!reachable(paths)) return;
        if (paths.isEmpty()) return;
        bool ok = false;
        const QString command = QInputDialog::getText(this, QStringLiteral("Open With"), QStringLiteral("Program (the path is added; %1 puts it elsewhere):"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || command.isEmpty()) return;
        for (const QString &path : std::as_const(paths)) {
            QStringList args = QProcess::splitCommand(command);
            if (args.isEmpty()) return;
            const bool placed = command.contains(QStringLiteral("%1"));
            for (QString &a : args) a.replace(QStringLiteral("%1"), path);
            if (!placed) args << path;
            const QString program = args.takeFirst();
            if (!Files::start(program, args, QFileInfo(path).absolutePath())) setStatus(I18n::text("Could not start %1").arg(program), true);
        }
    });
    for (const QString &kind : {QStringLiteral("Open"), QStringLiteral("Verb")})
        for (int i = 1; i <= 12; ++i) {
            const QString name = QStringLiteral("Custom %1 %2").arg(kind).arg(i);
            add(m_hiddenFile, name, [this, name] { runCustomCommand(name); });
        }
    add(m_hiddenEdit, QStringLiteral("Deselect All"), [this] { activeView()->clearSelection(); });
    add(m_hiddenHistory, QStringLiteral("Reopen All Tabs"), [this] { reopenAllTabs(); });
    add(m_hiddenHistory, QStringLiteral("Reopen All Windows"), [this] { reopenAllWindows(); });
    // Result List: columns on and off, and moving about the list.
    auto addTo = [this](const QString &group, const QString &name, std::function<void()> run, const QKeySequence &key = QKeySequence()) {
        auto *a = new QAction(name, this);
        if (!key.isEmpty()) a->setShortcut(key);
        connect(a, &QAction::triggered, this, [run] { run(); });
        addAction(a);
        m_hiddenGroups.append({group, a});
    };
    // The same, with keys given as text ("Alt+D;Ctrl+E"): for commands that have more than one.
    auto addKeys = [this](const QString &group, const QString &name, std::function<void()> run, const QString &keys) {
        auto *a = new QAction(name, this);
        QList<QKeySequence> list;
        for (const QString &k : keys.split(QLatin1Char(';'), Qt::SkipEmptyParts)) list << QKeySequence::fromString(k, QKeySequence::PortableText);
        a->setShortcuts(list);
        connect(a, &QAction::triggered, this, [run] { run(); });
        addAction(a);
        m_hiddenGroups.append({group, a});
    };
    addKeys(QStringLiteral("Search Edit"), QStringLiteral("Focus Search Edit"), [this] {
        m_search->setFocus();
        m_search->selectAll();
    }, QStringLiteral("Alt+D;Ctrl+E;Ctrl+L"));
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Clear"), [this] { m_search->clear(); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Delete Next Word"), [this] { sendKey(m_search, Qt::Key_Delete, Qt::ControlModifier); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Delete Previous Word"), [this] { sendKey(m_search, Qt::Key_Backspace, Qt::ControlModifier); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Paste Without Punctuation"), [this] { pasteIntoSearch(1); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Paste with OR newlines"), [this] { pasteIntoSearch(2); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Show Search History"), [this] { showSearchHistory(false); });
    addTo(QStringLiteral("Search Edit"), QStringLiteral("Show All Search History"), [this] { showSearchHistory(true); });
    addTo(QStringLiteral("Result List"), QStringLiteral("Focus Result List"), [this] { activeView()->setFocus(); });
    makeListCommands();
    makeMissingCommands();
    addTo(QStringLiteral("Preview"), QStringLiteral("Focus Preview"), [this] { m_preview->setFocus(); });
    addTo(QStringLiteral("Result List"), QStringLiteral("Select Random Result"), [this] {
        if (m_model->rowCount() > 0) goToResult(static_cast<int>(QRandomGenerator::global()->bounded(static_cast<quint32>(m_model->rowCount()))) + 1);
    });
    addTo(QStringLiteral("Result List"), QStringLiteral("Size All Columns to Fit"), [this] { m_view->resizeColumnsToContents(); }, QKeySequence(QKeyCombination(Qt::ControlModifier | Qt::KeypadModifier, Qt::Key_Plus)));
    addTo(QStringLiteral("Result List"), QStringLiteral("Reset Columns"), [this] {
        Options o = m_options;
        o.columns = Options().columns;
        keepOptions(o);
        showColumns(o.columns, true);  // in their order too
    });
    addTo(QStringLiteral("Result List"), QStringLiteral("Focus next selected"), [this] { focusSelected(1); }, QKeySequence(Qt::Key_F4));
    addTo(QStringLiteral("Result List"), QStringLiteral("Focus previous selected"), [this] { focusSelected(-1); }, QKeySequence(Qt::SHIFT | Qt::Key_F4));
    for (int c : {ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified, ResultModel::Extension, ResultModel::Created, ResultModel::Accessed, ResultModel::Attributes,
                  ResultModel::RecentlyChanged, ResultModel::RunCount, ResultModel::DateRun, ResultModel::Type}) {
        const QString title = ResultModel::columnTitle(c);
        if (c == ResultModel::Name || title.isEmpty()) continue;
        addTo(QStringLiteral("Result List"), QStringLiteral("Toggle %1 Column").arg(title), [this, c] {
            QList<int> columns = shownColumns();
            if (columns.contains(c)) columns.removeAll(c); else columns.append(c);
            showColumns(columns, true);
        });
    }
    add(m_hiddenBookmarks, QStringLiteral("Next Bookmark"), [this] { stepBookmark(1); });
    add(m_hiddenBookmarks, QStringLiteral("Previous Bookmark"), [this] { stepBookmark(-1); });
}

QAction *MainWindow::addCommand(const QString &group, const QString &name, std::function<void()> run) {
    auto *a = new QAction(name, this);
    connect(a, &QAction::triggered, this, [run] { run(); });
    addAction(a);
    m_hiddenGroups.append({group, a});
    return a;
}

// A key press for a widget, as if typed there. The keys of the result list and the search box are switched off for
// the moment: they would find this key again and run the command that sent it.
void MainWindow::sendKey(QWidget *widget, int key, Qt::KeyboardModifiers modifiers) {
    for (QAction *a : std::as_const(m_scopeActions)) a->setEnabled(false);
    QKeyEvent press(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &press);
    for (QAction *a : std::as_const(m_scopeActions)) a->setEnabled(true);
}

// What a movement key does in the list. Home and End go to the first and last result, not the ends of a row: the
// table's own keys do that with Ctrl. Shift extends the selection, Ctrl moves the focus only.
void MainWindow::moveInList(int key, Qt::KeyboardModifiers mods) {
    const int count = m_model->rowCount();
    if (count == 0) return;
    if (key == Qt::Key_Home || key == Qt::Key_End) {
        const int row = key == Qt::Key_Home ? 0 : count - 1;
        const bool shift = mods & Qt::ShiftModifier, ctrl = mods & Qt::ControlModifier;
        if (shift) {
            extendSelectionTo(row, ctrl);
        } else if (ctrl) {
            const bool was = std::exchange(m_focusOnly, true);
            m_view->selectionModel()->setCurrentIndex(m_model->index(row, 0), QItemSelectionModel::NoUpdate);
            m_focusOnly = was;
            activeView()->scrollTo(m_model->index(row, 0));
        } else {
            selectOnly(row);
            activeView()->scrollTo(m_model->index(row, 0));
        }
        return;
    }
    if (!(mods & Qt::ControlModifier)) return sendKey(activeView(), key, mods);
    // With Ctrl the focus moves alone; with Shift too, the rows up to it are added, which Qt's views do not do.
    const int before = activeView()->currentIndex().row();
    const bool was = std::exchange(m_focusOnly, true);
    sendKey(activeView(), key, Qt::ControlModifier);
    m_focusOnly = was;
    const int now = activeView()->currentIndex().row();
    if ((mods & Qt::ShiftModifier) && now >= 0 && now != before) extendSelectionTo(now, true);
}

// The clipboard into the search box: 1 without punctuation, 2 with its lines joined by `|` (or).
void MainWindow::pasteIntoSearch(int how) {
    QString text = QApplication::clipboard()->text();
    if (how == 1) {
        QString kept;
        for (const QChar c : text) kept.append(c.isPunct() || c.isSymbol() ? QLatin1Char(' ') : c);
        text = kept.simplified();
    } else {
        text = PastedLines::joined(text, true);
    }
    m_search->insert(text);
    m_search->setFocus();
}

ev::Ranges MainWindow::actionRanges() const {
    if (!m_targetActive) return selectedRanges();
    return m_targetRowsAreHot && m_hotRow >= 0 ? ev::Ranges{{static_cast<quint32>(m_hotRow), static_cast<quint32>(m_hotRow)}} : ev::Ranges();
}

// Runs a command on the item under the mouse, or on the folder an item is in, instead of on the selection.
void MainWindow::actOn(Target target, const std::function<void()> &run) {
    auto folderOf = [](const ev::Row &row) {
        ev::Row folder;
        folder.path = row.parent();
        folder.flags = ev::FlagDir;
        if (!SlowReads::silent({ev::decodePath(folder.path)}).isEmpty()) return folder;
        const Files::Readable readable(ev::decodePath(folder.path));
        const QFileInfo info(readable.path());
        if (info.exists()) {
            folder.mtime = info.lastModified().toMSecsSinceEpoch() * 10000 + 116444736000000000LL;
            folder.created = info.birthTime().isValid() ? info.birthTime().toMSecsSinceEpoch() * 10000 + 116444736000000000LL : 0;
        }
        return folder;
    };
    QList<ev::Row> rows;
    bool hot = false;
    if (target == Target::Parent) {
        QSet<QByteArray> seen;
        for (const ev::Row &r : firstRows()) {
            const ev::Row f = folderOf(r);
            if (f.path.isEmpty() || seen.contains(f.path) || seen.size() >= 10) continue;
            seen.insert(f.path);
            rows.append(f);
        }
    } else {
        if (m_hotRow >= 0) m_model->row(m_hotRow);
        const ev::Row *row = m_model->loadedRow(m_hotRow);
        if (!row) {
            setStatus(I18n::text("There is no item under the mouse"), true);
            return;
        }
        if (target == Target::Hot) {
            rows.append(*row);
            hot = true;
        } else {
            rows.append(folderOf(*row));
        }
    }
    if (rows.isEmpty()) return;
    m_targetRows = rows;
    m_targetRowsAreHot = hot;
    m_targetActive = true;
    run();
    m_targetActive = false;
    m_targetRows.clear();
}

// The text of one column of the selected rows, or of the item under the mouse, on the clipboard.
void MainWindow::copyColumnValue(bool hot) {
    QStringList lines;
    if (hot) {
        if (m_hotRow < 0 || m_hotColumn < 0) return;
        lines << columnText(m_hotRow, m_hotColumn);
    } else {
        const int column = activeView()->currentIndex().isValid() ? activeView()->currentIndex().column() : ResultModel::Name;
        for (int row : rowsToRead()) lines << columnText(row, column);
    }
    if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

// File > Custom Open n and Custom Verb n: the command from Options > Context Menu, once for each selected item (ten at most).
void MainWindow::runCustomCommand(const QString &name) {
    const QString command = m_options.customCommands.value(name);
    if (command.isEmpty()) {
        setStatus(I18n::text("%1 has no command: set one in Options").arg(name), true);
        return;
    }
    int started = 0;
    const QList<ev::Row> rows = firstRows();
    if (!reachable(rows)) return;
    for (const ev::Row &row : rows) {
        if (started >= 10) break;
        const QString path = ev::decodePath(row.path);
        QStringList args = QProcess::splitCommand(command);
        if (args.isEmpty()) return;
        for (QString &a : args) a.replace(QStringLiteral("%1"), path);
        const QString program = args.takeFirst();
        if (Files::start(program, args, ev::decodePath(row.parent()))) ++started;
        else setStatus(I18n::text("Could not start %1").arg(program), true);
    }
}

// View, Window, Folders and Index commands that have no menu entry in E0.
void MainWindow::makeWindowCommands() {
    auto view = [this](const QString &name, std::function<void()> run) { return addCommand(QStringLiteral("View"), name, std::move(run)); };
    view(QStringLiteral("Show Bookmarks"), [this] { m_bookmarksDock->show(); });
    view(QStringLiteral("Show Filters"), [this] { m_filtersDock->show(); });
    view(QStringLiteral("Show Folders"), [this] { m_foldersDock->show(); });
    view(QStringLiteral("Show Preview"), [this] { m_previewAction->setChecked(true); });
    view(QStringLiteral("Show Filter Bar"), [this] { setBarVisible(true, true); });
    view(QStringLiteral("Header"), [this] { m_view->horizontalHeader()->setVisible(!m_view->horizontalHeader()->isVisible()); });
    view(QStringLiteral("Move Filter Bar to Left"), [this] {
        Options o = m_options;
        o.filterBoxLeft = true;
        keepOptions(o);
    });
    view(QStringLiteral("Move Filter Bar to Right"), [this] {
        Options o = m_options;
        o.filterBoxLeft = false;
        keepOptions(o);
    });
    // Native Find Duplicates is a search mode, separate from the visible query text.
    view(QStringLiteral("Find Name Duplicates"), [this] { setFindDuplicates(QStringLiteral("name")); });
    view(QStringLiteral("Find Size Duplicates"), [this] { setFindDuplicates(QStringLiteral("size")); });
    view(QStringLiteral("Clear Find Duplicates"), [this] { setFindDuplicates(QString()); });
    view(QStringLiteral("Toggle LTR/RTL direction"), [] { QApplication::setLayoutDirection(QApplication::layoutDirection() == Qt::LeftToRight ? Qt::RightToLeft : Qt::LeftToRight); });
    // Shift+Escape closes the pane that has the focus, or else the preview and the sidebars one by one.
    view(QStringLiteral("Close Pane"), [this] {
        const QList<QDockWidget *> docks = {m_foldersDock, m_filtersDock, m_bookmarksDock};
        for (QDockWidget *d : docks)
            if (d->isVisible() && d->isAncestorOf(QApplication::focusWidget())) return d->hide();
        if (m_previewAction->isChecked()) return m_previewAction->setChecked(false);
        for (QDockWidget *d : docks)
            if (d->isVisible()) return d->hide();
    })->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Escape));
    addCommand(QStringLiteral("View/Sort By"), QStringLiteral("Date Run"), [this] { sortBy(ResultModel::DateRun); });
    addCommand(QStringLiteral("View/Sort By"), QStringLiteral("Toggle Ascending"), [this] { setSortOrder(m_sortOrder == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder); });
    // F6 and Shift+F6 go round the parts of the window: the search box, the list and the panes that show.
    for (const int by : {1, -1}) {
        QAction *a = addCommand(QStringLiteral("Window"), by > 0 ? QStringLiteral("Next Frame") : QStringLiteral("Previous Frame"), [this, by] {
            QList<QWidget *> ring = {m_search, activeView()};
            if (m_foldersDock->isVisible()) ring << m_folderTree;
            if (m_filtersDock->isVisible()) ring << m_filterList;
            if (m_bookmarksDock->isVisible()) ring << m_bookmarkTree;
            if (m_previewAction->isChecked() && m_preview->isVisible()) ring << m_preview;
            int at = 0;
            for (int i = 0; i < ring.size(); ++i)
                if (ring[i]->isAncestorOf(QApplication::focusWidget()) || ring[i] == QApplication::focusWidget()) at = i;
            ring[(at + by + static_cast<int>(ring.size())) % ring.size()]->setFocus();
        });
        a->setShortcut(QKeySequence(by > 0 ? Qt::Key_F6 : (Qt::SHIFT | Qt::Key_F6)));
    }
    // The split view's own commands (not in E0): the panes and the tabs in them.
    addCommand(QStringLiteral("Split View"), QStringLiteral("Split Right"), [this] { splitView(Qt::Horizontal); })->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backslash));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Split Down"), [this] { splitView(Qt::Vertical); })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Backslash));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Close Pane"), [this] { closePane(); })->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_W));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Merge All Panes"), [this] { unsplit(); });
    addCommand(QStringLiteral("Split View"), QStringLiteral("Next Pane"), [this] { focusPane(1); })->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_PageDown));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Previous Pane"), [this] { focusPane(-1); })->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_PageUp));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Move Tab to Next Pane"), [this] { moveTabToPane(1); })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_PageDown));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Move Tab to Previous Pane"), [this] { moveTabToPane(-1); })->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_PageUp));
    // Window-manager keys: Ctrl+Alt+arrow goes to the pane that way, with Shift the current tab goes there.
    const struct { const char *name; int dx, dy; Qt::Key key; } ways[] = {
        {"Left", -1, 0, Qt::Key_Left}, {"Right", 1, 0, Qt::Key_Right}, {"Up", 0, -1, Qt::Key_Up}, {"Down", 0, 1, Qt::Key_Down}};
    for (const auto &way : ways) {
        const int dx = way.dx, dy = way.dy;
        addCommand(QStringLiteral("Split View"), QStringLiteral("Focus Pane %1").arg(QLatin1String(way.name)), [this, dx, dy] { focusPaneToward(dx, dy); })
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | way.key));
        addCommand(QStringLiteral("Split View"), QStringLiteral("Move Tab to Pane %1").arg(QLatin1String(way.name)), [this, dx, dy] { moveTabToward(dx, dy); })
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | way.key));
    }
    // Not Ctrl+Shift+PgUp and PgDn, which extend the selection from the search box and the list, as in E1 (#429).
    addCommand(QStringLiteral("Split View"), QStringLiteral("Move Tab Left"), [this] { moveTabBy(-1); })->setShortcut(QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_PageUp));
    addCommand(QStringLiteral("Split View"), QStringLiteral("Move Tab Right"), [this] { moveTabBy(1); })->setShortcut(QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_PageDown));
    // Folders: the sidebar's own commands.
    QAction *upOneDir = addCommand(QStringLiteral("Folders"), QStringLiteral("Up One Dir"), [this] {
        const QModelIndex now = m_folderTree->currentIndex();
        if (!now.isValid() || !now.parent().isValid()) return;
        if (!m_foldersDock->isHidden()) return m_folderTree->setCurrentIndex(now.parent());
        showFolderContents(static_cast<QFileSystemModel *>(m_folderTree->model())->filePath(now.parent()));
    });
    upOneDir->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Up));
    addCommand(QStringLiteral("Folders"), QStringLiteral("Clear Selection"), [this] {
        m_folderTree->clearSelection();
        m_folderTree->setCurrentIndex(QModelIndex());
    });
    addCommand(QStringLiteral("Folders"), QStringLiteral("Toggle Subfolders"), [this] {
        setFoldersSubfolders(!m_foldersSubfolders);
    });
    addCommand(QStringLiteral("Folders"), QStringLiteral("New Folder"), [this] {
        const QModelIndex now = m_folderTree->currentIndex();
        if (!now.isValid()) return;
        auto *model = static_cast<QFileSystemModel *>(m_folderTree->model());
        bool ok = false;
        const QString name = QInputDialog::getText(this, QStringLiteral("New Folder"), QStringLiteral("Name of the new folder:"), QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || name.isEmpty() || name.contains(QLatin1Char('/'))) return;
        if (!QDir(model->filePath(now)).mkdir(name)) setStatus(I18n::text("Could not create %1").arg(name), true);
    });
    // Index: rebuild; and one omission taken back.
    addCommand(QStringLiteral("Index"), QStringLiteral("Force Rebuild"), [this] { rescanAll(); });
    addCommand(QStringLiteral("File"), QStringLiteral("Remove Result Omission"), [this] {
        QList<Omission> list = loadOmissions();
        const qsizetype before = list.size();
        for (const ev::Row &row : firstRows()) {
            const QString path = ev::decodePath(row.path);
            list.removeIf([&](const Omission &o) {
                return (o.kind == Omission::Path || o.kind == Omission::FilePath || o.kind == Omission::FolderPath) && o.text == path;
            });
        }
        if (list.size() == before) return;
        saveOmissions(list);
        updateOmitLabels();
        if (m_omit) runSearch();
    });
}

// Result List > Hot Item, Hot Item Parent and Parent: the file commands for something other than the selection.
void MainWindow::makeTargetCommands() {
    struct Op {
        const char *name;
        std::function<void()> run;
        bool parent;  // also for the Parent groups
    };
    const QList<Op> ops = {
        {"Open", [this] { openSelected(); }, true},
        {"Open Path", [this] { openSelectedFolders(); }, false},
        {"Copy", [this] { copyFilesToClipboard(); }, true},
        {"Cut", [this] { cutFilesToClipboard(); }, true},
        {"Paste", [this] { pasteFiles(); }, true},
        {"Delete", [this] { deleteSelected(false); }, true},
        {"Rename", [this] { renameSelected(); }, true},
        {"Properties", [this] { showProperties(); }, true},
        {"Omit", [this] { omitSelected(false, false); }, true},
        {"Omit Extension", [this] { omitSelected(true, false); }, false},
        {"Temporarily Omit", [this] { omitSelected(false, true); }, true},
        {"Temporarily Omit Extension", [this] { omitSelected(true, true); }, false},
        {"Explore in Everywhere", [this] { searchFromResult(false, 0, true); }, true},
        {"Search in Everywhere", [this] { searchFromResult(false, 0); }, true},
        {"Copy Name", [this] { copySelected(true); }, false},
        {"Copy Path", [this] { copySelectedAs(1); }, false},
        {"Copy Full Path", [this] { copySelected(false); }, false},
        {"Copy Path With Quotes", [this] { copySelectedAs(2); }, false},
        {"Copy Full Path With Quotes", [this] { copySelectedAs(3); }, false},
    };
    struct Group {
        const char *name;
        Target target;
        bool all;
    };
    for (const Group &g : {Group{"Hot Item", Target::Hot, true}, Group{"Hot Item Parent", Target::HotParent, false}, Group{"Parent", Target::Parent, false}})
        for (const Op &op : ops) {
            if (!g.all && !op.parent) continue;
            addCommand(QStringLiteral("Result List/") + QString::fromLatin1(g.name), QString::fromLatin1(op.name), [this, t = g.target, run = op.run] { actOn(t, run); });
        }
    // The hot item can also be picked, put back or flipped.
    auto pick = [this](QItemSelectionModel::SelectionFlag how) {
        if (m_hotRow < 0 || m_hotRow >= m_model->rowCount()) return;
        m_view->selectionModel()->select(QItemSelection(m_model->index(m_hotRow, 0), m_model->index(m_hotRow, ResultModel::ColumnCount - 1)), how | QItemSelectionModel::Rows);
    };
    addCommand(QStringLiteral("Result List/Hot Item"), QStringLiteral("Toggle Select"), [pick] { pick(QItemSelectionModel::Toggle); });
    addCommand(QStringLiteral("Result List/Hot Item"), QStringLiteral("Select"), [pick] { pick(QItemSelectionModel::Select); });
    addCommand(QStringLiteral("Result List/Hot Item"), QStringLiteral("Deselect"), [pick] { pick(QItemSelectionModel::Deselect); });
    addCommand(QStringLiteral("Result List/Hot Item"), QStringLiteral("Copy Column Value"), [this] { copyColumnValue(true); });
}

// Result List: moving about the list and scrolling it. Each command is what its key does in the view, so the keys
// can be moved and the search box can use them too.
// What a result's run history says: path to how often it was run and when last (a FILETIME).
static QMap<QByteArray, QPair<quint32, qint64>> runHistoryOf(const QString &socket, QString *error) {
    QMap<QByteArray, QPair<quint32, qint64>> out;
    QList<RunHistoryDialog::Entry> entries;
    if (!RunHistoryDialog::load(socket, &entries, error)) return out;
    for (const RunHistoryDialog::Entry &e : std::as_const(entries)) out.insert(e.path, {e.count, e.filetime});
    return out;
}

// The commands E0 has that its menus do not show: the run count, the last and most run, file list slots, more verbs for a
// result, columns, completing the search, and the windows.
void MainWindow::makeMissingCommands() {
    auto file = [this](const QString &name, std::function<void()> run) { return addCommand(QStringLiteral("File"), name, std::move(run)); };
    addCommand(QStringLiteral("Edit"), QStringLiteral("Find and Select..."), [this] { findAndSelect(); });
    file(QStringLiteral("Null"), [] {});
    file(QStringLiteral("Open New"), [this] { openSelected(); });
    file(QStringLiteral("Edit"), [this] { editSelected(); });
    file(QStringLiteral("Print To"), [this] { printSelected(); });
    file(QStringLiteral("Run As"), [this] { runSelectedAs(); });
    file(QStringLiteral("Increment Run Count"), [this] { changeRunCount(1); });
    file(QStringLiteral("Decrement Run Count"), [this] { changeRunCount(-1); });
    file(QStringLiteral("Open Last Run"), [this] { openRunResult(false); });
    file(QStringLiteral("Open Most Run"), [this] { openRunResult(true); });
    // Set File List Slot n: the nth file list opened lately, as the File Lists page lists them.
    for (int slot = 0; slot < 10; ++slot)
        file(QStringLiteral("Set File List Slot %1").arg(slot), [this, slot] {
            const QStringList recent = AppSettings().value(QStringLiteral("recentFileLists")).toStringList();
            if (slot < recent.size()) openFileList(recent[slot]);
            else setStatus(I18n::text("Not found: %1").arg(slot), true);
        });
    // Properties are read when a column or a search needs them, so there is nothing to pause or update.
    addCommand(QStringLiteral("Index"), QStringLiteral("Pause Property Indexing"), [this] { setStatus(I18n::text("Properties are read when they are needed: there is no index of them"), false); });
    addCommand(QStringLiteral("Index"), QStringLiteral("Update Indexed Properties"), [this] { setStatus(I18n::text("Properties are read when they are needed: there is no index of them"), false); });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Add Columns..."), [this] {
        SelectPropertyDialog dialog(Choices::propertyRows(), 0, this, true, true);
        if (dialog.exec() != QDialog::Accepted) return;
        QList<int> columns = shownColumns();
        for (int id : dialog.selectedRows()) if (const int column = WindowsProperties::choiceColumn(id); column >= 0 && !columns.contains(column)) columns << column;
        showColumns(columns, true);
    });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Organize Columns..."), [this] {
        bool accepted = false;
        const QList<int> chosen = Choices::pickColumns(this, shownColumns(), QStringLiteral("Organize Columns"), &accepted);
        if (accepted) showColumns(chosen, true);
    });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Focus Highest Run Count Result"), [this] { focusRunResult(true); });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Focus Last Run Result"), [this] { focusRunResult(false); });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Toggle File List Filename Column"), [this] {
        QList<int> columns = shownColumns();
        if (columns.contains(ResultModel::FileListFilename)) columns.removeAll(ResultModel::FileListFilename);
        else columns << ResultModel::FileListFilename;
        showColumns(columns, true);
    });
    addCommand(QStringLiteral("View/Sort By"), QStringLiteral("File List Name"), [this] { sortBy(ResultModel::FileListFilename); });
    // Completing what is typed from the searches made before.
    addCommand(QStringLiteral("Search Edit"), QStringLiteral("Auto Complete Search"), [this] {
        const QString text = m_search->text();
        if (text.isEmpty()) return;
        for (const QString &h : std::as_const(m_history))
            if (h.size() > text.size() && h.startsWith(text, Qt::CaseInsensitive)) {
                m_search->setText(h);
                m_search->setSelection(static_cast<int>(text.size()), static_cast<int>(h.size() - text.size()));
                return;
            }
    });
    addCommand(QStringLiteral("Search Edit"), QStringLiteral("Complete Word"), [this] {
        const QString text = m_search->text();
        const int space = static_cast<int>(text.lastIndexOf(QLatin1Char(' ')) + 1);
        const QString word = text.mid(space);
        if (word.isEmpty()) return;
        for (const QString &h : std::as_const(m_history))
            for (const QString &w : h.split(QLatin1Char(' '), Qt::SkipEmptyParts))
                if (w.size() > word.size() && w.startsWith(word, Qt::CaseInsensitive)) {
                    m_search->setText(text.left(space) + w);
                    m_search->setSelection(static_cast<int>(text.size()), static_cast<int>(w.size() - word.size()));
                    return;
                }
    });
    addCommand(QStringLiteral("Search Edit"), QStringLiteral("Paste literal space"), [this] { m_search->insert(QStringLiteral("&sp:")); });
    auto step = [this](int by) {
        QList<MainWindow *> windows;
        for (QWidget *w : QApplication::topLevelWidgets())
            if (auto *m = qobject_cast<MainWindow *>(w); m && m->isVisible()) windows << m;
        const qsizetype at = windows.indexOf(this);
        if (windows.size() < 2 || at < 0) return;
        MainWindow *to = windows[(at + by + windows.size()) % windows.size()];
        to->raise();
        to->activateWindow();
    };
    addCommand(QStringLiteral("Window"), QStringLiteral("Next Window"), [step] { step(1); });
    addCommand(QStringLiteral("Window"), QStringLiteral("Previous Window"), [step] { step(-1); });
}

// Edit > Find and Select: selects the results whose name (or full path, when the text has a slash) contains the text.
// Only the first 20000 results are looked at.
void MainWindow::findAndSelect() {
    bool ok = false;
    const QString text = QInputDialog::getText(this, QStringLiteral("Find and Select"), QStringLiteral("Select results containing:"), QLineEdit::Normal, QString(), &ok);
    if (!ok || text.isEmpty()) return;
    const bool wholePath = text.contains(QLatin1Char('/'));
    int rows = qMin(m_model->rowCount(), 20000);
    QItemSelection selection;
    int found = 0, tries = 0;
    // The rows found are known by number: no refresh meanwhile, and from the start when the list was replaced (#352).
    const bool finding = std::exchange(m_finding, true);
    const auto settled = qScopeGuard([&] { m_finding = finding; });
    quint64 list = m_model->list();
    for (int i = 0; i < rows; ++i) {
        bool ending = false;
        const ev::Row *r = m_model->waitForRow(i, &ending);
        if (ending) return;
        if (list != m_model->list()) {
            if (++tries == 3) return setStatus(I18n::text("The selected items could not be read, so nothing was done. Please try again."), true);
            list = m_model->list();
            rows = qMin(m_model->rowCount(), 20000);
            selection.clear();
            found = 0;
            i = -1;
            continue;
        }
        if (!r) continue;
        const QString name = wholePath ? ev::decodePath(r->path) : QString::fromUtf8(r->name());
        if (!name.contains(text, Qt::CaseInsensitive)) continue;
        selection.select(m_model->index(i, 0), m_model->index(i, ResultModel::ColumnCount - 1));
        ++found;
    }
    m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    setStatus(found ? I18n::text("Selected: %1").arg(found) : I18n::text("Nothing to select"), found == 0);
}

// File > Edit: the text editor the desktop has for plain text; on Windows what edits this kind of file.
void MainWindow::editSelected() {
#ifndef Q_OS_WIN
    QString launcher;
    QProcess query;
    query.start(QStringLiteral("xdg-mime"), {QStringLiteral("query"), QStringLiteral("default"), QStringLiteral("text/plain")});
    if (query.waitForFinished(2000)) launcher = QString::fromUtf8(query.readAllStandardOutput()).trimmed();
#endif
    int started = 0;
    const QList<ev::Row> rows = firstRows();
    if (!reachable(rows)) return;
    for (const ev::Row &row : rows) {
        if (started >= 10) break;
        const QString path = ev::decodePath(row.path);
        if (row.isDir()) continue;
#ifdef Q_OS_WIN
        const bool launched = Files::verb(QStringLiteral("edit"), path);
#else
        const bool launched = !launcher.isEmpty() && !QStandardPaths::findExecutable(QStringLiteral("gtk-launch")).isEmpty() &&
                              Files::start(QStringLiteral("gtk-launch"), {launcher, path});
#endif
        if (launched || QDesktopServices::openUrl(Files::url(path))) ++started;
    }
    if (!started) setStatus(I18n::text("Select a file first"), true);
}

// File > Print To: sends the selected files to the printer the system prints to by default.
void MainWindow::printSelected() {
#ifdef Q_OS_WIN
    const QString printer = Files::defaultPrinter();
    const auto print = [&printer](const QString &path) {
        // Few kinds of files have a program that is told which printer; the others print to this one anyway.
        return (!printer.isEmpty() && Files::verb(QStringLiteral("printto"), path, QLatin1Char('"') + printer + QLatin1Char('"'))) || Files::verb(QStringLiteral("print"), path);
    };
#else
    const auto print = [](const QString &path) { return Files::start(QStringLiteral("lpr"), {path}); };
    if (QStandardPaths::findExecutable(QStringLiteral("lpr")).isEmpty()) {
        setStatus(I18n::text("This needs %1, which is not installed").arg(QStringLiteral("lpr (CUPS)")), true);
        return;
    }
#endif
    int sent = 0;
    QString failed;
    const QList<ev::Row> rows = firstRows();
    if (!reachable(rows)) return;
    for (const ev::Row &row : rows) {
        if (sent >= 10) break;
        if (row.isDir()) continue;
        const QString path = ev::decodePath(row.path);
        if (print(path)) ++sent;
        else failed = QFileInfo(path).fileName();
    }
    if (!failed.isEmpty()) return setStatus(I18n::text("Could not start %1").arg(failed), true);
    setStatus(sent ? I18n::text("Sent to the printer: %1").arg(sent) : I18n::text("Select a file first"), sent == 0);
}

// File > Run As: runs a selected program as the administrator: through pkexec, after asking; on Windows, which asks itself.
void MainWindow::runSelectedAs() {
    QStringList programs;
    for (const ev::Row &row : firstRows()) {
        const QString path = ev::decodePath(row.path);
        if (!reachable({path})) return;
        if (!row.isDir() && QFileInfo(Files::Readable(path).path()).isExecutable() && programs.size() < 3) programs << path;
    }
    if (programs.isEmpty()) {
        setStatus(I18n::text("Select a program first"), true);
        return;
    }
#ifdef Q_OS_WIN
    for (const QString &p : programs)
        if (!Files::verb(QStringLiteral("runas"), p)) setStatus(I18n::text("Could not start %1").arg(QFileInfo(p).fileName()), true);
#else
    if (QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty()) {
        setStatus(I18n::text("This needs %1, which is not installed").arg(QStringLiteral("pkexec (polkit)")), true);
        return;
    }
    if (QMessageBox::question(this, I18n::name("&Open"), (I18n::text("Run as the administrator?") + QStringLiteral("\n\n%1")).arg(Files::shown(programs.join(QLatin1Char('\n'))))) != QMessageBox::Yes) return;
    for (const QString &p : programs) Files::start(QStringLiteral("pkexec"), {p});
#endif
}

// File > Increment Run Count and Decrement Run Count: one more or one less for each selected item.
void MainWindow::changeRunCount(int by) {
    QString error;
    const auto history = runHistoryOf(m_socketPath, &error);
    int changed = 0;
    for (const ev::Row &row : firstRows()) {
        if (changed >= 100) break;
        const quint32 now = history.value(row.path).first;
        const qint64 next = qMax<qint64>(0, static_cast<qint64>(now) + by);
        if (ev::Client::setRunCount(m_socketPath, row.path, static_cast<quint32>(next), &error)) ++changed;
    }
    m_model->refreshRuns();
    setStatus(changed ? I18n::text("Run count changed: %1").arg(changed) : (error.isEmpty() ? I18n::text("Select a file first") : error), changed == 0);
}

// File > Open Last Run and Open Most Run: the file run most recently, or most often.
void MainWindow::openRunResult(bool most) {
    QString error;
    const auto history = runHistoryOf(m_socketPath, &error);
    QByteArray best;
    quint64 bestKey = 0;
    for (auto it = history.cbegin(); it != history.cend(); ++it) {
        const quint64 key = most ? it.value().first : static_cast<quint64>(it.value().second);
        if (key > bestKey) {
            bestKey = key;
            best = it.key();
        }
    }
    if (best.isEmpty()) {
        setStatus(error.isEmpty() ? I18n::text("Nothing has been run yet") : error, true);
        return;
    }
    QDesktopServices::openUrl(Files::url(ev::decodePath(best)));
}

// Focus Highest Run Count Result and Focus Last Run Result: of the results, the one run most often or most lately.
void MainWindow::focusRunResult(bool most) {
    ev::Client client(m_socketPath);
    LongAction reading(this, I18n::text("Searching..."), 0);
    client.whileWaiting([&] { return reading.waiting(); });
    ev::Results found;
    QString error;
    const QString query = searchQuery();
    const QString asked = query.isEmpty() ? QStringLiteral("runcount:>=1") : query + QStringLiteral(" runcount:>=1");
    if (!client.search(asked, requestFlags() | ev::Descending | ev::Fresh, most ? ev::SortRunCount : ev::SortDateRun, 0, 0, 1, &found, &error) || found.rows.isEmpty()) {
        if (!reading.cancelled()) setStatus(error.isEmpty() ? I18n::text("Nothing has been run yet") : error, true);
        return;
    }
    if (jumpTo(QFileInfo(ev::decodePath(found.rows.first().path)).fileName()) < 0) setStatus(I18n::text("The selected items could not be read, so nothing was done. Please try again."), true);
    else activeView()->setFocus();
}

void MainWindow::makeListCommands() {
    struct Move {
        const char *name;
        int key;
        Qt::KeyboardModifiers mods;
    };
    const Move plainMoves[] = {{"Item Up", Qt::Key_Up, {}}, {"Item Down", Qt::Key_Down, {}}, {"Page Up", Qt::Key_PageUp, {}}, {"Page Down", Qt::Key_PageDown, {}},
                               {"Start of List", Qt::Key_Home, {}}, {"End of List", Qt::Key_End, {}}, {"Left Extend", Qt::Key_Left, Qt::ShiftModifier},
                               {"Right Extend", Qt::Key_Right, Qt::ShiftModifier}};
    for (const Move &m : plainMoves) {
        const QString name = QString::fromLatin1(m.name);
        const bool extend = name.endsWith(QLatin1String("Extend"));
        // The same move with Shift, and with Ctrl (the focus moves, the selection stays) and with both.
        auto make = [this, &m](const QString &title, Qt::KeyboardModifiers mods) {
            addCommand(QStringLiteral("Result List"), title, [this, key = m.key, mods] { moveInList(key, mods); });
        };
        make(name, m.mods);
        if (!extend) {
            make(name + QStringLiteral(" Extend"), Qt::ShiftModifier);
            QString focus = name;
            focus.remove(QStringLiteral("Item "));  // Everything says "Focus Down", not "Focus Item Down"
            make(QStringLiteral("Focus ") + focus, Qt::ControlModifier);
            make(QStringLiteral("Focus ") + focus + QStringLiteral(" Extend"), Qt::ControlModifier | Qt::ShiftModifier);
        }
    }
    addCommand(QStringLiteral("Result List"), QStringLiteral("Focus Left Extend"), [this] { moveInList(Qt::Key_Left, Qt::ControlModifier | Qt::ShiftModifier); });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Focus Right Extend"), [this] { moveInList(Qt::Key_Right, Qt::ControlModifier | Qt::ShiftModifier); });
    // The next item is the one below in the table and the one beside in the pictures.
    for (const bool forward : {true, false})
        for (const int how : {0, 1, 2, 3}) {
            const bool focus = how & 1, extend = how & 2;
            QString title = QString(focus ? "Focus " : "") + (forward ? "Next Item" : "Previous Item") + (extend ? " Extend" : "");
            addCommand(QStringLiteral("Result List"), title, [this, forward, focus, extend] {
                Qt::KeyboardModifiers mods;
                if (focus) mods |= Qt::ControlModifier;
                if (extend) mods |= Qt::ShiftModifier;
                const bool grid = activeView() != m_view;
                const int key = grid ? (forward ? Qt::Key_Right : Qt::Key_Left) : (forward ? Qt::Key_Down : Qt::Key_Up);
                moveInList(key, mods);
            });
        }
    // In the details the list scrolls sideways (a step, or a page with Ctrl); among the pictures the focus moves.
    auto sideways = [this](const QString &name, int steps, bool page) {
        addCommand(QStringLiteral("Result List"), name, [this, steps, page] {
            if (activeView() != m_view) {
                sendKey(activeView(), steps < 0 ? Qt::Key_Left : Qt::Key_Right, page ? Qt::ControlModifier : Qt::KeyboardModifiers());
                return;
            }
            QScrollBar *bar = m_view->horizontalScrollBar();
            bar->setValue(bar->value() + steps * (page ? bar->pageStep() : bar->singleStep()));
        });
    };
    sideways(QStringLiteral("Scroll Left or Thumbnail Left"), -1, false);
    sideways(QStringLiteral("Scroll Right or Thumbnail Right"), 1, false);
    sideways(QStringLiteral("Scroll Page Left or Thumbnail Focus Left"), -1, true);
    sideways(QStringLiteral("Scroll Page Right or Thumbnail Focus Right"), 1, true);
    auto scroll = [this](const QString &name, bool vertical, int steps, bool page) {
        addCommand(QStringLiteral("Result List"), name, [this, vertical, steps, page] {
            QScrollBar *bar = vertical ? activeView()->verticalScrollBar() : activeView()->horizontalScrollBar();
            bar->setValue(bar->value() + steps * (page ? bar->pageStep() : bar->singleStep()));
        });
    };
    scroll(QStringLiteral("Scroll Up"), true, -1, false);
    scroll(QStringLiteral("Scroll Down"), true, 1, false);
    scroll(QStringLiteral("Scroll Left"), false, -1, false);
    scroll(QStringLiteral("Scroll Right"), false, 1, false);
    scroll(QStringLiteral("Scroll Page Up"), true, -1, true);
    scroll(QStringLiteral("Scroll Page Down"), true, 1, true);
    scroll(QStringLiteral("Scroll Page Left"), false, -1, true);
    scroll(QStringLiteral("Scroll Page Right"), false, 1, true);
    // The focused row: pick it, add the range to it, or flip it.
    auto focused = [this]() { return activeView()->currentIndex().isValid() ? activeView()->currentIndex().row() : -1; };
    addCommand(QStringLiteral("Result List"), QStringLiteral("Select Focus"), [this, focused] {
        // Space is a letter of the name being typed once that has begun.
        if (!m_jump.isEmpty()) {
            typeToJump(QStringLiteral(" "), false);
            return;
        }
        if (focused() >= 0) selectOnly(focused());
    });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Select Focus Extend"), [this, focused] {
        if (focused() >= 0) extendSelectionTo(focused(), false);
    });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Toggle Focus Selection"), [this, focused] {
        const int row = focused();
        if (row < 0) return;
        m_view->selectionModel()->select(QItemSelection(m_model->index(row, 0), m_model->index(row, ResultModel::ColumnCount - 1)),
                                         QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
        m_anchor = m_model->index(row, 0);
    });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Toggle Focus Selection Extend"), [this, focused] {
        if (focused() >= 0) extendSelectionTo(focused(), true);
    });
    // Columns: move the focus along the row, put a removed column back, fit them all to the window.
    for (const int by : {1, -1})
        addCommand(QStringLiteral("Result List"), by > 0 ? QStringLiteral("Focus Next Column") : QStringLiteral("Focus Previous Column"), [this, by] {
            const QModelIndex now = m_view->currentIndex();
            if (!now.isValid() || activeView() != m_view) return;
            const QList<int> shown = visibleColumns();
            if (shown.isEmpty()) return;
            const int at = static_cast<int>(shown.indexOf(now.column()));
            const int to = shown[qBound(0, (at < 0 ? 0 : at) + by, static_cast<int>(shown.size()) - 1)];
            m_view->selectionModel()->setCurrentIndex(m_model->index(now.row(), to), QItemSelectionModel::NoUpdate);
        });
    addCommand(QStringLiteral("Result List"), QStringLiteral("Restore Most Recently Remove Column"), [this] {
        if (m_lastRemovedColumn < 0 || m_options.columns.contains(m_lastRemovedColumn)) return;
        QList<int> columns = shownColumns(); columns.append(m_lastRemovedColumn);
        showColumns(columns, true);
        m_lastRemovedColumn = -1;
    });
    QAction *fitWindow = addCommand(QStringLiteral("Result List"), QStringLiteral("Size All Columns to Fit Window"), [this] {
        const QList<int> shown = visibleColumns();
        int total = 0;
        for (int c : shown) total += m_view->columnWidth(c);
        if (shown.isEmpty() || total <= 0) return;
        const int room = m_view->viewport()->width();
        for (int c : shown) m_view->setColumnWidth(c, qMax(24, m_view->columnWidth(c) * room / total));
    });
    fitWindow->setShortcut(QKeySequence(QKeyCombination(Qt::ControlModifier | Qt::ShiftModifier | Qt::KeypadModifier, Qt::Key_Plus)));
}

// Copies the selection as text: 1 the folder, 2 the folder in quotes, 3 the full path in quotes, 4 with forward slashes, 5 as CSV.
void MainWindow::copySelectedAs(int kind) {
    QStringList lines;
    if (kind == 5) {
        for (int row : rowsToRead()) {
            QStringList cells;
            for (int c : visibleColumns()) cells << QLatin1Char('"') + columnText(row, c).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
            lines << cells.join(QLatin1Char(','));
        }
    } else {
        const QList<ev::Row> rows = actionRows();
        for (const ev::Row &row : rows) {
            QString text = ResultModel::displayPath(ev::decodePath(kind == 1 || kind == 2 ? row.parent() : row.path));
            if (kind == 4) text.replace(QLatin1Char('\\'), QLatin1Char('/'));
            lines << (kind == 2 || kind == 3 ? QLatin1Char('"') + text + QLatin1Char('"') : text);
        }
    }
    if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

// Searches inside the selected folder (or, with `path`, the folder an item is in), here, in a new tab or in a new window.
void MainWindow::searchFromResult(bool path, int where, bool explore) {
    const QList<ev::Row> rows = firstRows(1);
    if (rows.isEmpty()) return;
    QString folder = ev::decodePath(path || !rows.first().isDir() ? rows.first().parent() : rows.first().path);
    // A pattern is held against the whole path: `**` is everything in the folder, `*` what is directly in it.
    const bool odd = Files::isOdd(folder);
    folder = ResultModel::displayFolder(Files::searched(folder));
    // Search: everything inside the folder. Explore: what is directly in it.
    const QString query = odd       ? QLatin1Char('"') + folder + (explore ? QStringLiteral("*\" ") : QStringLiteral("**\" "))
                          : explore ? QStringLiteral("parent:\"%1\" ").arg(folder.size() > 1 ? folder.chopped(1) : folder)
                                    : QLatin1Char('"') + folder + QStringLiteral("\" ");
    if (where == 2) {
        MainWindow *window = createWindow();
        window->setQuery(query);
        window->runSearch();
        window->rememberSearch();
        return;
    }
    if (where == 1) newTab();
    noteSearch();
    setQuery(query);
    runSearch();
    rememberSearch();
}

// F4 and Shift+F4: the next or previous selected result after the current one, round the end.
void MainWindow::focusSelected(int by) {
    const int total = m_model->rowCount();
    if (total == 0) return;
    const int here = activeView()->currentIndex().isValid() ? activeView()->currentIndex().row() : -1;
    QSet<int> chosen;
    for (const auto &range : selectedRanges())
        for (quint32 r = range.first; r <= range.second && chosen.size() < 100000; ++r) chosen.insert(static_cast<int>(r));
    for (int n = 1; n <= total; ++n) {
        const int row = ((here + by * n) % total + total) % total;
        if (chosen.contains(row)) {
            // The focus only: the others stay selected, to go on to.
            const bool was = std::exchange(m_focusOnly, true);
            m_view->selectionModel()->setCurrentIndex(m_model->index(row, 0), QItemSelectionModel::NoUpdate);
            m_focusOnly = was;
            activeView()->scrollTo(m_model->index(row, 0));
            return;
        }
    }
}

// Opens the bookmark after (or before) the one opened last, in the order of the Bookmarks menu.
void MainWindow::stepBookmark(int by) {
    const QList<Bookmark> all = loadBookmarks();
    if (all.isEmpty()) return;
    for (int n = 0; n < all.size(); ++n) {
        m_bookmarkCursor = ((m_bookmarkCursor + by) % all.size() + all.size()) % all.size();
        if (all[m_bookmarkCursor].kind == 0) { openBookmark(all[m_bookmarkCursor]); break; }
    }
}

void MainWindow::copyProperty(int column) {
    QStringList lines;
    for (int row : rowsToRead()) lines << (column < 0 ? [&] {
        QStringList cells;
        for (int c : visibleColumns()) cells << columnText(row, c);
        return cells.join(QLatin1Char('\t'));
    }() : columnText(row, column));
    if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

// File > Copy Property: the properties that are columns now, then all of them as tab separated values.
void MainWindow::rebuildCopyProperty() {
    m_copyPropertyMenu->clear();
    for (int c : visibleColumns()) {
        const QString title = m_model->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString();
        m_copyPropertyMenu->addAction(QString(title).replace(QLatin1Char('&'), QStringLiteral("&&")), this, [this, c] { copyProperty(c); });
    }
    m_copyPropertyMenu->addSeparator();
    m_copyPropertyMenu->addAction(I18n::text("Copy as &TSV"), this, [this] { copyProperty(-1); });
    m_copyPropertyMenu->setEnabled(hasSelection());
}

void MainWindow::searchInSelectedFolder() {
    const QList<ev::Row> rows = firstRows(1);
    if (rows.isEmpty() || !rows.first().isDir()) return;
    const QString path = ResultModel::displayFolder(ev::decodePath(rows.first().path));
    noteSearch();
    setQuery(QLatin1Char('"') + path + QStringLiteral("\" "));
    runSearch();
    rememberSearch();
}

void MainWindow::setRunCountDialog() {
    // Taken first: something else can be selected when the dialog closes.
    const QList<ev::Row> rows = actionRows(10000);
    if (rows.isEmpty()) return;
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Set Run Count"));
    auto *form = new QFormLayout(&dialog);
    auto *count = new QSpinBox;
    count->setRange(0, 1000000);
    form->addRow(QStringLiteral("&Run count:"), count);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    setRunCount(static_cast<quint32>(count->value()), rows);
}

bool MainWindow::setRunCount(quint32 count, const QList<ev::Row> &rows) {
    QString error;
    int done = 0;
    for (const ev::Row &row : rows) {
        if (!ev::Client::setRunCount(m_socketPath, row.path, count, &error)) {
            setStatus(error, true);
            return false;
        }
        ++done;
    }
    setStatus(I18n::text("Run count changed: %1").arg(done), false);
    refreshKeepingSelection();
    return done > 0;
}

// A link next to each selected item, "name - Shortcut", as Everything makes a shortcut beside the file.
int MainWindow::createShortcuts() {
    int made = 0;
    QStringList failed;
    const QStringList targets = actionPaths(100000);
    LongAction progress(this, I18n::text("Creating shortcuts..."), targets.size());
    for (const QString &target : targets) {
        if (!progress.next()) break;
        const QFileInfo info(target);
        // On Windows a shell shortcut, which Windows knows by its .lnk, named as Everything and Explorer name it; elsewhere
        // a symbolic link.
        const QString kind = WindowsStandalone::enabled ? QStringLiteral(".lnk") : QString();
        QString link = info.absolutePath() + QLatin1Char('/') + info.fileName() + QStringLiteral(" - Shortcut") + kind;
        for (int n = 2; Files::exists(link) || QFile::symLinkTarget(link).size(); ++n)
            link = info.absolutePath() + QLatin1Char('/') + info.fileName() + QStringLiteral(" - Shortcut (%1)").arg(n) + kind;
        if (Files::link(target, link)) ++made;
        else failed << info.fileName();
    }
    setStatus(failed.isEmpty() ? I18n::text("Shortcuts created: %1").arg(made) : I18n::text("Could not create %1").arg(Behavior::few(failed)), !failed.isEmpty());
    return made;
}

// File > Read Extended Information: the service keeps every property of every entry, so this asks it to look again.
void MainWindow::readExtendedInformation() {
    const int n = static_cast<int>(selectedRows().size());
    refreshKeepingSelection();
    setStatus(I18n::text("Information read: %1").arg(n), false);
}

void MainWindow::fileListChanged(bool ok, const QString &error, const QString &path) {
    if (!ok) {
        setStatus(error, true);
        return;
    }
    m_fileListPath = path;
    m_model->setFileListName(path);
    m_closeFileList->setEnabled(!path.isEmpty());
    if (!path.isEmpty()) {
        AppSettings settings;
        QStringList recent = settings.value(QStringLiteral("recentFileLists")).toStringList();
        recent.removeAll(path);
        recent.prepend(path);
        while (recent.size() > 10) recent.removeLast();
        settings.setValue(QStringLiteral("recentFileLists"), recent);
        rebuildRecentFileLists();
    }
    updateWindowTitle();
    runSearch();
}

void MainWindow::rebuildBookmarkMenu() {
    m_bookmarkMenu->clear();
    m_bookmarkMenu->addAction(m_addBookmarkAction);
    m_bookmarkMenu->addAction(m_findBookmarkAction);
    m_bookmarkMenu->addAction(m_organizeBookmarksAction);
    const QList<Bookmark> bookmarks = loadBookmarks();
    refreshBookmarkTree(bookmarks);
    if (!bookmarks.isEmpty()) m_bookmarkMenu->addSeparator();
    QHash<QString, QMenu *> folders;
    for (const Bookmark &b : bookmarks) {
        // Folders are submenus, made the first time a bookmark needs them.
        QMenu *into = m_bookmarkMenu;
        QString path;
        for (const QString &part : b.folder.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            path += part + QLatin1Char('/');
            QMenu *sub = folders.value(path);
            if (!sub) {
                sub = into->addMenu(part);
                folders.insert(path, sub);
            }
            into = sub;
        }
        if (b.kind == 1) {
            const QString key = path + b.name + QLatin1Char('/');
            if (!folders.contains(key)) folders.insert(key, into->addMenu(b.name));
            continue;
        }
        if (b.kind == 2 || Behavior::hasModifier(b.state.query, QStringLiteral("menu-separator"))) { into->addSeparator(); continue; }
        QAction *a = into->addAction(b.name);
        a->setToolTip(Tooltips::plain(b.state.query));
        if (!b.icon.isEmpty()) {
            const QIcon icon = QIcon::fromTheme(b.icon);
            a->setIcon(icon.isNull() ? QIcon(b.icon) : icon);
        }
        if (!b.key.isEmpty()) a->setShortcut(QKeySequence::fromString(b.key, QKeySequence::PortableText));
        connect(a, &QAction::triggered, this, [this, b] { openBookmark(b); });
    }
}

// Puts what a bookmark saved in the window. A setting it does not save is left as the window has it.
void MainWindow::openBookmark(const Bookmark &bookmark) {
    if (bookmark.kind != 0) return;
    if (m_pendingIndexBookmark) { setStatus(I18n::text("Connecting to the ETP server..."), true); return; }
    if (bookmark.etp) {
        if (bookmark.linkType != 3) {
            QMessageBox::information(this, I18n::name("&Bookmarks"), I18n::text("This bookmark uses drive or network-share links. Choose FTP in its Link type to use it here."));
            return;
        }
        const QUrl server(bookmark.etpHost.contains(QStringLiteral("://")) ? bookmark.etpHost : QStringLiteral("ftp://") + bookmark.etpHost);
        if (!server.isValid() || server.scheme() != QLatin1String("ftp") || server.host().isEmpty() || !server.userInfo().isEmpty() || (!server.path().isEmpty() && server.path() != QLatin1String("/")) || server.hasQuery() || server.hasFragment() || server.port(21) < 1) {
            QMessageBox::warning(this, I18n::name("&Bookmarks"), I18n::text("Not an ETP server: %1").arg(bookmark.etpHost));
            return;
        }
        const auto current = m_model->remoteSettings();
        if (m_model->isRemote() && current.host.compare(server.host(), Qt::CaseInsensitive) == 0 && current.port == server.port(21)) {
            Bookmark apply = bookmark; apply.etp = false; openBookmark(apply); return;
        }
        if (!m_connectEtpAction->isEnabled()) return;
        m_pendingIndexBookmark = bookmark; connectEtpDialog(); return;
    }
    if (m_model->isRemote() && (bookmark.fileListLocal || !bookmark.fileList.isEmpty())) {
        m_pendingIndexBookmark = bookmark; m_model->disconnectEtp(); return;
    }
    saveTabState();
    TabState t = m_states[m_currentTab];
    if (bookmark.legacy) {
        // Saved before bookmarks chose what to keep: all of it, the filter by number.
        t = bookmark.state;
    } else {
        if (!bookmark.state.query.isEmpty()) t.query = bookmark.state.query;
        const int m[9] = {bookmark.modes[0], bookmark.modes[1], bookmark.modes[2], bookmark.modes[3], bookmark.modes[4], bookmark.modes[5], bookmark.modes[6], bookmark.modes[7], bookmark.modes[8]};
        if (m[0] >= 0) t.matchCase = m[0] == 1;
        if (m[1] >= 0) t.wholeWord = m[1] == 1;
        if (m[2] >= 0) t.matchPath = m[2] == 1;
        if (m[3] >= 0) t.regex = m[3] == 1;
        for (int i = 0; i < 5; ++i) {
            if (m[4 + i] < 0) continue;
            if (m[4 + i] == 1) t.matchOptions |= 1 << i;
            else t.matchOptions &= ~(1 << i);
        }
        if (!bookmark.filterName.isEmpty())
            for (int i = 0; i < m_filter->count(); ++i)
                if (m_filter->itemText(i).compare(bookmark.filterName, Qt::CaseInsensitive) == 0) t.filter = i;
        if (bookmark.sortColumn >= 0) {
            t.sortColumn = bookmark.sortColumn;
            t.sortOrder = bookmark.sortOrder;
        }
    }
    m_states[m_currentTab] = t;
    loadTabState(m_currentTab);
    if (!bookmark.legacy) {
        if (!bookmark.columns.isEmpty()) showColumns(bookmark.columns);
        if (bookmark.view >= 0) setThumbnailSize(bookmark.view);
        // A file list does its own search when it has loaded.
        if (!bookmark.fileList.isEmpty()) {
            openFileList(bookmark.fileList);
            return;
        }
        if (bookmark.fileListLocal && !m_fileListPath.isEmpty()) {
            openFileList(QString());
            return;
        }
    }
    runSearch();
}

// Shows these columns, in this order, and no others (the name always stays).
void MainWindow::showColumns(const QList<int> &columns, bool keep) {
    QHeaderView *header = m_view->horizontalHeader();
    const QList<int> previous = shownColumns();
    QList<int> ordered = columns;
    if (!ordered.contains(ResultModel::Name)) ordered.prepend(ResultModel::Name);
    for (int c = 0; c < ResultModel::ColumnCount; ++c) header->setSectionHidden(c, c != ResultModel::Name && !ordered.contains(c));
    int position = 0;
    m_showingColumns = true;
    for (int c : ordered) {
        if (c < 0 || c >= ResultModel::ColumnCount) continue;
        header->setSectionHidden(c, false);
        header->moveSection(header->visualIndex(c), position++);
    }
    m_showingColumns = false;
    if (keep) {
        m_options.columns = shownColumns();
        for (int c : previous) if (c != ResultModel::Name && !m_options.columns.contains(c)) {
            m_recentColumns.removeAll(c); m_recentColumns.prepend(c); m_lastRemovedColumn = c;
        }
        QStringList recent;
        for (int c : m_recentColumns) recent << QString::number(c);
        keepColumns(m_options.columns);
        AppSettings().setValue(QStringLiteral("recentColumns"), recent);
        if (updateWantProps() && !m_states.isEmpty()) refreshKeepingSelection();
    }
}

void MainWindow::keepColumns(const QList<int> &columns) {
    m_options.columns = columns;
    QStringList values;
    for (int c : columns) values << QString::number(c);
    AppSettings().setValue(QStringLiteral("columns"), values);
}

// While a filter is in use it may add columns, set the sort and set the view; they go back when another is chosen.
void MainWindow::applyFilterSettings(int index) {
    if (m_filterTemp.active) {
        const FilterTemp t = m_filterTemp;
        m_filterTemp = FilterTemp();
        if (t.columns) showColumns(t.savedColumns, false);
        if (t.sort) {
            m_sortColumn = t.savedSortColumn;
            m_sortOrder = static_cast<Qt::SortOrder>(t.savedSortOrder);
            m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
        }
        if (t.view) {
            Options o = m_options;
            o.thumbnailSize = t.savedThumbnailSize;
            applyOptions(o);
        }
    }
    if (index < 0 || index >= m_options.filters.size()) return;
    const Filter &f = m_options.filters[index];
    FilterTemp t;
    if (!f.columns.isEmpty()) {
        t.columns = true;
        t.savedColumns = shownColumns();
        QList<int> merged = t.savedColumns;
        for (int c : f.columns)
            if (!merged.contains(c)) merged.append(c);
        m_filterTemp.extraColumns = f.columns;
        showColumns(merged, false);
    }
    if (f.sortColumn >= 0) {
        t.sort = true;
        t.savedSortColumn = m_sortColumn;
        t.savedSortOrder = m_sortOrder;
        m_sortColumn = f.sortColumn;
        m_sortOrder = static_cast<Qt::SortOrder>(f.sortOrder);
        m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    }
    if (f.view >= 0) {
        const int size = f.view == 0 ? 0 : qBound(static_cast<int>(Options::MinThumbnail), f.view, static_cast<int>(Options::MaxThumbnail));
        if (size != m_options.thumbnailSize) {
            t.view = true;
            t.savedThumbnailSize = m_options.thumbnailSize;
            Options o = m_options;
            o.thumbnailSize = size;
            applyOptions(o);
        }
    }
    t.active = t.columns || t.sort || t.view;
    t.extraColumns = m_filterTemp.extraColumns;
    m_filterTemp = t;
}

// The columns the window shows now, in the order they are in.
QList<int> MainWindow::shownColumns() const {
    const QHeaderView *header = m_view->horizontalHeader();
    QList<int> out;
    for (int v = 0; v < header->count(); ++v) {
        const int c = header->logicalIndex(v);
        if (!header->isSectionHidden(c)) out.append(c);
    }
    return out;
}

// A bookmark of what is searched for, for the New Bookmark dialog to start from. As in Everything it has the name of the
// search, and leaves the filter, the columns and the view as they are when it is opened.
Bookmark MainWindow::currentBookmark() {
    saveTabState();
    const TabState &t = m_states[m_currentTab];
    Bookmark b;
    // In a name / and a backslash stand for folders of bookmarks.
    b.name = QString(t.query).replace(QLatin1Char('/'), QLatin1Char(' ')).replace(QLatin1Char('\\'), QLatin1Char(' ')).simplified();
    if (b.name.isEmpty()) b.name = QStringLiteral("New Bookmark");
    b.state.query = t.query;
    b.fileList = m_fileListPath;
    return b;
}

void MainWindow::addBookmark() {
    QStringList filters;
    for (int i = 0; i < m_filter->count(); ++i) filters << m_filter->itemText(i);
    BookmarkEditor editor(currentBookmark(), filters, shownColumns(), this);
    if (editor.exec() != QDialog::Accepted) return;
    const Bookmark b = editor.bookmark();
    if (b.name.isEmpty()) return;
    QList<Bookmark> bookmarks = loadBookmarks();
    bookmarks.append(b);
    saveBookmarks(bookmarks);
    rebuildBookmarkMenu();
}

// The quick way: all of the window's search options, the filter and the sort are kept, as before the dialog had choices.
void MainWindow::addBookmarkNamed(const QString &name) {
    saveTabState();
    QList<Bookmark> bookmarks = loadBookmarks();
    Bookmark b;
    b.state = m_states[m_currentTab];
    splitBookmarkPath(name, &b.folder, &b.name);
    if (b.name.isEmpty()) return;
    const TabState &t = b.state;
    const bool all[] = {t.matchCase, t.wholeWord, t.matchPath, t.regex, bool(t.matchOptions & 1), bool(t.matchOptions & 2), bool(t.matchOptions & 4),
                        bool(t.matchOptions & 8), bool(t.matchOptions & 16)};
    for (int i = 0; i < 9; ++i) b.modes[i] = all[i] ? 1 : 0;
    b.filterName = t.filter >= 0 && t.filter < m_filter->count() ? m_filter->itemText(t.filter) : QString();
    b.sortColumn = t.sortColumn;
    b.sortOrder = t.sortOrder;
    bookmarks.append(b);
    saveBookmarks(bookmarks);
    rebuildBookmarkMenu();  // the menu and the sidebar
}

void MainWindow::findBookmark() {
    const QList<Bookmark> bookmarks = loadBookmarks();
    QList<NamedSearch> all;
    for (int i = 0; i < bookmarks.size(); ++i) {
        const Bookmark &b = bookmarks[i];
        if (b.kind == 0) all.append({b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name, b.state.query, b.macro, b.key, i, b.folder});
    }
    const int chosen = pickSearch(I18n::name("Find Bookmark..."), QStringLiteral("Bookmarks"), all, [](QLineEdit *edit) {
        Tooltips::set(edit, QStringLiteral("Find a bookmark by its name or search text."), QStringLiteral("findBookmark/search"), 1090);
    }, true);
    if (chosen >= 0) openBookmark(bookmarks[chosen]);
}

void MainWindow::organizeBookmarks() {
    auto *dialog = new BookmarksDialog(loadBookmarks(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setRowOpener([this](const Bookmark &bookmark, int mode) {
        if (mode == 3) { setQuery(query().isEmpty() ? bookmark.state.query : query() + QLatin1Char(' ') + bookmark.state.query); runSearch(); }
        else if (mode == 2) { auto *window = new MainWindow(m_socketPath); window->setAttribute(Qt::WA_DeleteOnClose); window->show(); window->openBookmark(bookmark); }
        else { if (mode == 1) newTab(); openBookmark(bookmark); }
    });
    dialog->setOpener([this](const QList<Bookmark> &bookmarks) {
        auto open = [this, bookmarks] { for (const Bookmark &b : bookmarks) { newTab(); openBookmark(b); } };
        if (m_model->isRemote()) {
            connect(m_model, &ResultModel::remoteChanged, this, [open](bool ok, const QString &, const QString &) { if (ok) open(); }, Qt::SingleShotConnection);
            m_model->disconnectEtp();
        } else open();
    });
    dialog->setEditor([this, dialog](Bookmark *b) {
        QStringList filters;
        for (int i = 0; i < m_filter->count(); ++i) filters << m_filter->itemText(i);
        BookmarkEditor editor(*b, filters, shownColumns(), dialog);
        editor.setWindowTitle(b->name.isEmpty() ? QStringLiteral("New Bookmark") : QStringLiteral("Edit Bookmark"));
        if (editor.exec() != QDialog::Accepted) return false;
        *b = editor.bookmark();
        return !b->name.isEmpty();
    });
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        saveBookmarks(dialog->bookmarks());
        rebuildBookmarkMenu();
    });
    dialog->open();
}

// What the Home options say a new tab starts with: matching rules (those that are not "same as before") and a filter.
void MainWindow::applyHome(TabState &t) const {
    auto rule = [this](int i, bool &flag) {
        if (m_options.homeRules.value(i) != 0) flag = m_options.homeRules[i] == 1;
    };
    rule(0, t.matchCase);
    rule(1, t.wholeWord);
    rule(2, t.matchPath);
    rule(3, t.regex);
    for (int i = 0; i < 5; ++i) {
        if (m_options.homeRules.value(4 + i) == 0) continue;
        if (m_options.homeRules[4 + i] == 1) t.matchOptions |= 1 << i;
        else t.matchOptions &= ~(1 << i);
    }
    if (!m_options.homeFilterLast) {
        t.filter = 0;
        if (!m_options.homeFilter.isEmpty())
            for (int i = 0; i < m_filter->count(); ++i)
                if (m_filter->itemText(i) == m_options.homeFilter) t.filter = i;
    }
    if (!m_options.homeSortLast) {
        t.sortColumn = m_options.sortColumn;
        t.sortOrder = m_options.sortOrder;
    }
}

void MainWindow::newTab() {
    saveTabState();
    // A new tab starts with the options and order of the one it was made from, and nothing to search for.
    TabState t = m_states[m_currentTab];
    t.findDuplicates.clear();
    t.folders.clear();
    if (!m_options.homeSearchLast) t.query = m_options.homeSearch;
    applyHome(t);
    m_switching = true;
    const int index = m_options.tabsInsertAfterCurrent ? m_currentTab + 1 : static_cast<int>(m_states.size());
    m_states.insert(index, t);
    m_tabs->insertTab(index, QString());
    m_tabs->setCurrentIndex(index);
    m_currentTab = index;
    m_switching = false;
    loadTabState(index);
    updateTabBarVisible();
    runSearch();
    m_search->setFocus();
}

void MainWindow::loadClosedTabs() {
    AppSettings settings;
    settings.sync();
    m_closedTabs = readTabs(settings, QStringLiteral("closedTabs"), m_filter->count()).mid(0, 10);
}

void MainWindow::saveClosedTabs() {
    AppSettings settings;
    settings.beginWriteArray(QStringLiteral("closedTabs"), static_cast<int>(m_closedTabs.size()));
    for (int i = 0; i < m_closedTabs.size(); ++i) {
        settings.setArrayIndex(i);
        writeTab(settings, m_closedTabs[i]);
    }
    settings.endArray();
    settings.sync();
}

void MainWindow::rememberClosedTab(const TabState &t) {
    loadClosedTabs();
    m_closedTabs.removeIf([&](const TabState &o) { return o.query == t.query && o.filter == t.filter; });
    m_closedTabs.prepend(t);
    while (m_closedTabs.size() > 10) m_closedTabs.removeLast();
    saveClosedTabs();
}

void MainWindow::updateHistoryActions() {
    if (!m_backAction) return;
    m_backAction->setEnabled(m_navAt > 0 || m_search->text().trimmed() != m_nav.value(m_navAt));
    m_forwardAction->setEnabled(m_navAt >= 0 && m_navAt < m_nav.size() - 1);
}
