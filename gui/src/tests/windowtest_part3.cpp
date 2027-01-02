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
#include <QMimeData>
#include <QComboBox>
#include <QCompleter>
#include <QCheckBox>
#include <QScrollBar>
#include <QListView>
#include <QPushButton>
#include <QRadioButton>
#include <QGroupBox>
#include <QProgressBar>
#include <QMenuBar>
#include <QStatusBar>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QThread>
#include <QInputDialog>
#include <QTimer>
#include <cstdio>
#include <sys/stat.h>

#include "mainwindow.h"
#include "windowsstandalone.h"
#ifdef Q_OS_WIN
#include "everythingipc.h"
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

#include <sys/stat.h>

#include "behavior.h"
#include "tooltips.h"
#include "choices.h"
#include "commandline.h"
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
#include "tests.h"
#include "windowtest_p.h"

void section34(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Filter start;
        start.name = QStringLiteral("Big pictures");
        start.query = QStringLiteral("ext:png size:>1mb");
        start.macro = QStringLiteral("bigpics");
        start.key = QStringLiteral("Ctrl+Alt+9");
        start.matchCase = 1;
        start.options = {-1, -1, -1, 1, -1};
        start.columns = {ResultModel::Size, ResultModel::Created};
        start.sortColumn = ResultModel::Size;
        start.sortOrder = Qt::DescendingOrder;
        start.view = 128;
        FilterEditor editor(start);
        int tips = 0;
        for (QWidget *widget : editor.findChildren<QWidget *>()) tips += widget->property("canonicalTooltipSourceId").toInt() > 0;
        check(tips >= 18 && editor.optionBox(5)->text() == QStringLiteral("M&atch prefix") && editor.optionBox(6)->text() == QStringLiteral("Matc&h suffix"), "Filter fields retain native help and prefix/suffix access letters");
        const Filter back = editor.filter();
        check(back == start && editor.okEnabled(), "the filter dialog gives back what it was given");
        check(editor.optionBox(0)->isChecked() && !editor.optionBox(1)->isChecked() && editor.optionBox(7)->isChecked() && editor.columnsBox()->currentIndex() == 1 && editor.selectColumnsButton()->isEnabled() &&
                  editor.sortBox()->currentText() == QStringLiteral("Size") && editor.orderBox()->currentIndex() == 1 && editor.orderBox()->isEnabled() && editor.viewBox()->currentText() == QStringLiteral("Thumbnails (128 x 128) (Large)"),
              "its options are checkboxes, and its columns, sort and view show what is set");
        Filter plain;
        plain.name = QStringLiteral("Plain");
        FilterEditor fresh(plain);
        check(fresh.columnsBox()->currentText() == QStringLiteral("(No change)") && !fresh.selectColumnsButton()->isEnabled() && fresh.sortBox()->currentText() == QStringLiteral("(No change)") && !fresh.orderBox()->isEnabled() &&
                  fresh.viewBox()->currentText() == QStringLiteral("(No change)") && fresh.viewBox()->count() == 2 + 15 && fresh.sortBox()->count() == 13 && fresh.sortBox()->itemText(12) == QStringLiteral("Other..."),
              "and a new filter changes nothing; the lists are Everything's");
        editor.setNameText(QStringLiteral("  "));
        check(!editor.okEnabled(), "and needs a name");
        QStringList seen;
        QTimer::singleShot(100, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *a : menu->actions()) seen << (a->isSeparator() ? QStringLiteral("-") : QString(a->text()).remove(QLatin1Char('&')) + (a->isChecked() ? QStringLiteral(" [x]") : QString()));
                menu->close();
            }
        });
        window.show();
        window.filterMenuAt(window.filterBox()->mapToGlobal(QPoint(5, 5)));
        const QString joined = seen.join(QStringLiteral("|"));
        check(seen.size() < 20 && seen.first() == QStringLiteral("Edit...") && joined.contains(QStringLiteral("Add to Filters...|Find Filter...|Organize Filters...")) && joined.contains(QStringLiteral("Everything [x]")) &&
                  !joined.contains(QStringLiteral("Audio")) && !joined.contains(QStringLiteral("Video")) &&
                  joined.contains(QStringLiteral("Move Filter Bar to Left")) && joined.contains(QStringLiteral("Filter Bar [x]|Status Bar [x]")) && joined.contains(QStringLiteral("Bookmarks")) && joined.contains(QStringLiteral("Preview")),
              "the filter box's right-click menu has Edit, Add, Find, Organize, the filters, the move, the bars and the sidebars");
        auto actionNamed = [&](const QString &text) -> QAction * {
            for (QAction *top : window.menuBar()->actions())
                if (top->menu())
                    for (QAction *a : top->menu()->actions())
                        if (a->text().remove(QLatin1Char('&')) == text) return a;
            return nullptr;
        };
        QAction *filterBar = actionNamed(QStringLiteral("Filter Bar")), *statusBar = actionNamed(QStringLiteral("Status Bar"));
        check(filterBar && statusBar && filterBar->isChecked() && statusBar->isChecked(), "View has Filter Bar and Status Bar, both on");
        filterBar->trigger();
        statusBar->trigger();
        check(window.filterBox()->isHidden() && window.statusBar()->isHidden() && !Options::load().showFilterBar && !Options::load().showStatusBar && !filterBar->isChecked(), "turning them off hides them and keeps the choice");
        filterBar->trigger();
        statusBar->trigger();
        check(!window.filterBox()->isHidden() && !window.statusBar()->isHidden() && Options::load().showFilterBar, "and on shows them again");
        window.filterBox()->setCurrentIndex(0);
        auto hiddenAction = [&](const QString &text) -> QAction * {
            for (QAction *a : window.actions())
                if (a->text() == text) return a;
            return nullptr;
        };
        QAction *next = hiddenAction(QStringLiteral("Next Filter")), *previous = hiddenAction(QStringLiteral("Previous Filter"));
        next->trigger();
        const int one = window.filterBox()->currentIndex();
        previous->trigger();
        previous->trigger();
        check(next && previous && one == 1 && window.filterBox()->currentIndex() == window.filterBox()->count() - 1, "Next and Previous Filter step through the filters and wrap round");
        window.filterBox()->setCurrentIndex(0);
        // A filter that sets columns, sort and view while it is in use puts them back when another is chosen.
        {
            Options withFilter = window.options();
            Filter set;
            set.name = QStringLiteral("Sets things");
            set.query = QStringLiteral("ext:toml");
            set.columns = {ResultModel::Created, ResultModel::Attributes};
            set.sortColumn = ResultModel::Size;
            set.sortOrder = Qt::DescendingOrder;
            set.view = 128;
            withFilter.filters.append(set);
            window.applyOptions(withFilter);
            const int at = window.filterBox()->count() - 1;
            const QList<int> before = window.shownColumns();
            const int sortBefore = window.view()->horizontalHeader()->sortIndicatorSection();
            settle([&] { window.filterBox()->setCurrentIndex(at); });
            const QList<int> during = window.shownColumns();
            check(during.contains(ResultModel::Created) && during.contains(ResultModel::Attributes) && during.contains(ResultModel::Name) && window.viewMode() == 2 &&
                      window.view()->horizontalHeader()->sortIndicatorSection() == ResultModel::Size && window.view()->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder,
                  "a filter adds its columns, sets its sort and its view while it is in use");
            settle([&] { window.filterBox()->setCurrentIndex(0); });
            check(window.shownColumns() == before && window.viewMode() == 0 && window.view()->horizontalHeader()->sortIndicatorSection() == sortBefore, "and they go back when another filter is chosen");
            withFilter.filters.removeLast();
            window.applyOptions(withFilter);
        }
        Options o = window.options();
        o.showFilterBar = true;
        window.applyOptions(o);
        o.showFilterBar = false;
        OptionsDialog dialog(o, socket);
        check(dialog.options().showFilterBar == false, "Options keeps the filter bar choice");
        check(dialog.pageTree() == QStringList({QStringLiteral("General"), QStringLiteral("  UI"), QStringLiteral("  Home"), QStringLiteral("  Search"), QStringLiteral("  Results"), QStringLiteral("  View"),
                                                 QStringLiteral("  Context Menu"), QStringLiteral("  Fonts and Colors"), QStringLiteral("  Keyboard"), QStringLiteral("  Appearance"),
                                                 QStringLiteral("  Preview"), QStringLiteral("History"), QStringLiteral("Indexes"), QStringLiteral("  FAT"), QStringLiteral("  NTFS"), QStringLiteral("  ReFS"),
                                                 QStringLiteral("  Network Drives"),
#ifdef Q_OS_LINUX
                                                 QStringLiteral("  btrfs"), QStringLiteral("  ext4"), QStringLiteral("  XFS"), QStringLiteral("  ZFS"),
#endif
                                                 QStringLiteral("  Folders"), QStringLiteral("  File Lists"), QStringLiteral("  Network Indexes"), QStringLiteral("  Properties"),
                                                 QStringLiteral("  Exclude"), QStringLiteral("Plug-ins"), QStringLiteral("  HTTP Server"), QStringLiteral("  ETP/FTP Server"),
                                                 QStringLiteral("Advanced")}),
              "the Options pages are E0's tree (with Appearance and Preview added under General; filters are only in Organize Filters)");
        {
            Options changed = o;
            changed.historyKeep = 77;
            OptionsDialog kept(changed, socket);
            check(kept.options().historyKeep == 77, "the History page keeps the number of searches");
            kept.showPage(5);
            check(kept.pageTree().size() == dialog.pageTree().size(), "and a page can be shown by its number");
        }
    }
}

void section35(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        AdvancedRenameDialog rename({QStringLiteral("/tmp/example.txt")}, false, QStringLiteral("Rename"), QStringLiteral("test"));
        bool oldBuddy = false, newBuddy = false, allLabelsHaveBuddies = true;
        for (QLabel *label : rename.findChildren<QLabel *>()) {
            if (label->text() == QLatin1String("Old &format:")) oldBuddy = label->buddy() == rename.oldBox();
            if (label->text() == QLatin1String("New for&mat:")) newBuddy = label->buddy() == rename.newBox();
            if (label->text().contains(QLatin1Char('&'))) allLabelsHaveBuddies &= label->buddy() != nullptr;
        }
        check(oldBuddy && newBuddy && allLabelsHaveBuddies, "Rename preserves the distinct Alt+F/Alt+M fields and every mnemonic label has a focus target");
        const QPair<QString, int> expressions[] = {{QStringLiteral("1 + 2"), 3}, {QStringLiteral("2 * 3"), 6}, {QStringLiteral("(2+3)*2"), 10},
            {QStringLiteral("+5"), 10}, {QStringLiteral("-2"), 3}, {QStringLiteral("1/0"), 26}, {QStringLiteral("0/0"), 26}, {QStringLiteral("2^3"), 1},
            {QStringLiteral("10/3"), 3}, {QStringLiteral("1.5+2.5"), 4}, {QStringLiteral("nope"), 1}, {QStringLiteral("2+"), 2}, {QStringLiteral("0"), 1},
            {QStringLiteral("-100"), 1}, {QStringLiteral("999999"), 26}, {QStringLiteral("2**3"), 1}, {QStringLiteral("0x10"), 16}, {QStringLiteral("1<<3"), 8},
            {QStringLiteral("2&3"), 2}, {QStringLiteral("5%2"), 1}, {QStringLiteral("2e1"), 2}};
        for (const auto &entry : expressions) check(EditDialogs::goToNumber(entry.first, 5, 26) == entry.second, qPrintable(QStringLiteral("Go To matches the native expression: ") + entry.first));
        check(EditDialogs::goToNumber(QString(5000, QLatin1Char('1')), 5, 26) == 1 && EditDialogs::goToNumber(QString(200, QLatin1Char('(')), 5, 26) == 1,
              "Go To bounds oversized and deeply nested input");
        GoToDialog relative(26, nullptr, 5);
        check(relative.numberBox()->text() == QStringLiteral("5") && relative.focusWidget() == relative.numberBox() && relative.numberBox()->selectedText() == QStringLiteral("5"), "Go To starts with the current result selected in the focused edit field");
        relative.numberBox()->setText(QStringLiteral("+5")); check(relative.number() == 10, "Go To evaluates offsets against its opening result");
        GoToDialog go(10);
        QLabel *kind = go.findChild<QLabel *>();
        check(kind && kind->buddy() == go.findChild<QComboBox *>(), "Go To Alt+O has a combo buddy");
        SetFileTimeDialog times;
        const auto dates = times.findChildren<QDateTimeEdit *>();
        check(dates.size() == 3 && !dates[1]->isEnabled() && !dates[2]->isEnabled(), "custom dates are disabled under No change");
        times.choose(1, SetFileTimeDialog::Custom);
        check(dates[1]->isEnabled() && !dates[2]->isEnabled(), "choosing Custom enables only its own date field");
        times.choose(1, SetFileTimeDialog::NoChange);
        check(!dates[1]->isEnabled(), "leaving Custom disables its date field again");
        const auto commands = window.commands();
        auto defaults = [&](const QString &id) {
            for (const auto &command : commands)
                if (command.id == id) return command.defaults;
            return QStringList();
        };
        check(defaults(QStringLiteral("Folders/Up One Dir")).contains(QStringLiteral("Alt+Up")) &&
                  defaults(QStringLiteral("Search Edit/Show All Search History")).contains(QStringLiteral("[Search Edit]Alt+Up")) &&
                  !defaults(QStringLiteral("History/Search History")).contains(QStringLiteral("Alt+Up")),
              "Alt+Up navigates folders globally and opens history only within Search Edit");
        check(window.statusBar()->findChildren<QFrame *>(QStringLiteral("statusPaneSeparator")).size() >= 7, "status cells have explicit pane separators independent of the desktop style");
    }
}

void section36(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Options start;
        start.showTrayIcon = false; start.runInBackground = true; start.sizeFormat = Options::SizeMegabytes;
        OptionsDialog dialog(start, socket);
        check(dialog.options() == start, "tray visibility, background operation and MB format round-trip independently");
        auto *stack = dialog.findChild<QStackedWidget *>();
        dialog.showPage(11);
        QWidget *ui = stack->currentWidget();
        QStringList uiChecks;
        for (QCheckBox *box : ui->findChildren<QCheckBox *>()) uiChecks << box->text();
        bool scaleBuddy = false;
        for (QLabel *label : ui->findChildren<QLabel *>()) if (label->text() == QLatin1String("&Scale:")) scaleBuddy = qobject_cast<QSpinBox *>(label->buddy());
        check(scaleBuddy && uiChecks == QStringList({QStringLiteral("Run in &background"), QStringLiteral("Show tray &icon"), QStringLiteral("Single click &tray"),
                  QStringLiteral("Create a new &window from the system tray"), QStringLiteral("Create a &new window when running Everywhere"),
                  QStringLiteral("&Open searches in tabs"), QStringLiteral("Switch to new search tabs i&mmediately")}),
              "UI contains Scale and the seven canonical switches in order with their access letters");
        QCheckBox *trayIcon = nullptr, *singleTray = nullptr, *newTray = nullptr;
        for (QCheckBox *box : ui->findChildren<QCheckBox *>()) {
            if (box->text() == QLatin1String("Show tray &icon")) trayIcon = box;
            if (box->text() == QLatin1String("Single click &tray")) singleTray = box;
            if (box->text() == QLatin1String("Create a new &window from the system tray")) newTray = box;
        }
        check(trayIcon && singleTray && newTray && !singleTray->isEnabled() && !newTray->isEnabled(), "tray activation controls are disabled when the tray icon is hidden");
        if (trayIcon) trayIcon->setChecked(true);
        check(singleTray && newTray && singleTray->isEnabled() && newTray->isEnabled(), "showing the tray icon re-enables its activation controls");
        if (trayIcon) trayIcon->setChecked(false);
        dialog.showPage(6);
        QWidget *viewPage = stack->currentWidget();
        QStringList viewChecks;
        for (QCheckBox *box : viewPage->findChildren<QCheckBox *>()) viewChecks << box->text();
        QComboBox *formats = nullptr;
        for (QLabel *label : viewPage->findChildren<QLabel *>()) if (label->text() == QLatin1String("Size &format:")) formats = qobject_cast<QComboBox *>(label->buddy());
        check(viewChecks.mid(0, 5) == QStringList({QStringLiteral("Alternate row &color"), QStringLiteral("Show row &mouseover"), QStringLiteral("Show &highlighted search terms"),
                  QStringLiteral("Show selected item in status &bar"), QStringLiteral("Show total si&ze in status bar")}) && formats && formats->count() == 4 && formats->currentData().toInt() == Options::SizeMegabytes,
              "View owns the five canonical switches and four size formats without losing stored IDs");
        dialog.showPage(3);
        QCheckBox *exclude = nullptr;
        for (QCheckBox *box : stack->currentWidget()->findChildren<QCheckBox *>()) if (box->text() == QLatin1String("Do not select &extension when renaming")) exclude = box;
        check(exclude && !exclude->isChecked(), "Do not select extension shows the inverse of the existing selection setting");
        if (exclude) exclude->setChecked(true);
        check(!dialog.options().selectExtensionWhenRenaming, "the canonical negative caption preserves the actual rename behavior");
        ResultModel::setDisplay(Options::SizeMegabytes, 0, false);
        ResultModel::setStandards(0, QString());
        check(ResultModel::formatSize(1048577) == QLatin1String("2 MB") && ResultModel::formatSize(0) == QLatin1String("0 MB"), "MB sizes round upward in the chosen unit");
        ResultModel::setDisplay(Options::SizeKilobytes, 0, false);
        check(!ResultModel::formatSize(~quint64(0)).startsWith(QLatin1Char('0')), "rounding the maximum file size does not overflow");
        window.applyOptions(window.options());
    }
}

