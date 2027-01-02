// The window test, part 7: what a screen reader is told (#140). Every control that takes the keyboard has a name, in
// the window, its sidebars, every Options page and the dialogs, and the result list reads name, folder and column. And each
// name of Everything.ini that Import Everything Settings reads (#116).
#include <QProgressBar>
#include <QLocalSocket>
#include <QLocalServer>
#include <thread>
#include <utility>
#include <random>
#include <algorithm>
#include <vector>
#include <atomic>
#include "menustatus.h"
#include "resultsaccessible.h"
#include "../serviceworker.h"
#include "indexpages.h"
#include "windowsproperties.h"
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QButtonGroup>
#include <QKeySequenceEdit>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QTextEdit>
#include <QAbstractSlider>
#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QAbstractTableModel>
#include <QAction>
#include <QBuffer>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QContextMenuEvent>
#include <QFormLayout>
#include <QMenuBar>
#include <QMenu>
#include <QCheckBox>
#include <QSpinBox>
#include <QListWidget>
#include <QShortcutEvent>
#include <QDateTimeEdit>
#include <QEventLoop>
#include <QFileSystemModel>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QStyleOptionComboBox>
#include <QStatusBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTabBar>
#include <QTableView>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeView>
#include <QSystemTrayIcon>
#include <QDesktopServices>
#include <QMimeData>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QThread>
#include <QTimeZone>
#include <QTimer>
#ifdef Q_OS_LINUX
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QProcess>
#include <QStandardPaths>
#endif
#include <cstdio>
#include <QtEndian>
#include <QElapsedTimer>
#include <functional>
#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif
#include "../thumbnails.h"

#include "tooltips.h"
#include "../files.h"
#include "../previewpane.h"
#include "advancedsearch.h"
#include "bookmarkeditor.h"
#include "bookmarksdialog.h"
#include "choices.h"
#include "editdialogs.h"
#include "filtereditor.h"
#include "i18n.h"
#include "filtersdialog.h"
#include "historydialog.h"
#include "importdialog.h"
#include "importer.h"
#include "look.h"
#include "mainwindow.h"
#include "splitview.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "protocol.h"
#include "resultcolors.h"
#include "resultmodel.h"
#include "resultsexport.h"
#include "fileicons.h"
#include "shellmenu.h"
#include "toolsdialogs.h"
#include "windowtest_p.h"

namespace {
QString spokenName(QWidget *widget) {
    QAccessibleInterface *read = QAccessible::queryAccessibleInterface(widget);
    const QString name = read ? read->text(QAccessible::Name).trimmed() : QString();
    // Qt says the title of the group around a control that has no name of its own.
    const auto *group = qobject_cast<const QGroupBox *>(widget->parentWidget());
    if (!group || !widget->accessibleName().isEmpty() || qobject_cast<const QAbstractButton *>(widget)) return name;
    for (const QLabel *label : group->findChildren<QLabel *>(Qt::FindDirectChildrenOnly))
        if (label->buddy() == widget) return name;
    return {};
}

// A part of another control (the field of a spin box or an editable box, a list's viewport and corner), which is read as that control.
bool isPart(const QWidget *widget) {
    const QWidget *parent = widget->parentWidget();
    if (qobject_cast<const QAbstractSpinBox *>(parent) || qobject_cast<const QComboBox *>(parent)) return true;
    if (qobject_cast<const QScrollBar *>(widget) || qobject_cast<const QHeaderView *>(widget)) return true;
    for (; parent; parent = parent->parentWidget()) {
        if (parent->inherits("QComboBoxPrivateContainer") || parent->inherits("QCalendarWidget")) return true;
        if (parent->isWindow()) break;
    }
    if (const auto *area = qobject_cast<const QAbstractScrollArea *>(widget->parentWidget()))
        return area->viewport() == widget || widget->inherits("QTableCornerButton");
    // A scroll area that only holds a page takes the focus to be scrolled; its page's controls are what is read.
    return widget->inherits("QScrollArea");
}

QString described(const QWidget *widget) {
    QString path;
    for (const QWidget *at = widget; at; at = at->parentWidget()) {
        path.prepend(QLatin1String(at->metaObject()->className()) + (at->objectName().isEmpty() ? QString() : QLatin1Char('#') + at->objectName()) +
                     (path.isEmpty() ? QString() : QStringLiteral(" > ")));
        if (at->isWindow()) break;
    }
    return path;
}

struct Audit {
    int controls = 0, unnamed = 0, unreachable = 0;
    void window(QWidget *top, const char *what) {
        const int before = controls;
        for (QWidget *widget : top->findChildren<QWidget *>()) {
            const auto *button = qobject_cast<const QAbstractButton *>(widget);
            if ((widget->focusPolicy() == Qt::NoFocus && !button) || isPart(widget)) continue;
            // Qt's own buttons that take no keyboard: each does what a key or a menu command does (clear the text, close
            // a tab, the menus that do not fit, a sidebar's own title).
            if (widget->focusPolicy() == Qt::NoFocus && (widget->inherits("QLineEditIconButton") || qobject_cast<const QTabBar *>(widget->parentWidget()) ||
                                                         widget->inherits("QDockWidgetTitleButton") || widget->objectName() == QLatin1String("qt_menubar_ext_button")))
                continue;
            // The preview's details, whose text can be selected, while there is nothing in them: there is nothing to read.
            if (const auto *label = qobject_cast<const QLabel *>(widget); label && label->text().isEmpty()) continue;
            ++controls;
            if (spokenName(widget).isEmpty()) {
                ++unnamed;
                std::printf("  no name, %s: %s, tooltip \"%s\", text \"%s\"\n", what, qPrintable(described(widget)), qPrintable(widget->toolTip()),
                            qPrintable(widget->property("text").toString().left(40)));
            }
            // The buttons drawn in the title bar have the window menu.
            if (button && widget->focusPolicy() == Qt::NoFocus && !widget->inherits("TitleButton")) {
                ++unreachable;
                std::printf("  not reached by the keyboard, %s: %s\n", what, qPrintable(described(widget)));
            }
        }
        if (controls == before) std::printf("  nothing to read in %s\n", what);
    }
};
}

// Qt's own test code uses this to send a key through the shortcuts, as the keyboard would.
extern Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject *o, ulong timestamp, int k, Qt::KeyboardModifiers mods, const QString &text, bool autorep, ushort count);

void section73(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    Audit main;
    main.window(&window, "window");
    std::printf("  window: %d controls\n", main.controls);
    check(main.controls > 10 && main.unnamed == 0, "every control of the window has a name for a screen reader");
    check(main.unreachable == 0, "and every button of the window is reached by the keyboard");

    Audit options;
    {
        OptionsDialog dialog(Options(), ctx.socket);
        options.window(&dialog, "Options");
    }
    std::printf("  Options: %d controls\n", options.controls);
    check(options.controls > 200 && options.unnamed == 0, "every control of the Options pages has a name for a screen reader");

    Audit dialogs;
    const auto audit = [&dialogs](QWidget &&dialog, const char *what) { dialogs.window(&dialog, what); };
    audit(AdvancedSearchDialog({QStringLiteral("Everything"), QStringLiteral("Audio")}, 0), "Advanced Search");
    audit(BookmarkEditor(Bookmark(), {}, {}), "Edit Bookmark");
    audit(BookmarksDialog({}), "Organize Bookmarks");
    audit(FilterEditor(Filter()), "Edit Filter");
    audit(FiltersDialog({}), "Organize Filters");
    audit(HistoryDialog({QStringLiteral("a")}, {}, true), "Organize Search History");
    audit(OmissionsDialog({}), "Organize Omissions");
    audit(ImportDialog(Options(), {}), "Import Everything Settings");
    audit(GoToDialog(10), "Go To");
    audit(UndoHistoryDialog({}), "Undo History");
    audit(SetFileTimeDialog(), "Set File Time");
    audit(PresetsDialog({}), "Organize Presets");
    audit(AdvancedSortDialog({{0, QStringLiteral("Name")}}, {}), "Advanced Sort");
    audit(SelectPropertyDialog(Choices::propertyRows(), ResultModel::Name), "Select Property");
    audit(AdvancedRenameDialog({QStringLiteral("/a/b.txt")}, false, QStringLiteral("Advanced Rename"), QStringLiteral("test")), "Advanced Rename");
    audit(DebugConsole(), "Debug Console");
    audit(StatisticsDialog(QStringLiteral("a")), "Index Statistics");
    audit(SettingsTransferDialog(), "Export Settings");
    audit(FileListEditor(), "File List Editor");
    audit(RunHistoryDialog(QString(), {}), "Run History");
    audit(IndexJournalDialog(ctx.socket), "Index Journal");
    std::printf("  dialogs: %d controls\n", dialogs.controls);
    check(dialogs.controls > 100 && dialogs.unnamed == 0, "every control of the dialogs has a name for a screen reader");

    // The result list: the name is read with its folder, any other cell under the name of its column.
    window.setQuery(QStringLiteral("ext:rs"));
    ctx.settle([&] { window.runSearch(); });
    const ev::Row *row = ctx.model->waitForRow(0);
    const QString name = row ? QString::fromUtf8(row->name()) : QString(), folder = row ? ctx.model->index(0, ResultModel::Path).data().toString() : QString();
    QAccessibleInterface *list = QAccessible::queryAccessibleInterface(ctx.view);
    QAccessibleTableInterface *cells = list ? list->tableInterface() : nullptr;
    const auto cell = [&](int column) { return cells ? cells->cellAt(0, column) : nullptr; };
    QAccessibleInterface *first = cell(ResultModel::Name), *second = cell(ResultModel::Size);
    const QString readName = first ? first->text(QAccessible::Name) : QString(), readFolder = first ? first->text(QAccessible::Description) : QString();
    const QString readSize = second ? second->text(QAccessible::Description) : QString();
    if (readName != name || readFolder != folder) std::printf("  read \"%s\", \"%s\"\n", qPrintable(readName), qPrintable(readFolder));
    check(!name.isEmpty() && readName == name && readFolder == folder, "a result is read by its name, then its folder");
    check(cells && cells->columnDescription(ResultModel::Size) == ctx.model->headerData(ResultModel::Size, Qt::Horizontal, Qt::DisplayRole).toString() &&
              readSize == ctx.model->headerData(ResultModel::Size, Qt::Horizontal, Qt::DisplayRole).toString(),
          "and any other cell with the name of its column");
}

// Import Everything Settings (#116): every name of Everything.ini the importer reads, on its own, changes the setting it
// stands for and no other. A line for each name: tools/parity_checks.jsonl ties the matrix's `ini:` rows to them.
void section74(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    std::printf("Everything.ini, name by name\n");
    QTemporaryDir folder;
    const Options before;
    const auto read = [&](const QString &lines) {
        QFile file(folder.filePath(QStringLiteral("Everything.ini")));
        if (file.open(QIODevice::WriteOnly)) file.write("[Everything]\nwindow_wide=900\nwindow_high=700\n" + lines.toUtf8());
        file.close();
        return Importer::plan({folder.path()}, {}, before, ctx.window.commands());
    };
    const auto one = [&](const QString &name, const QString &lines, const auto &change) {
        Options want = before;
        change(want);
        check(!(want == before) && read(lines).options == want, qPrintable(QStringLiteral("Everything.ini: %1 is imported").arg(name)));
    };
    const struct { const char *name; bool Options::*member; bool inverted; } flags[] = {
        {"run_in_background", &Options::runInBackground, false},
        {"show_tray_icon", &Options::showTrayIcon, false},
        {"check_for_updates_on_startup", &Options::checkUpdates, false},
        {"allow_multiple_windows", &Options::newWindowOnRun, false},
        {"allow_multiple_windows_from_tray", &Options::newWindowFromTray, false},
        {"search_history_enabled", &Options::historyEnabled, false},
        {"run_history_enabled", &Options::keepRunHistory, false},
        {"search_history_always_suggest", &Options::historySuggestionsAlways, false},
        {"search_history_keep_forever", &Options::historyDaysOn, true},
        {"run_history_keep_forever", &Options::runHistoryDaysOn, true},
        {"focus_search_on_activate", &Options::focusSearchOnActivate, false},
        {"full_row_select", &Options::fullRowSelect, false},
        {"date_descending_first", &Options::dateNewestFirst, false},
        {"size_descending_first", &Options::sizeLargestFirst, false},
        {"double_click_path", &Options::openPathOnPathClick, false},
        {"auto_scroll_view", &Options::autoScrollDrag, false},
        {"show_size_in_statusbar", &Options::totalSizeInStatusBar, false},
        {"search_as_you_type", &Options::searchAsYouType, false},
        {"convert_forward_slash_to_backslash", &Options::replaceSlashes, false},
        {"match_whole_filename_when_using_wildcards", &Options::wholeFilenameWildcards, false},
        {"allow_literal_operators", &Options::operatorWords, false},
        {"status_bar_visible", &Options::showStatusBar, false},
        {"filters_visible", &Options::showFilterBar, false},
        {"filters_right_align", &Options::filterBoxLeft, true},
        {"preview_visible", &Options::showPreview, false},
        {"alternate_row_color", &Options::alternateRows, false},
        {"show_mouseover", &Options::rowMouseover, false},
        {"show_highlighted_search_terms", &Options::highlightTerms, false},
        {"single_click_tray", &Options::singleClickTray, false},
        {"clear_selection_on_search", &Options::clearSelectionOnSearch, false},
        {"show_selected_item_in_statusbar", &Options::itemInStatusBar, false},
        {"double_quote_copy_as_path", &Options::quoteCopiedPaths, false},
        {"rename_select_filepart_only", &Options::selectExtensionWhenRenaming, true},
        {"select_search_on_mouse_click", &Options::selectSearchOnClick, false},
        {"hide_empty_search_results", &Options::hideResultsWhenEmpty, false},
        {"close_on_execute", &Options::closeWindowOnOpen, false},
        {"toggle_window_from_tray_icon", &Options::toggleFromTray, false}, {"copy_path_folder_append_backslash", &Options::copyFolderSlash, false},
        {"reset_vscroll_on_search", &Options::resetScrollOnSearch, false},
        {"close_on_deactivate", &Options::closeOnDeactivate, false}, {"dupe_group_colors", &Options::dupeGroupColors, false},
        {"tabs_insert_after_current", &Options::tabsInsertAfterCurrent, false}, {"tabs_close_window_with_last_tab", &Options::tabsCloseWindowWithLast, false},
        {"tabs_double_click_action", &Options::tabsDoubleClickClose, false}, {"size_ceil", &Options::sizeCeil, false},
        {"efu_folder_append_path_separator", &Options::efuFolderSlash, false}, {"tsv_folder_append_path_separator", &Options::tsvFolderSlash, false},
        {"txt_folder_append_path_separator", &Options::txtFolderSlash, false},
        {"tooltips", &Options::optionsTooltips, false},
        {"listview_tooltips", &Options::resultTooltips, false},
    };
    for (const auto &flag : flags) {
        const bool now = before.*flag.member;
        one(QString::fromLatin1(flag.name), QStringLiteral("%1=%2\n").arg(QString::fromLatin1(flag.name)).arg(now == flag.inverted ? 1 : 0), [&](Options &o) { o.*flag.member = !now; });
    }
    const struct { const char *name; int Options::*member; int native, here; } numbers[] = {
        {"single_click_open", &Options::singleClickOpen, 1, 1}, {"underline_icon_titles", &Options::underlineTitles, 3, 3},
        {"operator_precedence", &Options::operatorPrecedence, 1, 1}, {"search_history_days_to_keep", &Options::historyDays, 30, 30},
        {"run_history_days_to_keep", &Options::runHistoryDays, 31, 31}, {"size_format", &Options::sizeFormat, 3, Options::SizeMegabytes},
        {"show_detailed_listview_tooltips", &Options::detailedResultTooltips, 4, 4},
        {"open_many_files_warning_threshold", &Options::openManyWarning, 5, 5}, {"size_align", &Options::sizeAlign, 1, 1},
        {"date_time_align", &Options::dateAlign, 2, 2}, {"wrap_focus", &Options::wrapFocus, 2, 2}, {"paste_new_line_op", &Options::pasteLines, 0, 0},
        {"search_history_suggestion_sort", &Options::historySort, 0, 2}, {"search_edit_enter_action", &Options::searchEnter, 6, 6},
    };
    for (const auto &number : numbers)
        one(QString::fromLatin1(number.name), QStringLiteral("%1=%2\n").arg(QString::fromLatin1(number.name)).arg(number.native), [&](Options &o) { o.*number.member = number.here; });
    const struct { const char *name; QString Options::*member; } texts[] = {
        {"window_title_format", &Options::titleFormat}, {"statusbar_selected_item_format", &Options::statusItemFormat},
        {"date_format", &Options::customDateFormat}, {"time_format", &Options::customDateFormat}, {"duration_format", &Options::durationFormat},
        {"preview_exclude_files", &Options::previewExcludeFiles}, {"preview_exclude_folders", &Options::previewExcludeFolders},
        {"thumbnail_exclude_files", &Options::thumbnailExcludeFiles}, {"thumbnail_exclude_folders", &Options::thumbnailExcludeFolders},
    };
    for (const auto &text : texts)
        one(QString::fromLatin1(text.name), QStringLiteral("%1=yyyy $s\n").arg(QString::fromLatin1(text.name)), [&](Options &o) { o.*text.member = QStringLiteral("yyyy $s"); });
    const struct { const char *name; QString Options::*member; } hotkeys[] = {
        {"new_window_key", &Options::hotkeyNewWindow}, {"show_window_key", &Options::globalHotkey}, {"toggle_window_key", &Options::hotkeyToggle},
    };
    for (const auto &hotkey : hotkeys)
        one(QString::fromLatin1(hotkey.name), QStringLiteral("%1=1914\n").arg(QString::fromLatin1(hotkey.name)), [&](Options &o) { o.*hotkey.member = QStringLiteral("Ctrl+Alt+Shift+F11"); });
    one(QStringLiteral("mbutton_action"), QStringLiteral("mbutton_action=3\n"), [](Options &o) { o.middleClickOpensPath = true; });
    check(read(QStringLiteral("mbutton_action=1\nsearch_edit_enter_action=2\nsize_ceil=1\nnew_window_key=0\nshow_window_key=0\ntoggle_window_key=0\nopen_many_files_warning_threshold=32\nsize_align=3\ndate_time_align=1\npaste_new_line_op=1\n")).settingsChanged == 0,
          "Everything.ini: the defaults of the hidden settings change nothing");
    const auto thumbnails = [](Options &o) { o.thumbnailSize = o.lastThumbnailSize = 96; };
    one(QStringLiteral("view"), QStringLiteral("view=1\nthumbnail_size=96\n"), thumbnails);
    one(QStringLiteral("thumbnail_size"), QStringLiteral("view=1\nthumbnail_size=96\n"), thumbnails);
    for (const auto &[name, item] : {std::pair{"show_copy_name", "Copy Name"}, std::pair{"show_copy_path", "Copy Path"}, std::pair{"show_copy_full_name", "Copy Full Path"}, std::pair{"show_open_path", "Open Path"}})
        one(QString::fromLatin1(name), QStringLiteral("%1=0\n").arg(QString::fromLatin1(name)), [&](Options &o) { o.contextShow.insert(QString::fromLatin1(item), 3); });
    check(read(QStringLiteral("show_copy_name=3\nshow_copy_path=3\nshow_open_path=2\n")).options.contextShow == QMap<QString, int>{{QStringLiteral("Copy Name"), 2}},
          "Everything.ini: a menu item for Shift only, and the defaults, are read as such");

    // Columns: what is shown by default is Name, Path, Size and Date Modified.
    const struct { const char *name; int column; } columns[] = {
        {"extension", ResultModel::Extension}, {"type", ResultModel::Type}, {"creation_time", ResultModel::Created}, {"date_accessed", ResultModel::Accessed},
        {"attribute", ResultModel::Attributes}, {"file_list_filename", ResultModel::FileListFilename}, {"date_run", ResultModel::DateRun}, {"run_count", ResultModel::RunCount},
        {"date_recently_changed", ResultModel::RecentlyChanged}, {"path", ResultModel::Path}, {"size", ResultModel::Size}, {"last_write_time", ResultModel::Modified},
    };
    for (const auto &column : columns) {
        const QString name = QString::fromLatin1(column.name);
        const bool now = before.columns.contains(column.column);
        one(name + QStringLiteral("_column_visible"), QStringLiteral("%1_column_visible=%2\n").arg(name).arg(now ? 0 : 1), [&](Options &o) {
            if (now) o.columns.removeAll(column.column);
            else o.columns.append(column.column);
        });
    }

    // Fonts (pixels there, points here) and colors, which are for the light theme.
    for (const auto &[name, part] : {std::pair{"result_list", "list"}, std::pair{"search_edit", "search"}, std::pair{"status_bar", "status"}, std::pair{"header", "header"}}) {
        const QString key = Look::key(QStringLiteral("light"), QString::fromLatin1(part), QStringLiteral("font"), QStringLiteral("face")), native = QString::fromLatin1(name) + QStringLiteral("_font");
        one(native, native + QStringLiteral("=DejaVu Sans\n"), [&](Options &o) { o.look.insert(key, QStringLiteral("DejaVu Sans|0")); });
        one(native + QStringLiteral("_size"), native + QStringLiteral("_size=16\n"), [&](Options &o) { o.look.insert(key, QStringLiteral("|12")); });
    }
    for (const auto &[name, state] : {std::pair{"normal", "normal"}, std::pair{"highlighted", "terms"}, std::pair{"selected", "selected"}, std::pair{"selected_inactive", "inactive"},
                                      std::pair{"mouseover", "mouseover"}, std::pair{"alternate_row", "alternate"}, std::pair{"current_sort", "sort"}}) {
        for (const auto &[suffix, prop, native, here] : {std::tuple{"_foreground_color", "fg", "#12AB34", "#12ab34"}, std::tuple{"_background_color", "bg", "#0F0E0D", "#0f0e0d"}, std::tuple{"_bold", "bold", "2", "1"}}) {
            const QString key = QString::fromLatin1(name) + QString::fromLatin1(suffix);
            one(key, key + QLatin1Char('=') + QString::fromLatin1(native) + QLatin1Char('\n'), [&](Options &o) {
                o.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("list"), QString::fromLatin1(state), QString::fromLatin1(prop)), QString::fromLatin1(here));
            });
        }
    }
    check(read(QStringLiteral("normal_bold=1\nselected_background_color=\nresult_list_font=\nresult_list_font_size=0\n")).settingsChanged == 0,
          "Everything.ini: default styles, colors and fonts change nothing");
    for (const char *name : {"window_wide", "window_high"})
        check(read(QString()).windowSize == QSize(900, 700), qPrintable(QStringLiteral("Everything.ini: %1 is imported").arg(QString::fromLatin1(name))));

    // Keys: Ctrl+Alt+Shift+F11 on each command, which must be one the window has.
    for (const auto &[name, id] : Importer::nativeCommandKeys()) {
        const QString key = QString::fromLatin1(name), command = QString::fromLatin1(id);
        const QList<CommandInfo> commands = ctx.window.commands();
        const bool known = std::any_of(commands.begin(), commands.end(), [&](const CommandInfo &c) { return c.id == command; });
        const Importer::Plan plan = read(key + QStringLiteral("=1914\n"));
        check(known && plan.keysChanged == 1 && plan.options.shortcuts == QMap<QString, QString>{{command, QStringLiteral("Ctrl+Alt+Shift+F11")}},
              qPrintable(QStringLiteral("Everything.ini: %1 is imported").arg(key)));
    }
}

// On top "While Searching" makes the window anew. A page that is not here is asked for while the list is painted, and doing it
// then took the surface away from under the painting: a crash the random test found.
static void onTopWhilePainting(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    window.show();
    window.setQuery(QStringLiteral("file:"));
    ctx.settle([&] { window.runSearch(); });
    const auto mode = [&](const char *title) {
        for (QAction *a : window.findChildren<QAction *>())
            if (a->text() == QLatin1String(title)) return a->trigger();
    };
    mode("While &Searching");
    window.model()->behaveAsIfSlow();
    int asked = 0, anew = 0;
    const auto pause = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto c = QObject::connect(window.model(), &ResultModel::loadingChanged, &window, [&](bool loading) {
        if (!loading || !ctx.view->viewport()->testAttribute(Qt::WA_WState_InPaintEvent)) return;
        ++asked;
        anew += window.windowFlags().testFlag(Qt::WindowStaysOnTopHint);
    });
    for (int i = 1; i <= 5; ++i) {
        ctx.view->verticalScrollBar()->setValue(ctx.view->verticalScrollBar()->maximum() / 7 * i);
        ctx.view->viewport()->repaint();
        for (int wait = 0; wait < 40 && window.model()->isLoading(); ++wait) pause(25);
        pause(50);
    }
    QObject::disconnect(c);
    std::printf("  a page asked for while painting %d times, the window made anew under it %d times\n", asked, anew);
    ctx.check(asked > 0 && anew == 0, "a window on top while searching is not made anew while it is painted");
    window.model()->behaveAsIfSlow(false);
    // Rows are asked for at once, but not at any price: the program once stood still behind a worker that waited itself.
    int missing = window.model()->rowCount() - 1;
    while (missing > 0 && window.model()->loadedRow(missing)) --missing;
    window.model()->holdWorker(3000);
    QElapsedTimer still;
    still.start();
    const bool there = window.model()->row(missing);
    ctx.check(missing > 0 && !there && still.elapsed() < 1000, "a row is not waited for when the service does not answer");
    ctx.check(window.model()->waitForRow(missing), "and comes once it does");
    mode("&Never");
    window.setQuery(QString());
    ctx.settle([&] { window.runSearch(); });
}

// Every column with an order of its own is sorted by the backend: it knows the code the window sends for each.
void section75(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    window.setQuery(QStringLiteral("ext:pdf;mp3;jpg;png;mp4;exe;docx"));
    ctx.settle([&] { window.runSearch(); });
    QStringList failed;
    int sorted = 0;
    QString problem;  // of the last answer: `settle` searches again when the service was too busy
    for (int column = 0; column < ResultModel::ColumnCount; ++column) {
        if (ResultModel::isWindowsPropertyColumn(column) || ResultModel::sortKeyOf(column) == ev::SortNone) continue;
        const auto c = QObject::connect(window.model(), &ResultModel::searchFinished, &window, [&](bool ok, const QString &error, qint64) {
            problem = ok ? QString() : error;
        });
        ctx.settle([&] { window.sortBy(column); });
        QObject::disconnect(c);
        if (!problem.isEmpty()) failed << ResultModel::columnTitle(column) + QStringLiteral(": ") + problem;
        ++sorted;
    }
    if (!failed.isEmpty()) std::printf("  sorts refused: %s\n", qPrintable(failed.join(QStringLiteral("; "))));
    std::printf("  %d columns sorted\n", sorted);
    check(sorted > 40 && failed.isEmpty(), "the backend sorts by every column that has an order");
    ctx.settle([&] { window.sortBy(ResultModel::Name); });
    onTopWhilePainting(ctx);
}

