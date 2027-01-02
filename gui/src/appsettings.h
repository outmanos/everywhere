// The settings the Options dialog edits, and how they are stored.
#pragma once

#include <QKeySequence>
#include <QList>
#include <QString>
#include <QMap>
#include <QPair>
#include <QStringList>
#include <QVector>
#include <array>

#include "look.h"

// What one search tab remembers: its text, filter, search options and order. A bookmark is one with a name.
// A file of a list, by the row it had.
struct FileAt {
    int row = -1;
    QByteArray path;
};

struct TabState {
    QString query;
    QString findDuplicates;
    // The folders chosen in the Folders sidebar, and whether with what is in the folders under them.
    QStringList folders;
    bool foldersSubfolders = true;
    int filter = 0;
    bool matchCase = false, wholeWord = false, matchPath = false, regex = false;
    // Matching rules beyond those: diacritics 1, prefix 2, suffix 4, ignore punctuation 8, ignore white-space 16.
    int matchOptions = 0;
    int sortColumn = 0;
    int sortOrder = 0;  // Qt::SortOrder
    // Where the list was when the tab was left, for the results of `resultsKey` (the search that made them).
    // Kept in memory only: it is neither saved nor part of a bookmark.
    QString resultsKey;
    int scroll = 0;
    int current = -1;
    QVector<QPair<int, int>> selected;  // row ranges, good only for the list of that version
    quint64 version = 0;
    // The files in these rows, unless there are too many: files that come and go meanwhile put others there.
    QList<FileAt> files;
    bool filesKnown = false;
    FileAt currentFile;
};

// A bookmark saves a search and, as the owner of it chooses, more: which options are on or off, the filter, the
// columns, the sort, the view and the file list searched. What is not saved (-1, empty) is left as the window has it
// when the bookmark is opened. `state.query` is the search; the rest of `state` is only used by bookmarks saved
// before this (`legacy`), which restored all of it.
struct Bookmark {
    QString name;
    int kind = 0;            // native CSV Type: search 0, folder 1, separator 2
    TabState state;
    QString folder;  // "Work/Projects": the menu folders it is in; empty for the top level
    // Case, whole word, path, regular expressions, diacritics, prefix, suffix, ignore punctuation, ignore white-space:
    // 1 on, 0 off, -1 not saved.
    std::array<int, 9> modes = {-1, -1, -1, -1, -1, -1, -1, -1, -1};
    QString filterName;      // empty: not saved
    QList<int> columns;      // ResultModel columns in order; empty: not saved
    int sortColumn = -1;     // -1: not saved
    int sortOrder = 0;       // Qt::SortOrder
    int view = -1;           // 0 details, else a thumbnail size in pixels; -1: not saved
    QString fileList;        // a file list to search instead of the machine; empty: not saved
    bool etp = false;
    QString etpHost;
    int linkType = 0;         // native 0 drive, 1 share, 2 admin share, 3 FTP
    bool fileListLocal = false;  // go back to the machine's index (when there is no file list)
    QString macro;           // a word that, with a colon, stands for this search ("mymacro:")
    QString key;             // a shortcut that opens it, as portable text
    QString icon;            // a theme icon name for its menu entry
    bool legacy = false;
};

// "Work/Projects/Notes" as a folder ("Work/Projects") and a name ("Notes").
void splitBookmarkPath(const QString &path, QString *folder, QString *name);

// Where a key works: anywhere in the window, only while the result list has focus, or only in the search box.
enum class KeyScope { Global, ResultList, SearchEdit };
QString keyScopeName(KeyScope scope);

// One key and its scope. In text a Global key is bare ("Ctrl+W"); the others lead with the scope in brackets
// ("[Result List]Ctrl+C", "[Search Edit]Ctrl+Space").
struct KeyBinding {
    KeyScope scope = KeyScope::Global;
    QKeySequence key;
    QString text() const;
    static KeyBinding parse(const QString &text);
};

// A command a key can be given to: a menu entry.
struct CommandInfo {
    QString id;     // "File/New Tab": stable, saved in the settings
    QString title;  // what the menu says, without the mnemonic
    QStringList defaults;  // portable text of the shortcuts it has unless changed
};

