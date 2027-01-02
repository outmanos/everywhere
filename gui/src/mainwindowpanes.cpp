#include "settingsfile.h"
#include "i18n.h"
// Split view: the window can show several panes side by side or stacked, each with tabs of its own.
//
// There is one working window (the search box, the list, the find bar: the "workspace") and every command acts on it.
// It sits in one pane, the host. The other panes show their current tab in a MirrorPane: its own tab bar, the search
// and a list of its own that follows the index. Clicking such a pane (or one of its tabs) moves the workspace there and
// puts the tab in it, as clicking a tab always did.
#include "appsettings.h"
#include "mainwindow.h"
#include "resultmodel.h"
#include "splitview.h"
#include <QComboBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QSettings>
#include <QHash>
#include <QSet>
#include <QSplitter>
#include <QTimer>
#include <QRegularExpression>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScreen>
#include <QScrollBar>
#include <QStorageInfo>
#include <QTableView>
#include <QVBoxLayout>

void MainWindow::noteView(const QTableView *view, const ResultModel *model, TabState *state) {
    const QModelIndex now = view->currentIndex();
    state->current = now.isValid() ? now.row() : -1;
    const ev::Row *file = now.isValid() ? model->loadedRow(now.row()) : nullptr;
    state->currentFile = file ? FileAt{now.row(), file->path} : FileAt{};
    QVector<QPair<int, int>> rows;
    for (const QItemSelectionRange &range : view->selectionModel()->selection()) rows.append({range.top(), range.bottom()});
    std::sort(rows.begin(), rows.end());
    state->selected.clear();
    for (const auto &r : std::as_const(rows)) {
        if (!state->selected.isEmpty() && state->selected.last().second + 1 >= r.first) state->selected.last().second = qMax(state->selected.last().second, r.second);
        else state->selected.append(r);
    }
    ev::Ranges ranges;
    for (const auto &r : std::as_const(state->selected)) ranges.append({static_cast<quint32>(r.first), static_cast<quint32>(r.second)});
    state->version = model->version();
    state->filesKnown = filesIn(model, ranges, &state->files);
}

void MainWindow::restorePaneView(QTableView *view, ResultModel *model, const TabState &state, QAbstractItemView *scrollView) {
    // The files, wherever they are now. Rows that do not come (of a list taken over from another view, say) are known by
    // number as long as it is the same list; in another one such a file is not selected any more.
    const bool sameList = state.version == model->version();
    QItemSelection selection, one;
    if ((!rowsOf(model, state.files, &selection) || !state.filesKnown) && sameList) {
        selection.clear();
        for (const auto &range : state.selected)
            if (range.first >= 0 && range.first < model->rowCount())
                selection.select(model->index(range.first, 0), model->index(qMin(range.second, model->rowCount() - 1), ResultModel::ColumnCount - 1));
    }
    int current = sameList ? state.current : -1;
    if (!state.currentFile.path.isEmpty() && rowsOf(model, {state.currentFile}, &one)) current = one.isEmpty() ? -1 : one.first().top();
    view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (current >= 0 && current < model->rowCount())
        view->selectionModel()->setCurrentIndex(model->index(current, 0), QItemSelectionModel::NoUpdate);
    scrollView->verticalScrollBar()->setValue(qMin(state.scroll, scrollView->verticalScrollBar()->maximum()));
}

QString MainWindow::tabTitleFor(const TabState &t) const {
    QString text = t.query.trimmed();
    if (const QString folders = foldersTitle(t.folders); !folders.isEmpty()) text += (text.isEmpty() ? QString() : QStringLiteral(" - ")) + folders;
    if (text.isEmpty()) text = I18n::text("New Tab");
    if (text.size() > 24) text = text.left(23) + QChar(0x2026);
    return text;
}

MainWindow::PaneInfo *MainWindow::paneById(int id) const {
    for (PaneInfo *p : m_panes)
        if (p->id == id) return p;
    return nullptr;
}

// The first pane is the working one and holds the workspace.
void MainWindow::setupPanes(QWidget *workspace) {
    m_workspace = workspace;
    m_paneRoot = new PaneSplitter(Qt::Horizontal);
    m_paneRoot->setObjectName(QStringLiteral("paneRoot"));
    m_paneRoot->setChildrenCollapsible(false);
    PaneInfo *first = newPane({}, 0);
    m_paneRoot->addWidget(first->slot);
    first->slot->layout()->addWidget(workspace);
    m_host = first;
    m_panes << first;
    static_cast<PaneTabBar *>(m_tabs)->setPaneId(first->id);
}

MainWindow::PaneInfo *MainWindow::newPane(const QVector<TabState> &states, int current) {
    auto *p = new PaneInfo;
    p->id = m_nextPaneId++;
    p->states = states;
    p->current = current;
    p->slot = new PaneSlot(p->id);
    auto *layout = new QVBoxLayout(p->slot);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    connect(p->slot, &PaneSlot::tabDropped, this, [this, p](int pane, int tab, DropZone zone) { onTabDropped(p, pane, tab, zone); });
    p->slot->setZonePolicy([this, p](DropZone zone, int sourcePane, int sourceTabs) { return dropAllowed(p, zone, sourcePane, sourceTabs); });
    return p;
}

// The tabs of the working pane, as they are in the window, into its record.
void MainWindow::syncHostPane() {
    if (!m_host || m_states.isEmpty()) return;
    saveTabState();
    m_host->states = m_states;
    m_host->current = m_currentTab;
}