// Text colors by column and by name, in both themes, in Options, in the settings and from an Everything.ini.
void section76(WindowTestContext &ctx) {
    using namespace ResultColors;
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    const Options before = window.options();
    std::printf("Column colors and color filters\n");
    const auto color = [](const QString &pattern, const QString &path, bool folder = false) {
        return Matcher({ResultColors::Filter{pattern, true, true, QStringLiteral("#112233"), QString()}}, false).color(path, folder).isValid();
    };
    check(color("*.EXE", "/a/b.exe") && !color("*.exe", "/a/b.exe.txt") && color("b?.txt", "/a/b1.txt") && !color("b", "/a/bc"), "a color filter is compared with the whole name");
    check(color("/a/*", "/a/b") && !color("/a/*", "/a/b/c") && color("/a/**", "/a/b/c") && !color("/a/**", "/ab/c") && color("/a/b", "/a/b"),
          "a color filter with a separator is compared with the whole path");
    check(color("C:\\Windows\\**", "C:/windows/system32/a.dll") && !color("C:\\Windows\\*", "C:/windows/system32/a.dll"), "a color filter from Windows has its own separator");
    check(color("regex:^b\\d+\\.txt$", "/a/b12.txt") && !color("regex:^b$", "/a/b12.txt") && color("regex:^/a/", "/a/b12.txt") && !color("regex:(", "/a/("),
          "a color filter can be a regular expression, and a wrong one matches nothing");
    const QList<ResultColors::Filter> both = {{"*.txt", true, false, "#010203", QString()}, {"*", true, true, "#040506", "#070809"}};
    check(Matcher(both, false).color("/a.txt", false) == QColor("#010203") && Matcher(both, false).color("/a.txt", true) == QColor("#040506") &&
              Matcher(both, true).color("/a.txt", false) == QColor("#070809"),
          "the first color filter that matches, has the theme's color and is for the kind of entry counts");
    check(columnOf("Date-Modified") == ResultModel::Modified && columnOf("dm") == ResultModel::Modified && columnOf("size") == ResultModel::Size && columnOf("no such") < 0,
          "a column color names its column as Everything does");

    // In the results.
    window.setQuery(QStringLiteral("file: ext:pdf;mp3;jpg;png;mp4;txt"));
    ctx.settle([&] { window.runSearch(); });
    const auto ink = [&](int row, int column) { return window.model()->index(row, column).data(Qt::ForegroundRole).value<QBrush>().color(); };
    const auto plainInk = [&](int row, int column) { return !window.model()->index(row, column).data(Qt::ForegroundRole).isValid(); };
    const ev::Row *first = window.model()->loadedRow(0), *second = window.model()->loadedRow(1);
    check(first && second, "there are results to color");
    if (first && second) {
        const QString path = ev::decodePath(first->path);
        Options o = before;
        o.colorScheme = 1;
        o.look.clear();
        o.columnColors = toJson(QList<ColumnColor>{{"Size", "#00aaaa", "#00ffff", 1}, {"Date Modified", "#aa00aa", QString(), -1}, {"Size", "#000001", "#000001", 0}});
        o.colorFilters = toJson(QList<ResultColors::Filter>{{path, true, false, "#bb0000", "#ff5555"}});
        window.applyOptions(o);
        check(ink(1, ResultModel::Size) == QColor("#00aaaa") && ink(1, ResultModel::Modified) == QColor("#aa00aa") && plainInk(1, ResultModel::Path), "a column's color is the text color of its cells");
        check(window.model()->index(1, ResultModel::Size).data(Qt::FontRole).value<QFont>().bold() && !window.model()->index(1, ResultModel::Modified).data(Qt::FontRole).isValid(),
              "a column can be bold");
        check(ink(0, ResultModel::Name) == QColor("#bb0000") && ink(0, ResultModel::Size) == QColor("#bb0000") && plainInk(1, ResultModel::Name), "a color filter colors the results it matches");
        o.colorScheme = 2;
        window.applyOptions(o);
        check(ink(0, ResultModel::Name) == QColor("#ff5555") && ink(1, ResultModel::Size) == QColor("#00ffff") && plainInk(1, ResultModel::Modified), "the dark theme has colors of its own");
        // The folders sidebar: the first folder under the root.
        QTreeView *tree = nullptr;
        for (QTreeView *view : window.findChildren<QTreeView *>())
            if (qobject_cast<QFileSystemModel *>(view->model())) tree = view;
        auto *folders = tree ? static_cast<QFileSystemModel *>(tree->model()) : nullptr;
#ifdef Q_OS_WIN
        const QString colored = QStringLiteral("C:/Windows"), other = QStringLiteral("C:/Users");
#else
        const QString colored = QStringLiteral("/etc"), other = QStringLiteral("/usr");
#endif
        o.colorFilters = toJson(QList<ResultColors::Filter>{{colored, false, true, QString(), "#123456"}});
        window.applyOptions(o);
        check(folders && folders->index(colored).data(Qt::ForegroundRole).value<QBrush>().color() == QColor("#123456") &&
                  !folders->index(other).data(Qt::ForegroundRole).isValid(),
              "a color filter for folders colors the folders sidebar");

        // They are kept.
        QTemporaryDir folder;
        QSettings settings(folder.filePath("colors.ini"), QSettings::IniFormat);
        o.saveTo(settings);
        settings.sync();
        QSettings again(folder.filePath("colors.ini"), QSettings::IniFormat);
        const Options loaded = Options::loadFrom(again);
        check(loaded.columnColors == o.columnColors && loaded.colorFilters == o.colorFilters && !loaded.colorFilters.isEmpty(), "column colors and color filters are kept in the settings");
        window.applyOptions(before);
        check(plainInk(0, ResultModel::Name) && plainInk(1, ResultModel::Size), "without colors the text is as before");
    }

    // The two tables.
    const QString columns = QStringLiteral("[{\"foreground_color\":\"#00aaaa\",\"name\":\"Size\"},{\"bold\":0,\"foreground_dark_color\":\"#0000aa\",\"name\":\"not-a-column\"}]");
    Editor columnEditor(Editor::Columns, columns, nullptr);
    check(columnEditor.json() == columns, "the column color table gives back what it was given, unknown columns too");
    columnEditor.table()->setCurrentCell(1, 0);
    columnEditor.findChild<QPushButton *>("up")->click();
    const QList<ColumnColor> moved = columnsFrom(columnEditor.json());
    check(moved.size() == 2 && moved[0].name == QLatin1String("not-a-column") && moved[0].bold == 0 && moved[0].dark == QLatin1String("#0000aa") && moved[1].name == QLatin1String("Size") &&
              moved[1].bold == -1 && moved[1].light == QLatin1String("#00aaaa"),
          "a column color can be moved");
    Editor filterEditor(Editor::Filters, QString(), nullptr);
    filterEditor.findChild<QPushButton *>("add")->click();
    filterEditor.findChild<QPushButton *>("add")->click();
    auto *table = filterEditor.table();
    table->item(0, 0)->setText("*.log");
    table->item(0, 2)->setCheckState(Qt::Checked);
    table->item(0, 3)->setText("#ABCDEF");
    table->item(0, 4)->setText("reddish");
    check(filterEditor.json() == QStringLiteral("[{\"filter\":\"*.log\",\"foreground_color\":\"#abcdef\",\"include_files\":1,\"include_folders\":1}]"),
          "the color filter table leaves out rows without a filter and text that is no color");
    table->setCurrentCell(0, 0);
    filterEditor.findChild<QPushButton *>("remove")->click();
    check(filterEditor.json().isEmpty(), "a color filter can be removed");

    // From an Everything.ini, in the newer form and the older one.
    const auto read = [&](const QString &lines) {
        QTemporaryDir folder;
        QFile file(folder.filePath(QStringLiteral("Everything.ini")));
        if (file.open(QIODevice::WriteOnly)) file.write("[Everything]\nwindow_wide=900\nwindow_high=700\n" + lines.toUtf8());
        file.close();
        return Importer::plan({folder.path()}, {}, Options(), window.commands()).options;
    };
    const QList<ColumnColor> size = columnsFrom(read("column_colors=[{\"name\":\"size\",\"dark_foreground_color\":\"#FFFF00\",\"bold\":1}]\n").columnColors);
    check(size.size() == 1 && size[0].dark == QLatin1String("#ffff00") && size[0].light.isEmpty() && size[0].bold == 1, "Everything.ini: column_colors is imported");
    const QList<ResultColors::Filter> newer = filtersFrom(read("color_filters=[{\"filter\":\"c:\\\\windows\\\\**\",\"include_files\":1,\"include_folders\":0,\"foreground_color\":\"#FF0000\"}]\n").colorFilters);
    check(newer.size() == 1 && newer[0].pattern == QLatin1String("c:\\windows\\**") && newer[0].files && !newer[0].folders && newer[0].light == QLatin1String("#ff0000"),
          "Everything.ini: color_filters is imported");
    const QList<ResultColors::Filter> older = filtersFrom(read("color_filters=*.exe;\"a;b\"\ncolor_filters_foreground_color=#ff0000;#00ff00\ncolor_filters_dark_foreground_color=;#0000ff\n"
                                                 "color_filters_type=;3\n").colorFilters);
    check(older.size() == 2 && older[0].files && !older[0].folders && older[0].light == QLatin1String("#ff0000") && older[1].pattern == QLatin1String("a;b") && older[1].files &&
              older[1].folders && older[1].dark == QLatin1String("#0000ff"),
          "Everything.ini: the older color filter lists are imported");
    window.setQuery(QString());
    ctx.settle([&] { window.runSearch(); });
}

// What Everything's hidden settings do here; Options > Advanced has them.
void section77(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    ResultModel *model = ctx.model;
    const Options before = window.options();
    std::printf("Hidden settings\n");
    window.applyOptions(Options());
    window.show();
    window.setQuery(QStringLiteral("file: ext:txt;pdf;png;json;md"));
    ctx.settle([&] { window.runSearch(); });
    const int rows = model->rowCount();
    check(rows > 100, "there are results to try the hidden settings on");
    auto *box = window.findChild<QLineEdit *>();
    for (QLineEdit *edit : window.findChildren<QLineEdit *>())
        if (edit->property("searchBox").toBool()) box = edit;

    const auto align = [&](int column) { return model->index(0, column).data(Qt::TextAlignmentRole).toInt() & (Qt::AlignLeft | Qt::AlignRight); };
    check(align(ResultModel::Size) == Qt::AlignRight && align(ResultModel::Modified) == Qt::AlignLeft, "sizes are at the right and dates at the left by default");
    Options o;
    o.sizeAlign = 1;
    o.dateAlign = 3;
    window.applyOptions(o);
    check(align(ResultModel::Size) == Qt::AlignLeft && align(ResultModel::Modified) == Qt::AlignRight, "sizeAlign and dateAlign move them");

    // Keys at the ends of the list.
    const auto press = [&](int key) {
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
        QCoreApplication::sendEvent(ctx.view, &down);
        return ctx.view->currentIndex().row();
    };
    window.applyOptions(Options());
    window.selectOnly(0);
    check(press(Qt::Key_Up) == 0, "Up on the first result stays there by default");
    o = Options();
    o.wrapFocus = 1;
    window.applyOptions(o);
    window.selectOnly(0);
    const int up = press(Qt::Key_Up), down = press(Qt::Key_Down);
    check(up == rows - 1 && down == 0, "wrapFocus=1 goes from one end of the list to the other");
    o.wrapFocus = 2;
    window.applyOptions(o);
    window.activateWindow();
    ctx.view->setFocus();
    window.selectOnly(0);
    press(Qt::Key_Up);
    check(window.focusWidget() == box && ctx.view->currentIndex().row() == 0, "wrapFocus=2 goes to the search box");

    // Where the list is after a new search.
    const auto scrolled = [&](bool reset) {
        Options scroll;
        scroll.resetScrollOnSearch = reset;
        window.applyOptions(scroll);
        window.setQuery(QStringLiteral("file: ext:txt;pdf;png;json;md"));
        ctx.settle([&] { window.runSearch(); });
        ctx.view->verticalScrollBar()->setValue(40);
        window.setQuery(QStringLiteral("file: ext:txt;pdf;png;json"));
        ctx.settle([&] { window.runSearch(); });
        return ctx.view->verticalScrollBar()->value();
    };
    const int kept = scrolled(false), top = scrolled(true);
    check(kept == 40 && top == 0, "resetScrollOnSearch says whether a new search starts at the top");

    // Copied folders.
    window.setQuery(QStringLiteral("folder: wfn:etc"));
    ctx.settle([&] { window.runSearch(); });
    window.selectOnly(0);
    const auto copied = [&](bool slash) {
        Options copy;
        copy.copyFolderSlash = slash;
        window.applyOptions(copy);
        window.runCommand(QStringLiteral("File/Copy Full Path"));
        const QString path = QApplication::clipboard()->text();
        window.runCommand(QStringLiteral("File/Copy Name"));
        return path + QLatin1Char('|') + QApplication::clipboard()->text();
    };
    // (With the platform's separators.)
    const QString with = QDir::fromNativeSeparators(copied(true)), without = QDir::fromNativeSeparators(copied(false));
    if (!with.endsWith(QLatin1String("/etc/|etc"))) std::printf("  %s, %s, %d results\n", qPrintable(with), qPrintable(without), model->rowCount());
    check(without.endsWith(QLatin1String("/etc|etc")) && with.endsWith(QLatin1String("/etc/|etc")), "copyFolderSlash ends the copied path of a folder in a separator");

    // Lines pasted in the search box.
    const auto pasted = [&](int how) {
        Options paste;
        paste.pasteLines = how;
        window.applyOptions(paste);
        box->clear();
        QApplication::clipboard()->setText(QStringLiteral("one.txt\r\ntwo words.txt\n\n"));
        box->paste();
        return box->text();
    };
    const QString any = pasted(1), all = pasted(0);
    check(any == QLatin1String("one.txt|\"two words.txt\"") && all == QLatin1String("one.txt two words.txt"), "pasteLines makes one search of several lines, for any of them or for all");
    pasted(1);
    box->setText(QStringLiteral("ext:txt  size:1"));
    box->setCursorPosition(8);
    box->paste();
    check(box->text() == QLatin1String("ext:txt one.txt|\"two words.txt\" size:1") && box->cursorPosition() == 31, "lines pasted between other words leave those as they are");

    // Opening many: the question, and no.
    window.setQuery(QStringLiteral("file: ext:txt;pdf;png;json;md"));
    ctx.settle([&] { window.runSearch(); });
    Options many;
    many.openManyWarning = 2;
    window.applyOptions(many);
    QString asked;
    const auto answer = [&](QMessageBox::StandardButton button) {
        asked.clear();
        QTimer::singleShot(0, &window, [&asked, button] {
            if (auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                asked = question->text();
                question->button(button)->click();
            }
        });
    };
    answer(QMessageBox::No);
    const bool no = window.confirmOpenMany(3);
    const QString question = asked;
    answer(QMessageBox::Yes);
    const bool yes = window.confirmOpenMany(3);
    asked.clear();
    const bool few = window.confirmOpenMany(2);
    many.openManyWarning = 0;
    window.applyOptions(many);
    const bool never = window.confirmOpenMany(5000);
    check(!no && yes && question.contains(QLatin1Char('3')) && few && never && asked.isEmpty(), "openManyWarning asks before more items than that are opened");

    // The tray icon.
    const auto click = [&](bool toggle) {
        Options tray;
        tray.toggleFromTray = toggle;
        window.applyOptions(tray);
        window.show();
        window.trayActivated(QSystemTrayIcon::Trigger);
        const bool shown = window.isVisible();
        window.trayActivated(QSystemTrayIcon::Trigger);
        return shown ? 1 : window.isVisible() ? 2 : 0;
    };
    check(click(false) == 1 && click(true) == 2, "toggleFromTray hides a window that is showing, and shows it again");

    // Lengths, and sizes rounded down.
    check(Behavior::formatDuration(93784005, QStringLiteral("d:hh:mm:ss")) == QLatin1String("1:02:03:04") &&
              Behavior::formatDuration(93784005, QStringLiteral("[h]:mm:ss.SSS")) == QLatin1String("26:03:04.005") &&
              Behavior::formatDuration(59000, QStringLiteral("[mm]:ss (x)")) == QLatin1String("00:59 (x)"),
          "durationFormat writes a length in Everything's letters");
    Options look;
    look.sizeFormat = Options::SizeMegabytes;
    const QString up1 = (window.applyOptions(look), ResultModel::formatSize(1025)), plain = ResultModel::formatLength(3725000);
    look.sizeCeil = false;
    look.durationFormat = QStringLiteral("[m]:ss");
    window.applyOptions(look);
    check(up1.startsWith(QLatin1Char('1')) && ResultModel::formatSize(1025).startsWith(QLatin1Char('0')) && plain == QLatin1String("1:02:05") &&
              ResultModel::formatLength(3725000) == QLatin1String("62:05"),
          "sizeCeil and durationFormat are used in the list");

    // Tabs.
    window.applyOptions(Options());
    const int tabs = window.tabCount();
    window.newTab();
    window.setCurrentTab(0);
    Options tabbed;
    tabbed.tabsInsertAfterCurrent = tabbed.tabsDoubleClickClose = true;
    window.applyOptions(tabbed);
    QTabBar *bar = window.tabBar();
    window.newTab();
    const int beside = window.currentTab();
    const auto doubleClick = [&](int at) {
        const QPointF where = bar->tabRect(at).center();
        QMouseEvent twice(QEvent::MouseButtonDblClick, where, bar->mapToGlobal(where), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(bar, &twice);
    };
    doubleClick(1);
    check(beside == 1 && window.tabCount() == tabs + 1, "tabsInsertAfterCurrent puts a new tab beside the current one, and tabsDoubleClickClose closes it");
    while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
    window.closeTab(0);
    const bool cleared = window.isVisible() && window.tabCount() == 1;
    tabbed.tabsCloseWindowWithLast = true;
    window.applyOptions(tabbed);
    window.closeTab(0);
    check(cleared && !window.isVisible(), "tabsCloseWindowWithLast closes the window with its last tab, which is only cleared otherwise");
    window.show();

    // Enter in the search box.
    const auto enter = [&](int action) {
        Options key;
        key.searchEnter = action;
        window.applyOptions(key);
        window.setQuery(QStringLiteral("file: ext:txt;pdf;png;json;md"));
        ctx.settle([&] { window.runSearch(); });
        window.selectOnly(5);
        box->setFocus();
        box->deselect();
        emit box->returnPressed();
        const int row = ctx.view->currentIndex().row();
        return std::pair(row, box->hasSelectedText());
    };
    check(enter(0) == std::pair(5, false) && enter(4) == std::pair(0, false) && enter(5).first == model->rowCount() - 1 && enter(6) == std::pair(5, true),
          "searchEnter says what Enter in the search box does");
    ctx.settle([&] { window.runSearch(); });

    // Colors of groups of duplicates.
    window.setQuery(QStringLiteral("file: ext:txt size:1..4kb"));
    Options groups;
    groups.dupeGroupColors = true;
    window.applyOptions(groups);
    ctx.settle([&] { window.runSearch(); });
    ctx.settle([&] { window.runCommand(QStringLiteral("View/Find Size Duplicates")); });
    const auto behind = [&](int row) { return model->index(row, 0).data(Qt::BackgroundRole).value<QBrush>().color(); };
    bool same = true, differ = false;
    for (int i = 1; i < qMin(200, model->rowCount()); ++i) {
        const ev::Row *row = model->waitForRow(i - 1);
        const quint64 above = row ? row->size : 0;
        const ev::Row *here = model->waitForRow(i);
        if (!here || !row) break;
        if (here->size == above) same &= behind(i) == behind(i - 1);
        else differ |= behind(i) != behind(i - 1);
    }
    const bool colored = model->index(0, 0).data(Qt::BackgroundRole).isValid();
    window.applyOptions(Options());
    check(colored && same && differ && !model->index(0, 0).data(Qt::BackgroundRole).isValid(), "dupeGroupColors gives each group of duplicates a color");
    ctx.settle([&] { window.runCommand(QStringLiteral("View/Clear Find Duplicates")); });

    // Names whose files are not read.
    const ResultColors::Matcher leftOut(ResultColors::filtersForNames(QStringLiteral("*.mkv; b?d.png"), QStringLiteral("/srv/private/")), false);
    check(leftOut.color(QStringLiteral("/a/film.MKV"), false).isValid() && leftOut.color(QStringLiteral("/a/bad.png"), false).isValid() &&
              leftOut.color(QStringLiteral("/srv/private/x/y.png"), false).isValid() && !leftOut.color(QStringLiteral("/srv/private2/y.png"), false).isValid() &&
              !leftOut.color(QStringLiteral("/a/good.png"), false).isValid() && ResultColors::Matcher(ResultColors::filtersForNames(QString(), QString()), false).isEmpty(),
          "previews and thumbnails can leave out files by name and folder");

    // Exported folders.
    const auto exported = [&](ResultsExport::Format format, bool slash) {
        QByteArray bytes;
        QBuffer buffer(&bytes);
        buffer.open(QIODevice::WriteOnly);
        ResultsExport::Writer writer(buffer, format, {QStringLiteral("Filename"), QStringLiteral("Size")});
        writer.setFolderSlash(slash);
        writer.row(QStringLiteral("/etc"), true, {QStringLiteral("/etc"), QVariant()});
        writer.row(QStringLiteral("/etc/fstab"), false, {QStringLiteral("/etc/fstab"), 5});
        writer.finish();
        return bytes;
    };
    check(exported(ResultsExport::Format::Text, true) == "/etc/\r\n/etc/fstab\r\n" && exported(ResultsExport::Format::Text, false).startsWith("/etc\r\n") &&
              exported(ResultsExport::Format::Efu, true).contains("\"/etc/\",") && exported(ResultsExport::Format::Tsv, true).contains("\"/etc/\"\t"),
          "exported folders can end in a separator");

    // They are kept, and Options leaves them as they are and lists them under Advanced.
    o = Options();
    o.toggleFromTray = o.copyFolderSlash = true;
    o.resetScrollOnSearch = false;
    o.openManyWarning = 7;
    o.sizeAlign = 2;
    o.dateAlign = 0;
    o.wrapFocus = 1;
    o.pasteLines = 0;
    o.closeOnDeactivate = o.dupeGroupColors = o.tabsInsertAfterCurrent = o.tabsCloseWindowWithLast = o.tabsDoubleClickClose = o.middleClickOpensPath = true;
    o.efuFolderSlash = o.tsvFolderSlash = o.txtFolderSlash = true;
    o.sizeCeil = false;
    o.searchEnter = 6;
    o.durationFormat = QStringLiteral("[m]");
    o.previewExcludeFiles = o.thumbnailExcludeFiles = QStringLiteral("*.a;*.b");
    o.previewExcludeFolders = o.thumbnailExcludeFolders = QStringLiteral("/a;/b");
    QTemporaryDir folder;
    QSettings settings(folder.filePath("hidden.ini"), QSettings::IniFormat);
    o.saveTo(settings);
    settings.sync();
    QSettings again(folder.filePath("hidden.ini"), QSettings::IniFormat);
    OptionsDialog dialog(o, ctx.socket);
    check(Options::loadFrom(again) == o && !(o == Options()) && dialog.options() == o, "hidden settings are kept, and Options leaves them alone");
    window.applyOptions(before);
    window.setQuery(QString());
    ctx.settle([&] { window.runSearch(); });
}

// The desktop's own search (#162): KRunner's and GNOME's calls, over a message bus of this test's own.
void section78(WindowTestContext &ctx) {
#ifdef Q_OS_LINUX
    const auto check = ctx.check;
    const QString daemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
    if (daemon.isEmpty()) {
        std::printf("  skipped: dbus-daemon is not installed\n");
        return;
    }
    QTemporaryDir folder;
    // What a result opens with: a stand-in that notes what it was given.
    const QString opened = folder.filePath(QStringLiteral("opened"));
    {
        QFile stub(folder.filePath(QStringLiteral("xdg-open")));
        check(stub.open(QIODevice::WriteOnly), "the stand-in for xdg-open is written");
        stub.write("#!/bin/sh\necho \"$1 $XDG_ACTIVATION_TOKEN\" >> '" + opened.toLocal8Bit() + "'\n");
        stub.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
    const QString address = QStringLiteral("unix:path=") + folder.filePath(QStringLiteral("bus"));
    // A bus that starts no other program: nothing of the real session is asked for.
    QFile config(folder.filePath(QStringLiteral("bus.conf")));
    if (config.open(QIODevice::WriteOnly))
        config.write("<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" \"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n<busconfig><listen>" + address.toUtf8() +
                     "</listen><policy context=\"default\"><allow send_destination=\"*\"/><allow eavesdrop=\"false\"/><allow own=\"*\"/></policy></busconfig>\n");
    config.close();
    QProcess bus, program;
    bus.start(daemon, {QStringLiteral("--nofork"), QStringLiteral("--config-file=") + config.fileName()});
    for (int i = 0; i < 600 && !QFile::exists(folder.filePath(QStringLiteral("bus"))); ++i) QThread::msleep(50);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"), address);
    environment.insert(QStringLiteral("PATH"), folder.path() + QLatin1Char(':') + environment.value(QStringLiteral("PATH")));
    program.setProcessEnvironment(environment);
    program.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--desktop-search"), QStringLiteral("--socket"), ctx.socket});
    {
        QDBusConnection client = QDBusConnection::connectToBus(address, QStringLiteral("everywhere-test"));
        for (int i = 0; i < 600 && !client.interface()->isServiceRegistered(QStringLiteral("everywhere.DesktopSearch")); ++i) QThread::msleep(50);
        const auto call = [&](const char *path, const char *interface, const char *method, const QVariantList &arguments) {
            QDBusMessage m = QDBusMessage::createMethodCall(QStringLiteral("everywhere.DesktopSearch"), QString::fromLatin1(path), QString::fromLatin1(interface), QString::fromLatin1(method));
            m.setArguments(arguments);
            const QDBusMessage answer = client.call(m, QDBus::Block, 20000);
            if (answer.type() == QDBusMessage::ErrorMessage) std::printf("  %s: %s\n", method, qPrintable(answer.errorMessage()));
            return answer;
        };
        const auto kde = [&](const char *method, const QVariantList &arguments) { return call("/runner", "org.kde.krunner1", method, arguments); };
        const auto gnome = [&](const char *method, const QVariantList &arguments) { return call("/SearchProvider", "org.gnome.Shell.SearchProvider2", method, arguments); };

        const QDBusMessage match = kde("Match", {QStringLiteral("os-release")});
        QString id, name, icon, subtext;
        double relevance = 0;
        if (!match.arguments().isEmpty()) {
            const QDBusArgument list = match.arguments().first().value<QDBusArgument>();
            list.beginArray();
            while (!list.atEnd()) {
                QString i, t, c;
                int category = 0;
                double r = 0;
                QVariantMap properties;
                list.beginStructure();
                list >> i >> t >> c >> category >> r >> properties;
                list.endStructure();
                if (i != QLatin1String("/etc/os-release")) continue;
                id = i, name = t, icon = c, relevance = r, subtext = properties.value(QStringLiteral("subtext")).toString();
            }
            list.endArray();
        }
        check(match.signature() == QLatin1String("a(sssida{sv})") && name == QLatin1String("os-release") && subtext == QLatin1String("/etc") && !icon.isEmpty() && relevance > 0.8,
              "KRunner gets a file by its name, first when the name is the whole text");
        const QDBusArgument none = kde("Match", {QStringLiteral("o")}).arguments().value(0).value<QDBusArgument>();
        none.beginArray();
        check(kde("Actions", {}).signature() == QLatin1String("a(sss)") && none.atEnd(),
              "with an action to show it in its folder, and nothing for one letter");
        {
            QTemporaryDir place(QCoreApplication::applicationDirPath() + QStringLiteral("/launcher-XXXXXX"));
            QDir(place.path()).mkpath(QStringLiteral(".Trash-1000/files"));
            // The one wanted is the oldest.
            const QStringList files{QStringLiteral("a-evqmove evqsteam.txt"), QStringLiteral("xevqmove-xevqsteam.txt"), QStringLiteral(".Trash-1000/files/evqmove evqsteam.txt")};
            for (int i = 0; i < files.size(); ++i) {
                QFile file(place.filePath(files[i]));
                check(file.open(QIODevice::WriteOnly) && file.setFileTime(QDateTime::currentDateTime().addDays(i - 9), QFileDevice::FileModificationTime), "a file for the launcher to find");
            }
            QStringList order;
            // (The index can get the files between the searches one answer is made of: the order counts once it has them all.)
            for (int i = 0; i < 100 && order != files; ++i) {
                QThread::msleep(50);
                order.clear();
                for (const QString &found : gnome("GetInitialResultSet", {QStringList{QStringLiteral("evqmove"), QStringLiteral("evqsteam")}}).arguments().value(0).toStringList())
                    for (const QString &file : files)
                        if (QByteArray::fromPercentEncoding(found.mid(1).toLatin1()) == place.filePath(file).toUtf8()) order << file;
            }
            if (order != files) std::printf("  the launcher's order: %s\n", qPrintable(order.join(QStringLiteral(" | "))));
            check(order == files, "files whose words start as typed come first, and what is in the trash last");
        }
        kde("SetActivationToken", {QStringLiteral("token-1")});
        kde("Run", {id, QString()});
        const auto log = [&] {
            QFile file(opened);
            return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
        };
        for (int i = 0; i < 600 && log().isEmpty(); ++i) QThread::msleep(50);
        check(log() == QLatin1String("file:///etc/os-release token-1\n"), "running a result opens the file, with the token that lets its window come to the front");
        kde("Run", {QStringLiteral("relative%20path"), QString()});

        const QStringList ids = gnome("GetInitialResultSet", {QStringList{QStringLiteral("os-release")}}).arguments().value(0).toStringList();
        const QDBusMessage metas = gnome("GetResultMetas", {QStringList{QStringLiteral("f/tmp/a%20b%25.txt"), QStringLiteral("d/usr/share")}});
        QStringList shown;
        if (!metas.arguments().isEmpty()) {
            const QDBusArgument list = metas.arguments().first().value<QDBusArgument>();
            list.beginArray();
            while (!list.atEnd()) {
                QVariantMap m;
                list >> m;
                shown << m.value(QStringLiteral("name")).toString() + QLatin1Char('|') + m.value(QStringLiteral("description")).toString() + QLatin1Char('|') + m.value(QStringLiteral("gicon")).toString();
            }
            list.endArray();
        }
        check(ids.contains(QStringLiteral("f/etc/os-release")) && metas.signature() == QLatin1String("aa{sv}") &&
                  shown == QStringList{QStringLiteral("a b%.txt|/tmp|text-plain"), QStringLiteral("share|/usr|folder")},
              "GNOME's overview gets the same files, and their names, folders and icons");
        gnome("ActivateResult", {QStringLiteral("d/usr/share"), QStringList(), 0u});
        for (int i = 0; i < 600 && log().count(QLatin1Char('\n')) < 2; ++i) QThread::msleep(50);
        check(log().endsWith(QLatin1String("file:///usr/share \n")) && log().count(QLatin1Char('\n')) == 2, "and opens one; something that is not a path opens nothing");
    }
    QDBusConnection::disconnectFromBus(QStringLiteral("everywhere-test"));
    bus.terminate();
    bus.waitForFinished(5000);
    check(program.waitForFinished(5000) && program.exitStatus() == QProcess::NormalExit, "the program ends with the session");
    program.kill();
#endif
}

namespace {
// Every dialog that needs nothing to be selected, with what it is called.
void eachDialog(const QString &socket, const std::function<void(QWidget &, const char *)> &look) {
    const auto show = [&look](QWidget &&dialog, const char *what) { look(dialog, what); };
    show(AdvancedSearchDialog({QStringLiteral("Everything"), QStringLiteral("Audio")}, 0), "Advanced Search");
    show(BookmarkEditor(Bookmark(), {}, {}), "Edit Bookmark");
    show(BookmarksDialog({}), "Organize Bookmarks");
    show(FilterEditor(Filter()), "Edit Filter");
    show(FiltersDialog({}), "Organize Filters");
    show(HistoryDialog({QStringLiteral("a")}, {}, true), "Organize Search History");
    show(OmissionsDialog({}), "Organize Omissions");
    show(ImportDialog(Options(), {}), "Import Everything Settings");
    show(GoToDialog(10), "Go To");
    show(UndoHistoryDialog({}), "Undo History");
    show(SetFileTimeDialog(), "Set File Time");
    show(PresetsDialog({}), "Organize Presets");
    show(AdvancedSortDialog({{0, QStringLiteral("Name")}}, {}), "Advanced Sort");
    show(SelectPropertyDialog(Choices::propertyRows(), ResultModel::Name), "Select Property");
    show(AdvancedRenameDialog({QStringLiteral("/a/b.txt")}, false, QStringLiteral("Advanced Rename"), QStringLiteral("test")), "Advanced Rename");
    show(SettingsTransferDialog(), "Export Settings");
    show(RunHistoryDialog(QString(), {}), "Run History");
    show(IndexJournalDialog(socket), "Index Journal");
}
}  // namespace

namespace {
// Texts that do not fit where they are shown: what a language longer than English cuts off (#253).
struct Fit {
    QStringList cut;
    QSet<QString> texts;  // what was seen, to find what no language translates
    int seen = 0;

    // The first control inside that reaches the furthest to the right.
    static QString widest(QWidget *page) {
        QWidget *found = page;
        for (bool deeper = true; deeper;) {
            deeper = false;
            for (QWidget *child : found->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
                if (child->isVisible() && !child->isWindow() && child->minimumSizeHint().width() >= found->minimumSizeHint().width() - 60) { found = child; deeper = true; break; }
        }
        const QVariant text = found->property("text").isValid() ? found->property("text") : found->property("title");
        return QString::fromLatin1(found->metaObject()->className()) + QLatin1Char(' ') + text.toString().left(60);
    }

    void look(QWidget *top, const QString &where) {
        const auto say = [&](QWidget *w, const QString &text, int has, int needs) {
            cut << QStringLiteral("%1: %2 '%3' has %4, needs %5").arg(where, QString::fromLatin1(w->metaObject()->className()), text.left(140)).arg(has).arg(needs);
        };
        for (QWidget *w : top->findChildren<QWidget *>()) {
            if (!w->isVisible() || w->width() <= 0) continue;
            for (const char *kind : {"text", "title", "placeholderText"})
                if (const QString text = w->property(kind).toString(); !text.isEmpty() && !qobject_cast<QLineEdit *>(w)) texts.insert(text);
            if (auto *label = qobject_cast<QLabel *>(w)) {
                if (label->text().isEmpty()) continue;
                ++seen;
                if (label->wordWrap()) {
                    if (label->height() < label->heightForWidth(label->width())) say(w, label->text(), label->height(), label->heightForWidth(label->width()));
                } else if (label->width() < label->sizeHint().width()) {
                    say(w, label->text(), label->width(), label->sizeHint().width());
                }
            } else if (auto *button = qobject_cast<QAbstractButton *>(w)) {
                if (button->text().isEmpty()) continue;
                ++seen;
                if (auto *tool = qobject_cast<QToolButton *>(w); tool && tool->toolButtonStyle() == Qt::ToolButtonIconOnly) continue;
                if (button->width() < button->sizeHint().width()) say(w, button->text(), button->width(), button->sizeHint().width());
            } else if (auto *box = qobject_cast<QGroupBox *>(w)) {
                if (box->title().isEmpty()) continue;
                ++seen;
                const int needs = box->fontMetrics().horizontalAdvance(box->title()) + 16;
                if (box->width() < needs) say(w, box->title(), box->width(), needs);
            } else if (auto *combo = qobject_cast<QComboBox *>(w)) {
                ++seen;
                QStyleOptionComboBox option;
                option.initFrom(combo);
                option.editable = combo->isEditable();
                const int has = combo->style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, combo).width();
                const int needs = combo->fontMetrics().boundingRect(combo->currentText()).width();
                if (!combo->isEditable() && has < needs) say(w, combo->currentText(), has, needs);
            } else if (auto *area = qobject_cast<QScrollArea *>(w)) {
                if (area->horizontalScrollBar()->maximum() > 0) say(w, QStringLiteral("(scrolls sideways) ") + widest(area->widget()), area->viewport()->width(), area->viewport()->width() + area->horizontalScrollBar()->maximum());
            }
        }
    }
};
} // namespace

// Every text of Options and of the dialogs fits, in each language (#253).
void section79(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    const QString before = qApp->property("everywhereLanguageChoice").toString();
    QStringList languages{QStringLiteral("en_US")};
    languages << I18n::catalogs().keys();
    const QStringList only = qEnvironmentVariable("EVERYWHERE_LANGUAGES").split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (!only.isEmpty()) languages = only;
    QSet<QString> same;
    for (const QString &language : languages) {
        I18n::install(*qApp, language);
        Fit fit;
        {
            OptionsDialog dialog(Options(), ctx.socket);
            dialog.show();
            QCoreApplication::processEvents();
            dialog.resize(dialog.property("widthWanted").toInt(), dialog.height());  // more than the test's small screen has
            const int pages = static_cast<int>(dialog.pageTree().size());
            for (int page = 0; page < pages; ++page) {
                dialog.showPage(page);
                QCoreApplication::processEvents();
                dialog.resize(dialog.property("widthWanted").toInt(), dialog.height());
                QCoreApplication::processEvents();
                if (dialog.currentPage() == page) fit.look(&dialog, QStringLiteral("Options %1").arg(page));
            }
        }
        const auto look = [&fit](QWidget &dialog, const char *what) {
            dialog.show();
            QCoreApplication::processEvents();
            fit.look(&dialog, QString::fromLatin1(what));
        };
        eachDialog(ctx.socket, [&look](QWidget &dialog, const char *what) { look(dialog, what); });
        if (language != QLatin1String("en_US") && !language.startsWith(QLatin1String("en_"))) same = same.isEmpty() ? fit.texts : same & fit.texts;
        fit.cut.removeDuplicates();
        for (const QString &line : fit.cut) std::printf("  %s %s\n", qPrintable(language), qPrintable(line));
        check(fit.seen > 300 && fit.cut.isEmpty(), qPrintable(QStringLiteral("every text fits in %1").arg(language)));
    }
    for (const QString &text : std::as_const(same))
        if (text.contains(QRegularExpression(QStringLiteral("[A-Za-z]{3}")))) std::printf("  the same in every language: %s\n", qPrintable(text.left(150)));
    I18n::install(*qApp, before.isEmpty() ? QStringLiteral("en_US") : before);
}

namespace {
// What takes a click inside a window, and what Tab reaches of it.
struct Tabbing {
    static bool takesClicks(const QWidget *w) {
        if (!w->isVisible() || !w->isEnabled() || w->visibleRegion().isEmpty()) return false;
        if (qobject_cast<const QHeaderView *>(w) || qobject_cast<const QScrollBar *>(w)) return false;
        for (const QWidget *p = w->parentWidget(); p; p = p->parentWidget())
            if (qobject_cast<const QComboBox *>(p) || qobject_cast<const QAbstractSpinBox *>(p) || qobject_cast<const QKeySequenceEdit *>(p) || qobject_cast<const QAbstractItemView *>(p)
                || (qobject_cast<const QLineEdit *>(p) && qobject_cast<const QToolButton *>(w)) || qobject_cast<const QTabBar *>(p)) return false;  // part of that one
        return qobject_cast<const QAbstractButton *>(w) || qobject_cast<const QLineEdit *>(w) || qobject_cast<const QComboBox *>(w) || qobject_cast<const QAbstractSpinBox *>(w)
            || qobject_cast<const QAbstractItemView *>(w) || qobject_cast<const QAbstractSlider *>(w) || qobject_cast<const QTextEdit *>(w) || qobject_cast<const QPlainTextEdit *>(w)
            || qobject_cast<const QKeySequenceEdit *>(w) || qobject_cast<const QTabBar *>(w);
    }
    static QString called(const QWidget *w) {
        if (!w) return QStringLiteral("nothing");
        QString text = w->accessibleName();
        for (const char *kind : {"text", "title"}) if (text.isEmpty()) text = w->property(kind).toString();
        return QString::fromLatin1(w->metaObject()->className()) + QStringLiteral(" '") + text.left(40) + QLatin1Char('\'') + w->objectName();
    }

    // Presses Tab until the keyboard is back where it was; what is wrong comes back.
    static QStringList look(QWidget *top, int *seen) {
        QStringList wrong;
        QSet<QWidget *> reached;
        QStringList back;  // steps to something above that is not further to the right: one is the way round
        QWidget *before = nullptr;
        int stays = 0;  // a date takes one for the day, the month and the year each
        for (int i = 0; i < 600; ++i) {
            QWidget *now = top->focusWidget();
            stays = now && now == before ? stays + 1 : 0;
            if (stays > 4) { wrong << QStringLiteral("Tab stays in ") + called(now); break; }
            if (now && before && !stays) {
                const QRect from(before->mapTo(top, QPoint()), before->size()), to(now->mapTo(top, QPoint()), now->size());
                if (to.bottom() <= from.top() && to.left() < from.right()) back << called(before) + QStringLiteral(" to ") + called(now);
            }
            if (!stays && now && reached.contains(now) && i > 1) break;
            if (now) reached.insert(now);
            before = now;
            for (QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
                QKeyEvent key(type, Qt::Key_Tab, Qt::NoModifier, QStringLiteral("\t"));
                QCoreApplication::sendEvent(now ? now : top, &key);
            }
        }
        if (back.size() > 1) for (const QString &step : std::as_const(back)) wrong << QStringLiteral("goes back up: ") + step;
        for (QWidget *w : top->findChildren<QWidget *>()) {
            if (w->window() != top || !takesClicks(w)) continue;
            ++*seen;
            if (reached.contains(w)) continue;
            bool with = false;  // the arrow keys go through the round buttons of a group; a control inside may have it
            if (auto *radio = qobject_cast<QRadioButton *>(w))
                for (QWidget *r : std::as_const(reached))
                    if (auto *other = qobject_cast<QRadioButton *>(r); other && (radio->group() ? other->group() == radio->group() : other->parentWidget() == radio->parentWidget())) with = true;
            for (QWidget *r : std::as_const(reached)) with = with || w->isAncestorOf(r) || w->focusProxy() == r;
            if (!with) wrong << QStringLiteral("not reached: ") + called(w);
        }
        return wrong;
    }
};
}  // namespace

// #254: Tab reaches everything that takes a click, in Options and the dialogs, and leaves it again. In the window it goes between
// the search box and the list, as in Everything (section 12); the rest has keys and entries of the menu.
void section80(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    int seen = 0;
    const auto look = [&](QWidget *top, const QString &where) {
        top->activateWindow();
        QCoreApplication::processEvents();
        const QStringList wrong = Tabbing::look(top, &seen);
        for (const QString &line : wrong) std::printf("  %s: %s\n", qPrintable(where), qPrintable(line));
        check(wrong.isEmpty(), qPrintable(QStringLiteral("Tab reaches everything in %1").arg(where)));
    };
    {
        OptionsDialog dialog(Options(), ctx.socket);
        dialog.show();
        const int pages = static_cast<int>(dialog.pageTree().size());
        for (int page = 0; page < pages; ++page) {
            dialog.showPage(page);
            QCoreApplication::processEvents();
            dialog.resize(dialog.property("widthWanted").toInt(), 2000);  // all of the page in sight
            QCoreApplication::processEvents();
            if (dialog.currentPage() == page) look(&dialog, QStringLiteral("page %1 of Options").arg(page));
        }
    }
    const auto dialog = [&](QWidget &window, const char *name) {
        window.show();
        window.resize(window.width(), 1500);
        QCoreApplication::processEvents();
        look(&window, QString::fromLatin1(name));
    };
    eachDialog(ctx.socket, dialog);
    check(seen > 300, qPrintable(QStringLiteral("%1 controls were looked for").arg(seen)));
}

#ifndef Q_OS_WIN
namespace {
// What was asked to be opened, instead of opening it.
class OpenedUrls : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls << url; }
};
}  // namespace

