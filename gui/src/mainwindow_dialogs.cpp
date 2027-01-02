#include "slowreads.h"
#include "settingsfile.h"
#include "files.h"
#include "i18n.h"
#include "longaction.h"
#include "mainwindow.h"
#include "viewterms.h"
#include "windowsstandalone.h"
#include "shellintegration.h"
#include "menustatus.h"
#include "splitview.h"
#include "titlebar.h"
#ifdef Q_OS_WIN
#include "windowshotkeys.h"
#endif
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
#ifdef Q_OS_WIN
#include "pluginhost.h"
#endif
#include <QAbstractItemView>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QCloseEvent>
#include <QDesktopServices>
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
#include "spoken.h"

static QString menuText(const QString &query) {
    QString t = query.isEmpty() ? QStringLiteral("(Empty)") : query;
    if (t.size() > 60) t = t.left(57) + QStringLiteral("...");
    return t.replace(QLatin1Char('&'), QStringLiteral("&&"));
}

// Windows that were closed, newest first, shared by all windows: each is the searches of its tabs, and their
// orders as "column:order" then "current:N", the tab in front (none in windows remembered before the orders were).
static QList<QStringList> loadClosedWindows(QList<QStringList> *sorts = nullptr) {
    QList<QStringList> out;
    AppSettings s;
    s.sync();
    const int n = s.beginReadArray(QStringLiteral("closedWindows"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        out.append(s.value(QStringLiteral("tabs")).toStringList());
        if (sorts) sorts->append(s.value(QStringLiteral("sorts")).toStringList());
    }
    s.endArray();
    return out;
}

static void saveClosedWindows(const QList<QStringList> &windows, const QList<QStringList> &sorts) {
    AppSettings s;
    s.beginWriteArray(QStringLiteral("closedWindows"), static_cast<int>(windows.size()));
    for (int i = 0; i < windows.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("tabs"), windows[i]);
        s.setValue(QStringLiteral("sorts"), sorts.value(i));
    }
    s.endArray();
    s.sync();
}

void MainWindow::rememberClosedWindow() {
    QStringList queries, orders;
    for (const TabState &t : std::as_const(m_states)) {
        queries << t.query;
        orders << QStringLiteral("%1:%2").arg(t.sortColumn).arg(t.sortOrder);
    }
    // The tab that was in front comes first among the orders' companions: "current:N" at the end.
    orders << QStringLiteral("current:%1").arg(m_currentTab);
    QList<QStringList> sorts;
    QList<QStringList> all = loadClosedWindows(&sorts);
    for (int i = static_cast<int>(all.size()) - 1; i >= 0; --i)
        if (all[i] == queries) { all.removeAt(i); if (i < sorts.size()) sorts.removeAt(i); }
    while (sorts.size() < all.size()) sorts.append(QStringList());
    all.prepend(queries);
    sorts.prepend(orders);
    while (all.size() > 10) { all.removeLast(); sorts.removeLast(); }
    saveClosedWindows(all, sorts);
}

void MainWindow::reopenClosedWindow(int index) {
    QList<QStringList> sorts;
    QList<QStringList> all = loadClosedWindows(&sorts);
    if (index < 0 || index >= all.size()) return;
    while (sorts.size() < all.size()) sorts.append(QStringList());
    const QStringList queries = all.takeAt(index), orders = sorts.takeAt(index);
    saveClosedWindows(all, sorts);
    // As in Everything: a window with nothing in it yet (one blank tab, as one closed to the tray is left) takes the
    // closed window's tabs itself; otherwise they open in a new window.
    const bool blank = m_states.size() == 1 && m_search->text().isEmpty() && m_states[0].findDuplicates.isEmpty();
    // This window's own last close, still in memory: its tabs come back whole, the selected rows and scroll too once
    // the same searches give the same results (as when switching tabs).
    QStringList closedQueries;
    for (const TabState &t : std::as_const(m_closedStates)) closedQueries << t.query;
    if (blank && index == 0 && !m_closedStates.isEmpty() && closedQueries == queries) {
        m_states = m_closedStates;
        m_currentTab = qBound(0, m_closedCurrent, static_cast<int>(m_states.size()) - 1);
        m_closedStates.clear();
        m_switching = true;
        while (m_tabs->count() > 0) m_tabs->removeTab(m_tabs->count() - 1);
        for (const TabState &t : std::as_const(m_states)) m_tabs->addTab(tabTitleFor(t));
        m_tabs->setCurrentIndex(m_currentTab);
        m_switching = false;
        loadTabState(m_currentTab);
        m_pendingView = m_states[m_currentTab];
        m_hasPendingView = !m_pendingView.resultsKey.isEmpty();
        updateTabBarVisible();
        runSearch();
        rebuildHistoryMenu();
        return;
    }
    MainWindow *window = blank ? this : createWindow();
    for (int i = 0; i < queries.size(); ++i) {
        if (i > 0) window->newTab();
        const QStringList order = orders.value(i).split(QLatin1Char(':'));
        if (order.size() == 2) {
            window->m_sortColumn = order[0].toInt();
            window->m_sortOrder = order[1].toInt() == 1 ? Qt::DescendingOrder : Qt::AscendingOrder;
            window->m_view->horizontalHeader()->setSortIndicator(window->m_sortColumn, window->m_sortOrder);
        }
        window->setQuery(queries[i]);
        window->runSearch();
    }
    for (const QString &o : orders)
        if (o.startsWith(QLatin1String("current:"))) window->setCurrentTab(qBound(0, o.mid(8).toInt(), window->tabCount() - 1));
    window->rebuildHistoryMenu();
    if (window != this) rebuildHistoryMenu();
}

// Closing the window to the tray, as Everything does: the window is remembered (History > Recently Closed Windows,
// Ctrl+Shift+N brings it back) and left as a new one starts: one tab, the Home search, the order of Options > Home.
void MainWindow::resetForClose() {
    saveTabState();
    // A window with nothing searched in it is not worth remembering, but its order is still reset.
    if (m_states.size() > 1 || !m_states[0].query.isEmpty() || !m_states[0].findDuplicates.isEmpty()) {
        rememberClosedWindow();
        m_closedStates = m_states;
        m_closedCurrent = m_currentTab;
    }
    m_switching = true;
    while (m_states.size() > 1) {
        m_states.removeLast();
        m_tabs->removeTab(m_tabs->count() - 1);
    }
    m_tabs->setCurrentIndex(0);
    m_currentTab = 0;
    m_switching = false;
    TabState t = m_states[0];
    t.query = m_options.homeSearch;
    t.findDuplicates.clear();
    t.folders.clear();
    t.sortColumn = m_options.sortColumn;
    t.sortOrder = m_options.sortOrder;
    t.resultsKey.clear();
    t.scroll = 0;
    t.current = -1;
    t.selected.clear();
    t.files.clear();
    t.filesKnown = false;
    t.currentFile = {};
    applyHome(t);
    // A slow search ends with the window: nobody is asked whether to cancel it.
    const auto ask = std::exchange(m_cancelAsker, [](bool) { return true; });
    m_states[0] = t;
    loadTabState(0);
    updateTabBarVisible();
    runSearch();
    m_cancelAsker = ask;
    rebuildHistoryMenu();
}

void MainWindow::reopenAllWindows() {
    while (!loadClosedWindows().isEmpty()) {
        const int before = static_cast<int>(loadClosedWindows().size());
        reopenClosedWindow(0);
        if (loadClosedWindows().size() >= before) break;
    }
}

void MainWindow::reopenAllTabs() {
    while (!m_closedTabs.isEmpty()) reopenClosedTab(0);
}

void MainWindow::jumpToSearch(int index) {
    if (index < 0 || index >= m_nav.size()) return;
    m_navAt = index;
    m_search->setText(m_nav[index]);
    updateHistoryActions();
}

void MainWindow::rebuildHistoryMenu() {
    if (!m_closedTabsMenu) return;
    loadClosedTabs();
    updateHistoryActions();
    // Recently Closed Tabs: the tabs (the first has Ctrl+Shift+T), a line, and Reopen All Tabs.
    m_closedTabsMenu->clear();
    for (int i = 0; i < m_closedTabs.size(); ++i) {
        const QString text = menuText(m_closedTabs[i].query);
        if (i == 0) {
            m_reopenTabAction->setText(text);
            m_closedTabsMenu->addAction(m_reopenTabAction);
        } else {
            m_closedTabsMenu->addAction(text, this, [this, i] { reopenClosedTab(i); });
        }
    }
    if (!m_closedTabs.isEmpty()) {
        m_closedTabsMenu->addSeparator();
        m_closedTabsMenu->addAction(I18n::text("Reopen All Tabs"), this, &MainWindow::reopenAllTabs);
    }
    m_closedTabsMenu->setEnabled(!m_closedTabs.isEmpty());
    // Recently Closed Windows: the same, with "(and 1 other tab)" for a window that had more.
    m_closedWindowsMenu->clear();
    const QList<QStringList> windows = loadClosedWindows();
    for (int i = 0; i < windows.size(); ++i) {
        QString text = menuText(windows[i].value(0));
        const int more = static_cast<int>(windows[i].size()) - 1;
        if (more > 0) text += QStringLiteral(" (and %1 other tab%2)").arg(more).arg(more == 1 ? QString() : QStringLiteral("s"));
        if (i == 0) {
            m_reopenWindowAction->setText(text);
            m_closedWindowsMenu->addAction(m_reopenWindowAction);
        } else {
            m_closedWindowsMenu->addAction(text, this, [this, i] { reopenClosedWindow(i); });
        }
    }
    if (!windows.isEmpty()) {
        m_closedWindowsMenu->addSeparator();
        m_closedWindowsMenu->addAction(I18n::text("Reopen All Windows"), this, &MainWindow::reopenAllWindows);
    }
    m_closedWindowsMenu->setEnabled(!windows.isEmpty());
    // The last run's tabs, when there is more than a blank search to come back to, and once only.
    const bool worth = m_previousSession.size() > 1 || (m_previousSession.size() == 1 && !m_previousSession[0].query.isEmpty());
    m_restoreSessionAction->setEnabled(worth && !m_sessionRestored);
    // The searches made in this window, newest first, with a bullet on the one shown.
    for (QAction *a : std::as_const(m_historyTrail)) {
        m_historyMenu->removeAction(a);
        a->deleteLater();
    }
    m_historyTrail.clear();
    delete m_trailGroup;
    m_trailGroup = new QActionGroup(m_historyMenu);
    QActionGroup *group = m_trailGroup;
    if (m_nav.isEmpty()) {
        QAction *none = m_historyMenu->addAction(menuText(QString()));
        none->setCheckable(true);
        none->setChecked(true);
        m_historyTrail << none;
    }
    const int first = static_cast<int>(m_nav.size()) - 1;
    for (int i = first; i >= 0 && first - i < 20; --i) {
        QAction *a = m_historyMenu->addAction(menuText(m_nav[i]), this, [this, i] { jumpToSearch(i); });
        a->setCheckable(true);
        a->setChecked(i == m_navAt);
        group->addAction(a);
        m_historyTrail << a;
    }
}

void MainWindow::setPreviousSession(const QVector<TabState> &tabs) {
    m_previousSession = tabs;
    m_sessionRestored = false;
    rebuildHistoryMenu();
}

void MainWindow::reopenClosedTab(int index) {
    loadClosedTabs();
    if (index < 0 || index >= m_closedTabs.size()) return;
    const TabState t = m_closedTabs.takeAt(index);
    saveClosedTabs();
    saveTabState();
    m_switching = true;
    m_states.append(t);
    const int at = m_tabs->addTab(tabTitleFor(t));
    m_tabs->setCurrentIndex(at);
    m_currentTab = at;
    m_switching = false;
    loadTabState(at);
    updateTabBarVisible();
    runSearch();
    rebuildHistoryMenu();
}

void MainWindow::restorePreviousSession() {
    if (m_sessionRestored || m_previousSession.isEmpty()) return;
    m_sessionRestored = true;
    saveTabState();
    // A lone blank tab is replaced by the session; tabs with something in them stay and the session comes after.
    const bool replaceBlank = m_states.size() == 1 && m_states[0].query.isEmpty();
    m_switching = true;
    if (replaceBlank) {
        m_states.clear();
        while (m_tabs->count() > 0) m_tabs->removeTab(0);
    }
    const int first = static_cast<int>(m_states.size());
    for (const TabState &t : m_previousSession) {
        m_states.append(t);
        m_tabs->addTab(tabTitleFor(t));
    }
    m_currentTab = first;
    m_tabs->setCurrentIndex(m_currentTab);
    m_switching = false;
    loadTabState(m_currentTab);
    updateTabBarVisible();
    runSearch();
    rebuildHistoryMenu();
}

void MainWindow::showReference(const QString &title, const QString &html) {
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    auto *view = new QTextBrowser;
    view->setHtml(html);
    layout->addWidget(view);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(640, 560);
    dialog.exec();
}