// The record of the working pane into the window: its tabs, and the search of the current one.
void MainWindow::loadHostFromRecord() {
    m_states = m_host->states;
    m_currentTab = qBound(0, m_host->current, m_states.size() - 1);
    m_switching = true;
    while (m_tabs->count() > 0) m_tabs->removeTab(m_tabs->count() - 1);
    for (const TabState &t : std::as_const(m_states)) m_tabs->addTab(tabTitleFor(t));
    m_tabs->setCurrentIndex(m_currentTab);
    m_switching = false;
    static_cast<PaneTabBar *>(m_tabs)->setPaneId(m_host->id);
    loadTabState(m_currentTab);
    m_pendingView = m_states[m_currentTab];
    m_hasPendingView = !m_pendingView.resultsKey.isEmpty();
    updateTabBarVisible();
    if (m_host->mirror && m_pendingView.resultsKey == m_host->mirrorKey &&
        m_hasPendingView && m_model->seedSnapshot(*m_host->mirror->model())) {
        m_resultsKey = m_resultsPlainKey = viewKey();
        m_restoreScroll = m_pendingView.scroll;
        restorePaneView(m_view, m_model, m_pendingView, activeView());
    }
    runSearch();
}

void MainWindow::ensureMirror(PaneInfo *pane) {
    if (pane->mirror) return;
    pane->mirror = new MirrorPane(m_socketPath, pane->id);
    pane->mirror->query()->setAcceptDrops(true);
    pane->mirror->query()->setProperty("searchDropPane", pane->id);
    pane->mirror->query()->installEventFilter(this);
    const int paneId = pane->id;
    connect(pane->mirror->model(), &ResultModel::searchFinished, pane->mirror, [this, paneId](bool ok) {
        PaneInfo *pane = paneById(paneId);
        if (!pane) return;
        if (!ok) pane->mirrorRequestKey.clear();
        // (Without a new list the one from before stays, but not with what was selected when the pane last stood beside.)
        if (pane != m_host) restoreMirrorView(pane);
        else pane->mirrorRestorePending = false;
    });
    connect(pane->mirror->model(), &ResultModel::filesDropped, this, &MainWindow::onFilesDropped);
    connect(pane->mirror->model(), &ResultModel::filesTaken, this, &MainWindow::onFilesTaken);
    connect(pane->mirror->model(), &ResultModel::listReplaced, pane->mirror, [this, paneId] {
        if (PaneInfo *pane = paneById(paneId); pane && pane != m_host) refreshMirror(pane, true);
    });
    // The mirror outlives its pane by a moment, and what was clicked in it may be told only then.
    connect(pane->mirror, &MirrorPane::activateRequested, this, [this, paneId](int tab) { activatePane(paneById(paneId), tab); });
    connect(pane->mirror, &MirrorPane::resultsActivateRequested, this, [this, paneId] { activatePane(paneById(paneId), -1, true); });
    connect(pane->mirror->tabs(), &PaneTabBar::tabDraggedOut, this, [this, paneId](int tab, const QPoint &mouse, const QPoint &grip) { moveTabToNewWindow(paneId, tab, &mouse, grip); });
    connect(pane->mirror, &MirrorPane::tabCloseRequested, this, [this, paneId](int tab) { closePaneTab(paneById(paneId), tab); });
    connect(pane->mirror, &MirrorPane::tabMoved, this, [this, paneId](int from, int to) {
        PaneInfo *pane = paneById(paneId);
        if (!pane) return;
        pane->states.move(from, to);
        pane->current = pane->mirror->tabs()->currentIndex();
    });
}

// The workspace goes to another pane; the pane it leaves shows its tab in a mirror.
void MainWindow::moveWorkspaceTo(PaneInfo *pane) {
    PaneInfo *old = m_host;
    if (old == pane) return;
    old->slot->layout()->removeWidget(m_workspace);
    if (pane->mirror) {
        pane->slot->layout()->removeWidget(pane->mirror);
        pane->mirror->hide();
    }
    pane->slot->layout()->addWidget(m_workspace);
    m_workspace->show();
    m_host = pane;
    if (!old->states.isEmpty()) {
        ensureMirror(old);
        old->slot->layout()->addWidget(old->mirror);
        old->mirror->show();
    }
}

// Makes a pane the working one, on one of its tabs.
void MainWindow::activatePane(PaneInfo *pane, int tab, bool focusResults) {
    if (!pane) return;
    if (pane == m_host) {
        if (tab >= 0 && tab != m_currentTab) setCurrentTab(tab);
        if (focusResults) activeView()->setFocus(Qt::MouseFocusReason);
        else m_search->setFocus();
        return;
    }
    rememberSearch();
    syncHostPane();
    PaneInfo *old = m_host;
    const quint64 leavingVersion = m_model->version();
    const bool updates = m_paneRoot->updatesEnabled();
    m_paneRoot->setUpdatesEnabled(false);
    ensureMirror(old);
    if (old->mirrorKey != viewKey() || old->mirror->model()->version() == 0)
        old->mirrorSeeded = old->mirror->model()->seedSnapshot(*m_model);
    if (tab >= 0 && tab < pane->states.size()) pane->current = tab;
    // Clicked in its list: what was selected and where it was scrolled to goes with it into the working window.
    if (tab < 0 && pane->mirror && !pane->states.isEmpty() && !pane->mirrorKey.isEmpty()) {
        TabState &state = pane->states[qBound(0, pane->current, static_cast<int>(pane->states.size()) - 1)];
        QTableView *v = pane->mirror->view();
        state.resultsKey = pane->mirrorKey;
        state.scroll = v->verticalScrollBar()->value();
        noteView(v, pane->mirror->model(), &state);
    }
    moveWorkspaceTo(pane);
    old->slot->layout()->activate();
    pane->slot->layout()->activate();
    m_workspace->layout()->activate();
    loadHostFromRecord();
    refreshMirror(old, old->mirror->model()->version() != leavingVersion, true);
    if (focusResults) activeView()->setFocus(Qt::MouseFocusReason);
    else m_search->setFocus();
    m_paneRoot->setUpdatesEnabled(updates);
}