void section37(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Options start; start.singleClickOpen = 1; start.underlineTitles = 3; start.fullRowSelect = false;
        OptionsDialog dialog(start, socket); dialog.showPage(3);
        check(dialog.options() == start, "Results click, underline and full-row choices round-trip independently");
        QComboBox *clicks = nullptr, *underlines = nullptr;
        QWidget *page = dialog.findChild<QStackedWidget *>()->currentWidget();
        for (QLabel *label : page->findChildren<QLabel *>()) {
            if (label->text() == QLatin1String("Single click &open:")) clicks = qobject_cast<QComboBox *>(label->buddy());
            if (label->text() == QLatin1String("&Underline icon titles:")) underlines = qobject_cast<QComboBox *>(label->buddy());
        }
        check(clicks && clicks->count() == 3 && underlines && underlines->count() == 4 && underlines->isEnabled(), "Results preserves canonical click/underline choices and focus buddies");
        if (clicks) clicks->setCurrentIndex(2);
        check(underlines && !underlines->isEnabled() && dialog.options().underlineTitles == 3, "double-click mode disables underlining without discarding its saved choice");
        QStandardItemModel sample(2, 2); sample.setData(sample.index(0, 0), QStringLiteral("first")); sample.setData(sample.index(0, 1), QStringLiteral("path"));
        QTableView table; table.setModel(&sample); table.resize(400, 200);
        table.setItemDelegate(new Behavior::ResultDelegate(&table));
        Behavior::configureResultView(&table, 1, 1, false);
        check(Behavior::singleClickEnabled(&table), "single-click mode reaches the item view's activation policy");
        QStyleOptionViewItem name; name.widget = &table; name.index = sample.index(0, 0); name.state = QStyle::State_Selected;
        Behavior::prepareResultOption(&name);
        QStyleOptionViewItem path = name; path.index = sample.index(0, 1); Behavior::prepareResultOption(&path);
        check(name.font.underline() && (name.state & QStyle::State_Selected) && !(path.state & QStyle::State_Selected), "name-only selection and Always underline reach the painted style options");
        Behavior::configureResultView(&table, 1, 3, true);
        name.font.setUnderline(false); name.state = QStyle::State_MouseOver; Behavior::prepareResultOption(&name);
        const bool hoverUnderline = name.font.underline(); name.state = {}; Behavior::prepareResultOption(&name);
        check(hoverUnderline && !name.font.underline(), "Hover underlining follows the actual hover state");
        Behavior::configureResultView(&table, 2, 1, true); name.state = QStyle::State_MouseOver; Behavior::prepareResultOption(&name);
        check(!Behavior::singleClickEnabled(&table) && !name.font.underline(), "double-click mode suppresses single-click underlining");
        table.show(); QCoreApplication::processEvents();
        int activated = 0; QObject::connect(&table, &QTableView::activated, [&] { ++activated; });
        auto clickCell = [&] {
            const QPoint at = table.visualRect(sample.index(0, 0)).center();
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                QMouseEvent event(type, QPointF(at), table.viewport()->mapToGlobal(QPointF(at)), Qt::LeftButton, type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QCoreApplication::sendEvent(table.viewport(), &event);
            }
        };
        clickCell(); check(activated == 0, "one click does not execute a result in double-click mode");
        Behavior::configureResultView(&table, 1, 2, true); clickCell();
        check(activated == 1, "one click executes exactly once in single-click mode");
    }
}

void section38(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const QMap<QString, int> native = {{QStringLiteral("View/Increase Thumbnail Size"), 1467}, {QStringLiteral("View/Decrease Thumbnail Size"), 1469},
                                          {QStringLiteral("Tools/Debug/Console"), 448}};
        QMap<QString, QStringList> defaults;
        for (const CommandInfo &command : window.commands()) defaults.insert(command.id, command.defaults);
        for (auto it = native.cbegin(); it != native.cend(); ++it) {
            const QKeySequence wanted = QKeySequence::fromString(Importer::keyText(it.value()), QKeySequence::PortableText);
            bool found = false;
            for (const QString &binding : defaults.value(it.key())) { const KeyBinding key = KeyBinding::parse(binding); found |= key.scope == KeyScope::Global && key.key == wanted; }
            check(found && !wanted.isEmpty(), qPrintable(QStringLiteral("canonical native virtual-key binding: ") + it.key()));
        }
        check(defaults.value(QStringLiteral("View/Increase Thumbnail Size")).contains(QStringLiteral("Ctrl+Alt++")) &&
                  defaults.value(QStringLiteral("View/Decrease Thumbnail Size")).contains(QStringLiteral("Ctrl+Alt+-")), "nonredundant thumbnail-size aliases remain available");
    }
}

void section39(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        OptionsDialog options(Options(), socket);
        int linked = 0;
        for (QWidget *widget : options.findChildren<QWidget *>()) if (widget->property("canonicalTooltipSourceId").toInt() > 0) {
            ++linked;
            check(widget->property("tooltipInitialMs").toInt() == 500 && widget->property("tooltipReshowMs").toInt() == 100 && widget->toolTipDuration() == 32767 && !widget->toolTip().isEmpty(),
                  "an Options tooltip carries the observed Win32 timing and control binding");
        }
        check(linked >= 50, "supported Options fields have native tooltip bindings");
        AdvancedSearchDialog advanced({QStringLiteral("Everything")}, 0);
        int fields = 0;
        for (QWidget *widget : advanced.findChildren<QWidget *>()) fields += widget->property("canonicalTooltipSourceId").toInt() > 0;
        check(fields >= 80 && advanced.allWordsBox()->toolTip().contains(QLatin1Char('*')), "Advanced Search fields, modifiers, ranges and attributes have their corresponding help");
        QWidget host; host.resize(300, 120);
        QPushButton first(QStringLiteral("First"), &host), second(QStringLiteral("Second"), &host);
        first.setGeometry(10, 10, 100, 40); second.setGeometry(150, 10, 100, 40);
        // The initial delay (400 ms) is far from the reshow delay (15 ms), and visible popups are polled for rather than
        // waited for: a loaded machine runs timers late, and a late timer must not read as the wrong delay (#53).
        const Tooltips::Profile slow{400, 15, 600};
        Tooltips::set(&first, QStringLiteral("literal <tag>\nnext line"), QStringLiteral("test/first"), 0, slow);
        Tooltips::set(&second, QStringLiteral("second field"), QStringLiteral("test/second"), 0, slow);
        host.show(); host.activateWindow(); QCoreApplication::processEvents();
        auto wait = [](int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };
        auto hover = [](QWidget *widget) {
            const QPoint point = widget->rect().center();
            QMouseEvent move(QEvent::MouseMove, QPointF(point), widget->mapToGlobal(QPointF(point)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(widget, &move);
        };
        auto until = [&](const std::function<bool()> &done, int ms) {
            QElapsedTimer timer;
            timer.start();
            while (!done() && timer.elapsed() < ms) wait(5);
            return done();
        };
        auto showing = [](const QString &text) { return [text] { return QToolTip::isVisible() && QToolTip::text().contains(text); }; };
        auto hidden = [] { return !QToolTip::isVisible(); };
        hover(&first); wait(100); check(!QToolTip::isVisible(), "a tooltip waits for its initial delay");
        check(until(showing(QStringLiteral("&lt;tag&gt;")), 3000) && QToolTip::text().contains(QStringLiteral("<br>")), "tooltip text stays literal while preserving line breaks");
        QEvent leave(QEvent::Leave); QApplication::sendEvent(&first, &leave); hover(&second);
        QElapsedTimer reshow; reshow.start();
        check(until(showing(QStringLiteral("second field")), 3000) && reshow.elapsed() < 380, "moving between tools uses the shorter reshow delay");
        QKeyEvent key(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier); QApplication::sendEvent(&second, &key);
        check(!QToolTip::isVisible(), "keyboard input immediately dismisses a tooltip");
        hover(&first); check(until(showing(QStringLiteral("literal")), 3000) && until(hidden, 3000), "a tooltip expires after its configured duration");
        first.setEnabled(false); hover(&first); wait(600); check(!QToolTip::isVisible() && !first.toolTip().isEmpty(), "disabled controls retain help text without displaying a hover popup");
        QString dynamicText = QStringLiteral("first dynamic cell");
        Tooltips::dynamic(&second, [&](const QPoint &) { return dynamicText; }, QStringLiteral("test/dynamic"), slow);
        hover(&second); check(until(showing(dynamicText), 3000), "dynamic fields obtain their help from the current hovered value");
        dynamicText = QStringLiteral("second dynamic cell"); hover(&second); reshow.start();
        check(until(showing(dynamicText), 3000) && reshow.elapsed() < 380, "moving to a changed value within one viewport uses the reshow delay");
        Tooltips::dismiss(&second); check(!QToolTip::isVisible(), "a model or viewport change can dismiss stale dynamic help immediately");
        {
            // While the list changes under it and the hand trembles, a tooltip still comes in time.
            dynamicText = QStringLiteral("a resting pointer");
            QEvent away(QEvent::Leave); QApplication::sendEvent(&first, &away); wait(50);
            QElapsedTimer rest; rest.start();
            int moves = 0;
            while (!showing(dynamicText)() && rest.elapsed() < 3000) {
                const QPointF at(second.rect().center() + QPoint(++moves % 2 * 8, 0));
                QMouseEvent move(QEvent::MouseMove, at, second.mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(&second, &move);
                Tooltips::refresh(&second);
                wait(40);
            }
            check(moves > 3 && rest.elapsed() < 1500, "neither moves on the same file nor changes of the list hold a tooltip back");
            dynamicText = QStringLiteral("the changed file"); Tooltips::refresh(&second);
            check(until(showing(dynamicText), 1000), "a tooltip that is shown says what changed");
            Tooltips::dismiss(&second);
            const QChar may(0x200b), never(0x2060);
            check(Tooltips::breakable(QStringLiteral("a.txt\nPath: E:\\foo\\bar\nDate: 02/01/2027")) ==
                          QStringLiteral("a.txt\nPath: E:") + never + QStringLiteral("\\foo\\") + may + QStringLiteral("bar\nDate: 02/01/2027") &&
                      Tooltips::breakable(QStringLiteral("/home/a\\b/c")) == QStringLiteral("/home/") + may + QStringLiteral("a\\b/") + may + QStringLiteral("c"),
                  "a long path goes on in the next line after a separator, never after the drive");
        }
        dynamicText.clear(); hover(&second); wait(600); check(!QToolTip::isVisible(), "an empty dynamic result has no popup");
        first.setEnabled(true);
        Tooltips::set(&first, QStringLiteral("option help"), QStringLiteral("options/test"), 0, slow);
        Tooltips::Preferences preferences; preferences.options = false;
        Tooltips::configure(preferences); hover(&first); wait(600); check(!QToolTip::isVisible(), "Options help can be disabled independently");
        preferences.options = true; preferences.initial = 20; preferences.duration = 80;
        Tooltips::configure(preferences); hover(&first); check(until(showing(QStringLiteral("option help")), 300), "a configured initial delay overrides the default");
        check(until(hidden, 450), "a configured expiry overrides the default");
        dynamicText = QStringLiteral("result help");
        Tooltips::dynamic(&second, [&](const QPoint &) { return dynamicText; }, QStringLiteral("results/thumbnails"), slow);
        preferences.results = false; Tooltips::configure(preferences); hover(&second); wait(600);
        check(!QToolTip::isVisible(), "result help can be disabled independently of Options help");
        preferences.results = true; preferences.initial = 1000; preferences.detailedInitial = 20; preferences.duration = 0;
        Tooltips::configure(preferences); hover(&second); check(until(showing(dynamicText), 300), "detailed results honor their own initial delay");
        preferences.detailed = false; preferences.resultInitial = 300;
        Tooltips::configure(preferences); hover(&second); wait(100); check(!QToolTip::isVisible(), "name-only thumbnails use the ordinary result delay");
        check(until(showing(dynamicText), 3000), "ordinary result help appears after its configured delay");
        Tooltips::configure({});
        check(!Tooltips::detailedAt(0, true, true, true, true) && Tooltips::detailedAt(1, false, true, false, true) && !Tooltips::detailedAt(1, false, false, true, true) &&
                  Tooltips::detailedAt(1, true, false, true, true), "default detailed help follows native icon and thumbnail hit areas");
        check(Tooltips::detailedAt(2, false, false, true, true) && !Tooltips::detailedAt(2, false, false, false, true) &&
                  Tooltips::detailedAt(3, false, false, false, true) && !Tooltips::detailedAt(3, false, false, false, false) && Tooltips::detailedAt(4, false, false, false, false),
              "the documented detailed modes distinguish text, name-column whitespace, and other columns");
        preferences = {}; preferences.initial = 20; preferences.fontFamily = QApplication::font().family(); preferences.fontPixels = 18; preferences.maxResultWidth = 180;
        dynamicText = QStringLiteral("Path: /disposable/") + QStringLiteral("long-directory/").repeated(12) + QStringLiteral("\nSize: 52 bytes");
        Tooltips::configure(preferences); hover(&second); until(showing(QStringLiteral("long-directory")), 3000);
        // The popup showing the current tip: an older one can still be fading out, with no text.
        QLabel *popup = nullptr;
        for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *label = qobject_cast<QLabel *>(widget); label && label->isVisible() && widget->windowType() == Qt::ToolTip && label->text() == QToolTip::text()) popup = label;
        check(popup && popup->width() <= 180 && popup->height() > 40 && popup->font().pixelSize() == 18, "result tips wrap to their configured maximum width using the configured pixel font size");
        preferences.maxResultWidth = 0; dynamicText = QStringLiteral("Path: /disposable/some long-named folder/for the album.jpg\nSize: 52 bytes\nDate Modified: today");
        Tooltips::configure(preferences); hover(&second); until(showing(QStringLiteral("for the album")), 3000);
        popup = nullptr;
        for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *label = qobject_cast<QLabel *>(widget); label && label->isVisible() && widget->windowType() == Qt::ToolTip && label->text() == QToolTip::text()) popup = label;
        check(popup && !popup->wordWrap() && popup->size() == popup->sizeHint(), "and one that fits has each line whole, and all of them");
        Tooltips::configure({}); hover(&first); until(showing(QStringLiteral("option help")), 3000);
        popup = nullptr;
        for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *label = qobject_cast<QLabel *>(widget); label && label->isVisible() && widget->windowType() == Qt::ToolTip && label->text() == QToolTip::text()) popup = label;
        check(popup && popup->maximumWidth() > 180 && popup->font().pixelSize() != 18, "a later form tooltip restores default font and unconstrained layout");
        Tooltips::dismiss(&first);
        const QPalette originalPalette = QApplication::palette();
        for (bool dark : {false, true}) {
            QPalette palette = originalPalette; palette.setColor(QPalette::Window, dark ? Qt::black : Qt::white); QApplication::setPalette(palette);
            preferences = {}; preferences.initial = 20;
            preferences.borderColor = QStringLiteral("#123456"); preferences.borderDarkColor = QStringLiteral("#654321");
            preferences.backgroundColor = QStringLiteral("#ffeecc"); preferences.backgroundDarkColor = QStringLiteral("#112233");
            preferences.foregroundColor = QStringLiteral("#445566"); preferences.foregroundDarkColor = QStringLiteral("#eeddcc");
            Tooltips::configure(preferences); hover(&first); until(showing(QStringLiteral("option help")), 3000);
            popup = nullptr;
            for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *label = qobject_cast<QLabel *>(widget); label && label->isVisible() && widget->windowType() == Qt::ToolTip && label->text() == QToolTip::text()) popup = label;
            check(popup && popup->palette().color(QPalette::WindowText) == QColor(dark ? QStringLiteral("#eeddcc") : QStringLiteral("#445566")) &&
                      popup->palette().color(QPalette::Window) == QColor(dark ? QStringLiteral("#112233") : QStringLiteral("#ffeecc")),
                  "tooltip popups apply independent light and dark foreground/background colors");
            if (popup) {
                const QImage rendered = popup->grab().toImage();
                check(rendered.pixelColor(0, rendered.height() / 2) == QColor(dark ? QStringLiteral("#654321") : QStringLiteral("#123456")),
                      "the rendered tooltip border uses its theme-specific custom color");
            }
        }
        QApplication::setPalette(originalPalette); Tooltips::configure({}); hover(&first); until(showing(QStringLiteral("option help")), 3000);
        popup = nullptr;
        for (QWidget *widget : QApplication::topLevelWidgets()) if (auto *label = qobject_cast<QLabel *>(widget); label && label->isVisible() && widget->windowType() == Qt::ToolTip && label->text() == QToolTip::text()) popup = label;
        check(popup && popup->styleSheet().isEmpty(), "restoring default tooltip colors clears reused-popup styling");
        Tooltips::dismiss(&first);
        check(ResultModel::tooltipColumns({ResultModel::Name, ResultModel::Path}, {QStringLiteral("width"), QStringLiteral("HEIGHT"), QStringLiteral("date-modified"), QStringLiteral("path"), QStringLiteral("unsupported")}) ==
                  QList<int>({ResultModel::Name, ResultModel::Path, ResultModel::Width, ResultModel::Height, ResultModel::Modified}), "extra tooltip properties append in order, normalize names, and omit duplicates and unknown handlers");
        Options stored; stored.optionsTooltips = false; stored.resultTooltips = false; stored.detailedResultTooltips = false;
        stored.tooltipBorderColor = QStringLiteral("#123456");
        stored.tooltipBorderDarkColor = QStringLiteral("#654321");
        stored.tooltipBackgroundColor = QStringLiteral("#ffffff");
        stored.tooltipBackgroundDarkColor = QStringLiteral("#111111");
        stored.tooltipForegroundColor = QStringLiteral("#222222");
        stored.tooltipForegroundDarkColor = QStringLiteral("#eeeeee");
        stored.tooltipFontFamily = QStringLiteral("DejaVu Sans"); stored.tooltipFontPixels = 18; stored.resultTooltipMaxWidth = 180;
        stored.detailedTooltipProperties = {QStringLiteral("extension"), QStringLiteral("width")};
        stored.tooltipInitialMs = 123; stored.tooltipReshowMs = 25; stored.tooltipDurationMs = 456;
        stored.resultTooltipInitialMs = 234; stored.detailedTooltipInitialMs = 345;
        QTemporaryDir area; QSettings settings(area.filePath(QStringLiteral("tooltips.ini")), QSettings::IniFormat);
        stored.saveTo(settings);
        check(Options::loadFrom(settings) == stored && OptionsDialog(stored, socket).options() == stored, "tooltip preferences survive settings and dialogs without visible controls");
        stored.detailedResultTooltips = 4; stored.saveTo(settings);
        check(Options::loadFrom(settings) == stored, "detailed tooltip mode remains an integer across settings round trips");
        settings.setValue(QStringLiteral("options/detailedResultTooltips"), QStringLiteral("false"));
        check(Options::loadFrom(settings).detailedResultTooltips == 0, "the former boolean false setting migrates to disabled detailed help");
        settings.setValue(QStringLiteral("options/detailedResultTooltips"), QStringLiteral("true"));
        check(Options::loadFrom(settings).detailedResultTooltips == 1, "the former boolean true setting migrates to the native default mode");
        QTemporaryDir native; QFile ini(native.filePath(QStringLiteral("Everything.ini")));
        if (ini.open(QIODevice::WriteOnly)) { ini.write("[Everything]\nwindow_wide=900\nshow_detailed_listview_tooltips=3\ntooltip_font=DejaVu Sans\ntooltip_font_size=18\nlistview_tooltip_max_width=180\nlistview_detailed_tooltip_add_properties=width;extension\n"); ini.close(); }
        check(Importer::plan({native.path()}, {}, Options(), {}).options.detailedResultTooltips == 3, "native INI detailed modes retain all five values instead of collapsing to a boolean");
        const Options appearance = Importer::plan({native.path()}, {}, Options(), {}).options;
        check(appearance.tooltipFontFamily == QStringLiteral("DejaVu Sans") && appearance.tooltipFontPixels == 18 && appearance.resultTooltipMaxWidth == 180 && appearance.detailedTooltipProperties == QStringList({QStringLiteral("width"), QStringLiteral("extension")}),
              "native tooltip font, width, and added properties import into typed preferences");
        check(Look::hexColorText(QStringLiteral(" #AaBBcC ")) == QLatin1String("#aabbcc") && Look::hexColorText(QStringLiteral("red")).isEmpty() &&
                  Look::hexColorText(QStringLiteral("#123456; background: red")).isEmpty(), "tooltip colors accept only normalized native RGB values");
        check(ini.open(QIODevice::WriteOnly | QIODevice::Truncate), "the disposable native tooltip color fixture opens");
        ini.write("[Everything]\nwindow_wide=900\ntooltip_border_color=#123456\ntooltip_border_dark_color=#654321\ntooltip_background_color=#FFFFFF\ntooltip_background_dark_color=#111111\ntooltip_foreground_color=#222222\ntooltip_foreground_dark_color=#EEEEEE\n"); ini.close();
        const Options colors = Importer::plan({native.path()}, {}, Options(), {}).options;
        check(colors.tooltipBorderColor == stored.tooltipBorderColor &&
                  colors.tooltipBorderDarkColor == stored.tooltipBorderDarkColor &&
                  colors.tooltipBackgroundColor == stored.tooltipBackgroundColor &&
                  colors.tooltipBackgroundDarkColor == stored.tooltipBackgroundDarkColor &&
                  colors.tooltipForegroundColor == stored.tooltipForegroundColor &&
                  colors.tooltipForegroundDarkColor == stored.tooltipForegroundDarkColor, "all six native tooltip colors import independently and normalize case");
        check(ini.open(QIODevice::WriteOnly | QIODevice::Truncate), "the disposable native color reset fixture opens");
        ini.write("[Everything]\nwindow_wide=900\ntooltip_border_color=invalid\ntooltip_background_color=\n"); ini.close();
        const Options resetColors = Importer::plan({native.path()}, {}, colors, {}).options;
        check(resetColors.tooltipBorderColor == colors.tooltipBorderColor && resetColors.tooltipBackgroundColor.isEmpty(), "invalid native colors are ignored while empty colors restore defaults");
        settings.setValue(QStringLiteral("options/tooltipBorderColor"), QStringLiteral("#123456; padding: 30px"));
        check(Options::loadFrom(settings).tooltipBorderColor.isEmpty(), "invalid stored tooltip colors cannot enter a style sheet");
        const int nativeSizes[] = {Options::SizeAuto, Options::SizeBytes, Options::SizeKilobytes, Options::SizeMegabytes};
        for (int value = 0; value < 4; ++value) {
            check(ini.open(QIODevice::WriteOnly | QIODevice::Truncate), "the disposable native size-format fixture opens");
            ini.write(QByteArray("[Everything]\r\nwindow_wide=900\r\nsize_format=") + QByteArray::number(value) + "\r\n"); ini.close();
            check(Importer::plan({native.path()}, {}, Options(), {}).options.sizeFormat == nativeSizes[value],
                  "native size-format imports preserve Auto, Bytes, KB and MB independently of saved enum IDs");
        }
        settings.setValue(QStringLiteral("options/tooltipInitialMs"), -1);
        settings.setValue(QStringLiteral("options/resultTooltipInitialMs"), 32768);
        check(Options::loadFrom(settings).tooltipInitialMs == 0 && Options::loadFrom(settings).resultTooltipInitialMs == 0, "invalid tooltip delays fall back to native defaults");
    }
}