// Help > About: the name on a dark band, the version, the license and where the project is, with License and Credits.
void MainWindow::showAbout() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("About - Everywhere"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(0, 0, 0, 12);
    auto *band = new QLabel(QStringLiteral("Everywhere"));
    band->setStyleSheet(QStringLiteral("background: black; color: white; font-size: 36px; padding: 28px 40px;"));
    layout->addWidget(band);
    auto *body = new QLabel;
    body->setTextFormat(Qt::RichText);
    body->setOpenExternalLinks(true);
    body->setContentsMargins(40, 12, 40, 12);
    body->setText(QStringLiteral("Everywhere<br>Version %1<br>Instant file search, after voidtools Everything.<br>Licensed under the GNU General Public License, version 3 or later<br><br><a href=\"%2\">%2</a>")
                      .arg(QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("(development build)") : QCoreApplication::applicationVersion(), projectUrl(QString()).toString()));
    layout->addWidget(body, 1);
    auto *buttons = new QDialogButtonBox;
    QPushButton *license = buttons->addButton(QStringLiteral("&License"), QDialogButtonBox::ActionRole);
    QPushButton *credits = buttons->addButton(QStringLiteral("&Credits"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(license, &QPushButton::clicked, &dialog, [this] {
        showReference(QStringLiteral("License - Everywhere"), QStringLiteral("<h3>GNU General Public License, version 3 or later</h3><p>Everywhere is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 3 of the License, or (at your option) any later version. "
                                                                              "It is distributed in the hope that it will be useful, but without any warranty. The full text is in the LICENSE file of the project and at "
                                                                              "<a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">gnu.org/licenses/gpl-3.0.html</a>.</p>"));
    });
    connect(credits, &QPushButton::clicked, &dialog, [this] {
        showReference(QStringLiteral("Credits - Everywhere"), QStringLiteral("<p>Everywhere follows the program Everything by voidtools: its search language, menus and settings files. "
                                                                              "It shares no code with it.</p><p>Built with Qt 6 and Rust.</p>"));
    });
    auto *row = new QHBoxLayout;
    row->setContentsMargins(24, 0, 24, 0);
    row->addWidget(buttons);
    layout->addLayout(row);
    dialog.exec();
}

// The project's page on GitHub: where E0 sends you to its website, its updates, its bug reports and its donations.
QUrl MainWindow::projectUrl(const QString &page) {
    return QUrl(QStringLiteral("https://github.com/outmanos/everywhere") + (page.isEmpty() ? QString() : QLatin1Char('/') + page));
}

// F1: what there is to read, as links to the pages of the Help menu and the keyboard list.
void MainWindow::showHelpIndex() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Everywhere Help"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *view = new QTextBrowser;
    view->setOpenLinks(false);
    view->setHtml(QStringLiteral(
        "<h2>Everywhere</h2><p>Type in the search box to find files and folders by name. Results update as you type.</p>"
        "<ul><li><a href=\"syntax\">Search syntax</a>: operators, modifiers and functions</li>"
        "<li><a href=\"regex\">Regular expression syntax</a></li>"
        "<li><a href=\"keys\">Keyboard shortcuts</a>: every command with its keys (change them in Options > Keys)</li>"
        "<li><a href=\"cli\">Command line options</a></li>"
        "<li><a href=\"info\">Troubleshooting information</a></li>"
        "<li><a href=\"web\">The project page on GitHub</a>: updates and bug reports</li></ul>"
        "<p>Everywhere follows Everything's menus, search language and settings files; Tools > Import Everything Settings reads its files.</p>"));
    connect(view, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
        const QString what = url.toString();
        if (what == QLatin1String("syntax")) showSearchSyntax();
        else if (what == QLatin1String("regex")) showRegexSyntax();
        else if (what == QLatin1String("keys")) showShortcutHelp();
        else if (what == QLatin1String("cli")) showCommandLineHelp();
        else if (what == QLatin1String("info")) showTroubleshooting();
        else if (what == QLatin1String("web")) QDesktopServices::openUrl(projectUrl(QString()));
    });
    layout->addWidget(view);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(560, 420);
    dialog.exec();
}

void MainWindow::showSearchSyntax() {
    showReference(QStringLiteral("Search Syntax"), QStringLiteral(
        "<h3>Combining</h3><table cellpadding=3>"
        "<tr><td><code>a b</code></td><td>both words (AND)</td></tr>"
        "<tr><td><code>a|b</code></td><td>either word (OR)</td></tr>"
        "<tr><td><code>!a</code></td><td>not a</td></tr>"
        "<tr><td><code>&lt;a|b&gt; c</code></td><td>group</td></tr>"
        "<tr><td><code>\"a b\"</code></td><td>the words together, in this order</td></tr>"
        "<tr><td><code>*</code> <code>?</code></td><td>any run of characters, any one character</td></tr></table>"
        "<h3>Modifiers</h3><table cellpadding=3>"
        "<tr><td><code>case:</code> <code>nocase:</code></td><td>match case or not</td></tr>"
        "<tr><td><code>ww:</code> <code>wholeword:</code></td><td>whole words only</td></tr>"
        "<tr><td><code>path:</code> <code>nopath:</code></td><td>match the full path or the name only</td></tr>"
        "<tr><td><code>regex:</code> <code>noregex:</code></td><td>regular expressions or plain text</td></tr>"
        "<tr><td><code>diacritics:</code> <code>nodiacritics:</code></td><td>match accents or not</td></tr></table>"
        "<h3>Functions</h3><table cellpadding=3>"
        "<tr><td><code>size:&gt;1mb</code></td><td>size, with kb, mb, gb</td></tr>"
        "<tr><td><code>dm:today</code> <code>dc:</code> <code>da:</code></td><td>date modified, created, accessed</td></tr>"
        "<tr><td><code>ext:jpg;png</code></td><td>extensions</td></tr>"
        "<tr><td><code>attrib:h</code></td><td>attributes</td></tr>"
        "<tr><td><code>parent:/home/me</code></td><td>files directly inside a folder</td></tr>"
        "<tr><td><code>content:text</code></td><td>text inside files</td></tr>"
        "<tr><td><code>dupe:</code> <code>empty:</code></td><td>duplicates, empty folders</td></tr>"
        "<tr><td><code>len:&gt;100</code></td><td>name length</td></tr></table>"
        "<p>The language follows Everything's. Filters and bookmarks can add macros such as <code>audio:</code>.</p>"));
}

void MainWindow::showRegexSyntax() {
    showReference(QStringLiteral("Regular Expression Syntax"), QStringLiteral(
        "<p>Start the search with <code>regex:</code>, or turn on Regular Expressions in the Search menu. "
        "The syntax is that of the Rust <code>regex</code> crate: no backreferences or look-around.</p><table cellpadding=3>"
        "<tr><td><code>.</code></td><td>any character</td></tr>"
        "<tr><td><code>^</code> <code>$</code></td><td>start and end of the name</td></tr>"
        "<tr><td><code>[abc]</code> <code>[a-z]</code> <code>[^a]</code></td><td>a set of characters</td></tr>"
        "<tr><td><code>\\d</code> <code>\\w</code> <code>\\s</code></td><td>digit, word character, space</td></tr>"
        "<tr><td><code>*</code> <code>+</code> <code>?</code> <code>{2,4}</code></td><td>repeat</td></tr>"
        "<tr><td><code>a|b</code> <code>(ab)+</code></td><td>either, group</td></tr>"
        "<tr><td><code>(?i)</code></td><td>ignore case from here</td></tr></table>"));
}

QString MainWindow::troubleshootingText() const {
    QStringList lines;
    lines << QStringLiteral("Everywhere GUI: %1").arg(QCoreApplication::applicationFilePath());
    lines << QStringLiteral("Qt: %1 (%2)").arg(QString::fromLatin1(qVersion()), QGuiApplication::platformName());
    lines << QStringLiteral("Service socket: %1").arg(m_socketPath.isEmpty() ? QStringLiteral("(default)") : m_socketPath);
    lines << QStringLiteral("Service: %1").arg(m_serviceDown ? QStringLiteral("not answering") : QStringLiteral("answering"));
    lines << QStringLiteral("Index version: %1").arg(m_model->version());
    lines << QStringLiteral("Results: %1").arg(m_model->rowCount());
    lines << QStringLiteral("Tabs: %1").arg(m_states.size());
    lines << QStringLiteral("Settings: %1").arg(AppSettings().fileName());
    lines << QStringLiteral("Thumbnail cache: %1").arg(Thumbnails::cacheFolder());
    return lines.join(QLatin1Char('\n'));
}

void MainWindow::showTroubleshooting() {
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Troubleshooting Information"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit;
    setSpokenName(text, QStringLiteral("Troubleshooting Information"));
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setPlainText(troubleshootingText());
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton *copy = buttons->addButton(QStringLiteral("Copy"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, &dialog, [text] { QApplication::clipboard()->setText(text->toPlainText()); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(640, 320);
    dialog.exec();
}

void MainWindow::showCommandLineHelp() {
    // The program's own help text, so the list cannot drift from what it accepts.
    QProcess p;
    p.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--help")});
    p.waitForFinished(5000);
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Command Line Options"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit;
    setSpokenName(text, QStringLiteral("Command Line Options"));
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setPlainText(QString::fromLocal8Bit(p.readAllStandardOutput()));
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(760, 560);
    dialog.exec();
}

void MainWindow::closeTab(int index) {
    if (index < 0 || index >= m_states.size()) return;
    saveTabState();
    rememberClosedTab(m_states[index]);
    if (m_states.size() == 1 && m_panes.size() > 1) {
        // The last tab of a pane in a split view closes the pane.
        closePane(false);
        return;
    }
    if (m_states.size() == 1 && m_options.tabsCloseWindowWithLast) {
        close();
        return;
    }
    if (m_states.size() == 1) {
        // The last tab is cleared rather than closed.
        TabState t;
        t.sortColumn = m_options.sortColumn;
        t.sortOrder = m_options.sortOrder;
        applyHome(t);
        m_states[0] = t;
        loadTabState(0);
        runSearch();
        return;
    }
    saveTabState();
    m_switching = true;
    m_states.removeAt(index);
    m_tabs->removeTab(index);
    m_currentTab = m_tabs->currentIndex();
    m_switching = false;
    loadTabState(m_currentTab);
    updateTabBarVisible();
    runSearch();
}

void MainWindow::updatePreview() {
    const QModelIndex current = m_view->currentIndex();
    if (!current.isValid() || !hasSelection()) {
        m_preview->preview(nullptr);
        m_previewTries = 0;
        return;
    }
    if (const ev::Row *row = m_model->row(current.row())) {
        m_preview->setReadFiles(previewsFiles() && !m_noPreview.color(ev::decodePath(row->path), row->isDir()).isValid());
        m_preview->preview(row, searchQuery(), requestFlags(), matchOptionBits() | searchRuleBits());
        m_previewTries = 0;
    } else if (++m_previewTries < 20) {
        m_previewTimer.start();  // the row is being fetched
    }
}

// The file in the preview was written to or replaced. Once a second for one that is written to all the time.
void MainWindow::previewIfChanged() {
    if (!m_preview->isVisible() || m_previewTimer.isActive() || m_previewAgain.isActive() || !hasSelection()) return;
    const ev::Row *row = m_model->loadedRow(m_view->currentIndex().row());
    if (row && m_preview->isOutdated(*row)) m_previewAgain.start();
}

bool MainWindow::applyCommandLine(const CommandLine &r, QString *error) {
    QString problem;
    int sortColumn = -1, sortOrder = -1;
    if (r.hasSort && !CommandLine::sortFor(r.sort, &sortColumn, &sortOrder)) problem = QStringLiteral("cannot sort by `%1`").arg(r.sort);
    int filter = -1;
    if (r.hasFilter) {
        for (int i = 0; i < m_filter->count(); ++i)
            if (m_filter->itemText(i).compare(r.filter, Qt::CaseInsensitive) == 0) filter = i;
        if (filter < 0 && problem.isEmpty()) problem = QStringLiteral("no filter called `%1`").arg(r.filter);
    }
    const int previousTab = m_currentTab;
    // A second or third sort asked for by this launch starts without an order from the one before.
    m_secondarySortDescending = m_tertiarySortDescending = -1;
    if (r.newTab) {
        newTab();
    } else {
        saveTabState();
    }
    TabState &t = m_states[m_currentTab];
    auto set = [](bool &flag, int how) {
        if (how) flag = how == 1;
    };
    set(t.matchCase, r.matchCase);
    set(t.wholeWord, r.wholeWord);
    set(t.matchPath, r.matchPath);
    set(t.regex, r.regex);
    if (r.hasSearch) t.query = r.search;
    if (filter >= 0) t.filter = filter;
    if (sortColumn >= 0) {
        t.sortColumn = sortColumn;
        t.sortOrder = sortOrder >= 0 ? sortOrder
                                     : (CommandLine::sortDescendingByDefault(sortColumn) ? Qt::DescendingOrder : Qt::AscendingOrder);
    }
    // Matching rules and the order of the sort.
    for (const QString &a : r.actions) {
        const bool off = a.startsWith(QLatin1String("no-"));
        const QString name = off ? a.mid(3) : a;
        int bit = 0;
        if (name == QLatin1String("diacritics")) bit = 1;
        else if (name == QLatin1String("prefix")) bit = 2;
        else if (name == QLatin1String("suffix")) bit = 4;
        else if (name == QLatin1String("ignore-punctuation")) bit = 8;
        else if (name == QLatin1String("ignore-whitespace")) bit = 16;
        if (bit) t.matchOptions = off ? (t.matchOptions & ~bit) : (t.matchOptions | bit);
        if (a == QLatin1String("sort-ascending")) t.sortOrder = Qt::AscendingOrder;
        if (a == QLatin1String("sort-descending")) t.sortOrder = Qt::DescendingOrder;
    }
    loadTabState(m_currentTab);
    applyActions(r.actions);
    // -new-tab-position: where the tab this launch opened goes, by zero-based index.
    if (r.newTab) {
        for (const QString &a : r.actions) {
            if (!a.startsWith(QLatin1String("new-tab-position="))) continue;
            const int at = a.section(QLatin1Char('='), 1).toInt();
            if (at >= 0 && at < m_tabs->count() && m_currentTab != at) m_tabs->moveTab(m_currentTab, at);
            break;
        }
    }
    // -details, -thumbnails and -thumbnail-size (in pixels, 32 to 256).
    if (r.view == 0) {
        setThumbnailSize(0);
    } else if (r.view == 1 || r.thumbnailSize > 0) {
        int size = m_options.thumbnailSize > 0 ? m_options.thumbnailSize : m_options.lastThumbnailSize;
        if (r.thumbnailSize > 0) size = r.thumbnailSize;
        if (r.view == 1 || m_options.thumbnailSize > 0) setThumbnailSize(size);
    }
    runSearch();
    // A launch that opened a tab goes to it, unless the options say to stay where we were.
    if (r.newTab && !m_options.switchToNewTabs && previousTab != m_currentTab && previousTab < m_tabs->count()) m_tabs->setCurrentIndex(previousTab);
    if (error) *error = problem;
    return problem.isEmpty();
}

// Tools > Run History: the files opened from the program, most recently run first, with their run counts and dates,
// in a tab of their own (Set Run Count in the File menu changes or forgets one).
// Index > Index Journal: a window of its own with the changes the service saw. One window at a time.
void MainWindow::showIndexJournal() {
    if (m_journalDialog) {
        m_journalDialog->raise();
        m_journalDialog->activateWindow();
        return;
    }
    m_journalDialog = new IndexJournalDialog(m_socketPath, this);
    m_journalDialog->setAttribute(Qt::WA_DeleteOnClose);
    m_journalDialog->show();
}

// Tools > Run History: a window of its own that lists the files opened from the program. The service has them.
void MainWindow::connectEtpDialog() {
    QDialog dialog(this); dialog.setWindowTitle(QStringLiteral("Connect to ETP Server")); dialog.setObjectName(QStringLiteral("connectEtpDialog"));
    auto *form = new QFormLayout(&dialog);
    auto *host = new QLineEdit(m_model->remoteSettings().host); host->setObjectName(QStringLiteral("etpHost"));
    auto *port = new QSpinBox; port->setRange(1, 65535); port->setValue(m_model->remoteSettings().port); port->setObjectName(QStringLiteral("etpPort"));
    if (m_pendingIndexBookmark && m_pendingIndexBookmark->etp) {
        const QString saved = m_pendingIndexBookmark->etpHost;
        const QUrl server(saved.contains(QStringLiteral("://")) ? saved : QStringLiteral("ftp://") + saved);
        host->setText(server.host()); port->setValue(server.port(21));
    }
    auto *user = new QLineEdit; user->setObjectName(QStringLiteral("etpUser"));
    auto *password = new QLineEdit; password->setEchoMode(QLineEdit::Password); password->setObjectName(QStringLiteral("etpPassword"));
    auto *links = new QComboBox; links->addItem(QStringLiteral("ftp://host/C:")); links->addItem(QStringLiteral("C:")); links->addItem(QStringLiteral("\\\\Server\\C")); links->addItem(QStringLiteral("\\\\Server\\C$")); links->setObjectName(QStringLiteral("etpLinks"));
    links->setCurrentIndex(m_etpLinkType);
    form->addRow(QStringLiteral("&Host:"), host); form->addRow(QStringLiteral("&Port:"), port); form->addRow(QStringLiteral("&Username:"), user); form->addRow(QStringLiteral("Pass&word:"), password); form->addRow(QStringLiteral("&Link type:"), links);
    Tooltips::set(host, QStringLiteral("The ETP server hostname or IP address."), QStringLiteral("etp/host"), 1000);
    Tooltips::set(port, QStringLiteral("The ETP server control port."), QStringLiteral("etp/port"), 1001);
    Tooltips::set(user, QStringLiteral("Leave blank for anonymous login."), QStringLiteral("etp/user"), 1002);
    Tooltips::set(password, QStringLiteral("Used only for this connection and not saved in settings."), QStringLiteral("etp/password"), 1003);
    Tooltips::set(links, QStringLiteral("How results link to their files: FTP links to the server, the server's own paths for drives that are the same here, or the server's Windows shares."), QStringLiteral("etp/links"), 1004);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); form->addRow(buttons);
    buttons->button(QDialogButtonBox::Ok)->setEnabled(!host->text().trimmed().isEmpty());
    connect(host, &QLineEdit::textChanged, &dialog, [=](const QString &text) { buttons->button(QDialogButtonBox::Ok)->setEnabled(!text.trimmed().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept); connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) { m_pendingIndexBookmark.reset(); return; }
    m_etpLinkType = links->currentIndex();
    EtpConnection settings{host->text().trimmed(), user->text(), password->text(), quint16(port->value()), m_etpLinkType};
    m_connectEtpAction->setEnabled(false); setStatus(I18n::text("Connecting to the ETP server..."), false); m_model->connectEtp(settings);
}

bool MainWindow::connectEtpTo(const QString &spec) {
    const QUrl server(QStringLiteral("ftp://") + spec);
    if (!server.isValid() || server.host().isEmpty()) {
        setStatus(I18n::text("Not an ETP server: %1").arg(spec), true);
        return false;
    }
    m_connectEtpAction->setEnabled(false);
    setStatus(I18n::text("Connecting to the ETP server..."), false);
    m_model->connectEtp({server.host(), server.userName(), server.password(), quint16(server.port(21)), m_etpLinkType});
    return true;
}

void MainWindow::showRunHistory() {
    QList<RunHistoryDialog::Entry> entries;
    QString error;
    if (!RunHistoryDialog::load(m_socketPath, &entries, &error)) {
        QMessageBox::warning(this, I18n::name("&Run History..."), error);
        return;
    }
    auto *dialog = new RunHistoryDialog(m_socketPath, entries, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this] { refreshKeepingSelection(); });
    dialog->show();
}

void MainWindow::openFileListEditor() {
    auto *editor = new FileListEditor(this);
    editor->setAttribute(Qt::WA_DeleteOnClose);
    editor->show();
}

void MainWindow::showDebugConsole() {
    auto *console = new DebugConsole(this);
    console->setAttribute(Qt::WA_DeleteOnClose);
    console->show();
}

void MainWindow::startDebugLogging() {
#ifdef Q_OS_WIN
    const QString folder = QDir::tempPath();
#else
    // Not in /tmp, where every account could read what was searched for, or put a link in its place.
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(folder);
#endif
    const QString path = folder + QStringLiteral("/Everywhere Debug Log.txt");
    if (!DebugLog::startLogging(path)) {
        setStatus(I18n::text("Could not write %1").arg(ResultModel::displayPath(path)), true);
        return;
    }
    m_startLogAction->setEnabled(false);
    m_stopLogAction->setEnabled(true);
    setStatus(I18n::text("Writing the debug log to %1").arg(ResultModel::displayPath(path)), false);
}

void MainWindow::stopDebugLogging() {
    const QString path = DebugLog::logPath();
    DebugLog::stopLogging();
    m_startLogAction->setEnabled(true);
    m_stopLogAction->setEnabled(false);
    if (!path.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

QString MainWindow::statisticsText() const {
    quint64 entries = 0, version = 0;
    QString error;
    ev::Client client(m_socketPath);
    const bool ok = client.status(&entries, &version, &error);
    QStringList lines;
    lines << QStringLiteral("Index");
    lines << QStringLiteral("Service socket:\t%1").arg(m_socketPath.isEmpty() ? QStringLiteral("(default)") : m_socketPath);
    lines << QStringLiteral("Total item count:\t%1").arg(ok ? QLocale().toString(entries) : QStringLiteral("(%1)").arg(error));
    lines << QStringLiteral("Index version:\t%1").arg(ok ? QString::number(version) : QString());
    lines << QStringLiteral("File list:\t%1").arg(m_fileListPath.isEmpty() ? QStringLiteral("none") : m_fileListPath);
    lines << QString();
    lines << QStringLiteral("This window");
    lines << QStringLiteral("Results:\t%1").arg(m_model->rowCount());
    lines << QStringLiteral("Tabs:\t%1").arg(m_states.size());
    lines << QStringLiteral("Filters:\t%1").arg(m_options.filters.size());
    lines << QStringLiteral("Search history:\t%1").arg(m_history.size());
    lines << QStringLiteral("Closed tabs kept:\t%1").arg(m_closedTabs.size());
    lines << QStringLiteral("Undo steps:\t%1").arg(m_undo.size());
    lines << QStringLiteral("Result omissions:\t%1").arg(m_omit ? QStringLiteral("on") : QStringLiteral("off"));
    lines << QStringLiteral("Settings:\t%1").arg(AppSettings().fileName());
    lines << QStringLiteral("Thumbnail cache:\t%1").arg(Thumbnails::cacheFolder());
    if (m_fileListPath.isEmpty()) lines << QString() << IndexJournalDialog::statistics(m_socketPath);
    return lines.join(QLatin1Char('\n'));
}

void MainWindow::showStatistics() {
    StatisticsDialog dialog(statisticsText(), this);
    dialog.exec();
}

// Tools > Import and Export Settings: the settings (not the history, filters and bookmarks) to an ini file and back,
// or reset; or Everything's own files.
void MainWindow::importExportSettings() {
    SettingsTransferDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto action = dialog.action();
    if (action == SettingsTransferDialog::ImportEverything) { importEverything(); return; }
    const int changed = action == SettingsTransferDialog::Export ? SettingsTransferDialog::exportTo(dialog.selectedPath()) :
                        action == SettingsTransferDialog::Import ? SettingsTransferDialog::importFrom(dialog.selectedPath()) : SettingsTransferDialog::reset();
    if (changed < 0) {
        setStatus(I18n::text("Settings could not be transferred. Check the selected path and permissions."), true);
        QMessageBox::warning(this, I18n::name("Import and Export &Settings..."), I18n::text("Settings could not be transferred. Check the selected path and permissions."));
        return;
    }
    if (action != SettingsTransferDialog::Export) {
        const Options loaded = Options::load();
        if (loaded.language != m_options.language) I18n::install(*qApp, loaded.language);
        applyOptions(loaded);
    }
    const QString verb = action == SettingsTransferDialog::Export ? I18n::text("Exported to %1").arg(QDir::toNativeSeparators(dialog.selectedPath())) : action == SettingsTransferDialog::Import ? I18n::text("Settings imported: %1") : I18n::text("Settings reset: %1");
    setStatus(action == SettingsTransferDialog::Export ? verb : verb.arg(changed), false);
}

void MainWindow::showRecentChanges() {
    // The files the service's index has added or changed since it was read, newest first, in a tab of their own.
    if (!m_options.columns.contains(ResultModel::RecentlyChanged)) {
        Options o = m_options;
        o.columns.append(ResultModel::RecentlyChanged);
        keepOptions(o);
    }
    newTab();
    m_states[m_currentTab].sortColumn = ResultModel::RecentlyChanged;
    m_states[m_currentTab].sortOrder = Qt::DescendingOrder;
    loadTabState(m_currentTab);
    setQuery(QStringLiteral("rc:>=2000 file:"));
    runSearch();
}

void MainWindow::sortBy(int column) {
    m_randomOrder = false;
    if (!m_thenSort.isEmpty()) {
        m_thenSort.clear();  // a sort chosen from the menu or the header replaces an advanced one
        applySortOptions();
    }
    m_sortColumn = column;
    const bool dates = column == ResultModel::Modified || column == ResultModel::Created || column == ResultModel::RecentlyChanged;
    const bool bigFirst = (column == ResultModel::Size && m_options.sizeLargestFirst) || (dates && m_options.dateNewestFirst);
    m_sortOrder = bigFirst ? Qt::DescendingOrder : Qt::AscendingOrder;
    m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    refreshKeepingSelection();
}

// Text size: the Options' "larger text", one point at a time, kept.
void MainWindow::changeTextSize(int delta) {
    Options o = m_options;
    o.fontOffset = delta == 0 ? 0 : qBound(-4, o.fontOffset + delta, 12);
    keepOptions(o);
}

void MainWindow::copyFilesToClipboard() {
    const QStringList paths = actionPaths();
    if (!paths.isEmpty()) copyPathsToClipboard(paths);
}

void MainWindow::copyPathsToClipboard(const QStringList &paths) {
#ifdef Q_OS_WIN
    // Explorer's own clipboard format: the shell copy engine handles the paste, including the
    // native " - Copy" names, progress, confirmations and undo.
    QString clipboardError;
    if (WindowsClipboard::copyFiles(paths, false, &clipboardError)) return;
#endif
    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const QString &path : paths) urls << Files::url(path);
    mime->setUrls(urls);
    mime->setText(Files::shown(paths.join(QLatin1Char('\n'))));
    QApplication::clipboard()->setMimeData(mime);
}

bool MainWindow::renameFile(const QString &path, const QString &newName, QString *error) {
    const QString name = newName.trimmed();
#ifdef Q_OS_WIN
    // (A name with a colon would be a stream of another file, one with a backslash in another folder.)
    const bool odd = std::any_of(name.begin(), name.end(), [](QChar c) { return c < QChar(u' ') || QStringView(u"\\/:*?\"<>|").contains(c); });
#else
    const bool odd = name.contains(QLatin1Char('/'));
#endif
    if (name.isEmpty() || odd || name == QLatin1String(".") || name == QLatin1String("..")) {
        *error = QStringLiteral("That is not a file name.");
        return false;
    }
    if (const QString silent = SlowReads::silent({path}); !silent.isEmpty()) {
        *error = QStringLiteral("%1 does not answer").arg(silent);
        return false;
    }
    const QFileInfo info(path);
    const QString target = info.absolutePath() + QLatin1Char('/') + name;
#ifdef Q_OS_WIN
    const bool sameFile = target.compare(path, Qt::CaseInsensitive) == 0;  // only large and small letters change
#else
    const bool sameFile = false;
#endif
    if (!sameFile && Files::exists(target)) {
        *error = QStringLiteral("%1 already exists.").arg(name);
        return false;
    }
    if (!Files::rename(path, target)) {
        *error = I18n::text("Could not rename: %1").arg(Files::shown(info.fileName()));
        return false;
    }
    return true;
}

int MainWindow::deleteFiles(const QStringList &paths, bool permanently, QString *error, QList<QPair<QString, QString>> *trashed, QWidget *window) {
    int done = 0;
    QString gone;
    QStringList failed;
    LongAction progress(window, permanently ? I18n::text("Deleting...") : I18n::text("Moving to the trash..."), paths.size());
    for (const QString &path : paths) {
        if (!progress.next()) break;
        const QFileInfo info(path);
        // It went with a folder that was among them, or something else took it: the others are deleted all the same.
        if (!Files::exists(path) && !info.isSymLink()) {
            if (gone.isEmpty()) gone = info.fileName();
            continue;
        }
        bool ok = false;
        QString where;
        if (!permanently) {
            ok = Files::trash(path, &where);
            if (ok && trashed && !where.isEmpty()) trashed->append({path, where});
        }
        else ok = Files::remove(path);
        // One that cannot be deleted does not keep the others from it.
        if (ok) ++done;
        else failed << Files::shown(info.fileName());
    }
    if (done == 0 && failed.isEmpty() && !gone.isEmpty()) failed << Files::shown(gone);
    const QString what = permanently ? I18n::text("Could not delete: %1") : I18n::text("Could not move to the trash: %1");
    if (failed.size() == 1) *error = what.arg(failed.first());
    else if (!failed.isEmpty()) *error = what.arg(QStringLiteral("%1 / %2\n%3").arg(failed.size()).arg(paths.size()).arg(Behavior::few(failed, QStringLiteral("\n"))));
    return done;
}

int MainWindow::renameMany(const QStringList &paths, const QStringList &names, QString *error) {
    if (paths.size() != names.size()) {
        *error = I18n::text("There must be as many names as files.");
        return 0;
    }
    QStringList failed;
    const int renamed = renameTogether(paths, names, &failed);
    if (failed.size() == 1) *error = I18n::text("Could not rename: %1").arg(failed.first());
    else if (!failed.isEmpty()) *error = I18n::text("Could not rename: %1").arg(QStringLiteral("%1 / %2\n%3").arg(failed.size()).arg(paths.size()).arg(Behavior::few(failed, QStringLiteral("\n"))));
    return renamed;
}

// Renames files in their folders, one name each, and notes it for Undo. A name that another of them has is free once that
// one is renamed, also in a circle. One that cannot be renamed keeps its name and is among the `failed`; the others go on.
int MainWindow::renameTogether(const QStringList &paths, const QStringList &names, QStringList *failed) {
    struct Item {
        QString old, from, to;  // `from` is where it is now
        bool settled = false;
    };
    QList<Item> items;
    QHash<QString, int> at;       // the item that has this path
    QHash<QString, int> waiting;  // the item that waits for this path
    for (int i = 0; i < paths.size(); ++i) {
        const QString name = names[i].trimmed(), old = QFileInfo(paths[i]).fileName();
        // (A list can have a file twice.)
        if (name.isEmpty() || name == old || at.contains(paths[i])) continue;
        at.insert(paths[i], i);
        if (name.contains(QLatin1Char('/')) || name == QLatin1String(".") || name == QLatin1String("..")) {
            *failed << QStringLiteral("%1 (%2 is not a file name)").arg(Files::shown(old), Files::shown(name));
            continue;
        }
        items.append({paths[i], paths[i], QFileInfo(paths[i]).absolutePath() + QLatin1Char('/') + name});
    }
    if (items.isEmpty()) return 0;
    if (const QString silent = SlowReads::silent({items.first().from}); !silent.isEmpty()) {
        *failed << QStringLiteral("%1 (%2 does not answer)").arg(Files::shown(QFileInfo(items.first().from).fileName()), silent);
        return 0;
    }
    // What is in a folder before the folder, whose new name would change their paths.
    std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.from.count(QLatin1Char('/')) > b.from.count(QLatin1Char('/')); });
    at.clear();  // some were left out, and the order is another
    for (int i = 0; i < items.size(); ++i) at.insert(items[i].from, i);
    QList<QPair<QString, QString>> done;
    int renamed = 0;
    LongAction progress(this, I18n::text("Renaming..."), items.size());
    // Renames one, then the one that waited for its name, and so on. False when it ended with one that could not be.
    const auto follow = [&](int i) {
        while (true) {
            Item &item = items[i];
            const QString from = item.from;
            const bool taken = Files::taken(item.to);
            if (const auto other = at.constFind(item.to); taken && other != at.cend() && !items[*other].settled && !waiting.contains(item.to)) {
                waiting.insert(item.to, i);
                return true;
            }
            const bool ok = !taken && Files::rename(from, item.to);
            item.settled = true;
            if (ok) {
                done.append({from, item.to});
                item.from = item.to;
                ++renamed;
            } else {
                *failed << (taken ? QStringLiteral("%1 (%2 already exists)").arg(Files::shown(QFileInfo(from).fileName()), Files::shown(QFileInfo(item.to).fileName())) : Files::shown(QFileInfo(from).fileName()));
            }
            const auto next = waiting.constFind(from);
            if (next == waiting.cend()) return ok;
            i = *next;
            waiting.erase(next);
        }
    };
    const auto depth = [&](qsizetype i) { return items[i].to.count(QLatin1Char('/')); };
    bool on = true;
    for (int first = 0, end = 0; on && first < items.size(); first = end) {
        while (end < items.size() && depth(end) == depth(first)) ++end;
        for (int i = first; i < end && on; ++i)
            if ((on = progress.next())) follow(i);
        // What still waits does so in circles: one of each gets another name for a moment.
        for (int k = first; k < end && on; ++k) {
            if (items[k].settled) continue;
            QList<int> circle{k};
            for (int member = at.value(items[k].to); member != k; member = at.value(items[member].to)) circle << member;
            const QString was = items[k].from;
            QString aside;
            for (int n = 0; aside.isEmpty() || Files::taken(aside); ++n) aside = QStringLiteral("%1/.everywhere-rename-%2-%3").arg(QFileInfo(was).absolutePath()).arg(QCoreApplication::applicationPid()).arg(n);
            const qsizetype before = done.size(), failures = failed->size();
            const int count = renamed, next = waiting.take(was);
            if (Files::rename(was, aside)) {
                done.append({was, aside});
                items[k].from = aside;
                follow(next);
                if (failed->size() == failures) continue;
            }
            // Something came between: all of the circle get the names back that they had.
            QStringList names;
            for (int member : std::as_const(circle)) {
                items[member].settled = true;
                names << Files::shown(QFileInfo(items[member].old).fileName());
            }
            while (done.size() > before) {
                const auto [from, to] = done.last();
                if (!Files::rename(to, from)) break;  // it stays in what can be undone
                done.removeLast();
            }
            renamed = count;
            *failed = failed->mid(0, failures) + names;
        }
    }
    if (!done.isEmpty()) pushUndo(QStringLiteral("rename"), true, done);
    return renamed;
}

void MainWindow::renameSelected() {
    if (m_model->isRemote()) return;
    const ev::Ranges chosen = selectedRanges();
    if (m_targetActive ? m_targetRows.size() > 1 : chosen.size() > 1 || (chosen.size() == 1 && chosen[0].second > chosen[0].first)) {
        const QList<ev::Row> many = actionRows(100000);
        if (many.isEmpty()) return;
        // One name per line, in the order of the list; change the ones that should change.
        QStringList paths, names;
        for (const ev::Row &r : many) {
            paths << ev::decodePath(r.path);
            names << ev::decodePath(r.name());
        }
        QDialog dialog(this);
        dialog.setWindowTitle(QStringLiteral("Rename %1 Files").arg(paths.size()));
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(I18n::text("One new name per line, in the same order. Lines left alone keep their names.")));
        auto *edit = new QPlainTextEdit(names.join(QLatin1Char('\n')));
        setSpokenName(edit, QStringLiteral("New name"));
        edit->setLineWrapMode(QPlainTextEdit::NoWrap);
        layout->addWidget(edit);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.resize(520, 420);
        if (dialog.exec() != QDialog::Accepted) return;
        QString error;
        const int renamed = renameMany(paths, edit->toPlainText().split(QLatin1Char('\n')), &error);
        if (!error.isEmpty()) QMessageBox::warning(this, I18n::name("Rena&me"), error);
        else setStatus(I18n::text("Renamed: %1").arg(renamed), false);
        QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
        return;
    }
    // The one that is selected, which need not be the current one (Ctrl and a click took that out). Copied: the list can
    // change while the dialog is open.
    ev::Row row;
    if (m_targetActive || !chosen.isEmpty()) {
        const QList<ev::Row> one = actionRows(1);
        if (one.isEmpty()) return;
        row = one.first();
    } else {
        const QModelIndex at = m_view->currentIndex();
        const ev::Row *current = at.isValid() ? m_model->row(at.row()) : nullptr;
        if (!current) return;
        row = *current;
    }
    if (!m_targetActive && renameInPlace(row)) return;
    const QString path = ev::decodePath(row.path);
    const QString old = ev::decodePath(row.name());
    QInputDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Rename"));
    dialog.setLabelText(QStringLiteral("New name"));
    dialog.setTextValue(old);
    dialog.setModal(true);  // (exec() does not make one modal that is up already)
    dialog.show();
    if (auto *edit = dialog.findChild<QLineEdit *>()) {
        // The name without its extension is what is selected, unless the extension should be too. Set once the dialog
        // is up: showing a QInputDialog (exec shows it again) selects all of its text.
        const int dot = old.lastIndexOf(QLatin1Char('.'));
        const int length = (!m_options.selectExtensionWhenRenaming && dot > 0 && !row.isDir()) ? dot : static_cast<int>(old.size());
        QTimer::singleShot(0, edit, [edit, length] { edit->setSelection(0, length); });
    }
    if (dialog.exec() != QDialog::Accepted) return;
    const QString name = dialog.textValue();
    if (name.isEmpty() || name == old) return;
    QString error;
    if (!renameFile(path, name, &error)) {
        QMessageBox::warning(this, I18n::name("Rena&me"), error);
        return;
    }
    pushUndo(QStringLiteral("rename"), true, {{path, QFileInfo(path).absolutePath() + QLatin1Char('/') + name.trimmed()}});
    // The index learns of it in a moment; the list is asked again meanwhile.
    QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
}

void MainWindow::deleteSelected(bool permanently) {
    const QStringList paths = actionPaths();
    if (paths.isEmpty()) return;
    const QString what = paths.size() == 1 ? QFileInfo(paths[0]).fileName() : QStringLiteral("%L1 items").arg(paths.size());
    const QString question = permanently ? QStringLiteral("Delete %1 permanently? This cannot be undone.").arg(what)
                                         : QStringLiteral("Move %1 to the trash?").arg(what);
    // What goes to the trash comes back with Undo: nothing is asked, as in Everything. For good is another matter.
    bool ask = permanently;
#ifdef Q_OS_WIN
    if (permanently && !Files::standIn && Files::systemDelete(paths, static_cast<quintptr>(winId()))) {
        QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
        return;
    }
    if (!permanently) ask = !Files::standIn && Files::asksBeforeTrash();
#endif
    if (ask && QMessageBox::question(this, QStringLiteral("Everywhere"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    QString error;
    QList<QPair<QString, QString>> trashed;
    deleteFiles(paths, permanently, &error, &trashed, this);
    if (!trashed.isEmpty()) pushUndo(QStringLiteral("move to the trash"), true, trashed, true);
    if (!error.isEmpty()) QMessageBox::warning(this, QStringLiteral("Everywhere"), error);
    QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
}

void MainWindow::exportDialog() {
    ResultsExport::Dialog dialog(this, QStringLiteral("Export Result List"), hasSelection());
    const QString path = dialog.ask();
    if (path.isEmpty()) return;
    QString error;
    if (!exportResults(path, &error, dialog.format(), dialog.selectionOnly())) QMessageBox::warning(this, I18n::name("&Export..."), error);
    else setStatus(I18n::text("Exported to %1").arg(QFileInfo(path).fileName()));
}

bool MainWindow::exportResults(const QString &path, QString *error, ResultsExport::Format format, bool selectionOnly) {
    bool again = false;
    for (int i = 0; i < 5; ++i) {
        again = false;
        error->clear();
        if (exportOnce(path, error, format, selectionOnly, &again)) return true;
        if (!again) return false;
    }
    *error = QStringLiteral("Results changed during export. Please retry.");
    return false;
}

bool MainWindow::exportOnce(const QString &path, QString *error, ResultsExport::Format format, bool selectionOnly, bool *again) {
    if (format == ResultsExport::Format::Auto) format = ResultsExport::formatForPath(path);
    const bool efu = format == ResultsExport::Format::Efu;
    const QList<int> columns = efu ? QList<int>{ResultModel::Name, ResultModel::Size, ResultModel::Modified, ResultModel::Created, ResultModel::Attributes} : visibleColumns();
    QStringList titles;
    for (int column : columns) titles << ResultModel::columnTitle(column);
    if (efu) titles[0] = QStringLiteral("Filename");
    const ev::Ranges selection = selectedRanges();
    if (selectionOnly && selection.isEmpty()) { *error = QStringLiteral("No items are selected."); return false; }
    ev::Client client(m_socketPath);
    if (m_model->isRemote() && !client.connectEtp(m_model->remoteSettings(), {}, error)) return false;
    if (!m_fileListPath.isEmpty()) {
        QFile list(m_fileListPath);
        if (!list.open(QIODevice::ReadOnly) || list.size() > (256ll << 20)) { *error = QStringLiteral("Cannot read the current file list."); return false; }
        if (!client.fileList(0, ev::encodePath(m_fileListPath), error)) return false;
        while (!list.atEnd()) if (!client.fileList(1, list.read(60 * 1024), error)) return false;
        if (!client.fileList(2, {}, error)) return false;
    }
    // The service may read files for a long time before it answers.
    QProgressDialog progress(QStringLiteral("Exporting..."), QStringLiteral("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(800);
    QElapsedTimer began;
    began.start();
    client.whileWaiting([&] {
        if (!progress.isVisible() && began.elapsed() > 800) progress.show();
        // Not before it is there: it is what keeps this window from being closed under the loop.
        if (progress.isVisible()) QCoreApplication::processEvents();
        return !progress.wasCanceled();
    });
    const auto failed = [&] {
        if (progress.wasCanceled()) *error = QStringLiteral("Canceled.");
        return false;
    };
    const quint8 sort = sortKey();
    ev::Results page;
    // The window's own search, regular expressions carried in it (see `searchQuery`).
    const QString query = (searchFlags() & ev::Regex) ? searchQuery() : fullQuery();
    quint8 flags = requestFlags() & ~ev::KeepSelection;
    for (int column : columns) if (ResultModel::isMediaColumn(column)) flags |= ev::WantProps;
    // The service's maximum for hashes and properties, or more at once.
    const bool columnsApart = !efu && std::any_of(columns.cbegin(), columns.cend(), [](int column) { return ResultModel::hashKind(column) >= 0; });
    const quint32 piece = columnsApart || (flags & ev::WantProps) ? 256 : 4096;
    if (!client.search(query, flags | ev::Fresh, sort, 0, 0, piece, &page, error)) return failed();
    const quint64 version = page.version;
    // The list shown and the one just asked for differ when anything indexed changed in between (on a whole drive, that
    // is all the time): the selected entries are then found by path, as the window's own list names them.
    QSet<QByteArray> selectedPaths;
    const bool byPath = selectionOnly && version != m_model->version();
    if (byPath) {
        QList<ev::Row> shown;
        LongAction reading(this, I18n::text("Reading the selected items..."), page.total);
        if (!m_model->rowsNow(selection, &shown, [&](qsizetype done) { return reading.at(done); })) {
            *error = reading.cancelled() ? QStringLiteral("Canceled.") : QStringLiteral("The selected items could not be read. Refresh the selection and export again.");
            return false;
        }
        for (const ev::Row &row : std::as_const(shown)) selectedPaths.insert(row.path);
    }
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) { *error = output.errorString(); return false; }
    ResultsExport::Writer writer(output, format, titles);
    writer.setFolderSlash(format == ResultsExport::Format::Efu ? m_options.efuFolderSlash
                          : format == ResultsExport::Format::Tsv ? m_options.tsvFolderSlash
                                                                 : format == ResultsExport::Format::Text && m_options.txtFolderSlash);
    progress.setMaximum(static_cast<int>(qMin<quint64>(page.total, INT_MAX)));
    quint64 offset = 0;
    qsizetype within = 0;  // the range of the selection that the row is in or before
    while (true) {
        if (page.version != version) { *again = true; return false; }
        QMap<int, QVector<QByteArray>> hashes;
        if (!efu)
            for (int column : columns)
                if (const int kind = ResultModel::hashKind(column); kind >= 0) {
                    QVector<QByteArray> values;
                    const auto ask = [&] {
                        return ResultModel::isWindowsPropertyColumn(column)
                        ? client.propertyValues(WindowsProperties::nameOf(column), static_cast<quint32>(offset), static_cast<quint32>(page.rows.size()), &values, error)
                        : client.hashes(static_cast<quint8>(kind), static_cast<quint32>(offset), static_cast<quint32>(page.rows.size()), &values, error);
                    };
                    // Many files or large ones take several requests.
                    bool got = ask();
                    while (!got && *error == QLatin1String(ev::NotAllReadError)) got = ask();
                    if (!got) {
                        // The list is gone (the service says so in these words); the hashes it has read are kept.
                        *again = !progress.wasCanceled() && error->endsWith(QLatin1String("; search again"));
                        return failed();
                    }
                    error->clear();
                    hashes.insert(column, values);
                }
        for (int i = 0; i < page.rows.size(); ++i) {
            const quint64 position = offset + static_cast<quint64>(i);
            const ev::Row &row = page.rows[i];
            if (byPath) {
                if (!selectedPaths.contains(row.path)) continue;
            } else if (selectionOnly) {
                while (within < selection.size() && selection[within].second < position) ++within;
                if (within == selection.size() || position < selection[within].first) continue;
            }
            QList<QVariant> values;
            for (int column : columns) {
                QVariant value;
                switch (column) {
                case ResultModel::Name: value = ev::decodePath(efu ? row.path : row.name()); break;
                case ResultModel::Size: if (!row.isDir() || row.size) value = QVariant::fromValue(row.size); break;
                case ResultModel::Modified: if (row.mtime > 0) value = row.mtime; break;
                case ResultModel::Created: if (row.created > 0) value = row.created; break;
                case ResultModel::Accessed: if (row.accessed > 0) value = row.accessed; break;
                case ResultModel::Changed: if (row.changed > 0) value = row.changed; break;
                case ResultModel::RecentlyChanged: if (row.recent > 0) value = row.recent; break;
                case ResultModel::Attributes: value = row.attrs; break;
                default:
                    if (hashes.contains(column)) {
                        const QByteArray bytes = hashes.value(column).value(i);
                        if (ResultModel::isWindowsPropertyColumn(column)) value = ResultModel::propertyValue(bytes);
                        else if (column <= ResultModel::Crc32) { if (!bytes.isEmpty()) value = QString::fromLatin1(bytes.toHex()); }
                        else if (bytes.size() == 8) value = QVariant::fromValue(qFromLittleEndian<quint64>(reinterpret_cast<const uchar *>(bytes.constData())));
                    } else value = ResultModel::rowValue(row, column);
                }
                values << value;
            }
            if (!writer.row(ev::decodePath(row.path), row.isDir(), values)) { *error = output.errorString(); return false; }
        }
        offset += static_cast<quint64>(page.rows.size());
        // On to the next selected row, wherever that is.
        if (selectionOnly && !byPath) {
            while (within < selection.size() && selection[within].second < offset) ++within;
            if (within == selection.size()) break;
            offset = qMax<quint64>(offset, selection[within].first);
        }
        progress.setValue(static_cast<int>(qMin<quint64>(offset, INT_MAX)));
        if (progress.isVisible()) QCoreApplication::processEvents();
        if (progress.wasCanceled()) { *error = QStringLiteral("Canceled."); return false; }
        if (page.rows.isEmpty() || offset >= page.total) break;
        if (offset > UINT_MAX) { *error = QStringLiteral("The result list is too large for this protocol."); return false; }
        ev::Results next;
        if (!client.search(query, flags, sort, 0, static_cast<quint32>(offset), piece, &next, error)) return failed();
        page = std::move(next);
    }
    if (!writer.finish() || !output.commit()) { *error = output.errorString(); return false; }
    return true;
}

void MainWindow::organizeFilters() {
    FiltersDialog dialog(m_options.filters, this);
    if (dialog.exec() != QDialog::Accepted) return;
    Options o = m_options;
    o.filters = dialog.filters();
    keepOptions(o);
}

void MainWindow::showOptionsPage(int page) {
    showOptions()->showPage(page);
}

OptionsDialog *MainWindow::showOptions() {
    // What the search's UI functions change for now is not the options' to keep.
    const auto shown = std::make_shared<Options>(optionsWithoutViewTerms());
    auto *dialog = new OptionsDialog(*shown, m_socketPath, this);
    dialog->setCommands(commands());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &OptionsDialog::indexingModeChosen, this, &MainWindow::indexingModeRequested);
    connect(dialog, &OptionsDialog::backendRestartRequested, this, &MainWindow::backendRestartRequested);    connect(dialog, &OptionsDialog::applied, this, [this, shown](const Options &chosen) {
        // What was changed elsewhere while the dialog was open stays; it has them as they were.
        const Options now = optionsWithoutViewTerms(), before = m_options;
        const Options o = now == *shown ? chosen : now.withChanges(*shown, chosen, true);
        *shown = chosen;
        const bool languageChanged = o.language != m_options.language;
        Options previous = m_options;
        previous.language = o.language;
        if (languageChanged && previous == o)
            m_options.language = o.language;
        else
            applyOptions(o);
        o.save();
        tellOptions(before, o);
        if (languageChanged) I18n::install(*qApp, o.language);
    });
    // Build a translated Options page after Apply returns. Keep the main window and its results in place.
    connect(dialog, &OptionsDialog::languageApplied, dialog, [this, dialog] {
        if (!dialog->isVisible()) return;
        const int page = dialog->currentPage();
        const QRect geometry = dialog->geometry();
        dialog->close();
        auto *translated = showOptions();
        translated->setGeometry(geometry);
        translated->showPage(page);
    }, Qt::QueuedConnection);
    connect(dialog, &OptionsDialog::rebuildRequested, this, [this, dialog] {
        const QString prompt = WindowsStandalone::ownsSocket(m_socketPath)
            ? I18n::text("Rescan the current index?")
            : I18n::text("Ask the service to read every file system again?");
        if (QMessageBox::question(dialog, I18n::name("&Force Rebuild"), prompt) == QMessageBox::Yes) rescanAll();
    });
    connect(dialog, &OptionsDialog::excludeApplied, this, &MainWindow::rescanAll);
    connect(dialog, &OptionsDialog::fileListEditorRequested, this, &MainWindow::openFileListEditor);
    connect(dialog, &OptionsDialog::restartServiceRequested, this, [this, dialog] {
        if (IndexPages::restartService(dialog)) { IndexPages::refreshFilesystemVolumes(dialog); m_model->pollStatus(); }
    });
    connect(dialog, &OptionsDialog::rescanMountRequested, this, &MainWindow::rescanMount);
    connect(dialog, &OptionsDialog::indexVolumeRequested, this, &MainWindow::indexVolumeRequested);
    connect(dialog, &OptionsDialog::clearSearchHistoryRequested, this, [this, dialog] {
        if (QMessageBox::question(dialog, I18n::name("Clear Search Hi&story"), I18n::text("Clear the search history?")) == QMessageBox::Yes) clearSearchHistory();
    });
    connect(dialog, &OptionsDialog::clearRunHistoryRequested, this, [this, dialog] {
        if (QMessageBox::question(dialog, I18n::name("&Run History..."), I18n::text("Clear the run history? Run Count and Date Run start again.")) == QMessageBox::Yes) clearRunHistory();
    });
    connect(m_model, &ResultModel::statusEntries, dialog, [dialog](quint64 entries) {
        dialog->setServiceStatus(true, QStringLiteral("Running, %1 entries indexed").arg(QLocale().toString(entries)));
    });
    connect(m_model, &ResultModel::statusPolled, dialog, [dialog](bool ok, const QString &error, quint64) {
        if (!ok) dialog->setServiceStatus(false, error);
    });
    m_model->pollStatus();
    dialog->open();
    return dialog;
}

void MainWindow::keepOptions(const Options &o) {
    const Options before = m_options;
    applyOptions(o);
    o.save();
    tellOptions(before, o);
}

// Each window has the options for itself and writes all of them: one that did not hear of a change would take it back.
void MainWindow::tellOptions(const Options &before, const Options &after) {
    for (QWidget *top : QApplication::topLevelWidgets()) {
        auto *window = qobject_cast<MainWindow *>(top);
        if (!window || window == this) continue;
        const Options o = window->m_options.withChanges(before, after);
        if (o == window->m_options) continue;
        // What is done once for the program was done by this window.
        window->m_options.startOnLogin = o.startOnLogin;
        window->m_options.everythingIpc = o.everythingIpc;
        window->m_options.startMenuShortcut = o.startMenuShortcut;
        window->m_options.desktopShortcut = o.desktopShortcut;
        window->m_options.folderContextMenu = o.folderContextMenu;
        window->m_options.urlProtocol = o.urlProtocol;
        window->m_options.efuAssociation = o.efuAssociation;
        window->m_options.desktopSearch = o.desktopSearch;
        window->applyOptions(o);
    }
}

// The searches made are those of all windows.
void MainWindow::keepHistory() {
    saveHistory(m_history);
    saveSearchStats(m_searchStats);
    for (QWidget *top : QApplication::topLevelWidgets()) {
        auto *window = qobject_cast<MainWindow *>(top);
        if (!window || window == this) continue;
        window->m_history = m_history;
        window->m_searchStats = m_searchStats;
        window->refreshHistoryModel();
        window->updateHistoryActions();
    }
}

// The size of the pictures, and what shows which it is.
void MainWindow::showThumbnailSize() {
    const int px = m_options.thumbnailSize;
    m_grid->setIconSize(QSize(px, px));
    static_cast<CellDelegate *>(m_cells)->size = QSize(px, px);
    m_grid->setGridSize(QSize(px + 28, px + 52));
    for (int i = 0; i < 4; ++i)
        if (m_viewModeActions[i]) {
            const QSignalBlocker blocker(m_viewModeActions[i]);
            m_viewModeActions[i]->setChecked(Options::ThumbnailPresets[i] == px);
        }
    if (m_detailsButton) {
        m_detailsButton->setChecked(px == 0);
        m_thumbsButton->setChecked(px > 0);
    }
}

void MainWindow::applyOptions(const Options &o) {
    const Options previous = m_options;
    m_options = o;
    m_model->setFileListLook(o.fileListIcons, o.fileListThumbnails);
    updateTitleBar();
    if (m_view) m_view->setDefaultDropAction(dragDropAction());
    if (m_grid) m_grid->setDefaultDropAction(dragDropAction());
    QTimer::singleShot(0, this, [this] { refreshMirrors(true); });
    if (m_filter) {
        rebuildFilters();
        placeFilterBox();
        if (m_tabs && !m_states.isEmpty()) updateTabTitle(m_currentTab);
    }
    // Look: the style and color scheme first, since they reset the font and palette.
    WinStyle::install(o.colorScheme == Options::SchemeDark || (o.colorScheme == Options::SchemeSystem && WinStyle::systemDark()));
    // Windows: the paths in the list and the ones copied follow the Options setting.
    {
        ResultModel::setBackslashPaths(o.backslashPaths && WindowsStandalone::enabled);
        ResultModel::setDragPathAsText(o.dragPathAsText);
        ResultModel::setDropDefault(o.dragAction);
        if (m_view && m_grid) {
            m_view->viewport()->update();
            m_grid->viewport()->update();
        }
    }
    QGuiApplication::styleHints()->setColorScheme(o.colorScheme == Options::SchemeLight  ? Qt::ColorScheme::Light
                                                  : o.colorScheme == Options::SchemeDark ? Qt::ColorScheme::Dark
                                                                                         : Qt::ColorScheme::Unknown);
    QFont font = m_baseFont;
    if (!o.fontFamily.isEmpty()) font.setFamily(o.fontFamily);
    font.setPointSizeF(m_baseFont.pointSizeF() + o.fontOffset);
    if (QApplication::font() != font) QApplication::setFont(font);
    // The preview pane.
    m_split->setOrientation(o.previewPosition == 1 ? Qt::Vertical : Qt::Horizontal);
    m_preview->setTextLimit(o.previewTextKb * 1024);
    {
        const QSignalBlocker blocker(m_previewAction);
        m_previewAction->setChecked(o.showPreview);
    }
    if (o.showPreview != m_preview->isVisibleTo(m_split)) {
        m_preview->setVisible(o.showPreview);
        if (o.showPreview) {
            const int total = o.previewPosition == 1 ? m_split->height() : m_split->width();
            m_split->setSizes({total * 3 / 5, total * 2 / 5});
            m_previewTimer.start();
        }
    }
    m_view->setAutoScroll(o.autoScrollDrag);
    m_view->setAlternatingRowColors(o.alternateRows);
    m_view->setShowGrid(o.showGrid);
    {
        // The thumbnail modes swap the table for a grid of pictures with the names under them.
        const int px = o.thumbnailSize;
        m_model->setThumbnailSize(px);
#ifdef Q_OS_WIN
        {
            // As Everything: rows 3 units taller than a line of text (22 at 100 percent, the default Row height), never shorter
            // than Row height, and growing with zoom; the column header 13 taller, with its text at the left. Measured from the
            // font being applied: the views get it later, as an event.
            const int line = QFontMetrics(font).height();
            // The default first: a minimum above the rows' height has Qt make them higher one by one, which takes minutes
            // in a long list.
            m_view->verticalHeader()->setDefaultSectionSize(qMax(o.rowHeight, line + 3));
            m_view->verticalHeader()->setMinimumSectionSize(qMin(o.rowHeight, line + 3));
            m_view->horizontalHeader()->setFixedHeight(line + 13);
            m_view->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        }
#else
        // With the new font at once, not with its event: the least height Qt allows is that of the text it knows.
        m_view->verticalHeader()->setFont(font);
        m_view->verticalHeader()->setDefaultSectionSize(o.rowHeight);
#endif
        const bool hadFocus = m_view->hasFocus() || m_grid->hasFocus();
        const QModelIndex keep = m_view->currentIndex();
        showThumbnailSize();
        m_view->setVisible(px == 0);
        m_grid->setVisible(px > 0);
        if (hadFocus) activeView()->setFocus();
        if (keep.isValid()) activeView()->scrollTo(keep.siblingAtColumn(ResultModel::Name));
    }
    statusBar()->setVisible(o.showStatusBar);
    m_filter->setVisible(o.showFilterBar);
    if (m_filterBarAction) {
        const QSignalBlocker a(m_filterBarAction), b(m_statusBarAction);
        m_filterBarAction->setChecked(o.showFilterBar);
        m_statusBarAction->setChecked(o.showStatusBar);
    }
    m_debounce.setInterval(o.searchDelayMs);
    m_refresh.setInterval(o.refreshSeconds * 1000);
    applyShortcuts(o.shortcuts);
    ev::Client::setLimits(o.readBudgetMb, o.readSeconds, o.readFileMb, o.readPatternMb);
    ResultModel::setDisplay(o.sizeFormat, o.dateFormat, o.thousands);
    ResultModel::setStandards(o.sizeStandard, o.customDateFormat);
    ResultModel::setAlignment(o.sizeAlign, o.dateAlign);
    ResultModel::setRounding(o.sizeCeil, o.durationFormat);
    m_model->setDupeLook(o.dupeLines, o.dupeGroupColors);
    m_model->setThumbnailsWithout(o.thumbnailExcludeFiles, o.thumbnailExcludeFolders);
    m_noPreview = ResultColors::Matcher(ResultColors::filtersForNames(o.previewExcludeFiles, o.previewExcludeFolders), false);
    m_nameDelegate->setEnabled(o.highlightTerms);
    m_sizeLabel->setVisible(o.totalSizeInStatusBar);
    m_timing->setVisible(o.searchTimeInStatusBar);
    m_view->setMouseTracking(o.rowMouseover);
    applyLook(o);
    Behavior::configureResultView(m_view, o.singleClickOpen, o.underlineTitles, o.fullRowSelect, o.rowMouseover);
    Behavior::configureResultView(m_grid, o.singleClickOpen, o.underlineTitles, true, o.rowMouseover);
    QApplication::setQuitOnLastWindowClosed(!o.runInBackground);
    if (!m_secondary) setupTray(o.showTrayIcon);
#ifdef Q_OS_WIN
    // The Show, New and Toggle window hotkeys, registered with Windows by the program's first window.
    if (!m_secondary) {
        if (!m_hotkeys) m_hotkeys = std::make_shared<WindowsHotkeys>([this](WindowsHotkeys::Which which) { hotkeyPressed(int(which)); });
        const QStringList refused = m_hotkeys->set(o.globalHotkey, o.hotkeyNewWindow, o.hotkeyToggle);
        if (!refused.isEmpty())
            setStatus(I18n::text("Windows did not give Everywhere the key %1: another program uses it.").arg(refused.join(QStringLiteral(", "))), true);
    }
#endif
    // A launcher at login is written when the choice changes, never just because options were applied.
    if (o.startOnLogin != previous.startOnLogin) {
#ifdef Q_OS_WIN
        if (!Behavior::setRunEntry(ShellIntegration::runKey(), QStringLiteral("Everywhere"),
                                   Behavior::signInCommand(QCoreApplication::applicationFilePath()), o.startOnLogin))
            setStatus(I18n::text("The sign-in entry could not be changed."), true);
#else
        Behavior::setAutostart(ShellIntegration::autostartFolder(), QCoreApplication::applicationFilePath(), o.startOnLogin);
#endif
    }
    if (o.everythingIpc != previous.everythingIpc) emit everythingIpcChanged(o.everythingIpc);
#ifdef Q_OS_WIN
    if (Plugins::Manager *plugins = Plugins::Manager::instance()) plugins->apply(o.pluginsEnabled, o.pluginsOn);
#endif
    // Shortcuts and registrations change only when their choice does. A window test points them at its own key and folder;
    // without that it changes none of the user's.
    if (!qApp->property("isolatedGuiTest").toBool() || !ShellIntegration::registryRoot().isEmpty()) {
        const QString program = QCoreApplication::applicationFilePath();
        QStringList failed;
        auto shortcut = [&](bool on, bool was, const QString &folder) {
            QString why;
            if (on != was && !ShellIntegration::setShortcut(ShellIntegration::shortcutPath(folder), program, QString(), on, &why)) failed << why;
        };
        shortcut(o.startMenuShortcut, previous.startMenuShortcut, ShellIntegration::startMenuFolder());
        shortcut(o.desktopShortcut, previous.desktopShortcut, ShellIntegration::desktopFolder());
        auto registration = [&](bool on, bool was, ShellIntegration::Item item) {
            QString why;
            if (on != was && !ShellIntegration::setInstalled(item, on, program, &why)) failed << why;
        };
        registration(o.folderContextMenu, previous.folderContextMenu, ShellIntegration::Item::FolderMenu);
        registration(o.urlProtocol, previous.urlProtocol, ShellIntegration::Item::UrlProtocol);
        registration(o.efuAssociation, previous.efuAssociation, ShellIntegration::Item::EfuAssociation);
#ifndef Q_OS_WIN
        registration(o.desktopSearch, previous.desktopSearch, ShellIntegration::Item::DesktopSearch);
#endif
        if (!failed.isEmpty()) setStatus(failed.join(QLatin1Char(' ')), true);
    }
    while (m_history.size() > o.historyKeep) m_history.removeLast();
    pruneHistory();
    refreshHistoryModel();
    if (m_completer) m_search->setCompleter(o.historySuggestionsAlways || !o.searchAsYouType ? m_completer : nullptr);
    if (o.runHistoryDaysOn && (!previous.runHistoryDaysOn || o.runHistoryDays != previous.runHistoryDays)) pruneRunHistory();
    updateWindowTitle();
    m_view->viewport()->update();
    // Columns.
    QHeaderView *header = m_view->horizontalHeader();
    for (int c = 0; c < ResultModel::ColumnCount; ++c) header->setSectionHidden(c, !o.columns.contains(c) && !m_filterTemp.extraColumns.contains(c) && c != ResultModel::Name);
    // Tags come with the rows only when something shows them, so asking for them starts a new search.
    if (updateWantProps() && !m_states.isEmpty()) refreshKeepingSelection();
    if (m_tabs) updateTabBarVisible();
    Tooltips::Preferences tips{o.optionsTooltips, o.resultTooltips, o.tooltipInitialMs, o.tooltipReshowMs, o.tooltipDurationMs,
                              o.resultTooltipInitialMs, o.detailedTooltipInitialMs, o.detailedResultTooltips != 0};
    tips.theme = o.tooltipTheme;
    tips.fontFamily = o.tooltipFontFamily; tips.fontPixels = o.tooltipFontPixels; tips.maxResultWidth = o.resultTooltipMaxWidth;
    tips.borderColor = o.tooltipBorderColor;
    tips.borderDarkColor = o.tooltipBorderDarkColor;
    tips.backgroundColor = o.tooltipBackgroundColor;
    tips.backgroundDarkColor = o.tooltipBackgroundDarkColor;
    tips.foregroundColor = o.tooltipForegroundColor;
    tips.foregroundDarkColor = o.tooltipForegroundDarkColor;
    Tooltips::configure(tips);
    // A rule that changes what a search means makes the search run again.
    if (m_search && (o.operatorPrecedence != previous.operatorPrecedence || o.operatorWords != previous.operatorWords ||
                     o.wholeFilenameWildcards != previous.wholeFilenameWildcards || o.replaceSlashes != previous.replaceSlashes))
        runSearch();
}

// Ends the program from any of its windows: one that stays in the tray when it is closed would keep it running.
void MainWindow::exitProgram() {
    for (QWidget *top : QApplication::topLevelWidgets())
        if (auto *window = qobject_cast<MainWindow *>(top)) window->m_reallyQuit = true;
    close();
    QApplication::quit();
}

void MainWindow::closeEvent(QCloseEvent *event) {
    // The window is kept as it is without what the search's UI functions changed for now.
    restoreViewTerms();
    // In the tray the program goes on; the window only hides (Exit in the tray menu quits).
    if (m_options.runInBackground && !m_reallyQuit && !m_secondary) {
        // The search goes in the history first; then, unless Remember last search is on, the window starts again.
        rememberSearch(false);
        if (!m_options.homeSearchLast) resetForClose();
        // Shown again, the window takes keys in its search box, its text selected so a paste replaces it.
        m_search->setFocus();
        m_search->selectAll();
#ifdef Q_OS_WIN
        // A program that lives in the tray may never be closed for good (a restart, a sign-out or a crash ends it), so what the
        // window knows is kept now: the search, the size, the columns, the tabs and the panes.
        AppSettings keep;
        keepSize(keep);
        keep.setState(QStringLiteral("headerState"), m_view->horizontalHeader()->saveState());
        keep.setState(QStringLiteral("dockState"), saveState());
        saveTabState();
        savePanes(keep);
#endif
        hide();
        event->ignore();
        return;
    }
    // A window opened from a running program leaves the saved session (the first window's tabs and panes) alone.
    if (m_secondary) {
        saveTabState();
        rememberClosedWindow();
        event->accept();
        // Closed while one of its dialogs or menus is up (another start of the program can ask for that), or while it waits for
        // rows of its list (the Find bar, Select, an action): what opened that
        // has to come to its end before the window can go.
        if (const int level = QThread::currentThread()->loopLevel(); level > 1 && testAttribute(Qt::WA_DeleteOnClose) && (QApplication::activeModalWidget() || QApplication::activePopupWidget() || m_finding)) {
            setAttribute(Qt::WA_DeleteOnClose, false);
            auto *wait = new QTimer(this);
            connect(wait, &QTimer::timeout, this, [this, level] {
                for (QDialog *dialog : findChildren<QDialog *>())
                    if (dialog->isVisible() && dialog->isModal()) dialog->reject();
                if (QThread::currentThread()->loopLevel() < level && !m_finding) deleteLater();
            });
            wait->start(20);
        }
        return;
    }
    AppSettings settings;
    rememberSearch(false);
    keepSize(settings);
    settings.setState(QStringLiteral("headerState"), m_view->horizontalHeader()->saveState());
    settings.setState(QStringLiteral("dockState"), saveState());
    saveTabState();
    rememberClosedWindow();
    // The tabs are always kept: "Open the tabs that were open last time" decides whether they open by themselves,
    // and History > Restore Previous Session can open them either way.
    savePanes(settings);
    event->accept();
}

void MainWindow::updateControlIcons() {
    updateSearchIcon();
    QColor secondary = palette().color(QPalette::ButtonText);
    QColor quiet = secondary;
#ifdef Q_OS_WIN
    if (palette().color(QPalette::Window).lightness() > 128)
        secondary = palette().color(QPalette::Disabled, QPalette::ButtonText);
    // The view toggles are white, as requested and as Everything draws them.
    quiet = QColor(Qt::white);
    m_newTab->setIcon(Glyphs::icon(Glyphs::Glyph::Plus, secondary));
    // Exactly the filter dropdown's native arrow.
    m_searchHistoryArrow->setIcon(QIcon(new ComboArrowIconEngine(m_filter)));
    for (QToolButton *button : m_search->findChildren<QToolButton *>()) {
        if (button->defaultAction() == m_searchHistoryArrow) {
            button->setProperty("nativeHover", true);
            break;
        }
    }
#else
    m_searchHistoryArrow->setIcon(controlIcon(QStringLiteral("arrow-down"), ControlGlyph::History, palette().color(QPalette::Text)));
#endif
    m_detailsButton->setIcon(controlIcon(QStringLiteral("view-list-details"), ControlGlyph::Details, quiet));
    m_thumbsButton->setIcon(controlIcon(QStringLiteral("view-list-icons"), ControlGlyph::Thumbnails, quiet));
}

void MainWindow::updateSearchIcon() {
    const bool any = !m_search->text().isEmpty();
    QColor ink = palette().color(QPalette::Text);
#ifdef Q_OS_WIN
    // Windows, as in Everything: the magnifier only says this is a search box. It is not a button (no hover square, no click) and a little
    // fainter than the icons that are, but it shows the arrow pointer and the tooltip "Search" (the placeholder's own text, already
    // translated). With text it becomes the clear button, a little lighter than the text as well.
    if (!any) ink.setAlphaF(0.4);
    else ink.setAlphaF(0.55);
    for (QToolButton *button : m_search->findChildren<QToolButton *>()) {
        if (button->defaultAction() != m_searchIcon) continue;
        button->setProperty("indicator", !any);
        button->setCursor(Qt::ArrowCursor);
        button->update();
    }
#endif
    m_searchIcon->setIcon(controlIcon(any ? QStringLiteral("edit-clear") : QStringLiteral("edit-find"), any ? ControlGlyph::Clear : ControlGlyph::Search, ink));
    m_searchIcon->setToolTip(any ? I18n::text("Clear the search") : I18n::text("Search"));
    for (QToolButton *button : m_search->findChildren<QToolButton *>())
        setSpokenName(button, button->defaultAction() != m_searchIcon ? QStringLiteral("Search history")
                              : any                                   ? QStringLiteral("Clear the search")
                                                                      : QStringLiteral("Search"));
}

void MainWindow::setQuery(const QString &text) {
    // Block the typing delay: whoever sets the text runs the search itself.
    {
        const QSignalBlocker blocker(m_search);
        m_typed = m_typed || text != m_search->text();
        m_search->setText(text);
    }
    updateSearchIcon();
    updateHistoryActions();
    updateTabTitle(m_currentTab);
}

QString MainWindow::query() const { return m_search->text(); }

QString MainWindow::searchQuery() const {
    // With regular expressions on, the search box is one regular expression, as in Everything; the filter, the
    // omissions and the rest keep their search syntax, so the box's text becomes one `regex:` term among them
    // (and `requestFlags` leaves the search-wide option off).
    const bool regex = searchFlags() & ev::Regex;
    // The UI functions (sort:, columns: ...) change the window, not what is found.
    QString text = ViewTerms::extract(regex ? filterText() : fullQuery()).rest;
    bool omit = m_omit, temp = m_tempOmit;
    // enable-result-omissions: and its three relatives in the search itself decide for that search.
    static const QRegularExpression switches(QStringLiteral("(^|\\s)(enable|disable)-(temp-)?result-omissions:(?=\\s|$)"), QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator it = switches.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        const bool on = m.captured(2).compare(QLatin1String("enable"), Qt::CaseInsensitive) == 0;
        (m.captured(3).isEmpty() ? omit : temp) = on;
    }
    text.replace(switches, QStringLiteral(" "));
    text = expandMacros(text.trimmed());
    QString omissions;
    if (omit) omissions += omissionTerms(loadOmissions());
    if (temp) omissions += omissionTerms(m_tempOmissions);
    if (const QString folders = foldersTerm(); !folders.isEmpty()) omissions += QLatin1Char(' ') + folders;
    // A search that is half-typed (`notes |`, `<notes`, `"notes`) would take the omissions in: they go first, and it is a group.
    if (!omissions.isEmpty() && (text.endsWith(QLatin1Char('|')) || text.endsWith(QLatin1String(" OR")) || !Omission::filterUsable(text)) && !text.isEmpty())
        text = omissions.trimmed() + QStringLiteral(" <") + text + (text.count(QLatin1Char('"')) % 2 ? QStringLiteral("\">") : QStringLiteral(">"));
    else text += omissions;
    if (regex && !m_search->text().trimmed().isEmpty())
        text += QStringLiteral(" regex:\"%1\"").arg(QString(m_search->text()).replace(QLatin1Char('"'), QStringLiteral("&quot:")));
    if (!m_findDuplicates.isEmpty() && text.startsWith(QLatin1Char('|'))) text = QLatin1Char('<') + text + QLatin1Char('>');
    if (!m_findDuplicates.isEmpty()) text.prepend(QStringLiteral("dupe:") + m_findDuplicates + QLatin1Char(' '));
    return text.trimmed();
}

quint8 MainWindow::requestFlags() const { return searchFlags() & ~ev::Regex; }

void MainWindow::setFindDuplicates(const QString &property) {
    if (!validDuplicateProperty(property)) return;
    m_findDuplicates = property;
    // As Everything does unless dupe_keep_sort is set: sorted by the property, so each group is together.
    const int column = duplicateColumn(property);
    if (column >= 0 && !m_options.dupeKeepSort && (column != m_sortColumn || m_randomOrder || !m_thenSort.isEmpty())) {
        sortBy(column);
        return;
    }
    runSearch();
}

// "light" or "dark": the one the colors of the Fonts and Colors page are looked up under.
QString MainWindow::themeName(const Options &o) const {
    if (o.colorScheme == Options::SchemeDark) return QStringLiteral("dark");
    if (o.colorScheme == Options::SchemeLight) return QStringLiteral("light");
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark) return QStringLiteral("dark");
    if (scheme == Qt::ColorScheme::Light) return QStringLiteral("light");
    return QApplication::palette().color(QPalette::Window).lightness() < 128 ? QStringLiteral("dark") : QStringLiteral("light");
}

// Fonts and colors from the options into the list, the search box and the status bar.
void MainWindow::applyLook(const Options &o) {
    const QString theme = themeName(o);
    const QString css = Look::listStyleSheet(o.look, theme, o.rowMouseover);
    m_view->setStyleSheet(css);
    m_grid->setStyleSheet(css);
    m_grid->setMouseTracking(o.rowMouseover);
    m_search->setStyleSheet(Look::searchStyleSheet(o.look, theme));
    {
        QPalette palette;
        if (theme == QLatin1String("dark")) {
            const QPalette now = QApplication::palette();
            palette.setColor(QPalette::Highlight, Behavior::visibleSelection(now.color(QPalette::Active, QPalette::Highlight), now.color(QPalette::Active, QPalette::Base)));
        }
        m_search->setPalette(palette);
    }
    statusBar()->setStyleSheet(Look::statusStyleSheet(o.look, theme));
    fitTopMargin(this);
    auto setFontFor = [&](QWidget *w, const QString &part) {
        const QFont base = QApplication::font();
        const QFont f = Look::font(o.look, theme, part, base);
        // A part with nothing set follows the application's font as it changes.
        w->setFont(f == base ? QFont() : f);
    };
    setFontFor(m_view, QStringLiteral("list"));
    setFontFor(m_grid, QStringLiteral("list"));
    // The search box's text is as large as the rest, as in Everything (it was 10 percent larger, from the font the box had before).
    setFontFor(m_search, QStringLiteral("search"));
    setFontFor(statusBar(), QStringLiteral("status"));
    // The parts with one state each: colors and bold through a style sheet, the font as a font.
    const struct { const char *part; QWidget *widget; const char *selector; } targets[] = {
        {"bookmarks", m_bookmarksDock, "QWidget"}, {"filterbar", m_filter, "QComboBox"}, {"filters", m_filtersDock, "QWidget"}, {"findbar", m_findBar, "QWidget"},
        {"folders", m_foldersDock, "QWidget"}, {"header", m_view ? m_view->horizontalHeader() : nullptr, "QHeaderView, QHeaderView::section"},
        {"menu", menuBar(), "QMenuBar, QMenuBar::item, QMenu"}, {"preview", m_preview, "QWidget"}, {"tabs", m_tabs, "QTabBar, QTabBar::tab"}};
    for (const auto &t : targets) {
        if (!t.widget) continue;
        const QString part = QString::fromLatin1(t.part);
        const QString sheet = Look::partStyleSheet(o.look, theme, part, QString::fromLatin1(t.selector));
        if (sheet != m_partSheets.value(part)) t.widget->setStyleSheet(sheet);
        m_partSheets.insert(part, sheet);
        setFontFor(t.widget, part);
    }
    const QString list = QStringLiteral("list"), terms = QStringLiteral("terms");
    m_nameDelegate->setTermStyle(Look::color(o.look, theme, list, terms, QStringLiteral("fg")), Look::color(o.look, theme, list, terms, QStringLiteral("bg")),
                                 Look::bold(o.look, theme, list, terms));
    const bool dark = theme == QLatin1String("dark");
    m_model->setTextColors(o.columnColors, o.colorFilters, dark);
    static_cast<FolderTreeModel *>(m_folderTree->model())->setColorFilters(o.colorFilters, dark);
    m_model->setSortStyle(m_sortColumn, Look::color(o.look, theme, list, QStringLiteral("sort"), QStringLiteral("fg")),
                          Look::color(o.look, theme, list, QStringLiteral("sort"), QStringLiteral("bg")));
}

void MainWindow::importEverything() {
    ImportDialog dialog(m_options, commands(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    const QString done = applyImport(dialog.plan(), dialog.wantSettings(), dialog.wantKeys(), dialog.wantFilters(), dialog.wantBookmarks(), dialog.wantHistory(),
                                     dialog.wantRuns(), dialog.wantTabs());
    setStatus(done, false);
    QMessageBox::information(this, I18n::name("Import and Export &Settings..."), done);
}

QString MainWindow::applyImport(const Importer::Plan &plan, bool settings, bool keys, bool filters, bool bookmarks, bool history, bool runs, bool tabs) {
    QStringList done;
    Options o = m_options;
    if (settings) {
        QMap<QString, QString> shortcuts = o.shortcuts;
        QList<Filter> own = o.filters;
        o = plan.options;
        o.shortcuts = shortcuts;
        o.filters = own;
        done << QStringLiteral("%1 settings").arg(plan.settingsChanged);
        if (plan.windowSize.isValid()) {
            AppSettings().setValue(QStringLiteral("size"), plan.windowSize);
            resize(plan.windowSize);
        }
    }
    if (keys) {
        o.shortcuts = plan.options.shortcuts;
        done << QStringLiteral("%1 keyboard shortcuts").arg(plan.keysChanged);
    }
    if (filters) {
        // A filter with the name of one we have replaces it; the others are added.
        for (const Filter &f : plan.filters) {
            bool found = false;
            for (Filter &mine : o.filters)
                if (mine.name.compare(f.name, Qt::CaseInsensitive) == 0) {
                    mine = f;
                    found = true;
                }
            if (!found) o.filters.append(f);
        }
        done << QStringLiteral("%1 filters").arg(plan.filters.size());
    }
    if (settings || keys || filters) {
        keepOptions(o);
        rebuildFilters();
    }
    if (bookmarks) {
        QList<Bookmark> all = loadBookmarks();
        int added = 0;
        for (int i = 0; i < plan.bookmarks.size(); ++i) {
            Bookmark b = plan.bookmarks[i];
            bool have = false;
            for (const Bookmark &mine : all) have |= mine.name == b.name && mine.folder == b.folder;
            if (have) continue;
            all.append(b);
            ++added;
        }
        saveBookmarks(all);
        rebuildBookmarkMenu();
        done << QStringLiteral("%1 bookmarks").arg(added);
    }
    if (history) {
        QStringList merged = m_history;
        for (const QString &s : plan.history)
            if (!merged.contains(s)) merged << s;
        while (merged.size() > m_options.historyKeep) merged.removeLast();
        const int added = static_cast<int>(merged.size() - m_history.size());
        m_history = merged;
        for (auto it = plan.historyStats.begin(); it != plan.historyStats.end(); ++it) {
            SearchStat &stat = m_searchStats[it.key()];
            stat.count = qMax(stat.count, it.value().count);
            stat.last = qMax(stat.last, it.value().last);
        }
        refreshHistoryModel();
        keepHistory();
        done << QStringLiteral("%1 searches").arg(added);
    }
    if (runs) {
        QList<ev::Client::RunItem> items;
        for (const Importer::RunItem &r : plan.runs) items.append({ev::encodePath(r.path), r.count, r.filetime});
        QString error;
        const int sent = ev::Client::importRuns(m_socketPath, items, &error);
        done << (error.isEmpty() ? QStringLiteral("%L1 files in the run history").arg(sent) : QStringLiteral("run history failed: %1").arg(error));
    }
    if (tabs && !plan.tabs.isEmpty()) {
        saveTabState();
        const int first = static_cast<int>(m_states.size());
        m_switching = true;
        for (int i = 0; i < plan.tabs.size(); ++i) {
            TabState t = plan.tabs[i];
            for (int f = 0; f < m_options.filters.size(); ++f)
                if (m_options.filters[f].name.compare(plan.tabFilters.value(i), Qt::CaseInsensitive) == 0) t.filter = f;
            m_states.append(t);
            m_tabs->addTab(tabTitleFor(t));
        }
        m_currentTab = first + qBound(0, plan.currentTab, static_cast<int>(plan.tabs.size()) - 1);
        m_tabs->setCurrentIndex(m_currentTab);
        m_switching = false;
        loadTabState(m_currentTab);
        updateTabBarVisible();
        runSearch();
        done << QStringLiteral("%1 tabs").arg(plan.tabs.size());
    } else if (runs || history) {
        runSearch();  // the run counts shown come from the service
    }
    return done.isEmpty() ? QStringLiteral("Nothing was imported") : QStringLiteral("Imported: %1.").arg(done.join(QStringLiteral(", ")));
}

// A word and a colon that a filter or a bookmark has as its macro stands for its search: `audio:|mymacro:`.
QString MainWindow::expandMacros(const QString &text) const {
    if (!text.contains(QLatin1Char(':'))) return text;
    QList<QPair<QString, QString>> macros;
    for (const Filter &f : m_options.filters)
        if (!f.macro.isEmpty() && !f.query.isEmpty()) macros.append({f.macro, f.query});
    for (const Bookmark &b : loadBookmarks())
        if (b.kind == 0 && !b.macro.isEmpty() && !b.state.query.isEmpty()) macros.append({b.macro, b.state.query});
    QString out = text;
    for (const auto &[word, query] : macros) {
        const QRegularExpression re(QStringLiteral("(?<![\\w-])%1:(?![\\w\\\\/])").arg(QRegularExpression::escape(word)), QRegularExpression::CaseInsensitiveOption);
        out.replace(re, QStringLiteral("<%1>").arg(query));
    }
    return out;
}

void MainWindow::updateOmitLabels() {
    m_omitLabel->setVisible(m_omit);
    m_tempOmitLabel->setVisible(m_tempOmit);
    if (m_omitAction) {
        const QSignalBlocker a(m_omitAction), b(m_tempOmitAction);
        m_omitAction->setChecked(m_omit);
        m_tempOmitAction->setChecked(m_tempOmit);
        m_clearTempOmitAction->setEnabled(!m_tempOmissions.isEmpty());
        // As in E0: result omissions are enabled first.
        m_organizeOmitAction->setEnabled(m_omit);
        m_addOmitFilterAction->setEnabled(m_omit);
        const bool any = m_omit && !loadOmissions().isEmpty();
        m_clearOmitAction->setEnabled(any);
        m_excludeOmitAction->setEnabled(any);
        m_recentOmitMenu->menuAction()->setEnabled(any && !recentOmissions().isEmpty());
    }
}

void MainWindow::setOmitting(bool on) {
    if (on == m_omit) return;
    m_omit = on;
    updateOmitLabels();
    runSearch();
}

void MainWindow::setOmittingTemporarily(bool on) {
    if (on == m_tempOmit) return;
    m_tempOmit = on;
    updateOmitLabels();
    runSearch();
}

void MainWindow::omitSelected(bool extension, bool temporary) {
    QList<Omission> list = temporary ? m_tempOmissions : loadOmissions();
    int added = 0;
    // Each is a condition of every search from now on.
    const QList<ev::Row> rows = actionRows(10000);
    for (const ev::Row &row : rows) {
        Omission o;
        if (extension) {
            if (row.isDir()) continue;
            o = {Omission::Extension, QFileInfo(QString::fromUtf8(row.name())).suffix()};
            if (o.text.isEmpty()) continue;
        } else {
            o = {row.isDir() ? Omission::FolderPath : Omission::FilePath, ev::decodePath(row.path)};
        }
        auto existing = std::find_if(list.begin(), list.end(), [&](const Omission &old) {
            return old == o || (old.kind == Omission::Path && !extension && old.text == o.text);
        });
        if (existing != list.end()) {
            if (existing->disabled) { existing->disabled = false; ++added; }
        } else {
            list.append(o);
            ++added;
        }
    }
    if (added == 0) return;
    if (temporary) m_tempOmissions = list;
    else saveOmissions(list);
    updateOmitLabels();
    runSearch();
}

void MainWindow::clearOmissions() {
    if (loadOmissions().isEmpty()) return;
    if (QMessageBox::question(this, I18n::name("Clear Result Omissio&ns"), I18n::text("Remove all result omissions?")) != QMessageBox::Yes) return;
    saveOmissions({});
    updateOmitLabels();
    if (m_omit) runSearch();
}

void MainWindow::addOmitFilter() {
    Omission rule{Omission::Filter, QString(), Omission::Files};
    if (!OmissionsDialog::askFilter(this, &rule)) return;
    QList<Omission> list = loadOmissions();
    list.removeAll(rule);
    list.append(rule);
    saveOmissions(list);
    updateOmitLabels();
    if (m_omit) runSearch();
}

static const qint64 programStarted = QDateTime::currentSecsSinceEpoch();

QList<Omission> MainWindow::recentOmissions() const {
    QList<Omission> recent;
    for (const Omission &o : loadOmissions())
        if (o.added >= programStarted) recent.prepend(o);
    std::stable_sort(recent.begin(), recent.end(), [](const Omission &a, const Omission &b) { return a.added > b.added; });
    return recent;
}

// A click on one takes it back.
void MainWindow::fillRecentOmissions() {
    for (QAction *a : m_recentOmitMenu->actions())
        if (a != m_forgetOmitAction) delete a;
    QAction *line = m_recentOmitMenu->insertSeparator(m_forgetOmitAction);
    const QList<Omission> recent = recentOmissions();
    for (const Omission &o : recent.first(qMin<qsizetype>(recent.size(), 10))) {
        const QString text = o.kind == Omission::FolderPath || o.kind == Omission::FilePath ? ResultModel::displayPath(o.text) : o.kind == Omission::Extension ? QLatin1Char('.') + o.text : o.text;
        auto *a = new QAction(QString(text).replace(QLatin1Char('&'), QStringLiteral("&&")), m_recentOmitMenu);
        connect(a, &QAction::triggered, this, [this, o] { removeOmissions({o}); });
        m_recentOmitMenu->insertAction(line, a);
    }
}

void MainWindow::removeOmissions(const QList<Omission> &gone) {
    QList<Omission> list = loadOmissions();
    if (list.removeIf([&gone](const Omission &o) { return gone.contains(o); }) == 0) return;
    saveOmissions(list);
    updateOmitLabels();
    if (m_omit) runSearch();
}

void MainWindow::moveOmissionsToExcludes() {
    const QList<Omission> list = loadOmissions();
    IndexPages::ExcludeSettings settings = IndexPages::readExcludeSettings();
    if (!settings.readable && QFile::exists(IndexPages::excludeConfigPath())) return setStatus(I18n::text("The index settings were not changed."), true);
    QList<Omission> moved;
    QStringList kept;
    for (const Omission &o : list) {
        if (o.disabled) continue;
        if (IndexPages::addToExcludes(o, &settings)) moved << o;
        else kept << o.text;
    }
    const QString left = kept.isEmpty() ? QString() : I18n::text("Left alone: %1").arg(Behavior::few(kept));
    if (moved.isEmpty()) return setStatus(left.isEmpty() ? I18n::text("The index settings were not changed.") : left, true);
    const QString question = I18n::text("Move all result omissions to the index exclude list and read the index again?") + (left.isEmpty() ? QString() : QStringLiteral("\n\n") + left);
    if (QMessageBox::question(this, I18n::name("Add Result Omissions to the Index &Exclude List"), question) != QMessageBox::Yes) return;
    settings.listEnabled = true;
    QString error;
    if (!IndexPages::saveExcludeSettings(settings, &error)) return setStatus(error, true);
    removeOmissions(moved);
    rescanAll();
}

void MainWindow::organizeOmissions() {
    OmissionsDialog dialog(loadOmissions(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    saveOmissions(dialog.omissions());
    updateOmitLabels();
    if (m_omit) runSearch();
}

void MainWindow::clearTemporaryOmissions() {
    if (m_tempOmissions.isEmpty()) return;
    m_tempOmissions.clear();
    updateOmitLabels();
    if (m_tempOmit) runSearch();
}

// The rules of Options > Search that the service applies to every search, in the bits above the match options.
int MainWindow::searchRuleBits() const {
    return (m_options.operatorPrecedence == 1 ? 32 : 0) | (m_options.operatorWords ? 64 : 0) | (m_options.wholeFilenameWildcards ? 0 : 128);
}

// A change to the search runs it at once, unless Search as you type is off (then Enter does).
void MainWindow::searchLive() {
    if (m_options.searchAsYouType) runSearch();
}

int MainWindow::matchOptionBits(bool withFilter) const {
    // The filter in use may force an option on or off, as it does for the four in `searchFlags`.
    const int at = withFilter && m_filter ? m_filter->currentIndex() : -1;
    int bits = 0;
    for (int i = 0; i < 5; ++i) {
        const int forced = at >= 0 && at < m_options.filters.size() ? m_options.filters[at].options[i] : -1;
        const bool on = forced < 0 ? (m_matchActions[i] && m_matchActions[i]->isChecked()) : forced == 1;
        if (on) bits |= 1 << i;
    }
    return bits;
}

void MainWindow::setMatchOptionBits(int bits) {
    for (int i = 0; i < 5; ++i) m_matchActions[i]->setChecked(bits & (1 << i));
}

quint8 MainWindow::searchFlags() const {
    quint8 flags = 0;
    // The filter in use may force an option on or off; otherwise the toggle in the Search menu decides.
    const int at = m_filter->currentIndex();
    const Filter none;
    const Filter &f = at >= 0 && at < m_options.filters.size() ? m_options.filters[at] : none;
    auto on = [](const QAction *toggle, int forced) { return forced < 0 ? toggle->isChecked() : forced == 1; };
    if (on(m_matchCase, f.matchCase)) flags |= ev::MatchCase;
    if (on(m_matchPath, f.matchPath)) flags |= ev::MatchPath;
    if (on(m_regex, f.regex)) flags |= ev::Regex;
    if (on(m_wholeWord, f.wholeWord)) flags |= ev::WholeWord;
    if (m_keepSelection) flags |= ev::KeepSelection;
    if (m_sortOrder == Qt::DescendingOrder) flags |= ev::Descending;
    return flags;
}

QString MainWindow::searchText() const { return m_search->text(); }
QString MainWindow::fullSearchText() const { return fullQuery(); }

QString MainWindow::fullQuery() const {
    const QString filter = filterText();
    QString text = m_search->text();
    if (m_options.replaceSlashes) text.replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (!filter.isEmpty() && text.trimmed().startsWith(QLatin1Char('|'))) text = QLatin1Char('<') + text + QLatin1Char('>'); // not the filter or that
    return filter.isEmpty() ? text : (text.isEmpty() ? filter : filter + QLatin1Char(' ') + text);
}

ev::Ranges MainWindow::selectedRanges() const {
    // Selecting rows selects every column of them: take each row range once.
    ev::Ranges out;
    QVector<QPair<int, int>> rows;
    for (const QItemSelectionRange &range : m_view->selectionModel()->selection())
        rows.append({range.top(), range.bottom()});
    std::sort(rows.begin(), rows.end());
    for (const auto &r : rows) {
        if (!out.isEmpty() && static_cast<int>(out.last().second) + 1 >= r.first)
            out.last().second = qMax<quint32>(out.last().second, static_cast<quint32>(r.second));
        else
            out.append({static_cast<quint32>(r.first), static_cast<quint32>(r.second)});
    }
    return out;
}