void MainWindow::refreshMirrors(bool force) {
    for (PaneInfo *p : m_panes)
        if (p != m_host) refreshMirror(p, force);
}

void MainWindow::restoreMirrorView(PaneInfo *pane) {
    if (!pane->mirrorRestorePending) return;
    pane->mirrorRestorePending = false;
    const TabState &state = pane->mirrorRestore;
    if (state.resultsKey != pane->mirrorKey) return;
    restorePaneView(pane->mirror->view(), pane->mirror->model(), state, pane->mirror->view());
}

// What the mirror of a pane shows: its tabs, the search of the current one, and that search's results.
void MainWindow::refreshMirror(PaneInfo *p, bool force, bool restoreView) {
    if (!p || p == m_host || !p->mirror || p->states.isEmpty()) return;
    QStringList titles, tips;
    for (const TabState &t : std::as_const(p->states)) {
        titles << tabTitleFor(t);
        tips << t.query;
    }
    p->current = qBound(0, p->current, p->states.size() - 1);
    p->mirror->setTabs(titles, tips, p->current);
    const TabState state = p->states[p->current];
    // The search the tab stands for is worked out by the window's own rules, by putting the tab in the window for a
    // moment and taking the search back out.
    syncHostPane();
    const TabState mine = m_states[m_currentTab];
    const bool typing = m_debounce.isActive(), typed = m_typed;
    applyTabState(state);
    const QString key = viewKey();
    const bool empty = m_options.hideResultsWhenEmpty && fullQuery().trimmed().isEmpty() && foldersTerm().isEmpty();
    const QString query = empty ? QStringLiteral("size:<0") : searchQuery();
    const quint8 flags = requestFlags() & ~ev::KeepSelection;
    const quint8 sort = sortKey();
    const QString sortProperty = sortProperties();
    const int match = matchOptionBits() | searchRuleBits();
    const bool wantProps = m_model->wantProps();
    const QString requestKey = QStringLiteral("%1\x1f%2\x1f%3\x1f%4\x1f%5").arg(query).arg(flags).arg(sort).arg(match).arg(wantProps);
    applyTabState(mine);
    if (typing) m_debounce.start();
    m_typed = typed;
    ResultModel *model = p->mirror->model();
    const bool same = p->mirrorRequestKey == requestKey;
    p->mirrorKey = key;
    if (restoreView && state.resultsKey == key) {
        p->mirrorRestore = state;
        p->mirrorRestorePending = true;
    } else if (restoreView) {
        // Left with a search that was not made yet: what was selected when the pane last stood beside is not selected now.
        p->mirrorRestorePending = false;
        p->mirror->view()->selectionModel()->clear();
    }
    model->setMatchOverride(match);
    model->setSortOverride(m_sortOptions);
    model->setSortProperty(sortProperty);
    model->setWantProps(wantProps);
    const bool stale = !model->isSearching() && model->version() != m_model->version();
    if (p->mirrorSeeded && p->mirrorRestorePending) {
        restoreMirrorView(p);
        p->mirrorRestorePending = true;
    }
    if (force || !same || stale || p->mirrorSeeded) {
        // The same list again: what is selected in it is found by its files. (While a search is out, what the one before
        // it was to restore still holds.)
        if (same && !p->mirrorRestorePending) {
            p->mirrorRestore = {};
            p->mirrorRestore.resultsKey = key;
            p->mirrorRestore.scroll = p->mirror->view()->verticalScrollBar()->value();
            noteView(p->mirror->view(), model, &p->mirrorRestore);
            p->mirrorRestorePending = true;
        }
        p->mirrorRequestKey = requestKey;
        model->search(query, flags, sort, same || p->mirrorSeeded);
        p->mirrorSeeded = false;
    } else if (!model->isSearching()) restoreMirrorView(p);
    p->mirror->query()->setText(state.query);
    QTableView *v = p->mirror->view();
    v->horizontalHeader()->restoreState(m_view->horizontalHeader()->saveState());
    v->horizontalHeader()->setSortIndicator(state.sortColumn, static_cast<Qt::SortOrder>(state.sortOrder));
    v->verticalHeader()->setMinimumSectionSize(m_view->verticalHeader()->minimumSectionSize());
    v->verticalHeader()->setDefaultSectionSize(m_view->verticalHeader()->defaultSectionSize());
    v->horizontalHeader()->setFixedHeight(m_view->horizontalHeader()->height());
    v->horizontalHeader()->setDefaultAlignment(m_view->horizontalHeader()->defaultAlignment());
    v->setStyleSheet(m_view->styleSheet());
    v->setFont(m_view->font());
    v->setDefaultDropAction(dragDropAction());
}