// A filter: a name in the list beside the search box, and the search it adds.
struct Filter {
    QString name;
    QString query;
    // The key that picks this filter, as portable text ("Ctrl+Alt+A"); empty for none.
    QString key;
    // A word that, with a colon, stands for this filter's search wherever it is typed ("mymacro:").
    QString macro;
    // What the filter changes while it is in use (and puts back when another is chosen): columns added to the ones
    // shown, the sort (-1: none; with its order) and the view (-1: none, 0 details, else a thumbnail size in pixels).
    QList<int> columns;
    int sortColumn = -1;
    int sortOrder = 0;  // Qt::SortOrder
    int view = -1;
    // How the filter treats each search option: -1 as the toggle in the window says, 0 off, 1 on.
    int matchCase = -1, wholeWord = -1, matchPath = -1, regex = -1;
    // The same for diacritics, prefix, suffix, ignore punctuation and ignore white-space.
    std::array<int, 5> options = {-1, -1, -1, -1, -1};
    Filter() = default;
    Filter(QString n, QString q, QString k = QString()) : name(std::move(n)), query(std::move(q)), key(std::move(k)) {}
    bool operator==(const Filter &o) const {
        return name == o.name && query == o.query && key == o.key && macro == o.macro && columns == o.columns && sortColumn == o.sortColumn && sortOrder == o.sortOrder && view == o.view && matchCase == o.matchCase && wholeWord == o.wholeWord &&
               matchPath == o.matchPath && regex == o.regex && options == o.options;
    }
};

QList<Filter> defaultFilters();
QList<Bookmark> loadBookmarks();
void saveBookmarks(const QList<Bookmark> &bookmarks);
// Result omissions: files and folders hidden from the results without leaving the index. A path hides that file
// or folder and what is in it, an extension hides every file with it, a pattern is a path with wildcards (`*`, `?`).
struct Omission {
    // A Filter is a search ("ext:tmp", "size:>1gb"); its scope leaves out files and folders, only folders or only files.
    enum Kind { Path, Extension, Pattern, Filter, FolderPath, FilePath };
    enum Scope { FilesAndFolders, Folders, Files };
    int kind = Path;
    QString text;
    int scope = FilesAndFolders;  // used by a Filter
    qint64 added = 0;             // seconds since 1970; 0 until it is saved
    bool disabled = false;
    bool operator==(const Omission &o) const { return kind == o.kind && text == o.text && scope == o.scope; }
    // The search terms that leave this out ("" for one that cannot be written, such as a path with a quote).
    QString term() const;
    // Whether a filter can sit inside a group: a `<` or `>` that is not a comparison (`size:>1gb`) must pair up.
    static bool filterUsable(const QString &text);
};
QList<Omission> loadOmissions();
void saveOmissions(const QList<Omission> &omissions);
// The terms for all of them, each starting with a space.
QString omissionTerms(const QList<Omission> &omissions);

// How often each search was made and when last (seconds since 1970), kept beside the history list.
struct SearchStat {
    int count = 0;
    qint64 last = 0;
};
using SearchStats = QMap<QString, SearchStat>;
SearchStats loadSearchStats();
void saveSearchStats(const SearchStats &stats);
QStringList loadHistory();
void saveHistory(const QStringList &history);

class QSettings;

struct Options {
    enum SizeFormat { SizeKilobytes = 0, SizeAuto = 1, SizeBytes = 2, SizeMegabytes = 3 };
    enum ColorScheme { SchemeSystem = 0, SchemeLight = 1, SchemeDark = 2 };

