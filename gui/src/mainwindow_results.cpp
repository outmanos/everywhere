#include "settingsfile.h"
#include "i18n.h"
#include "longaction.h"
#include "slowreads.h"
#include "mainwindow.h"
#include "files.h"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef far
#undef near
#else
#include <cerrno>
#include <sys/stat.h>
#endif
#include "windowsstandalone.h"
#include "menustatus.h"
#include "splitview.h"
#include "titlebar.h"
#include <QWindow>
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
#include <QScopeGuard>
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
#include "shellmenu.h"
#include "viewterms.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QIconEngine>
#ifdef Q_OS_WIN
#include "glyphs.h"
#endif

#include <QCursor>
#include <QToolTip>
#include "mainwindow_p.h"

void MainWindow::refreshKeepingSelection() {
    // While an update is out the rows on screen are numbered as the service's list no longer is: the selection sent
    // now would name other entries. The refresh follows the update instead (`onUpdateFinished`).
    if (m_model->isUpdating()) {
        m_refreshAfterUpdate = true;
        return;
    }
    // Files that moved are not selected at the moment: what is selected is what the search under way was to bring back.
    if (m_selectionComing && m_model->isSearching()) {
        const bool picked = m_hasPicked;
        const qint64 lost = m_pickedLost;
        refreshAsSelected();
        if (m_keepSelection && picked) {
            m_hasPicked = true;
            m_pickedLost = lost;
        }
        return;
    }
    // The service gets the selection first, and the search after it: they are handled in that order.
    m_selectionTimer.stop();
    m_model->setSelection(selectedRanges());
    runSearch(true);
}

// The same with what the service holds as selected, which it was sent before the list changed.
void MainWindow::refreshAsSelected() {
    m_selectionTimer.stop();
    m_restoreScroll = activeView()->verticalScrollBar()->value();
    runSearch(true);
}

// What the user selected while a refresh was under way: the rows may hold other files when it comes.
void MainWindow::notePicked() {
    const ev::Ranges ranges = selectedRanges();
    m_hasPicked = filesIn(m_model, ranges, &m_picked) || !m_picked.isEmpty();
    m_pickedLost = rowsIn(ranges) - m_picked.size();
}

qint64 MainWindow::rowsIn(const ev::Ranges &ranges) {
    qint64 rows = 0;
    for (const auto &r : ranges) rows += qint64(r.second) - r.first + 1;
    return rows;
}

bool MainWindow::filesIn(const ResultModel *model, const ev::Ranges &ranges, QList<Sought> *files) {
    constexpr qint64 most = 1000;
    files->clear();
    if (rowsIn(ranges) > most) return false;
    bool all = true;
    for (const auto &r : ranges)
        for (quint32 row = r.first; row <= r.second; ++row) {
            const ev::Row *file = model->loadedRow(static_cast<int>(row));
            if (file) files->append({static_cast<int>(row), file->path});
            else all = false;
        }
    return all;
}

void MainWindow::noteCurrent() {
    const QModelIndex now = m_view->currentIndex();
    const ev::Row *file = now.isValid() ? m_model->loadedRow(now.row()) : nullptr;
    // (Its page may have gone, or be asked for again, when the list was scrolled on.)
    const QByteArray path = file ? file->path : now.isValid() ? m_currentPath : QByteArray();
    m_soughtCurrent = path.isEmpty() ? Sought{} : Sought{now.row(), path};
}

// Where a file is now: near the row it had, or anywhere in a list of a few pages (it may have another order). -1 when it is
// not there, -2 when rows have not come yet, of which `missing` is one.
int MainWindow::rowOf(const ResultModel *model, const Sought &sought, int *missing) {
    const int rows = model->rowCount(), from = qMin(sought.row, rows - 1);
    if (from < 0) return -1;
    *missing = from;
    if (!model->loadedRow(from)) return -2;
    for (int away = 0; away < 500; ++away)
        for (int row : {from + away, from - away}) {
            const ev::Row *file = row >= 0 && row < rows ? model->loadedRow(row) : nullptr;
            if (file && file->path == sought.path) return row;
        }
    if (rows > 16 * ResultModel::PageSize) return -1;
    *missing = -1;
    for (int row = 0; row < rows; ++row) {
        const ev::Row *file = model->loadedRow(row);
        if (file && file->path == sought.path) return row;
        if (!file && *missing < 0) *missing = row;
    }
    return *missing < 0 ? -1 : -2;
}

bool MainWindow::rowsOf(const ResultModel *model, const QList<Sought> &files, QItemSelection *selection) {
    bool all = true;
    for (const Sought &file : files) {
        int missing = -1;
        int row = rowOf(model, file, &missing);
        // Asks for its page, which can be here at once: then nothing says later that it came.
        for (int pages = 0; row == -2 && pages < 20 && model->row(missing) && model->loadedRow(missing); ++pages) row = rowOf(model, file, &missing);
        if (row == -2) all = false;
        if (row >= 0) selection->select(model->index(row, 0), model->index(row, ResultModel::ColumnCount - 1));
    }
    return all;
}

// Makes a row current without selecting it or scrolling to it.
void MainWindow::placeCurrent(int row) {
    QAbstractItemView *view = activeView();
    const bool scrolls = view->hasAutoScroll();
    view->setAutoScroll(false);
    m_placing = true;
    m_view->selectionModel()->setCurrentIndex(m_model->index(row, 0), QItemSelectionModel::NoUpdate);
    m_placing = false;
    view->setAutoScroll(scrolls);
}

// Finds what `notePicked` and `noteCurrent` kept, as soon as the rows it was among are there.
void MainWindow::findSought() {
    if (m_hasPicked) {
        QItemSelection selection;
        if (!rowsOf(m_model, m_picked, &selection)) return;
        m_hasPicked = false;
        m_notSelected = std::exchange(m_pickedLost, 0);
        m_placing = true;
        m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        m_placing = false;
        // As in `onSelectionRestored`.
        const ev::Ranges chosen = selectedRanges();
        if (chosen.size() == 1 && chosen[0].first == chosen[0].second) m_anchor = m_model->index(static_cast<int>(chosen[0].first), 0);
    }
    if (m_soughtCurrent.path.isEmpty()) return;
    int missing = -1;  // a row to wait for
    int row = rowOf(m_model, m_soughtCurrent, &missing);
    for (int pages = 0; row == -2 && pages < 20 && m_model->row(missing) && m_model->loadedRow(missing); ++pages) row = rowOf(m_model, m_soughtCurrent, &missing);
    if (row != -2) missing = -1;
    if (row < 0) {
        // Further away, after a new order: among what is selected, as far as that is on a few pages.
        constexpr int mostRows = 1000, mostPages = 16;
        QSet<int> pages;
        int rows = 0;
        for (const auto &r : selectedRanges()) {
            for (int at = static_cast<int>(r.first); at <= static_cast<int>(r.second) && row < 0 && rows < mostRows; ++at, ++rows) {
                pages << at / ResultModel::PageSize;
                if (pages.size() > mostPages) break;
                const ev::Row *file = m_model->loadedRow(at);
                if (!file) missing = at;
                else if (file->path == m_soughtCurrent.path) row = at;
            }
            if (row >= 0 || rows >= mostRows || pages.size() > mostPages) break;
        }
    }
    if (row < 0 && missing >= 0) {
        // (Here at once: nothing says later that it came.)
        if (m_model->row(missing) && m_model->loadedRow(missing)) QTimer::singleShot(0, this, [this] { if (!m_searching) findSought(); });
        return;
    }
    const bool anchored = !m_anchor.isValid() || m_anchor.row() == m_soughtCurrent.row;
    m_soughtCurrent = {};
    if (row < 0) {
        m_currentPath.clear();
        // It is gone. Shift goes from the one file that is still selected then, not from whatever has its row.
        const ev::Ranges left = anchored ? selectedRanges() : ev::Ranges{};
        if (left.size() == 1 && left[0].first == left[0].second) m_anchor = m_model->index(static_cast<int>(left[0].first), 0);
        return;
    }
    if (m_view->currentIndex().row() != row) placeCurrent(row);
    if (anchored) m_anchor = m_model->index(row, 0);
}

void MainWindow::onSelectionRestored(const ev::Ranges &ranges) {
    // The user has selected something else since, or before it and the service did not take that: what it has is older.
    if (m_hasPicked || m_selectionRefused) {
        if (!m_hasPicked) m_notSelected = rowsIn(ranges);
        m_placing = true;
        m_view->clearSelection();
        m_placing = false;
        return;
    }
    QItemSelection selection;
    const int last = ResultModel::ColumnCount - 1;
    for (const auto &range : ranges)
        selection.select(m_model->index(static_cast<int>(range.first), 0), m_model->index(static_cast<int>(range.second), last));
    const qint64 lost = m_notSelected;  // what is selected again is not something else
    m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_notSelected = lost;
    if (lost > 0) updateSelectionStatus();  // only then: another message may be there
    if (ranges.size() == 1 && ranges[0].first == ranges[0].second) m_anchor = m_model->index(static_cast<int>(ranges[0].first), 0);
}

// Whether two keys (`viewKey`) are of the same search, whatever its order.
static bool sameButOrder(const QString &a, const QString &b) {
    const auto asked = [](const QString &key) { return key.section(QLatin1Char('\x1f'), 0, 1); };
    return asked(a) == asked(b);
}

void MainWindow::onSearchProgress(quint64 done, quint64 total, int phase) {
    m_phase = phase;
    if (!m_model->isSearching() || m_quietSearch || ev::Client::held()) return;
    // The service tells of a search after a quarter of a second.
    if (m_model->searchingFor() < SlowSearchMs) return;
    // What another text or filter found is not what is being looked for; the same files in a new order stay.
    if (m_model->rowCount() > 0 && !sameButOrder(m_resultsPlainKey, m_runningPlainKey)) {
        m_view->clearSelection();
        m_anchor = QModelIndex();
        m_model->clearList();
        m_resultsKey.clear();
        m_resultsPlainKey.clear();
    }
    m_progress->show();
    m_loadingLabel->hide();  // the bar says it already
    // Without a total the bar just shows that something is going on.
    m_progress->setRange(0, total > 0 ? 1000 : 0);
    if (total > 0) m_progress->setValue(static_cast<int>(1000.0 * double(qMin(done, total)) / double(total)));
    setStatus(phase == 1 ? I18n::text("Sorting...") : I18n::text("Querying..."), false);
}

void MainWindow::hideProgress() {
    m_queryTimer.stop();
    m_progress->hide();
    m_phase = 0;
}

bool MainWindow::confirmCancelQuery() {
    const bool sorting = m_phase == 1;
    bool cancel = false;
    if (m_cancelAsker) {
        cancel = m_cancelAsker(sorting);
    } else {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Everywhere"));
        box.setText(sorting ? QStringLiteral("Cancel current sort?") : QStringLiteral("Cancel current query?"));
        QPushButton *ok = box.addButton(QStringLiteral("OK"), QMessageBox::AcceptRole);
        box.addButton(QStringLiteral("Wait"), QMessageBox::RejectRole);
        box.setDefaultButton(ok);
        // Once the search has ended there is nothing left to ask about, and the new one can run.
        bool ended = false;
        connect(m_model, &ResultModel::searchFinished, &box, [&] {
            ended = true;
            box.reject();
        });
        box.exec();
        if (ended) return true;
        cancel = box.clickedButton() == ok;
    }
    if (cancel) m_model->cancelSearch();
    return cancel;
}

void MainWindow::cancelQuery() {
    if (m_model->isSearching() && !ev::Client::held()) m_model->cancelSearch();
}

void MainWindow::runSearch() { runSearch(false); }