// A tab dropped on a pane: into it (middle), or beside it (an edge), where it becomes a pane of its own.
void MainWindow::onTabDropped(PaneInfo *target, int sourcePane, int sourceTab, DropZone zone) {
    PaneInfo *source = paneById(sourcePane);
    if (!source || zone == DropZone::None) return;
    if (zone == DropZone::Center && source == target) return;
    syncHostPane();
    if (sourceTab < 0 || sourceTab >= source->states.size()) return;
    if (!dropAllowed(target, zone, sourcePane, static_cast<int>(source->states.size()))) return;
    const TabState moved = source->states.takeAt(sourceTab);
    if (sourceTab < source->current || source->current >= source->states.size()) source->current = qMax(0, source->current - 1);
    PaneInfo *receiver = target;
    if (zone == DropZone::Center) {
        target->states.append(moved);
        target->current = static_cast<int>(target->states.size()) - 1;
    } else {
        receiver = splitPane(target, zone == DropZone::Left || zone == DropZone::Right ? Qt::Horizontal : Qt::Vertical, zone == DropZone::Right || zone == DropZone::Bottom, {moved});
    }
    finishMove(receiver, source);
}

// A tab leaves this window, with its place in the list and what is selected there.
bool MainWindow::takeTab(int paneId, int tab, TabState *taken) {
    PaneInfo *pane = paneById(paneId);
    if (!pane) return false;
    rememberSearch();
    syncHostPane();
    if (tab < 0 || tab >= pane->states.size() || (pane->states.size() == 1 && m_panes.size() == 1)) return false;
    const bool shown = tab == pane->current;
    *taken = pane->states.takeAt(tab);
    if (tab < pane->current || pane->current >= pane->states.size()) pane->current = qMax(0, pane->current - 1);
    if (pane->states.isEmpty()) {
        if (pane != m_host) { removePane(pane); return true; }
        const int at = static_cast<int>(m_panes.indexOf(pane));
        finishMove(m_panes[at > 0 ? at - 1 : at + 1], pane);
    } else if (pane != m_host) {
        refreshMirror(pane);
    } else if (shown) {
        loadHostFromRecord();
    } else {
        m_switching = true;
        m_states = pane->states;
        m_tabs->removeTab(tab);
        m_currentTab = pane->current;
        m_switching = false;
        updateTabBarVisible();
    }
    return true;
}

// A tab of another window comes here. `alone`: in place of the one tab of a window made for it.
void MainWindow::receiveTab(const TabState &tab, int at, bool alone) {
    syncHostPane();
    if (alone) m_host->states.clear();
    at = at < 0 ? static_cast<int>(m_host->states.size()) : qMin(at, static_cast<int>(m_host->states.size()));
    m_host->states.insert(at, tab);
    m_host->current = at;
    loadHostFromRecord();
}

bool MainWindow::moveTabToWindow(int pane, int tab, MainWindow *target, int at) {
    TabState moved;
    if (!target || target == this || !takeTab(pane, tab, &moved)) return false;
    target->rememberSearch();
    target->receiveTab(moved, at, false);
    target->bringToFront({});
    return true;
}

MainWindow *MainWindow::moveTabToNewWindow(int pane, int tab, const QPoint *mouse, const QPoint &grip) {
    const QByteArray columns = m_view->horizontalHeader()->saveState();
    const QList<int> shown = shownColumns();
    const QSize area = isMaximized() || isFullScreen() ? normalGeometry().size() : size();
    const QPoint row = m_tabSpace->isVisible() || m_tabs->isVisible() ? m_tabs->mapTo(this, QPoint()) : QPoint();
    TabState moved;
    if (!takeTab(pane, tab, &moved)) return nullptr;
    MainWindow *window = createWindow(false);
    window->m_tabArrived = true;
    window->m_showingColumns = true;
    window->m_view->horizontalHeader()->restoreState(columns);
    window->m_showingColumns = false;
    window->m_view->horizontalHeader()->setSectionsMovable(true);
    window->showColumns(shown, false);
    window->setWindowState(window->windowState() & ~Qt::WindowMaximized);
    window->resize(area);
    if (mouse) {
        // The tab stays under the mouse, as far as the screen has room for the top of the window.
        QPoint to = *mouse - row - grip;
        if (const QScreen *screen = QGuiApplication::screenAt(*mouse)) {
            const QRect room = screen->availableGeometry();
            to = {qBound(room.left() - area.width() / 2, to.x(), room.right() - area.width() / 2), qBound(room.top(), to.y(), qMax(room.top(), room.bottom() - 60))};
        }
        window->move(to);
    }
    window->receiveTab(moved, 0, true);
    // A window that searches a file list or an ETP server: so does the one the tab is in now.
    if (m_model->isRemote()) {
        window->m_etpLinkType = m_etpLinkType;
        window->m_model->connectEtp(m_model->remoteSettings());
    } else if (!m_fileListPath.isEmpty()) {
        window->openFileList(m_fileListPath);
    }
    window->show();
    window->raise();
    window->activateWindow();
    window->m_search->setFocus();
    return window;
}

// After tabs changed hands: the receiver becomes the working pane, and a pane left without tabs goes.
void MainWindow::finishMove(PaneInfo *receiver, PaneInfo *emptied) {
    rememberSearch();
    PaneInfo *left = m_host;
    moveWorkspaceTo(receiver);
    if (emptied && emptied->states.isEmpty() && emptied != m_host) removePane(emptied);
    loadHostFromRecord();
    // The pane left shows what was selected in it now, not what its list had when it was last beside another (#368).
    if (m_panes.contains(left)) refreshMirror(left, false, true);
    refreshMirrors();
    m_search->setFocus();
}

