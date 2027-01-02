#pragma once

#include <QElapsedTimer>
#include <QDeadlineTimer>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <functional>
#include <memory>
#include <QItemSelection>
#include <QTimer>

#include <QFont>
#include <QVector>

#include "appsettings.h"
#include "importer.h"
#include "commandline.h"
#include "resultcolors.h"
#include <QDateTime>
#include <optional>

#include "behavior.h"
#include "protocol.h"
#include "resultmodel.h"
#include "slowreads.h"
#include "resultsexport.h"

class OptionsDialog;
namespace ViewTerms { struct Terms; }
class AppSettings;
class QAction;
class QComboBox;
class QDockWidget;
class QSystemTrayIcon;
class QHBoxLayout;
class QListWidget;
class QTreeView;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QMenu;
class QStringListModel;
class QCompleter;
class QLineEdit;
class PreviewPane;
class QSplitter;
class TitleMenuBar;
class ResizeGrips;
enum class DropZone;
class QTabBar;
class QTableView;
class QProgressBar;
class QListView;
class QAbstractItemView;
class QAbstractItemDelegate;
class RenameField;
class QToolButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &socketPath, QWidget *parent = nullptr, bool secondary = false);

    void setQuery(const QString &text);
    // Puts a launch's request into the window: its search and options in a tab (a new one if it asks).
    // Returns false, and says why in `error`, when part of it names something we do not have.
    // Shows a mistake in the status bar.
    // A notice in the status line; red when it reports a problem (the default), plain when it is only information.
    void showMessage(const QString &text, bool problem = true) { setStatus(text, problem); }
    // Says so when changed settings cannot be written to their file.
    void checkSettingsFile();
    bool applyCommandLine(const CommandLine &request, QString *error = nullptr);
    // A request handed to the running program by a later launch: -new-window opens a window for it, -toggle-window
    // hides this one when it is in front, anything else is applied here and the window is brought up.
    void takeRequest(const CommandLine &request);
    void bringToFront(const QString &token);
    // The sort keys after the first (-secondary-sort, -tertiary-sort, Advanced Sort): column and descending.
    QList<QPair<int, bool>> thenSort() const { return m_thenSort; }
    void headerClicked(int column, bool second);  // `second`: it orders what is equal by the first column
    // The window and view switches of a launch (see CommandLine::actions). Unknown ones are ignored.
    void applyActions(const QStringList &actions);
    // Brings what Importer::plan found over: the settings and keys into the options, filters merged by name, bookmarks
    // and search history added, run history sent to the service, tabs added. Returns a line saying what was done.
    QString applyImport(const Importer::Plan &plan, bool settings, bool keys, bool filters, bool bookmarks, bool history, bool runs, bool tabs);
    void importEverything();
    // Result omissions. Turned on and off for this window (Index menu); the list lives in the settings, and the
    // temporary one only as long as the window.
    bool omitting() const { return m_omit; }
    bool omittingTemporarily() const { return m_tempOmit; }
    void setOmitting(bool on);
    void setOmittingTemporarily(bool on);
    // Adds the entry of each selected row (the path, or its extension) to the omissions.
    void omitSelected(bool extension, bool temporary);
    void organizeOmissions();
    // Asks first, then empties the list, or moves what it can of it to the index's exclude list.
    void clearOmissions();
    void moveOmissionsToExcludes();
    void addOmitFilter();
    // Those added since the program was started, the newest first.
    QList<Omission> recentOmissions() const;
    void removeOmissions(const QList<Omission> &gone);
    void clearTemporaryOmissions();
    QList<Omission> temporaryOmissions() const { return m_tempOmissions; }
    // The search that is sent: the box and filter, minus the omission switches typed in it, plus the omission terms.
    QString searchQuery() const;
    QString expandMacros(const QString &text) const;
    // The columns shown, in order, and showing exactly these.
    QList<int> shownColumns() const;
    void showColumns(const QList<int> &columns, bool keep = true);
    void keepColumns(const QList<int> &columns);  // as the user's choice
    struct FilterTemp {
        bool active = false, columns = false, sort = false, view = false;
        QList<int> savedColumns, extraColumns;
        int savedSortColumn = 0, savedSortOrder = 0, savedThumbnailSize = 0;
    };
    FilterTemp m_filterTemp;
    void applyFilterSettings(int index);
    // A bookmark of the window as it is now (what the New Bookmark dialog starts from).
    Bookmark currentBookmark();
    // A search that has run for more than a second is not replaced without asking: "Cancel current query?" with
    // OK (stop it) and Wait (the new one runs after it). Set to answer in tests; true cancels. The argument is
    // whether the search is sorting.
    void setCancelAsker(std::function<bool(bool)> asker) { m_cancelAsker = std::move(asker); }
    // Runs the backend as administrator with these arguments (-create-usn-journal); the window test puts its own here.
    void setElevatedRunner(std::function<bool(const QStringList &, QString *)> run) { m_elevated = std::move(run); }
    bool confirmCancelQuery();
    // Asks before more items are opened than the options allow without a question.
    bool confirmOpenMany(qsizetype count);
    // Stops the search that is under way, without asking (Escape, Ctrl+Break, a double click on the progress bar).
    void cancelQuery();
    QProgressBar *progressBar() const { return m_progress; }
    QString query() const;
    int sortColumn() const { return m_sortColumn; }
    // Selects one row, all of it, and makes it current.
    void selectOnly(int row);
    // Whether what was selected or current before a search is still looked for in the rows that come.
    bool searchWaits() const { return m_debounce.isActive(); }  // what was typed is not searched yet
    bool looksForSelected() const { return m_hasPicked || !m_soughtCurrent.path.isEmpty(); }
    // How many rows are selected.
    QString statusText() const;
    // Whether the status line shows its text as a problem (red).
    bool statusIsProblem() const;
    // What an action came to. A problem stays for some seconds, also when the list is read again meanwhile.
    void sayDone(const QString &text, bool problem);
    int selectedCount() const { return static_cast<int>(selectedRows().size()); }
    // Starts the search. When it finishes, the model's searchFinished is emitted.
    void runSearch();
    // `keep`: what the service holds as selected is selected in the new list too, whatever the options say.
    void runSearch(bool keep);

    ResultModel *model() { return m_model; }
    QTableView *view() { return m_view; }
    QListView *grid() { return m_grid; }
    int gridLayouts() const;
    // Drags started from the thumbnail grid, and whether they are only counted (for tests).
    int gridDrags() const;
    void setGridDryDrags(bool dry);
    // The width the window needs to show its visible columns whole, without the room after the last one.
    int columnsFitWidth() const;
    // The list was scrolled in the last half second.
    // Not a good moment to search again: the list is being scrolled, or the Find bar is reading through it.
    bool scrollingNow() const { return m_finding || (m_lastScroll.isValid() && m_lastScroll.elapsed() < 600); }
    // What the periodic refresh does when the index has changed. Public so it can be tested.
    void refreshKeepingSelection();

    // Tabs. There is always at least one; closing the last one clears it.
    PreviewPane *preview() { return m_preview; }
    int tabCount() const { return m_states.size(); }
    int currentTab() const { return m_currentTab; }
    QString tabText(int index) const;
    void newTab();
    void duplicateTab(int index);
    // Adds the search in the box to the history that suggests searches.
    void rememberSearch(bool count = true);
    QStringList history() const { return m_history; }
    // Back, forward and home through the searches that were entered (Alt+Left, Alt+Right, Alt+Home).
    void searchBack();
    void searchForward();
    void searchHome();
    void applyHomeView();
    // The searches entered in this window, oldest first, and where in them the box is.
    QStringList navigation() const { return m_nav; }
    int navigationAt() const { return m_navAt; }
    // Drops the suggestions list below the search box: all of it, or what matches what is typed.
    void showSearchHistory(bool all);
    void findSearchHistory();
    void organizeSearchHistory();
    SearchStats searchStats() const { return m_searchStats; }
    QMenu *historyMenu() const { return m_historyMenu; }
    QMenu *closedWindowsMenu() const { return m_closedWindowsMenu; }
    void reopenAllTabs();
    void reopenClosedWindow(int index);
    void clearSearchHistory();
    // Window sizes: 1 small, 2 medium, 3 large, 4 to fit.
    void resizePreset(int preset);
    void newWindow();
    void trayActivated(int reason);  // a QSystemTrayIcon::ActivationReason
    QSystemTrayIcon *trayIcon() const { return m_tray; }
    // One of the window hotkeys was pressed (1 Show window, 2 New window, 3 Toggle window), wherever the focus was.
    void hotkeyPressed(int which);
    // Another window in this process (it has no tray icon, and closing it closes it). Shown; returned for the caller to give a search.
    MainWindow *createWindow(bool shown = true);
    // A tab becomes a window of its own, or a tab of another window before the one at `at` (-1: the last). It is not a closed
    // tab. The only tab of a window stays.
    MainWindow *moveTabToNewWindow(int pane, int tab, const QPoint *mouse = nullptr, const QPoint &grip = {});
    bool moveTabToWindow(int pane, int tab, MainWindow *target, int at = -1);
    void showShortcutHelp();
    void showProperties();
    void showPropertiesOf(const QList<ev::Row> &rows);
    void cutFilesToClipboard();
    void pasteFiles();
    void exitProgram();
    // Opens a folder: with the file manager the options name, or the desktop's.
    void openFolder(const QString &folder);
    // The search options in use, written short for the status bar: "Case, Regex".
    QString optionsText() const;
    // Several files renamed at once from a list of new names, one per line; returns how many were renamed.
    int renameMany(const QStringList &paths, const QStringList &names, QString *error);
    // Undoes the last rename, move to the trash, paste or cut; false when there is nothing to undo.
    bool undo();
    int undoCount() const { return m_undo.size(); }
    void pushUndo(const QString &text, bool move, const QList<QPair<QString, QString>> &pairs, bool trash = false, const QDateTime &began = {});
    QLineEdit *searchBox() const { return m_search; }
    QAction *searchHistoryArrow() const { return m_searchHistoryArrow; }
    QTabBar *tabBar() const { return m_tabs; }
    QWidget *tabSpace() const { return m_tabSpace; }
    // The texts of the context menu for the selection as it is now (empty for a separator), for tests.
    QStringList contextMenuTexts(bool shift);
    void contextMenuInto(QMenu *menu) { fillContextMenu(menu, false); }
    QStringList contextSubmenuTexts(bool shift, const QString &submenu);  // the items of one submenu, for the tests