void section40(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        OptionsDialog dialog(Options(), socket);
        const QMap<QString, int> expected = {
            {QStringLiteral("startMenuShortcut"), 1056}, {QStringLiteral("desktopShortcut"), 1058},
            {QStringLiteral("generalLanguage"), 1064}, {QStringLiteral("generalDownload"), 1052}, {QStringLiteral("generalStoreData"), 1053},
            {QStringLiteral("generalUpdates"), 1060}, {QStringLiteral("generalService"), 1055}, {QStringLiteral("generalAdminIndexing"), 1598},
            {QStringLiteral("generalRunAdmin"), 1054}, {QStringLiteral("generalContextMenu"), 1061}, {QStringLiteral("generalQuickLaunch"), 1057},
            {QStringLiteral("generalUrl"), 1062}, {QStringLiteral("generalEfu"), 1063}, {QStringLiteral("pluginsEnable"), 1514},
            {QStringLiteral("pluginsRemove"), 1519}, {QStringLiteral("pluginsEnableOne"), 1529}, {QStringLiteral("pluginsFind"), 1530},
            {QStringLiteral("searchAsYouType"), 1072}, {QStringLiteral("wholeFilenameWildcards"), 1121}, {QStringLiteral("operatorWords"), 1122},
            {QStringLiteral("replaceSlashes"), 1125}, {QStringLiteral("operatorPrecedence"), 1126}, {QStringLiteral("historySuggestionsAlways"), 1177},
            {QStringLiteral("historyDaysOn"), 1173}, {QStringLiteral("historyDays"), 1174}, {QStringLiteral("historySort"), 1179},
            {QStringLiteral("clearSearchHistory"), 1176}, {QStringLiteral("runDaysOn"), 1182}, {QStringLiteral("runDays"), 1183}, {QStringLiteral("clearRunHistory"), 1185},
            {QStringLiteral("homeSearchMode"), 1105}, {QStringLiteral("homeColumnsMode"), 1371}, {QStringLiteral("homeSelectColumns"), 1372},
            {QStringLiteral("homeSort"), 1108}, {QStringLiteral("homeSortOrder"), 1369}, {QStringLiteral("homeView"), 1109}, {QStringLiteral("homeIndex"), 1110},
            {QStringLiteral("homeFileList"), 1112}, {QStringLiteral("homeBrowse"), 1113}, {QStringLiteral("lookPart"), 1534}, {QStringLiteral("lookFamily"), 1142},
            {QStringLiteral("lookSize"), 1143}, {QStringLiteral("lookFgDefault"), 1146}, {QStringLiteral("lookFgCustom"), 1147}, {QStringLiteral("lookBgDefault"), 1149},
            {QStringLiteral("lookBgCustom"), 1150}, {QStringLiteral("lookStyleDefault"), 1152}, {QStringLiteral("lookStyleCustom"), 1153}, {QStringLiteral("lookBold"), 1154},
            {QStringLiteral("lookAccentNone"), 1398}, {QStringLiteral("lookAccentDefault"), 1399}, {QStringLiteral("lookAccentCustom"), 1400},
            {QStringLiteral("contextShow0"), 1096}, {QStringLiteral("contextShow1"), 1097}, {QStringLiteral("contextShow2"), 1098}, {QStringLiteral("contextShow3"), 1659},
            {QStringLiteral("hotkeyNew"), 1164}, {QStringLiteral("hotkeyShow"), 1165}, {QStringLiteral("hotkeyToggle"), 1166}, {QStringLiteral("keyFilter"), 1167},
            {QStringLiteral("shortcutAdd"), 1160}, {QStringLiteral("shortcutEdit"), 1161}, {QStringLiteral("shortcutRemove"), 1162}
        };
        QMap<QString, QWidget *> bound;
        for (QWidget *widget : dialog.findChildren<QWidget *>()) {
            const QString key = widget->property("canonicalTooltipKey").toString();
            if (key.startsWith(QLatin1String("options/"))) bound.insert(key.mid(8), widget);
        }
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            QWidget *widget = bound.value(it.key());
            check(widget && widget->property("canonicalTooltipSourceId").toInt() == it.value() && !widget->toolTip().isEmpty() &&
                      widget->property("tooltipInitialMs").toInt() == 500 && widget->property("tooltipReshowMs").toInt() == 100,
                  qPrintable(QStringLiteral("Options native help binding: ") + it.key()));
        }
        QStringList unsupported = {QStringLiteral("generalQuickLaunch"), QStringLiteral("pluginsRemove"), QStringLiteral("pluginsFind")};
#ifndef Q_OS_WIN
        // Plug-ins run only on Windows, in a host process of their own.
        unsupported << QStringLiteral("pluginsEnable") << QStringLiteral("pluginsEnableOne");
#endif
#ifndef Q_OS_WIN
        // Windows has administrator indexing and an elevated window; elsewhere the service does it.
        unsupported << QStringLiteral("generalAdminIndexing") << QStringLiteral("generalRunAdmin") << QStringLiteral("generalStoreData");
#endif
        for (const QString &key : std::as_const(unsupported)) {
            check(bound.value(key) && !bound.value(key)->isEnabled(), qPrintable(QStringLiteral("unsupported General/Plug-ins control stays disabled: ") + key));
        }
        check(bound.value(QStringLiteral("generalContextMenu")) && !bound.value(QStringLiteral("generalContextMenu"))->toolTip().contains(QStringLiteral("not available yet")),
              "General help recognizes the separately installed KDE folder and Trash integration");
        check(bound.value(QStringLiteral("homeFileList")) && !bound.value(QStringLiteral("homeFileList"))->isEnabled() &&
                  !bound.value(QStringLiteral("homeFileList"))->toolTip().isEmpty(), "disabled Home controls keep their help registration for when they become enabled");
        check(bound.value(QStringLiteral("lookForeground")) && !bound.value(QStringLiteral("lookForeground"))->toolTip().contains(QStringLiteral("Right-click")),
              "color help follows the current Default/Custom controls");
    }
}

void section41(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        int administrators = 0;
        Options original; original.searchDelayMs = 321;
        OptionsDialog dialog(original, socket, nullptr, [&](const QStringList &, QWidget *) { ++administrators; return false; });
        QPushButton *restore = nullptr;
        for (QPushButton *button : dialog.findChildren<QPushButton *>()) if (button->text() == QLatin1String("&Restore Defaults")) restore = button;
#ifdef Q_OS_LINUX
        // Network Drives (17) has settings of its own there.
        const QList<int> readOnly = {10, 14, 15, 16, 18, 19, 20, 21, 22, 23};
#else
        const QList<int> readOnly = {10, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
#endif
        for (int page : readOnly) {
            dialog.showPage(page);
            check(restore && !restore->isEnabled(), "read-only Indexes and unsupported Plug-ins do not advertise an available reset");
        }
        for (int page : {0, 2, 7, 8, 9, 13, 24}) {
            dialog.showPage(page);
            check(restore && restore->isEnabled(), "ordinary preference pages retain Restore Defaults after leaving a read-only page");
            if (restore) restore->click();
            if (page == 2) check(dialog.options().searchDelayMs == Options().searchDelayMs, "page reset safely ignores transient controls destroyed while current settings loaded");
        }
#ifdef Q_OS_LINUX
        for (int page : {25, 26, 27, 28}) {
            dialog.showPage(page);
            QWidget *current = dialog.findChild<QStackedWidget *>()->currentWidget();
            auto *include = current->findChild<QCheckBox *>(QStringLiteral("filesystemInclude"));
            const bool available = include && include->isEnabled();
            check(restore && restore->isEnabled() == available, "Linux filesystem reset availability follows loaded editable settings");
            if (available) {
                include->setChecked(false); restore->click();
                check(include->isChecked() && administrators == 0, "filesystem Restore Defaults stages changes without invoking the administrator");
            }
        }
        OptionsDialog custom(Options(), QStringLiteral("/tmp/custom-reset-test.sock"));
        for (int page : {17, 25, 26, 27, 28}) {
            custom.showPage(page);
            QPushButton *button = nullptr;
            for (QPushButton *candidate : custom.findChildren<QPushButton *>()) if (candidate->text() == QLatin1String("&Restore Defaults")) button = candidate;
            check(button && !button->isEnabled() && IndexPages::filesystemChanges(&custom).isEmpty(), "custom-service filesystem pages cannot stage resets to system settings");
        }
#endif
        dialog.reject();
        check(administrators == 0, "canceling staged defaults never invokes the administrator");
    }
}

void section42(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        OptionsDialog dialog(Options(), socket);
        // On Windows the volume pages (FAT, NTFS, ReFS, network, folders) are working pages of their own (pick a volume
        // to index, rescan) rather than E0's controls shown read-only, so only the other pages carry E0's help there.
        const QMap<QString, QList<int>> expected = {
            {QStringLiteral("root"), {1187, 1188, 1189, 1193, 1539, 1541, 1194, 1195, 1204, 1196, 1197, 1198, 1199, 1200, 1201, 1202, 1203, 1206, 1191}},
#ifndef Q_OS_WIN
            {QStringLiteral("fat"), {1462, 1463, 1464, 1470, 1468, 1469, 1472, 1474, 1475, 1477, 1479, 1480, 1481, 1482}},
            {QStringLiteral("ntfs"), {1236, 1237, 1238, 1235, 1239, 1242, 1245, 1246, 1248, 1249, 1250}},
            {QStringLiteral("refs"), {1256, 1257, 1258, 1255, 1259, 1262, 1265, 1266, 1268, 1269, 1270}},
            {QStringLiteral("network"), {1488, 1489, 1495, 1493, 1494, 1497, 1499, 1500, 1502, 1504, 1506, 1507, 1508, 1505}},
            {QStringLiteral("folders"), {1214, 1441, 1217, 1215, 1216, 1440, 1219, 1221, 1223, 1543, 1224, 1225, 1226}},
#endif
            {QStringLiteral("file-lists"), {1208, 1209, 1211, 1212}},
#ifdef Q_OS_WIN
            // Include only is a field of folders there, not a list with buttons of its own.
            {QStringLiteral("network-indexes"), {1446, 1447, 1454, 1456, 1449}},
#else
            {QStringLiteral("network-indexes"), {1446, 1447, 1454, 1456, 1457, 1458, 1459, 1449}},
#endif
            {QStringLiteral("properties"), {1409, 1410, 1412, 1413, 1415, 1417, 1419, 1421, 1599, 1601, 1423, 1425}},
            {QStringLiteral("exclude"), {1039, 1040, 1038, 1047, 1048, 1049, 1050, 1044, 1046, 1572, 1571}},
        };
        QMap<QString, QWidget *> bindings;
        int disabled = 0;
        for (QWidget *widget : dialog.findChildren<QWidget *>()) {
            const QString key = widget->property("canonicalTooltipKey").toString();
            if (!key.startsWith(QLatin1String("options/indexes/")) || !widget->property("canonicalTooltipSourceId").toInt()) continue;
            check(!bindings.contains(key), "Indexes native help registration keys are unique");
            bindings.insert(key, widget);
            if (!widget->isEnabled()) ++disabled;
        }
        int total = 0;
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) for (int id : it.value()) {
            ++total;
            const QString key = QStringLiteral("options/indexes/%1/%2").arg(it.key()).arg(id);
            QWidget *widget = bindings.value(key);
            check(widget && widget->property("canonicalTooltipSourceId").toInt() == id && !widget->toolTip().isEmpty() &&
                      widget->property("tooltipInitialMs").toInt() == 500 && widget->property("tooltipReshowMs").toInt() == 100 &&
                      widget->toolTipDuration() == 32767,
                  qPrintable(QStringLiteral("Indexes native help binding: ") + key));
        }