// The columns of the layout, each a list of panes from top to bottom.
QList<QList<MainWindow::PaneInfo *>> MainWindow::paneColumns() const {
    QList<QList<PaneInfo *>> columns;
    for (int i = 0; i < m_paneRoot->count(); ++i) {
        QList<PaneInfo *> column;
        QWidget *w = m_paneRoot->widget(i);
        if (auto *stack = qobject_cast<QSplitter *>(w)) {
            for (int r = 0; r < stack->count(); ++r)
                if (auto *slot = qobject_cast<PaneSlot *>(stack->widget(r))) column << paneById(slot->paneId());
        } else if (auto *slot = qobject_cast<PaneSlot *>(w)) {
            column << paneById(slot->paneId());
        }
        column.removeAll(nullptr);
        if (!column.isEmpty()) columns << column;
    }
    return columns;
}

// Whether the layout (columns up to Options > Appearance, panes in a column up to its rows) has room to split a pane in
// this direction, with one pane about to leave (a tab that was alone in it is being moved).
bool MainWindow::splitPermitted(PaneInfo *target, Qt::Orientation orientation, PaneInfo *leaving) const {
    QList<QList<PaneInfo *>> columns = paneColumns();
    for (auto &column : columns) column.removeAll(leaving);
    columns.removeIf([](const QList<PaneInfo *> &c) { return c.isEmpty(); });
    if (orientation == Qt::Horizontal) return columns.size() < qMax(1, m_options.splitColumns);
    for (const auto &column : std::as_const(columns))
        if (column.contains(target)) return column.size() < qMax(1, m_options.splitRows);
    return false;
}

// Whether a zone of a pane takes the tab that is being dragged (from a pane, which has this many tabs).
bool MainWindow::dropAllowed(PaneInfo *target, DropZone zone, int sourcePane, int sourceTabs) const {
    if (zone == DropZone::None) return false;
    PaneInfo *source = paneById(sourcePane);
    if (!source) return false;
    if (zone == DropZone::Center) return source != target;
    sourceTabs = source == m_host ? m_states.size() : source->states.size();
    // The only tab of a pane cannot be split off the pane it is in.
    if (source == target && sourceTabs <= 1) return false;
    // Moved out of a pane that has nothing else, the pane goes: that makes room.
    PaneInfo *leaving = source != target && sourceTabs <= 1 ? source : nullptr;
    if (leaving) {
        const auto columns = paneColumns();
        int sourceColumn = -1, targetColumn = -1;
        for (int i = 0; i < columns.size(); ++i) {
            if (columns[i].contains(source)) sourceColumn = i;
            if (columns[i].contains(target)) targetColumn = i;
        }
        if (sourceColumn >= 0 && targetColumn >= 0) {
            if (columns[sourceColumn].size() == 1 &&
                ((zone == DropZone::Left && sourceColumn + 1 == targetColumn) ||
                 (zone == DropZone::Right && sourceColumn == targetColumn + 1))) return false;
            if (sourceColumn == targetColumn) {
                const int from = columns[sourceColumn].indexOf(source), to = columns[targetColumn].indexOf(target);
                if ((zone == DropZone::Top && from + 1 == to) || (zone == DropZone::Bottom && from == to + 1)) return false;
            }
        }
    }
    return splitPermitted(target, zone == DropZone::Left || zone == DropZone::Right ? Qt::Horizontal : Qt::Vertical, leaving);
}

// A new pane next to (or below) another, holding these tabs. The layout is columns side by side, each one pane or a
// stack of panes: a split to the side makes a column, a split above or below stacks.
MainWindow::PaneInfo *MainWindow::splitPane(PaneInfo *target, Qt::Orientation orientation, bool after, const QVector<TabState> &tabs) {
    PaneInfo *created = newPane(tabs, 0);
    m_panes << created;
    m_paneRoot->setOrientation(Qt::Horizontal);
    auto *parent = qobject_cast<QSplitter *>(target->slot->parentWidget());
    if (orientation == Qt::Horizontal) {
        QWidget *column = parent == m_paneRoot ? static_cast<QWidget *>(target->slot) : static_cast<QWidget *>(parent);
        const int at = m_paneRoot->indexOf(column);
        m_paneRoot->insertWidget(at + (after ? 1 : 0), created->slot);
        m_paneRoot->setSizes(QList<int>(m_paneRoot->count(), 1000));
    } else if (parent == m_paneRoot) {
        const QList<int> sizes = m_paneRoot->sizes();
        const int at = m_paneRoot->indexOf(target->slot);
        auto *column = new QSplitter(Qt::Vertical);
        column->setChildrenCollapsible(false);
        m_paneRoot->insertWidget(at, column);
        column->addWidget(target->slot);
        if (after) column->addWidget(created->slot); else column->insertWidget(0, created->slot);
        column->setSizes({1000, 1000});
        m_paneRoot->setSizes(sizes);
    } else {
        parent->insertWidget(parent->indexOf(target->slot) + (after ? 1 : 0), created->slot);
        parent->setSizes(QList<int>(parent->count(), 1000));
    }
    return created;
}

// Takes a pane (not the working one) out of the layout.
void MainWindow::removePane(PaneInfo *pane) {
    if (!pane || pane == m_host) return;
    auto *parent = qobject_cast<QSplitter *>(pane->slot->parentWidget());
    pane->slot->hide();
    pane->slot->setParent(nullptr);
    pane->slot->deleteLater();
    m_panes.removeOne(pane);
    delete pane;
    // A splitter left with one child is not needed any more (the first one stays, and takes the direction back).
    while (parent && parent != m_paneRoot && parent->count() == 1) {
        auto *grand = qobject_cast<QSplitter *>(parent->parentWidget());
        QWidget *only = parent->widget(0);
        const int at = grand->indexOf(parent);
        const QList<int> sizes = grand->sizes();
        grand->insertWidget(at, only);
        parent->hide();
        parent->setParent(nullptr);
        parent->deleteLater();
        grand->setSizes(sizes);
        parent = grand;
    }
    updateTabBarVisible();
}