// #258: a name can be any bytes. Each action is done to a file whose name is not UTF-8, beside two others that look the
// same: one with the replacement character in its name, one with a question mark. Those must stay as they are.
void section81(WindowTestContext &ctx) {
    const auto &check = ctx.check;
    MainWindow &window = ctx.window;
    QTemporaryDir place(indexedTestFolder() + QStringLiteral("/ev-odd-XXXXXX"));
    const QByteArray tag = QFileInfo(place.path()).fileName().toUtf8();
    const QByteArray folder = QFile::encodeName(place.path()) + "/f\xe9";
    const QByteArray odd = folder + "/" + tag + "\xe9.txt", mark = folder + "/" + tag + "\xef\xbf\xbd.txt", question = folder + "/" + tag + "?.txt";
    const auto text = [](const QByteArray &path) { return ev::decodePath(path); };
    const auto there = [&](const QByteArray &path) { return Files::exists(text(path)); };
    const auto contents = [&](const QByteArray &path) {
        const Files::Readable readable(text(path));
        QFile file(readable.path());
        return there(path) && file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    const auto write = [](const QByteArray &path, const char *what) {
        FILE *file = std::fopen(path.constData(), "w");
        if (!file) return false;
        std::fputs(what, file);
        return std::fclose(file) == 0;
    };
    // The two look-alikes, always.
    const auto others = [&] { return contents(mark) == "mark" && contents(question) == "question"; };
    if (!Files::makeFolders(text(folder)) || !write(odd, "odd") || !write(mark, "mark") || !write(question, "question")) {
        std::printf("skip: this file system takes only names that are UTF-8\n");
        return;
    }
    check(ev::encodePath(text(odd)) == odd && text(odd) != text(mark) && Files::shown(text(odd)) == Files::shown(text(mark)) && contents(odd) == "odd",
          "a name that is not UTF-8 is the same name after it was text");
    check(Files::fromUrl(Files::url(text(odd))) == text(odd) && Files::url(text(odd)).toEncoded().endsWith("%E9.txt") && Files::fromUrl(Files::url(text(mark))) == text(mark),
          "its address has the bytes of the name");

    // The list: all three are found.
    const auto rows = [&](const QString &query, int want) {
        for (int i = 0; i < 100; ++i) {
            ctx.settle([&] { window.setQuery(query); window.runSearch(); });
            if (ctx.model->rowCount() == want) return true;
            QThread::msleep(100);
        }
        std::printf("  %d rows for %s\n", ctx.model->rowCount(), qPrintable(query));
        return false;
    };
    const auto select = [&](const QByteArray &path) {
        for (int i = 0; i < ctx.model->rowCount(); ++i)
            if (const ev::Row *row = ctx.model->waitForRow(i); row && row->path == path) {
                window.selectOnly(i);
                return true;
            }
        return false;
    };
    const QString all = QString::fromUtf8(tag) + QStringLiteral(" ext:txt");
    check(rows(all, 3) && rows(QString::fromUtf8(tag) + QStringLiteral("*.txt"), 3) && rows(QString::fromUtf8(tag) + QStringLiteral("?.txt"), 3), "a search with * or ? finds it");
    rows(all, 3);
    window.show();

    // Opened, with its folder, and given to a program.
    OpenedUrls opened;
    QDesktopServices::setUrlHandler(QStringLiteral("file"), &opened, "open");
    check(select(odd), "it can be selected");
    window.runCommand(QStringLiteral("File/Open"));
    window.runCommand(QStringLiteral("File/Open Path"));
    QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
    check(opened.urls.size() == 2 && Files::fromUrl(opened.urls[0]) == text(odd) && Files::fromUrl(opened.urls[1]) == text(folder), "Open and Open Path mean it and its folder");
    const QByteArray copied = QFile::encodeName(place.path()) + "/given";
    check(Files::start(QStringLiteral("cp"), {text(odd), text(copied)}, text(folder)), "a program is started with it");
    for (int i = 0; i < 100 && contents(copied) != "odd"; ++i) QThread::msleep(20);
    check(contents(copied) == "odd", "the program gets the name as it is");

    // The clipboard and a drop: the addresses go out and come back as another program would give them.
    rows(all, 3);
    select(odd);
    window.runCommand(QStringLiteral("Edit/Copy"));
    QMimeData mime;
    if (const QMimeData *has = QApplication::clipboard()->mimeData()) mime.setData(QStringLiteral("text/uri-list"), has->data(QStringLiteral("text/uri-list")));
    check(mime.urls().size() == 1 && Files::fromUrl(mime.urls().first()) == text(odd), "Copy puts its address on the clipboard");
    std::unique_ptr<QMimeData> drag(ctx.model->mimeData({ctx.view->currentIndex()}));
    check(drag && drag->urls().size() == 1 && Files::fromUrl(drag->urls().first()) == text(odd), "a drag carries its address");
    const QByteArray other = QFile::encodeName(place.path()) + "/other\xe9";
    Files::makeFolders(text(other));
    const QByteArray inOther = other + odd.mid(odd.lastIndexOf('/'));
    const Behavior::PasteResult pasted = Behavior::pasteInto(text(other), {Files::fromUrl(mime.urls().value(0))}, false);
    check(pasted.done == 1 && contents(inOther) == "odd" && pasted.made.value(0).second == text(inOther) && others(), "it is pasted under its own name into such a folder");
    Files::remove(text(other));

    // A folder with such names in it: all of it is copied and all of it removed.
    const QByteArray twin = QFile::encodeName(place.path()) + "/twin";
    check(Files::copy(text(folder), text(twin)) && contents(twin + odd.mid(odd.lastIndexOf('/'))) == "odd" && contents(twin + mark.mid(mark.lastIndexOf('/'))) == "mark",
          "a copy of its folder has it, too");
    QString error;
    check(MainWindow::deleteFiles({text(twin)}, true, &error) == 1 && !there(twin) && others(), "a folder it is in is deleted with it");

    // Renamed, back again, and with a part of the name kept.
    const QByteArray renamed = folder + "/" + tag + "\xe9 2.txt";
    check(MainWindow::renameFile(text(odd), text(renamed.mid(renamed.lastIndexOf('/') + 1)), &error) && contents(renamed) == "odd" && !there(odd) && others(), "it is renamed, and the odd byte stays");
    check(!MainWindow::renameFile(text(renamed), text(mark.mid(mark.lastIndexOf('/') + 1)), &error) && others() && there(renamed), "not over one that looks the same");
    check(MainWindow::renameFile(text(renamed), text(odd.mid(odd.lastIndexOf('/') + 1)), &error) && contents(odd) == "odd", "and it gets its name back");

    // Its dates, a link to it, the preview.
    SetFileTimeDialog::Plan plan;
    plan.modified = SetFileTimeDialog::Custom;
    plan.customModified = QDateTime(QDate(2020, 1, 2), QTime(3, 4, 5));
    const bool set = SetFileTimeDialog::apply(text(odd), plan, &error);
    check(set && QFileInfo(Files::Readable(text(odd)).path()).lastModified() == plan.customModified && QFileInfo(text(mark)).lastModified() != plan.customModified, "its date is set");
    const QByteArray link = folder + "/link\xe9";
    check(Files::link(text(odd), text(link)) && contents(link) == "odd" && Files::remove(text(link)) && !there(link) && there(odd), "a link leads to it, and is removed without it");
    PreviewPane pane;
    pane.show();
    ev::Row row;
    row.path = odd;
    row.size = 3;
    QEventLoop loop;
    QObject::connect(&pane, &PreviewPane::loaded, &loop, &QEventLoop::quit);
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    pane.preview(&row);
    loop.exec();
    check(pane.contentText() == QStringLiteral("odd"), "the preview reads it");

    // Export: lists that name it, read again as a file list.
    rows(all, 3);
    for (const char *format : {"txt", "efu", "csv"}) {
        const QString file = place.path() + QStringLiteral("/list.") + QString::fromLatin1(format);
        const bool made = window.exportResults(file, &error);
        QFile list(file);
        const QByteArray has = list.open(QIODevice::ReadOnly) ? list.readAll() : QByteArray();
        check(made && has.contains(odd.mid(odd.lastIndexOf('/') + 1)) && has.contains(mark.mid(mark.lastIndexOf('/') + 1)), qPrintable(QStringLiteral("a %1 list has its name as it is").arg(QString::fromLatin1(format))));
    }

    // To the trash and back.
    const QByteArray data = qgetenv("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", QFile::encodeName(place.path()) + "/data");
    QList<QPair<QString, QString>> trashed;
    const int gone = MainWindow::deleteFiles({text(odd)}, false, &error, &trashed);
    if (data.isEmpty()) qunsetenv("XDG_DATA_HOME");
    else qputenv("XDG_DATA_HOME", data);
    const QByteArray in = ev::encodePath(trashed.value(0).second);
    const QByteArray note = contents(in.left(in.lastIndexOf("/files/")) + "/info/" + in.mid(in.lastIndexOf('/') + 1) + ".trashinfo");
    check(gone == 1 && !there(odd) && contents(in) == "odd" && others(), "it goes to the trash, the others stay");
    check(note.startsWith("[Trash Info]\nPath=" + odd.toPercentEncoding("/") + "\nDeletionDate=20"), "the trash knows where it was");
    check(Files::rename(text(in), text(odd)) && contents(odd) == "odd", "and it comes back");

    // Search in its folder.
    rows(all, 3);
    select(odd);
    window.searchFromResult(true, 0);
    check(rows(window.query(), 3), "a search inside its folder finds what is there");
    rows(all, 3);
    select(odd);
    window.searchFromResult(true, 0, true);
    check(rows(window.query(), 3), "and so does Explore");
    window.setQuery(QString());
    Files::remove(place.path());  // Qt would leave what has such names
}
#else
void section81(WindowTestContext &) {}
#endif

// A selection of more rows than the window has, and than most commands took before #267.
void section82(WindowTestContext &ctx) {
    const auto pauseFor = [](int ms) {
        QEventLoop pause;
        QTimer::singleShot(ms, &pause, &QEventLoop::quit);
        pause.exec();
    };
    MainWindow &window = ctx.window;
    const auto &check = ctx.check;
    constexpr int many = 60000;
    QTemporaryDir place;
    const QString list = place.filePath(QStringLiteral("many.efu"));
    QFile file(list);
    if (file.open(QIODevice::WriteOnly)) {
        QByteArray text = "Filename,Size\r\n";
        for (int i = 0; i < many; ++i) text += "\"/ev-many/file " + QByteArray::number(i).rightJustified(6, '0') + ".txt\",1\r\n";
        file.write(text);
        file.close();
    }
    window.setQuery(QString());
    window.openFileList(list);
    for (int i = 0; i < 500 && (ctx.model->isSearching() || ctx.model->rowCount() != many); ++i) pauseFor(20);
    window.sortBy(ResultModel::Name);
    for (int i = 0; i < 100 && ctx.model->isSearching(); ++i) pauseFor(20);
    ctx.view->selectAll();
    QElapsedTimer clock;
    clock.start();
    window.copyPaths(false);
    const QStringList lines = QDir::fromNativeSeparators(QApplication::clipboard()->text().remove(QLatin1Char('\r'))).split(QLatin1Char('\n'));
    QStringList sorted = lines;
    std::sort(sorted.begin(), sorted.end());
    check(lines.size() == many && sorted.first() == QStringLiteral("/ev-many/file 000000.txt") && sorted.last() == QStringLiteral("/ev-many/file 059999.txt") && std::adjacent_find(sorted.cbegin(), sorted.cend()) == sorted.cend(),
          "Copy Path of 60,000 selected files has every one of them, once");
    window.copySelectedAs(1);
    check(QApplication::clipboard()->text().count(QLatin1Char('\n')) == many - 1, "so has Copy Path of their folders");
    window.runCommand(QStringLiteral("Edit/Cut"));
#ifdef Q_OS_WIN
    // Files go on the clipboard of Windows itself, which Qt does not read offscreen.
    const bool seen = QGuiApplication::platformName() == QLatin1String("windows");
#else
    const bool seen = true;
#endif
    if (!seen) std::printf("  (Cut needs the platform \"windows\": not tried)\n");
    else check(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->urls().size() == many, "so has Cut");
    if (const QMimeData *cut = QApplication::clipboard()->mimeData(); seen && (!cut || cut->urls().size() != many))
        std::printf("  cut: status \"%s\",  %lld files, %s\n", qPrintable(window.statusText()), static_cast<long long>(cut ? cut->urls().size() : -1), cut ? qPrintable(cut->formats().join(QLatin1Char(','))) : "nothing");
    std::printf("  %lld ms for the three\n", static_cast<long long>(clock.elapsed()));
    QApplication::clipboard()->clear();

    // An export of a few rows far down the list.
    ctx.view->clearSelection();
    QItemSelection few;
    for (int row : {5, 30000, 30001, many - 1}) few.select(ctx.model->index(row, 0), ctx.model->index(row, ResultModel::ColumnCount - 1));
    ctx.view->selectionModel()->select(few, QItemSelectionModel::ClearAndSelect);
    const QString out = place.filePath(QStringLiteral("few.txt"));
    QString error;
    const bool exported = window.exportResults(out, &error, ResultsExport::Format::Text, true);
    QFile written(out);
    const QList<QByteArray> rows = written.open(QIODevice::ReadOnly) ? written.readAll().trimmed().split('\n') : QList<QByteArray>();
    check(exported && rows.size() == 4 && rows[0].contains("file 000005") && rows[1].contains("file 030000") && rows[2].contains("file 030001") && rows[3].contains("file 059999"), "an export of four rows far apart has these four");
    if (!exported || rows.size() != 4 || !rows[1].contains("file 030000") || !rows[3].contains("file 059999"))
        std::printf("  exported %d, %lld rows \"%s\" %s\n", exported, static_cast<long long>(rows.size()), rows.mid(0, 5).join('|').constData(), qPrintable(error));

    // What is deleted with its folder is no failure.
    QDir().mkpath(place.filePath(QStringLiteral("folder")));
    QStringList gone{place.filePath(QStringLiteral("folder")), place.filePath(QStringLiteral("folder/inside.txt")), place.filePath(QStringLiteral("beside.txt"))};
    for (const QString &path : {gone[1], gone[2]}) { QFile made(path); if (made.open(QIODevice::WriteOnly)) made.write("x"); }
    check(MainWindow::deleteFiles(gone, true, &error) == 2 && !QFileInfo::exists(gone[2]), "a folder and what is in it are deleted together, and the rest after them");
    {
        // One that something else deleted meanwhile does not keep the others (#354).
        QTemporaryDir some;
        QFile left(some.filePath(QStringLiteral("left.txt")));
        const bool made = left.open(QIODevice::WriteOnly);
        left.close();
        QString none, alone;
        const int went = MainWindow::deleteFiles({some.filePath(QStringLiteral("gone.txt")), left.fileName()}, true, &none);
        const int nothing = MainWindow::deleteFiles({some.filePath(QStringLiteral("gone.txt"))}, true, &alone);
        check(made && went == 1 && none.isEmpty() && !left.exists() && nothing == 0 && !alone.isEmpty(), "a file that is gone already does not keep the others from being deleted");
    }
    check(Behavior::few({QStringLiteral("a"), QStringLiteral("b")}) == QStringLiteral("a, b") && Behavior::few(QStringList(12, QStringLiteral("x"))).endsWith(QStringLiteral("x, and 2 more")), "a message names ten files at most");

    window.openFileList(QString());
    for (int i = 0; i < 200 && (ctx.model->isSearching() || ctx.model->isFileList()); ++i) pauseFor(20);

    // How long it takes with everything there is, for docs/BENCHMARKS.md: EVERYWHERE_WINDOWTEST_LONG=yes.
    if (qEnvironmentVariable("EVERYWHERE_WINDOWTEST_LONG") != QLatin1String("yes")) return;
    const auto timed = [&](const char *what, const std::function<void()> &run) {
        clock.restart();
        run();
        const qint64 returned = clock.elapsed();
        for (int i = 0; i < 3000 && ctx.model->isSearching(); ++i) pauseFor(10);
        std::printf("  %-28s %6lld ms, %6lld until the list is there, of %d rows\n", what, static_cast<long long>(returned), static_cast<long long>(clock.elapsed()), ctx.model->rowCount());
    };
    window.setQuery(QString());
    timed("everything", [&] { window.runSearch(); });
    for (int column : {ResultModel::Size, ResultModel::Path, ResultModel::Modified, ResultModel::Name}) timed("sorted", [&] { window.sortBy(column); });
    timed("Select All", [&] { ctx.view->selectAll(); });
    timed("Copy Path", [&] { window.copyPaths(false); });
    std::printf("  %lld lines\n", static_cast<long long>(QApplication::clipboard()->text().count(QLatin1Char('\n')) + 1));
    timed("Cut", [&] { window.runCommand(QStringLiteral("Edit/Cut")); });
    QApplication::clipboard()->clear();
    timed("Copy as CSV", [&] { window.copySelectedAs(5); });
    timed("Invert Selection", [&] { window.invertSelection(); });
    for (const char *name : {"all.txt", "all.csv", "all.efu"})
        timed(name, [&] { check(window.exportResults(place.filePath(QString::fromLatin1(name)), &error), name); });
    timed("the last row", [&] { ctx.view->scrollToBottom(); ctx.view->viewport()->repaint(); });
    // Every other one of the first 20,000 rows.
    QItemSelection comb;
    for (int row = 0; row < 20000; row += 2) comb.select(ctx.model->index(row, 0), ctx.model->index(row, ResultModel::ColumnCount - 1));
    timed("10,000 rows apart", [&] { ctx.view->selectionModel()->select(comb, QItemSelectionModel::ClearAndSelect); });
    timed("Copy Path of them", [&] { window.copyPaths(false); });
    timed("an export of them", [&] { check(window.exportResults(place.filePath(QStringLiteral("comb.txt")), &error, ResultsExport::Format::Text, true), "an export of rows apart"); });
    ctx.view->clearSelection();
}

#include "windowtest_part7.moc"
#include <QMutex>

// The time zone is changed while the window is open.
void section83(WindowTestContext &ctx) {
#ifndef Q_OS_WIN
    MainWindow &window = ctx.window;
    QTemporaryDir place;
    const QString list = place.filePath(QStringLiteral("zone.efu"));
    QFile file(list);
    if (file.open(QIODevice::WriteOnly)) {
        // 2026-07-18 21:30 UTC
        const qint64 when = QDateTime(QDate(2026, 7, 18), QTime(21, 30), QTimeZone::utc()).toSecsSinceEpoch();
        file.write("Filename,Size,Date Modified,Date Created,Attributes\r\n\"/ev-zone/summer.txt\",1," + QByteArray::number((when + 11644473600LL) * 10000000LL) + ",,0\r\n");
        file.close();
    }
    const QByteArray zone = qgetenv("TZ");
    const bool given = qEnvironmentVariableIsSet("TZ");
    window.setQuery(QString());
    window.openFileList(list);
    for (int i = 0; i < 500 && (ctx.model->isSearching() || ctx.model->rowCount() != 1); ++i) {
        QEventLoop pause;
        QTimer::singleShot(20, &pause, &QEventLoop::quit);
        pause.exec();
    }
    const auto in = [&](const char *name, const char *hour) {
        qputenv("TZ", name);
        const QString shown = ctx.model->index(0, ResultModel::Modified).data().toString();
        QString why, exported = place.filePath(QStringLiteral("out.csv"));
        const bool written = window.exportResults(exported, &why);
        QFile out(exported);
        const QByteArray text = written && out.open(QIODevice::ReadOnly) ? out.readAll() : QByteArray();
        ctx.settle([&] { window.setQuery(QStringLiteral("dm:%1").arg(QByteArray(hour) == "06:30" ? QStringLiteral("2026-07-19") : QStringLiteral("2026-07-18"))); window.runSearch(); });
        const bool found = ctx.model->rowCount() == 1;
        if (!shown.contains(QLatin1String(hour)) || !found) std::printf("  %s: shown '%s', found %d, exported %s\n", name, qPrintable(shown), found, text.right(120).constData());
        return shown.contains(QLatin1String(hour)) && found && written;
    };
    const bool west = in("America/New_York", "17:30"), same = in("Africa/Algiers", "22:30"), east = in("Asia/Tokyo", "06:30");
    if (given) qputenv("TZ", zone); else qunsetenv("TZ");
    ctx.check(west && same && east, "after a change of the time zone the window shows, searches and exports the dates of the new one");
    window.openFileList(QString());
    window.setQuery(QString());
    ctx.settle([&] { window.runSearch(); });
#endif
}

// Names that look like HTML, or turn the direction of the text (#321).
void section84(WindowTestContext &ctx) {
    ctx.window.show();  // hidden (as section 55 leaves it) it does not follow what changes
    const QString name = QStringLiteral("a<b>x</b><img src=/none>.txt"), turned = QStringLiteral("a") + QChar(0x202e) + QStringLiteral("gpj.exe");
    QString text;
    Qt::TextFormat format = Qt::AutoText;
    const auto ask = [&](const QString &question) {
        text.clear();
        QTimer::singleShot(0, &ctx.window, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) return;
            // What is on the screen is the label inside.
            if (auto *label = box->findChild<QLabel *>(QStringLiteral("qt_msgbox_label"))) {
                text = label->text();
                format = label->textFormat();
            }
            box->reject();
        });
        QMessageBox::question(&ctx.window, QStringLiteral("Delete"), question);
    };
    ask(QStringLiteral("Delete %1?").arg(name));
    ctx.check(text == QStringLiteral("Delete %1?").arg(name) && format == Qt::PlainText, "a question shows a name that looks like HTML as it is");
    ask(QStringLiteral("Delete %1?").arg(turned));
    ctx.check(text == QStringLiteral("Delete a%1gpj.exe?").arg(QChar(QChar::ReplacementCharacter)), "a question shows where a name turns the direction of the text");
    QWidget place;
    QLabel label(name, &place), bold(QStringLiteral("<b>x</b>"), &place);
    bold.setTextFormat(Qt::RichText);
    place.show();
    ctx.check(label.textFormat() == Qt::PlainText && bold.textFormat() == Qt::RichText, "a label shows a name that looks like HTML as it is");
    ctx.check(!Tooltips::plain(name).contains(QStringLiteral("<img")) && Tooltips::plain(QStringLiteral("a & b")) == QLatin1String("a & b"),
              "a tooltip shows a name that looks like HTML as it is");

    // What the service refused while it was busy is asked for again (#328).
    ctx.window.setQuery(QStringLiteral("file: ext:toml"));
    ctx.settle([&] { ctx.window.runSearch(); });
    const auto wait = [&](auto done) {
        for (int i = 0; i < 1500 && !done(); ++i) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return done();
    };
    const auto hash = [&] { return ctx.model->index(0, ResultModel::Sha1).data().toString().size() == 40; };
    const bool first = wait(hash);
    // (Only the answer with the number of the list that is shown is taken.)
    for (quint64 generation = 0; generation < 5000; ++generation)
        QMetaObject::invokeMethod(ctx.model, "onHashes", Qt::DirectConnection, Q_ARG(quint64, generation), Q_ARG(int, 0), Q_ARG(int, 1), Q_ARG(bool, false), Q_ARG(QVector<QByteArray>, {}), Q_ARG(bool, false));
    const bool gone = !hash();
    // The list is brought up to date meanwhile, as it is all the time on a drive in use (#370).
    const bool later = wait(hash);
    if (!first || !gone || !later)
        std::printf("  %s: there first %d, gone %d, later %d, %d rows, searching %d\n", qPrintable(ctx.model->index(0, 0).data().toString()), first, gone, later, ctx.model->rowCount(), ctx.model->isSearching());
    ctx.check(first && gone && later, "a hash the service refused while it was busy comes later");
    // Also when the list is brought up to date before it is asked for again, as it is all the time on a drive in use (#370).
    // In a list of its own: a window makes the search anew now and then, and asks for every hash again then.
    {
        ResultModel list(ctx.socket);
        bool ended = false, followed = false;
        QObject::connect(&list, &ResultModel::updateFinished, &list, [&](bool ok) { ended = true; followed = ok; });
        const auto there = [&] { return list.rowCount() > 0 && list.index(0, ResultModel::Sha1).data().toString().size() == 40; };
        bool before = false, refused = false, updated = false;
        // An update the list cannot follow (too much changed on the drive) ends in a new search, which a window makes.
        for (int tries = 0; tries < 5 && !followed; ++tries) {
            if (tries) std::printf("  the list could not be brought up to date, once more\n");
            ended = false;
            list.search(QStringLiteral("file: ext:toml"), 0, ev::SortName);
            before = wait([&] { return !list.isSearching() && there(); });
            for (quint64 generation = 0; generation < 100; ++generation)
                QMetaObject::invokeMethod(&list, "onHashes", Qt::DirectConnection, Q_ARG(quint64, generation), Q_ARG(int, 0), Q_ARG(int, 1), Q_ARG(bool, false), Q_ARG(QVector<QByteArray>, {}), Q_ARG(bool, false));
            refused = !there();
            updated = list.update() && wait([&] { return ended; }) && followed;
        }
        const bool after = wait(there);
        if (!before || !refused || !updated || !after) std::printf("  before %d, refused %d, updated %d, after %d, the first row is %s with \"%s\"\n", before, refused, updated, after, qPrintable(list.index(0, 0).data().toString() + QLatin1Char(' ') + list.index(0, ResultModel::Path).data().toString()), qPrintable(list.index(0, ResultModel::Sha1).data().toString()));
        ctx.check(before && refused && updated && after, "also when the list was brought up to date meanwhile");
    }

    // A selection in very many pieces, as when files come in between those that were all selected (#340).
    ctx.window.setQuery(QString());
    ctx.settle([&] { ctx.window.runSearch(); });
    QItemSelection pieces;
    for (int row = 0; row < qMin(ctx.model->rowCount(), 60000); row += 2)
        pieces.append(QItemSelectionRange(ctx.model->index(row, 0), ctx.model->index(row, ResultModel::ColumnCount - 1)));
    QElapsedTimer took;
    took.start();
    ctx.view->selectAll();
    ctx.view->selectionModel()->select(pieces, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    const bool chosen = ctx.view->selectionModel()->selection().size() == pieces.size();
    ctx.view->selectAll();
    std::printf("    %lld pieces: %lld ms\n", static_cast<long long>(pieces.size()), took.elapsed());
    ctx.check(chosen && ctx.view->selectionModel()->selection().size() == 1 && took.elapsed() < 1500, "everything is selected at once, and in 30,000 pieces");
    ctx.window.selectOnly(0);

    // The service replaced its index and did not take that selection: what it had before, everything, does not come back (#344).
    emit ctx.model->selectionTaken(false);
    emit ctx.model->selectionRestored({{0, static_cast<quint32>(ctx.model->rowCount() - 1)}});
    qint64 selected = 0;
    for (const QItemSelectionRange &r : ctx.view->selectionModel()->selection()) selected += r.height();
    ctx.check(selected <= 1, "a selection the service did not take is not replaced by the one before it");
    emit ctx.model->selectionTaken(true);

    // A new order while the search for another text is out: that text starts with nothing selected all the same (#346).
    ctx.window.setQuery(QStringLiteral("ext:toml"));
    ctx.settle([&] { ctx.window.runSearch(); });
    ctx.window.selectOnly(0);
    ctx.window.setQuery(QStringLiteral("ext:toml file:"));
    ctx.settle([&] {
        ctx.window.runSearch();
        ctx.window.refreshKeepingSelection();
    });
    ctx.check(ctx.model->rowCount() > 0 && ctx.window.selectedCount() == 0, "a refresh while another text is searched for does not bring the selection back");

    // Hashes and values of columns that are taken up while a search waits let it go first: they were read for the list before
    // it, which took seconds (#423).
    {
        std::atomic<quint64> latest{0}, unwanted{0};
        ServiceWorker worker(ctx.socket, &latest, &unwanted);
        worker.start();
        bool put = false, more = false;
        QObject::connect(&worker, &ServiceWorker::hashesReady, &worker, [&](quint64, int, int, bool ok, const QVector<QByteArray> &, bool further) {
            put = !ok;
            more = further;
        });
        worker.waiting = 1;
        worker.hashes(0, 0, 1, {});
        const bool gave = put && more;
        worker.waiting = 0;
        worker.hashes(0, 0, 1, {});
        ctx.check(gave && put && !more, "hashes that are read give way to a search that waits");
    }

#ifndef Q_OS_WIN
    // Files come while another tab or pane is worked in: the ones selected before are selected again, not what has their
    // rows now (#352).
    {
        QTemporaryDir place(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/selected-test-XXXXXX"));
        const auto make = [&](int number) {
            QFile file(place.filePath(QStringLiteral("chosen %1.txt").arg(number, 3, 10, QLatin1Char('0'))));
            return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        };
        for (int i = 50; i < 60; ++i) make(i);
        const auto waitFor = [](const std::function<bool()> &done, int ms) {
            QElapsedTimer waited;
            waited.start();
            while (!done()) {
                if (waited.hasExpired(ms)) return false;
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                QThread::msleep(2);
            }
            return true;
        };
        const auto holds = [&](int rows) { return waitFor([&] { return !ctx.model->isSearching() && ctx.model->rowCount() == rows && ctx.model->loadedRow(rows - 1); }, 20000); };
        const auto chosen = [](QTableView *view, const ResultModel *model) {
            QStringList names;
            for (const QModelIndex &row : view->selectionModel()->selectedRows())
                if (const ev::Row *file = model->loadedRow(row.row())) names << QString::fromUtf8(file->name());
            names.sort();
            return names;
        };
        const QStringList wanted = {QStringLiteral("chosen 053.txt"), QStringLiteral("chosen 054.txt")};
        const auto choose = [&](QTableView *view, const ResultModel *model) {
            view->clearSelection();
            for (int row = 0; row < model->rowCount(); ++row)
                if (const ev::Row *file = model->loadedRow(row); file && wanted.contains(QString::fromUtf8(file->name())))
                    view->selectionModel()->select(model->index(row, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        };
        ctx.window.newTab();
        const int tab = ctx.window.currentTab();
        ctx.window.setQuery(QStringLiteral("path:\"%1/\" chosen").arg(place.path()));
        ctx.settle([&] { ctx.window.runSearch(); });
        bool here = holds(10);
        choose(ctx.view, ctx.model);
        here = here && chosen(ctx.view, ctx.model) == wanted;
        const QString search = ctx.window.query();
        ctx.window.newTab();
        ctx.window.setQuery(search);
        ctx.settle([&] { ctx.window.runSearch(); });
        for (int i = 10; i < 13; ++i) make(i);
        here = here && holds(13);
        ctx.settle([&] { ctx.window.setCurrentTab(tab); });
        const bool kept = waitFor([&] { return chosen(ctx.view, ctx.model) == wanted; }, 3000);
        std::printf("  back on the tab: %s\n", qPrintable(chosen(ctx.view, ctx.model).join(QStringLiteral(", "))));
        ctx.check(here && kept, "files selected in a tab are selected when it is opened again, also when others came before them");

        // The same in a pane that is not the one worked in, and when that is clicked.
        ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Split Right")); });
        MirrorPane *mirror = ctx.window.paneMirror(0);
        const bool shown = mirror && waitFor([&] { return mirror->model()->rowCount() == 13 && mirror->model()->loadedRow(12); }, 10000);
        if (shown) choose(mirror->view(), mirror->model());
        for (int i = 20; i < 22; ++i) make(i);
        const bool more = shown && waitFor([&] { return mirror->model()->rowCount() == 15 && mirror->model()->loadedRow(14); }, 20000);
        const bool beside = more && waitFor([&] { return chosen(mirror->view(), mirror->model()) == wanted; }, 3000);
        if (more) std::printf("  in the pane beside: %s\n", qPrintable(chosen(mirror->view(), mirror->model()).join(QStringLiteral(", "))));
        ctx.check(beside, "and in a pane beside the one worked in, when files come before them");
        if (mirror) ctx.settle([&] { QMetaObject::invokeMethod(mirror, "resultsActivateRequested", Qt::DirectConnection); });
        const bool taken = waitFor([&] { return chosen(ctx.view, ctx.model) == wanted; }, 3000);
        std::printf("  in the pane clicked: %s\n", qPrintable(chosen(ctx.view, ctx.model).join(QStringLiteral(", "))));
        ctx.check(more && taken, "and when that pane is clicked");
        // A text typed, and another order before it is searched: a new search all the same, though it has the selected files too.
        ctx.window.searchBox()->setText(search + QStringLiteral(" 05"));
        ctx.window.sortBy(ResultModel::Size);
        const bool typed = waitFor([&] { return !ctx.window.searchWaits() && !ctx.model->isSearching() && ctx.model->rowCount() < 15 && ctx.model->rowCount() >= 2 && ctx.model->loadedRow(1); }, 10000);
        waitFor([] { return false; }, 300);
        std::printf("  after a text and an order: %s\n", qPrintable(chosen(ctx.view, ctx.model).join(QStringLiteral(", "))));
        ctx.check(typed && chosen(ctx.view, ctx.model).isEmpty(), "a new order right after typing does not select in the new list what was selected before");
        ctx.settle([&] { ctx.window.sortBy(ResultModel::Name); });
        // Another search, then the text of the first again, and to the other pane before that is searched (#363).
        ctx.settle([&] {
            ctx.window.setQuery(search + QStringLiteral(" 01"));
            ctx.window.runSearch();
        });
        ctx.window.setQuery(search);
        MirrorPane *other = ctx.window.paneMirror(1);
        if (other) ctx.settle([&] { QMetaObject::invokeMethod(other, "resultsActivateRequested", Qt::DirectConnection); });
        mirror = ctx.window.paneMirror(0);
        const bool there = other && mirror && waitFor([&] { return !mirror->model()->isSearching() && mirror->model()->rowCount() == 15 && mirror->model()->loadedRow(14); }, 10000);
        waitFor([] { return false; }, 300);
        if (there) std::printf("  in the pane left while typing: %s\n", qPrintable(chosen(mirror->view(), mirror->model()).join(QStringLiteral(", "))));
        ctx.check(there && chosen(mirror->view(), mirror->model()).isEmpty(), "a pane left with a search that was not made yet does not show what was selected in it before");
        // One pane, and split again: the pane left has what is selected now, not what it had when it was last beside another (#368).
        mirror = ctx.window.paneMirror(0);
        if (mirror) choose(mirror->view(), mirror->model());
        while (ctx.window.paneCount() > 1) ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Close Pane")); });
        while (ctx.window.tabCount() > 1) ctx.settle([&] { ctx.window.closeTab(ctx.window.tabCount() - 1); });
        ctx.window.setQuery(search);
        ctx.settle([&] { ctx.window.runSearch(); });
        const bool one = holds(15);
        ctx.window.selectOnly(0);
        const QStringList now = chosen(ctx.view, ctx.model);
        ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Split Right")); });
        mirror = ctx.window.paneMirror(0);
        const bool again = one && now.size() == 1 && mirror && waitFor([&] { return !mirror->model()->isSearching() && mirror->model()->rowCount() == 15 && chosen(mirror->view(), mirror->model()) == now; }, 5000);
        std::printf("  in the pane left by a split: %s\n", mirror ? qPrintable(chosen(mirror->view(), mirror->model()).join(QStringLiteral(", "))) : "(none)");
        ctx.check(again, "a pane left by a split has what was selected in it");
        // The same search made anew, and the window split before its answer: nothing is selected in what it brings (#368).
        while (ctx.window.paneCount() > 1) ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Close Pane")); });
        while (ctx.window.tabCount() > 1) ctx.settle([&] { ctx.window.closeTab(ctx.window.tabCount() - 1); });
        ctx.window.setQuery(search);
        ctx.settle([&] { ctx.window.runSearch(); });
        const bool same = holds(15);
        ctx.window.selectOnly(0);
        ctx.window.runSearch();
        ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Split Right")); });
        mirror = ctx.window.paneMirror(0);
        const bool came = same && mirror && waitFor([&] { return !mirror->model()->isSearching() && mirror->model()->rowCount() == 15 && mirror->model()->loadedRow(14); }, 5000);
        waitFor([] { return false; }, 300);
        std::printf("  in the pane left during a search: %s\n", mirror ? qPrintable(chosen(mirror->view(), mirror->model()).join(QStringLiteral(", "))) : "(none)");
        ctx.check(came && chosen(mirror->view(), mirror->model()).isEmpty(), "a pane left while its search is made anew does not have what was selected before");
        while (ctx.window.paneCount() > 1) ctx.settle([&] { ctx.window.runCommand(QStringLiteral("Split View/Close Pane")); });
        while (ctx.window.tabCount() > 1) ctx.window.closeTab(ctx.window.tabCount() - 1);
        // Another window, with an order and options of its own: this one keeps its list as it is, and what is selected (#386).
        {
            const bool all = holds(15);
            ctx.window.selectOnly(3);
            const QStringList picked = chosen(ctx.view, ctx.model);
            waitFor([] { return false; }, 500);
            QPointer<MainWindow> beside = ctx.window.createWindow();
            make(2);
            const bool grew = holds(16);
            waitFor([] { return false; }, 300);
            const QStringList kept = chosen(ctx.view, ctx.model);
            std::printf("  beside a new window: %s, then %s\n", qPrintable(picked.join(QStringLiteral(", "))), qPrintable(kept.join(QStringLiteral(", "))));
            ctx.check(all && grew && picked.size() == 1 && kept == picked, "opening another window does not lose what is selected in this one");
            beside->setMixFiles(true);
            beside->setQuery(search);
            beside->runSearch();
            waitFor([&] { return !beside->model()->isSearching() && beside->model()->rowCount() == 16; }, 5000);
            make(3);
            const bool more = holds(17);
            waitFor([] { return false; }, 300);
            ctx.check(more && chosen(ctx.view, ctx.model) == picked, "nor does another order in the other window");
            beside->setMixFiles(false);
            // What one of them keeps the other hears of, and does not write the old over it (#394).
            const Options was = ctx.window.options(), others = beside->options();
            Options one = was;
            one.dateNewestFirst = !was.dateNewestFirst;
            one.homeSearch = QStringLiteral("two windows");
            one.showStatusBar = !was.showStatusBar;
            ctx.window.keepOptions(one);
            const bool heard = beside->options().dateNewestFirst == one.dateNewestFirst && beside->options().homeSearch == one.homeSearch;
            const bool own = beside->options().showStatusBar == others.showStatusBar;
            Options two = beside->options();
            two.copyFolderSlash = !was.copyFolderSlash;
            beside->keepOptions(two);
            const Options stored = Options::load();
            ctx.check(heard && own && stored.dateNewestFirst == one.dateNewestFirst && stored.homeSearch == one.homeSearch && stored.copyFolderSlash == two.copyFolderSlash &&
                          ctx.window.options().copyFolderSlash == two.copyFolderSlash && ctx.window.options().showStatusBar == one.showStatusBar,
                      "an option changed in one window is changed in the other, which does not write its old one back; the status bar is each window's own");
            ctx.window.keepOptions(was);
            const QStringList before = loadHistory();
            ctx.window.rememberSearch();
            beside->setQuery(QStringLiteral("only in the other window"));
            beside->rememberSearch();
            const QStringList made = loadHistory();
            ctx.check(made.value(0) == QLatin1String("only in the other window") && made.value(1) == ctx.window.query().trimmed() && made.size() >= before.size(), "and the searches of both are in the history");
            beside->close();
            for (int gone : {2, 3}) QFile::remove(place.filePath(QStringLiteral("chosen 00%1.txt").arg(gone)));
            holds(15);
        }
        // All selected and one written to, which moves in a list sorted by date; the list is made anew right after, as an action
        // does, before the search that finds the moved one ends (#422).
        {
            ctx.settle([&] { ctx.window.sortBy(ResultModel::Modified); });
            const bool all = holds(15);
            ctx.view->selectAll();
            waitFor([] { return false; }, 500);
            int moved = 0;
            const auto again = QObject::connect(ctx.model, &ResultModel::updateFinished, ctx.model, [&] {
                if (chosen(ctx.view, ctx.model).size() != 14 || moved++) return;
                ctx.window.refreshKeepingSelection();
                ctx.window.refreshKeepingSelection();
            });
            const ev::Row *middle = ctx.model->waitForRow(7);
            QFile file(middle ? ev::decodePath(middle->path) : QString());
            const bool written = middle && file.open(QIODevice::WriteOnly) && file.write("moved") == 5;
            file.close();
            const bool seen = waitFor([&] { return moved > 0; }, 20000);
            waitFor([&] { return !ctx.model->isSearching() && !ctx.model->isUpdating(); }, 5000);
            waitFor([] { return false; }, 300);
            const int left = static_cast<int>(chosen(ctx.view, ctx.model).size());
            std::printf("  moved while selected: %d of 15 are, made anew %d times\n", left, moved);
            ctx.check(all && written && seen && left == 15, "a selected file that moves in the list stays selected when the list is made anew right after");
            ctx.settle([&] { ctx.window.sortBy(ResultModel::Name); });
            holds(15);
        }
        // Go To and Find while the list is made anew, with a file more at its top: the rows on screen are of the one before.
        const auto refreshed = [&](int number) {
            make(number);
            QThread::msleep(1500);  // the service has it by then; nothing runs here meanwhile
            ctx.window.refreshKeepingSelection();
        };
        const bool still = holds(15);
        refreshed(0);
        const bool went = ctx.window.goToResult(5, 1);
        const QStringList then = chosen(ctx.view, ctx.model);
        const bool came16 = holds(16);
        const QStringList fifth = chosen(ctx.view, ctx.model);
        std::printf("  the fifth file: %s, then %s\n", qPrintable(then.join(QStringLiteral(", "))), qPrintable(fifth.join(QStringLiteral(", "))));
        ctx.check(still && went && came16 && then.size() == 1 && fifth == then, "Go To while the list is made anew selects a file that stays selected");
        ctx.window.runCommand(QStringLiteral("Edit/Find..."));
        refreshed(1);
        ctx.window.findBar()->setText(QStringLiteral("055"));
        waitFor([&] { return !ctx.model->isSearching(); }, 5000);
        const QStringList found = chosen(ctx.view, ctx.model);
        std::printf("  found: %s\n", qPrintable(found.join(QStringLiteral(", "))));
        ctx.check(holds(17) && found == QStringList{QStringLiteral("chosen 055.txt")}, "Find selects the file it found in the list as it is");
        ctx.window.findBar()->hide();
        for (int gone : {0, 1}) QFile::remove(place.filePath(QStringLiteral("chosen 00%1.txt").arg(gone)));
        holds(15);

        // A large file being hashed: a search does not wait for that, and the hash comes all the same (#389, #390).
#ifndef Q_OS_WIN
        // A service that reads files for longer than it takes to answer anything else, without a word. Hanging up on it would
        // lose what it has read: a large file on a busy computer then never got its hash (#397).
        {
            const int quickly = ev::Client::quickAnswer.exchange(400), slowly = ev::Client::slowAnswer.exchange(3000);
            const QString path = place.filePath(QStringLiteral("slow.sock"));
            std::atomic<bool> ready = false, over = false;
            std::atomic<int> connections = 0;
            QMutex toldLock;
            QByteArray told;  // the property to sort by
            std::thread service([&] {
                QLocalServer server;
                server.listen(path);
                ready = true;
                while (!over) {
                    if (!server.waitForNewConnection(50)) continue;
                    ++connections;
                    const std::unique_ptr<QLocalSocket> with(server.nextPendingConnection());
                    while (!over && with->state() == QLocalSocket::ConnectedState) {
                        if (with->bytesAvailable() < 4 && !with->waitForReadyRead(50)) continue;
                        const quint32 size = qFromLittleEndian<quint32>(with->read(4).constData());
                        while (with->bytesAvailable() < size && with->waitForReadyRead(1000)) {}
                        const QByteArray request = with->read(size);
                        QByteArray answer(1, char(4));
                        if (request.startsWith(char(20))) {
                            const QMutexLocker lock(&toldLock);
                            told = request.mid(1);
                        }
                        if (request.startsWith(char(4))) {
                            if (request.size() > 1 && request[1] == char(7)) continue;  // no answer at all
                            QThread::msleep(1200);
                            answer = QByteArray(1, char(5)) + QByteArray(4, '\0');
                        } else if (request.startsWith(char(1))) {
                            QThread::msleep(1200);
                            answer = QByteArray(1, char(3)) + "at last";
                        }
                        const quint32 length = qToLittleEndian<quint32>(quint32(answer.size()));
                        with->write(reinterpret_cast<const char *>(&length), 4);
                        with->write(answer);
                        with->waitForBytesWritten(1000);
                    }
                }
            });
            while (!ready) QThread::msleep(1);
            auto client = std::make_unique<ev::Client>(path);
            QVector<QByteArray> list;
            QString error;
            const bool waited = client->hashes(2, 0, 1, &list, &error);
            const int once = connections;
            ctx.check(waited && once == 1, "a request that reads files is waited for longer than others");
            ev::Results found;
            const bool refused = !client->search(QStringLiteral("content:x"), 0, ev::SortName, 0, 0, 1, &found, &error);
            ctx.check(refused && error == QLatin1String("at last") && connections == 1, "and so is a search that nobody is told the progress of, which is sent once");
            // Another window sorts by another property (#407).
            client->setSortPropertyOverride(QStringLiteral("System.Author"));
            ev::Client::setSortProperty(QStringLiteral("System.Title"));
            client->hashes(2, 0, 1, &list, &error);
            const auto toldNow = [&] { const QMutexLocker lock(&toldLock); return told; };
            const QByteArray own = toldNow();
            client->setSortPropertyOverride({});
            client->hashes(2, 0, 1, &list, &error);
            ctx.check(own == "System.Author" && toldNow() == "System.Title", "a list keeps the property it is sorted by when another window sorts by another");
            ev::Client::setSortProperty({});
            QElapsedTimer clock;
            clock.start();
            int looks = 0;
            {
                ev::Client own(path);
                own.whileWaiting([&] { ++looks; return clock.elapsed() < 500; });
                // (The stand-in has one connection at a time.)
                client.reset();
                const bool cancelled = !own.hashes(7, 0, 1, &list, &error) && error == QLatin1String(ev::CancelledError);
                std::printf("  cancelled after %lld ms, asked %d times\n", static_cast<long long>(clock.elapsed()), looks);
                ctx.check(cancelled && clock.elapsed() < 1000 && looks > 4, "who waits is asked meanwhile, and can give up");
            }
            client = std::make_unique<ev::Client>(path);
            clock.start();
            std::thread cancel([&] {
                QThread::msleep(300);
                client->hurry();
                QThread::msleep(600);
                over = true;
            });
            const bool none = client->hashes(7, 0, 1, &list, &error);
            const qint64 took = clock.elapsed();
            cancel.join();
            service.join();
            std::printf("  hurried, given up after %lld ms\n", static_cast<long long>(took));
            ctx.check(!none && took < 2500, "but not after it was cancelled");
            ev::Client::quickAnswer = quickly;
            ev::Client::slowAnswer = slowly;
        }
        // A service that does not mind the first two cancels, as one that has not begun the search yet (#423).
        {
            const QString path = place.filePath(QStringLiteral("deaf.sock"));
            std::atomic<bool> ready = false, over = false, asked = false;
            std::atomic<int> cancels = 0;
            std::thread service([&] {
                QLocalServer server;
                server.listen(path);
                ready = true;
                std::vector<std::unique_ptr<QLocalSocket>> all;
                QLocalSocket *searching = nullptr;
                const auto answer = [](QLocalSocket *to, const QByteArray &body) {
                    const quint32 length = qToLittleEndian<quint32>(quint32(body.size()));
                    to->write(reinterpret_cast<const char *>(&length), 4);
                    to->write(body);
                    to->waitForBytesWritten(1000);
                };
                while (!over) {
                    if (server.waitForNewConnection(5)) all.emplace_back(server.nextPendingConnection());
                    for (const auto &with : all) {
                        if (with->state() != QLocalSocket::ConnectedState || (with->bytesAvailable() < 4 && !with->waitForReadyRead(1))) continue;
                        const quint32 size = qFromLittleEndian<quint32>(with->read(4).constData());
                        while (with->bytesAvailable() < size && with->waitForReadyRead(1000)) {}
                        const QByteArray request = with->read(size);
                        if (request.startsWith(char(1))) {
                            if (request.contains("slow")) {
                                searching = with.get();
                                cancels = 0;
                                asked = true;
                            } else {
                                answer(with.get(), QByteArray(1, char(3)) + "the other");
                            }
                            continue;
                        }
                        if (request.startsWith(char(9)) && ++cancels == 3 && searching) answer(std::exchange(searching, nullptr), QByteArray(1, char(3)) + ev::CancelledError);
                        answer(with.get(), QByteArray(1, char(4)));
                    }
                }
            });
            while (!ready) QThread::msleep(1);
            auto *list = new ResultModel(path);
            QString last;
            QObject::connect(list, &ResultModel::searchFinished, list, [&](bool, const QString &error, qint64) { last = error; });
            const auto begin = [&] {
                asked = false;
                last.clear();
                list->search(QStringLiteral("slow"), 0, 0);
                return waitFor([&] { return asked.load(); }, 5000);
            };
            QElapsedTimer clock;
            bool begun = begin();
            clock.start();
            list->search(QStringLiteral("other"), 0, 0);
            const qint64 held = clock.elapsed();
            const bool other = waitFor([&] { return last == QLatin1String("the other"); }, 5000);
            const qint64 typed = clock.elapsed();
            begun = begin() && begun;
            clock.start();
            list->cancelSearch();
            const bool cancelled = waitFor([&] { return last == QLatin1String(ev::CancelledError); }, 5000);
            const qint64 stopped = clock.elapsed();
            begun = begin() && begun;
            clock.start();
            delete list;
            const qint64 closed = clock.elapsed();
            over = true;
            service.join();
            std::printf("  cancels that come too early: another text after %lld ms (held up %lld), cancelled after %lld, closed after %lld\n", static_cast<long long>(typed),
                        static_cast<long long>(held), static_cast<long long>(stopped), static_cast<long long>(closed));
            ctx.check(begun && other && typed < 1500 && held < 50, "another text typed ends a search the service had not begun when it was told");
            ctx.check(cancelled && stopped < 1500 && closed < 1500, "and so do a cancel and closing the window");
        }
        {
            constexpr qint64 large = 500 << 20;
            QFile file(place.filePath(QStringLiteral("large.bin")));
            const bool sparse = file.open(QIODevice::WriteOnly) && file.resize(large);
            file.close();
            ctx.window.setQuery(QStringLiteral("path:\"%1/\" large").arg(place.path()));
            const bool listed = waitFor([&] {
                if (!ctx.model->isSearching() && ctx.model->rowCount() != 1) ctx.window.runSearch();
                return !ctx.model->isSearching() && ctx.model->rowCount() == 1 && ctx.model->loadedRow(0) && ctx.model->loadedRow(0)->size == quint64(large);
            }, 10000);
            waitFor([] { return false; }, 3500);  // (one written to just now would be begun again)
            const auto cell = [&] { return ctx.model->data(ctx.model->index(0, ResultModel::Sha256), Qt::DisplayRole).toString(); };
            cell();
            waitFor([] { return false; }, 1000);
            const bool under = cell().size() != 64;
            QElapsedTimer clock;
            clock.start();
            ctx.window.setQuery(search);
            ctx.window.runSearch();
            const bool quick = waitFor([&] { return !ctx.model->isSearching(); }, 20000) && clock.elapsed() < 1000;
            std::printf("  a search while a large file is hashed: %lld ms\n", static_cast<long long>(clock.elapsed()));
            ctx.check(sparse && listed && under && quick, "a search does not wait for the hashes of large files");
            ctx.window.setQuery(QStringLiteral("path:\"%1/\" large").arg(place.path()));
            ctx.settle([&] { ctx.window.runSearch(); });
            const bool whole = waitFor([&] { return cell().size() == 64; }, 60000);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            const QByteArray block(1 << 20, '\0');
            for (qint64 at = 0; at < large; at += block.size()) hash.addData(block);
            ctx.check(whole && cell().compare(QString::fromLatin1(hash.result().toHex()), Qt::CaseInsensitive) == 0, "and the hash comes, and is right, though it was stopped");
            file.remove();
            // More rows than one request may name (#404).
            {
                ev::Client client(ctx.socket);
                ev::Results found;
                QVector<QByteArray> values, single;
                QString error;
                const bool listed = client.search(QStringLiteral("file:"), ev::Fresh, ev::SortName, 0, 0, 600, &found, &error) && found.rows.size() == 600;
                const bool all = listed && client.columnValues(5, {}, 0, 600, &values, &error) && values.size() == 600;
                ctx.check(all && client.hashes(5, 599, 1, &single, &error) && single.size() == 1 && !single[0].isEmpty() && single[0] == values[599],
                          "the values of 600 rows come, each for its row");
            }
            // An export goes on where a request ran out of time (#398).
            {
                QFile other(place.filePath(QStringLiteral("slowly.bin")));
                const bool made = other.open(QIODevice::WriteOnly) && other.resize(large) && other.write("x") == 1;
                other.close();
                ctx.window.setQuery(QStringLiteral("path:\"%1/\" slowly").arg(place.path()));
                const bool there = waitFor([&] {
                    if (!ctx.model->isSearching() && ctx.model->rowCount() != 1) ctx.window.runSearch();
                    return !ctx.model->isSearching() && ctx.model->rowCount() == 1 && ctx.model->loadedRow(0) && ctx.model->loadedRow(0)->size == quint64(large);
                }, 10000);
                waitFor([] { return false; }, 3500);
                Options one;
                one.readSeconds = 1;
                one.columns = {ResultModel::Name, ResultModel::Sha256};
                ctx.window.applyOptions(one);
                const QString out = place.filePath(QStringLiteral("exported.csv"));
                QString why;
                clock.start();
                // A drive is read again meanwhile, and the service makes the list anew: it begins again (#402).
                const bool boot = IndexPages::mountPoints().contains(QStringLiteral("/boot"));
                std::thread rescan([&] {
                    QThread::msleep(1500);
                    QString ignored;
                    if (boot) ev::Client::rescanMount(ctx.socket, "/boot", &ignored);
                });
                const bool exported = ctx.window.exportResults(out, &why, ResultsExport::Format::Csv);
                rescan.join();
                QFile text(out);
                const QByteArray lines = text.open(QIODevice::ReadOnly) ? text.readAll() : QByteArray();
                hash.reset();
                hash.addData(QByteArrayView("x"));
                hash.addData(QByteArrayView(block).chopped(1));
                for (qint64 at = block.size(); at < large; at += block.size()) hash.addData(block);
                std::printf("  exported in %lld ms %s\n", static_cast<long long>(clock.elapsed()), qPrintable(why));
                ctx.check(made && there && exported && clock.elapsed() > 1000 && lines.toLower().contains(hash.result().toHex()), "an export with the hash of a file that takes several requests has it");
                ctx.window.applyOptions(Options());
                other.remove();
            }
            ctx.window.setQuery(search);
            ctx.settle([&] { ctx.window.runSearch(); });
        }
#endif

        // Too many to remember by their paths: it is said that they are not selected any more, until something else is (#360).
        for (int i = 0; i < 1100; ++i) make(1000 + i);
        ctx.window.newTab();
        const int full = ctx.window.currentTab();
        ctx.window.setQuery(QStringLiteral("path:\"%1/\" chosen").arg(place.path()));
        ctx.settle([&] { ctx.window.runSearch(); });
        bool all = waitFor([&] { return !ctx.model->isSearching() && ctx.model->rowCount() == 1115; }, 20000);
        ctx.view->selectAll();
        all = all && ctx.window.selectedCount() == 1115;
        ctx.window.newTab();
        make(5000);
        waitFor([] { return false; }, 1500);
        ctx.settle([&] { ctx.window.setCurrentTab(full); });
        const auto said = [&] { return ctx.window.statusText().contains(QLatin1String("no longer selected since the list changed: 1115")); };
        const bool told = waitFor(said, 5000);
        std::printf("  %s\n", qPrintable(ctx.window.statusText()));
        const int left = ctx.window.selectedCount();
        // A command on a file far down the list, whose row is not here, while the list is made anew: it waits for the row (#384).
#ifndef Q_OS_WIN
        const QString written = place.filePath(QStringLiteral("written"));
        Options custom;
        custom.customCommands.insert(QStringLiteral("Custom Open 2"), QStringLiteral("/bin/sh -c \"echo '%1' > '") + written + QStringLiteral("'\""));
        ctx.window.applyOptions(custom);
        waitFor([&] { return !ctx.model->isSearching(); }, 5000);
        const bool away = !ctx.model->loadedRow(900);
        ctx.window.refreshKeepingSelection();
        ctx.window.selectOnly(900);
        ctx.window.runCommand(QStringLiteral("File/Custom Open 2"));
        const QString status = ctx.window.statusText();
        const bool ran = waitFor([&] { return QFileInfo(written).size() > 0; }, 2000);
        std::printf("  far down: %d %d, %s\n", away, ran, qPrintable(status));
        ctx.check(away && (ran || status.contains(QLatin1String("could not be read"))), "a command on a file whose row is not here waits for it, or says that nothing was done");
        ctx.window.applyOptions(Options());
#endif
        ctx.window.selectOnly(1);
        const bool cleared = waitFor([&] { return !said(); }, 5000);  // (after a refresh that is under way)
        if (!all || !told || left != 0 || !cleared) std::printf("  all %d, told %d, left %d, still said %d\n", all, told, left, !cleared);
        ctx.check(all && told && left == 0 && cleared, "a selection too large to find again is said to be gone, until something else is selected");
        ctx.window.closeTab(ctx.window.tabCount() - 1);
        while (ctx.window.tabCount() > 1) ctx.window.closeTab(ctx.window.tabCount() - 1);
    }

    // A picture and a text replaced by others of the same size and date modified (#339).
    QTemporaryDir folder(QDir::fromNativeSeparators(qEnvironmentVariable("EVERYWHERE_TEST_FOLDER", QDir::homePath())) + QStringLiteral("/replaced-test-XXXXXX"));
    const QDateTime day(QDate(2001, 2, 3), QTime(4, 5));
    const auto put = [&](const QString &to, const std::function<void(const QString &)> &write) {
        const QString made = folder.filePath(QStringLiteral("new"));
        write(made);
        QFile file(made);
        if (file.open(QIODevice::ReadWrite)) file.setFileTime(day, QFileDevice::FileModificationTime);
        file.close();
        std::rename(QFile::encodeName(made).constData(), QFile::encodeName(to).constData());
    };
    const auto picture = [&](QColor color) {
        put(folder.filePath(QStringLiteral("a.bmp")), [&](const QString &to) {
            QImage image(300, 300, QImage::Format_RGB32);
            image.fill(color);
            image.save(to, "BMP");
        });
    };
    const auto lines = [&](const QByteArray &word) {
        put(folder.filePath(QStringLiteral("b.txt")), [&](const QString &to) {
            QFile file(to);
            if (file.open(QIODevice::WriteOnly)) file.write((word + '\n').repeated(500));
        });
    };
    picture(Qt::red);
    lines("walnut");
    const bool shown = ctx.window.options().showPreview;
    if (!shown) ctx.window.runCommand(QStringLiteral("View/Preview"));
    ctx.window.runCommand(QStringLiteral("View/Large Thumbnails"));
    ctx.window.setQuery(QStringLiteral("file: path:\"%1/\"").arg(folder.path()));
    const bool listed = wait([&] {
        if (ctx.model->rowCount() != 2) ctx.settle([&] { ctx.window.runSearch(); });
        return ctx.model->rowCount() == 2;
    });
    auto *pane = ctx.window.findChild<PreviewPane *>();
    const auto rowOf = [&](const char *name) {
        for (int row = 0; row < ctx.model->rowCount(); ++row)
            if (const ev::Row *r = ctx.model->waitForRow(row); r && r->name() == name) return row;
        return -1;
    };
    const auto thumbnail = [&](QColor color) {
        const QImage image = ctx.model->index(rowOf("a.bmp"), ResultModel::Name).data(Qt::DecorationRole).value<QPixmap>().toImage();
        return !image.isNull() && image.pixelColor(image.width() / 2, image.height() / 2) == color;
    };
    ctx.window.selectOnly(rowOf("b.txt"));
    const bool before = listed && pane && wait([&] { return pane->contentText().startsWith(QLatin1String("walnut")); }) && wait([&] { return thumbnail(Qt::red); });
    auto *text2 = pane ? pane->findChild<QPlainTextEdit *>() : nullptr;
    if (text2) text2->verticalScrollBar()->setValue(200);
    lines("cherry");
    picture(Qt::blue);
    ctx.check(before && wait([&] { return pane->contentText().startsWith(QLatin1String("cherry")); }),
              "the preview shows the text that replaced the one it showed, of the same size and date");
    ctx.check(text2 && text2->verticalScrollBar()->value() == 200, "and stays where it was scrolled to");
    ctx.check(before && wait([&] { return thumbnail(Qt::blue); }), "the thumbnail is of the picture that replaced the one before");
    ctx.window.runCommand(QStringLiteral("View/Details"));
    if (!shown) ctx.window.runCommand(QStringLiteral("View/Preview"));
#endif
}

// Files made to hold up who looks at them (#325); on Windows, long lists and slow searches (#404, #406, #407, #409).
void section85(WindowTestContext &ctx) {
#ifdef Q_OS_WIN
    // With the test's backend: what the checks of section 84 do with a stand-in for the service.
    const auto waitFor = [](const std::function<bool()> &done, int ms) {
        QElapsedTimer clock;
        clock.start();
        while (!done() && clock.elapsed() < ms) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        return done();
    };
    MainWindow &window = ctx.window;
    ResultModel *model = ctx.model;
    window.show();
    const QString queryBefore = window.query();
    const QList<int> columnsBefore = window.shownColumns();
    const int sortBefore = window.sortColumn();
    // 600 files, larger the later their name.
    constexpr int many = 600;
    QTemporaryDir place(indexedTestFolder() + QStringLiteral("/ev-pages-XXXXXX"));
    const QString tag = QFileInfo(place.path()).fileName();
    const auto make = [&](int i) {
        QFile file(place.filePath(QStringLiteral("%1-%2.dat").arg(tag).arg(i, 3, 10, QLatin1Char('0'))));
        if (file.open(QIODevice::WriteOnly)) file.write(QByteArray(i + 1, 'x'));
    };
    for (int i = 0; i < many; ++i) make(i);
    const auto numberOf = [](const ev::Row *row) { return row ? QString::fromUtf8(row->name()).section(QLatin1Char('-'), -1).section(QLatin1Char('.'), 0, 0).toInt() : -1; };
    const QString query = tag + QStringLiteral(" ext:dat size:>0");
    const int size = WindowsProperties::column(QStringLiteral("System.Size")), name = WindowsProperties::column(QStringLiteral("System.FileName"));
    window.showColumns({ResultModel::Name, size}, true);
    window.setQuery(query);
    window.sortBy(ResultModel::Name);
    window.setSortOrder(Qt::AscendingOrder);
    const bool listed = waitFor([&] {
        if (!model->isSearching() && model->rowCount() != many) window.runSearch();
        return !model->isSearching() && model->rowCount() == many;
    }, 30000);
    {
        ev::Client client(ctx.socket);
        ev::Results found;
        QVector<QByteArray> values;
        QString error;
        int right = 0;
        if (client.search(query, ev::Fresh, ev::SortName, 0, 0, many, &found, &error) && client.columnValues(0, QStringLiteral("System.Size"), 0, many, &values, &error))
            for (int i = 0; i < values.size() && i < found.rows.size(); ++i) right += ResultModel::propertyValue(values[i]).toString().remove(QRegularExpression(QStringLiteral("\\D"))).toInt() == numberOf(&found.rows[i]) + 1;
        if (right != many) std::printf("  %d of %d files listed, %lld values, %d right %s\n", model->rowCount(), many, static_cast<long long>(values.size()), right, qPrintable(error));
        ctx.check(listed && right == many, "a Windows property of 600 files comes, each for its file");
    }
    // The column, first where the list opens and then at once far down.
    const auto filled = [&](int from, int to) {
        int right = 0;
        for (int row = from; row < to; ++row)
            right += model->index(row, size).data().toString().remove(QRegularExpression(QStringLiteral("\\D"))).toInt() == numberOf(model->loadedRow(row)) + 1 && numberOf(model->loadedRow(row)) == row;
        return right == to - from;
    };
    window.view()->scrollToTop();
    const bool top = waitFor([&] { return filled(0, 40); }, 10000);
    window.view()->scrollTo(model->index(many - 1, 0));
    const bool bottom = waitFor([&] { return filled(many - 60, many); }, 10000);
    ctx.check(top && bottom, "a Windows property's column has each file's own value, also far down the list");
    // Icons: a program has its own, read in a thread, and none is asked for again when the list is painted again.
    {
        FileIcons::pretend([](const QString &path, int px) {
            QThread::msleep(400);
            QImage image(px, px, QImage::Format_ARGB32_Premultiplied);
            image.fill(path.startsWith(QLatin1String("shell-icon.")) ? Qt::green : path.contains(QLatin1String("one")) ? Qt::red : Qt::blue);
            return path.contains(QLatin1String("none")) ? QImage() : image;
        });
        for (const char *file : {"a-one.exe", "b-two.exe", "c-none.exe", "d-text.txt"}) {
            QFile made(place.filePath(tag + QLatin1Char('-') + QLatin1String(file)));
            if (made.open(QIODevice::WriteOnly)) made.write("x");
        }
        window.sortBy(ResultModel::Name);
        window.setSortOrder(Qt::AscendingOrder);
        window.setQuery(tag + QStringLiteral(" ext:exe;txt"));
        const bool four = waitFor([&] {
            if (!model->isSearching() && model->rowCount() != 4) window.runSearch();
            return !model->isSearching() && model->rowCount() == 4 && model->waitForRow(3);
        }, 30000);
        const auto drawn = [&](int row) { return model->index(row, ResultModel::Name).data(Qt::DecorationRole).value<QIcon>().pixmap(QSize(48, 48), 1.0).toImage(); };
        const auto is = [&](int row, QColor color) { const QImage image = drawn(row); return !image.isNull() && image.pixelColor(image.width() / 2, image.height() / 2) == color; };
        drawn(3);
        QElapsedTimer clock;
        clock.start();
        const QImage before = drawn(0);
        const qint64 took = clock.elapsed();
        const bool plain = !before.isNull() && before == drawn(1) && before == drawn(2) && before == drawn(3) && !is(0, Qt::red) && !is(0, Qt::green);
        if (!four || !plain || took >= 300) std::printf("  four %d, plain %d, %lld ms\n", four, plain, static_cast<long long>(took));
        ctx.check(four && plain && took < 300, "files have a plain icon at once while theirs are read");
        ctx.check(waitFor([&] { return is(0, Qt::red) && is(1, Qt::blue) && is(2, Qt::green) && is(3, Qt::green); }, 10000), "then each has its own, and one without keeps its type's");
        window.view()->viewport()->repaint();
        const int asked = FileIcons::shared()->asked();
        for (int i = 0; i < 20; ++i) window.view()->viewport()->repaint();
        ctx.check(FileIcons::shared()->asked() == asked, "painting the list again asks Windows for no icon again");
        FileIcons::pretend({});
        window.showColumns({ResultModel::Name, size}, true);
        window.setQuery(query);
        waitFor([&] {
            if (!model->isSearching() && model->rowCount() != many) window.runSearch();
            return !model->isSearching() && model->rowCount() == many;
        }, 30000);
    }
    // Two windows, each sorted by another property, while files come (#407).
    {
        QPointer<MainWindow> beside = window.createWindow();
        beside->show();
        beside->setQuery(query);
        beside->showColumns({ResultModel::Name, name}, true);
        beside->sortBy(name);
        beside->setSortOrder(Qt::DescendingOrder);
        window.sortBy(size);
        window.setSortOrder(Qt::AscendingOrder);
        const auto ordered = [&](MainWindow *of, bool up, int count) {
            ResultModel *rows = of->model();
            if (rows->isSearching() || rows->rowCount() != count) return false;
            int last = up ? -1 : 100000;
            for (int row = 0; row < count; ++row) {
                const int number = numberOf(rows->waitForRow(row));
                if (number < 0 || (up ? number <= last : number >= last)) return false;
                last = number;
            }
            return true;
        };
        const bool first = waitFor([&] { return ordered(&window, true, many) && ordered(beside, false, many); }, 20000);
        for (int i = 0; i < 5; ++i) {
            make(many + i);
            waitFor([] { return false; }, 300);
        }
        const bool then = waitFor([&] { return ordered(&window, true, many + 5) && ordered(beside, false, many + 5); }, 20000);
        if (!first || !then) std::printf("  in order %d, then %d: %d and %d rows\n", first, then, model->rowCount(), beside->model()->rowCount());
        ctx.check(first && then, "two windows sorted by different Windows properties keep their own order while files come");
        beside->close();
    }
    // A search of contents says how far it is, and ends when cancelled or when another text is typed (#406, #409).
    const auto toRead = [&] {
        ev::Client client(ctx.socket);
        ev::Results found;
        QString error;
        return client.search(QStringLiteral("file: \"C:\\Windows\\\" size:1..32kb"), ev::Fresh, ev::SortName, 0, 0, 0, &found, &error) ? found.total : 0;
    }();
    if (toRead < 5000) {
        std::printf("  skipped: the folder is too small: %llu files of C:\\Windows to search the contents of (EVERYWHERE_TEST_FOLDER=C:\\ has them)\n", static_cast<unsigned long long>(toRead));
    } else {
        const QString slow = QStringLiteral("file: \"C:\\Windows\\\" size:1..32kb content:\"no file has these words %1\"").arg(QCoreApplication::applicationPid());  // small ones: a search may read 2 GB
        const auto another = [&](int n) { return QString(slow).replace(QStringLiteral("no file"), QStringLiteral("not one file %1").arg(n)); };
        window.sortBy(ResultModel::Name);
        QList<quint64> told;
        quint64 outOf = 0;
        const auto progress = QObject::connect(model, &ResultModel::searchProgress, model, [&](quint64 done, quint64 all, int) {
            if (all > 0 && (told.isEmpty() || done > told.last())) told << done;
            outOf = qMax(outOf, all);
        });
        const auto begin = [&](const QString &text) {
            told.clear();
            window.setQuery(text);
            window.runSearch();
            return waitFor([&] { return told.size() >= 3 || !model->isSearching(); }, 12000) && model->isSearching();
        };
        const bool moved = begin(slow);
        std::printf("  a search of contents: %lld steps told, %llu of %llu\n", static_cast<long long>(told.size()), static_cast<unsigned long long>(told.isEmpty() ? 0 : told.last()), static_cast<unsigned long long>(outOf));
        ctx.check(moved && outOf > 0, "a search of contents says how far it is");
        QElapsedTimer clock;
        clock.start();
        window.cancelQuery();
        const bool cancelled = waitFor([&] { return !model->isSearching(); }, 10000);
        const qint64 stopping = clock.elapsed();
        const bool again = begin(another(1));
        clock.start();
        window.setQuery(query);
        window.runSearch();
        const bool other = waitFor([&] { return !model->isSearching() && model->rowCount() == many + 5; }, 10000);
        std::printf("  cancelled after %lld ms, another text after %lld ms\n", static_cast<long long>(stopping), static_cast<long long>(clock.elapsed()));
        if (!again || !other) std::printf("  begun %d, %d rows, searching %d, \"%s\"\n", again, model->rowCount(), model->isSearching(), qPrintable(window.statusText()));
        ctx.check(cancelled && stopping < 1000 && again && other && clock.elapsed() < 2000, "and stops at once when cancelled or when another text is typed");
        // The same at other moments of the search.
        int late = 0;
        for (int after : {0, 5, 20, 60, 150, 280, 400, 900, 1100, 1600}) {
            window.setQuery(another(2 + after));
            window.runSearch();
            QElapsedTimer passing;
            passing.start();
            waitFor([&] { return passing.elapsed() >= after; }, after + 50);
            window.setQuery(query);
            clock.start();
            window.runSearch();
            const bool there = waitFor([&] { return !model->isSearching() && model->rowCount() == many + 5; }, 4000);
            if (there && clock.elapsed() < 2000) continue;
            ++late;
            std::printf("  typed after %d ms: %lld ms, %d rows, searching %d, \"%s\"\n", after, static_cast<long long>(clock.elapsed()), model->rowCount(), model->isSearching(), qPrintable(window.statusText()));
        }
        ctx.check(late == 0, "also when it is typed at any moment of the search");
        // Closed to the tray after a second of it: nothing is asked, the window goes and the search ends.
        {
            const Options optionsBefore = window.options();
            Options tray = optionsBefore;
            tray.runInBackground = true;
            window.applyOptions(tray);
            int asked = 0;
            window.setCancelAsker([&](bool) {
                ++asked;
                return false;
            });
            const bool begun = begin(another(5000)) && waitFor([&] { return model->searchingFor() > 1100; }, 3000);
            clock.start();
            window.close();
            const bool ended = waitFor([&] { return !model->isSearching(); }, 5000);
            const qint64 took = clock.elapsed();
            window.setCancelAsker([](bool) { return true; });
            if (!begun || asked || !ended || took >= 2000)
                std::printf("  begun %d, asked %d times, ended %d after %lld ms, visible %d, \"%s\"\n", begun, asked, ended, static_cast<long long>(took), window.isVisible(), qPrintable(window.query()));
            ctx.check(begun && asked == 0 && !window.isVisible() && ended && took < 2000, "closing the window to the tray ends a slow search and asks nothing");
            window.applyOptions(optionsBefore);
            window.show();
        }
        // What a window that is closed for good leaves: its list, which waits for the thread the search is in.
        {
            auto *gone = new ResultModel(ctx.socket);
            int steps = 0;
            QObject::connect(gone, &ResultModel::searchProgress, gone, [&](quint64, quint64, int) { ++steps; });
            gone->search(another(6000), 0, 0);
            const bool begun = waitFor([&] { return steps >= 3; }, 12000) && gone->isSearching();
            clock.start();
            delete gone;
            const qint64 took = clock.elapsed();
            std::printf("  begun %d, gone after %lld ms\n", begun, static_cast<long long>(took));
            ctx.check(begun && took < 700, "and a window closed for good does not wait for its search");
        }
        QObject::disconnect(progress);
    }
    window.showColumns(columnsBefore, true);
    window.sortBy(sortBefore);
    window.setSortOrder(Qt::AscendingOrder);
    window.setQuery(queryBefore);
    ctx.settle([&] { window.runSearch(); });
#else
    QTemporaryDir place;
    const auto write = [&](const char *name, const QByteArray &data) {
        QFile file(place.filePath(QString::fromLatin1(name)));
        if (file.open(QIODevice::WriteOnly)) file.write(data);
        return file.fileName();
    };
    PreviewPane pane;
    pane.resize(500, 400);
    pane.show();
    QElapsedTimer clock;
    // How long until it is shown, and the longest time the window could do nothing else.
    qint64 longest = 0;
    const auto look = [&](const QString &path, const QString &query = {}) {
        QEventLoop loop;
        const auto c = QObject::connect(&pane, &PreviewPane::loaded, &loop, &QEventLoop::quit);
        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        QElapsedTimer beat;
        longest = 0;
        QTimer pulse;
        QObject::connect(&pulse, &QTimer::timeout, &pulse, [&] { longest = qMax(longest, beat.restart()); });
        ev::Row row;
        row.path = QFile::encodeName(path);
        row.size = QFileInfo(path).size();
        clock.start();
        beat.start();
        pulse.start(5);
        pane.preview(&row, query);
        loop.exec();
        QObject::disconnect(c);
        pane.grab();
        QEventLoop rest;
        QTimer::singleShot(30, &rest, &QEventLoop::quit);
        rest.exec();
        const qint64 took = clock.elapsed();
        std::printf("  %s: %lld ms, busy %lld ms, %s\n", qPrintable(QFileInfo(path).fileName()), static_cast<long long>(took), static_cast<long long>(longest), qPrintable(pane.note()));
        return took;
    };
    const auto memory = [] {
        QFile status(QStringLiteral("/proc/self/status"));
        if (!status.open(QIODevice::ReadOnly)) return 0;
        const QByteArray all = status.readAll();
        return all.mid(all.indexOf("VmHWM:") + 6, 20).trimmed().split(' ').value(0).toInt() / 1024;
    };
    const int before = memory();
    const QString pipe = place.filePath(QStringLiteral("pipe.png")), zero = place.filePath(QStringLiteral("zero.png"));
    ::mkfifo(QFile::encodeName(pipe).constData(), 0600);
    QFile::link(QStringLiteral("/dev/zero"), zero);
    // A picture of 30,000 by 30,000 points in a few kilobytes, one that says it has more than there can be, and a drawing
    // that shows itself a billion times.
    const auto chunk = [](const QByteArray &kind, const QByteArray &data) {
        QByteArray out(4, 0);
        qToBigEndian<quint32>(static_cast<quint32>(data.size()), out.data());
        const QByteArray body = kind + data;
        quint32 crc = 0xffffffffu;
        for (const char c : body) {
            crc ^= static_cast<uchar>(c);
            for (int i = 0; i < 8; ++i) crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1;
        }
        QByteArray end(4, 0);
        qToBigEndian<quint32>(~crc, end.data());
        return out + body + end;
    };
    const auto png = [&](quint32 side, qsizetype bytes) {
        QByteArray head(13, 0);
        qToBigEndian<quint32>(side, head.data());
        qToBigEndian<quint32>(side, head.data() + 4);
        head[8] = 8;
        head[9] = 2;
        return QByteArray("\x89PNG\r\n\x1a\n") + chunk("IHDR", head) + chunk("IDAT", qCompress(QByteArray(bytes, 0), 9).mid(4)) + chunk("IEND", {});
    };
    const QString big = write("big.png", png(14000, 14000LL * (14000 * 3 + 1) / 8)), more = write("more.png", png(0x7fffffff, 100));
    QByteArray nested = "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"100\" height=\"100\"><defs><g id=\"a0\"><rect width=\"9\" height=\"9\"/></g>";
    for (int i = 1; i < 10; ++i) nested += "<g id=\"a" + QByteArray::number(i) + "\">" + QByteArray("<use xlink:href=\"#a" + QByteArray::number(i - 1) + "\"/>").repeated(10) + "</g>";
    const QString drawing = write("nested.svg", nested + "</defs><use xlink:href=\"#a9\"/></svg>");
    const QString line = write("line.txt", QByteArray(4 << 20, 'x')), arabic = write("marks.txt", QStringLiteral("\u0627\u0300\u0301").repeated(300000).toUtf8());
    ctx.check(look(pipe) < 3000 && look(zero) < 3000, "a pipe and a device with the name of a picture hold up no preview");
    ctx.check(look(big) < 12000 && longest < 500 && look(more) < 3000, "a picture that is far bigger than its file holds up no preview");
    const QString plain = write("plain.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"50\"><rect width=\"100\" height=\"50\" fill=\"red\"/></svg>");
    ctx.check(look(plain) < 3000 && pane.details().contains(QStringLiteral("Picture: 100 x 50")), "a drawing is shown");
    ctx.check(look(drawing) < 9500 && longest < 500 && pane.note().contains(QStringLiteral("cannot be drawn")), "a drawing that repeats itself without end is given up");
    const bool one = look(line) < 3000 && longest < 700, two = look(arabic) < 3000 && longest < 700;
    ctx.check(one && two, "a text in one long line does not stop the window");
    // The whole of it with the matches marked.
    pane.setWholeFile(true);
    const QString word = write("word.txt", QByteArray(4 << 20, 'x') + " word " + QByteArray(3 << 20, 'y'));
    ctx.check(look(word, QStringLiteral("content:word")) < 8000 && longest < 1000 && pane.matchText().startsWith(QStringLiteral("Line 1")), "nor does the whole of one with its matches marked");
    pane.setWholeFile(false);
    // Thumbnails: the pipe and the device come first, and a good picture must still arrive soon.
    {
        QImage fine(300, 300, QImage::Format_RGB32);
        fine.fill(Qt::red);
        const QString good = place.filePath(QStringLiteral("good.png"));
        fine.save(good);
        Thumbnails thumbnails;
        for (int i = 0; i < 20; ++i) {
            const QString another = place.filePath(QStringLiteral("pipe%1.png").arg(i));
            ::mkfifo(QFile::encodeName(another).constData(), 0600);
            thumbnails.lookup(another, 1, 64);
        }
        thumbnails.lookup(zero, 1, 64);
        thumbnails.lookup(big, 1, 64);
        clock.start();
        while (thumbnails.lookup(good, 1, 64).isNull() && clock.elapsed() < 15000) {
            QEventLoop loop;
            QTimer::singleShot(20, &loop, &QEventLoop::quit);
            loop.exec();
        }
        std::printf("  the thumbnail after %lld ms\n", static_cast<long long>(clock.elapsed()));
        ctx.check(clock.elapsed() < 5000, "a pipe with the name of a picture keeps no thumbnail waiting");
    }
    std::printf("  memory: %d MB before, %d MB at most\n", before, memory());
    ctx.check(memory() < before + 900, "and none of them takes memory without a limit");
#endif
}

// The split view by its keys alone, as somebody works with it, with two columns of two panes; then keys and drops at
// random, which may lose no tab.
void section86(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    const auto pump = [](int ms) {
        QElapsedTimer clock;
        clock.start();
        do QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        while (clock.elapsed() < ms);
    };
    const Qt::KeyboardModifiers cs = Qt::ControlModifier | Qt::ShiftModifier, ca = Qt::ControlModifier | Qt::AltModifier, csa = cs | Qt::AltModifier, as = Qt::AltModifier | Qt::ShiftModifier;
    // A key goes to the widget that has the keyboard, in the search box and in the list by turns.
    int presses = 0, lost = 0;
    const auto press = [&](int key, Qt::KeyboardModifiers mods) {
        QWidget *to = QApplication::focusWidget();
        if (!to || !window.isAncestorOf(to)) {
            ++lost;
            window.activateWindow();
            to = window.searchBox();
            to->setFocus();
        }
        ++presses;
        const bool taken = qt_sendShortcutOverrideEvent(to, 0, key, mods, QString(), false, 1);
        pump(20);
        return taken;
    };
    const auto here = [&] { return window.searchText(); };
    const auto name = [&](const QString &text) {
        window.setQuery(text);
        window.runSearch();
        pump(20);
    };
    // Every tab of every pane, by its text.
    const auto tabs = [&] {
        QStringList all;
        for (int p = 0; p < window.paneCount(); ++p) {
            if (p == window.hostPaneIndex())
                for (int i = 0; i < window.tabCount(); ++i) all << window.tabText(i);
            else if (const MirrorPane *m = window.paneMirror(p))
                for (int i = 0; i < m->tabs()->count(); ++i) all << m->tabs()->tabText(i);
        }
        all.sort();
        return all;
    };
    const auto alone = [&] {
        if (window.paneCount() > 1) window.unsplit();
        while (window.tabCount() > 1) window.closeTab(window.tabCount() - 1);
        pump(20);
    };
    const QString before = here();
    const Options was = Options::load();
    Options grid = was;
    grid.splitColumns = 2;
    grid.splitRows = 2;
    window.applyOptions(grid);
    window.resize(1200, 800);
    window.show();
    window.activateWindow();
    alone();
    window.searchBox()->setFocus();
    pump(50);

    // Left above "one", right above "two", right below "three", left below "four".
    name(QStringLiteral("one"));
    bool ok = press(Qt::Key_Backslash, Qt::ControlModifier) && window.paneCount() == 2;
    name(QStringLiteral("two"));
    ok = ok && press(Qt::Key_Backslash, cs) && window.paneCount() == 3;
    name(QStringLiteral("three"));
    ctx.check(ok && window.columnPaneCounts() == QList<int>({1, 2}), "Ctrl+\\ splits to the right and Ctrl+Shift+\\ downward");
    press(Qt::Key_Left, ca);
    ok = here() == QStringLiteral("one") && press(Qt::Key_Backslash, cs);
    name(QStringLiteral("four"));
    ctx.check(ok && window.columnPaneCounts() == QList<int>({2, 2}), "Ctrl+Alt+Left goes to the pane on the left, which can be split too");
    press(Qt::Key_Backslash, Qt::ControlModifier);
    press(Qt::Key_Backslash, cs);
    ctx.check(window.paneCount() == 4 && here() == QStringLiteral("four"), "a full layout takes no fifth pane");
    const auto walk = [&](const QList<QPair<int, const char *>> &steps, Qt::KeyboardModifiers mods) {
        for (const auto &[key, expected] : steps) {
            press(key, mods);
            if (here() != QLatin1String(expected)) {
                std::printf("  expected %s, in %s\n", expected, qPrintable(here()));
                return false;
            }
        }
        return true;
    };
    ctx.check(walk({{Qt::Key_Right, "three"}, {Qt::Key_Up, "two"}, {Qt::Key_Left, "one"}, {Qt::Key_Down, "four"}, {Qt::Key_Down, "four"}, {Qt::Key_Left, "four"}}, ca),
              "Ctrl+Alt+arrows go round four panes, and stay at the edges");
    for (const int key : {Qt::Key_PageDown, Qt::Key_PageUp}) {
        QStringList seen;
        for (int i = 0; i < 4; ++i) {
            press(key, ca);
            seen << here();
        }
        const bool back = seen.last() == QStringLiteral("four");
        seen.removeDuplicates();
        ctx.check(back && seen.size() == 4, key == Qt::Key_PageDown ? "Ctrl+Alt+PgDn visits every pane and comes back" : "and Ctrl+Alt+PgUp the other way");
    }
    // A tab carried round, and along its bar.
    window.newTab();
    name(QStringLiteral("five"));
    const QStringList five = tabs();
    ok = walk({{Qt::Key_Right, "five"}}, csa) && window.tabCount() == 2 && walk({{Qt::Key_Up, "five"}}, csa) && window.tabCount() == 2 && walk({{Qt::Key_Left, "five"}}, csa);
    ctx.check(ok && window.paneCount() == 4 && window.tabCount() == 2 && window.tabText(0) == QStringLiteral("one") && tabs() == five, "Ctrl+Shift+Alt+arrows carry the tab from pane to pane");
    press(Qt::Key_PageUp, as);
    ok = window.tabText(0) == QStringLiteral("five") && here() == QStringLiteral("five");
    press(Qt::Key_PageDown, as);
    ctx.check(ok && window.tabText(1) == QStringLiteral("five") && here() == QStringLiteral("five"), "Alt+Shift+PgUp and PgDn move the tab along its bar");
    ok = press(Qt::Key_PageDown, csa) && here() == QStringLiteral("five") && press(Qt::Key_PageUp, csa) && here() == QStringLiteral("five");
    ctx.check(ok && window.paneCount() == 4 && tabs() == five && window.tabText(0) == QStringLiteral("one"), "Ctrl+Shift+Alt+PgDn and PgUp carry it to the next pane and back");
    press(Qt::Key_W, ca);
    ctx.check(window.paneCount() == 3 && tabs() == five && here() == QStringLiteral("five"), "Ctrl+Alt+W closes the pane and keeps its tabs");
    ctx.check(lost == 0, "a pane that takes the work takes the keyboard");
    if (lost) std::printf("  the keyboard was nowhere %d of %d times\n", lost, presses);

    // None of the keys is one that the search box or the list takes first.
    {
        QStringList scoped, taken;
        for (const CommandInfo &c : window.commands())
            for (const QString &key : c.defaults)
                if (key.startsWith(QLatin1Char('['))) scoped << key.mid(key.indexOf(QLatin1Char(']')) + 1);
        int keys = 0;
        for (const CommandInfo &c : window.commands())
            if (c.id.startsWith(QLatin1String("Split View/")))
                for (const QString &key : c.defaults) {
                    ++keys;
                    if (scoped.contains(key)) taken << c.id;
                }
        if (!taken.isEmpty()) std::printf("  %s\n", qPrintable(taken.join(QStringLiteral(", "))));
        ctx.check(keys >= 17 && !scoped.isEmpty() && taken.isEmpty(), "no key of the split view is taken by the search box or the list");
    }

    // docs/KEYBOARD_SHORTCUTS.md lists the keys as they are; EVERYWHERE_WRITE_SHORTCUTS=1 writes the list anew.
    {
        QMap<QString, QString> groups;
        for (const CommandInfo &c : window.commands()) {
            QMap<QString, QStringList> places;  // where the key works, by the key
            QStringList order, keys;
            for (QString key : c.defaults) {
                QString place;
                if (key.startsWith(QLatin1Char('['))) {
                    const int end = static_cast<int>(key.indexOf(QLatin1Char(']')));
                    place = key.mid(1, end - 1) == QLatin1String("Search Edit") ? QStringLiteral("search box") : QStringLiteral("list");
                    key = key.mid(end + 1);
                }
                if (!order.contains(key)) order << key;
                if (!place.isEmpty()) places[key] << place;
            }
            for (const QString &key : std::as_const(order)) keys << QLatin1Char('`') + key + QLatin1Char('`') + (places.contains(key) ? QStringLiteral(" (%1)").arg(places[key].join(QStringLiteral(", "))) : QString());
            const int slash = static_cast<int>(c.id.indexOf(QLatin1Char('/')));
            if (!keys.isEmpty()) groups[c.id.left(slash)] += QStringLiteral("| %1 | %2 |\n").arg(c.id.mid(slash + 1).replace(QLatin1Char('/'), QStringLiteral(" > ")), keys.join(QStringLiteral(", ")));
        }
        QString list;
        for (auto it = groups.cbegin(); it != groups.cend(); ++it) list += QStringLiteral("### %1\n\n| Command | Shortcut |\n|---|---|\n%2\n").arg(it.key(), it.value());
        list.chop(1);
        QFile page(QStringLiteral("docs/KEYBOARD_SHORTCUTS.md"));
        if (page.open(QIODevice::ReadOnly)) {
            const QString text = QString::fromUtf8(page.readAll()).remove(QLatin1Char('\r'));
            page.close();
            const QString mark = QStringLiteral("said behind it.\n\n");
            const int at = static_cast<int>(text.indexOf(mark) + mark.size());
            if (qEnvironmentVariableIsSet("EVERYWHERE_WRITE_SHORTCUTS") && page.open(QIODevice::WriteOnly)) page.write((text.left(at) + list).toUtf8());
            else ctx.check(text.contains(mark) && text.mid(at) == list, "docs/KEYBOARD_SHORTCUTS.md lists the shortcuts as they are");
        }
    }

    // At random, from the same seed each time: no tab may go, no pane may be empty or without a size, and the layout holds.
    alone();
    name(QStringLiteral("t0"));
    std::mt19937 random(86);
    const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    QStringList expected{QStringLiteral("t0")};
    int next = 1, steps = 0, splits = 0, merges = 0;
    QString wrong, did;
    for (; steps < 500 && wrong.isEmpty(); ++steps) {
        if (pick(2)) window.view()->setFocus();
        else window.searchBox()->setFocus();
        const int panes = window.paneCount();
        const QString current = here();
        const int what = pick(10);
        const int arrows[] = {Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down};
        if (what <= 1) {
            did = what ? QStringLiteral("split right") : QStringLiteral("split down");
            press(Qt::Key_Backslash, what ? Qt::KeyboardModifiers(Qt::ControlModifier) : cs);
            if (window.paneCount() > panes) ++splits, expected << current;
        } else if (what == 2 && expected.size() < 9) {
            did = QStringLiteral("new tab");
            window.newTab();
            const QString text = QStringLiteral("t%1").arg(next++);
            name(text);
            expected << text;
        } else if (what == 3) {
            did = QStringLiteral("close pane");
            press(Qt::Key_W, ca);
            if (window.paneCount() < panes) ++merges;
        } else if (what == 4) {
            did = QStringLiteral("focus");
            press(arrows[pick(4)], ca);
        } else if (what <= 6) {
            did = QStringLiteral("carry");
            press(arrows[pick(4)], csa);
            if (here() != current) wrong = QStringLiteral("another tab is current");
        } else if (what == 7) {
            did = QStringLiteral("along the bar");
            press(pick(2) ? Qt::Key_PageUp : Qt::Key_PageDown, as);
            if (here() != current) wrong = QStringLiteral("another tab is current");
        } else if (what == 8 && expected.size() > 6 && window.tabCount() > 1) {
            did = QStringLiteral("close tab");
            window.closeTab(window.currentTab());
            expected.removeOne(current);
            pump(20);
        } else {
            const int from = pick(panes), to = pick(panes), tab = pick(window.paneTabCount(from)), zone = 1 + pick(5);
            did = QStringLiteral("drop tab %1 of pane %2 on zone %3 of pane %4").arg(tab).arg(from).arg(zone).arg(to);
            window.dropTab(to, window.paneIdAt(from), tab, zone);
            pump(20);
        }
        expected.sort();
        const QList<int> columns = window.columnPaneCounts();
        if (wrong.isEmpty() && tabs() != expected) wrong = QStringLiteral("tabs %1 instead of %2").arg(tabs().join(QLatin1Char(' ')), expected.join(QLatin1Char(' ')));
        if (columns.isEmpty() || columns.size() > 2 || *std::max_element(columns.begin(), columns.end()) > 2) wrong = QStringLiteral("the layout is larger than allowed");
        for (int p = 0; p < window.paneCount(); ++p) {
            if (window.paneTabCount(p) == 0) wrong = QStringLiteral("a pane without tabs");
            const QWidget *shown = p == window.hostPaneIndex() ? static_cast<QWidget *>(window.view()) : window.paneMirror(p);
            if (!shown || !shown->isVisible() || shown->width() < 40 || shown->height() < 20) wrong = QStringLiteral("pane %1 cannot be seen").arg(p);
        }
    }
    std::printf("  %d steps, %d splits, %d merges\n", steps, splits, merges);
    if (!wrong.isEmpty()) std::printf("  step %d, %s: %s\n", steps, qPrintable(did), qPrintable(wrong));
    ctx.check(wrong.isEmpty() && splits > 20 && merges > 10, "500 splits, moves, drops and closings at random lose no tab and leave no empty pane");
    // What is left comes back in the next run.
    window.saveSession();
    {
        MainWindow reopened(ctx.socket);
        QStringList back;
        for (int p = 0; p < reopened.paneCount(); ++p) back << QString::number(reopened.paneTabCount(p));
        QStringList now;
        for (int p = 0; p < window.paneCount(); ++p) now << QString::number(window.paneTabCount(p));
        ctx.check(reopened.columnPaneCounts() == window.columnPaneCounts() && back == now && reopened.searchText() == here(), "and the layout they left comes back in the next run");
    }
    alone();
    window.applyOptions(was);
    name(before);
    window.saveSession();
}

namespace {
// What the window has, a line for each thing: where it is, what kind, its text, and what it says of itself (#434).
struct Inventory {
    QStringList lines;
    bool tips = false;   // with what the tooltip of a control says
    QHash<QString, QString> *hints = nullptr;  // what the status bar says of a command, by its name
    QStringList marked;  // controls a screen reader reads with the marks of bold letters

    static QString one(QString text) {
        return text.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QStringLiteral(" / "));
    }
    static QString plain(QString text) { return text.replace(QStringLiteral("&&"), QStringLiteral("\x01")).remove(QLatin1Char('&')).replace(QStringLiteral("\x01"), QStringLiteral("&")); }
    static QString access(const QString &text) {
        static const QRegularExpression letter(QStringLiteral("&([^&\\s])"));
        QString bare = text;
        const auto found = letter.match(bare.remove(QStringLiteral("&&")));
        return found.hasMatch() ? QStringLiteral("access=") + found.captured(1).toUpper() : QString();
    }
    void add(const QString &where, const QString &kind, const QString &text, QStringList more = {}) {
        more.removeAll(QString());
        lines << QStringList{one(where), kind, one(text), one(more.join(QStringLiteral("; ")))}.join(QLatin1Char('\t'));
    }

    void menu(QMenu *menu, const QString &where, int depth = 0) {
        if (depth) {
            emit menu->aboutToShow();
            QCoreApplication::processEvents();
        }
        for (QAction *a : menu->actions()) {
            if (!a->isVisible()) continue;
            if (a->isSeparator()) {
                add(where, QStringLiteral("separator"), a->text());
                continue;
            }
            const QString text = a->text().section(QLatin1Char('\t'), 0, 0);
            QStringList keys;
            for (const QKeySequence &key : a->shortcuts()) keys << key.toString(QKeySequence::PortableText);
            if (keys.isEmpty()) keys << a->text().section(QLatin1Char('\t'), 1);
            keys.removeAll(QString());
            if (hints) {
                const QString last = where.section(QStringLiteral(" > "), -1);
                hints->insert(where + QLatin1Char('\n') + plain(text), !a->statusTip().isEmpty() ? a->statusTip() : MenuStatus::description(text, last.endsWith(QLatin1String("the search box")) ? QStringLiteral("searchEdit") : last));
            }
            add(where, a->menu() ? QStringLiteral("submenu") : QStringLiteral("item"), plain(text),
                {access(text), keys.isEmpty() ? QString() : QStringLiteral("key=") + keys.join(QStringLiteral(", ")),
                 a->isCheckable() ? (a->isChecked() ? QStringLiteral("checked") : QStringLiteral("not checked")) : QString(), a->isEnabled() ? QString() : QStringLiteral("disabled")});
            if (a->menu() && depth < 4) this->menu(a->menu(), where + QStringLiteral(" > ") + plain(text), depth + 1);
        }
    }

    // The controls of a dialog in the order they stand in, from the top and from the left.
    void controls(QWidget *top, const QString &where) {
        QList<QWidget *> all;
        for (QWidget *w : top->findChildren<QWidget *>()) {
            if (!w->isVisible() || w->window() != top) continue;
            bool part = false;  // of a control that is in the list itself
            for (QWidget *p = w->parentWidget(); p && p != top; p = p->parentWidget())
                part = part || qobject_cast<QComboBox *>(p) || qobject_cast<QAbstractSpinBox *>(p) || qobject_cast<QKeySequenceEdit *>(p) || qobject_cast<QAbstractItemView *>(p) || qobject_cast<QLineEdit *>(p);
            if (!part) all << w;
        }
        const auto at = [top](QWidget *w) { return w->mapTo(top, QPoint()); };
        std::stable_sort(all.begin(), all.end(), [&](QWidget *a, QWidget *b) { return at(a).y() != at(b).y() ? at(a).y() < at(b).y() : at(a).x() < at(b).x(); });
        // What a label is written for: its buddy, or its row of the form.
        QHash<QWidget *, QString> named;
        for (QLabel *label : top->findChildren<QLabel *>())
            if (label->buddy()) named.insert(label->buddy(), plain(label->text()));
        for (QFormLayout *form : top->findChildren<QFormLayout *>())
            for (int row = 0; row < form->rowCount(); ++row) {
                QLayoutItem *field = form->itemAt(row, QFormLayout::FieldRole), *label = form->itemAt(row, QFormLayout::LabelRole);
                if (field && label && field->widget() && qobject_cast<QLabel *>(label->widget())) named.insert(field->widget(), plain(static_cast<QLabel *>(label->widget())->text()));
            }
        for (QWidget *w : std::as_const(all)) {
            QString off = w->isEnabled() ? QString() : QStringLiteral("disabled");
            if (tips && !w->toolTip().isEmpty()) off += QStringLiteral("; tip=") + w->toolTip();
            // Its own spoken name goes before the label's, as Qt has it.
            const QString name = w->accessibleName().isEmpty() ? named.value(w) : w->accessibleName();
            if (!qobject_cast<QLabel *>(w))
                if (QAccessibleInterface *spoken = QAccessible::queryAccessibleInterface(w); spoken && spoken->text(QAccessible::Name).contains(QLatin1String("<b>")))
                    marked << where + QStringLiteral(": ") + spoken->text(QAccessible::Name);
            if (auto *box = qobject_cast<QGroupBox *>(w)) add(where, QStringLiteral("group"), plain(box->title()), {box->isCheckable() ? (box->isChecked() ? QStringLiteral("checked") : QStringLiteral("not checked")) : QString(), off});
            else if (auto *check = qobject_cast<QCheckBox *>(w)) add(where, QStringLiteral("check box"), plain(check->text().isEmpty() ? name : check->text()), {access(check->text()), check->isChecked() ? QStringLiteral("checked") : QStringLiteral("not checked"), off});
            else if (auto *radio = qobject_cast<QRadioButton *>(w)) add(where, QStringLiteral("radio button"), plain(radio->text()), {access(radio->text()), radio->isChecked() ? QStringLiteral("chosen") : QStringLiteral("not chosen"), off});
            else if (auto *button = qobject_cast<QAbstractButton *>(w)) {
                auto *push = qobject_cast<QPushButton *>(w);
                add(where, QStringLiteral("button"), plain(button->text().isEmpty() ? name : button->text()), {access(button->text()), push && push->isDefault() ? QStringLiteral("default") : QString(), off});
            } else if (auto *combo = qobject_cast<QComboBox *>(w)) {
                QStringList choices;
                for (int i = 0; i < combo->count() && i < 60; ++i) choices << combo->itemText(i);
                add(where, QStringLiteral("choice"), name, {QStringLiteral("value=") + combo->currentText(), QStringLiteral("choices=") + choices.join(QStringLiteral(" | ")), off});
            } else if (auto *number = qobject_cast<QSpinBox *>(w)) add(where, QStringLiteral("number"), name, {QStringLiteral("value=") + number->text(), QStringLiteral("from %1 to %2").arg(number->minimum()).arg(number->maximum()), off});
            else if (auto *spin = qobject_cast<QAbstractSpinBox *>(w)) add(where, QStringLiteral("number"), name, {qobject_cast<QDateTimeEdit *>(spin) ? QStringLiteral("a date") : QStringLiteral("value=") + spin->text(), off});  // it starts as now
            else if (auto *line = qobject_cast<QLineEdit *>(w)) add(where, QStringLiteral("text field"), name, {line->text().isEmpty() ? QString() : QStringLiteral("value=") + line->text(), line->isReadOnly() ? QStringLiteral("read only") : QString(), off});
            else if (auto *keys = qobject_cast<QKeySequenceEdit *>(w)) add(where, QStringLiteral("key field"), name, {keys->keySequence().toString(QKeySequence::PortableText), off});
            else if (auto *slider = qobject_cast<QAbstractSlider *>(w); slider && !qobject_cast<QScrollBar *>(w)) add(where, QStringLiteral("slider"), name, {QStringLiteral("value=%1, from %2 to %3").arg(slider->value()).arg(slider->minimum()).arg(slider->maximum()), off});
            else if (auto *view = qobject_cast<QAbstractItemView *>(w); view && !qobject_cast<QHeaderView *>(w)) {
                QStringList columns;
                for (int c = 0; view->model() && c < view->model()->columnCount() && c < 30; ++c) columns << view->model()->headerData(c, Qt::Horizontal).toString();
                add(where, QStringLiteral("list"), name, {QStringLiteral("columns=") + columns.join(QStringLiteral(" | ")), off});
            } else if (auto *tabs = qobject_cast<QTabBar *>(w)) {
                QStringList texts;
                for (int i = 0; i < tabs->count(); ++i) texts << tabs->tabText(i);
                add(where, QStringLiteral("tabs"), name, {texts.join(QStringLiteral(" | "))});
            } else if (qobject_cast<QTextEdit *>(w) || qobject_cast<QPlainTextEdit *>(w)) add(where, QStringLiteral("text field"), name, {QStringLiteral("several lines"), off});
            else if (auto *label = qobject_cast<QLabel *>(w); label && !label->text().isEmpty()) add(where, QStringLiteral("text"), plain(label->text()), {access(label->text())});
        }
    }
};

// Writes down each menu that opens, and closes it again.
class MenusOpened : public QObject {
public:
    MenusOpened(Inventory *to) : m_to(to) {
        qApp->installEventFilter(this);
#ifdef Q_OS_WIN
        ShellMenu::off = true;
#endif
    }
#ifdef Q_OS_WIN
    ~MenusOpened() override { ShellMenu::off = false; }
#endif
    QString where;
    int opened = 0;

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::Show)
            if (auto *menu = qobject_cast<QMenu *>(object); menu && !m_busy) {
                m_busy = true;
                ++opened;
                m_to->menu(menu, where);
                m_busy = false;
                QTimer::singleShot(0, menu, &QMenu::close);
            }
        return false;
    }

private:
    Inventory *m_to;
    bool m_busy = false;
};
}  // namespace