    // General
    QString language = QStringLiteral("default");
    bool restoreTabs = true;
    // The key the user gave the desktop to bring the window up (as it was typed); empty if none. Kept so the
    // Options show it: the desktop owns the actual binding.
    QString globalHotkey;
    bool alwaysShowTabs = false;
    // Interface
    int colorScheme = SchemeSystem;
    bool alternateRows = true;
    bool showGrid = false;
    // Find Duplicates: lines between the groups (Everything's dupe_lines), and keeping the sort instead of sorting by the
    // property (dupe_keep_sort).
    bool dupeLines = true;
    bool dupeKeepSort = false;
    bool showStatusBar = true;
    bool showFilterBar = true;
    int rowHeight = 22;
    // The result list shows details (0) or thumbnails of this size in pixels, 32 to 256 in any step; the sizes of the
    // Medium, Large and Extra Large menu entries are in `ThumbnailPresets`. `lastThumbnailSize` is where a return from
    // details to thumbnails starts.
    int thumbnailSize = 0;
    int lastThumbnailSize = 64;
    static constexpr int ThumbnailPresets[4] = {0, 64, 128, 256};
    static constexpr int MinThumbnail = 32, MaxThumbnail = 256, ThumbnailStep = 16;
    // 0 for details, else the preset (1 to 3) the size is nearest to.
    int viewMode() const { return thumbnailSize <= 0 ? 0 : (thumbnailSize <= 96 ? 1 : (thumbnailSize <= 192 ? 2 : 3)); }
    int fontOffset = 0;  // points added to the default font size
    // Advanced tooltip settings. Zero delay/duration uses the native default.
    bool optionsTooltips = true, resultTooltips = true;
    // Everything's filelist_* settings, for the rows of an opened file list (which may name files not on this machine):
    // the Windows context menu, previews, icons read from the files themselves, thumbnails.
    bool fileListShellMenu = true, fileListPreview = true, fileListIcons = false, fileListThumbnails = false;
    int detailedResultTooltips = 1;  // 0 off, 1 icon, 2 icon/text, 3 name column, 4 item
    int tooltipInitialMs = 0, tooltipReshowMs = 0, tooltipDurationMs = 0;
    int resultTooltipInitialMs = 0, detailedTooltipInitialMs = 0;
    QString tooltipFontFamily;
    int tooltipTheme = 0;  // 0 default, 1 application, 2 system palette at startup
    QString tooltipBorderColor, tooltipBorderDarkColor, tooltipBackgroundColor, tooltipBackgroundDarkColor, tooltipForegroundColor, tooltipForegroundDarkColor;
    int tooltipFontPixels = 0, resultTooltipMaxWidth = 0;
    // Text colors by column and by name (resultcolors.h), as the JSON lists Everything keeps them in.
    QString columnColors, colorFilters;
    QStringList detailedTooltipProperties;
    // Search
    // Where the filter list sits: right of the search box (as in Everything) or left of it.
    bool filterBoxLeft = false;
    int searchDelayMs = 60;
    int refreshSeconds = 1;
    bool keepRunHistory = true;  // remember what is opened, for Run Count and Date Run
    // What one search may read from files (content:, hashes); the service lowers values above its ceilings.
    int readBudgetMb = 2048;  // in all
    int readSeconds = 15;
    int readFileMb = 64;      // of the start of each file, for content:
    int readPatternMb = 16;   // the same for regular expressions and whole words
    // Results
    int sizeFormat = SizeKilobytes;
    int dateFormat = 4;  // an index into dateFormats(): the system's
    bool thousands = true;
    // The filters, in the order they are listed
    QList<Filter> filters = defaultFilters();
    // Preview pane
    bool showPreview = false;
    int previewPosition = 0;  // 0: right of the list, 1: below it
    int previewTextKb = 64;   // how much of a text file is shown
    // View: the columns shown, as ResultModel::Column numbers, and the order of a new tab
    QList<int> columns = {0, 1, 2, 3};
    int sortColumn = 0;
    int sortOrder = 0;  // Qt::SortOrder
    // Keys the user changed: a command's id to its shortcuts in portable text, joined by ';' (empty: none).
    // A command that is not here keeps its default.
    QMap<QString, QString> shortcuts;
    // Fonts and colors, see look.h.
    Look::Map look;