// A tab of a pane that is not the working one is closed.
void MainWindow::closePaneTab(PaneInfo *pane, int tab) {
    if (!pane || pane == m_host || tab < 0 || tab >= pane->states.size()) return;
    rememberClosedTab(pane->states[tab]);
    pane->states.removeAt(tab);
    if (pane->states.isEmpty()) {
        removePane(pane);
        return;
    }
    if (tab < pane->current || pane->current >= pane->states.size()) pane->current = qMax(0, pane->current - 1);
    refreshMirror(pane);
}

// Split View: the working pane is split, and the new pane starts as a copy of its tab.
void MainWindow::splitView(Qt::Orientation orientation) {
    if (!splitPermitted(m_host, orientation, nullptr)) {
        setStatus(I18n::text("There is no room for another pane there. Options sets how many fit."), true);
        return;
    }
    syncHostPane();
    TabState copy = m_states[m_currentTab];
    copy.resultsKey.clear();
    PaneInfo *created = splitPane(m_host, orientation, true, {copy});
    finishMove(created, nullptr);
}

// The working pane goes. Its tabs join the pane next to it (with the one that was being worked in still the current
// one), or are dropped when the pane is going because its last tab was closed.
void MainWindow::closePane(bool keepTabs) {
    if (m_panes.size() < 2) return;
    syncHostPane();
    const int at = static_cast<int>(m_panes.indexOf(m_host));
    PaneInfo *old = m_host;
    PaneInfo *receiver = m_panes[at > 0 ? at - 1 : at + 1];
    if (keepTabs) {
        receiver->current = static_cast<int>(receiver->states.size()) + old->current;
        receiver->states += old->states;
    }
    old->states.clear();
    finishMove(receiver, old);
}

// Every pane's tabs into the first one, with the tab that was being worked in still the current one.
void MainWindow::unsplit() {
    if (m_panes.size() < 2) return;
    syncHostPane();
    PaneInfo *first = m_panes.first();
    QVector<TabState> all;
    int current = 0;
    for (PaneInfo *p : std::as_const(m_panes)) {
        if (p == m_host) current = static_cast<int>(all.size()) + p->current;
        all += p->states;
    }
    const QVector<PaneInfo *> others = QVector<PaneInfo *>(m_panes.begin() + 1, m_panes.end());
    first->states = all;
    first->current = current;
    for (PaneInfo *p : others) p->states.clear();
    moveWorkspaceTo(first);
    for (PaneInfo *p : others) removePane(p);
    loadHostFromRecord();
}


void MainWindow::dropTab(int targetPane, int sourcePaneId, int sourceTab, int zone) {
    if (targetPane >= 0 && targetPane < m_panes.size()) onTabDropped(m_panes[targetPane], sourcePaneId, sourceTab, static_cast<DropZone>(zone));
}

void writeTab(QSettings &settings, const TabState &t);
QVector<TabState> readTabs(AppSettings &settings, const QString &array, int filterCount);

namespace {
// The layout as text: h(a/b) and v(a/b) are splitters side by side and stacked; a number is the pane that is there.
QString layoutText(QWidget *w, const QHash<QWidget *, int> &index) {
    if (auto *splitter = qobject_cast<QSplitter *>(w)) {
        QStringList parts;
        for (int i = 0; i < splitter->count(); ++i) parts << layoutText(splitter->widget(i), index);
        // Not a comma: the settings file reads those back as a list.
        return QString(splitter->orientation() == Qt::Horizontal ? QLatin1Char('h') : QLatin1Char('v')) + QLatin1Char('(') + parts.join(QLatin1Char('/')) + QLatin1Char(')');
    }
    return QString::number(index.value(w, 0));
}

constexpr int LayoutLimit = 6;

struct LayoutNode {
    int pane = -1;                 // a pane, or -1 for a splitter
    Qt::Orientation orientation = Qt::Horizontal;
    QList<LayoutNode> children;
};

bool parseLayout(const QString &text, int &at, LayoutNode *out, int panes, QSet<int> &seen, int depth) {
    if (at >= text.size() || depth > 6) return false;
    const QChar c = text[at];
    if (c.isDigit()) {
        int n = 0;
        while (at < text.size() && text[at].isDigit()) n = n * 10 + text[at++].digitValue();
        if (n >= panes || seen.contains(n)) return false;
        seen.insert(n);
        out->pane = n;
        return true;
    }
    if ((c != QLatin1Char('h') && c != QLatin1Char('v')) || at + 1 >= text.size() || text[at + 1] != QLatin1Char('(')) return false;
    out->orientation = c == QLatin1Char('h') ? Qt::Horizontal : Qt::Vertical;
    at += 2;
    for (;;) {
        LayoutNode child;
        if (!parseLayout(text, at, &child, panes, seen, depth + 1)) return false;
        out->children << child;
        if (at >= text.size()) return false;
        if (text[at] == QLatin1Char('/')) { ++at; continue; }
        if (text[at] == QLatin1Char(')')) { ++at; break; }
        return false;
    }
    return out->children.size() >= 1;
}
}