#ifdef Q_OS_WIN
        // The volume pages, the database, journal, fast sorts, properties and network indexes are set here, not read-only;
        // what stays off is what waits for a selection (Edit, Remove, Add while every property is listed): 14 on 2026-12-09,
        // 9 on 2026-12-10, as more became settable (Index file size and Index date modified among them).
        constexpr int readOnlyAtLeast = 8;
#else
        // Fewer as more is set here: the fields, fast sorts, journal, properties and file lists (78 on 2026-12-22).
        constexpr int readOnlyAtLeast = 70;
#endif
        if (bindings.size() != total || disabled <= readOnlyAtLeast)
            std::printf("  Indexes bindings: %lld of %d, %d disabled\n", static_cast<long long>(bindings.size()), total, disabled);
        check(bindings.size() == total && disabled > readOnlyAtLeast, "Indexes keeps the complete observed bindings on read-only controls");
        QWidget *rebuild = bindings.value(QStringLiteral("options/indexes/root/1191"));
        QWidget *editor = bindings.value(QStringLiteral("options/indexes/file-lists/1212"));
        check(rebuild && rebuild->isEnabled() && editor && editor->isEnabled(), "working Indexes actions retain enabled native help");
        dialog.showPage(10);
        QWidget *restore = nullptr;
        for (QWidget *widget : dialog.findChildren<QWidget *>())
            if (widget->property("canonicalTooltipKey").toString() == QLatin1String("options/page10/restoreDefaults")) restore = widget;
        check(restore && restore->property("canonicalTooltipSourceId").toInt() == 1190 && !restore->isEnabled(),
              "read-only Indexes Restore Defaults retains its native source ID while disabled");
    }
}

void section43(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const QString sentinel = QStringLiteral("canon-test-sentinel");
        QSettings().setValue(sentinel, QStringLiteral("keep"));
        Options start;
        start.searchDelayMs = 321;
        start.thumbnailSize = 128;
        start.quoteCopiedPaths = true;
        OptionsDialog dialog(start, socket);
        auto button = [](QWidget *owner, const QString &text) -> QPushButton * {
            for (QPushButton *b : owner->findChildren<QPushButton *>()) if (b->text() == text) return b;
            return nullptr;
        };
        QPushButton *apply = button(&dialog, QStringLiteral("&Apply"));
        if (apply && apply->isEnabled()) {
            // What differs between the options the dialog was given and the ones it shows.
            QTemporaryDir where;
            QSettings given(where.filePath(QStringLiteral("given.ini")), QSettings::IniFormat), shown(where.filePath(QStringLiteral("shown.ini")), QSettings::IniFormat);
            start.saveTo(given);
            dialog.options().saveTo(shown);
            for (const QString &key : given.allKeys())
                if (given.value(key) != shown.value(key))
                    std::printf("options differ: %s given %s shown %s\n", qPrintable(key), qPrintable(given.value(key).toString()), qPrintable(shown.value(key).toString()));
        }
        check(apply && !apply->isEnabled() && dialog.options().thumbnailSize == 128, "Options Apply starts disabled and preserves settings not represented by this page");
        dialog.showPage(2);
        button(&dialog, QStringLiteral("&Restore Defaults"))->click();
        check(dialog.options().searchDelayMs == Options().searchDelayMs && dialog.options().quoteCopiedPaths,
              "Restore Defaults changes only the selected page");
        check(apply->isEnabled(), "a page reset marks Options dirty");
        apply->click();
        check(!apply->isEnabled(), "Apply establishes a new clean baseline");
        dialog.showPage(24);
        QWidget *advanced = dialog.findChild<QStackedWidget *>()->currentWidget();
        QTableWidget *table = advanced->findChild<QTableWidget *>();
        int row = -1;
        for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->text() == sentinel) row = i;
        check(row >= 0, "Advanced includes a stored non-default setting");
        if (row >= 0) {
            table->setCurrentCell(row, 0);
            button(advanced, QStringLiteral("R&eset"))->click();
            check(QSettings().value(sentinel).toString() == QStringLiteral("keep"), "Advanced Reset does not write settings immediately");
        }
        dialog.reject();
        check(QSettings().value(sentinel).toString() == QStringLiteral("keep"), "Cancel discards a staged Advanced Reset");
        QSettings().remove(sentinel);
        OptionsDialog catalog(start, socket);
        catalog.showPage(24);
        QWidget *page = catalog.findChild<QStackedWidget *>()->currentWidget();
        page->findChild<QCheckBox *>()->setChecked(false);
        QLineEdit *filter = nullptr;
        for (QLabel *label : page->findChildren<QLabel *>())
            if (label->text() == QLatin1String("&Show settings containing:")) filter = qobject_cast<QLineEdit *>(label->buddy());
        check(filter != nullptr, "Advanced search has a keyboard-focus target");
        if (filter) filter->setText(QStringLiteral("searchDelayMs"));
        QTableWidget *settings = page->findChild<QTableWidget *>();
        check(settings->rowCount() == 1 && settings->item(0, 0)->text() == QLatin1String("options/searchDelayMs"),
              "Advanced filters the complete default settings catalog");
        auto *trueButton = page->findChild<QRadioButton *>();
        QRadioButton *falseButton = nullptr;
        for (QRadioButton *radio : page->findChildren<QRadioButton *>())
            if (radio->text() == QLatin1String("&false")) falseButton = radio;
        check(trueButton && trueButton->text() == QLatin1String("&true") && falseButton && trueButton->isHidden() == false && !trueButton->isVisibleTo(page),
              "Advanced declares native Alt+T/F radio buttons but hides the pair for numeric values");
        if (filter) filter->setText(QStringLiteral("quoteCopiedPaths"));
        if (settings->rowCount() == 1) settings->setCurrentCell(0, 0);
        const QVariant storedQuote = QSettings().value(QStringLiteral("options/quoteCopiedPaths"));
        check(settings->rowCount() == 1 && trueButton && trueButton->isVisibleTo(page) && trueButton->isChecked() && falseButton && !falseButton->isChecked(),
              "selecting a boolean exposes its current true/false value");
        if (falseButton) falseButton->click();
        check(!catalog.options().quoteCopiedPaths && falseButton && falseButton->isChecked() && QSettings().value(QStringLiteral("options/quoteCopiedPaths")) == storedQuote,
              "the false radio stages the boolean without writing settings");
        if (trueButton) trueButton->click();
        check(catalog.options().quoteCopiedPaths && trueButton && trueButton->isChecked(), "the true radio restores the pending value");
        catalog.reject();
        check(QSettings().value(QStringLiteral("options/quoteCopiedPaths")) == storedQuote, "Cancel discards radio edits too");
    }
}

void section44(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        const qint64 date = 134391817590529757LL;
        const QString name = QStringLiteral("quote\"-<script>-日本語.txt"), path = QStringLiteral("/tmp/fixture");
        for (auto format : {ResultsExport::Format::Csv, ResultsExport::Format::Efu, ResultsExport::Format::Html, ResultsExport::Format::Json,
                            ResultsExport::Format::M3u, ResultsExport::Format::M3u8, ResultsExport::Format::Tsv, ResultsExport::Format::Text}) {
            QByteArray bytes;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            ResultsExport::Writer writer(buffer, format, {QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Size"), QStringLiteral("Date Modified")});
            check(writer.row(path + QLatin1Char('/') + name, false, {name, path, quint64(52), date}) && writer.finish(), "every canonical export format streams a row");
            if (format == ResultsExport::Format::Json) {
                const auto value = QJsonDocument::fromJson(bytes).array().first().toObject();
                check(value.value(QStringLiteral("date_modified")).toInteger() == date && value.value(QStringLiteral("size")).toInt() == 52 &&
                          value.value(QStringLiteral("filename")).toString().endsWith(name) && !value.value(QStringLiteral("is_folder")).toBool(),
                      "JSON preserves exact FILETIME integers, filename, size and folder state");
            } else if (format == ResultsExport::Format::Csv) {
                const auto rows = Importer::parseCsv(bytes);
                check(rows.size() == 2 && rows[0][0] == QLatin1String("Name") && rows[1][0] == name && rows[1][2] == QLatin1String("52"),
                      "CSV preserves visible columns, raw sizes, quotes and UTF-8 filenames");
            } else if (format == ResultsExport::Format::Html) check(bytes.contains("&lt;script&gt;") && !bytes.contains("<script>") && bytes.contains("<a href="), "HTML escapes data and provides file links");
            else if (format == ResultsExport::Format::Tsv) check(bytes.startsWith("\"Name\"\t\"Path\""), "TSV uses quoted headings and tabs");
            else if (format == ResultsExport::Format::M3u || format == ResultsExport::Format::M3u8) check(bytes.startsWith("#EXTM3U\r\n") && bytes.contains(name.toUtf8()), "playlists retain UTF-8 filenames and their header");
            else if (format == ResultsExport::Format::Text) check(bytes == (path + QLatin1Char('/') + name + QStringLiteral("\r\n")).toUtf8(), "text exports one full filename per line");
        }
#ifdef Q_OS_WIN
        {
            QByteArray bytes;
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            ResultsExport::Writer writer(buffer, ResultsExport::Format::Efu, {QStringLiteral("Filename"), QStringLiteral("Size")});
            check(writer.row(QStringLiteral("C:/one/two"), true, {QStringLiteral("C:/one/two"), {}}) && writer.row(QStringLiteral("/home/x"), false, {QStringLiteral("/home/x"), quint64(1)}) && writer.finish() &&
                      bytes.contains("\"C:\\one\\two") && !bytes.contains("C:/one") && bytes.contains("/home/x"),
                  "an exported file list has backslashes in the paths of Windows, and leaves those of other systems");
        }
#endif
        ResultsExport::Dialog dialog(nullptr, QStringLiteral("Export"), false);
        bool selectionDisabled = false;
        for (QCheckBox *box : dialog.findChildren<QCheckBox *>()) if (box->text() == QLatin1String("Export selection only")) selectionDisabled = !box->isEnabled();
        check(dialog.nameFilters().size() == 9 && selectionDisabled, "Export exposes all canonical filters and selection prerequisites");
        QTemporaryDir fixture;
        const QString filename = fixture.filePath(QStringLiteral("source.txt"));
        QFile file(filename); if (file.open(QIODevice::WriteOnly)) file.write("12345"); file.close();
        FileListEditor editor;
        editor.addPath(filename); editor.addPath(filename); editor.removeDuplicates();
        check(editor.table()->rowCount() == 1, "the file list editor removes duplicate filenames");
        auto select = [&editor] {
            auto *table = editor.table();
            table->selectionModel()->select(QItemSelection(table->model()->index(0, 0), table->model()->index(0, table->columnCount() - 1)), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            table->setCurrentCell(0, 0, QItemSelectionModel::NoUpdate);
        };
        select(); editor.copyEntries(true);
        check(editor.table()->rowCount() == 0 && QFileInfo::exists(filename), "Cut changes the list without deleting a file");
        editor.pasteEntries();
        check(editor.table()->rowCount() == 1 && editor.text().contains(QStringLiteral("source.txt")), "Paste restores list entries with metadata");
        const QString renamed = fixture.filePath(QStringLiteral("entry-only.txt"));
        editor.table()->item(0, 0)->setText(renamed);
        check(QFileInfo::exists(filename) && !QFileInfo::exists(renamed) && editor.text().contains(renamed), "Rename Entry changes only the reference");
        const auto menus = editor.menuBar()->actions();
        check(menus.size() == 4 && menus[2]->text() == QLatin1String("&Tools") && menus[3]->text() == QLatin1String("&Help"), "the editor has all four canonical menus");
        QString error; select();
        const QString exported = fixture.filePath(QStringLiteral("selected.json"));
        check(editor.exportTo(exported, ResultsExport::Format::Json, true, &error), "selected list entries can be exported to JSON");
        QFile json(exported);
        check(json.open(QIODevice::ReadOnly) && QJsonDocument::fromJson(json.readAll()).array().size() == 1, "selection-only export contains the selected row");
        editor.setText(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes,Custom\r\n\"/tmp/offline.txt\",5,,,0,kept\r\n"));
        check(editor.text().contains(QStringLiteral("Custom")) && editor.text().contains(QStringLiteral("kept")), "extra EFU fields and offline entries survive round trips");
    }
    // The File List Editor as Everything's: Tools > File List Editor opens it with a new list; a changed list is marked
    // and asks before it closes; Import merges, Export writes each format, Update follows the disk, and a drive letter
    // can be changed.
    {
        QTemporaryDir fixture;
        auto write = [](const QString &path, const QByteArray &bytes) { QFile file(path); if (file.open(QIODevice::WriteOnly)) file.write(bytes); };
        auto editors = [] {
            QList<FileListEditor *> out;
            for (QWidget *top : QApplication::topLevelWidgets()) if (auto *e = qobject_cast<FileListEditor *>(top); e && e->isVisible()) out << e;
            return out;
        };
        const QList<FileListEditor *> before = editors();
        QAction *opener = nullptr;
        for (QAction *menu : window.menuBar()->actions())
            if (menu->menu() && QString(menu->text()).remove(QLatin1Char('&')) == QLatin1String("Tools"))
                for (QAction *item : menu->menu()->actions()) if (QString(item->text()).remove(QLatin1Char('&')) == QLatin1String("File List Editor...")) opener = item;
        if (opener) opener->trigger();
        QCoreApplication::processEvents();
        FileListEditor *shown = nullptr;
        for (FileListEditor *e : editors()) if (!before.contains(e)) shown = e;
        if (!shown) shown = window.findChild<FileListEditor *>();
        check(opener && shown && shown->isVisible(), "Tools > File List Editor opens the File List Editor");
        check(shown && shown->table()->rowCount() == 0 && shown->windowTitle().startsWith(QStringLiteral("Untitled")) && !shown->isModified(),
              "and it opens with a new, empty list");
        // Changes are marked with * and asked about before closing: Cancel keeps the editor, Don't Save closes it.
        const QString one = fixture.filePath(QStringLiteral("one.txt"));
        write(one, "1");
        if (shown) shown->addPath(one);
        check(shown && shown->isModified() && shown->windowTitle().contains(QStringLiteral(" *")), "a changed list is marked with * in the title");
        auto answer = [](QMessageBox::StandardButton button) {
            QTimer::singleShot(0, [button] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->button(button)->click();
            });
        };
        if (shown) { answer(QMessageBox::Cancel); shown->close(); }
        check(shown && shown->isVisible(), "closing it asks first, and Cancel keeps it open");
        if (shown) { answer(QMessageBox::Discard); shown->close(); }
        check(shown && !shown->isVisible(), "and Don't Save closes it");
        // Import adds another list's entries to this one.
        FileListEditor merged;
        merged.setText(QStringLiteral("Filename,Size\r\n\"C:\\One\\a.txt\",1\r\n"));
        const bool imported = merged.importText(QByteArrayLiteral("Filename,Size\r\n\"C:\\Two\\b.txt\",2\r\n\"C:\\One\\a.txt\",1\r\n"), false);
        merged.removeDuplicates();
        check(imported && merged.table()->rowCount() == 2 && merged.text().contains(QStringLiteral("C:\\Two\\b.txt")), "Import merges another file list into this one");
        // Export: CSV, EFU, M3U, M3U8, TXT (tab-delimited) and TXT.
        bool exports = true;
        const QList<std::pair<ResultsExport::Format, QString>> formats = {
            {ResultsExport::Format::Csv, QStringLiteral("out.csv")}, {ResultsExport::Format::Efu, QStringLiteral("out.efu")},
            {ResultsExport::Format::M3u, QStringLiteral("out.m3u")}, {ResultsExport::Format::M3u8, QStringLiteral("out.m3u8")},
            {ResultsExport::Format::Tsv, QStringLiteral("out-tab.txt")}, {ResultsExport::Format::Text, QStringLiteral("out.txt")}};
        for (const auto &[format, name] : formats) {
            QString why;
            const QString path = fixture.filePath(name);
            QFile out(path);
            exports &= merged.exportTo(path, format, false, &why) && out.open(QIODevice::ReadOnly) && out.readAll().contains("b.txt");
        }
        check(exports, "Export writes the list as CSV, EFU, M3U, M3U8, tab-delimited TXT and TXT");
        // Update: a new file in a listed folder is added, a changed one is read again, and one that is gone leaves.
        const QString folder = fixture.filePath(QStringLiteral("tree"));
        QDir().mkpath(folder);
        write(folder + QStringLiteral("/stays.txt"), "1");
        write(folder + QStringLiteral("/goes.txt"), "1");
        FileListEditor updated;
        updated.addFolder(folder);
        QFile::remove(folder + QStringLiteral("/goes.txt"));
        write(folder + QStringLiteral("/stays.txt"), "12345");
        write(folder + QStringLiteral("/new.txt"), "1");
        updated.updateList();
        const QString listed = updated.text();
        check(listed.contains(QStringLiteral("new.txt")) && !listed.contains(QStringLiteral("goes.txt")) && listed.contains(QStringLiteral("stays.txt\",5,")),
              "Update adds new files, reads changed ones again and removes those that are gone");
        // Change Drive Letter moves the entries of one drive.
        FileListEditor drives;
        drives.setText(QStringLiteral("Filename\r\n\"D:\\Music\\a.mp3\"\r\n\"E:\\b.txt\"\r\n\"d:\\c.txt\"\r\n"));
        check(drives.changeDriveLetter(QStringLiteral("d"), QStringLiteral("F:")) == 2 && drives.text().contains(QStringLiteral("F:\\Music\\a.mp3")) &&
                  drives.text().contains(QStringLiteral("E:\\b.txt")) && drives.changeDriveLetter(QStringLiteral("DD"), QStringLiteral("E")) == -1,
              "Change Drive Letter moves the entries of one drive to another");
        // Other formats: plain text (a path a line) and CSV open as lists; written-out dates and hex attributes are read.
        write(fixture.filePath(QStringLiteral("plain.txt")), "C:\\One\\a.txt\r\nC:\\One\\b.txt\r\n");
        write(fixture.filePath(QStringLiteral("table.csv")), "Filename,Date Modified,Attributes\r\n\"C:\\One\\\",2026-09-23T21:31:00,0x10\r\n");
        FileListEditor plain, table;
        check(plain.open(fixture.filePath(QStringLiteral("plain.txt"))) && plain.table()->rowCount() == 2 &&
                  table.open(fixture.filePath(QStringLiteral("table.csv"))) && table.table()->rowCount() == 1 && table.text().contains(QStringLiteral(",16")) &&
                  !table.text().contains(QStringLiteral("2026-09-23")),
              "a plain text list and a CSV open as file lists, with ISO 8601 dates and hex attributes read");
        // What Save writes opens in Excel as Everything's does: UTF-8 text, a header row, commas between columns.
        FileListEditor excel;
        excel.setText(QStringLiteral("Filename,Size\r\n\"C:\\Données\\été.txt\",3\r\n"));
        const QString saved = fixture.filePath(QStringLiteral("excel.efu"));
        QFile savedFile(saved);
        check(excel.save(saved) && savedFile.open(QIODevice::ReadOnly) && savedFile.readAll().startsWith(QStringLiteral("Filename,Size,Date Modified,Date Created,Attributes\r\n\"C:\\Données\\été.txt\",3,").toUtf8()),
              "a saved list is UTF-8 CSV with a header row, as Excel opens it");
    }
}