// Everything the window has, as it is out of the box. EVERYWHERE_INVENTORY=<file> writes it there: to compare with another
// program, another platform or another day (#431, #434).
// The menus of a right click in every place that has one; how many opened, how many places there are, and which had none.
static int menusOnRightClicks(MainWindow &window, Inventory &all, int &places, QStringList *silent = nullptr) {
    MenusOpened opened(&all);
    places = 0;
    if (silent) silent->clear();
    const auto click = [&](QWidget *on, const QPoint &at, const char *where) {
        ++places;
        opened.where = QStringLiteral("Right click: ") + QString::fromLatin1(where);
        const int before = opened.opened;
        QContextMenuEvent event(QContextMenuEvent::Mouse, at, on->mapToGlobal(at));
        QCoreApplication::sendEvent(on, &event);
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (opened.opened == before && silent) *silent << QString::fromLatin1(where);
    };
    QTableView *view = window.view();
    const auto cell = [&](int row) { return view->visualRect(view->model()->index(row, 0)).center(); };
    window.selectOnly(0);
    click(view->viewport(), cell(0), "a file");
    view->selectionModel()->select(view->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    click(view->viewport(), cell(1), "two files");
    view->clearSelection();
    click(view->horizontalHeader()->viewport(), QPoint(20, 5), "a column header");
    click(window.searchBox(), QPoint(20, 5), "the search box");
    click(window.filterBox(), QPoint(20, 5), "the filter list");
    click(window.tabBar(), window.tabBar()->tabRect(0).center(), "a tab");
    click(window.statusBar(), QPoint(window.statusBar()->width() / 2, 5), "the status bar");
    return opened.opened;
}

// The page of Options that is shown, as the list of pages calls it: the pages are numbered in another order than listed.
static QString pageName(const OptionsDialog &dialog) {
    for (const QTreeWidget *tree : dialog.findChildren<QTreeWidget *>())
        if (tree->accessibleName() == I18n::text("Pages") && tree->currentItem()) return tree->currentItem()->text(0);
    return QString();
}

void section87(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    const auto pump = [] { for (int i = 0; i < 5; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 5); };
    const Options was = Options::load();
    window.applyOptions(Options());
    window.resize(1200, 800);
    window.show();
    window.activateWindow();
    ctx.settle([&] { window.runSearch(); });
    int menus = 0, places = 0;
    QStringList silent;
    QStringList marked;
    const auto make = [&] {
        Inventory all;
        for (QAction *top : window.menuBar()->actions())
            if (top->menu()) {
                all.add(QStringLiteral("Menu bar"), QStringLiteral("menu"), Inventory::plain(top->text()), {Inventory::access(top->text())});
                all.menu(top->menu(), QStringLiteral("Menu ") + Inventory::plain(top->text()), 1);
            }
        menus = menusOnRightClicks(window, all, places, &silent);
        if (QSystemTrayIcon *tray = window.trayIcon(); tray && tray->contextMenu()) all.menu(tray->contextMenu(), QStringLiteral("Tray icon"), 1);
        for (const CommandInfo &c : window.commands()) all.add(QStringLiteral("Command"), QStringLiteral("command"), c.id, {c.defaults.isEmpty() ? QString() : QStringLiteral("key=") + c.defaults.join(QStringLiteral(", "))});
        const QHeaderView *header = window.view()->horizontalHeader();
        for (int at = 0; at < header->count(); ++at) {
            const int column = header->logicalIndex(at);
            all.add(QStringLiteral("Columns"), QStringLiteral("column"), window.model()->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString(), {header->isSectionHidden(column) ? QStringLiteral("not shown") : QStringLiteral("shown, %1 wide").arg(header->sectionSize(column))});
        }
        {
            OptionsDialog dialog(Options(), ctx.socket);
            dialog.show();
            const QStringList names = dialog.pageTree();
            for (int page = 0; page < names.size(); ++page) {
                dialog.showPage(page);
                pump();
                if (dialog.currentPage() == page) all.controls(&dialog, QStringLiteral("Options > ") + pageName(dialog));
            }
        }
        eachDialog(ctx.socket, [&](QWidget &dialog, const char *what) {
            dialog.show();
            pump();
            all.add(QStringLiteral("Dialogs"), QStringLiteral("dialog"), QString::fromLatin1(what), {QStringLiteral("title=") + dialog.windowTitle()});
            all.controls(&dialog, QStringLiteral("Dialog ") + QString::fromLatin1(what));
        });
        marked = all.marked;
        return all.lines;
    };
    QStringList first = make(), second = make();
    // How many entries the journal has goes on changing with the files of the computer.
    static const QRegularExpression counted(QStringLiteral("^(Dialog Index Journal\ttext\t)[\\d.,]+ items?"));
    for (QStringList *lines : {&first, &second}) lines->replaceInStrings(counted, QStringLiteral("\\1items"));
    if (!marked.isEmpty()) std::printf("  marks in a name: %s\n", qPrintable(marked.join(QStringLiteral("; "))));
    ctx.check(marked.isEmpty(), "no control is read aloud with the marks of bold letters");
    QMap<QString, int> kinds;
    for (const QString &line : first) ++kinds[line.section(QLatin1Char('\t'), 1, 1)];
    for (auto it = kinds.cbegin(); it != kinds.cend(); ++it) std::printf("  %d x %s\n", it.value(), qPrintable(it.key()));
    if (!silent.isEmpty()) std::printf("  no menu from: %s\n", qPrintable(silent.join(QStringLiteral(", "))));
    int shown = 0;
    if (first != second)
        for (int i = 0; i < qMax(first.size(), second.size()) && shown < 6; ++i)
            if (first.value(i) != second.value(i)) std::printf("  first: %s\n  then:  %s\n", qPrintable(first.value(i)), qPrintable(second.value(i))), ++shown;
    ctx.check(menus >= places && silent.isEmpty(), "every place with a menu opens it on a right click");
    ctx.check(first.size() > 1500 && first == second, "the list of all the window has is the same twice");
    if (const QString to = qEnvironmentVariable("EVERYWHERE_INVENTORY"); !to.isEmpty()) {
        QFile file(to);
        const bool wrote = file.open(QIODevice::WriteOnly) && file.write((first.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()) > 0;
        ctx.check(wrote, "and is written where it was asked for");
    }
    window.applyOptions(was);
}

namespace {
// Which command a key reaches, without running it.
class KeysTaken : public QObject {
public:
    KeysTaken(const MainWindow *window) : m_window(window) { qApp->installEventFilter(this); }
    QStringList taken;
    bool ambiguous = false;

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Shortcut) return false;
        ambiguous = ambiguous || static_cast<QShortcutEvent *>(event)->isAmbiguous();
        auto *action = qobject_cast<QAction *>(object);
        const QString id = action ? m_window->commandOf(action) : QString();
        taken << (!id.isEmpty() ? id : action ? QStringLiteral("action ") + action->text() : QString::fromLatin1(object->metaObject()->className()));
        return true;
    }

private:
    const MainWindow *m_window;
};
}  // namespace