void MainWindow::runSearch(bool keep) {
    m_debounce.stop();
    // Changing the search while a slow one runs asks first; "Wait" keeps the change and runs it afterwards. The same search
    // in another order just takes its place: a click on a heading is not to be answered with a question.
    // Nor is someone who goes on typing: what they type takes the place of what they had typed.
    const bool byHand = std::exchange(m_typedByHand, false);
    if (!sameButOrder(m_runningPlainKey, viewKey()) && m_model->isSearching() && m_model->searchingFor() > 1000 && !ev::Client::held()) {
        if (byHand) {
            m_model->cancelSearch();
        } else if (!confirmCancelQuery()) {
            m_rerunAfter = true;
            return;
        }
    }
    // A refresh, or a new order, while the search for another text is out takes its place: what was selected in the list
    // before is not to be selected in this one either.
    // The same when a text was typed and this comes before the search for it.
    if ((m_model->isSearching() && !m_keepSelection) || m_typed) keep = false;
    m_typed = false;
    m_searching = true;
    m_lastStarted.start();
    if (ev::Client::held() && m_resultsKey.isEmpty()) setStatus(I18n::text("Loading..."));
    if (!keep) m_notSelected = 0;
    if (!keep) m_selectionComing = false;
    m_pickedLost = 0;
    m_keepSelection = keep;  // not what a refresh still under way was to keep
    m_hasPicked = false;
    // One still looked for from the refresh before is not where the current row is.
    if (keep && m_soughtCurrent.path.isEmpty()) noteCurrent();
    if (!keep) m_soughtCurrent = {};
    // Duplicate lines, for Find Duplicates or a dupe: in the search: only while the list is sorted by the property, so
    // each group is together.
    const int dupeColumn = duplicateColumn(m_findDuplicates.isEmpty() ? typedDuplicateProperty(query()) : m_findDuplicates);
    m_model->setDupeColumn((m_options.dupeLines || m_options.dupeGroupColors) && dupeColumn == m_sortColumn && !m_randomOrder && m_thenSort.isEmpty() ? dupeColumn : -1);
    m_optionsLabel->setText(optionsText());
    m_optionsLabel->setVisible(!m_optionsLabel->text().isEmpty());
    m_runningKey = viewKey();
    {
        const QString theme = themeName(m_options), list = QStringLiteral("list"), sort = QStringLiteral("sort");
        m_model->setSortStyle(m_sortColumn, Look::color(m_options.look, theme, list, sort, QStringLiteral("fg")),
                              Look::color(m_options.look, theme, list, sort, QStringLiteral("bg")));
    }
    ev::Client::setMatchOptions(static_cast<quint8>(matchOptionBits() | searchRuleBits()));
    m_model->setMatchOverride(static_cast<quint8>(matchOptionBits() | searchRuleBits()));
    // The UI functions in the search change the window for as long as they are in it; the rest is what is searched.
    const ViewTerms::Terms viewTerms = ViewTerms::extract(fullQuery());
    applyViewTerms(viewTerms);
    const quint8 marked = searchFlags();
    const int found = matchOptionBits(), rules = searchRuleBits();
    m_nameDelegate->setMarks(Marks::of(viewTerms.rest, (marked & ev::MatchCase ? Marks::MatchCase : 0) | (marked & ev::MatchPath ? Marks::MatchPath : 0) |
                                                           (marked & ev::WholeWord ? Marks::WholeWord : 0) | (marked & ev::Regex ? Marks::Regex : 0) | (found & 1 ? Marks::Diacritics : 0) |
                                                           (found & 2 ? Marks::Prefix : 0) | (found & 4 ? Marks::Suffix : 0) | (rules & 64 ? Marks::OperatorWords : 0) |
                                                           (rules & 128 ? Marks::WildcardsAnywhere : 0)));
    // What was selected stays selected through a search, when the options say so.
    if (!m_options.clearSelectionOnSearch && !m_keepSelection && hasSelection()) {
        m_selectionTimer.stop();
        m_model->setSelection(selectedRanges());
        m_keepSelection = true;
    }
    // An empty search shows nothing, if asked to: a query that cannot match is a search like any other.
    const QString query = fullQuery();
    // A refresh (the index changed, the list is the same search) updates the rows where they are.
    // (The key ignores "keep the selection", which a refresh asks for and a new search does not.)
    const bool kept = m_keepSelection;
    m_keepSelection = false;
    const QString plainKey = viewKey();
    m_keepSelection = kept;
    if (!kept && m_resultsPlainKey != plainKey) m_restoreScroll = -1;  // another list starts where the options say
    const bool refresh = (m_keepSelection || m_restoreScroll >= 0) && m_resultsPlainKey == plainKey;
    m_quietSearch = refresh;
    if (refresh) hideProgress();
    if (!refresh) m_hint.clear();
    m_runningPlainKey = plainKey;
    m_model->setSortProperty(sortProperties());
    m_model->search(m_options.hideResultsWhenEmpty && query.trimmed().isEmpty() && foldersTerm().isEmpty() ? QStringLiteral("size:<0") : searchQuery(), requestFlags(),
                    sortKey(), refresh);
    // A window with no list yet (just opened, the service still loading its index) says it is searching at once, not
    // after the moment a quick search would take: an empty table and a blank status bar look like nothing is there.
    if (m_resultsKey.isEmpty() && !refresh && !ev::Client::held()) setStatus(I18n::text("Querying..."), false);
}

void MainWindow::onSearchFinished(bool ok, const QString &error, qint64 milliseconds) {
    noteFollowed(milliseconds);
    m_searching = false;
    m_selectionComing = false;
    hideProgress();
    // Rows hidden for files that are gone were only a stand-in until the new results arrived.
#ifdef Q_OS_WIN
    if (m_selectFirstPending && ok) {
        m_selectFirstPending = false;
        QTimer::singleShot(0, this, [this] {
            activeView()->setFocus();
            if (m_model->rowCount() > 0) selectOnly(0);
        });
    } else if (!ok) {
        m_selectFirstPending = false;
    }
#endif
    if (m_rerunAfter) {
        m_rerunAfter = false;
        QTimer::singleShot(0, this, [this] { runSearch(); });
    }
    // The list on screen, and what is selected in it, is still that of another search: a refresh does not carry it into
    // the list of this one when that can be had.
    if (!ok && !m_keepSelection) m_typed = true;
    if (!ok && error == QLatin1String(ev::CancelledError)) {
        // What is on screen stays; the box may say something else now.
        m_keepSelection = false;
        m_hasPendingView = false;
        setStatus(I18n::text("Cancelled"), false);
        updateWindowTitle();
        return;
    }
    if (!ok) {
        // Keep what is on screen. A mistake in the query is shown, not hidden by an empty list.
        m_serviceDown = error.startsWith(QStringLiteral("cannot reach"));
        m_restoreScroll = -1;
        m_keepSelection = false;
        m_hasPendingView = false;
        const QString message = error == QLatin1String("Could not find the Windows user profile folder.")
            ? I18n::text("Could not find the Windows user profile folder.") : error;
        setStatus(message, true);
        updateWindowTitle();
        return;
    }
    m_serviceDown = false;
    m_resultsKey = m_runningKey;
    m_resultsPlainKey = m_runningPlainKey;
    QScrollBar *bar = activeView()->verticalScrollBar();
    // Back on a tab: the list goes where it was left, and what was selected is selected again, as long as the list was
    // made by the same search: the same files, wherever they are now.
    const bool back = m_hasPendingView && m_pendingView.resultsKey == m_resultsKey;
    m_hasPendingView = false;
    if (back) {
        m_restoreScroll = -1;
        m_view->clearSelection();
        m_anchor = QModelIndex();
        const int rows = m_model->rowCount();
        const bool sameList = m_pendingView.version == m_model->version();
        QItemSelection selection;
        ev::Ranges before;
        for (const auto &r : std::as_const(m_pendingView.selected)) before.append({static_cast<quint32>(r.first), static_cast<quint32>(r.second)});
        if (m_pendingView.filesKnown || !sameList) {
            m_picked = m_pendingView.files;
            m_hasPicked = true;
            m_pickedLost = m_pendingView.filesKnown ? 0 : rowsIn(before) - m_picked.size();
        } else {
            for (const auto &r : m_pendingView.selected)
                if (r.first < rows)
                    selection.select(m_model->index(r.first, 0), m_model->index(qMin(r.second, rows - 1), ResultModel::ColumnCount - 1));
            m_view->selectionModel()->select(selection, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        }
        m_soughtCurrent = m_pendingView.currentFile;
        if (m_soughtCurrent.path.isEmpty() && sameList && m_pendingView.current >= 0 && m_pendingView.current < rows) {
            m_view->selectionModel()->setCurrentIndex(m_model->index(m_pendingView.current, 0), QItemSelectionModel::NoUpdate);
            m_anchor = m_model->index(m_pendingView.current, 0);
        }
        findSought();
        // Last, because making a row current scrolls it into view.
        bar->setValue(qMin(m_pendingView.scroll, bar->maximum()));
        m_keepSelection = false;
        updateSelectionStatus();
        runPendingSelect();
        m_timing->setText(QStringLiteral("%1 ms").arg(milliseconds));
        return;
    }
    if (m_restoreScroll >= 0) {
        // A refresh. One put in place left the list where it was and the user may have scrolled on since the search
        // began, so nothing is done (putting the old value back made the list jump backwards). A list that was
        // replaced goes back to where it was just before it was emptied.
        if (!m_model->lastSearchWasInPlace()) bar->setValue(qMin(m_scrollBeforeReset >= 0 ? m_scrollBeforeReset : m_restoreScroll, bar->maximum()));
        m_restoreScroll = -1;
    } else if (m_options.resetScrollOnSearch) {
        activeView()->scrollToTop();
    } else {
        bar->setValue(qMin(qMax(m_scrollBeforeReset, 0), bar->maximum()));
    }
    // A new search starts with nothing selected; a refresh or a new order keeps what was.
    if (!m_keepSelection) {
        m_view->clearSelection();
        m_anchor = QModelIndex();
    }
    m_keepSelection = false;
    findSought();
    updateSelectionStatus();
    runPendingSelect();
    m_view->viewport()->update();
    m_timing->setText(QStringLiteral("%1 ms").arg(milliseconds));
}

// The size of the selection, or of every result when nothing is selected, as the service adds it up (the rows
// the window has loaded are only a few pages of a long list).
void MainWindow::updateSizeCell() {
    ev::Ranges ranges = selectedRanges();
    if (ranges.isEmpty() && m_model->rowCount() > 0) ranges.append({0, static_cast<quint32>(m_model->rowCount() - 1)});
    if (ranges.isEmpty() || ranges.size() > 200) {
        m_sizeLabel->clear();
        m_sizeLabel->setToolTip(QString());
        return;
    }
    m_model->fetchTotalSize(++m_sizeToken, ranges);
}

QString MainWindow::statusText() const { return m_count->text(); }
QString MainWindow::sizeText() const { return m_sizeLabel->text(); }
QString MainWindow::sizeTip() const { return m_sizeLabel->toolTip(); }
QString MainWindow::timingText() const { return m_timing->text(); }
bool MainWindow::sizeCellVisible() const { return !m_sizeLabel->isHidden(); }
bool MainWindow::timingCellVisible() const { return !m_timing->isHidden(); }

void MainWindow::setStatus(const QString &text, bool problem) {
    m_count->setText(text);
    m_count->setStyleSheet(problem ? QStringLiteral("color: #d33;") : QString());
    if (problem) {
        m_timing->clear();
        m_sizeLabel->clear();
    }
}

void MainWindow::sayDone(const QString &text, bool problem) {
    constexpr int Stays = 5000;
    setStatus(text, problem);
    m_problemSaid.setRemainingTime(problem ? Stays : 0);
    if (problem) QTimer::singleShot(Stays + 50, this, [this] { if (m_problemSaid.hasExpired()) updateSelectionStatus(); });
}

void MainWindow::checkSettingsFile() {
    const AppSettings settings;
    if (!settings.isWritable()) setStatus(I18n::text("Changed settings are not kept: %1 cannot be written.").arg(settings.fileName()), true);
}

bool MainWindow::statusIsProblem() const { return !m_count->styleSheet().isEmpty(); }

// What the status bar and window title formats can use: result counts and sizes, the selection's, and for one
// selected row its fields (`row` is that row, or -1). Sizes are empty when a row they need has not arrived.
QMap<QChar, QString> MainWindow::statusValues(int row, const QString &formats) const {
    const QLocale locale;
    QMap<QChar, QString> v;
    qint64 selected = 0;
    for (const auto &range : selectedRanges()) selected += static_cast<qint64>(range.second) - range.first + 1;
    v[QLatin1Char('o')] = locale.toString(m_model->rowCount());
    v[QLatin1Char('x')] = selected > 0 ? locale.toString(selected) : QString();
    // Totals are summed over rows already loaded; a long list is not worth loading for them.
    auto total = [this](const QVector<QPair<quint32, quint32>> &ranges, qint64 limit) {
        quint64 bytes = 0;
        qint64 count = 0;
        for (const auto &range : ranges)
            for (quint32 r = range.first; r <= range.second; ++r) {
                const ev::Row *x = m_model->loadedRow(static_cast<int>(r));
                if (!x || ++count > limit) return QString();
                bytes += x->size;
            }
        return ResultModel::formatSize(bytes);
    };
    if (formats.contains(QLatin1String("$y")) && m_model->rowCount() > 0)
        v[QLatin1Char('y')] = total({{0, static_cast<quint32>(m_model->rowCount() - 1)}}, 20000);
    if (formats.contains(QLatin1String("$z")) && selected > 0) v[QLatin1Char('z')] = total(selectedRanges(), 20000);
    if (row >= 0) {
        if (const ev::Row *r = m_model->loadedRow(row)) {
            auto cell = [this, row](int column) { return m_model->data(m_model->index(row, column), Qt::DisplayRole).toString(); };
            const QString full = ev::decodePath(r->path);
            v[QLatin1Char('f')] = ResultModel::displayPath(full);
            v[QLatin1Char('n')] = cell(ResultModel::Name);
            v[QLatin1Char('p')] = cell(ResultModel::Path);
            v[QLatin1Char('s')] = ResultModel::formatSizeAuto(r->size);
            v[QLatin1Char('e')] = cell(ResultModel::Extension);
            // Windows is asked for it, which can take long.
            if (formats.contains(QLatin1String("$t"))) v[QLatin1Char('t')] = ResultModel::typeName(QString::fromUtf8(r->name()), r->isDir());
            v[QLatin1Char('m')] = cell(ResultModel::Modified);
            v[QLatin1Char('c')] = cell(ResultModel::Created);
            v[QLatin1Char('a')] = cell(ResultModel::Accessed);
            v[QLatin1Char('b')] = cell(ResultModel::Attributes);
            v[QLatin1Char('d')] = cell(ResultModel::RecentlyChanged);
            // The service is asked for these, for a page of rows each, and the list is painted again when they come.
            if (formats.contains(QLatin1String("$r"))) v[QLatin1Char('r')] = cell(ResultModel::RunCount);
            if (formats.contains(QLatin1String("$u"))) v[QLatin1Char('u')] = cell(ResultModel::DateRun);
        }
    }
    v[QLatin1Char('l')] = m_fileListPath.isEmpty() ? QString() : QFileInfo(m_fileListPath).fileName();
    return v;
}

void MainWindow::updateSelectionStatus() {
    // The database is still being loaded: there is no number of items yet.
    if (ev::Client::held() && m_resultsKey.isEmpty()) {
        setStatus(I18n::text("Loading..."));
        updateWindowTitle();
        return;
    }
    if (!m_problemSaid.hasExpired()) {
        updateWindowTitle();
        return;
    }
    const auto ranges = selectedRanges();
    qint64 selected = 0;
    for (const auto &range : ranges) selected += static_cast<qint64>(range.second) - range.first + 1;
    // One item selected: where it is and what it is; several: how many; none: how many there are.
    const bool one = selected == 1 && m_options.itemInStatusBar && m_model->loadedRow(static_cast<int>(ranges.first().first));
    QString format = one ? m_options.statusItemFormat : (selected > 0 ? m_options.statusSelectionFormat : m_options.statusFormat);
    static const Options defaults;
    if (format == defaults.statusFormat || format == defaults.statusSelectionFormat || format == defaults.statusItemFormat) {
        format.replace(QStringLiteral("$o items"), m_model->rowCount() == 1 ? I18n::text("$o item") : I18n::text("$o items"));
        format.replace(QStringLiteral("$x items selected"), selected == 1 ? I18n::text("$x item selected") : I18n::text("$x items selected"));
        format.replace(QStringLiteral("Size: $s"), I18n::text("Size: $s"));
        format.replace(QStringLiteral("Path: $p"), I18n::text("Path: $p"));
        format.replace(QStringLiteral("Date Modified: $m"), I18n::text("Date Modified") + QStringLiteral(": $m"));
    }
    QString text = Behavior::formatTitle(format, statusValues(one ? static_cast<int>(ranges.first().first) : -1, format));
    const bool hint = !m_hint.isEmpty() && m_model->rowCount() == 0;
    if (hint) text += QStringLiteral("  -  ") + m_hint;
    if (m_notSelected > 0) text += QStringLiteral("  -  no longer selected since the list changed: %1").arg(m_notSelected);
    setStatus(text);
    m_count->setToolTip(hint ? Tooltips::plain(m_hint) : QString());
    m_sizeTries = 0;
    m_sizeTimer.start();
    updateWindowTitle();
}

void MainWindow::updateWindowTitle() {
    if (!m_search || !m_model) return;
    QMap<QChar, QString> values = statusValues(-1, m_options.titleFormat);
    values[QLatin1Char('s')] = m_search->text();
    if (const QString folders = foldersTitle(m_folders); !folders.isEmpty())
        values[QLatin1Char('s')] += (m_search->text().isEmpty() ? QString() : QStringLiteral(" - ")) + folders;
    values[QLatin1Char('t')] = QStringLiteral("Everywhere");
    values[QLatin1Char('v')] = QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("0.0.0") : QCoreApplication::applicationVersion();
    values[QLatin1Char('i')] = qApp->property("everywhereInstance").toString();  // -instance's name; empty for the default one
    QString title = Behavior::formatTitle(m_options.titleFormat, values).trimmed();
    if (title.isEmpty()) title = QStringLiteral("Everywhere");
    if (!m_fileListPath.isEmpty()) title += QStringLiteral(" - file list %1").arg(QFileInfo(m_fileListPath).fileName());
    if (m_model->isRemote()) title += QStringLiteral(" - ETP %1").arg(m_model->remoteSettings().host);
    if (windowTitle() != title) setWindowTitle(title);
}

#ifdef Q_OS_WIN
// Popup menus dark or light. Windows has no documented call for this; these are the ones every
// program that does it uses (uxtheme's SetPreferredAppMode, AllowDarkModeForWindow, FlushMenuThemes, Windows 10 1903
// on). Missing, the menu is Windows' light one.
static void themeNativeMenus(HWND owner, bool dark) {
    static const HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    using SetPreferredAppMode = int(WINAPI *)(int);
    using AllowDarkModeForWindow = BOOL(WINAPI *)(HWND, BOOL);
    using FlushMenuThemes = void(WINAPI *)();
    const auto setMode = reinterpret_cast<SetPreferredAppMode>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135))));
    const auto allow = reinterpret_cast<AllowDarkModeForWindow>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(133))));
    const auto flush = reinterpret_cast<FlushMenuThemes>(reinterpret_cast<void *>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(136))));
    if (setMode) setMode(dark ? 2 : 3);  // force dark, force light
    if (allow) allow(owner, dark);
    if (flush) flush();
}