// The panes and how they are laid out, for the next run. The first pane's tabs stay where older versions kept them.
void MainWindow::savePanes(QSettings &settings) {
    syncHostPane();
    PaneInfo *first = m_panes.first();
    settings.beginWriteArray(QStringLiteral("tabs"), static_cast<int>(first->states.size()));
    for (int i = 0; i < first->states.size(); ++i) {
        settings.setArrayIndex(i);
        writeTab(settings, first->states[i]);
    }
    settings.endArray();
    settings.setValue(QStringLiteral("currentTab"), first->current);
    for (const QString &key : settings.allKeys())
        if (key.startsWith(QStringLiteral("paneTabs")) || key.startsWith(QStringLiteral("paneCurrent"))) settings.remove(key);
    if (m_panes.size() < 2) {
        settings.remove(QStringLiteral("paneLayout"));
        settings.remove(QStringLiteral("paneHost"));
        return;
    }
    QHash<QWidget *, int> index;
    for (int i = 0; i < m_panes.size(); ++i) index.insert(m_panes[i]->slot, i);
    settings.setValue(QStringLiteral("paneLayout"), layoutText(m_paneRoot, index));
    // How wide and tall each splitter's parts are, splitter by splitter in the order of the layout text.
    QStringList sizes;
    std::function<void(QWidget *)> collect = [&](QWidget *w) {
        auto *splitter = qobject_cast<QSplitter *>(w);
        if (!splitter) return;
        QStringList one;
        for (int size : splitter->sizes()) one << QString::number(size);
        sizes << one.join(QLatin1Char(':'));
        for (int i = 0; i < splitter->count(); ++i) collect(splitter->widget(i));
    };
    collect(m_paneRoot);
    settings.setValue(QStringLiteral("paneSizes"), sizes);
    settings.setValue(QStringLiteral("paneHost"), static_cast<int>(m_panes.indexOf(m_host)));
    for (int i = 1; i < m_panes.size(); ++i) {
        const PaneInfo *p = m_panes[i];
        settings.beginWriteArray(QStringLiteral("paneTabs%1").arg(i), static_cast<int>(p->states.size()));
        for (int t = 0; t < p->states.size(); ++t) {
            settings.setArrayIndex(t);
            writeTab(settings, p->states[t]);
        }
        settings.endArray();
        settings.setValue(QStringLiteral("paneCurrent%1").arg(i), p->current);
    }
}

// The panes of the last run, when the tabs of the last run are opened again.
void MainWindow::restorePanes() {
    if (!m_options.restoreTabs || m_secondary || m_panes.size() != 1) return;
    AppSettings settings;
    QString text = settings.value(QStringLiteral("paneLayout")).toString();
    text.remove(QLatin1Char(' '));
    if (text.isEmpty()) return;
    // The layout must make sense: every pane once, and no more than the limit.
    int count = 0;
    for (int i = 0; i < 12; ++i)
        if (settings.contains(QStringLiteral("paneCurrent%1").arg(i)) || i == 0) ++count;
    if (count < 2 || count > LayoutLimit) return;
    LayoutNode root;
    QSet<int> seen;
    int at = 0;
    if (!parseLayout(text, at, &root, count, seen, 0) || at != text.size() || seen.size() != count || root.pane >= 0) return;
    // The shape the window builds: columns side by side, each a pane or a stack of panes.
    if (root.orientation != Qt::Horizontal) return;
    for (const LayoutNode &column : root.children)
        if (column.pane < 0 && (column.orientation != Qt::Vertical || std::any_of(column.children.begin(), column.children.end(), [](const LayoutNode &n) { return n.pane < 0; }))) return;
    for (int i = 1; i < count; ++i) {
        QVector<TabState> states = readTabs(settings, QStringLiteral("paneTabs%1").arg(i), m_filter->count());
        if (states.isEmpty()) return;
        PaneInfo *p = newPane(states, qBound(0, settings.value(QStringLiteral("paneCurrent%1").arg(i)).toInt(), static_cast<int>(states.size()) - 1));
        m_panes << p;
        ensureMirror(p);
        p->slot->layout()->addWidget(p->mirror);
    }
    // Build the splitters. The first pane's slot is taken out of the root and put back in its place.
    PaneInfo *first = m_panes.first();
    first->slot->setParent(nullptr);
    std::function<void(QSplitter *, const LayoutNode &)> fill = [&](QSplitter *splitter, const LayoutNode &node) {
        splitter->setOrientation(node.orientation);
        for (const LayoutNode &child : node.children) {
            if (child.pane >= 0) {
                splitter->addWidget(m_panes[child.pane]->slot);
            } else {
                auto *inner = new QSplitter(child.orientation);
                inner->setChildrenCollapsible(false);
                splitter->addWidget(inner);
                fill(inner, child);
            }
        }
        splitter->setSizes(QList<int>(splitter->count(), 1000));
    };
    fill(m_paneRoot, root);
    // The sizes the splitters had; what does not fit the layout is left at equal parts.
    {
        const QStringList sizes = settings.value(QStringLiteral("paneSizes")).toStringList();
        int next = 0;
        std::function<void(QWidget *)> apply = [&](QWidget *w) {
            auto *splitter = qobject_cast<QSplitter *>(w);
            if (!splitter) return;
            if (next < sizes.size()) {
                QList<int> list;
                bool ok = true;
                for (const QString &part : sizes[next].split(QLatin1Char(':'), Qt::SkipEmptyParts)) {
                    bool number = false;
                    const int value = part.toInt(&number);
                    ok = ok && number && value > 0;
                    list << value;
                }
                if (ok && list.size() == splitter->count()) splitter->setSizes(list);
            }
            ++next;
            for (int i = 0; i < splitter->count(); ++i) apply(splitter->widget(i));
        };
        apply(m_paneRoot);
    }
    const int host = qBound(0, settings.value(QStringLiteral("paneHost")).toInt(), count - 1);
    if (host != 0) activatePane(m_panes[host]);
    updateTabBarVisible();
    QTimer::singleShot(0, this, [this] { refreshMirrors(); });
}