// Every shortcut reaches its own command, with the keyboard in the search box, in the list and in a sidebar (#432).
void section88(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    window.show();
    window.activateWindow();
    ctx.settle([&] { window.runSearch(); });
    window.selectOnly(0);
    auto *folders = window.findChild<QDockWidget *>(QStringLiteral("foldersDock"));
    const bool hidden = !folders->isVisible();
    folders->show();
    QCoreApplication::processEvents();
    QTreeView *tree = folders->findChild<QTreeView *>();
    const struct { const char *name; QWidget *widget; } places[] = {{"the search box", window.searchBox()}, {"the list", window.view()}, {"the Folders sidebar", tree}};
    const QString before = qApp->property("everywhereLanguageChoice").toString();
    // The list and the box have keys of their own where a command has the same one for everywhere: those are meant to win.
    const auto look = [&](const QString &language, bool altOnly) {
        int pressed = 0;
        QStringList wrong;
        KeysTaken keys(&window);
        for (const auto &place : places) {
            QSet<QString> own;  // keys that belong to this place
            const QString scope = place.widget == window.searchBox() ? QStringLiteral("[Search Edit]") : place.widget == window.view() ? QStringLiteral("[Result List]") : QString();
            const auto commands = window.commands();
            if (!scope.isEmpty())
                for (const CommandInfo &c : commands)
                    for (const QString &key : c.defaults) if (key.startsWith(scope)) own << key.mid(scope.size());
            for (const CommandInfo &c : commands)
                for (const QString &text : c.defaults) {
                    const bool scoped = text.startsWith(QLatin1Char('['));
                    if (scoped && (scope.isEmpty() || !text.startsWith(scope))) continue;
                    const QString plain = scoped ? text.mid(scope.size()) : text;
                    if (!scoped && own.contains(plain)) continue;
                    if (altOnly && !(plain.startsWith(QLatin1String("Alt+")) && plain.size() == 5)) continue;
                    const QKeySequence sequence = QKeySequence::fromString(plain, QKeySequence::PortableText);
                    if (sequence.count() != 1) { wrong << QStringLiteral("%1 of %2 is not a key").arg(plain, c.id); continue; }
                    place.widget->setFocus();
                    window.enableCommand(c.id);
                    keys.taken.clear();
                    keys.ambiguous = false;
                    ++pressed;
                    qt_sendShortcutOverrideEvent(place.widget, 0, sequence[0].key(), sequence[0].keyboardModifiers(), QString(), false, 1);
                    // Not shortcuts: Up and Down go from the box to the list, and Shift+Del cuts text there and deletes no file from a sidebar.
                    const bool arrows = scoped && place.widget == window.searchBox() && (plain == QLatin1String("Up") || plain == QLatin1String("Down"));
                    const bool deletes = c.id == QLatin1String("File/Delete Permanently") && place.widget != window.view();
                    if (arrows || deletes ? !keys.taken.isEmpty() : keys.taken != QStringList{c.id} || keys.ambiguous)
                        wrong << QStringLiteral("%1in %2: %3 of %4 goes to %5%6").arg(language.isEmpty() ? QString() : language + QLatin1Char(' '), QString::fromLatin1(place.name), plain, c.id,
                                                                                        keys.taken.isEmpty() ? QStringLiteral("nothing") : keys.taken.join(QStringLiteral(", ")), keys.ambiguous ? QStringLiteral(", ambiguous") : QString());
                }
        }
        for (const QString &line : std::as_const(wrong)) std::printf("  %s\n", qPrintable(line));
        return QPair<int, int>(pressed, static_cast<int>(wrong.size()));
    };
    const auto [pressed, wrong] = look(QString(), false);
    std::printf("  %d keys pressed\n", pressed);
    ctx.check(pressed > 300 && wrong == 0, "every default shortcut reaches its own command from the search box, the list and a sidebar");
    // Ctrl+Shift+Z is taken from the box's own redo; Ctrl+Y does that there.
    {
        QLineEdit *box = window.searchBox();
        const QString old = box->text();
        box->setFocus();
        box->selectAll();
        box->insert(QStringLiteral("redo me"));
        box->undo();
        const bool undone = box->text() != QStringLiteral("redo me");
        QKeyEvent redo(QEvent::KeyPress, Qt::Key_Y, Qt::ControlModifier);
        QCoreApplication::sendEvent(box, &redo);
        ctx.check(undone && box->text() == QStringLiteral("redo me"), "Ctrl+Y in the search box does again what was undone there");
        box->setText(old);
    }
    // Alt and a letter also opens the menus, by letters that are others in each language.
    int alt = 0, bad = 0;
    for (const QString &language : I18n::catalogs().keys()) {
        I18n::install(*qApp, language);
        QCoreApplication::processEvents();
        const auto [some, faults] = look(language, true);
        alt += some;
        bad += faults;
    }
    I18n::install(*qApp, before.isEmpty() ? QStringLiteral("en_US") : before);
    ctx.check(alt > 100 && bad == 0, "nor does a menu take one of them in any language");
    QSet<QString> letters;
    for (QAction *top : window.menuBar()->actions()) letters << Inventory::access(top->text());
    ctx.check(!letters.contains(QString()) && letters.size() == window.menuBar()->actions().size(), "and in English every menu keeps a letter of its own");
    if (hidden) folders->hide();
    ctx.settle([&] { window.runSearch(); });
}