void section45(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        QTemporaryDir fixture;
        const QString first = fixture.filePath(QStringLiteral("alpha.txt")), second = fixture.filePath(QStringLiteral("beta.txt"));
        for (const QString &path : {first, second}) { QFile file(path); if (file.open(QIODevice::WriteOnly)) file.write("abc"); }
        FileListEditor editor; editor.addPath(first); editor.addPath(second);
        const QString list = fixture.filePath(QStringLiteral("source.efu"));
        check(editor.save(list), "the selection export fixture is saved");
        const Options before = window.options();
        const QString queryBefore = window.query(), listBefore = window.fileListPath();
        const int filterBefore = window.filterBox()->currentIndex();
        Options options = before; options.hideResultsWhenEmpty = false; options.columns = {ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Modified};
        // The search left by the check before (`date-modified: me`) runs again with these changes and fails; it must be
        // answered before the file list is opened, or that answer is taken for the file list's (on a whole drive it comes late).
        settle([&] { window.applyOptions(options); window.filterBox()->setCurrentIndex(0); window.setQuery(QString()); window.runSearch(); });
        QString listError;
        bool listOk = true, listFinished = false;
        const auto noted = QObject::connect(model, &ResultModel::searchFinished, [&](bool ok, const QString &why, qint64) {
            listFinished = true;
            listOk = ok;
            listError = why;
        });
        settle([&] { window.openFileList(list); });
        QObject::disconnect(noted);
        if (model->rowCount() != 2)
            std::printf("file list: finished %d, ok %d, error \"%s\", rows %d, list \"%s\", search \"%s\", status \"%s\", before \"%s\"\n",
                        int(listFinished), int(listOk), qPrintable(listError), model->rowCount(), qPrintable(window.fileListPath()),
                        qPrintable(window.searchQuery()), qPrintable(window.statusText()), qPrintable(queryBefore));
        check(model->rowCount() == 2 && model->waitForRow(1), "the export window searches only the two file-list entries");
        Options metadata = options; metadata.showPreview = false; metadata.detailedTooltipProperties = {QStringLiteral("width")};
        settle([&] { window.applyOptions(metadata); window.runSearch(); });
        check(model->wantProps(), "a hidden metadata property shown by tooltips makes the model ask the service for properties");
        metadata.resultTooltips = false;
        settle([&] { window.applyOptions(metadata); window.runSearch(); });
        check(!model->wantProps(), "disabling result tips avoids hidden tooltip-only metadata requests");
        settle([&] { window.applyOptions(options); window.runSearch(); });
        window.selectOnly(0);
        bool currentNumber = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = window.findChild<GoToDialog *>();
            if (!dialog) return;
            currentNumber = dialog->numberBox()->text() == QStringLiteral("1");
            dialog->numberBox()->setText(QStringLiteral("+1")); dialog->accept();
        });
        window.goToDialog();
        check(currentNumber && window.view()->currentIndex().row() == 1 && window.selectedCount() == 1, "Go To evaluates a relative expression through the real main-window dialog route");
        const QString thumbnailTip = model->detailedToolTip(0, {ResultModel::Size, ResultModel::Name, ResultModel::Path});
        const QString shownFixture = ResultModel::displayPath(fixture.path());  // the folder as the Path column shows it
        check((thumbnailTip == QStringLiteral("alpha.txt\nSize: 3 bytes\nPath: ") + shownFixture || thumbnailTip == QStringLiteral("beta.txt\nSize: 3 bytes\nPath: ") + shownFixture) && model->detailedToolTip(-1, {ResultModel::Name}).isEmpty(),
              "thumbnail details start with the filename, follow shown column order, use exact bytes, and omit missing rows");
        const QString extendedTip = model->detailedToolTip(0, ResultModel::tooltipColumns({ResultModel::Name, ResultModel::Path}, {QStringLiteral("extension"), QStringLiteral("size"), QStringLiteral("path")}));
        check(extendedTip.endsWith(QStringLiteral("\nExtension: txt\nSize: 3 bytes")) && extendedTip.count(QStringLiteral("Path:")) == 1, "hidden extra properties follow the shown columns and preserve precise sizes without duplicate fields");
        auto named = [](QMenu *menu, const QString &name) -> QAction * {
            for (QAction *action : menu->actions()) if (QString(action->text()).remove(QLatin1Char('&')) == name) return action;
            return nullptr;
        };
        QMenu *fileMenu = window.menuBar()->actions()[0]->menu();
        QMenu *editMenu = window.menuBar()->actions()[1]->menu();
        window.view()->clearSelection(); fileMenu->aboutToShow(); editMenu->aboutToShow();
        check(!named(fileMenu, QStringLiteral("Open"))->isVisible() && !named(editMenu, QStringLiteral("Copy"))->isEnabled() && !named(editMenu, QStringLiteral("Paste"))->isEnabled(),
              "no selection hides the File result block and disables selection-dependent Edit routes");
        window.selectOnly(1); fileMenu->aboutToShow(); editMenu->aboutToShow();
        check(named(fileMenu, QStringLiteral("Open"))->isVisible() && named(editMenu, QStringLiteral("Copy"))->isEnabled() &&
                  window.commands().size() > 350 && named(editMenu, QStringLiteral("Advanced"))->menu()->actions().first()->isEnabled(),
              "selecting a result restores the File block, Edit actions and stable command registry");
        QApplication::clipboard()->setText(QStringLiteral("plain text")); editMenu->aboutToShow();
        check(!named(editMenu, QStringLiteral("Paste"))->isEnabled(), "Paste rejects a plain-text clipboard");
        auto *urls = new QMimeData; urls->setUrls({QUrl::fromLocalFile(first)}); QApplication::clipboard()->setMimeData(urls); editMenu->aboutToShow();
        check(named(editMenu, QStringLiteral("Paste"))->isEnabled(), "Paste accepts local files with a writable selected destination");
        const QString tip = named(fileMenu, QStringLiteral("Open"))->statusTip();
        QStatusTipEvent statusTip(tip); QApplication::sendEvent(&window, &statusTip);
        check(!tip.isEmpty() && window.statusBar()->currentMessage() == tip, "a menu description temporarily occupies the status bar");
        QStatusTipEvent clearTip{QString()}; QApplication::sendEvent(&window, &clearTip);
        check(window.statusBar()->currentMessage().isEmpty(), "leaving the menu restores the normal status display");
        const Options beforeHover = window.options();
        Options hover = beforeHover; hover.singleClickOpen = 1; hover.fullRowSelect = false; window.applyOptions(hover);
        window.view()->clearSelection();
        const QPoint hoverAt = window.view()->visualRect(model->index(0, ResultModel::Name)).center();
        window.view()->viewport()->setAttribute(Qt::WA_UnderMouse, true);
        QMouseEvent hoverEvent(QEvent::MouseMove, QPointF(hoverAt), window.view()->viewport()->mapToGlobal(QPointF(hoverAt)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(window.view()->viewport(), &hoverEvent);
        QEventLoop hoverWait; QTimer::singleShot(QApplication::doubleClickInterval() + 150, &hoverWait, &QEventLoop::quit); hoverWait.exec();
        check(window.view()->selectionModel()->selectedRows().size() == 1 && window.view()->selectionModel()->selectedRows().first().row() == 0,
              "single-click mode selects a hovered result after the dwell interval without executing it");
        window.view()->viewport()->setAttribute(Qt::WA_UnderMouse, false); window.applyOptions(beforeHover); window.selectOnly(1);
        const QString selected = model->waitForRow(1) ? QString::fromUtf8(model->waitForRow(1)->name()) : QString();
        QString error;
        const QString csv = fixture.filePath(QStringLiteral("selected.csv"));
        const bool saved = window.exportResults(csv, &error, ResultsExport::Format::Csv, true);
        QFile file(csv);
        const auto rows = saved && file.open(QIODevice::ReadOnly) ? Importer::parseCsv(file.readAll()) : QList<QStringList>();
        if (!saved || rows.size() != 2 || rows[1].value(0) != selected) {
            std::printf("  selection csv: saved %d (%s), selected '%s', %d rows\n", saved, qPrintable(error), qPrintable(selected), int(rows.size()));
            for (const QStringList &row : rows) std::printf("    %s\n", qPrintable(row.join(QLatin1Char('|'))));
        }
        check(saved && rows.size() == 2 && rows.first() == QStringList({QStringLiteral("Name"), QStringLiteral("Path"), QStringLiteral("Size"), QStringLiteral("Date Modified")}) && rows[1][0] == selected,
              "main-window selection-only CSV exports the chosen entry with visible columns from the correct index");
        // A file made after the list was shown moves the index on (on a whole drive something always does): the
        // selection is still exported, found by path.
        {
            QFile movedOn(fixture.filePath(QStringLiteral("moved-on.txt")));
            if (movedOn.open(QIODevice::WriteOnly)) movedOn.write("x");
            movedOn.close();
            bool moved = false;
            for (int tries = 0; tries < 300 && !moved; ++tries) {
                ev::Client probe(socket);
                ev::Results probePage;
                QString probeError;
                moved = probe.search(QStringLiteral("moved-on.txt"), ev::Fresh, 0, 0, 0, 1, &probePage, &probeError) && probePage.version != model->version();
                if (!moved) { QEventLoop pause; QTimer::singleShot(100, &pause, &QEventLoop::quit); pause.exec(); }
            }
            QString laterError;
            const QString later = fixture.filePath(QStringLiteral("selected-later.csv"));
            const bool laterSaved = window.exportResults(later, &laterError, ResultsExport::Format::Csv, true);
            QFile laterFile(later);
            const auto laterRows = laterSaved && laterFile.open(QIODevice::ReadOnly) ? Importer::parseCsv(laterFile.readAll()) : QList<QStringList>();
            if (!laterSaved || laterRows.size() != 2) std::printf("  selection csv after a change: moved %d, saved %d (%s), %d rows\n", moved, laterSaved, qPrintable(laterError), int(laterRows.size()));
            check(moved && laterSaved && laterRows.size() == 2 && laterRows[1].value(0) == selected, "Export Selected still exports the chosen entry after the index changed");
        }
        settle([&] { window.openFileList(listBefore); });
        window.applyOptions(before); window.filterBox()->setCurrentIndex(filterBefore); settle([&] { window.setQuery(queryBefore); window.runSearch(); });
    }
}