#ifdef Q_OS_WIN
    // The Windows context menu of the selection with the window's items in it (top level), as the right click shows it.
    QStringList shellContextMenuTexts(bool shift);
#endif
    QString searchText() const;
    QString partStyleSheet(const QString &part) const { return m_partSheets.value(part); }
    QString fullSearchText() const;
    void focusResultList();
    QAction *searchIconAction() const { return m_searchIcon; }
    void updateSearchIcon();
    void updateControlIcons();
    void setAlwaysOnTop(bool on);
    void showContextMenuAtCurrent();
    // 0 details, 1 medium, 2 large, 3 extra large thumbnails; saved in the options.
    void setViewMode(int mode);
    int viewMode() const { return m_options.viewMode(); }
    int thumbnailSize() const { return m_options.thumbnailSize; }
    void setThumbnailSize(int pixels);
    // The same mode again goes back to details; a larger or smaller step is clamped.
    void toggleViewMode(int mode) { setThumbnailSize(m_options.thumbnailSize == Options::ThumbnailPresets[qBound(0, mode, 3)] ? 0 : Options::ThumbnailPresets[qBound(0, mode, 3)]); }
    void stepViewMode(int by);
    // Typing in the list jumps to the first name that starts with what was typed. Returns the row, or -1.
    int jumpTo(const QString &text);
    // Adds a typed character (or, for a backspace, removes the last one) and jumps; the text starts over after a pause.
    void typeToJump(const QString &typed, bool backspace);
    QString jumpText() const { return m_jump; }
    int filterCount() const;
    void setFilter(int index);
    // The key that picks filter `index`, and the action behind it (for tests).
    QKeySequence filterKey(int index) const;
    QString sizeText() const;
    QString sizeTip() const;
    QString timingText() const;
    bool sizeCellVisible() const;
    bool timingCellVisible() const;
    QAction *filterAction(int index) const { return index >= 0 && index < m_filterActions.size() ? m_filterActions[index] : nullptr; }
    // The filters' part of the search: the chosen filter, then the and-filter: and or-filter: ones turned on beside it
    // (Everything's "multiple filters selected": the or-filter ones ORed together, the and-filter ones each ANDed).
    QString filterText() const;
    // The search options the next search uses, after what the filter in use forces (ev::MatchCase and the like).
    quint8 flagsInUse() const { return searchFlags(); }
    // The matching rules in use beyond the flags, as the bits `ev::Client::setMatchOptions` takes.
    int matchOptions() const { return matchOptionBits(); }
    void setMatchOptionBits(int bits);
    bool filterBoxIsLeft() const;
    // The file list being searched instead of the machine, or an empty path.
    QString fileListPath() const { return m_fileListPath; }
    // The window's title as the format makes it.
    QString titleText() const { return windowTitle(); }
    void copyPaths(bool namesOnly) { copySelected(namesOnly); }
    void openFileList(const QString &path);
    // Files the user works on from the list. They act as the user, never through the service. Each returns how
    // many it did and says why in `error` if it stopped early.
    static bool renameFile(const QString &path, const QString &newName, QString *error);
    static int deleteFiles(const QStringList &paths, bool permanently, QString *error, QList<QPair<QString, QString>> *trashed = nullptr, QWidget *window = nullptr);
    // Writes the current results to `path`: `.efu`, `.csv` or anything else as one full path per line.
    // (Begins again when the service made the list anew meanwhile, which it does when a drive is read again.)
    bool exportResults(const QString &path, QString *error, ResultsExport::Format format = ResultsExport::Format::Auto, bool selectionOnly = false);
    bool exportOnce(const QString &path, QString *error, ResultsExport::Format format, bool selectionOnly, bool *again);
    void sortBy(int column);
    void sortByOther();
    void showIndexJournal();
    QPointer<QDialog> m_journalDialog;
    void advancedSort();
    void applySortOptions();
    quint64 m_sortOptions = 0;  // as the connections of this window are told
    bool m_mixFiles = false;                  // View > Sort By > Mix Files and Folders
    bool m_fullscreenMenu = true;             // -no-fullscreen-menu hides the menu in full screen
    int m_etpLinkType = 0;                    // EtpConnection::linkType (-ftp-links, -drive-links, -server-share-links, -admin-server-share-links)
    // Connects to an ETP server named as Everything's -connect does: [user[:password]@]host[:port], port 21 unless given.
    bool connectEtpTo(const QString &server);
    QList<QPair<int, bool>> m_thenSort;       // the keys after the first of an Advanced Sort: column, descending
    // The order asked for by -secondary-sort-ascending/-descending or the tertiary pair; -1 when not given.
    int m_secondarySortDescending = -1, m_tertiarySortDescending = -1;
    QAction *m_mixAction = nullptr;
    // What the UI functions in the search (sort:, columns:, thumbnails:, layout: ...) changed, and what was there
    // before, to be put back when they leave the search (mainwindow_viewterms.cpp).
    struct ViewTemp {
        struct Sort {
            int column = 0, order = 0;
            QList<QPair<int, bool>> then;
            bool random = false;
        };
        std::optional<Sort> sort;
        std::optional<bool> mix, alternateRows, onTop;  // onTop: the term's value while it is in the search
        std::optional<QList<int>> columns;
        QHash<int, int> widths;
        std::optional<int> thumbnailSize;
        QHash<QString, bool> shown;  // layout items: shown before the search changed them
    };
    ViewTemp m_viewTemp;
    bool m_applyingViewTerms = false;
    void applyViewTerms(const ViewTerms::Terms &terms);
    void restoreViewTerms();
    Options optionsWithoutViewTerms() const;
    void setSortOrder(Qt::SortOrder order);
    QString sortProperties() const;
    quint8 sortKey() const;
    void buildSortMenu(QMenu *menu);
    void showFolderContents(const QString &path);
    void advancedSearch();
    void organizeFilters();
    void makeExtraCommands();
    void makeListCommands();
    void makeMissingCommands();
    void editSelected();
    void findAndSelect();
    void printSelected();
    void runSelectedAs();
    void changeRunCount(int by);
    void openRunResult(bool most);
    void focusRunResult(bool most);
    QAction *addCommand(const QString &group, const QString &name, std::function<void()> run);
    void sendKey(QWidget *widget, int key, Qt::KeyboardModifiers modifiers);
    void pasteIntoSearch(int how);
    void moveInList(int key, Qt::KeyboardModifiers modifiers);
    int m_lastRemovedColumn = -1;
    QList<int> m_recentColumns;
    QString m_findDuplicates;
    void copySelectedAs(int kind);
    void searchFromResult(bool path, int where, bool explore = false);
    // Who a command acts on: the selection, the item under the mouse, or the folder one of those is in.
    enum class Target { Hot, HotParent, Parent };
    void actOn(Target target, const std::function<void()> &run);
    QList<ev::Row> m_targetRows;
    bool m_targetActive = false;
    bool m_targetRowsAreHot = false;
    QTimer m_hoverSelect;
    QPoint m_hotPosition;
    int m_hotRow = -1, m_hotColumn = -1;  // under the mouse in the list
    QPointF m_pressedAt;  // the last press in the list, on the screen
    bool onContents(const QPoint &at) const;
    QRect contentsOf(const QAbstractItemView *view, const QModelIndex &index, bool icon) const;
    // Renaming in the list (inlinerename.cpp).
    void setupRenaming();
    bool renameInPlace(const ev::Row &row, const QString &typed = {});  // false when its name is not on the screen
    bool placeRenameField();
    int rowNear(int was, const QByteArray &path) const;
    void followRenameField(bool scrolled);
    void endRename(bool keep);
    void dropRenameField();
    QTimer m_renameFollow;
    bool m_scrolledByHand = false;
    void renameByClick(const QEvent *event, const QWidget *viewport);
    QPointer<RenameField> m_renameField;
    int m_renameRow = -1;
    QByteArray m_renamePath, m_renamedTo;  // the file that is renamed, and the last one with its new path
    QElapsedTimer m_renamedAt;
    QTimer m_renameTimer;
    QByteArray m_renameClick;  // the file that was clicked again
    QPoint m_renameFrom;
    QElapsedTimer m_listFocused;
    bool detailsMouse(QMouseEvent *event);
    bool m_rubbing = false;
    QPoint m_rubberOrigin;  // the origin is in the list's own coordinates (scrolled away)
    QItemSelection m_rubberBase;
    class QRubberBand *m_rubber = nullptr;
    QTimer *m_rubberScroll = nullptr;  // scrolls the list while the rectangle is dragged past its top or bottom
    QPoint m_rubberPos;
    bool m_selectFirstPending = false;    // Windows: Enter ran a search; its first result is selected when the results arrive
    void makeTargetCommands();
    void makeWindowCommands();
    void runCustomCommand(const QString &name);
    QString m_folderPath;  // the folder written into the search by -explore
    // What is chosen in the Folders sidebar: it narrows the search while the sidebar shows, beside the search box.
    QStringList m_folders;
    bool m_foldersSubfolders = true;  // with what is in the folders under them
    bool m_subfoldersAsked = false;   // by the command line, for the -explore that follows
    bool m_foldersShown = false, m_choosingFolders = false;
    QString m_folderSought;  // the folder the tree is to show once the one it is in has been read
    class QCheckBox *m_subfoldersBox = nullptr;
    void setFoldersSubfolders(bool on);
    void showChosenFolders();
    QString foldersTerm() const;
    QString foldersTitle(const QStringList &folders) const;
    void copyColumnValue(bool hot);
    ev::Ranges actionRanges() const;
    void stepBookmark(int by);
    void focusSelected(int by);
    void showRunHistory();
    void openFileListEditor();
    void showDebugConsole();
    void startDebugLogging();
    void stopDebugLogging();
    void showStatistics();
    QString statisticsText() const;
    void importExportSettings();
    void setUpdateMode(int mode);
    int updateMode() const { return m_updateMode; }
    void rescanAll();
    void rescanMount(const QString &mountPoint);
    void setMenuBarShown(bool on);
    // Menu bar in the title bar: the window drops its frame while the option is on and the menu is shown.
    void updateTitleBar();
    TitleMenuBar *titleBar() const { return m_titleBar; }
    // Split view.
    int paneCount() const { return static_cast<int>(m_panes.size()); }
    QSplitter *paneSplitter() const { return m_paneRoot; }
    void splitView(Qt::Orientation orientation);
    void closePane(bool keepTabs = true);
    void unsplit();
    // The pane after (1) or before (-1) the working one becomes it; or takes the current tab along.
    void focusPane(int by);
    void moveTabToPane(int by);
    // Window-manager keys for the split view: the pane to the left, right, above or below the working one (dx, dy are -1, 0
    // or 1), moving the current tab there, moving it along its own bar, and a new window with the same panes.
    void focusPaneToward(int dx, int dy);
    void moveTabToward(int dx, int dy);
    void moveTabBy(int by);
    void newWindowWithLayout();
    void buildLayout(const QList<int> &rows, const QList<int> &columnSizes, const QList<QList<int>> &rowSizes);
    // Files dropped on a row of a list: copied or moved into the folder, and the other panes follow.
    // Brings the window back, from the tray or the taskbar, as it was: a maximized one stays that.
    void showAgain();
    void keepSize(AppSettings &settings) const;
    // A drop the system's own folder took: Undo brings it back as what was moved or copied here.
    void onFilesTaken(const QList<QPair<QString, QString>> &pairs, bool move);
    void dropFiles(const QStringList &sources, const QString &folder, bool move) { onFilesDropped(sources, folder, move, true); }
    // For tests: drops reach the signal of the list but do nothing to files.
    void setFileDropsEnabled(bool on) { m_fileDrops = on; }
    // Whether files dropped on a folder are moved (or copied): what was asked with a key, else the option decides.
    bool dropMoves(const QStringList &sources, const QString &folder, bool move, bool explicitChoice) const;
    // For tests: how many panes are in each column, and whether a zone of a pane takes a tab from a pane.
    QList<int> columnPaneCounts() const { QList<int> out; for (const auto &c : paneColumns()) out << static_cast<int>(c.size()); return out; }
    bool dropZoneAllowed(int targetPane, int zone, int sourcePaneId, int sourceTabs) const { return targetPane >= 0 && targetPane < m_panes.size() && dropAllowed(m_panes[targetPane], static_cast<DropZone>(zone), sourcePaneId, sourceTabs); }
    // For tests: the panes in layout order of creation.
    int hostPaneIndex() const { return static_cast<int>(m_panes.indexOf(m_host)); }
    int paneIdAt(int index) const { return m_panes.value(index) ? m_panes[index]->id : 0; }
    class MirrorPane *paneMirror(int index) const { return m_panes.value(index) ? m_panes[index]->mirror : nullptr; }
    int paneTabCount(int index) const { return m_panes.value(index) ? (m_panes[index] == m_host ? static_cast<int>(m_states.size()) : static_cast<int>(m_panes[index]->states.size())) : 0; }
    void dropTab(int targetPane, int sourcePaneId, int sourceTab, int zone);
    // Keeps the panes and their tabs as closing the window does.
    void saveSession();
    ResizeGrips *resizeGrips() const { return m_grips; }
    void setOnTopMode(int mode);
    void updateOnTop();
    void showOptionsPage(int page);
    QDockWidget *filtersDock() const { return m_filtersDock; }
    QDockWidget *bookmarksDock() const { return m_bookmarksDock; }
    QDockWidget *foldersDock() const { return m_foldersDock; }
    QListWidget *filterList() const { return m_filterList; }
    // The search option toggles and the filter box, for tests.
    QAction *matchCaseAction() const { return m_matchCase; }
    QAction *wholeWordAction() const { return m_wholeWord; }
    QAction *matchPathAction() const { return m_matchPath; }
    QComboBox *filterBox() const { return m_filter; }
    QTreeWidget *bookmarkTree() const { return m_bookmarkTree; }
    QLineEdit *bookmarkSearch() const { return m_bookmarkSearch; }
    QTreeView *folderTree() const { return m_folderTree; }
    // Saves the current tab's search as a bookmark with this name.
    void addBookmarkNamed(const QString &name);
    // Opens a bookmark in the current tab.
    void openBookmark(const Bookmark &bookmark);
    void findBookmark();
    // Filters: change the one in use, add one made from the search, find one by typing, and the menu of the filter box.
    void filterMenuAt(const QPoint &global) { showFilterMenu(global); }
    bool editFilter(int index);
    void addFilter();
    void findFilter();
    // A filter or a bookmark in the table of Find Filter and Find Bookmark; `index` is what is given back, -1 for none.
    struct NamedSearch { QString name, query, macro, key; int index; QString folder = {}; };
    int pickSearch(const QString &title, const QString &listName, const QList<NamedSearch> &all, const std::function<void(QLineEdit *)> &help, bool folders = false);
    void closeTab(int index);
    void setCurrentTab(int index);
    // What Help > Troubleshooting Information shows: versions, paths and the state of the connection.
    QString troubleshootingText() const;
    // Edit menu: what the commands do, for tests.
    bool redo();
    int redoCount() const { return m_redo.size(); }
    void showUndoHistory();
    void transferSelected(bool move);
    void invertSelection();
    bool goToResult(int number, int kind = 0);
    const ev::Row *rowWaiting(int row, bool *ending);
    void goToDialog();
    void showFindBar();
    void hideFindBar();
    void onFindChanged();
    bool findStep(bool forward, bool includeCurrent);
    void setFileTimeDialog();
    void advancedRename();
    void advancedTransfer(bool move);
    // The same dialogs for files named on the command line (-rename, -copyto, -moveto and their -list forms).
    void advancedRenamePaths(const QStringList &paths);
    void advancedTransferPaths(const QStringList &paths, bool move);
    static QStringList readPathList(const QString &file, QString *error);
    class FindBar *findBar() const { return m_findBar; }
    QAction *undoAction() const { return m_undoAction; }
    QAction *redoAction() const { return m_redoAction; }
    // File menu: what the commands do, for tests. `copyProperty(-1)` copies all of the shown columns.
    void copyProperty(int column);
    bool setRunCount(quint32 count, const QList<ev::Row> &rows);
    void setRunCountDialog();
    int createShortcuts();
    QMenu *recentFileListsMenu() const { return m_recentListsMenu; }
    QMenu *rescanMenu() const { return m_rescanMenu; }
    QMenu *copyPropertyMenu() const { return m_copyPropertyMenu; }
    QAction *searchInAction() const { return m_searchInAction; }
    // Where the Help menu's website, update, bug report and donate entries go: pages of the project on GitHub.
    static QUrl projectUrl(const QString &page);
    QMenu *closedTabsMenu() const { return m_closedTabsMenu; }
    QAction *restoreSessionAction() const { return m_restoreSessionAction; }
    // Gives the window a previous session to restore (the last run's tabs), as closing a window does for the next.
    void setPreviousSession(const QVector<TabState> &tabs);

    const Options &options() const { return m_options; }
    // Off for an opened file list's items when Options > Advanced says so: the Windows context menu, and previews.
    bool usesShellMenu() const;
    bool previewsFiles() const;
    void enterInSearch();
    QMenu *bookmarkMenu() const { return m_bookmarkMenu; }
    // The commands that keys can be given to.
    QList<CommandInfo> commands() const;
    // Advanced Sort, for tests and the dialog: the first key is the sort of the list, the others follow it.
    void setAdvancedSort(const QList<QPair<int, bool>> &keys);
    void setMixFiles(bool mix);
    bool mixFiles() const { return m_mixFiles; }
    // Runs a command by its id, as its menu entry or key would. False when there is none or it is off.
    bool runCommand(const QString &id);
    void enableCommand(const QString &id) { for (const auto &c : m_commands) if (c.first.id == id) c.second->setEnabled(true); }  // for the tests
    // The command an action (or the key of one place, which is an action of its own) runs; empty for others.
    QString commandOf(QAction *action) const {
        QAction *target = m_scopeTargets.value(action, action);
        for (const auto &c : m_commands) if (c.second == target) return c.first.id;
        return {};
    }
    // Runs one of Everything's numeric command ids (-command 40051); false when there is none here or it is off.
    bool runNativeCommand(int number);
    // Our command id for one of Everything's numeric ids, empty when there is none.
    static QString nativeCommandId(int number);
    // Whether the command with this id is checked (Match Case, Status Bar ...).
    bool commandChecked(const QString &id) const;
    QString findDuplicateProperty() const { return m_findDuplicates; }
    // The keys that work only in the result list or only in the search box.
    QList<QKeySequence> scopeKeys(KeyScope scope) const;
    QKeySequence shortcutOf(const QString &id) const;
    // The command (its id) a key runs when pressed in `where`, the result list or the search box; empty for none.
    QString commandForKey(const QKeySequence &key, const QWidget *where) const;
    // Puts settings into effect, without saving them.
    void showThumbnailSize();
    void applyOptions(const Options &options);
    // Applies them, writes them to the settings, and tells the other windows what changed.
    void keepOptions(const Options &options);
    void tellOptions(const Options &before, const Options &after);
    void keepHistory();