// The tray's menu as Windows draws it, as Everything's is: the interface scale, which applies to every Qt window of the
// program, leaves it alone, and it looks like the other menus of the notification area. Its entries are those of `menu`.
static void showNativeTrayMenu(QMenu *menu, QWidget *owner) {
    const QList<QAction *> actions = menu->actions();
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    for (int i = 0; i < actions.size(); ++i) {
        QAction *action = actions[i];
        if (!action->isVisible()) continue;
        if (action->isSeparator()) {
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const UINT flags = MF_STRING | (action->isEnabled() ? 0 : MF_GRAYED) | (action->isChecked() ? MF_CHECKED : 0);
        const std::wstring text = action->text().toStdWString();
        AppendMenuW(popup, flags, UINT_PTR(i + 1), text.c_str());
        if (action == menu->defaultAction()) SetMenuDefaultItem(popup, UINT(i + 1), FALSE);
    }
    const HWND hwnd = reinterpret_cast<HWND>(owner->winId());
    // The menu opens from the taskbar, so it takes the taskbar's mode (Settings > Personalization > Colors, "Windows
    // mode"), which can differ from the apps' mode the window follows.
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    themeNativeMenus(hwnd, light == 0);
    POINT at;
    GetCursorPos(&at);
    // The menu closes when it loses the focus only if its owner is in front (Windows' own advice for tray menus).
    SetForegroundWindow(hwnd);
    const UINT align = GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
    const int chosen = TrackPopupMenuEx(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | align, at.x, at.y, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(popup);
    if (chosen > 0 && chosen <= actions.size()) actions[chosen - 1]->trigger();
}
#endif

void MainWindow::showAgain() {
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
}

// What the next start opens the window with: whether it was maximized, and its size when it is not.
void MainWindow::keepSize(AppSettings &settings) const {
    const bool large = isMaximized() || isFullScreen();
    const QSize now = large && normalGeometry().isValid() ? normalGeometry().size() : size();
    // On a scaled screen it comes back a pixel off, and would grow with each start.
    const QSize off = now - settings.value(QStringLiteral("size")).toSize();
    if (!large || qAbs(off.width()) > 1 || qAbs(off.height()) > 1) settings.setValue(QStringLiteral("size"), now);
    settings.setValue(QStringLiteral("maximized"), isMaximized());
}

void MainWindow::hotkeyPressed(int which) {
    if (which == 2) {
        newWindow();
        return;
    }
    // Toggle hides the window when it is the one in front; otherwise it, like Show, brings it up.
    if (which == 3 && isVisible() && isActiveWindow() && !isMinimized()) {
        hide();
        return;
    }
    showAgain();
    raise();
    activateWindow();
}

void MainWindow::setupTray(bool on) {
    if (!m_trayMenu) {
        m_trayMenu = new QMenu(this);
        m_trayMenu->setObjectName(QStringLiteral("trayMenu"));
        QAction *show = m_trayMenu->addAction(I18n::text("&Show Window"), this, [this] {
            showAgain();
            raise();
            activateWindow();
        });
        m_trayMenu->setDefaultAction(show);
        QFont defaultFont = show->font();
        defaultFont.setBold(true);
        show->setFont(defaultFont);
        // Forward to the main commands without copying their window shortcuts into the tray menu.
        auto command = [this](const QString &id) {
            for (const auto &[info, target] : m_commands) {
                if (info.id != id) continue;
                QAction *action = m_trayMenu->addAction(target->text());
                auto sync = [target, action] {
                    action->setEnabled(target->isEnabled());
                    action->setText(target->text());
                    action->setToolTip(target->toolTip());
                    action->setStatusTip(target->statusTip());
                };
                sync();
                connect(target, &QAction::changed, action, sync);
                connect(action, &QAction::triggered, target, &QAction::trigger);
                return;
            }
        };
        command(QStringLiteral("File/New Window"));
        m_trayMenu->addSeparator();
        command(QStringLiteral("Tools/Connect to ETP Server..."));
        command(QStringLiteral("File/Open File List..."));
        command(QStringLiteral("Tools/File List Editor..."));
        m_trayMenu->addSeparator();
        command(QStringLiteral("Tools/Options..."));
        m_trayMenu->addSeparator();
        command(QStringLiteral("File/Exit"));
    }
    if (!on) {
        if (m_tray) {
            m_tray->hide();
            m_tray->deleteLater();
            m_tray = nullptr;
        }
        return;
    }
    if (m_tray || !QSystemTrayIcon::isSystemTrayAvailable()) return;
    m_tray = new QSystemTrayIcon(windowIcon(), this);
#ifndef Q_OS_WIN
    m_tray->setContextMenu(m_trayMenu);
#endif
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) { trayActivated(reason); });
    m_tray->setToolTip(QStringLiteral("Everywhere"));
    m_tray->show();
}

// A click on the tray icon: its menu, or the window (or a new one) as Options > General asks.
void MainWindow::trayActivated(int reason) {
#ifdef Q_OS_WIN
    if (reason == QSystemTrayIcon::Context) {
        showNativeTrayMenu(m_trayMenu, this);
        return;
    }
#endif
    if ((reason == QSystemTrayIcon::Trigger && m_options.singleClickTray) || reason == QSystemTrayIcon::DoubleClick) {
        if (m_options.newWindowFromTray) {
            newWindow();
            return;
        }
        // The click itself takes the focus from the window, so that it shows is what counts.
        if (m_options.toggleFromTray && isVisible() && !isMinimized()) {
            hide();
            return;
        }
        showAgain();
        raise();
        activateWindow();
    }
}