void section46(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        saveBookmarks({});
        Bookmark start;
        start.name = QStringLiteral("Big pictures");
        start.folder = QStringLiteral("Work");
        start.state.query = QStringLiteral("ext:png size:>1mb");
        start.modes = {1, -1, 0, -1, -1, 1, -1, -1, -1};
        start.filterName = QStringLiteral("Image");
        start.columns = {ResultModel::Name, ResultModel::Size};
        start.sortColumn = ResultModel::Size;
        start.sortOrder = Qt::DescendingOrder;
        start.view = 128;
        start.macro = QStringLiteral("bigpics");
        start.key = QStringLiteral("Ctrl+Alt+9");
        start.icon = QStringLiteral("folder");
        BookmarkEditor editor(start, QStringList({QStringLiteral("Everything"), QStringLiteral("Image")}), {ResultModel::Name}, nullptr);
        int tips = 0, buddies = 0;
        for (QWidget *widget : editor.findChildren<QWidget *>()) tips += widget->property("canonicalTooltipSourceId").toInt() > 0;
        for (QLabel *label : editor.findChildren<QLabel *>()) if (label->text().contains(QLatin1Char('&')) && label->buddy()) ++buddies;
        check(tips >= 24 && buddies >= 15, "Bookmark help and canonical access letters reach the supported fields");
        const Bookmark back = editor.bookmark();
        check(back.name == start.name && back.folder == start.folder && back.modes == start.modes && back.filterName == start.filterName && back.columns == start.columns &&
                  back.sortColumn == start.sortColumn && back.sortOrder == start.sortOrder && back.view == 128 && back.macro == start.macro && back.key == start.key &&
                  back.icon == start.icon && back.state.query == start.state.query && editor.okEnabled(),
              "the New Bookmark dialog gives back what it was given");
        editor.setNameText(QString());
        check(!editor.okEnabled(), "and needs a name");
        // A new one: named after the search, the rest as it is when it is opened.
        window.setQuery(QStringLiteral("C:\\Some  folder\\ ext:png"));
        const Bookmark fresh = window.currentBookmark();
        window.setQuery(QString());
        check(fresh.name == QStringLiteral("C: Some folder ext:png") && fresh.folder.isEmpty() && fresh.state.query == QStringLiteral("C:\\Some  folder\\ ext:png") &&
                  fresh.filterName.isEmpty() && fresh.columns.isEmpty() && fresh.view == -1 && window.currentBookmark().name == QStringLiteral("New Bookmark"),
              "a new bookmark has the name of the search and leaves filter, columns and view alone");
        // Find Bookmark and Find Filter: a table with the search, the macro and the key; the box is typed in, the arrows choose.
        {
            Bookmark other;
            other.name = QStringLiteral("Second");
            other.state.query = QStringLiteral("ext:second");
            Bookmark deep;
            deep.name = QStringLiteral("Deep");
            deep.folder = QStringLiteral("Outer/Inner");
            deep.state.query = QStringLiteral("ext:deep");
            QStringList inFolder;
            saveBookmarks({start, other, deep});
            QStringList first;
            int shownAll = 0, shownOne = 0;
            bool gone = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                auto *table = dialog ? dialog->findChild<QTreeWidget *>(QStringLiteral("namedSearches")) : nullptr;
                auto *tree = dialog ? dialog->findChild<QTreeWidget *>(QStringLiteral("namedFolders")) : nullptr;
                auto *box = dialog ? dialog->findChild<QLineEdit *>() : nullptr;
                if (!table || !box || !tree) { if (dialog) dialog->reject(); return; }
                shownAll = table->topLevelItemCount();
                // The folders, each in the one it is in: one shows what is in it, at any depth.
                QTreeWidgetItem *top = tree->topLevelItem(0), *outer = nullptr;
                for (int i = 0; i < top->childCount(); ++i) if (top->child(i)->text(0) == QStringLiteral("Outer")) outer = top->child(i);
                if (outer) tree->setCurrentItem(outer);
                for (int i = 0; outer && i < table->topLevelItemCount(); ++i) inFolder << table->topLevelItem(i)->text(0);
                if (outer && outer->childCount() == 1) inFolder << outer->child(0)->text(0);
                tree->setCurrentItem(top);
                box->setText(QStringLiteral("BIGPICS"));
                shownOne = table->topLevelItemCount();
                for (int c = 0; table->topLevelItem(0) && c < table->columnCount(); ++c) first << table->headerItem()->text(c) + QLatin1Char('=') + table->topLevelItem(0)->text(c);
                box->clear();
                QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier), enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QCoreApplication::sendEvent(box, &down);
                QCoreApplication::sendEvent(box, &enter);
                gone = !dialog->isVisible();
                if (!gone) dialog->reject();
            });
            window.findBookmark();
            const QString expected = QStringLiteral("Name=%1|Search=%2|Macro=bigpics|Key=%3").arg(start.folder.isEmpty() ? start.name : start.folder + QLatin1Char('/') + start.name, start.state.query, start.key);
            if (first.join(QLatin1Char('|')) != expected || shownAll != 3 || shownOne != 1 || window.query() != QStringLiteral("ext:second"))
                std::printf("  find: %d, %d, \"%s\", then \"%s\"\n", shownAll, shownOne, qPrintable(first.join(QLatin1Char('|'))), qPrintable(window.query()));
            check(shownAll == 3 && shownOne == 1 && gone && first.join(QLatin1Char('|')) == expected && window.query() == QStringLiteral("ext:second"),
                  "Find Bookmark lists name, search, macro and key, is narrowed by any of the first three, and Down and Enter open one");
            check(inFolder == QStringList({QStringLiteral("Outer/Inner/Deep"), QStringLiteral("Inner")}), "a folder beside the bookmarks shows what is in it, at any depth");
            saveBookmarks({start});
            window.setQuery(QString());
        }
        // A search that is wrong: one line that says why, and the title still has the search.
        window.setQuery(QStringLiteral("regex:("));
        settle([&] { window.runSearch(); });
        const QString said = window.statusText();
        if (!said.contains(QStringLiteral("unclosed group")) || !window.titleText().startsWith(QStringLiteral("regex:("))) std::printf("  wrong search: \"%s\", title \"%s\"\n", qPrintable(said), qPrintable(window.titleText()));
        check(said.contains(QStringLiteral("unclosed group")) && !said.contains(QLatin1Char('\n')) && window.titleText().startsWith(QStringLiteral("regex:(")),
              "a wrong search says why in one line, and the title keeps it");
        // Opening: what it saves is put in the window, what it does not is left.
        window.setQuery(QStringLiteral("something else"));
        saveBookmarks({start});
        window.matchCaseAction()->setChecked(false);
        window.wholeWordAction()->setChecked(true);
        settle([&] { window.openBookmark(start); });
        check(window.query() == QStringLiteral("ext:png size:>1mb") && window.matchCaseAction()->isChecked() && window.wholeWordAction()->isChecked() && !window.matchPathAction()->isChecked() &&
                  (window.matchOptions() & 2) && window.filterBox()->currentText() == QStringLiteral("Image") && window.viewMode() == 2 &&
                  window.view()->horizontalHeader()->sortIndicatorSection() == ResultModel::Size && window.shownColumns() == QList<int>({ResultModel::Name, ResultModel::Size}),
              "opening a bookmark puts its settings in the window and leaves the others as they were");
        Bookmark bare;
        bare.name = QStringLiteral("Only text");
        bare.state.query = QStringLiteral("ext:toml");
        settle([&] { window.openBookmark(bare); });
        check(window.query() == QStringLiteral("ext:toml") && window.matchCaseAction()->isChecked() && window.filterBox()->currentText() == QStringLiteral("Image") && window.viewMode() == 2,
              "a bookmark with everything on (No change) only replaces the search");
        Bookmark empty;
        empty.name = QStringLiteral("Keeps search");
        empty.modes = {-1, -1, -1, -1, -1, -1, -1, -1, 0};
        window.setQuery(QStringLiteral("typed"));
        settle([&] { window.openBookmark(empty); });
        check(window.query() == QStringLiteral("typed"), "and one with no search leaves the search alone");
        // Macros and the old way of saving.
        saveBookmarks({start});
        check(window.expandMacros(QStringLiteral("bigpics:")) == QStringLiteral("<ext:png size:>1mb>") && window.expandMacros(QStringLiteral("x BIGPICS:|y")) == QStringLiteral("x <ext:png size:>1mb>|y") &&
                  window.expandMacros(QStringLiteral("xbigpics:")) == QStringLiteral("xbigpics:") && window.expandMacros(QStringLiteral("plain text")) == QStringLiteral("plain text"),
              "a bookmark's macro stands for its search where it is typed, and only as a whole word");
        {
            QSettings raw;
            raw.remove(QStringLiteral("bookmarks"));
            raw.beginWriteArray(QStringLiteral("bookmarks"), 1);
            raw.setArrayIndex(0);
            raw.setValue(QStringLiteral("name"), QStringLiteral("old"));
            raw.setValue(QStringLiteral("query"), QStringLiteral("ext:rs"));
            raw.setValue(QStringLiteral("matchCase"), true);
            raw.setValue(QStringLiteral("matchOptions"), 2);
            raw.setValue(QStringLiteral("sortColumn"), ResultModel::Size);
            raw.endArray();
        }
        const QList<Bookmark> old = loadBookmarks();
        check(old.size() == 1 && old[0].legacy && old[0].modes[0] == 1 && old[0].modes[1] == 0 && old[0].modes[5] == 1 && old[0].sortColumn == ResultModel::Size, "a bookmark saved before the choices reads as saving everything");
        saveBookmarks(old);
        check(loadBookmarks()[0].legacy == false && loadBookmarks()[0].modes == old[0].modes, "and is saved in the new form");
        saveBookmarks({});
        Bookmark allOff;
        allOff.name = QStringLiteral("Everything off");
        allOff.modes = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        settle([&] { window.openBookmark(allOff); });
        check(!window.matchCaseAction()->isChecked() && !window.wholeWordAction()->isChecked() && window.matchOptions() == 0, "a bookmark can switch every option off");
        window.applyOptions(Options());
        window.showColumns(Options().columns);
        window.filterBox()->setCurrentIndex(0);
        settle([&] { window.sortBy(ResultModel::Name); });
        window.setQuery(QString());
    }
}

void section47(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        QTemporaryDir area;
        auto write = [&](const char *name, const QByteArray &bytes) {
            QFile f(area.filePath(QString::fromLatin1(name)));
            if (!f.open(QIODevice::WriteOnly)) return;
            f.write(bytes);
        };
        write("Filters.csv", "\xEF\xBB\xBFName,Case,Whole Word,Path,Diacritics,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Columns,Sort,Descending,View,Macro,Key\r\n"
                             "\"EVERYTHING\",0,0,0,0,0,0,0,0,0,\"\",\"\",\"\",0,,,\r\n"
                             "\"AUDIO\",0,0,0,0,0,0,0,0,0,\"ext:mp3;flac\",\"\",\"\",0,,\"audio\",833\r\n"
                             "\"My, \"\"odd\"\" filter\",1,0,0,0,1,0,0,0,0,\"ext:xyz size:>1mb\",\"\",\"\",0,,,\r\n");
        write("Search History.csv", "Search,Search Count,Last Search Date\r\n\"older\",1,100\r\n\"E:\\Music\\One, Two\\\",2,300\r\n\"path:\"\"D:\\a b\\\"\" foo\",1,200\r\n");
        write("Bookmarks.csv", "Name,Type,Folder,Case,Whole Word,Path,Diacritic,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Filter,Columns,Sort,Descending,View,Index,File List,Host,Link Type,Macro,Key,Icon\r\n"
                               "\"C:\\Work\\some project\\ \",0,\"\",,,,,,,,,,\"C:\\Work\\some project\\ \",,\"\",\"\",0,,,,,0,,,\"\"\r\n"
                               "\"Bookmarks.csv\",0,\"Work/Notes\",1,1,1,1,1,1,1,1,1,\"Bookmarks.csv\",\"AUDIO\",\"Name;Size;Path;Date Modified\",\"Size\",1,48,0,,,0,,,\"%SystemRoot%\\System32\\SHELL32.dll,4\"\r\n"
                               "\"A folder\",1,\"\",,,,,,,,,,\"\",,\"\",\"\",0,,,,,0,,,\"\"\r\n");
        write("Run History.csv", "Filename,Run Count,Last Run Date\r\n\"E:\\Old Songs\\x.txt\",3,134391413068081400\r\n\"C:\\Users\\a\\b.exe\",1,134391407473720184\r\n");
        write("Session.json", "[{\"window_wide\":1200,\"window_high\":800,\"tab_cursel\":1,\"tabs\":[{\"is_closed\":0,\"search\":\"E:\\\\x\",\"match_case\":1,\"match_prefix\":1,\"filter\":\"AUDIO\",\"sort\":\"Size\",\"sort_ascending\":0},"
                            "{\"is_closed\":0,\"search\":\"hello\",\"filter\":\"EVERYTHING\",\"sort\":\"Name\",\"sort_ascending\":1},{\"is_closed\":1,\"search\":\"gone\"}]}]");
        write("Everything.ini", "; settings\r\n[Everything]\r\nwindow_wide=1300\r\nwindow_high=900\r\nrun_in_background=1\r\nshow_mouseover=1\r\nalternate_row_color=0\r\nstatusbar_format=$o things\r\n"
                                "tooltips=0\r\nlistview_tooltips=0\r\nshow_detailed_listview_tooltips=0\r\ntooltip_delay_time_initial=123\r\ntooltip_delay_time_reshow=25\r\ntooltip_delay_time_autopop=456\r\nlistview_tooltip_delay_time_initial=234\r\nlistview_detailed_tooltip_delay_time_initial=345\r\nsize_format=1\r\nfile_new_window_keys=335\r\nfile_delete_keys=8238\r\nfile_close_tab_keys=343\r\nedit_copy_keys=8515,8493\r\nresult_list_item_up_keys=4134,8230\r\nresult_list_focus_page_down_extend_keys=5410,9506,8267\r\nresult_list_toggle_focus_selection_keys=8480\r\n");
        // The small pieces.
        check(Importer::keyText(833) == QStringLiteral("Ctrl+Alt+A") && Importer::keyText(8238) == QStringLiteral("Del") && Importer::keyText(4360) == QStringLiteral("Ctrl+Backspace") &&
                  Importer::keyText(334) == QStringLiteral("Ctrl+N") && Importer::keyText(0x7FF).isEmpty() && Importer::keyText(1364) == QStringLiteral("Ctrl+Shift+T"),
              "Everything's key codes become keys");
        const auto csv = Importer::parseCsv("\xEF\xBB\xBF" "a,\"b,c\",\"d\"\"e\"\r\n\"x\ny\",,z\n");
        check(csv.size() == 2 && csv[0] == QStringList({QStringLiteral("a"), QStringLiteral("b,c"), QStringLiteral("d\"e")}) && csv[1].size() == 3 && csv[1][0] == QStringLiteral("x\ny"),
              "CSV with quotes, commas and line breaks inside fields");
        Importer::PathMap map;
        check(map.convert(QStringLiteral("E:\\Music\\One, Two\\x.mp3")) == QStringLiteral("/mnt/e/Music/One, Two/x.mp3") && map.convert(QStringLiteral("\\\\srv\\share\\f")) == QStringLiteral("/mnt/srv/share/f") &&
                  map.convert(QStringLiteral("a\\b")) == QStringLiteral("a/b"),
              "a Windows path becomes a path here");
        const auto mapped = Importer::PathMap::parse(QStringLiteral("E:=/mnt/music; c:=/home/me/"));
        check(mapped.convert(QStringLiteral("E:\\a")) == QStringLiteral("/mnt/music/a") && mapped.convert(QStringLiteral("C:\\x")) == QStringLiteral("/home/me/x") && mapped.convert(QStringLiteral("D:\\q")) == QStringLiteral("/mnt/d/q") &&
                  Importer::PathMap::parse(mapped.toText()).drives == mapped.drives,
              "drives go where they are mapped");
        check(map.convertText(QStringLiteral("path:\"D:\\a b\\\" foo E:\\x\\y|z")) == QStringLiteral("path:\"/mnt/d/a b/\" foo /mnt/e/x/y|z") && map.convertText(QStringLiteral("plain C notes: text")) == QStringLiteral("plain C notes: text"),
              "paths inside a search are converted, quoted or not, and plain text is left alone");
        // The plan.
        Options base;
        const auto commands = window.commands();
        const Importer::Plan plan = Importer::plan({area.path()}, mapped, base, commands);
        check(plan.filtersRead && plan.filters.size() == 3 && plan.filters[0].name == QStringLiteral("Everything") && plan.filters[1].name == QStringLiteral("Audio") && plan.filters[1].key == QStringLiteral("Ctrl+Alt+A") &&
                  plan.filters[2].name == QStringLiteral("My, \"odd\" filter") && plan.filters[2].matchCase == 1 && plan.filters[2].options[1] == 1 && plan.filters[2].options[0] == -1 && plan.filters[0].matchCase == -1,
              "filters are read with their keys and forced options, and Everything's capitals become words");
        check(plan.bookmarks.size() == 3 && plan.bookmarks[2].kind == 1 && plan.bookmarks[0].name == QStringLiteral("/home/me/Work/some project/") && plan.bookmarks[0].state.query == plan.bookmarks[0].name &&
                  plan.bookmarks[0].modes == std::array<int, 9>({-1, -1, -1, -1, -1, -1, -1, -1, -1}) && plan.bookmarks[0].filterName.isEmpty() && plan.bookmarks[0].sortColumn == -1 &&
                  plan.bookmarks[1].name == QStringLiteral("Bookmarks.csv") && plan.bookmarks[1].modes == std::array<int, 9>({1, 1, 1, 1, 1, 1, 1, 1, 1}) && plan.bookmarks[1].folder == QStringLiteral("Work/Notes") &&
                  plan.bookmarks[1].sortColumn == ResultModel::Size && plan.bookmarks[1].sortOrder == Qt::DescendingOrder && plan.bookmarks[1].filterName == QStringLiteral("Audio") &&
                  plan.bookmarks[1].columns == QList<int>({ResultModel::Name, ResultModel::Size, ResultModel::Path, ResultModel::Modified}) && plan.bookmarks[1].icon.isEmpty(),
              "bookmarks retain saved options and native folder records");
        check(plan.history == QStringList({QStringLiteral("/mnt/music/Music/One, Two/"), QStringLiteral("path:\"/mnt/d/a b/\" foo"), QStringLiteral("older")}), "search history is newest first with its paths converted");
        check(plan.runs.size() == 2 && plan.runs[0].path == QStringLiteral("/mnt/music/Old Songs/x.txt") && plan.runs[0].count == 3 && plan.runs[1].path == QStringLiteral("/home/me/Users/a/b.exe"), "run history is read with converted paths");
        check(plan.tabs.size() == 2 && plan.tabs[0].query == QStringLiteral("/mnt/music/x") && plan.tabs[0].matchCase && (plan.tabs[0].matchOptions & 2) &&
                  plan.tabs[0].sortColumn == ResultModel::Size && plan.tabs[0].sortOrder == Qt::DescendingOrder && plan.tabFilters[0] == QStringLiteral("AUDIO") && plan.currentTab == 1,
              "the tabs of the last session are read, without the closed one");
        check(!plan.options.optionsTooltips && !plan.options.resultTooltips && !plan.options.detailedResultTooltips && plan.options.tooltipInitialMs == 123 && plan.options.tooltipReshowMs == 25 && plan.options.tooltipDurationMs == 456 && plan.options.resultTooltipInitialMs == 234 && plan.options.detailedTooltipInitialMs == 345,
              "native INI tooltip switches and all five delays import into typed settings");
        check(plan.options.runInBackground && plan.options.rowMouseover && !plan.options.alternateRows && plan.options.statusFormat == QStringLiteral("$o things") && plan.options.sizeFormat == Options::SizeBytes && plan.windowSize == QSize(1300, 900),
              "settings of the INI are put over ours");
        check(plan.options.shortcuts.value(QStringLiteral("File/New Window")) == QStringLiteral("Ctrl+O") && !plan.options.shortcuts.contains(QStringLiteral("File/Delete")) &&
                  plan.options.shortcuts.value(QStringLiteral("File/Close Tab")).split(QLatin1Char(';')).contains(QStringLiteral("Ctrl+W")) && !plan.options.shortcuts.contains(QStringLiteral("Edit/Copy")),
              "keys that differ are imported (a key that is already the same is not)");
        check(!plan.options.shortcuts.contains(QStringLiteral("Result List/Item Up")) && !plan.options.shortcuts.contains(QStringLiteral("Result List/Toggle Focus Selection")) &&
                  plan.options.shortcuts.value(QStringLiteral("Result List/Focus Page Down Extend")) == Importer::keyText(8267, true) && plan.keysChanged == 3,
              "the keys the list answers by itself do not become shortcuts; another key for the same command does");
        // Applying it.
        ImportDialog importDialog(base, commands);
        importDialog.addPath(area.path());
        check(importDialog.plan().filters.size() == 3 && importDialog.wantFilters() && importDialog.wantRuns() && importDialog.wantTabs(), "the import dialog reads a folder and offers what it found");
        const int tabsBefore = window.tabCount();
        const QStringList historyBefore = window.history();
        const QString report = window.applyImport(plan, true, true, true, true, true, true, true);
        const Options now = window.options();
        bool merged = false;
        for (const Filter &f : now.filters) merged |= f.name == QStringLiteral("Audio") && f.key == QStringLiteral("Ctrl+Alt+A");
        check(now.filters.size() == defaultFilters().size() + 2 || now.filters.size() >= 3, "imported filters are merged by name");
        check(merged && now.runInBackground && now.shortcuts.contains(QStringLiteral("File/Close Tab")), "and the settings and keys are in the options");
        check(window.history().size() == historyBefore.size() + 3 && window.history().contains(QStringLiteral("older")) && window.tabCount() == tabsBefore + 2 && window.currentTab() == tabsBefore + 1,
              "history is added and tabs are opened");
        check(report.contains(QStringLiteral("2 files in the run history")) && report.startsWith(QStringLiteral("Imported:")), "the run history was accepted by the service");
        {
            QList<Bookmark> saved;
            for (const Bookmark &b : loadBookmarks())
                if (b.name == QStringLiteral("Bookmarks.csv") || b.name == QStringLiteral("/home/me/Work/some project/") || b.name == QStringLiteral("A folder")) saved.append(b);
            int audio = -1;
            for (int i = 0; i < now.filters.size(); ++i)
                if (now.filters[i].name == QStringLiteral("Audio")) audio = i;
            (void)audio;
            check(saved.size() == 3 && saved[2].kind == 1 && report.contains(QStringLiteral("3 bookmarks")) && audio >= 0 && saved[1].filterName == QStringLiteral("Audio") && saved[1].folder == QStringLiteral("Work/Notes"),
                  "bookmarks are saved with the filter they name found in our list");
        }
        while (window.tabCount() > tabsBefore) window.closeTab(window.tabCount() - 1);
        window.applyOptions(Options());
        Options().save();
        saveBookmarks({});
        window.setQuery(QString());
    }
}