void MainWindow::saveSession() {
    AppSettings settings;
    savePanes(settings);
}

void MainWindow::focusPane(int by) {
    if (m_panes.size() < 2) return;
    const int at = static_cast<int>(m_panes.indexOf(m_host));
    activatePane(m_panes[(at + by + static_cast<int>(m_panes.size())) % static_cast<int>(m_panes.size())]);
}

// The nearest pane whose middle lies in that direction from the working pane's, preferring one in line with it.
MainWindow::PaneInfo *MainWindow::paneToward(int dx, int dy) const {
    if (!m_host || m_panes.size() < 2) return nullptr;
    const QPoint from = m_host->slot->mapTo(this, m_host->slot->rect().center());
    PaneInfo *best = nullptr;
    qint64 bestScore = 0;
    for (PaneInfo *p : m_panes) {
        if (p == m_host) continue;
        const QPoint to = p->slot->mapTo(this, p->slot->rect().center());
        const int along = dx ? (to.x() - from.x()) * dx : (to.y() - from.y()) * dy;
        const int across = dx ? qAbs(to.y() - from.y()) : qAbs(to.x() - from.x());
        if (along <= 0) continue;
        const qint64 score = along + 2LL * across;
        if (!best || score < bestScore) best = p, bestScore = score;
    }
    return best;
}

void MainWindow::focusPaneToward(int dx, int dy) {
    if (PaneInfo *target = paneToward(dx, dy)) activatePane(target);
}

void MainWindow::moveTabToward(int dx, int dy) {
    if (PaneInfo *target = paneToward(dx, dy)) onTabDropped(target, m_host->id, m_currentTab, DropZone::Center);
}

void MainWindow::moveTabBy(int by) {
    const int to = m_currentTab + by;
    if (to < 0 || to >= m_tabs->count()) return;
    m_tabs->moveTab(m_currentTab, to);
}

// File > New Window with This Layout: the same columns and panes, at the same sizes, each with a fresh tab.
void MainWindow::newWindowWithLayout() {
    QList<int> rows, columnSizes = m_paneRoot->sizes();
    QList<QList<int>> rowSizes;
    for (const QList<PaneInfo *> &column : paneColumns()) {
        rows << static_cast<int>(column.size());
        auto *stack = qobject_cast<QSplitter *>(column.first()->slot->parentWidget());
        rowSizes << (stack && stack != m_paneRoot ? stack->sizes() : QList<int>());
    }
    MainWindow *window = createWindow();
    if (rows.size() > 1 || (rows.size() == 1 && rows.first() > 1)) window->buildLayout(rows, columnSizes, rowSizes);
    window->runSearch();
}

void MainWindow::buildLayout(const QList<int> &rows, const QList<int> &columnSizes, const QList<QList<int>> &rowSizes) {
    syncHostPane();
    TabState fresh = m_states[m_currentTab];
    fresh.resultsKey.clear();
    auto add = [&](PaneInfo *next, Qt::Orientation orientation) {
        PaneInfo *created = splitPane(next, orientation, true, {fresh});
        ensureMirror(created);
        created->slot->layout()->addWidget(created->mirror);
        return created;
    };
    QList<PaneInfo *> tops{m_host};
    for (int c = 1; c < rows.size(); ++c) tops << add(tops.last(), Qt::Horizontal);
    for (int c = 0; c < rows.size(); ++c) {
        PaneInfo *previous = tops[c];
        for (int r = 1; r < rows[c]; ++r) previous = add(previous, Qt::Vertical);
    }
    if (columnSizes.size() == m_paneRoot->count()) m_paneRoot->setSizes(columnSizes);
    for (int c = 0; c < rows.size() && c < rowSizes.size(); ++c) {
        auto *stack = qobject_cast<QSplitter *>(m_paneRoot->widget(c));
        if (stack && rowSizes[c].size() == stack->count()) stack->setSizes(rowSizes[c]);
    }
    updateTabBarVisible();
    QTimer::singleShot(0, this, [this] { refreshMirrors(); });
}

void MainWindow::moveTabToPane(int by) {
    if (m_panes.size() < 2) return;
    const int at = static_cast<int>(m_panes.indexOf(m_host));
    PaneInfo *target = m_panes[(at + by + static_cast<int>(m_panes.size())) % static_cast<int>(m_panes.size())];
    onTabDropped(target, m_host->id, m_currentTab, DropZone::Center);
}

// Whether a drop moves its files: a key held (Shift moves, Ctrl copies) decides; otherwise Options > Results > Dragging
// files does, where "System default" is what the desktop's file managers do without asking: move within one drive, copy
// to another.
bool MainWindow::dropMoves(const QStringList &sources, const QString &folder, bool move, bool explicitChoice) const {
    if (explicitChoice) return move;
    if (m_options.dragAction == 0) return true;
    if (m_options.dragAction == 1) return false;
    const QByteArray target = QStorageInfo(folder).device();
    for (const QString &source : sources)
        if (QStorageInfo(QFileInfo(source).absolutePath()).device() != target) return false;
    return true;
}

// Files were dropped on a row (of this list or of another pane's): copy or move them into its folder.
void MainWindow::onFilesDropped(const QStringList &sources, const QString &folder, bool move, bool explicitChoice) {
    if (!m_fileDrops || sources.isEmpty() || folder.isEmpty() || !reachable(QStringList(sources) << folder)) return;
    transfer(folder, sources, dropMoves(sources, folder, move, explicitChoice));
    refreshMirrors(true);
}