// After an item is opened: close the window, or hide it when the program stays in the tray.
void MainWindow::leaveAfterOpen() {
    if (!m_options.closeWindowOnOpen) return;
    if (m_tray && m_tray->isVisible()) hide();
    else close();
}

bool MainWindow::updateWantProps() {
    // The preview shows tags, so it needs them even when no column does.
    bool any = m_options.showPreview;
    if (m_options.resultTooltips && m_options.detailedResultTooltips > 0)
        for (int column : ResultModel::tooltipColumns({}, m_options.detailedTooltipProperties)) any |= ResultModel::isMediaColumn(column);
    for (int c = 0; c < ResultModel::ColumnCount; ++c)
        if (ResultModel::isMediaColumn(c)) any |= !m_view->horizontalHeader()->isSectionHidden(c);
    const bool changed = any != m_wantProps;
    m_wantProps = any;
    m_model->setWantProps(any);
    return changed;
}

void MainWindow::showColumnMenu(const QPoint &at) {
    QHeaderView *header = m_view->horizontalHeader();
    const int column = header->logicalIndexAt(at);
    const bool item = column >= 0;
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("columnHeaderMenu"));
    auto action = [&](const QString &text, int id, const QString &help, const std::function<void()> &run) {
        QAction *a = menu.addAction(I18n::text(text), this, run); a->setData(id); a->setStatusTip(I18n::text(help)); return a;
    };
    auto toggle = [this](int column) {
        QList<int> columns = shownColumns();
        if (columns.contains(column)) columns.removeAll(column); else columns.append(column);
        showColumns(columns, true);
    };
    if (item) action(QStringLiteral("&Size Column to Fit"), 52000 + column, QStringLiteral("Fit this column to its contents."), [this, column] { m_view->resizeColumnToContents(column); });
    action(QStringLiteral("Size &All Columns to Fit"), 41012, QStringLiteral("Fit all visible columns to their contents."), [this] { m_view->resizeColumnsToContents(); });
    if (!item) action(QStringLiteral("Size All Columns to Fit &Window"), 41066, QStringLiteral("Fit visible columns to the result window."), [this] { runCommand(QStringLiteral("Result List/Size All Columns to Fit Window")); });
    else if (column != ResultModel::Name) action(QStringLiteral("&Remove Column"), 51000 + column, QStringLiteral("Hide this column; restore it from Recent Columns."), [toggle, column] { toggle(column); });
    menu.addSeparator();
    if (item) {
        const QString property = columnSearchProperty(column), duplicates = duplicateProperty(column), title = I18n::text(ResultModel::columnTitle(column));
        auto *search = action(I18n::text("Search &for %1").arg(title), 54000 + column, property.isEmpty() ? QStringLiteral("Searching the platform type description is not supported.") : QStringLiteral("Append this property's search prefix."), [this, property] {
            const QString before = m_search->text();
            m_search->setCursorPosition(before.size());
            m_search->insert((before.isEmpty() || before.back().isSpace() ? QString() : QStringLiteral(" ")) + property + QLatin1Char(':'));
            m_search->setFocus();
        });
        search->setEnabled(!property.isEmpty());
        auto *dupes = action(I18n::text("Find %1 &Duplicates").arg(title), 53000 + column, duplicates.isEmpty() ? QStringLiteral("Duplicate grouping for this property is not supported by the service.") : QStringLiteral("Show duplicates of this property without changing the search text."), [this, duplicates] { setFindDuplicates(duplicates); });
        dupes->setEnabled(!duplicates.isEmpty());
        action(QStringLiteral("Clear Find D&uplicates"), 40302, QStringLiteral("Return to results without the Find Duplicates mode."), [this] { setFindDuplicates(QString()); })->setEnabled(!m_findDuplicates.isEmpty());
        menu.addSeparator();
    }
    action(QStringLiteral("Add &Columns..."), 41087, QStringLiteral("Choose properties to add as columns."), [this] { runCommand(QStringLiteral("Result List/Add Columns...")); });
    QMenu *kinds = menu.addMenu(I18n::text("Column by Category"));
    kinds->setObjectName(QStringLiteral("columnsByCategory"));
    kinds->menuAction()->setStatusTip(I18n::text("Show or hide this column."));
    for (const auto &[name, columns] : Choices::columnCategories()) {
        QMenu *one = kinds->addMenu(name);
        for (int c : columns) {
            QAction *a = one->addAction(I18n::text(ResultModel::columnTitle(c)), this, [toggle, c] { toggle(c); });
            a->setData(c);
            a->setStatusTip(I18n::text("Show or hide this column."));
            a->setCheckable(true); a->setChecked(!header->isSectionHidden(c)); a->setEnabled(c != ResultModel::Name);
        }
    }
    QMenu *recent = menu.addMenu(I18n::text("Recent Colu&mns")); recent->menuAction()->setData(10116); recent->menuAction()->setStatusTip(QStringLiteral("Restore a recently removed column."));
    for (int c : m_recentColumns) if (header->isSectionHidden(c)) {
        auto *a = recent->addAction(I18n::text(ResultModel::columnTitle(c)), this, [toggle, c] { toggle(c); }); a->setData(c); a->setStatusTip(QStringLiteral("Restore this column."));
    }
    recent->setEnabled(!recent->actions().isEmpty());
    action(QStringLiteral("&Organize Columns..."), 41088, QStringLiteral("Add, replace, move or remove columns."), [this] { runCommand(QStringLiteral("Result List/Organize Columns...")); });
    menu.addSeparator();
    const QList<int> common = {ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Extension, ResultModel::Type, ResultModel::Modified, ResultModel::Created, ResultModel::Accessed, ResultModel::Attributes, ResultModel::RunCount};
    auto checkColumn = [&](int c) {
        QAction *a = action(ResultModel::columnTitle(c), 51000 + c, QStringLiteral("Show or hide this column."), [toggle, c] { toggle(c); });
        a->setCheckable(true); a->setChecked(!header->isSectionHidden(c)); a->setEnabled(c != ResultModel::Name);
    };
    for (int c : common) checkColumn(c);
    bool extra = false;
    for (int c : shownColumns()) if (!common.contains(c)) { if (!extra) { menu.addSeparator(); extra = true; } checkColumn(c); }
    menu.exec(header->mapToGlobal(at));
}

void MainWindow::headerClicked(int column, bool second) {
    // A second click on the same column reverses it. Size and date are most useful newest or biggest first.
    const auto descendingFirst = [this](int column) {
        const bool dates = column == ResultModel::Modified || column == ResultModel::Created || column == ResultModel::Accessed ||
                           column == ResultModel::Changed || column == ResultModel::RecentlyChanged;
        const bool newestFirst = (column == ResultModel::Size && m_options.sizeLargestFirst) || (dates && m_options.dateNewestFirst) ||
                                 column == ResultModel::Length ||
                                 column == ResultModel::BitRate || column == ResultModel::Width ||
                                 column == ResultModel::Height;
        return newestFirst;
    };
    if (second) {
        // The first column itself cannot be the second.
        m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
        if (m_randomOrder || column == m_sortColumn || !canSortFurther(column)) return;
        const bool again = !m_thenSort.isEmpty() && m_thenSort.first().first == column;
        m_thenSort = {{column, again ? !m_thenSort.first().second : descendingFirst(column)}};
        applySortOptions();
        refreshKeepingSelection();
        return;
    }
    if (!m_thenSort.isEmpty()) {
        m_thenSort.clear();
        applySortOptions();
    }
    m_randomOrder = false;
    m_view->horizontalHeader()->setSortIndicatorShown(true);
    if (column == m_sortColumn) {
        m_sortOrder = m_sortOrder == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
    } else {
        m_sortColumn = column;
        m_sortOrder = descendingFirst(column) ? Qt::DescendingOrder : Qt::AscendingOrder;
    }
    m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    refreshKeepingSelection();
}

void MainWindow::noteFollowed(qint64 milliseconds) {
    m_followRest = qMin<qint64>(milliseconds * 5, 10000);
    m_followed.start();
}

void MainWindow::refreshIfChanged() {
    // The service reports a counter that changes with its index. Not while a search is pending, or when updates are stopped.
    if (m_debounce.isActive() || m_searching || m_updateMode == 2) return;
    // Nor while nobody can see the list (in the tray, minimized): following a whole drive takes the service 1% of a core.
    if (!isVisible() || isMinimized() || (windowHandle() && !windowHandle()->isExposed())) return;
    // Nor right after one that took long (a search that reads files, a sort of millions by a property): where files change
    // all the time it would keep every processor busy.
    if (m_followed.isValid() && m_followed.elapsed() < m_followRest) return;
    m_model->pollStatus();
}