void section48(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        Options look;
        look.colorScheme = Options::SchemeLight;
        auto set = [&](const QString &theme, const char *part, const char *state, const char *prop, const QString &value) {
            look.look.insert(Look::key(theme, QString::fromLatin1(part), QString::fromLatin1(state), QString::fromLatin1(prop)), value);
        };
        set(QStringLiteral("light"), "list", "normal", "bg", QStringLiteral("#102030"));
        set(QStringLiteral("light"), "list", "normal", "fg", QStringLiteral("#eeeeee"));
        set(QStringLiteral("light"), "list", "selected", "bg", QStringLiteral("#aa0000"));
        set(QStringLiteral("light"), "list", "inactive", "bg", QStringLiteral("#555555"));
        set(QStringLiteral("light"), "list", "terms", "fg", QStringLiteral("#ffcc00"));
        set(QStringLiteral("light"), "list", "sort", "bg", QStringLiteral("#203040"));
        set(QStringLiteral("light"), "all", "accent", "bg", QStringLiteral("#00aa00"));
        set(QStringLiteral("light"), "search", "normal", "bg", QStringLiteral("#ffffe0"));
        set(QStringLiteral("light"), "status", "normal", "fg", QStringLiteral("#123456"));
        set(QStringLiteral("light"), "list", "font", "face", QStringLiteral("|18"));
        set(QStringLiteral("light"), "all", "normal", "bold", QStringLiteral("1"));
        set(QStringLiteral("dark"), "list", "normal", "bg", QStringLiteral("#abcdef"));
        OptionsDialog dialog(look, socket);
        check(dialog.options().look == look.look, "the Fonts and Colors page keeps what was set");
        window.applyOptions(look);
        const QString css = view->styleSheet();
        check(css.contains(QStringLiteral("background-color: #102030")) && css.contains(QStringLiteral("color: #eeeeee")) && css.contains(QStringLiteral("selection-background-color: #aa0000")) &&
                  css.contains(QStringLiteral("item:selected:!active")) && css.contains(QStringLiteral("#555555")) && !css.contains(QStringLiteral("#abcdef")),
              "the list takes the colors of its theme, and only that theme's");
        check(window.searchBox()->styleSheet().contains(QStringLiteral("#ffffe0")) && window.statusBar()->styleSheet().contains(QStringLiteral("#123456")),
              "the search box and status bar take theirs");
        check(view->font().pointSize() == 18 && window.searchBox()->font().bold(), "a size for the list and bold from (Default) reach the widgets");
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Name); });
        const QVariant sortBg = model->data(model->index(0, ResultModel::Name), Qt::BackgroundRole);
        check(sortBg.canConvert<QBrush>() && sortBg.value<QBrush>().color() == QColor(QStringLiteral("#203040")) &&
                  !model->data(model->index(0, ResultModel::Path), Qt::BackgroundRole).isValid(),
              "the sort column has its own background");
        // The accent is the selection color when Selected has none.
        Options accent;
        accent.colorScheme = Options::SchemeLight;
        accent.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("all"), QStringLiteral("accent"), QStringLiteral("bg")), QStringLiteral("#00aa00"));
        window.applyOptions(accent);
        check(view->styleSheet().contains(QStringLiteral("selection-background-color: #00aa00")), "the accent color is the selection's");
        // The parts with one state each reach their widgets, and the page lists them as E0 does.
        Options parts;
        parts.colorScheme = Options::SchemeLight;
        parts.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("tabs"), QStringLiteral("normal"), QStringLiteral("bg")), QStringLiteral("#112233"));
        parts.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("header"), QStringLiteral("normal"), QStringLiteral("fg")), QStringLiteral("#445566"));
        parts.look.insert(Look::key(QStringLiteral("light"), QStringLiteral("menu"), QStringLiteral("normal"), QStringLiteral("bold")), QStringLiteral("1"));
        window.applyOptions(parts);
        check(window.partStyleSheet(QStringLiteral("tabs")).contains(QStringLiteral("background-color: #112233")) && window.partStyleSheet(QStringLiteral("header")).contains(QStringLiteral("color: #445566")) &&
                  window.partStyleSheet(QStringLiteral("menu")).contains(QStringLiteral("font-weight: bold")) && window.partStyleSheet(QStringLiteral("folders")).isEmpty(),
              "a sidebar, the tabs, the header or the menu take their colors, and only theirs");
        {
            OptionsDialog dialog(parts, socket);
            auto *itemBox = dialog.findChild<QComboBox *>(QStringLiteral("lookPart"));
            auto *themeBox = dialog.findChild<QComboBox *>(QStringLiteral("lookTheme"));
            QStringList titles;
            for (int i = 0; itemBox && i < itemBox->count(); ++i) titles << itemBox->itemText(i);
            check(titles == QStringList({QStringLiteral("(Default)"), QStringLiteral("Bookmarks Sidebar"), QStringLiteral("Filter Bar"), QStringLiteral("Filters Sidebar"), QStringLiteral("Find Bar"),
                                         QStringLiteral("Folders Sidebar"), QStringLiteral("Header"), QStringLiteral("Menu"), QStringLiteral("Preview"), QStringLiteral("Result List"),
                                         QStringLiteral("Search Edit"), QStringLiteral("Status Bar"), QStringLiteral("Tabs")}),
                  "the Item list has E0's names");
            check(themeBox && themeBox->count() == 3 && themeBox->currentIndex() == 1 && dialog.options().colorScheme == Options::SchemeLight && dialog.options().look == parts.look,
                  "the Theme is the color scheme, and the choices are kept");
            bool sample = false;
            for (QLabel *l : dialog.findChildren<QLabel *>()) sample |= l->text() == QStringLiteral("AaBbYyZz");
            check(sample, "the page has a sample");
        }
        window.applyOptions(Options());
        check(window.partStyleSheet(QStringLiteral("tabs")).isEmpty(), "and give them up");
        // The context menu follows Options > Context Menu.
        {
            window.setQuery(QStringLiteral("ext:toml"));
            settle([&] { window.runSearch(); });
            window.selectOnly(0);
            const QStringList plain = window.contextMenuTexts(false), shifted = window.contextMenuTexts(true);
            check(plain.contains(QStringLiteral("Open (Files)")) && plain.contains(QStringLiteral("Open Path")) && plain.contains(QStringLiteral("Copy Name")) && plain.contains(QStringLiteral("Copy Full Path")) &&
                      !plain.contains(QStringLiteral("Copy Path")) && !plain.contains(QStringLiteral("Search in Everywhere")) && !plain.contains(QStringLiteral("Open (Folders)")),
                  "the context menu has the items shown by default, for a file");
            check(shifted.contains(QStringLiteral("Copy Path")) && shifted.contains(QStringLiteral("Search in Everywhere")) && shifted.contains(QStringLiteral("Explore in Everywhere")) &&
                      shifted.contains(QStringLiteral("Set Run Count...")) && shifted.contains(QStringLiteral("Parent Folders")) && shifted.contains(QStringLiteral("Copy Column Value")),
                  "and more with Shift down");
#ifdef Q_OS_WIN
            {
                // Show paths with backslashes (on by default): every place a path is shown follows it.
                const QStringList parents = window.contextSubmenuTexts(true, I18n::text("Parent Folders"));
                bool slashes = parents.isEmpty();
                for (const QString &p : parents) slashes |= p.contains(QLatin1Char('/')) || !p.contains(QLatin1Char('\\'));
                check(!slashes, "the Parent Folders menu writes its folders with backslashes");
                auto *table = window.findChild<QTableView *>();
                const QString tip = table ? table->model()->data(table->model()->index(0, ResultModel::Name), Qt::ToolTipRole).toString() : QString();
                check(tip.contains(QLatin1Char('\\')) && !tip.contains(QLatin1Char('/')), "a result's tooltip writes its path with backslashes");
            }
            {
                // As Everything: the Windows menu of the file, with the window's items directly under its first
                // entry (Open), and the window's own Open left to the shell.
                const QStringList shell = window.shellContextMenuTexts(false);
                const int ours = int(shell.indexOf(QStringLiteral("Open Path")));
                check(ours == 1 && !shell.first().isEmpty() && shell.contains(QStringLiteral("Copy Full Path")) && !shell.contains(QStringLiteral("Open (Files)")) &&
                          shell.size() > plain.size() + 2,
                      "on Windows the right click is the Windows menu with the window's items under its Open");
                QStringList names;
                for (QString s : shell) names << s.remove(QLatin1Char('&'));
                check(names.contains(QStringLiteral("Rename")) && names.contains(QStringLiteral("Delete")) && names.contains(QStringLiteral("Set Run Count...")), "the Windows menu has Rename, and Set Run Count without Shift");
            }
#endif
            Options shown;
            shown.contextShow.insert(QStringLiteral("Copy Name"), 3);
            shown.contextShow.insert(QStringLiteral("Copy Path"), 1);
            shown.contextShow.insert(QStringLiteral("Search Column Value"), 1);
            window.applyOptions(shown);
            const QStringList changed = window.contextMenuTexts(false);
            check(!changed.contains(QStringLiteral("Copy Name")) && changed.contains(QStringLiteral("Copy Path")) && changed.contains(QStringLiteral("Search Column Value")), "an item can be shown, hidden or shown with Shift");
            OptionsDialog contextDialog(shown, socket);
            check(contextDialog.options().contextShow == shown.contextShow, "the Context Menu page keeps the choices");
            window.applyOptions(Options());
        }
        // Saved and loaded again.
        look.save();
        check(Options::load().look == look.look, "the choices survive saving");
        Options().save();
        window.applyOptions(Options());
        check(view->styleSheet().isEmpty() && view->font().pointSize() != 18 && !window.searchBox()->styleSheet().contains(QStringLiteral("#ffffe0")),
              "and go away with the defaults");
        window.setQuery(QString());
    }
}