// What the comparison with Everything on Windows found missing (#442, #444, #445).
void section89(WindowTestContext &ctx) {
    MainWindow &window = ctx.window;
    const auto pump = [] { for (int i = 0; i < 5; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 5); };
    window.show();
    window.resize(1200, 800);
    QTemporaryDir place(indexedTestFolder() + QStringLiteral("/ev-menu-XXXXXX"));
    const QString tag = QFileInfo(place.path()).fileName();
    for (const char *name : {"one.txt", "two.txt"}) {
        QFile file(place.filePath(QString::fromLatin1(name)));
        if (file.open(QIODevice::WriteOnly)) file.write("x");
    }
    QDir(place.path()).mkdir(QStringLiteral("folder"));
    const QString before = window.searchText();
    window.setQuery(QStringLiteral("path:\"%1/\"").arg(place.path()));
    for (int i = 0; i < 200 && window.model()->rowCount() != 3; ++i) {
        ctx.settle([&] { window.runSearch(); });
        QThread::msleep(50);
    }
    const auto rowOf = [&](const char *name) {
        for (int i = 0; i < window.model()->rowCount(); ++i)
            if (const ev::Row *row = window.model()->waitForRow(i); row && row->name() == name) return i;
        return -1;
    };
    // The entry with this command in the menu of the selection, as a click on it.
    const auto choose = [&](const QString &source) {
        QMenu menu;
        window.contextMenuInto(&menu);
        for (QAction *a : menu.actions())
            if (a->text() == I18n::text(source.toUtf8().constData())) { a->trigger(); return true; }
        return false;
    };
    window.selectOnly(rowOf("one.txt"));
    const QStringList file = window.contextMenuTexts(false);
    bool all = window.model()->rowCount() == 3;
    for (const char *entry : {"Open (Files)", "Open Wit&h...", "Open Path", "Copy Full Path", "Cu&t", "&Copy", "Create &Shortcut", "&Delete", "Rena&me", "P&roperties"}) all = all && file.contains(I18n::text(entry));
    ctx.check(all, "the menu of a file has Open With, Cut, Copy, Create Shortcut, Delete, Rename and Properties");
#ifndef Q_OS_WIN
    // On Windows these two go through its own clipboard, which a window without a screen has no part in.
    const QMimeData *held = QApplication::clipboard()->mimeData();
    bool copied = choose(QStringLiteral("&Copy"));
    pump();
    held = QApplication::clipboard()->mimeData();
    copied = copied && held->urls().size() == 1 && held->urls().first().fileName() == QLatin1String("one.txt");
    window.selectOnly(rowOf("folder"));
    ctx.check(copied && window.contextMenuTexts(false).contains(I18n::text("&Paste")) && !file.contains(I18n::text("&Paste")), "Copy puts the file on the clipboard, and the menu of a folder has Paste then");
    const bool pasted = choose(QStringLiteral("&Paste"));
    for (int i = 0; i < 100 && !QFile::exists(place.filePath(QStringLiteral("folder/one.txt"))); ++i) { pump(); QThread::msleep(20); }
    ctx.check(pasted && QFile::exists(place.filePath(QStringLiteral("folder/one.txt"))) && QFile::exists(place.filePath(QStringLiteral("one.txt"))), "which copies it into that folder");
#endif
#ifdef Q_OS_WIN
    if (QFile deeper(place.filePath(QStringLiteral("folder/one.txt"))); deeper.open(QIODevice::WriteOnly)) deeper.write("x");
    // Files of different folders have the menu of Windows too.
    {
        const auto apart = [&] { return window.model()->rowCount() == 4; };
        for (int i = 0; i < 200 && !apart(); ++i) {
            ctx.settle([&] { window.runSearch(); });
            QThread::msleep(50);
        }
        window.view()->selectAll();
        pump();
        QStringList names;
        for (QString s : window.shellContextMenuTexts(false)) names << s.remove(QLatin1Char('&'));
        std::printf("  %d selected: %s\n", int(window.selectedCount()), qPrintable(names.join(QStringLiteral(" | "))));
        ctx.check(apart() && window.selectedCount() == 4 && names.value(0) == QStringLiteral("Open (Folders)") && names.value(2) == QStringLiteral("Open Path") && names.contains(QStringLiteral("Cut")) && names.contains(QStringLiteral("Rename")) &&
                      names.contains(QStringLiteral("Send to")) && names.contains(QStringLiteral("Properties")),
                  "files of different folders have the Windows menu, with Cut, Rename, Send to and Properties");
    }
    // What a screen reader is told about the list (#449): every place answers at once, hidden columns are not there, and
    // the children are what is on the screen.
    {
        QTableView *view = window.view();
        QAccessibleInterface *list = QAccessible::queryAccessibleInterface(view);
        QAccessibleTableInterface *cells = list ? list->tableInterface() : nullptr;
        const int rows = view->model()->rowCount();
        QList<int> columns;
        for (int column = 0; column < view->model()->columnCount(); ++column)
            if (!view->isColumnHidden(column)) columns << column;
        const int seen = view->rowAt(view->viewport()->height() - 1) < 0 ? rows : view->rowAt(view->viewport()->height() - 1) + 1;
        ctx.check(cells && cells->rowCount() == rows && list->childCount() == (seen + 1) * columns.size(), "the list says how many rows it has, and its children are the headings and what is on the screen");
        int shown = 0, wrong = 0;
        for (int at = 0; cells && at < list->childCount(); ++at) {
            QAccessibleInterface *cell = list->child(at);
            if (!cell) continue;
            ++shown;
            const int row = int(at / columns.size()) - 1, column = columns[at % columns.size()];
            const QString text = row < 0 ? view->model()->headerData(column, Qt::Horizontal).toString() : view->model()->index(row, column).data().toString();
            if (list->indexOfChild(cell) != at || view->isColumnHidden(column) || cell->state().invisible || cell->text(QAccessible::Name) != text || cell->parent() != list) ++wrong;
        }
        ctx.check(shown == (seen + 1) * columns.size() && wrong == 0, "and has only the headings and cells that are shown, each with its text");
        QAccessibleSelectionInterface *selection = list ? list->selectionInterface() : nullptr;
        view->clearSelection();
        const bool chosen = selection && selection->select(cells->cellAt(1, ResultModel::Name)) && window.selectedCount() == 1 && cells->selectedRows() == QList<int>{1} && cells->isRowSelected(1);
        ctx.check(chosen && selection->clear() && window.selectedCount() == 0, "a row can be selected through it");
    }
    // A program that goes from child to child through a million rows is done at once, and reaches what is selected far away.
    {
        struct Million : QAbstractTableModel {
            int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 1000000; }
            int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 80; }
            QVariant data(const QModelIndex &at, int role) const override { return role == Qt::DisplayRole ? QVariant(QStringLiteral("%1/%2").arg(at.row()).arg(at.column())) : QVariant(); }
        } model;
        ResultsAccessible::Table view;
        ResultsAccessible::describe(&view);
        view.setSelectionBehavior(QAbstractItemView::SelectRows);
        view.setModel(&model);
        for (int column = 4; column < 80; ++column) view.hideColumn(column);
        view.resize(600, 400);
        view.setAttribute(Qt::WA_DontShowOnScreen);
        view.show();
        pump();
        QAccessibleInterface *list = QAccessible::queryAccessibleInterface(&view);
        const auto walk = [&] {
            int steps = 0;
            QAccessibleInterface *cell = list->child(0);
            for (; cell && steps < 5000; ++steps) cell = list->child(list->indexOfChild(cell) + 1);
            return steps;
        };
        const int top = walk();
        view.scrollTo(model.index(700000, 0), QAbstractItemView::PositionAtTop);
        const int far = walk();
        QAccessibleInterface *there = list->child(4);
        ctx.check(top > 4 && top < 1000 && far > 4 && far < 1000 && there && there->text(QAccessible::Name) == QStringLiteral("700000/0"),
                  qPrintable(QStringLiteral("going through all children of a list of a million rows ends at once (%1 and %2 steps)").arg(top).arg(far)));
        view.selectionModel()->select(model.index(5, 0), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        const QList<QAccessibleInterface *> chosen = list->selectionInterface()->selectedItems();
        ctx.check(chosen.size() == 4 && chosen.first()->text(QAccessible::Name) == QStringLiteral("5/0") && chosen.first()->state().offscreen && chosen.first()->parent() == list &&
                      list->tableInterface()->cellAt(999999, 3) && list->tableInterface()->cellAt(999999, 3)->text(QAccessible::Name) == QStringLiteral("999999/3"),
                  "and a selected cell that is off the screen is still told, as is any cell asked for by its place");
    }