#ifdef Q_OS_WIN
// Whether the file system says there is no such file; not of one the user may not look at (another account's Recycle Bin).
// (std::filesystem in MinGW reports "access denied" as "not found".)
static bool isGone(const QString &path) {
    const std::wstring wide = QDir::toNativeSeparators(path).toStdWString();
    if (GetFileAttributesW(wide.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// A file removed in a folder the user cannot list (a package uninstalled from WindowsApps) is left out of the journal the
// window's own backend follows: it is told of those among the rows on screen, and the list follows as for any change. The
// disk is asked in threads of their own, a drive at a time: one that sleeps or is busy must not hold up the window.
void MainWindow::lookForMissing() {
    if (!m_view || m_view->isHidden() || m_model->rowCount() == 0 || !WindowsStandalone::ownsSocket(m_socketPath)) return;
    if (m_missingLooked.isValid() && m_missingLooked.elapsed() < 2000) return;
    m_missingLooked.start();
    const int first = qMax(0, m_view->rowAt(0));
    const int bottom = m_view->rowAt(m_view->viewport()->height() - 1);
    const int last = bottom < 0 ? m_model->rowCount() - 1 : bottom;
    QHash<QString, QStringList> drives;
    for (int row = first; row <= last; ++row)
        if (const ev::Row *entry = m_model->loadedRow(row); entry && entry->remoteUrl.isEmpty()) {
            const QString path = ev::decodePath(entry->path);
            drives[path.left(3).toLower()].append(path);
        }
    for (auto it = drives.cbegin(); it != drives.cend(); ++it) {
        const QString drive = it.key();
        if (m_missingAsked.contains(drive)) continue;
        const bool begun = m_missingReads.start(it.value().first(), [paths = it.value(), socket = m_socketPath] {
            QString ignored;
            for (const QString &path : paths)
                if (isGone(path)) ev::Client::rescanMount(socket, ev::encodePath(path), &ignored);
        }, [owner = QPointer<MainWindow>(this), drive](bool) {
            if (owner) owner->m_missingAsked.remove(drive);
        });
        if (begun) m_missingAsked.insert(drive);
    }
}
#endif

void MainWindow::setUpdateMode(int mode) {
    m_updateMode = mode;
    if (m_updateActions.contains(mode)) m_updateActions[mode]->setChecked(true);
    // Going back to updating shows what changed while it was off (or that may have: nothing was watched while stopped).
    if (mode == 0 && m_updatesPending) {
        m_updatesPending = false;
        refreshKeepingSelection();
        refreshMirrors(true);
    } else if (mode == 0) {
        m_model->pollStatus();
    }
    setStatus(mode == 0 ? I18n::text("Following changes") : mode == 1 ? I18n::text("Updates paused") : I18n::text("Updates stopped"), false);
    if (mode == 2) m_updatesPending = true;
}

// Index > Rescan > Rescan All: the service reads the disks again (it says so if one was asked for a moment ago).
// Index > Rescan > a volume: the service reads that mounted file system again.
void MainWindow::rescanMount(const QString &mountPoint) {
    QString error;
    if (ev::Client::rescanMount(m_socketPath, ev::encodePath(mountPoint), &error)) setStatus(I18n::text("Rescanning %1").arg(mountPoint), false);
    else setStatus(error, true);
}

void MainWindow::rescanAll() {
    QString error;
    if (ev::Client::rescan(m_socketPath, &error)) setStatus(I18n::text("Rescanning %1").arg(I18n::text("Indexes")), false);
    else setStatus(error, true);
}

void MainWindow::onStatusPolled(bool ok, const QString &error, quint64 version) {
    if (!ok) {
        if (!m_serviceDown) {
            m_serviceDown = true;
            setStatus(error, true);
        }
        return;
    }
    if (m_debounce.isActive() || m_searching) return;
    // Paused: the changes are noted and shown when updates go on.
    if (m_updateMode != 0 && !m_serviceDown) {
        m_updatesPending = m_updatesPending || version != m_model->version();
        return;
    }
    // Not while the list is being scrolled: the search would hold up the pages the scrolling asks for (they go over the
    // same connection), and the rows would be missing for as long as it takes. The next look, a second on, tries again.
#ifdef Q_OS_WIN
    if (version != m_model->version()) lookForMissing();
#endif
    if (scrollingNow() && !m_serviceDown) return;
    // Files change all the time on a whole drive: the list follows them at most every few times as long as the last
    // search took, so a broad list does not keep the service busy.
    const qint64 gap = std::clamp<qint64>(4 * m_model->lastSearchMs(), 250, 2000);
    if (!m_serviceDown && m_lastRefresh.isValid() && m_lastRefresh.elapsed() < gap) return;
    if (m_serviceDown || version != m_model->version()) {
        m_lastRefresh.start();
        m_selectionMoving = false;
        // The service has the selection before the list moves, to find again what an update cannot keep.
        m_selectionBefore = hasSelection() ? selectedRanges() : ev::Ranges();
        if (m_selectionTimer.isActive()) {
            m_selectionTimer.stop();
            m_model->setSelection(m_selectionBefore);
        }
        // As in Everything, only the rows that went, came or changed move; the rest stay where they are, the selection
        // with them. A list the service cannot update that way is searched again (`onUpdateFinished`).
        if (!m_serviceDown && m_model->update()) {
            m_searching = true;
            m_quietSearch = true;
            refreshMirrors(true);
            return;
        }
        // The index changed, or the service is back: search again and keep the view where it was.
        m_restoreScroll = m_serviceDown ? -1 : activeView()->verticalScrollBar()->value();
        m_serviceDown = false;
        refreshKeepingSelection();
        refreshMirrors(true);
    }
}

void MainWindow::onRowsMoving(const ev::Update &update, const QVector<quint32> &places) {
    m_rowsMoving = true;
    m_selectionMoving = !update.removed.isEmpty() && !update.inserted.isEmpty() && !m_selectionBefore.isEmpty() && selectedRanges() == m_selectionBefore;
    // What was selected while the update was out the service does not know of: the window finds it again itself.
    m_moving.clear();
    m_movingRows = 0;
    if (!m_selectionMoving && !update.removed.isEmpty() && !update.inserted.isEmpty() && selectedRanges() != m_selectionBefore) {
        m_movingRows = rowsIn(selectedRanges());
        filesIn(m_model, selectedRanges(), &m_moving);
    }
    m_anchorTo = -1;
    if (const ev::Row *anchor = m_anchor.isValid() ? m_model->loadedRow(m_anchor.row()) : nullptr)
        for (qsizetype k = 0; k < places.size(); ++k)
            if (update.rows[k].path == anchor->path) m_anchorTo = static_cast<int>(places[k]);
    m_currentTo = -1;
    const QModelIndex now = m_view->currentIndex();
    if (const ev::Row *file = now.isValid() ? m_model->loadedRow(now.row()) : nullptr)
        for (qsizetype k = 0; k < places.size(); ++k)
            if (update.rows[k].path == file->path) m_currentTo = static_cast<int>(places[k]);
}

void MainWindow::onUpdateFinished(bool ok) {
    m_searching = false;
    if (m_rowsMoving && !m_anchor.isValid() && m_anchorTo >= 0) m_anchor = m_model->index(m_anchorTo, 0);
    if (m_rowsMoving && m_currentTo >= 0 && m_view->currentIndex().row() != m_currentTo) placeCurrent(m_currentTo);
    if (std::exchange(m_rowsMoving, false)) emit rowsMoved();
    const bool refresh = m_refreshAfterUpdate;
    m_refreshAfterUpdate = false;
    const auto count = [](const ev::Ranges &ranges) {
        qint64 n = 0;
        for (const auto &r : ranges) n += qint64(r.second) - r.first + 1;
        return n;
    };
    const qint64 moving = std::exchange(m_movingRows, 0);
    // The rows of an update that failed are numbered as the service's list no longer is. And a selected file that moved in
    // the list (one that is written to, when it is sorted by date) went and came: the service knows where it is.
    if (!ok || (m_selectionMoving && count(selectedRanges()) < count(m_selectionBefore))) {
        const bool picked = !ok && (m_selectionRefused || selectedRanges() != m_selectionBefore);
        refreshAsSelected();
        m_selectionComing = ok;
        if (picked) notePicked();  // (`runSearch` noted the current row)
        return;
    }
    if (count(selectedRanges()) < moving) {
        refreshAsSelected();
        m_picked = std::exchange(m_moving, {});
        m_pickedLost = moving - m_picked.size();
        m_hasPicked = true;
        m_selectionComing = true;
        return;
    }
    if (refresh) {
        refreshKeepingSelection();
        return;
    }
    // The selection moved with its rows; the service hears where it is now (one made while the update was out was
    // numbered for the old list and not taken).
    if (hasSelection()) {
        m_selectionTimer.stop();
        m_model->setSelection(selectedRanges());
    }
    if (m_rerunAfter) {
        m_rerunAfter = false;
        QTimer::singleShot(0, this, [this] { runSearch(); });
    }
    findSought();  // the pages it waits for may have come while the update was out
    updateSelectionStatus();
    if (m_preview->isVisible()) {
        m_model->row(m_view->currentIndex().row());  // asks for it when it has to be asked for again
        previewIfChanged();
    }
}

// Selects one row, all of it, and makes it current. (`QTableView::selectRow` leaves the selection empty in an
// extended-selection view when no mouse event drives it.)
void MainWindow::selectOnly(int row) {
    if (row < 0 || row >= m_model->rowCount()) return;
    m_view->selectionModel()->select(QItemSelection(m_model->index(row, 0), m_model->index(row, ResultModel::ColumnCount - 1)),
                                     QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_view->selectionModel()->setCurrentIndex(m_model->index(row, 0), QItemSelectionModel::NoUpdate);
    m_anchor = m_model->index(row, 0);
}

// The selection as rows. Not `QItemSelectionModel::selectedRows`, which wants every column of a row selected:
// the keyboard selects only the columns that show, and most of ours are hidden.
bool MainWindow::hasSelection() const { return !m_model->isRemote() && !m_view->selectionModel()->selection().isEmpty(); }

bool MainWindow::rowIsSelected(int row) const {
    for (const QItemSelectionRange &range : m_view->selectionModel()->selection())
        if (row >= range.top() && row <= range.bottom()) return true;
    return false;
}

QList<const ev::Row *> MainWindow::selectedRows() const {
    QList<const ev::Row *> out;
    if (m_model->isRemote()) return out;
    if (m_targetActive) {
        for (const ev::Row &r : m_targetRows) out.append(&r);
        return out;
    }
    ev::Ranges ranges = selectedRanges();
    for (const auto &range : ranges) {
        for (quint32 row = range.first; row <= range.second; ++row) {
            if (out.size() >= 10000) return out;  // acting on a million files at once is never what was meant
            // One kept from before a refresh is on screen until its page is here again, but another file may be there now.
            m_model->row(static_cast<int>(row));
            if (const ev::Row *r = m_model->loadedRow(static_cast<int>(row))) out.append(r);
        }
    }
    return out;
}

QList<ev::Row> MainWindow::actionRows(qsizetype most, qsizetype first) {
    if (m_model->isRemote()) return {};
    if (m_targetActive) return m_targetRows;
    // The list stays as it is meanwhile: what is selected in it is known by number.
    const bool finding = std::exchange(m_finding, true);
    const auto settled = qScopeGuard([&] { m_finding = finding; });
    // What is on screen can be had at once. Rows that are not here cannot while a search is out; that one is waited for.
    bool some = false;
    for (int tries = 0; tries < 2; ++tries) {
        ev::Ranges ranges;
        qsizetype count = 0;
        for (auto range : selectedRanges()) {
            if (count == first) break;
            range.second = static_cast<quint32>(qMin<qsizetype>(range.second, range.first + (first - count) - 1));
            ranges.append(range);
            count += qsizetype(range.second) - range.first + 1;
        }
        if (some && count == 0) break;  // the new list has it selected no more
        some = true;
        if (count > most) {
            showMessage(I18n::text("%1 items are selected. This is done with %2 at most.").arg(QLocale().toString(count), QLocale().toString(most)));
            return {};
        }
        QList<ev::Row> rows;
        rows.reserve(count);
        LongAction progress(this, I18n::text("Reading the selected items..."), count);
        if (m_model->rowsNow(ranges, &rows, [&](qsizetype done) { return progress.at(done); })) return rows;
        if (progress.cancelled()) return {};
        QElapsedTimer waited;
        waited.start();
        while ((m_model->isSearching() || m_model->isUpdating()) && !waited.hasExpired(3000)) QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
    }
    showMessage(I18n::text("The selected items could not be read, so nothing was done. Please try again."));
    return {};
}

QStringList MainWindow::actionPaths(qsizetype most) {
    QStringList paths;
    const QList<ev::Row> rows = actionRows(most);
    paths.reserve(rows.size());
    for (const ev::Row &row : rows) paths << ev::decodePath(row.path);
    if (!reachable(paths)) return {};
    return paths;
}

QStringList MainWindow::selectedPaths() const {
    QStringList paths;
    for (const ev::Row *row : selectedRows()) paths << ev::decodePath(row->path);
    return paths;
}

bool MainWindow::reachable(const QList<ev::Row> &rows) {
    QStringList paths;
    for (const ev::Row &row : rows) paths << ev::decodePath(row.path);
    return reachable(paths);
}

bool MainWindow::reachable(const QStringList &paths) {
    const QString silent = SlowReads::silent(paths);
    if (!silent.isEmpty()) setStatus(I18n::text("%1 does not answer").arg(silent), true);
    return silent.isEmpty();
}

QList<int> MainWindow::rowsToRead() {
    const bool finding = std::exchange(m_finding, true);
    const auto settled = qScopeGuard([&] { m_finding = finding; });
    // A list that was replaced meanwhile has the selected files in other rows (#352).
    for (int tries = 0; tries < 3; ++tries) {
        const quint64 list = m_model->list();
        const QList<int> rows = selectedRowNumbers();
        qsizetype count = 0;
        for (const auto &range : selectedRanges()) count += qsizetype(range.second) - range.first + 1;
        if (count > rows.size()) setStatus(I18n::text("Copied the first %1 of %2. Export has them all.").arg(QLocale().toString(rows.size()), QLocale().toString(count)), true);
        for (int row : rows) {
            bool ending = false;
            rowWaiting(row, &ending);
            if (ending) return {};
            if (list != m_model->list()) break;
        }
        if (list == m_model->list()) return rows;
    }
    setStatus(I18n::text("The selected items could not be read, so nothing was done. Please try again."), true);
    return {};
}

bool MainWindow::confirmOpenMany(qsizetype count) {
    if (m_options.openManyWarning <= 0 || count <= m_options.openManyWarning) return true;
    return QMessageBox::question(this, QStringLiteral("Everywhere"), I18n::text("Open %1 items?").arg(QLocale().toString(count)), QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) == QMessageBox::Yes;
}

void MainWindow::openSelected() {
    if (m_model->isRemote()) {
        QStringList failed;
        if (!confirmOpenMany(selectedRowNumbers().size())) return;
        for (int index : selectedRowNumbers()) {
            const auto *row = m_model->row(index);
            if (!row) continue;
            const QUrl url = QUrl::fromEncoded(row->remoteUrl);
            // A drive or share link the server's sharing does not match: said here, instead of the shell's own box.
            if (url.isLocalFile() && !QFileInfo::exists(url.toLocalFile())) failed << QDir::toNativeSeparators(url.toLocalFile());
            else if (!QDesktopServices::openUrl(url)) failed << url.toDisplayString();
        }
        if (!failed.isEmpty())
            showMessage(I18n::text("%1 cannot be opened: check that the share exists on the server, or choose another link type.").arg(failed.first()));
        return;
    }
    // Opening many files by accident is easy with a list this long, so it asks. The paths are taken first: the rows may be
    // gone when the question is answered.
    const QStringList paths = actionPaths(10000);
    if (!confirmOpenMany(paths.size())) return;
    for (const QString &path : std::as_const(paths)) QDesktopServices::openUrl(Files::url(path));
    if (!paths.isEmpty()) leaveAfterOpen();
    if (m_options.keepRunHistory && !paths.isEmpty()) {
        // The positions of the rows just opened.
        ev::Ranges opened;
        int left = static_cast<int>(paths.size());
        for (const auto &range : actionRanges()) {
            if (left <= 0) break;
            const quint32 last = qMin<quint32>(range.second, range.first + static_cast<quint32>(left) - 1);
            opened.append({range.first, last});
            left -= static_cast<int>(last - range.first + 1);
        }
        m_model->recordRuns(opened);
    }
}

void MainWindow::openSelectedFolders() {
    const QList<ev::Row> rows = firstRows();
    QStringList seen;
    for (const ev::Row &row : rows) {
        const QString folder = ev::decodePath(row.parent());
        if (!folder.isEmpty() && !seen.contains(folder)) seen.append(folder);
    }
    if (!confirmOpenMany(seen.size())) return;
    for (const QString &folder : std::as_const(seen)) openFolder(folder);
}

void MainWindow::copySelected(bool namesOnly) {
    QStringList lines;
    const QList<ev::Row> rows = actionRows();
    for (const ev::Row &row : rows) {
        QString text = namesOnly ? QString::fromUtf8(row.name()) : ResultModel::displayPath(QString::fromUtf8(row.path));
        if (m_options.copyFolderSlash && !namesOnly && row.isDir() && !text.endsWith(QLatin1Char('/')) && !text.endsWith(QLatin1Char('\\'))) text += ResultModel::displayPath(QStringLiteral("/"));
        lines << (m_options.quoteCopiedPaths && !namesOnly ? QLatin1Char('"') + text + QLatin1Char('"') : text);
    }
    if (!lines.isEmpty()) QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
}

// The result list's context menu: the items of Options > Context Menu in E0's order, each shown, shown with Shift or
// left out as the options say, then the custom items that have a command.
bool MainWindow::usesShellMenu() const { return !m_model->isFileList() || m_options.fileListShellMenu; }

// Enter in the search box when Options > Advanced (searchEnter) says something else than going to the list.
void MainWindow::enterInSearch() {
    const int rows = m_model->rowCount();
    switch (m_options.searchEnter) {
    case 3:
    case 4:
    case 5: {
        activeView()->setFocus();
        const QModelIndex top = activeView()->indexAt(QPoint(1, 1));
        if (rows > 0) selectOnly(m_options.searchEnter == 5 ? rows - 1 : m_options.searchEnter == 3 && top.isValid() ? top.row() : 0);
        break;
    }
    case 6: m_search->selectAll(); break;
    case 7: runSearch(); break;
    default: break;
    }
}

bool MainWindow::previewsFiles() const { return !m_model->isFileList() || m_options.fileListPreview; }

void MainWindow::showContextMenu(const QPoint &where) {
    const QModelIndex at = activeView()->indexAt(where);
    if (!at.isValid() && !m_menuByKey && !m_model->isRemote()) {
        // Beside the rows: how the list looks, as in Everything.
        activeView()->clearSelection();
        QMenu menu(this);
        QMenu *looks = menu.addMenu(I18n::text("&View"));
        for (int mode : {3, 2, 1, 0}) looks->addAction(m_viewModeActions[mode]);
        QMenu *order = menu.addMenu(I18n::text("S&ort By"));
        order->addActions(m_sortMenu->actions());
        menu.addAction(I18n::text("&Refresh"), this, [this] { refreshKeepingSelection(); });
        menu.exec(activeView()->viewport()->mapToGlobal(where));
        return;
    }
    if (at.isValid() && !rowIsSelected(at.row())) selectOnly(at.row());
    if (m_model->isRemote()) {
        QMenu menu(this);
        menu.addAction(QStringLiteral("&Open FTP Link"), this, &MainWindow::openSelected);
        auto copy = [this](bool names) { QStringList text; for (int index : selectedRowNumbers()) if (const auto *row = m_model->row(index)) text << QString::fromUtf8(names ? row->name() : row->remoteUrl); QApplication::clipboard()->setText(text.join(QLatin1Char('\n'))); };
        menu.addAction(QStringLiteral("Copy &Name"), this, [copy] { copy(true); }); menu.addAction(QStringLiteral("Copy &FTP Link"), this, [copy] { copy(false); });
        menu.exec(activeView()->viewport()->mapToGlobal(where)); return;
    }
    if (!hasSelection()) return;
    m_hotRow = at.isValid() ? at.row() : m_hotRow;
    m_hotColumn = at.isValid() ? at.column() : m_hotColumn;
    const bool shift = QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;
    const QPoint global = activeView()->viewport()->mapToGlobal(where);
#ifdef Q_OS_WIN
    // As Everything: the Windows context menu (Shift adds its extended verbs), with the window's items under Open; for
    // an opened file list's items, only when Options > Advanced says so.
    if (usesShellMenu() && !ShellMenu::off) {
        QStringList paths;
        for (const ev::Row *row : selectedRows()) paths << ev::decodePath(row->path);
        QMenu ours(this);
        fillContextMenu(&ours, shift, true);
        if (ShellMenu::exec(this, paths, ours.actions(), global, shift, [this] { renameSelected(); })) return;
    }
#endif
    QMenu menu(this);
    fillContextMenu(&menu, shift);
    if (menu.isEmpty()) return;
    menu.exec(global);
}

#ifdef Q_OS_WIN
QStringList MainWindow::shellContextMenuTexts(bool shift) {
    QStringList paths;
    for (const ev::Row *row : selectedRows()) paths << ev::decodePath(row->path);
    QMenu ours(this);
    fillContextMenu(&ours, shift, true);
    return ShellMenu::texts(this, paths, ours.actions(), shift);
}
#endif

// Whether a context menu item is in the menu: its setting, or its default, against the Shift key.
bool MainWindow::contextItemShown(const QString &name, bool shift) const {
    int show = m_options.contextShow.value(name, 0);
    if (show == 0) {
        // The custom items are in the menu once they have a command.
        if (name.startsWith(QLatin1String("Custom "))) show = 1;
        for (const Options::ContextItem &i : Options::contextItems())
            if (name == QLatin1String(i.name)) show = i.defaultShow;
    }
    return show == 1 || (show == 2 && shift);
}

QStringList MainWindow::contextMenuTexts(bool shift) {
    QMenu menu;
    fillContextMenu(&menu, shift);
    QStringList out;
    for (QAction *a : menu.actions()) out << (a->isSeparator() ? QString() : a->text());
    return out;
}

QStringList MainWindow::contextSubmenuTexts(bool shift, const QString &submenu) {
    QMenu menu;
    fillContextMenu(&menu, shift);
    QStringList out;
    for (QAction *a : menu.actions()) {
        if (a->menu() && a->text() == submenu) {
            for (QAction *item : a->menu()->actions()) out << item->text();
        }
    }
    return out;
}

void MainWindow::fillContextMenu(QMenu *menu, bool shift, bool underShell) {
    const auto rows = selectedRows();
    bool folders = false, files = false;
    for (const ev::Row *row : rows) (row->isDir() ? folders : files) = true;
    // An item's own command replaces what it does.
    auto add = [&](const QString &name, const std::function<void()> &run, bool command = false) {
        if (!contextItemShown(name, shift)) return;
        const QString caption = I18n::text(name);
        if (command && !m_options.customCommands.value(name).isEmpty()) menu->addAction(caption, this, [this, name] { runCustomCommand(name); });
        else menu->addAction(caption, this, run);
    };
    const int before = static_cast<int>(menu->actions().size());
    // Under the Windows menu its Open is the one shown, unless the item has a command of its own.
    bool shellOpens = underShell;
#ifdef Q_OS_WIN
    if (underShell && folders && files) {
        QStringList paths;
        for (const ev::Row *row : rows) paths << ev::decodePath(row->path);
        shellOpens = ShellMenu::opens(paths);
    }
#endif
    const auto openItem = [&](const QString &name) { return !shellOpens || !m_options.customCommands.value(name).isEmpty(); };
    if (folders && openItem(QStringLiteral("Open (Folders)"))) add(QStringLiteral("Open (Folders)"), [this] { openSelected(); }, true);
    if (files && openItem(QStringLiteral("Open (Files)"))) add(QStringLiteral("Open (Files)"), [this] { openSelected(); }, true);
    const QString with = QString::fromLatin1("File/Open With");
    if (files && !underShell) menu->addAction(I18n::text("Open Wit&h..."), this, [this, with] { runCommand(with); });
    add(QStringLiteral("Open Path"), [this] { openSelectedFolders(); }, true);
    add(QStringLiteral("Search Column Value"), [this] { searchColumnValue(); });
    // For folders it is there without Shift too, unless Options says otherwise.
    const QString search = QStringLiteral("Search in Everywhere");
    if (folders && !files && !shift && !m_options.contextShow.contains(search)) menu->addAction(I18n::text(search), this, [this] { searchFromResult(false, 0); });
    else add(search, [this] { searchFromResult(false, 0); });
    add(QStringLiteral("Search in Everywhere (New Tab)"), [this] { searchFromResult(false, 1); });
    add(QStringLiteral("Search in Everywhere (New Window)"), [this] { searchFromResult(false, 2); });
    add(QStringLiteral("Explore in Everywhere"), [this] { searchFromResult(false, 0, true); });
    if (menu->actions().size() > before) menu->addSeparator();
    const int copies = static_cast<int>(menu->actions().size());
    add(QStringLiteral("Copy Name"), [this] { copySelected(true); });
    add(QStringLiteral("Copy Path"), [this] { copySelectedAs(1); });
    add(QStringLiteral("Copy Column Value"), [this] { copyColumnValue(m_hotRow >= 0 && m_hotColumn >= 0); });
    add(QStringLiteral("Copy Full Path"), [this] { copySelected(false); });
    if (contextItemShown(QStringLiteral("Parent Folders"), shift) && !rows.isEmpty()) {
        // The folders above the first selected item, nearest first.
        QMenu *parents = menu->addMenu(I18n::text("Parent Folders"));
        QString folder = ev::decodePath(rows.first()->parent());
        for (int depth = 0; depth < 12 && !folder.isEmpty(); ++depth) {
            parents->addAction(ResultModel::displayPath(folder), this, [this, folder] { openFolder(folder); });
            const QString up = QFileInfo(folder).absolutePath();
            if (up == folder) break;
            folder = up;
        }
    }
    if (menu->actions().size() > copies) menu->addSeparator();
    const int tail = static_cast<int>(menu->actions().size());
    add(QStringLiteral("Set Run Count..."), [this] { setRunCountDialog(); });
    if (m_omit) {
        add(QStringLiteral("Omit"), [this] { omitSelected(false, false); });
        if (contextItemShown(QStringLiteral("Omit"), shift)) menu->addAction(I18n::text("Omit Extension"), this, [this] { omitSelected(true, false); });
    }
    if (m_tempOmit) {
        add(QStringLiteral("Temporarily Omit"), [this] { omitSelected(false, true); });
        if (contextItemShown(QStringLiteral("Temporarily Omit"), shift)) menu->addAction(I18n::text("Temporarily Omit Extension"), this, [this] { omitSelected(true, true); });
    }
    if (menu->actions().size() > tail) menu->addSeparator();
    // The custom items that have a command, in the order of the Options list.
    bool any = false;
    for (const QString &kind : {QStringLiteral("Open"), QStringLiteral("Verb")})
        for (int i = 1; i <= 12; ++i) {
            const QString name = QStringLiteral("Custom %1 %2").arg(kind).arg(i);
            if (!m_options.customCommands.contains(name) || !contextItemShown(name, shift)) continue;
            any = true;
            menu->addAction(name, this, [this, name] { runCustomCommand(name); });
        }
    if (any) menu->addSeparator();
    // What the Windows menu of a file has by itself; Linux has no such menu, and Windows none for files of different folders.
    if (!underShell && !rows.isEmpty()) {
        menu->addAction(I18n::text("Cu&t"), this, &MainWindow::cutFilesToClipboard);
        menu->addAction(I18n::text("&Copy"), this, &MainWindow::copyFilesToClipboard);
        const QMimeData *held = QApplication::clipboard()->mimeData();
        if (rows.size() == 1 && rows.first()->isDir() && held && held->hasUrls()) menu->addAction(I18n::text("&Paste"), this, &MainWindow::pasteFiles);
        menu->addSeparator();
        menu->addAction(I18n::text("Create &Shortcut"), this, &MainWindow::createShortcuts);
        menu->addAction(I18n::text("&Delete"), this, [this] { deleteSelected(false); });
        menu->addAction(I18n::text("Rena&me"), this, &MainWindow::renameSelected);
        menu->addSeparator();
        menu->addAction(I18n::text("P&roperties"), this, &MainWindow::showProperties);
    }
    // No separator at the end.
    while (!menu->actions().isEmpty() && menu->actions().last()->isSeparator()) menu->removeAction(menu->actions().last());
}

// Search Column Value: what the cell under the mouse (or the current one) says, as a search.
void MainWindow::searchColumnValue() {
    const bool hot = m_hotRow >= 0 && m_hotColumn >= 0;
    const int row = hot ? m_hotRow : (activeView()->currentIndex().isValid() ? activeView()->currentIndex().row() : -1);
    const int column = hot ? m_hotColumn : (activeView()->currentIndex().isValid() ? activeView()->currentIndex().column() : ResultModel::Name);
    if (row < 0) return;
    const QString value = columnText(row, column);
    if (value.isEmpty()) return;
    QString query;
    if (column == ResultModel::Extension) query = QStringLiteral("ext:%1").arg(value);
    else if (column == ResultModel::Path) query = QStringLiteral("parent:\"%1\"").arg(value);
    else query = QLatin1Char('"') + value + QLatin1Char('"');
    noteSearch();
    setQuery(query);
    runSearch();
    rememberSearch();
}

void MainWindow::extendSelectionTo(int row, bool add) {
    const int count = m_model->rowCount();
    if (count == 0) return;
    row = qBound(0, row, count - 1);
    const int from = m_anchor.isValid() ? m_anchor.row() : (m_view->currentIndex().isValid() ? m_view->currentIndex().row() : row);
    QItemSelection range(m_model->index(qMin(from, row), 0), m_model->index(qMax(from, row), ResultModel::ColumnCount - 1));
    // Shift alone replaces the selection with the range; with Ctrl the range is added to it.
    const auto how = add ? QItemSelectionModel::Select : QItemSelectionModel::ClearAndSelect;
    m_view->selectionModel()->select(range, how | QItemSelectionModel::Rows);
    m_view->selectionModel()->setCurrentIndex(m_model->index(row, 0), QItemSelectionModel::NoUpdate);
    m_anchor = m_model->index(from, 0);  // the next one extends from there too
    activeView()->scrollTo(m_model->index(row, 0));
}

bool MainWindow::event(QEvent *event) {
#ifdef Q_OS_WIN
    if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange) applySnapFrame();
#endif
    if (event->type() == QEvent::StatusTip && !m_options.menuHelpInStatusBar) { statusBar()->clearMessage(); event->accept(); return true; }
    if (event->type() == QEvent::LocaleChange) {  // dates and numbers are written another way now
        ResultModel::setDisplay(m_options.sizeFormat, m_options.dateFormat, m_options.thousands);
        if (m_view) m_view->viewport()->update();
        if (m_grid) m_grid->viewport()->update();
    }
    if (event->type() == QEvent::WindowActivate && m_options.focusSearchOnActivate && m_search) {
        m_search->setFocus();
        m_search->selectAll();
    }
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_filter && event->type() == QEvent::Resize) {
        // The modern popup sizes itself to its items; the combo's native popup is at least as wide as the box.
        if (QAbstractItemView *view = m_filter->view()) view->setMinimumWidth(m_filter->width());
    }
    // Files dragged onto the window, as in Everything: onto the search box or the menu bar, "Search Filename" (with Ctrl held,
    // "Search Filename in New Tab"); onto a tab, "Set Search in this Tab" (Ctrl or not); onto the tab bar beside the tabs or the
    // new-tab button, "New Tab". What a drop will do is shown beside the mouse while it is held.
    const bool searchTarget = watched == m_search || watched == menuBar() || watched->property("searchDropPane").isValid();
    // The free space of the tab row (after the new-tab button) belongs to the window around the tab bar.
    auto inTabRow = [this, watched, event] {
        if (!m_tabs || !m_tabs->isVisible() || watched != m_tabs->parentWidget()) return false;
        const auto type = event->type();
        if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop) return false;
        const int y = static_cast<QDropEvent *>(event)->position().toPoint().y();
        return y >= m_tabs->geometry().top() && y <= m_tabs->geometry().bottom();
    };
    const bool tabTarget = watched == m_tabs || watched == m_newTab || inTabRow();
    if (event->type() == QEvent::DragLeave && (searchTarget || tabTarget || (m_tabs && watched == m_tabs->parentWidget()))) {
        QToolTip::hideText();
        m_dragSearch = QString();
        return false;
    }
    if ((event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove || event->type() == QEvent::Drop) && (searchTarget || tabTarget)) {
        auto *drop = static_cast<QDropEvent *>(event);
        // A tab of another window goes where it is let go among these.
        int pane = 0, moved = 0;
        if (auto *source = tabTarget ? qobject_cast<MainWindow *>(draggedTabWindow(drop->mimeData(), &pane, &moved)) : nullptr; source && source != this) {
            const QPoint where = drop->position().toPoint();
            int before = watched == m_tabs ? m_tabs->tabAt(where) : -1;
            if (before >= 0 && where.x() > m_tabs->tabRect(before).center().x()) ++before;
            const bool taken = event->type() == QEvent::Drop ? source->moveTabToWindow(pane, moved, this, before) : source->tabCount() > 1 || source->paneCount() > 1;
            drop->setDropAction(Qt::MoveAction);
            drop->setAccepted(taken);
            return true;
        }
        if (!drop->mimeData()->hasUrls()) return false;
        // Worked out when the files come in, not at each movement of the mouse: it asks the disk.
        if (event->type() == QEvent::DragEnter || m_dragSearch.isNull()) {
            m_dragSearch = droppedPathSearch(drop->mimeData(), m_search->maxLength());
            if (m_dragSearch.isNull()) m_dragSearch = QLatin1String("");
        }
        const QString query = event->type() == QEvent::Drop ? std::exchange(m_dragSearch, QString()) : m_dragSearch;
        if (query.isEmpty() || !(drop->possibleActions() & Qt::CopyAction)) { drop->ignore(); return true; }
        enum class Target { Search, NewTab, Tab } target = Target::Search;
        int tab = -1;
        if (watched == m_tabs) {
            tab = m_tabs->tabAt(drop->position().toPoint());
            target = tab >= 0 ? Target::Tab : Target::NewTab;
        } else if (watched != m_tabs && tabTarget) {
            target = Target::NewTab;
        } else if (drop->modifiers() & Qt::ControlModifier) {
            target = Target::NewTab;
        }
        if (event->type() != QEvent::Drop) {
            const QString hint = target == Target::Tab      ? I18n::text("Set Search in this Tab")
                                 : target == Target::NewTab ? (tabTarget ? I18n::text("New Tab") : I18n::text("Search Filename in New Tab"))
                                                            : I18n::text("Search Filename");
            QToolTip::showText(QCursor::pos() + QPoint(16, 20), hint, qobject_cast<QWidget *>(watched));
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            return true;
        }
        QToolTip::hideText();
        if (target == Target::Tab || target == Target::NewTab) {
            if (watched->property("searchDropPane").isValid())
                if (PaneInfo *pane = paneById(watched->property("searchDropPane").toInt())) activatePane(pane);
            if (target == Target::Tab) setCurrentTab(tab);
            else newTab();
            noteSearch();
            setQuery(query);
            runSearch();
            updateTabTitle(m_currentTab);
            m_search->setFocus();
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            return true;
        }
        {
            bool started = false;
            QString previous = m_search->text();
            if (watched != m_search && watched != menuBar()) {
                PaneInfo *pane = paneById(watched->property("searchDropPane").toInt());
                if (!pane) { drop->ignore(); return true; }
                if (pane != m_host) {
                    previous = pane->states[pane->current].query;
                    pane->states[pane->current].query = query;
                    started = true;
                }
                activatePane(pane);
            }
            {
                const QSignalBlocker blocker(m_search);
                // setText clears QLineEdit's undo history. A drop is one ordinary replacement edit.
                if (started) m_search->setText(previous);
                m_search->selectAll();
                m_search->insert(query);
            }
            updateSearchIcon();
            updateHistoryActions();
            updateTabTitle(m_currentTab);
            if (!started) runSearch();
            m_search->setFocus();
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        return true;
    }
    if (watched == m_filtersDock && event->type() == QEvent::ContextMenu) {
        auto *context = static_cast<QContextMenuEvent *>(event);
        showFilterSidebarMenu(-1, context->globalPos(), true);
        context->accept();
        return true;
    }
    if (m_filterList && (watched == m_filterList || watched == m_filterList->viewport())) {
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick) {
            if (static_cast<QMouseEvent *>(event)->button() == Qt::RightButton) {
                // Highlight the target without activating its filter or rebuilding the list mid-click.
                if (event->type() != QEvent::MouseButtonRelease) {
                    auto *mouse = static_cast<QMouseEvent *>(event);
                    const QPoint position = watched == m_filterList ? m_filterList->viewport()->mapFrom(m_filterList, mouse->position().toPoint()) : mouse->position().toPoint();
                    const int row = m_filterList->indexAt(position).row();
                    if (row >= 0) { const QSignalBlocker blocker(m_filterList); m_filterList->setCurrentRow(row); }
                }
                event->accept();
                return true;
            }
        }
        if (event->type() == QEvent::ContextMenu) {
            auto *context = static_cast<QContextMenuEvent *>(event);
            const bool keyboard = context->reason() == QContextMenuEvent::Keyboard;
            const QPoint position = watched == m_filterList ? m_filterList->viewport()->mapFrom(m_filterList, context->pos()) : context->pos();
            const int row = keyboard ? m_filterList->currentRow() : m_filterList->indexAt(position).row();
            const QPoint anchor = row >= 0 ? m_filterList->visualItemRect(m_filterList->item(row)).center() : m_filterList->viewport()->rect().center();
            showFilterSidebarMenu(row, keyboard ? m_filterList->viewport()->mapToGlobal(anchor) : context->globalPos());
            context->accept();
            return true;
        }
    }

    // Up and Down in the search box are not the window's Item Up and Item Down. While the history list is open the
    // keyboard is in it, though the focus stays in the search box; otherwise they move the focus to the results, as
    // in Everything 1.5 (checked by hand, 2026-12-09), so Ctrl+A and typing then act on the list (#95).
    if (watched == m_search && event->type() == QEvent::ShortcutOverride) {
        const auto *pressed = static_cast<QKeyEvent *>(event);
        const int key = pressed->key();
        const bool plain = !(pressed->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
        if ((key == Qt::Key_Down || key == Qt::Key_Up) && (plain || (m_completer && m_completer->popup()->isVisible()))) {
            event->accept();
            return true;
        }
        // Ctrl+Shift+Z is Undo History, as in Everything, and not the box's own redo; that is Ctrl+Y below.
        if (pressed->matches(QKeySequence::Redo) && !commandForKey(QKeySequence(pressed->keyCombination()), m_search).isEmpty()) {
            event->ignore();
            return true;
        }
        if (pressed->keyCombination() == QKeyCombination(Qt::ControlModifier, Qt::Key_Y) && commandForKey(QKeySequence(pressed->keyCombination()), m_search).isEmpty()) event->accept();
    }
    if (watched == m_search && event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->keyCombination() == QKeyCombination(Qt::ControlModifier, Qt::Key_Y)) {
        m_search->redo();
        return true;
    }
    // Qt closes the open list for a press beside it, but the second of two quick clicks is a double click.
    if (m_completer && watched == m_completer->popup() && event->type() == QEvent::MouseButtonDblClick &&
        !m_completer->popup()->rect().contains(static_cast<QMouseEvent *>(event)->position().toPoint())) {
        m_completer->popup()->hide();
        return true;
    }
    // A press beside the open list closes it, and then reaches what is under the mouse: on the arrow that is all it does.
    if (m_completer && watched == m_completer->popup() && event->type() == QEvent::Hide) m_historyHidden.start();
    if (watched == m_historyArrowButton && m_historyArrowButton && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)) {
        m_historyArrowCloses = m_historyHidden.isValid() && m_historyHidden.elapsed() < 100;
        m_historyHidden.invalidate();
    }
    // The drop-down lent to Search Suggestions goes back when it closes.
    if (m_completer && watched == m_completer->popup() && event->type() == QEvent::Hide && !m_options.historySuggestionsAlways && m_options.searchAsYouType)
        QTimer::singleShot(0, this, [this] { if (!m_options.historySuggestionsAlways && m_options.searchAsYouType) m_search->setCompleter(nullptr); });
    // The table or the grid, whichever shows the rows.
    const bool inList = watched == m_view || (m_grid && watched == m_grid);
    const bool inListViewport = watched == m_view->viewport() || (m_grid && watched == m_grid->viewport());
    if ((inList || inListViewport) && event->type() == QEvent::ContextMenu) m_menuByKey = static_cast<QContextMenuEvent *>(event)->reason() == QContextMenuEvent::Keyboard;
    if (inList && event->type() == QEvent::FocusIn) m_listFocused.start();
    if ((inListViewport && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick)) ||
        (inList && event->type() == QEvent::KeyPress))
        renameByClick(event, activeView()->viewport());
    if (inListViewport && event->type() == QEvent::MouseButtonPress) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton)
            m_model->setDragColumn(watched == m_view->viewport() ? m_view->indexAt(mouse->position().toPoint()).column() : ResultModel::Name);
    }