    // Behavior switches, each with a place in the Options dialog (see `boolOptions`).
#ifdef Q_OS_WIN
    bool runInBackground = true;           // closing the window keeps the program running (on Windows it lives in the tray by default)
#else
    bool runInBackground = false;          // closing the window keeps the program running
#endif
    bool showTrayIcon = true;
    bool startOnLogin = false;
#ifdef Q_OS_WIN
    bool backslashPaths = true;      // Windows: show and copy paths with backslashes, as Everything does
#else
    bool backslashPaths = false;
#endif
    bool everythingIpc = false;      // Windows: answer the window messages programs written for Everything send
    bool pluginsEnabled = true;      // Windows: run the Everything plug-ins turned on below (decision 0005)
    QStringList pluginsOn;           // the plug-in DLLs turned on, as "file name|SHA-256"
    bool startMenuShortcut = false;  // a launcher in the applications menu of this user
    bool desktopShortcut = false;    // a launcher on the desktop
    bool folderContextMenu = false;  // Windows: "Search Everywhere..." in a folder's menu
    bool urlProtocol = false;        // Windows: es: URLs open Everywhere
    bool efuAssociation = false;     // Windows: .efu files open in Everywhere
    bool desktopSearch = false;      // Linux: KRunner and GNOME's overview show Everywhere's results
    bool checkUpdates = false;       // look for a newer release when the program starts
    bool historySuggestionsAlways = false; // suggestions drop down while typing (off: when asked for)
    int dragAction = 2;                    // files dragged onto a folder: 0 move, 1 copy, 2 as the desktop does (move on the same drive, copy to another)
    int splitColumns = 2;                  // the split view: panes side by side (1 to 3) ...
    int splitRows = 1;                     // ... and stacked in each column (1 or 2); 1 by 1 turns it off
    bool titleBarShowsTitle = false;       // the window title between the menus and the buttons, when the menu bar is the title bar
    bool menuBarInTitleBar = false;        // experimental: the menu bar doubles as the window's title bar (the window has no frame of its own)         // the menu bar doubles as the window's title bar (the window has no frame of its own)
    bool escapeCloses = false;             // Escape in an empty search box closes the window
    bool searchAsYouType = true;           // off: a search runs when Enter is pressed in the search box
    bool wholeFilenameWildcards = true;    // off: a wildcard may match anywhere in a name
    bool operatorWords = false;            // the words AND, OR and NOT are operators
    bool replaceSlashes = false;           // a slash in a search is read as a backslash
    int operatorPrecedence = 0;            // 0 OR > AND, 1 AND > OR
    bool selectSearchOnClick = false;
    bool focusSearchOnActivate = false;
    bool historyEnabled = true;
    bool hideResultsWhenEmpty = false;
    bool clearSelectionOnSearch = true;
    bool closeWindowOnOpen = false;
    bool quoteCopiedPaths = false;
    bool selectExtensionWhenRenaming = false;
    bool dateNewestFirst = true;
    bool sizeLargestFirst = true;
    bool fullRowSelect = true;
    int singleClickOpen = 0;              // 0 system, 1 single click, 2 double click
    int underlineTitles = 0;              // 0 system, 1 always, 2 never, 3 hover
    bool rowMouseover = false;
    bool highlightTerms = true;
    bool itemInStatusBar = true;
    bool menuHelpInStatusBar = true;
    bool totalSizeInStatusBar = true;
    bool searchTimeInStatusBar = true;
    bool openSearchesInTabs = false;       // a launch with a search opens it in a new tab
    bool switchToNewTabs = true;           // and goes to that tab
    bool singleClickTray = true;           // the tray icon opens the window with one click (off: two)
    bool newWindowFromTray = false;        // the tray icon opens a window of its own
    bool newWindowOnRun = false;           // running the program always opens a window of its own
    bool openPathOnPathClick = true;       // opening an item from its Path column opens the folder
    bool dragPathAsText = false;           // a drag from a Path cell carries the folder paths as text, not the files
    bool omitResultsOnStart = false;       // result omissions are on in a new window
    bool autoScrollDrag = true;            // dragging outside the list scrolls it
    // The rest of the same group.
    QString hotkeyNewWindow, hotkeyToggle;  // the keys the desktop is asked to give: a new window, and show or hide the window (globalHotkey shows it)
    QString homeSearch;                    // what a new tab starts with
    QMap<QString, QString> customCommands;  // "Custom Open 1" or "Custom Verb 3" to the command it runs; %1 is the full path
    // What the result list's context menu shows, by item name (see `contextItems`): 1 show, 2 show when Shift is down, 3 do not show.
    // An item that is not here uses its default.
    QMap<QString, int> contextShow;
    struct ContextItem {
        const char *name;
        int defaultShow;   // 1 show, 2 show when Shift is down
        bool hasCommand;   // a command of its own may replace what the item does (%1 is the full path)
    };
    // The items of the context menu in E0's order (Options > Context Menu).
    static const QList<ContextItem> &contextItems();
    // What a new tab does with each matching rule: 0 keeps the tab it was made from, 1 on, 2 off. In the order
    // case, whole word, path, regular expressions, diacritics, prefix, suffix, punctuation, white-space.
    QList<int> homeRules = QList<int>(9, 0);
    QString homeFilter;                    // a filter's name for a new tab; empty: the first filter
    // Home: each of these can be "(Use last value)": what the tab or window had before.
    bool homeSearchLast = false;           // a new tab starts with the search it was made from (off: homeSearch)
    bool homeFilterLast = true;            // off: homeFilter
    bool homeColumnsLast = true;           // off: homeColumns
    QList<int> homeColumns = {0, 1, 2, 3};
    bool homeSortLast = true;              // off: sortColumn and sortOrder below
    int homeView = -1;                     // -1 last, 0 details, else the thumbnail size
    int homeIndex = -1;                    // -1 last, 0 the local database, 1 the file list homeFileList, 2 the ETP server homeEtpServer
    QString homeFileList;
    QString homeEtpServer;                 // with homeIndex 2: [user[:password]@]host[:port]
    int homeLinkType = 0;                  // with homeIndex 2: EtpConnection::linkType (0 FTP, 1 drive, 2 share, 3 admin share links)
    QString externalFileManager;           // opens folders instead of the desktop's file manager; $path is the folder
    QString titleFormat = QStringLiteral("$s?{$s - }Everywhere");  // the window title, with $s $t $v $i $o $x $y $z
    // The status bar's text with nothing selected, with several items selected and with one (see `statusValues`).
    QString statusFormat = QStringLiteral("$o items");
    QString statusSelectionFormat = QStringLiteral("$o items   |   $x items selected");
    QString statusItemFormat = QStringLiteral("$o items   |   Size: $s   |   Date Modified: $m   |   Path: $p");
    QString customDateFormat;              // a Qt date format; empty uses the list above
    QString fontFamily;                    // empty: the system's
    int sizeStandard = 0;                  // 0 JEDEC (1 KB = 1024 bytes), 1 IEC (KiB), 2 metric (1 kB = 1000 bytes)
    // Everything's hidden settings that are worth having (#147). They have no control of their own: Options > Advanced lists
    // and changes them, and the import reads them.
    bool toggleFromTray = false;           // a click on the tray icon hides a window that is showing
    bool copyFolderSlash = false;          // the copied path of a folder ends in a separator
    bool resetScrollOnSearch = true;       // a new search shows the start of the list
    int openManyWarning = 32;              // opening more items than this asks first; 0 never asks
    int sizeAlign = 3, dateAlign = 1;      // 0 with the language, 1 left, 2 right, 3 against the language
    int wrapFocus = 0;                     // Up on the first result and Down on the last: 0 stay, 1 wrap around, 2 go to the search box
    int pasteLines = 1;                    // lines pasted in the search box: 0 all of them (spaces), 1 any of them (|)
    // And those of #167, which Everything has since 1.5.
    bool closeOnDeactivate = false;        // the window closes when another program's gets the focus
    bool dupeGroupColors = false;          // each group of duplicates has a color behind it
    bool tabsInsertAfterCurrent = false;   // a new tab goes beside the current one, not to the end
    bool tabsCloseWindowWithLast = false;  // closing the last tab closes the window; else it is cleared
    bool tabsDoubleClickClose = false;     // a double click on a tab closes it
    bool middleClickOpensPath = false;     // a middle click on a result opens its folder
    bool sizeCeil = true;                  // sizes in whole KB or MB are rounded up; else down
    bool efuFolderSlash = false, tsvFolderSlash = false, txtFolderSlash = false;  // exported folders end in a separator
    int searchEnter = 1;                   // Enter in the search box, in Everything's numbers: 0 nothing, 1 to the list, 3 the top result on screen, 4 the first, 5 the last, 6 select the text, 7 search again
    QString durationFormat;                // d h m s with their digits, SSS, [h] for all the hours; empty: h:mm:ss
    QString previewExcludeFiles, previewExcludeFolders, thumbnailExcludeFiles, thumbnailExcludeFolders;  // separated by ;
    int uiScalePercent = 100;              // takes effect at the next start
    int historyKeep = 1000;                // most searches remembered (no control: the days below decide)
    bool historyDaysOn = false;            // forget searches older than historyDays
    int historyDays = 90;
    bool runHistoryDaysOn = false;         // forget what was run longer ago than runHistoryDays
    int runHistoryDays = 90;
    int historySort = 0;                   // the order of suggestions: 0 date searched, 1 search count, 2 search

    struct BoolOption {
        const char *key;
        bool Options::*member;
        const char *page;  // general, search, results
        const char *label;
        const char *tip;
        bool inverted = false;  // the caption describes the opposite of the stored value
    };
    static const QList<BoolOption> &boolOptions();

    static Options load();
    static Options loadFrom(QSettings &settings);
    void save() const;
    void saveTo(QSettings &settings) const;
    // These, with what is other in `to` than in `from`; without `ofWindow` not what is of one window, as its columns, its
    // order and its preview.
    Options withChanges(const Options &from, const Options &to, bool ofWindow = false) const;

    // The date formats on offer, for display, and the pattern of one (empty: the system's short format).
    static QStringList dateFormatNames();
    static QString dateFormatPattern(int index);
    bool operator==(const Options &o) const;
};