#endif
    // Beside the rows, and with the menu key.
    {
        Inventory list;
        MenusOpened opened(&list);
        QTableView *view = window.view();
        const auto click = [&](QContextMenuEvent::Reason why, const QPoint &at) {
            list.lines.clear();
            QWidget *on = view->viewport();
            QContextMenuEvent event(why, at, on->mapToGlobal(at));
            QCoreApplication::sendEvent(on, &event);
            pump();
            QStringList top;
            for (const QString &line : std::as_const(list.lines))
                if (line.section(QLatin1Char('\t'), 1, 1) != QLatin1String("separator") && !line.section(QLatin1Char('\t'), 0, 0).contains(QLatin1Char('>'))) top << line.section(QLatin1Char('\t'), 2, 2);
            return top;
        };
        window.selectOnly(rowOf("two.txt"));
        const QPoint below(60, view->viewport()->height() - 5);
        const bool empty = !view->indexAt(below).isValid();
        const QStringList byKey = click(QContextMenuEvent::Keyboard, below);
        const bool still = window.selectedCount() == 1;
        const QStringList beside = click(QContextMenuEvent::Mouse, below);
        ctx.check(empty && beside == QStringList({QStringLiteral("View"), QStringLiteral("Sort By"), QStringLiteral("Refresh")}) && window.selectedCount() == 0, "a right click beside the rows opens View, Sort By and Refresh, and selects nothing");
        ctx.check(still && byKey.contains(QStringLiteral("Rename")), "the menu key opens the menu of the selected file wherever the mouse is");
    }