void section49(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        saveOmissions({});
        // The sources of this checkout (wherever it is), so the search stays inside one folder.
        // Found upwards from the program: it is two folders down in a Linux build, three on Windows (release\).
        // A test folder that holds a copy of the sources is the one the backend indexes; prefer it.
        QString srcDir;
        const QString testRoot = qEnvironmentVariable("EVERYWHERE_TEST_FOLDER");
        if (!testRoot.isEmpty() && QDir(testRoot).exists(QStringLiteral("gui/src/mainwindow.h"))) srcDir = QDir(testRoot + QStringLiteral("/gui/src")).canonicalPath();
        for (QDir up(QCoreApplication::applicationDirPath()); srcDir.isEmpty(); ) {
            if (up.exists(QStringLiteral("gui/src/mainwindow.cpp"))) srcDir = QDir(up.filePath(QStringLiteral("gui/src"))).canonicalPath();
            else if (!up.cdUp()) break;
        }
        const QString srcQuery = QStringLiteral("ext:h path:\"%1\"").arg(srcDir.isEmpty() ? QStringLiteral("/gui/src") : srcDir);
        window.setQuery(srcQuery);
        settle([&] { window.runSearch(); });
        const int all = model->rowCount();
        check(all > 3, "there are headers to omit");
        if (all > 3) {
            window.selectOnly(0);
            const QString first = QFile::decodeName(model->loadedRow(0)->path);
            window.setOmitting(true);
            settle([&] { window.omitSelected(false, false); });
            check(loadOmissions().size() == 1 && loadOmissions().first().text == first && model->rowCount() == all - 1, "Omit hides the file");
            window.setQuery(srcQuery + QStringLiteral(" disable-result-omissions:"));
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "disable-result-omissions: in the search shows it again");
            window.setQuery(srcQuery);
            settle([&] { window.setOmitting(false); });
            check(model->rowCount() == all, "turning omissions off shows it again");
            window.setQuery(srcQuery + QStringLiteral(" enable-result-omissions:"));
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all - 1, "enable-result-omissions: in the search hides it with omissions off");
            window.setQuery(srcQuery);
            settle([&] { window.setOmitting(true); });
            check(model->rowCount() == all - 1, "and on hides it again");
            // The folder: everything in it goes, but not a folder whose name only starts the same.
            saveOmissions({{Omission::Path, QFileInfo(first).absolutePath()}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "an omitted folder hides what is in it");
            // A pattern.
            QString parent = QFileInfo(first).absolutePath();
            const QString pattern = parent.left(parent.lastIndexOf(QLatin1Char('/')) - 1) + QStringLiteral("?") + QStringLiteral("/src");
            saveOmissions({{Omission::Pattern, pattern.left(pattern.lastIndexOf(QLatin1Char('/') ) )  + QStringLiteral("/s*")}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "a pattern with wildcards hides matching folders");
            // An extension.
            saveOmissions({{Omission::Extension, QStringLiteral(".h")}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "an omitted extension hides every file with it");
            // The Index menu: those added since the start can be taken back one by one or together, and clearing asks first.
            {
                QMenu *recent = nullptr;
                QAction *clear = nullptr, *add = nullptr, *organize = nullptr;
                for (QAction *a : window.menuBar()->actions()) {
                    QMenu *menu = a->menu();
                    if (!menu || !menu->findChild<QAction *>(QStringLiteral("organizeOmissions"))) continue;
                    for (QAction *b : menu->actions()) {
                        const QString text = QString(b->text()).remove(QLatin1Char('&'));
                        if (text == QStringLiteral("Recently Added Result Omissions")) recent = b->menu();
                        if (text == QStringLiteral("Clear Result Omissions")) clear = b;
                        if (text == QStringLiteral("Add Omit Result Filter...")) add = b;
                        if (b->objectName() == QLatin1String("organizeOmissions")) organize = b;
                    }
                }
                const auto answering = [&](const std::function<void()> &work, const std::function<void(QDialog *)> &answer) {
                    bool asked = false;
                    QTimer poll;
                    QObject::connect(&poll, &QTimer::timeout, [&] {
                        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                        if (!dialog || asked) return;
                        asked = true;
                        answer(dialog);
                    });
                    poll.start(10);
                    work();
                    return asked;
                };
                const auto press = [](QMessageBox::StandardButton which) { return [which](QDialog *d) { if (auto *box = qobject_cast<QMessageBox *>(d)) box->button(which)->click(); else d->reject(); }; };
                Omission old{Omission::Extension, QStringLiteral("old")};
                old.added = 1700000000;
                saveOmissions({old});
                settle([&] {
                    answering([&] { window.addOmitFilter(); }, [](QDialog *d) {
                        d->findChild<QLineEdit *>(QStringLiteral("omitFilter"))->setText(QStringLiteral("ext:h"));
                        d->accept();
                    });
                });
                const auto entries = [&] {
                    QStringList texts;
                    if (recent) emit recent->aboutToShow();
                    for (QAction *a : recent ? recent->actions() : QList<QAction *>()) texts << (a->isSeparator() ? QStringLiteral("-") : a->text());
                    return texts;
                };
                check(recent && clear && add && organize && model->rowCount() == 0 && clear->isEnabled() && add->isEnabled() && organize->isEnabled() && recent->menuAction()->isEnabled() &&
                          entries() == QStringList({QStringLiteral("ext:h"), QStringLiteral("-"), QStringLiteral("Remove All Recently Added Result Omissions")}),
                      "Add Omit Result Filter omits what a search finds, and is listed as recently added; an older omission is not");
                settle([&] { if (recent) recent->actions().first()->trigger(); });
                check(loadOmissions() == QList<Omission>{old} && model->rowCount() == all && recent && !recent->menuAction()->isEnabled(), "a click on a recent omission takes it back");
                saveOmissions({old, {Omission::Extension, QStringLiteral("one")}, {Omission::Extension, QStringLiteral("two")}});
                const bool two = entries().size() == 4;
                settle([&] { if (recent) recent->actions().last()->trigger(); });
                check(two && loadOmissions() == QList<Omission>{old}, "Remove All Recently Added Result Omissions leaves the older ones");
                const bool asked = answering([&] { window.clearOmissions(); }, press(QMessageBox::No));
                const bool kept = loadOmissions().size() == 1;
                answering([&] { window.clearOmissions(); }, press(QMessageBox::Yes));
                check(asked && kept && loadOmissions().isEmpty() && clear && !clear->isEnabled(), "Clear Result Omissions asks first");
                // What the exclude list of the index can say.
                IndexPages::ExcludeSettings s;
                s.excludeFiles = QStringLiteral("*.log");
#ifdef Q_OS_WIN
                const QString folder = QStringLiteral("C:/src/C#"), file = QStringLiteral("C:/a/b.txt"), hash = QStringLiteral("C:/a #1");
#else
                const QString folder = QStringLiteral("/src/C#"), file = QStringLiteral("/a/b.txt"), hash = QStringLiteral("/a #1");
#endif
                bool taken = true, refused = true;
                for (const Omission &o : QList<Omission>{{Omission::FolderPath, folder}, {Omission::FilePath, file}, {Omission::Extension, QStringLiteral(".tmp")}, {Omission::Filter, QStringLiteral("ext:a;LOG")},
                                                         {Omission::Filter, QStringLiteral("~*"), Omission::Files}}) taken = taken && IndexPages::addToExcludes(o, &s);
                for (const Omission &o : QList<Omission>{{Omission::FolderPath, hash}, {Omission::FilePath, file + QStringLiteral(";x")}, {Omission::Filter, QStringLiteral("size:>1gb"), Omission::Files}, {Omission::Path, file},
                                                         {Omission::Filter, QStringLiteral("~*"), Omission::FilesAndFolders}, {Omission::Filter, QStringLiteral("ext:a"), Omission::Folders}, {Omission::Pattern, QStringLiteral("*/x")}})
                    refused = refused && !IndexPages::addToExcludes(o, &s);
                if (!taken || !refused) std::printf("  excludes: %d %d %s | %s\n", taken, refused, qPrintable(s.folders.join(QLatin1Char(' '))), qPrintable(s.excludeFiles));
                check(taken && refused && s.folders == QStringList(QDir::toNativeSeparators(folder)) && s.excludeFiles == QStringLiteral("*.log;") + QDir::toNativeSeparators(file) + QStringLiteral(";*.tmp;*.a;~*"),
                      "folders, files, extensions and names go to the exclude list; a search, a pattern for paths and a name the file cannot hold do not");
            }
            // Half-typed searches do not take the omissions in.
            saveOmissions({{Omission::Extension, QStringLiteral(".h")}});
            const QPair<QString, QString> halves[] = {{QStringLiteral("a |"), QStringLiteral("!ext:h <a |>")}, {QStringLiteral("<a | b"), QStringLiteral("!ext:h <<a | b>")},
                                                      {QStringLiteral("a \"b"), QStringLiteral("!ext:h <a \"b\">")}, {QStringLiteral("a | b"), QStringLiteral("a | b !ext:h")}};
            bool apart = true;
            for (const auto &[typed, asked] : halves) {
                window.setQuery(typed);
                apart = apart && window.searchQuery() == asked;
            }
            window.setQuery(srcQuery);
            check(apart, "what is omitted stays omitted while a search is half-typed");
            saveOmissions({{Omission::FolderPath, first}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "a native folder filename omission leaves a file at that path alone");
            saveOmissions({{Omission::FilePath, QFileInfo(first).absolutePath()}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "a native file filename omission does not hide descendants of a folder");
#ifdef Q_OS_WIN
            saveOmissions({{Omission::FolderPath, first.left(3)}});  // the drive's root, "C:/"
#else
            saveOmissions({{Omission::FolderPath, QStringLiteral("/")}});
#endif
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "a root-folder omission includes descendants without a doubled slash");
            saveOmissions({{Omission::FilePath, first, Omission::FilesAndFolders, 1700000000, true}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "a disabled native file rule leaves its result visible");
            window.selectOnly(0);
            settle([&] { window.omitSelected(false, false); });
            check(loadOmissions().size() == 1 && !loadOmissions()[0].disabled && model->rowCount() == all - 1,
                  "Omit re-enables a matching disabled rule instead of ignoring it or adding a duplicate");
            settle([&] { window.setOmitting(false); });
            window.selectOnly(0);
            check(window.runCommand(QStringLiteral("File/Remove Result Omission")) && loadOmissions().isEmpty(),
                  "Remove Result Omission recognizes native typed filename rules");
            settle([&] { window.setOmitting(true); });
            for (const Omission &old : QList<Omission>{{Omission::Path, QFileInfo(first).absolutePath()}, {Omission::Extension, QStringLiteral("h")},
                                                       {Omission::Pattern, QFileInfo(first).absolutePath() + QStringLiteral("/*")}}) {
                OmissionsDialog source({old}), target({}); QString csvError;
                const QByteArray nativeCsv = source.exportCsv(&csvError);
                const int imported = target.importCsv(nativeCsv, &csvError);
                saveOmissions(target.omissions());
                settle([&] { window.runSearch(); });
                check(imported == 1 && csvError.isEmpty() && model->rowCount() == 0, "native filter export preserves an extra E1 rule's actual search behavior");
            }
            // A filter leaves out only the files, only the folders or both.
            check(Omission{Omission::Filter, QStringLiteral("ext:tmp"), Omission::Files}.term() == QLatin1String("!<file: <ext:tmp>>") &&
                      Omission{Omission::Filter, QStringLiteral("ext:tmp"), Omission::Folders}.term() == QLatin1String("!<folder: <ext:tmp>>") &&
                      Omission{Omission::Filter, QStringLiteral("ext:tmp")}.term() == QLatin1String("!<ext:tmp>") && Omission{Omission::Filter, QStringLiteral("a>b")}.term().isEmpty() && Omission{Omission::Filter, QStringLiteral("<a | b> size:>=1gb")}.term() == QLatin1String("!<<a | b> size:>=1gb>") &&
                      !Omission::filterUsable(QStringLiteral("<a")) && Omission::filterUsable(QStringLiteral("size:<5kb dm:>2020")),
                  "a filter becomes a group that is negated, with file: or folder: for its scope");
            check(Omission::filterUsable(QStringLiteral("\"a>b\"")) && Omission::filterUsable(QStringLiteral("\"a<b\"")) &&
                      !Omission::filterUsable(QStringLiteral("\"unfinished")) && !Omission::filterUsable(QStringLiteral("\"quoted >\" >")),
                  "quoted angle brackets are literal and unfinished quotes cannot consume the enclosing group");
            saveOmissions({{Omission::Filter, QStringLiteral("ext:h"), Omission::Folders}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "a filter for folders leaves files alone");
            saveOmissions({{Omission::Filter, QStringLiteral("ext:h"), Omission::Files}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "a filter for files hides the files it finds");
            saveOmissions({{Omission::Filter, QStringLiteral("ext:h"), Omission::FilesAndFolders}});
            settle([&] { window.runSearch(); });
            check(model->rowCount() == 0, "a filter for files and folders hides them too");
            const Options beforeScopeTest = window.options();
            for (int precedence : {0, 1}) {
                Options rules = beforeScopeTest;
                rules.operatorPrecedence = precedence;
                settle([&] { window.applyOptions(rules); });
                saveOmissions({{Omission::Filter, QStringLiteral("ext:__no_such_extension__ | ext:h"), Omission::Folders}});
                settle([&] { window.runSearch(); });
                check(model->rowCount() == all, "folder-only OR omissions leave files visible with either operator precedence");
                saveOmissions({{Omission::Filter, QStringLiteral("ext:__no_such_extension__ | ext:h"), Omission::Files}});
                settle([&] { window.runSearch(); });
                check(model->rowCount() == 0, "file-only OR omissions hide matching files with either operator precedence");
            }
            settle([&] { window.applyOptions(beforeScopeTest); });
            // Saved rules keep their kind, scope and date, even with a bar in the text; older lines still load.
            saveOmissions({{Omission::Filter, QStringLiteral("a | b"), Omission::Files, 1700000000}, {Omission::Extension, QStringLiteral("tmp")}});
            const QList<Omission> saved = loadOmissions();
            check(saved.size() == 2 && saved[0] == Omission{Omission::Filter, QStringLiteral("a | b"), Omission::Files} && saved[0].added == 1700000000 && saved[1].added > 1700000000, "saved rules keep kind, scope, text and date added");
            saveOmissions({{Omission::FilePath, QStringLiteral("/typed | file"), Omission::FilesAndFolders, 1700000000, true},
                           {Omission::FolderPath, QStringLiteral("/typed folder"), Omission::FilesAndFolders, 1700000001, false}});
            const auto typed = loadOmissions();
            check(typed.size() == 2 && typed[0].kind == Omission::FilePath && typed[0].disabled && typed[0].text == QLatin1String("/typed | file") &&
                      typed[0].added == 1700000000 && typed[1].kind == Omission::FolderPath && !typed[1].disabled,
                  "versioned omission settings retain native path kinds, disabled state, dates and embedded bars");
            QSettings().setValue(QStringLiteral("omissions"), QStringList{QStringLiteral("f|2|1700000000|a | b"), QStringLiteral("p|0|1700000001|/old pipe")});
            const auto piped = loadOmissions();
            check(piped.size() == 2 && piped[0].kind == Omission::Filter && piped[0].scope == Omission::Files && piped[0].text == QLatin1String("a | b") &&
                      piped[0].added == 1700000000 && !piped[0].disabled && piped[1].kind == Omission::Path,
                  "the earlier pipe-delimited omission settings still load without changing their meaning");
            QSettings().setValue(QStringLiteral("omissions"), QStringList{QStringLiteral("p /old"), QStringLiteral("e tmp"), QStringLiteral("w /x/*")});
            const QList<Omission> old = loadOmissions();
            check(old.size() == 3 && old[0] == Omission{Omission::Path, QStringLiteral("/old")} && old[1].kind == Omission::Extension && old[2].kind == Omission::Pattern && old[0].added == 0, "rules saved by an older version still load");
            saveOmissions({});
            // Temporary omissions are only in this window and need their own switch.
            settle([&] { window.setOmitting(false); });
            settle([&] { window.setOmittingTemporarily(true); });
            window.selectOnly(0);
            settle([&] { window.omitSelected(false, true); });
            check(window.temporaryOmissions().size() == 1 && model->rowCount() == all - 1 && loadOmissions().isEmpty(), "Temporarily Omit hides a file and keeps nothing");
            window.setQuery(srcQuery + QStringLiteral(" disable-temp-result-omissions:"));
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all, "disable-temp-result-omissions: in the search shows a temporarily omitted file");
            window.setQuery(srcQuery);
            settle([&] { window.setOmittingTemporarily(false); });
            window.setQuery(srcQuery + QStringLiteral(" enable-temp-result-omissions:"));
            settle([&] { window.runSearch(); });
            check(model->rowCount() == all - 1, "enable-temp-result-omissions: in the search hides it with the switch off");
            window.setQuery(srcQuery);
            settle([&] { window.setOmittingTemporarily(true); });
            settle([&] { window.clearTemporaryOmissions(); });
            check(window.temporaryOmissions().isEmpty() && model->rowCount() == all, "clearing the temporary omissions shows it");
            settle([&] { window.setOmittingTemporarily(false); });
            // The same from a launch.
            CommandLine omit;
            omit.actions = {QStringLiteral("enable-result-omissions"), QStringLiteral("enable-temp-result-omissions")};
            settle([&] { window.applyCommandLine(omit); });
            check(window.omitting() && window.omittingTemporarily(), "-enable-result-omissions and -enable-temp-result-omissions");
            omit.actions = {QStringLiteral("disable-result-omissions"), QStringLiteral("disable-temp-result-omissions")};
            settle([&] { window.applyCommandLine(omit); });
            check(!window.omitting() && !window.omittingTemporarily(), "and the disable switches");
        }
        OmissionsDialog organize({{Omission::Path, QStringLiteral("/a")}, {Omission::Extension, QStringLiteral("tmp")}});
        organize.add({Omission::Pattern, QStringLiteral("/b/*")});
        organize.add({Omission::Path, QStringLiteral("/a")});
        check(organize.omissions().size() == 3 && organize.omissions().last().kind == Omission::Pattern, "the organizer adds an entry once");
        organize.removeAll();
        check(organize.omissions().isEmpty(), "and removes all");
        Options on;
        on.omitResultsOnStart = true;
        on.save();
        {
            MainWindow other(socket);
            check(other.omitting(), "a new window starts with omissions on when asked to");
        }
        Options().save();
        check(OmissionsDialog::label({Omission::Extension, QStringLiteral("tmp")}) == QStringLiteral("Extension: .tmp") &&
                  Omission{Omission::Path, QStringLiteral("a\"b")}.term().isEmpty() && Omission{Omission::Extension, QStringLiteral(".tmp")}.term() == QStringLiteral("!ext:tmp"),
              "labels and terms");
        window.setQuery(QString());
    }
}

void section50(WindowTestContext &ctx) {
    [[maybe_unused]] const QString &socket = ctx.socket;
    [[maybe_unused]] QTemporaryDir &settingsDir = ctx.settingsDir;
    [[maybe_unused]] int &failures = ctx.failures;
    [[maybe_unused]] const auto &check = ctx.check;
    [[maybe_unused]] MainWindow &window = ctx.window;
    [[maybe_unused]] QString &error = ctx.error;
    [[maybe_unused]] const auto &settle = ctx.settle;
    [[maybe_unused]] QTableView *view = ctx.view;
    [[maybe_unused]] ResultModel *model = ctx.model;
    [[maybe_unused]] const int total = ctx.total;
    {
        window.setQuery(QStringLiteral("ext:toml"));
        settle([&] { window.runSearch(); });
        settle([&] { window.sortBy(ResultModel::Type); });
        check(view->horizontalHeader()->sortIndicatorSection() == ResultModel::Type, "Sort By Type sorts by the Type column");
        check(ResultModel::sortKeyOf(ResultModel::Type) == ev::SortExtension, "and asks the service for the extension order");
        if (model->rowCount() > 0) {
            QString type;
            for (int tries = 0; tries < 600 && type.isEmpty(); ++tries) {
                type = model->data(model->index(0, ResultModel::Type), Qt::DisplayRole).toString();
                QEventLoop pause;
                QTimer::singleShot(50, &pause, &QEventLoop::quit);
                pause.exec();
            }
            check(!type.isEmpty() && type != QStringLiteral("File"), "a .toml file has a type");
        }
#ifdef Q_OS_WIN
        // Windows names a type as its registration says ("PNG File", "Portable Network Graphics", ...).
        const QString png = ResultModel::typeName(QStringLiteral("a.png"), false);
        const bool pngNamed = !png.isEmpty() && png != QStringLiteral("File");
#else
        const bool pngNamed = ResultModel::typeName(QStringLiteral("a.png"), false).contains(QStringLiteral("PNG"), Qt::CaseInsensitive);
#endif
#ifdef Q_OS_WIN
        // Explorer's words, which `type:` matches.
        const QString folderType = QStringLiteral("File folder"), madeUpType = QStringLiteral("ZZQQ File");
#else
        const QString folderType = QStringLiteral("Folder"), madeUpType = QStringLiteral("ZZQQ file");
#endif
        check(pngNamed &&
                  ResultModel::typeName(QStringLiteral("src"), true) == folderType &&
                  ResultModel::typeName(QStringLiteral("Makefile"), false) == QStringLiteral("File") &&
                  ResultModel::typeName(QStringLiteral("x.zzqq"), false) == madeUpType,
              "types: PNG image, Folder, File, and a made-up extension");
        CommandLine byType;
        byType.hasSort = true;
        byType.sort = QStringLiteral("type-descending");
        settle([&] { window.applyCommandLine(byType); });
        check(view->horizontalHeader()->sortIndicatorSection() == ResultModel::Type && view->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder,
              "-sort type-descending works");
        settle([&] { window.sortBy(ResultModel::Name); });
    }
}