signals:
    // An update of the list is done; the selection may have moved with its rows.
    void rowsMoved();
    void indexFolderRequested();
    void indexFixedDrivesRequested();
    void indexVolumeRequested(const QString &root);
    // A Windows indexing mode was chosen in Options: 0 manual, 1 helper, 2 administrator, 3 service.
    void indexingModeRequested(int mode, bool uninstallService);
    // Install or update the Windows indexing service (asks for elevation).
    void serviceInstallRequested();
    // The choice to answer Everything's window messages changed (Windows); the program starts or stops the window.
    void everythingIpcChanged(bool on);
    void backendRestartRequested();  // Options changed the backend's config file

protected:
#ifdef Q_OS_WIN
    // The maximize button answers HTMAXBUTTON so Windows 11 shows its Snap Layouts flyout.
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
#endif
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool event(QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private slots:
    bool canSortFurther(int column) const;  // as the second key of a sort
    void refreshIfChanged();
    // The list was brought up to date, which took this long: the next look waits accordingly.
    void noteFollowed(qint64 milliseconds);
    void refreshAsSelected();
    void onRowsMoving(const ev::Update &update, const QVector<quint32> &places);
    void onSearchFinished(bool ok, const QString &error, qint64 milliseconds);
    // An update of the list in place (ResultModel::update) ended; one that failed is followed by a search.
    void onUpdateFinished(bool ok);
    void onStatusPolled(bool ok, const QString &error, quint64 version);
    void onSelectionRestored(const ev::Ranges &ranges);
    void updateSelectionStatus();
    void openSelected();
    bool contextItemShown(const QString &name, bool shift) const;
    // underShell: the items go into the Windows context menu, whose own Open replaces the window's.
    void fillContextMenu(QMenu *menu, bool shift, bool underShell = false);
    void searchColumnValue();
    void openSelectedFolders();
    void rebuildRecentFileLists();
    void rebuildCopyProperty();
    QList<int> selectedRowNumbers(int cap = 10000) const;
    // Every selected row (or the target of a command), for what is done with all of them: `selectedRows` gives only the
    // first 10,000 of those that are here. Nothing, after a word about it, when there are more than `most` or they cannot be had.
    QList<ev::Row> actionRows(qsizetype most = INT_MAX, qsizetype first = INT_MAX);
    // Of what is selected, as much as a command that takes a few files looks at.
    QList<ev::Row> firstRows(qsizetype first = 10000) { return actionRows(INT_MAX, first); }
    bool reachable(const QList<ev::Row> &rows);
    QStringList actionPaths(qsizetype most = INT_MAX);
    // Whether the drives they are on answer; says so in the status bar when one does not.
    bool reachable(const QStringList &paths);
    QStringList selectedPaths() const;
    // Makes sure that the first rows of a selection are here before their columns are read as text, and says when that is not all of it.
    QList<int> rowsToRead();
    QList<int> visibleColumns() const;
    QString columnText(int row, int column) const;
    void searchInSelectedFolder();
    bool undoAt(int index);
    void updateUndoActions();
    Behavior::PasteResult transfer(const QString &folder, const QStringList &sources, bool move, bool nativePaste = false);
    int renameFiles(const QStringList &paths, const QStringList &newNames);
    int renameTogether(const QStringList &paths, const QStringList &names, QStringList *failed);
    void readExtendedInformation();
    void copySelected(bool namesOnly);
    void showContextMenu(const QPoint &where);
    OptionsDialog *showOptions();
    void renameSelected();
    void deleteSelected(bool permanently);
    void copyFilesToClipboard();
    void copyPathsToClipboard(const QStringList &paths);
    void exportDialog();
    void changeTextSize(int delta);
    void showRecentChanges();
    void onTabChanged(int index);
    void tabMenu(const QPoint &where);
    void showTabMenu(int tab, const QPoint &global);
    void statusMenu(const QPoint &where);
    void addBookmark();
    void organizeBookmarks();
    void rebuildBookmarkMenu();

private:
    void setFrameWindowFlag(Qt::WindowType flag, bool on);
#ifdef Q_OS_WIN
    void applySnapFrame();
    void lookForMissing();
#endif
    void extendSelectionTo(int row, bool add);
    void showColumnMenu(const QPoint &at);
    void connectEtpDialog();
    void setFindDuplicates(const QString &property);
    // Tells the model whether any media column is visible; true if that changed.
    bool updateWantProps();
    quint8 searchFlags() const;
    // The flags a search is sent with: the options in use, regular expressions carried by `searchQuery` instead.
    quint8 requestFlags() const;
    ev::Ranges selectedRanges() const;
    QString fullQuery() const;
    QList<const ev::Row *> selectedRows() const;
    bool hasSelection() const;
    bool rowIsSelected(int row) const;
    QDeadlineTimer m_problemSaid{0};
    void setStatus(const QString &text, bool problem = false);
    void updatePreview();
    void previewIfChanged();
    void saveTabState();
    void loadTabState(int index);
    void updateTabTitle(int index);
    void updateTabBarVisible();
    void restoreTabs();
    // Closed tabs and the session before this one (History menu).
    void rememberClosedTab(const TabState &t);
    void loadClosedTabs();
    void saveClosedTabs();
    void rebuildHistoryMenu();
    void updateHistoryActions();
    void runHistoryDialog(bool organize);
    void rememberClosedWindow();
    void resetForClose();
    void reopenAllWindows();
    void jumpToSearch(int index);
    void reopenClosedTab(int index);
    void restorePreviousSession();
    void showCommandLineHelp();
    void showReference(const QString &title, const QString &html);
    void showHelpIndex();
    void showAbout();
    void showSearchSyntax();
    void showRegexSyntax();
    void showTroubleshooting();
    void applyHome(TabState &t) const;
    QMap<QChar, QString> statusValues(int row, const QString &formats) const;
    void rebuildFilters();

    PreviewPane *m_preview = nullptr;
    QSplitter *m_split;
    QAction *m_previewAction;
    QMenu *m_bookmarkMenu;
    QAction *m_addBookmarkAction, *m_organizeBookmarksAction, *m_findBookmarkAction;
    // The menu entries a key can be given to, with the keys each had to begin with.
    QList<QPair<CommandInfo, QAction *>> m_commands;
    QList<QAction *> m_scopeActions;  // the keys of the result list and the search box, one action each
    QHash<QAction *, QAction *> m_scopeTargets;  // each of those to the command it runs
    void registerCommands();
    void retranslate();
    void freeMenuLetters();
    QList<QPointer<QAction>> m_translatedActions;
    QAction *m_searchHistoryArrow = nullptr;
    QWidget *m_historyArrowButton = nullptr;
    QElapsedTimer m_historyHidden;      // since the history's list closed
    bool m_historyArrowCloses = false;  // the press on the arrow closed the list, so its click does not open it again
    void applyShortcuts(const QMap<QString, QString> &changed);
    QStringListModel *m_historyModel;
    QCompleter *m_completer = nullptr;
    void refreshHistoryModel();
    void pruneHistory();
    void pruneRunHistory();
    void clearRunHistory();
    QStringList m_nav;
    // What can be undone, newest last: a move puts the items back, a copy removes them.
    struct UndoStep {
        QString text;
        bool move;
        QList<QPair<QString, QString>> pairs;  // (from, to)
        QDateTime when;
        bool trash = false;  // `to` is in the trash
        QDateTime began;  // of a copy: when the copying did
        bool bySystem = false;  // the system made it, and may have been told otherwise meanwhile
    };
    static QStringList pathsOf(const UndoStep &step);
    QList<UndoStep> m_redo;
    QList<UndoStep> m_undo;
    QLabel *m_optionsLabel = nullptr;
    QLabel *m_omitLabel = nullptr, *m_tempOmitLabel = nullptr, *m_loadingLabel = nullptr;
    QProgressBar *m_progress = nullptr;
    static constexpr int SlowSearchMs = 1000;  // from when on a search counts as slow, which the status bar shows
    QTimer m_queryTimer;
    bool m_clipboardChanged = true, m_clipboardFiles = false;  // whether it has files, looked up when it changed
    bool m_showingColumns = false;  // the program moves them, not the user
    // The size at the right of the status bar is asked of the service a moment after the selection settles.
    QTimer m_sizeTimer;
    quint64 m_sizeToken = 0;
    int m_sizeTries = 0;
    void updateSizeCell();
    int m_phase = 0;
    bool m_rerunAfter = false;
    std::function<bool(bool)> m_cancelAsker;
    std::function<bool(const QStringList &, QString *)> m_elevated;  // empty: the backend beside the program
    QToolButton *m_detailsButton = nullptr, *m_thumbsButton = nullptr;
    void onSearchProgress(quint64 done, quint64 total, int phase);
    void hideProgress();
    QTimer m_loadingTimer;
    QAction *m_omitAction = nullptr, *m_tempOmitAction = nullptr, *m_clearTempOmitAction = nullptr;
    bool m_omit = false, m_tempOmit = false;
    QString m_resultsPlainKey, m_runningPlainKey;
    int m_scrollBeforeReset = -1;
    QElapsedTimer m_lastScroll;
    QList<Omission> m_tempOmissions;
    void updateOmitLabels();
    QString themeName(const Options &o) const;
    void applyLook(const Options &o);
    QAction *m_viewModeActions[4] = {};
    QMenu *m_sortMenu = nullptr;    // View > Sort By
    bool m_menuByKey = false;       // the menu of the list was asked for by a key, not by a click
    QString m_jump;
    int m_wheelSum = 0;
    QTimer m_jumpTimer;
    int m_navAt = -1;
    void noteSearch();
    QStringList m_history;
    QTimer m_previewTimer, m_previewAgain;
    int m_previewTries = 0;
    ResultColors::Matcher m_noPreview;  // the files whose preview does not read them
    QString m_socketPath;
    QString m_dragSearch;  // the search for the files being dragged over the window; null when there are none
    Options m_options;
    QFont m_baseFont;
    QTabBar *m_tabs = nullptr;
    QToolButton *m_newTab;
    QWidget *m_tabSpace;  // the empty end of the tab row: a middle click there opens a tab
    QVector<TabState> m_states;
    QVector<TabState> m_closedTabs;       // newest first, at most 10
    QVector<TabState> m_previousSession;  // the tabs the last run ended with
    bool m_sessionRestored = false;       // Restore Previous Session works once per run
    QMenu *m_closedTabsMenu = nullptr;
    QMenu *m_recentListsMenu = nullptr;
    QMenu *m_copyPropertyMenu = nullptr;
    QAction *m_searchInAction = nullptr;
    QList<QAction *> m_hiddenFile, m_hiddenEdit;
    class FindBar *m_findBar = nullptr;
    QAction *m_undoAction = nullptr, *m_redoAction = nullptr;
    TitleMenuBar *m_titleBar = nullptr;
    ResizeGrips *m_grips = nullptr;
    // Split view: panes with tabs of their own. One holds the working window (the workspace); the others show their
    // current tab in a MirrorPane. See mainwindowpanes.cpp.
    struct PaneInfo {
        int id = 0;
        QVector<TabState> states;  // for the working pane, current as of syncHostPane()
        int current = 0;
        class PaneSlot *slot = nullptr;
        class MirrorPane *mirror = nullptr;
        QString mirrorKey;  // what the mirror's list was made by, for taking its selection over when the pane is clicked
        QString mirrorRequestKey;
        TabState mirrorRestore;
        bool mirrorRestorePending = false;
        bool mirrorSeeded = false;
    };
    QList<PaneInfo *> m_panes;
    PaneInfo *m_host = nullptr;
    QSplitter *m_paneRoot = nullptr;
    QWidget *m_workspace = nullptr;
    int m_nextPaneId = 1;
    void setupPanes(QWidget *workspace);
    PaneInfo *paneById(int id) const;
    bool takeTab(int pane, int tab, TabState *taken);
    void receiveTab(const TabState &tab, int at, bool alone);
    bool m_tabArrived = false;  // a new window made for a tab: the settings of Options > Home are not for it
    PaneInfo *paneToward(int dx, int dy) const;
    PaneInfo *newPane(const QVector<TabState> &states, int current);
    void syncHostPane();
    void loadHostFromRecord();
    void moveWorkspaceTo(PaneInfo *pane);
    void activatePane(PaneInfo *pane, int tab = -1, bool focusResults = false);
    void refreshMirror(PaneInfo *pane, bool force = false, bool restoreView = false);
    void refreshMirrors(bool force = false);
    void restoreMirrorView(PaneInfo *pane);
    QString tabTitleFor(const TabState &t) const;
    void onTabDropped(PaneInfo *target, int sourcePane, int sourceTab, DropZone zone);
    void finishMove(PaneInfo *receiver, PaneInfo *emptied);
    PaneInfo *splitPane(PaneInfo *target, Qt::Orientation orientation, bool after, const QVector<TabState> &tabs);
    void removePane(PaneInfo *pane);
    QList<QList<PaneInfo *>> paneColumns() const;
    bool splitPermitted(PaneInfo *target, Qt::Orientation orientation, PaneInfo *leaving) const;
    bool dropAllowed(PaneInfo *target, DropZone zone, int sourcePane, int sourceTabs) const;
    void closePaneTab(PaneInfo *pane, int tab);
    void applyTabState(const TabState &t);
    void onFilesDropped(const QStringList &sources, const QString &folder, bool move, bool explicitChoice);
    bool m_fileDrops = true;
    Qt::DropAction dragDropAction() const { return m_options.dragAction == 1 ? Qt::CopyAction : Qt::MoveAction; }
    void savePanes(QSettings &settings);
    void restorePanes();
    void ensureMirror(PaneInfo *pane);
    QAction *m_menuBarAction = nullptr, *m_homeAction = nullptr, *m_ascendingAction = nullptr, *m_descendingAction = nullptr;
    QMap<int, QAction *> m_themeActions, m_onTopActions, m_sortActions;
    QList<QAction *> m_hiddenView, m_hiddenSearch, m_hiddenBookmarks;
    QMenu *m_rescanMenu = nullptr;
    QList<QPair<QString, QAction *>> m_hiddenGroups;  // commands with no menu: the group they are listed under, and the action
    int m_bookmarkCursor = -1;
    QList<QPair<QMenu *, QString>> m_commandMenus;  // submenus whose commands are registered, with the start of their ids
    class QDockWidget *m_foldersDock = nullptr;
    QTreeView *m_folderTree = nullptr;
    bool m_randomOrder = false;
    int m_updateMode = 0;  // 0 update, 1 pause, 2 stop
    bool m_updatesPending = false;
    QMap<int, QAction *> m_updateActions;
    QAction *m_organizeOmitAction = nullptr;
    QAction *m_clearOmitAction = nullptr, *m_addOmitFilterAction = nullptr, *m_excludeOmitAction = nullptr, *m_forgetOmitAction = nullptr;
    QMenu *m_recentOmitMenu = nullptr;
    void fillRecentOmissions();
    QAction *m_startLogAction = nullptr, *m_stopLogAction = nullptr;
    int m_onTopMode = 0;
    QMenu *m_advancedMenu = nullptr;
    bool m_finding = false;
    QMenu *m_closedWindowsMenu = nullptr;
    QMenu *m_historyMenu = nullptr;
    QAction *m_backAction = nullptr, *m_forwardAction = nullptr, *m_historyTail = nullptr;
    QAction *m_reopenTabAction = nullptr, *m_reopenWindowAction = nullptr;
    QList<QAction *> m_hiddenHistory, m_historyTrail;
    QActionGroup *m_trailGroup = nullptr;
    SearchStats m_searchStats;
    QAction *m_restoreSessionAction = nullptr;
    int m_currentTab = 0;
    bool m_switching = false;  // tab bookkeeping under way: ignore the tab bar's signals
    ResultModel *m_model;
    QComboBox *m_filter;
    QHBoxLayout *m_bar = nullptr;
    QMap<QString, QString> m_partSheets;  // the style sheet each one-state part of Fonts and Colors gave its widget
    QString m_fileListPath;
    Behavior::HighlightDelegate *m_nameDelegate = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    std::shared_ptr<class WindowsHotkeys> m_hotkeys;  // Windows: the Show, New and Toggle window hotkeys
    QMenu *m_trayMenu = nullptr;
    bool m_reallyQuit = false;
    bool m_secondary = false;  // a window opened by New Window: no tray icon, closing it really closes it
    void updateWindowTitle();
    void setupTray(bool on);
    void leaveAfterOpen();
    std::optional<Bookmark> m_pendingIndexBookmark;
    QAction *m_closeFileList = nullptr, *m_openFileListAction = nullptr, *m_connectEtpAction = nullptr, *m_disconnectEtpAction = nullptr;
    QActionGroup *m_filterGroup = nullptr;
    void fileListChanged(bool ok, const QString &error, const QString &path);
    QDockWidget *m_filtersDock = nullptr, *m_bookmarksDock = nullptr;
    QListWidget *m_filterList = nullptr;
    QTreeWidget *m_bookmarkTree = nullptr;
    QLineEdit *m_bookmarkSearch = nullptr;  // above it: narrows the bookmarks
    void makeSidebars(QMenu *viewMenu);
    void syncFilterViews();
    void refreshBookmarkTree(const QList<Bookmark> &bookmarks);
    void narrowBookmarkTree();
    void showBookmarkSidebarMenu(QTreeWidgetItem *item, const QPoint &global);
    void editBookmark(int index);
    void showFolderSidebarMenu(const QModelIndex &at, const QPoint &global);
    QMenu *m_filterMenu = nullptr;
    QList<QAction *> m_filterActions;
    QSet<int> m_extraFilters;  // and-filter: and or-filter: filters turned on beside the chosen one
    void placeFilterBox();
    QAction *m_filterBarAction = nullptr, *m_statusBarAction = nullptr;
    void setBarVisible(bool filterBar, bool on);
    void stepFilter(int by);
    void showFilterMenu(const QPoint &global);
    void showFilterSidebarMenu(int index, const QPoint &global, bool pane = false);
    void showSearchMenu(const QPoint &global);
    void searchProperty();
    QLineEdit *m_search;
    QAction *m_searchIcon = nullptr;
    QTableView *m_view;
    // The thumbnail modes show the same rows as a grid of pictures with the names under them. It shares the
    // table's model and selection, so only one of the two is visible and the code that reads the selection
    // does not care which.
    QString m_pendingSelect;  // "select-top-result", "select=name": done when the search that was asked for arrives
    void runPendingSelect();
    QListView *m_grid = nullptr;
    QAbstractItemDelegate *m_cells = nullptr;
    QAbstractItemView *activeView() const;
    bool m_wantProps = false;
    QPersistentModelIndex m_anchor;  // where a shift-click range starts; it stays on its file when rows come and go
    QLabel *m_count;
    QLabel *m_timing, *m_sizeLabel;
    QAction *m_matchCase, *m_matchPath, *m_regex, *m_wholeWord;
    // Diacritics, prefix, suffix, ignore punctuation, ignore white-space.
    QAction *m_matchActions[5] = {};
    int matchOptionBits(bool withFilter = true) const;
    int searchRuleBits() const;
    void searchLive();
    QTimer m_debounce;
    QElapsedTimer m_lastStarted;  // since the last search began
    bool m_typedByHand = false;  // the search to come is for a text just typed
    bool m_typed = false;  // the list is not that of the text in the search box: that was not searched yet, or could not be
    QTimer m_refresh;
    QTimer m_selectionTimer;
    // The search under way is to keep the selection.
    bool m_keepSelection = false;
    int m_sortColumn = ResultModel::Name;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    bool m_serviceDown = false;
    // Where the list was scrolled to before a refresh, to go back there when the new results arrive.
    int m_restoreScroll = -1;
    // What the list was searched for (query, options, order), for the search under way and the one shown.
    QString m_runningKey, m_resultsKey;
    // The list position and selection of the tab just switched to, put back when its results arrive.
    TabState m_pendingView;
    // The tabs as they were when the window was last closed to the tray (with their scroll and selection, which
    // the saved list of closed windows does not keep), for Ctrl+Shift+N in this window.
    QList<TabState> m_closedStates;
    int m_closedCurrent = 0;
    bool m_hasPendingView = false;
    QString viewKey() const;
    bool m_searching = false;
    // A refresh (the index changed under the same search) shows no "Querying..." or progress bar, as in Everything, and
    // comes at most every few times as long as the last search took, however often the files change.
    bool m_quietSearch = false;
    // Why the search on screen may have found nothing (ResultModel::hintReady); shown in the status bar.
    QString m_hint;
    bool m_refreshAfterUpdate = false;  // a refresh asked for while an update was out
    ev::Ranges m_selectionBefore;       // what was selected when the update was asked for
    bool m_selectionMoving = false;     // and still is, as the update takes rows out and puts others in
    bool m_rowsMoving = false;          // from there to the end of the update
    bool m_focusOnly = false;           // the focus moves without the selection, which goes on from where it began
    int m_anchorTo = -1;                // where the update puts the file of `m_anchor`, when it takes it out
    int m_currentTo = -1;               // and that of the current row
    // Files to find again in the list a refresh brings, by the row they had: what was selected while the refresh was under
    // way, and the current one.
    using Sought = FileAt;
    QList<Sought> m_picked;
    bool m_hasPicked = false;
    bool m_selectionComing = false;  // an update took selected rows out: until the search for them ends, fewer are selected than should be
    QList<Sought> m_moving;   // selected while the update was out that moves them now
    qint64 m_movingRows = 0;  // how many those are
    qint64 m_pickedLost = 0;  // more were selected than are in it: rows that had gone from memory, or too many
    qint64 m_notSelected = 0;  // so many files lost their selection; said in the status bar until something else is selected
    bool m_selectionRefused = false;  // the service has not what is selected now, but what was before
    Sought m_soughtCurrent;
    bool m_placing = false;  // the window makes a row current or selected, not the user
    void notePicked();
    void noteCurrent();
    void findSought();
    QByteArray m_currentPath;  // of the file on the current row, when that was here
    static int rowOf(const ResultModel *model, const Sought &sought, int *missing);
    // The rows of these files, whose pages are asked for: false when one has not come yet.
    static bool rowsOf(const ResultModel *model, const QList<Sought> &files, QItemSelection *selection);
    static qint64 rowsIn(const ev::Ranges &ranges);
    static bool filesIn(const ResultModel *model, const ev::Ranges &ranges, QList<Sought> *files);
    // What is selected and current in a view, into a tab's record; and back, as far as the rows are there.
    static void noteView(const QTableView *view, const ResultModel *model, TabState *state);
    static void restorePaneView(QTableView *view, ResultModel *model, const TabState &state, QAbstractItemView *scrollView);
    void placeCurrent(int row);
    QElapsedTimer m_lastRefresh;
    QElapsedTimer m_followed;
    qint64 m_followRest = 0;
#ifdef Q_OS_WIN
    SlowReads m_missingReads{2};
    QSet<QString> m_missingAsked;  // the drives being asked
    QElapsedTimer m_missingLooked;
#endif
};