#ifdef Q_OS_WIN
    // Alt and a double click, and a middle click.
    {
        QTableView *view = window.view();
        window.selectOnly(0);
        const auto press = [&](int row, QEvent::Type type, Qt::MouseButton button, Qt::KeyboardModifiers keys) {
            const QPointF at = view->visualRect(window.model()->index(row, ResultModel::Name)).center();
            QMouseEvent event(type, at, view->viewport()->mapToGlobal(at), button, type == QEvent::MouseButtonRelease ? Qt::NoButton : button, keys);
            QCoreApplication::sendEvent(view->viewport(), &event);
            pump();
        };
        press(1, QEvent::MouseButtonPress, Qt::MiddleButton, Qt::NoModifier);
        press(1, QEvent::MouseButtonRelease, Qt::MiddleButton, Qt::NoModifier);
        ctx.check(window.selectedCount() == 1 && view->currentIndex().row() == 0, "a middle click selects nothing");
        const bool was = ShellMenu::off;
        ShellMenu::off = true;
        ShellMenu::asked.clear();
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) press(1, type, Qt::LeftButton, Qt::AltModifier);
        const ev::Row *row = window.model()->waitForRow(1);
        ctx.check(row && ShellMenu::asked == QStringList{ev::decodePath(row->path)}, "Alt and a double click opens the properties of the file");
        ShellMenu::off = was;
    }
#endif
    // The border between two headers.
    {
        QTableView *view = window.view();
        QHeaderView *header = view->horizontalHeader();
        view->setColumnWidth(ResultModel::Name, 700);
        pump();
        const QPointF border(header->sectionViewportPosition(ResultModel::Name) + 699, header->height() / 2);
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease}) {
            QMouseEvent event(type, border, header->viewport()->mapToGlobal(border), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(header->viewport(), &event);
        }
        pump();
        const int fits = view->columnWidth(ResultModel::Name);
        view->resizeColumnToContents(ResultModel::Name);
        if (fits != view->columnWidth(ResultModel::Name)) std::printf("  width %d, fits at %d\n", fits, view->columnWidth(ResultModel::Name));
        ctx.check(fits < 700 && fits == view->columnWidth(ResultModel::Name), "a double click on the border of a header fits the column to what is in it");
    }
    // The bar beside the tabs.
    {
        QTabBar *bar = window.tabBar();
        const int tabs = window.tabCount();
        const QRect last = bar->tabRect(bar->count() - 1);
        const QPointF free(last.right() + 30, last.center().y());
        QMouseEvent twice(QEvent::MouseButtonDblClick, free, bar->mapToGlobal(free), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(bar, &twice);
        pump();
        ctx.check(window.tabCount() == tabs + 1, "a double click beside the tabs opens a new one");
        // To the right of the bar and its + stands an empty widget of its own.
        QWidget *space = window.tabSpace();
        const QPointF middle = space->rect().center();
        QMouseEvent there(QEvent::MouseButtonDblClick, middle, space->mapToGlobal(middle), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(space, &there);
        pump();
        ctx.check(space->isVisible() && window.tabCount() == tabs + 2, "also in the space to the right of the +");
        while (window.tabCount() > tabs) window.closeTab(window.tabCount() - 1);
    }
    const auto found = [](const char *text, const char *word) { return EditDialogs::findRanges(QString::fromUtf8(text), QString::fromUtf8(word), false, false, true).size(); };
    ctx.check(found("cat concat cat.txt cats", "cat") == 2 && found("caf\u00e9s caf\u00e9", "cafe") == 1 && window.findBar()->findChildren<QCheckBox *>().size() == 4, "the find bar can match whole words only");
    window.setQuery(before);
    ctx.settle([&] { window.runSearch(); });
}

// docs/OPTIONS.md: every setting of every page, what it is at first and what it does (#435). EVERYWHERE_WRITE_OPTIONS=1
// writes the page anew, with the words that are there and the tooltip for a new setting; what has neither fails.
void section91(WindowTestContext &ctx) {
#ifndef Q_OS_WIN
    // What these pages show depends on the drives of the computer or on the settings of its service, and these settings on what else is installed.
    static const QStringList drives = {QStringLiteral("FAT"), QStringLiteral("NTFS"), QStringLiteral("ReFS"), QStringLiteral("btrfs"), QStringLiteral("ext4"), QStringLiteral("XFS"), QStringLiteral("ZFS"), QStringLiteral("Network Drives"), QStringLiteral("Plug-ins"), QStringLiteral("Exclude"), QStringLiteral("HTTP Server"), QStringLiteral("ETP/FTP Server")};
    static const QStringList local = {QStringLiteral("Font"), QStringLiteral("Dates"), QStringLiteral("Font:")};
    static const QStringList everywhere = {QStringLiteral("Search settings"), QStringLiteral("OK"), QStringLiteral("Cancel"), QStringLiteral("Apply"), QStringLiteral("Restore Defaults")};
    OptionsDialog dialog(Options(), ctx.socket);
    dialog.show();
    QHash<QString, QStringList> pages;
    const QStringList names = dialog.pageTree();
    for (int page = 0; page < 64; ++page) {  // more numbers than pages: some are of none
        dialog.showPage(page);
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (dialog.currentPage() != page) continue;
        Inventory all;
        all.tips = true;
        all.controls(&dialog, QString());
        pages.insert(pageName(dialog), all.lines);
    }
    QFile page(QStringLiteral("docs/OPTIONS.md"));
    if (!page.open(QIODevice::ReadOnly)) return;
    const QString text = QString::fromUtf8(page.readAll()).remove(QLatin1Char('\r'));
    page.close();
    const QString mark = QStringLiteral("does.\n\n");
    const int at = static_cast<int>(text.indexOf(mark) + mark.size());
    // The words that are there, by page and setting.
    QHash<QString, QString> said;
    QString under;
    for (const QString &line : text.mid(at).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("## "))) under = line.mid(3);
        const QStringList cells = line.split(QStringLiteral(" | "));
        if (cells.size() == 3) said.insert(under + QLatin1Char('\n') + cells[0].mid(2), cells[2].chopped(2));
    }
    QString list;
    QStringList silent;
    int settings = 0;
    for (const QString &shown : names) {
        const QString name = shown.trimmed();
        QString rows;
        QSet<QString> seen;
        for (const QString &line : pages.value(name)) {
            const QStringList cells = line.split(QLatin1Char('\t'));
            const QString kind = cells.value(1), more = cells.value(3);
            QString setting = cells.value(2);
            while (setting.endsWith(QLatin1Char(':'))) setting.chop(1);
            if (setting.isEmpty() || everywhere.contains(setting) || seen.contains(setting) || QStringList({QStringLiteral("text"), QStringLiteral("list"), QStringLiteral("group"), QStringLiteral("table"), QStringLiteral("tree"), QStringLiteral("tabs")}).contains(kind)) continue;
            seen.insert(setting);
            const auto part = [&](const QString &key) {
                const int from = static_cast<int>(more.indexOf(key));
                if (from < 0) return QString();
                const int start = from + static_cast<int>(key.size());
                const int end = static_cast<int>(more.indexOf(QStringLiteral("; "), start));
                return more.mid(start, end < 0 ? -1 : end - start);
            };
            QString first = kind == QLatin1String("check box") || kind == QLatin1String("radio button") ? (more.contains(QStringLiteral("not c")) ? QStringLiteral("off") : QStringLiteral("on")) : kind == QLatin1String("button") ? QStringLiteral("button") : part(QStringLiteral("value="));
            if (kind != QLatin1String("button") && (drives.contains(name) || local.contains(setting) || first.contains(QLatin1Char('/')))) first.clear();
            const int tip = static_cast<int>(more.indexOf(QStringLiteral("tip=")));
            const auto cell = [](QString t) { return t.replace(QLatin1Char('|'), QStringLiteral("\\|")).simplified(); };
            const QString key = name + QLatin1Char('\n') + cell(setting);
            const QString words = said.value(key, tip < 0 ? QString() : cell(more.mid(tip + 4)));
            if (words.trimmed().isEmpty()) silent << name + QStringLiteral(" > ") + setting;
            rows += QStringLiteral("| %1 | %2 | %3 |\n").arg(cell(setting), first.isEmpty() ? QStringLiteral("-") : cell(first), words);
            ++settings;
        }
        list += QStringLiteral("## %1\n\n").arg(name) + (rows.isEmpty() ? QStringLiteral("No settings here: it opens the pages under it.\n\n") : QStringLiteral("| Setting | At first | What it does |\n|---|---|---|\n%1\n").arg(rows));
    }
    list.chop(1);
    if (qEnvironmentVariableIsSet("EVERYWHERE_WRITE_OPTIONS") && page.open(QIODevice::WriteOnly)) page.write((text.left(at) + list).toUtf8());
    for (const QString &s : std::as_const(silent)) std::printf("  without a word: %s\n", qPrintable(s));
    std::printf("  %d settings\n", settings);
    if (!qEnvironmentVariableIsSet("EVERYWHERE_WRITE_OPTIONS")) ctx.check(settings > 300 && text.contains(mark) && text.mid(at) == list, "docs/OPTIONS.md has every setting with what it is at first");
    ctx.check(silent.isEmpty(), "and says what each of them does");
#else
    (void)ctx;
#endif
}

// docs/WINDOW.md: every command of the menus, also of those on a right click and of the tray icon (#436).
// EVERYWHERE_WRITE_WINDOW=1 writes the tables anew, with the words that are there and what the status bar says of a new one.
void section92(WindowTestContext &ctx) {
#ifndef Q_OS_WIN
    MainWindow &window = ctx.window;
    const Options was = Options::load();
    window.applyOptions(Options());
    window.resize(1200, 800);
    window.show();
    window.activateWindow();
    // The first row has to be a file: the menu of a folder says so.
    const QString text0 = window.searchBox()->text();
    ctx.settle([&] { window.searchBox()->setText(QStringLiteral("file:")); window.runSearch(); });
    QHash<QString, QString> hints;
    Inventory all;
    all.hints = &hints;
    for (QAction *top : window.menuBar()->actions())
        if (top->menu()) all.menu(top->menu(), Inventory::plain(top->text()), 1);
    int places = 0;
    menusOnRightClicks(window, all, places);
    if (QSystemTrayIcon *tray = window.trayIcon(); tray && tray->contextMenu()) all.menu(tray->contextMenu(), QStringLiteral("Tray icon"), 1);
    ctx.settle([&] { window.searchBox()->setText(text0); window.runSearch(); });
    window.applyOptions(was);

    QFile page(QStringLiteral("docs/WINDOW.md"));
    if (!page.open(QIODevice::ReadOnly)) return;
    const QString text = QString::fromUtf8(page.readAll()).remove(QLatin1Char('\r'));
    page.close();
    const QString mark = QStringLiteral("is missing here.\n\n");
    const int at = static_cast<int>(text.indexOf(mark) + mark.size());
    QHash<QString, QString> said;
    QString under;
    for (const QString &line : text.mid(at).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("### "))) under = line.mid(4);
        const QStringList cells = line.split(QStringLiteral(" | "));
        if (cells.size() == 2) said.insert(under + QLatin1Char('\n') + cells[0].mid(2), cells[1].chopped(2));
    }
    // What is there only because of what was searched or set before, not because the window has it.
    QStringList order, silent;
    QHash<QString, QString> rows;
    int commands = 0;
    for (const QString &line : std::as_const(all.lines)) {
        const QStringList cells = line.split(QLatin1Char('\t'));
        const QString where = cells[0], name = cells.value(2);
        if (cells[1] == QLatin1String("separator") || name.isEmpty()) continue;
        const QString last = where.section(QStringLiteral(" > "), -1);
        if (last.startsWith(QLatin1String("Recent"))) continue;
        if (where.contains(QLatin1String("Column by Category"))) continue;  // 200 columns, each with the same words
        // Searches, bookmarks and drives are this computer's, and two files have the menu of one.
        if (where == QLatin1String("Right click: two files") || name == QLatin1String("(Empty)")) continue;
        const QString general = QStringLiteral("Use the %1 command.").arg(name.endsWith(QLatin1String("...")) ? name.chopped(3) : name);  // no words of its own
        if (where == QLatin1String("History") && cells[1] == QLatin1String("item") && hints.value(where + QLatin1Char('\n') + name) == general) continue;
        if (where == QLatin1String("Bookmarks") && !name.endsWith(QLatin1String("..."))) continue;
        if (where == QLatin1String("Index > Rescan") && name.startsWith(QLatin1Char('/'))) continue;
        if (!rows.contains(where)) order << where;
        const QString words = said.value(where + QLatin1Char('\n') + name, hints.value(where + QLatin1Char('\n') + name));
        if (words.trimmed().isEmpty() || words == general) silent << where + QStringLiteral(" > ") + name;
        rows[where] += QStringLiteral("| %1 | %2 |\n").arg(name, words);
        ++commands;
    }
    QString list;
    for (const QString &where : std::as_const(order)) list += QStringLiteral("### %1\n\n| Command | What it does |\n|---|---|\n%2\n").arg(where, rows.value(where));
    list.chop(1);
    if (qEnvironmentVariableIsSet("EVERYWHERE_WRITE_WINDOW") && page.open(QIODevice::WriteOnly)) page.write((text.left(at) + list).toUtf8());
    else ctx.check(commands > 150 && text.contains(mark) && text.mid(at) == list, "docs/WINDOW.md has every command of the menus");
    for (const QString &s : std::as_const(silent)) std::printf("  without a word: %s\n", qPrintable(s));
    std::printf("  %d commands in %lld menus, %d places with a right click\n", commands, static_cast<long long>(order.size()), places);
    ctx.check(silent.isEmpty(), "and says what each of them does");
#else
    (void)ctx;
#endif
}

namespace {
// Tab goes through a window as it is read: never back up in the same column (#452). A step to the top of the next column is fine.
QStringList stepsBack(QWidget *top, int *seen) {
    QStringList back;
    QWidget *before = nullptr;
    // What scrolls has its own order; the buttons below it come after, whatever is scrolled out of sight.
    const auto scrolled = [top](const QWidget *w) {
        for (w = w->parentWidget(); w && w != top; w = w->parentWidget())
            if (w->inherits("QScrollArea")) return w;
        return static_cast<const QWidget *>(nullptr);
    };
    const auto place = [top](const QWidget *w) { return QRect(w->mapTo(top, QPoint(0, 0)), w->size()); };
    const auto said = [](const QWidget *w) {
        const QString name = spokenName(const_cast<QWidget *>(w));
        return QStringLiteral("%1 \"%2\"").arg(QString::fromLatin1(w->metaObject()->className()), name.left(40));
    };
    for (QWidget *w = top->nextInFocusChain(); w && w != top; w = w->nextInFocusChain()) {
        if (!w->isVisibleTo(top) || !w->isEnabledTo(top) || !(w->focusPolicy() & Qt::TabFocus) || w->focusProxy() || w->window() != top) continue;
        if (qobject_cast<QAbstractScrollArea *>(w) && !qobject_cast<QAbstractItemView *>(w) && w->inherits("QScrollArea")) continue;
        ++*seen;
        if (before && !(scrolled(before) && !scrolled(w))) {
            const QRect a = place(before), b = place(w);
            const bool sameRow = qMin(a.bottom(), b.bottom()) - qMax(a.top(), b.top()) > qMin(a.height(), b.height()) / 2;
            const bool up = b.bottom() <= a.top() && b.left() <= a.right(), left = sameRow && b.right() <= a.left();
            if (up || left) back << QStringLiteral("%1 then %2").arg(said(before), said(w));
        }
        before = w;
    }
    return back;
}
}  // namespace

// The keyboard in dialogs: Tab in the order of reading, Enter for the button that finishes, Esc to leave.
void section93(WindowTestContext &ctx) {
    int steps = 0, windows = 0;
    QStringList back, stays, without;
    const auto walk = [&](QWidget *top, const QString &what) {
        for (const QString &one : stepsBack(top, &steps)) back << what + QStringLiteral(": ") + one;
    };
    eachDialog(ctx.socket, [&](QWidget &window, const char *what) {
        const QString name = QString::fromLatin1(what);
        ++windows;
        window.show();
        QCoreApplication::processEvents();
        walk(&window, name);
        QString button;
        for (const QPushButton *b : window.findChildren<QPushButton *>())
            if (b->isDefault()) button = b->text();
        // As in Everything: the button that finishes, and in the lists the one for the entry that is selected.
        static const QHash<QString, QString> others{{QStringLiteral("Import Everything Settings"), QStringLiteral("Import")}, {QStringLiteral("Undo History"), QStringLiteral("&Undo")},
                                                    {QStringLiteral("Export Settings"), QStringLiteral("&Next")}, {QStringLiteral("Index Journal"), QStringLiteral("&Open Path")},
                                                    {QStringLiteral("Organize Bookmarks"), QStringLiteral("&Edit...")}, {QStringLiteral("Organize Filters"), QStringLiteral("&Edit...")},
                                                    {QStringLiteral("Organize Search History"), QStringLiteral("&Open")}, {QStringLiteral("Run History"), QStringLiteral("&Open")}};
        if (button != others.value(name, QStringLiteral("OK")) || !window.focusWidget()) without << QStringLiteral("%1, Enter is \"%2\"").arg(name, button);
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &escape);
        QCoreApplication::processEvents();
        if (window.isVisible()) stays << name;
        window.hide();
    });
    {
        OptionsDialog dialog(Options(), ctx.socket);
        dialog.show();
        for (int page = 0; page < static_cast<int>(dialog.pageTree().size()); ++page) {
            dialog.showPage(page);
            QCoreApplication::processEvents();
            if (dialog.currentPage() == page) walk(&dialog, QStringLiteral("Options %1").arg(page));
        }
    }
    for (const QString &one : std::as_const(back)) std::printf("  Tab goes back, %s\n", qPrintable(one));
    for (const QString &one : std::as_const(stays)) std::printf("  Esc leaves it open: %s\n", qPrintable(one));
    ctx.check(windows >= 18 && steps > 300 && back.isEmpty(), "Tab goes through every dialog and page of Options in the order they are read");
    for (const QString &one : std::as_const(without)) std::printf("  not ready for the keyboard: %s\n", qPrintable(one));
    ctx.check(without.isEmpty(), "every dialog opens with a control ready for the keyboard and a button that Enter presses");
    ctx.check(stays.isEmpty(), "and Esc closes every dialog");
}

// While the program's own index process loads the database, the window is there and says so, and can be used and closed.
void section95(WindowTestContext &ctx) {
    const auto until = [](const std::function<bool()> &done, int most) {
        QElapsedTimer waited;
        waited.start();
        while (!done() && waited.elapsed() < most) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return done();
    };
    ev::Client::setHeld(true);
    {
        auto window = std::make_unique<MainWindow>(ctx.socket, nullptr, true);
        window->runSearch();
        window->show();
        QCoreApplication::processEvents();
        ctx.check(window->statusText() == I18n::text("Loading..."), "a window whose database is being loaded shows at once and says Loading... where the number of items is");
        bool asked = false, bar = false;
        QTimer look;
        QObject::connect(&look, &QTimer::timeout, &look, [&] {
            bar |= window->progressBar()->isVisible();
            if (QWidget *box = QApplication::activeModalWidget()) { asked = true; box->close(); }
        });
        look.start(20);
        window->setQuery(QStringLiteral("nothing-is-called-this"));
        window->runSearch();
        until([] { return false; }, 1200);
        window->setQuery(QStringLiteral("ext:toml"));
        window->runSearch();
        until([] { return false; }, 300);
        ctx.check(!asked && !bar && window->statusText() == I18n::text("Loading..."), "typing meanwhile asks nothing, and it goes on saying so without a progress bar");
        QString error;
        QElapsedTimer quick;
        quick.start();
        quint64 entries = 0, version = 0;
        const bool reached = ev::Client(ctx.socket).status(&entries, &version, &error);
        ctx.check(!reached && !error.isEmpty() && quick.elapsed() < 200, "what the window asks itself meanwhile fails at once instead of keeping it");
        ev::Client::setHeld(false);
        ctx.check(until([&] { return !window->model()->isLoading() && window->model()->rowCount() > 0; }, 5000) && window->statusText() != I18n::text("Loading...") &&
                      window->model()->row(0)->path.endsWith(".toml"),
                  "once it is loaded the list of what was typed last is there");
    }
    ev::Client::setHeld(true);
    auto closing = std::make_unique<MainWindow>(ctx.socket, nullptr, true);
    closing->runSearch();
    closing->show();
    QCoreApplication::processEvents();
    QElapsedTimer quick;
    quick.start();
    closing.reset();
    ctx.check(quick.elapsed() < 500, "a window closed while the database is loaded goes at once");
    ev::Client::setHeld(false);
    // A new window asks for its list itself; the next look at what changed is a second away.
    const QWidgetList before = QApplication::topLevelWidgets();
    ctx.window.newWindow();
    MainWindow *made = nullptr;
    for (QWidget *top : QApplication::topLevelWidgets())
        if (auto *window = qobject_cast<MainWindow *>(top); window && !before.contains(top)) made = window;
    ctx.check(made && made->model()->isSearching(), "a new window asks for its list as it opens");
    // The filter box has room for the names, also of a filter made while the window is open, up to a limit.
    if (made) {
        const auto widthWith = [&](const QString &name) {
            Options o = made->options();
            Filter filter = o.filters.first();
            filter.name = name;
            o.filters.append(filter);
            made->applyOptions(o);
            made->setFilter(made->filterCount() - 1);
            until([] { return false; }, 50);
            return made->filterBox()->width();
        };
        const int before = made->filterBox()->width(), fits = widthWith(QStringLiteral("Media (Visual)")), most = widthWith(QString(120, QLatin1Char('m')));
        std::printf("  filter box: %d, %d with a longer name, %d at most\n", before, fits, most);
        ctx.check(before <= fits && fits >= qMin(150, made->filterBox()->fontMetrics().horizontalAdvance(QStringLiteral("Media (Visual)")) + 20) && most == 150 && made->searchBox()->width() > most,
                  "the filter box is as wide as the names of the filters, up to a limit");
    }
    // Another filter shows the start of the list, as another text does and as in Everything.
    if (made) {
        made->setFilter(0);
        made->setQuery(QStringLiteral("e"));
        made->runSearch();
        until([&] { return !made->model()->isSearching(); }, 5000);
        QScrollBar *bar = made->view()->verticalScrollBar();
        const int there = qMin(40, bar->maximum());
        bar->setValue(there);
        made->setFilter(made->filterCount() - 1);
        until([&] { return !made->model()->isSearching(); }, 5000);
        const int after = bar->value();
        made->setQuery(QStringLiteral("a"));
        made->runSearch();
        until([&] { return !made->model()->isSearching(); }, 5000);
        ctx.check(there > 0 && after == 0 && bar->value() == 0, "another filter goes to the start of the list, and so does another text");
        // A search that takes long empties the list of the one before; the same files in another order stay.
        made->model()->clearList();
        ctx.check(made->model()->rowCount() == 0 && made->model()->loadedRow(0) == nullptr, "the list can be emptied while a search runs");
        made->runSearch();
        ctx.check(until([&] { return !made->model()->isSearching() && made->model()->rowCount() > 0; }, 5000), "and is filled again by it");
    }
    delete made;
    // A file with a thumbnail is dragged by it.
    {
        QTemporaryDir area;
        QImage red(300, 200, QImage::Format_RGB32);
        red.fill(Qt::red);
        const QString picture = area.filePath(QStringLiteral("picture.png")), list = area.filePath(QStringLiteral("drag.efu"));
        red.save(picture);
        QFile file(list);
        if (file.open(QIODevice::WriteOnly)) file.write("Filename,Size,Date Modified,Date Created,Attributes\r\n\"" + picture.toUtf8() + "\",1,,,0\r\n\"" + list.toUtf8() + "\",1,,,0\r\n");
        file.close();
        ctx.window.setQuery(QString());
        ctx.window.openFileList(list);
        until([&] { return !ctx.model->isSearching() && ctx.model->rowCount() == 2; }, 5000);
        int at = -1;
        for (int i = 0; i < ctx.model->rowCount(); ++i)
            if (const ev::Row *r = ctx.model->row(i); r && ev::decodePath(r->path) == picture) at = i;
        ctx.model->setFileListLook(false, true);
        const QPixmap one = ctx.model->dragPicture(at, 1, 5000), two = ctx.model->dragPicture(at, 2, 5000);
        const QSizeF size = one.deviceIndependentSize();
        std::printf("  dragged: row %d, %gx%g\n", at, size.width(), size.height());
        ctx.check(at >= 0 && qAbs(size.width() - 96) <= 1 && qAbs(size.height() - 64) <= 1 && two.size() == one.size() && two.toImage() != one.toImage() && ctx.model->dragPicture(1 - at, 1, 0).isNull(),
                  "a file dragged from the list has its thumbnail, and how many go with it");
        ctx.model->setFileListLook(ctx.window.options().fileListIcons, ctx.window.options().fileListThumbnails);
        ctx.window.openFileList(QString());
        until([&] { return !ctx.model->isSearching(); }, 5000);
    }
}
