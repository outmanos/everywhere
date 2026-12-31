#include "mainwindow.h"
#include "resultmodel.h"
#include "splitview.h"
#include <QApplication>
#include <QEventLoop>
#include <QDir>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QTableView>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>
#include <QTimer>
#include <cstdio>
static bool waitFor(const std::function<bool()> &done) {
    QEventLoop loop; QTimer tick; tick.setInterval(20);
    QObject::connect(&tick, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit); tick.start(); if (!done()) loop.exec(); return done();
}
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state; app.setOrganizationName("PaneFocusSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    Options options; options.splitColumns = 3; options.splitRows = 1; options.restoreTabs = false; options.save();
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); window.resize(1400, 650); window.show(); window.setUpdateMode(2);
    QTest::qWait(100);
    window.setQuery(QString()); check(window.tabText(0) == QLatin1String("New Tab"), "empty search uses New Tab");
    window.setFilter(1); check(window.tabText(0) == QLatin1String("New Tab"), "empty filtered searches also use New Tab"); window.setFilter(0);
    window.splitView(Qt::Horizontal); window.splitView(Qt::Horizontal);
    check(window.paneCount() == 3, "three panes are available for isolation checks");
    auto *first = window.paneMirror(0); auto *second = window.paneMirror(1);
    if (!first || !second) return 1;
    check(waitFor([&] { return !window.model()->isLoading() && !first->model()->isLoading() && !second->model()->isLoading() && first->model()->rowCount() > 100; }), "all pane results load");
    QSignalSpy requests(first->model(), &ResultModel::requestSearch);
    QSignalSpy resets(first->model(), &QAbstractItemModel::modelReset);
    first->view()->selectRow(70); first->view()->selectionModel()->setCurrentIndex(first->model()->index(70, 0), QItemSelectionModel::NoUpdate);
    first->view()->verticalScrollBar()->setValue(40);
    const int scroll = first->view()->verticalScrollBar()->value();
    second->activateRequested(-1);
    check(waitFor([&] { return !window.model()->isLoading(); }), "the second pane becomes active");
    check(requests.isEmpty() && resets.isEmpty() && first->view()->verticalScrollBar()->value() == scroll, "activating another pane leaves untouched results and scroll alone");
    first->activateRequested(-1);
    check(waitFor([&] { return !window.model()->isLoading(); }), "the first pane becomes active");
    window.selectOnly(70); window.view()->verticalScrollBar()->setValue(40);
    auto *returnTo = window.paneMirror(1); if (!returnTo) return 1; returnTo->activateRequested(-1);
    check(waitFor([&] { return !window.model()->isLoading(); }), "switching back completes");
    first = window.paneMirror(0);
    check(requests.isEmpty() && resets.isEmpty(), "leaving an unchanged pane reuses its results without another search or reset");
    check(first && first->view()->verticalScrollBar()->value() == 40 && first->view()->selectionModel()->isRowSelected(70, {}), "the pane being left retains its scroll and selection");
    window.setUpdateMode(0);
    check(requests.size() == 1 && waitFor([&] { return !window.model()->isLoading() && !first->model()->isLoading(); }), "resuming updates refreshes inactive panes too");
    QTest::qWait(700);  // Status polling deliberately waits 600 ms after scrolling.
    requests.clear(); resets.clear();
    const bool notified = QMetaObject::invokeMethod(&window, "onStatusPolled", Qt::DirectConnection, Q_ARG(bool, true), Q_ARG(QString, QString()), Q_ARG(quint64, window.model()->version() + 1));
    window.setUpdateMode(2);
    check(notified && requests.size() == 1, "an index-change notification still refreshes inactive results");
    check(waitFor([&] { return !window.model()->isLoading() && !first->model()->isLoading(); }) && resets.isEmpty(), "index updates refresh an unchanged query in place without resetting its model");
    first->activateRequested(-1);
    check(waitFor([&] { return !window.model()->isLoading(); }) && window.view()->verticalScrollBar()->value() == 40 && window.view()->selectionModel()->isRowSelected(70, {}), "pane selection and scroll still restore after an index refresh");
    const quint64 cachedVersion = first->model()->version();
    QTemporaryFile fixture(QDir::currentPath() + QStringLiteral("/gui-pane-focus-XXXXXX.txt"));
    if (!fixture.open()) return 1;
    fixture.write("disposable pane cache fixture"); fixture.flush();
    QTimer poll; poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &window, [&] { if (!window.model()->isSearching()) window.runSearch(); });
    poll.start();
    check(waitFor([&] { return !window.model()->isLoading() && window.model()->version() != cachedVersion; }), "a real index change reaches the active pane while updates are stopped");
    poll.stop(); requests.clear(); resets.clear();
    returnTo = window.paneMirror(1); if (!returnTo) return 1; returnTo->activateRequested(-1);
    check(requests.size() == 1 && waitFor([&] { return !first->model()->isLoading(); }) && resets.isEmpty(), "leaving a pane with a stale hidden cache catches it up in place");
    check(waitFor([&] { return !window.model()->isLoading(); }), "the active pane settles before the handoff check");
    window.setQuery(QStringLiteral("ext:rs")); window.runSearch();
    check(waitFor([&] { return !window.model()->isLoading(); }), "a different active search loads before switching");
    const auto *cached = first->model()->waitForRow(0); if (!cached) return 1;
    const QByteArray cachedPath = cached->path;
    const QRect previousView(first->view()->mapTo(&window, QPoint()), first->view()->size());
    bool inspected = false, instantRows = false, instantFocus = false, stableGeometry = false;
    QObject::connect(first, &MirrorPane::resultsActivateRequested, &window, [&] {
        inspected = true;
        const auto *displayed = window.model()->row(0);
        instantRows = window.model()->isSearching() && displayed && displayed->path == cachedPath;
        instantFocus = window.view()->hasFocus();
        stableGeometry = QRect(window.view()->mapTo(&window, QPoint()), window.view()->size()) == previousView;
    });
    QSignalSpy activeResets(window.model(), &QAbstractItemModel::modelReset);
    window.view()->setFocus();
    QSignalSpy focusChanges(&app, &QApplication::focusChanged);
    QTableView *inactiveView = first->view();
    QTest::mousePress(inactiveView->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    check(window.view()->hasFocus() && !inactiveView->hasFocus(), "mouse-down does not give the temporary mirror a focus border");
    QTest::mouseRelease(inactiveView->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    check(waitFor([&] { return inspected && !window.model()->isLoading(); }), "a real results-view click activates its pane");
    check(instantRows, "target rows are visible immediately before the background search replies");
    check(instantFocus && window.view()->hasFocus(), "clicking results retains view focus instead of selecting the search box");
    bool temporaryFocus = false;
    for (const auto &change : focusChanges) temporaryFocus |= change[1].value<QWidget *>() == inactiveView;
    check(!temporaryFocus, "focus transfers directly to the working view without an intermediate mirror focus pulse");
    check(stableGeometry, "the results view stays in the same rectangle during handoff");
    check(activeResets.size() == 1 && window.model()->lastSearchWasInPlace(), "the background handoff verification does not reset the displayed view again");
    bool rapid = true;
    for (int turn = 0; turn < 6; ++turn) {
        const int target = window.hostPaneIndex() == 0 ? 1 : 0;
        auto *mirror = window.paneMirror(target); if (!mirror) { rapid = false; break; }
        const auto *before = mirror->model()->row(0); if (!before) { rapid = false; break; }
        const QByteArray expected = before->path;
        mirror->resultsActivateRequested();
        const auto *after = window.model()->row(0);
        rapid &= after && after->path == expected && window.view()->hasFocus();
    }
    check(rapid && waitFor([&] { return !window.model()->isLoading(); }) && window.view()->hasFocus(), "rapid switches retain the displayed pane and view focus while replies are pending");
    return failures;
}