#ifdef Q_OS_WIN
    // Qt takes two clicks five pixels apart for a double click, Windows only two.
    if (inListViewport && event->type() == QEvent::MouseButtonPress) m_pressedAt = static_cast<QMouseEvent *>(event)->globalPosition();
    if (inListViewport && event->type() == QEvent::MouseButtonDblClick) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QPointF off = (mouse->globalPosition() - m_pressedAt) * devicePixelRatioF();
        if (qAbs(off.x()) * 2 > GetSystemMetrics(SM_CXDOUBLECLK) || qAbs(off.y()) * 2 > GetSystemMetrics(SM_CYDOUBLECLK)) {
            QMouseEvent press(QEvent::MouseButtonPress, mouse->position(), mouse->globalPosition(), mouse->button(), mouse->buttons(), mouse->modifiers(), mouse->pointingDevice());
            QCoreApplication::sendEvent(watched, &press);
            return true;
        }
    }
#endif
    if (inListViewport && event->type() == QEvent::MouseButtonDblClick) {
        // Alt and a double click are for Properties, as in Explorer.
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::AltModifier && activeView()->indexAt(mouse->position().toPoint()).isValid()) {
            QTimer::singleShot(0, this, &MainWindow::showProperties);  // it opens a dialog: not while the click is handled
            return true;
        }
    }
    if (watched == m_progress && event->type() == QEvent::MouseButtonDblClick) {
        cancelQuery();
        return true;
    }
    if ((watched == m_search || (m_grid && watched == m_grid) || watched == m_view) && event->type() == QEvent::KeyPress && m_model->isSearching()) {
        // Escape, and Ctrl+Break, cancel what is under way before they do anything else.
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape || (key->key() == Qt::Key_Pause && (key->modifiers() & Qt::ControlModifier))) {
            cancelQuery();
            return true;
        }
    }
    if ((watched == m_omitLabel || watched == m_tempOmitLabel) && event->type() == QEvent::MouseButtonDblClick) {
        if (watched == m_tempOmitLabel) clearTemporaryOmissions();
        else if (static_cast<QMouseEvent *>(event)->modifiers() & Qt::AltModifier) organizeOmissions();
        else setOmitting(false);
        return true;
    }
    if (watched == m_tabs && event->type() == QEvent::MouseButtonDblClick && m_options.tabsDoubleClickClose) {
        const auto *click = static_cast<QMouseEvent *>(event);
        const int at = m_tabs->tabAt(click->position().toPoint());
        if (at >= 0 && click->button() == Qt::LeftButton) {
            closeTab(at);
            return true;
        }
    }
    // As in Everything: a double click on the bar beside the tabs opens one.
    if ((watched == m_tabs || watched == m_tabSpace) && event->type() == QEvent::MouseButtonDblClick) {
        const auto *click = static_cast<QMouseEvent *>(event);
        if (click->button() == Qt::LeftButton && (watched == m_tabSpace || m_tabs->tabAt(click->position().toPoint()) < 0)) {
            newTab();
            return true;
        }
    }
    if (watched == m_tabs && event->type() == QEvent::MouseButtonRelease) {
        const auto *click = static_cast<QMouseEvent *>(event);
        // As in Everything (and Firefox): a middle click on a tab closes it, and on the bar beside the tabs opens one.
        if (click->button() == Qt::MiddleButton) {
            const int at = m_tabs->tabAt(click->position().toPoint());
            if (at >= 0) closeTab(at);
            else newTab();
            return true;
        }
    }
    if (watched == m_tabSpace && event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) {
        newTab();
        return true;
    }
    // A middle click in the search box clears it, as in Everything (instead of pasting the selection, as X11 does).
    if (watched == m_search && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick) &&
        static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) {
        if (event->type() == QEvent::MouseButtonRelease) m_search->clear();
        return true;
    }
    if (inList && m_options.wrapFocus > 0 && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const int rows = m_model->rowCount(), current = activeView()->currentIndex().row();
        const bool up = key->key() == Qt::Key_Up && current == 0, down = key->key() == Qt::Key_Down && current == rows - 1;
        if ((up || down) && rows > 0 && !(key->modifiers() & ~Qt::KeypadModifier)) {
            if (m_options.wrapFocus == 2) m_search->setFocus();
            else selectOnly(up ? rows - 1 : 0);
            return true;
        }
    }
    if (watched == m_view && event->type() == QEvent::KeyPress) {
        // Qt extends a keyboard selection from an anchor it can only find on screen; Shift with a far move needs ours.
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() & Qt::ShiftModifier && m_view->currentIndex().isValid()) {
            const bool ctrl = key->modifiers() & Qt::ControlModifier;
            const int current = m_view->currentIndex().row();
            const int page = qMax(1, m_view->viewport()->height() / RowHeight - 1);
            int target = 0;
            bool far = true;
            if (!ctrl && key->key() == Qt::Key_Up) target = current - 1;
            else if (!ctrl && key->key() == Qt::Key_Down) target = current + 1;
            else if (!ctrl && key->key() == Qt::Key_PageUp) target = current - page;
            else if (!ctrl && key->key() == Qt::Key_PageDown) target = current + page;
            else if (ctrl && key->key() == Qt::Key_Home) target = 0;
            else if (ctrl && key->key() == Qt::Key_End) target = m_model->rowCount() - 1;
            else far = false;
            if (far) {
                extendSelectionTo(target, false);
                return true;
            }
        }
    }
    if (inListViewport && m_options.middleClickOpensPath && event->type() == QEvent::MouseButtonPress &&
        static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) {
        const QModelIndex at = activeView()->indexAt(static_cast<QMouseEvent *>(event)->position().toPoint());
        if (at.isValid()) {
            selectOnly(at.row());
            openSelectedFolders();
            return true;
        }
    }
    if ((inListViewport || inList) && event->type() == QEvent::MouseButtonPress) {
        const auto *button = static_cast<QMouseEvent *>(event);
        if (button->button() == Qt::MiddleButton) return true;  // it selects nothing
        if (button->button() == Qt::BackButton) {
            searchBack();
            return true;
        }
        if (button->button() == Qt::ForwardButton) {
            searchForward();
            return true;
        }
    }
    if (inListViewport && activeView() == m_view && !m_options.fullRowSelect &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick)) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QModelIndex at = m_view->indexAt(mouse->position().toPoint());
        if (mouse->button() == Qt::LeftButton && at.isValid() && at.column() != ResultModel::Name) return true;
    }
    if (inListViewport && event->type() == QEvent::MouseMove) {
        const QModelIndex at = activeView()->indexAt(static_cast<QMouseEvent *>(event)->position().toPoint());
        m_hotPosition = static_cast<QMouseEvent *>(event)->position().toPoint();
        const int previousHot = m_hotRow;
        m_hotRow = at.isValid() ? at.row() : -1;
        m_hotColumn = at.isValid() ? at.column() : -1;
        if (m_hotRow != previousHot && m_hotRow >= 0 && Behavior::singleClickEnabled(activeView())) m_hoverSelect.start();
    } else if (inListViewport && event->type() == QEvent::Leave) {
        m_hoverSelect.stop();
        m_hotRow = -1;
    }
    if (inListViewport && event->type() == QEvent::Wheel) {
        // Ctrl and the wheel change the view: up for larger pictures, down for smaller.
        const auto *wheel = static_cast<QWheelEvent *>(event);
        if (wheel->modifiers() & Qt::ControlModifier) {
            const int dy = wheel->angleDelta().y();
            // A notch of the wheel is 120; a touchpad sends small amounts, which add up to a step.
            m_wheelSum += dy;
            const int steps = m_wheelSum / 120;
            m_wheelSum -= steps * 120;
            if (steps != 0) stepViewMode(steps);
            return true;
        }
    }
    if (watched == m_view->viewport() && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease) &&
        detailsMouse(static_cast<QMouseEvent *>(event)))
        return true;
    if (inListViewport && event->type() == QEvent::MouseButtonPress) {
        const auto *click = static_cast<QMouseEvent *>(event);
        const QModelIndex at = activeView()->indexAt(click->position().toPoint());
        if (click->button() == Qt::LeftButton && at.isValid()) {
            if (!(click->modifiers() & Qt::ShiftModifier)) {
                m_anchor = at;
            } else {
                extendSelectionTo(at.row(), click->modifiers() & Qt::ControlModifier);
                return true;
            }
        }
    }
    if (watched == m_search && event->type() == QEvent::MouseButtonPress && m_options.selectSearchOnClick && !m_search->hasFocus()) {
        // Let the click place the cursor first, then take all of the text.
        QTimer::singleShot(0, m_search, &QLineEdit::selectAll);
    }
    if ((watched == m_search || inList) && event->type() == QEvent::KeyPress) {
        // Tab and Shift+Tab go between the search box and the list, as in Everything.
        const auto *tab = static_cast<QKeyEvent *>(event);
        if ((tab->key() == Qt::Key_Tab || tab->key() == Qt::Key_Backtab) && !(tab->modifiers() & Qt::ControlModifier)) {
            if (watched == m_search) {
                activeView()->setFocus();
                if (!m_view->currentIndex().isValid() && m_model->rowCount() > 0) selectOnly(0);
            } else {
                m_search->setFocus();
                m_search->selectAll();
            }
            return true;
        }
    }
    if (inList && event->type() == QEvent::KeyPress) {
        // Typing in the list jumps to a name; Space is a character only once the text has begun.
        const auto *typed = static_cast<QKeyEvent *>(event);
        const bool plain = !(typed->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
        const QString text = typed->text();
        if (plain && typed->key() == Qt::Key_Backspace && !m_jump.isEmpty()) {
            typeToJump(QString(), true);
            return true;
        }
        if (plain && text.size() == 1 && text[0].isPrint() && (text[0] != QLatin1Char(' ') || !m_jump.isEmpty())) {
            typeToJump(text, false);
            return true;
        }
    }
    if (watched == m_view && event->type() == QEvent::KeyPress) {
        // Ctrl+Left and Ctrl+Right scroll a page sideways.
        const auto *page = static_cast<QKeyEvent *>(event);
        if ((page->modifiers() & Qt::ControlModifier) && !(page->modifiers() & Qt::ShiftModifier) &&
            (page->key() == Qt::Key_Left || page->key() == Qt::Key_Right)) {
            QScrollBar *bar = m_view->horizontalScrollBar();
            bar->setValue(bar->value() + (page->key() == Qt::Key_Left ? -bar->pageStep() : bar->pageStep()));
            return true;
        }
    }
    if (watched == m_search && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            activeView()->setFocus();
            if (!m_view->currentIndex().isValid() && m_model->rowCount() > 0) selectOnly(0);
            return true;
        }
        if (key == Qt::Key_Escape) {
            if (m_search->text().isEmpty() && m_options.escapeCloses) {
                close();
                return true;
            }
            m_search->clear();
            return true;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}
