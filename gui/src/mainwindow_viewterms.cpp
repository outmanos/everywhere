// Everything's UI functions in the search (sort:, columns:, thumbnails:, preview:, layout: ...): what they change lasts
// while they are in the search. The first time a term changes something, what was there is kept; when the term leaves
// the search (or the window is closed), it is put back. Nothing a term does is saved.
#include "mainwindow.h"

#include <QComboBox>
#include <QDockWidget>
#include <QHeaderView>
#include <QMenuBar>
#include <QPainter>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QStyleOptionComboBox>
#include <QTableView>

#include "behavior.h"
#include "commandline.h"
#include "glyphs.h"
#include "mainwindow_p.h"
#include "resultmodel.h"
#include "viewterms.h"

namespace {
// The parts of the window a layout term names (Everything's layout items), plus the bookmarks sidebar.
const QStringList LayoutItems = {QStringLiteral("menu"), QStringLiteral("fullscreen-menu"), QStringLiteral("preview"), QStringLiteral("folders"),
                                 QStringLiteral("filters"), QStringLiteral("bookmarks"), QStringLiteral("filterbar"), QStringLiteral("statusbar"),
                                 QStringLiteral("header")};
}  // namespace

void MainWindow::applyViewTerms(const ViewTerms::Terms &t) {
    ViewTemp &v = m_viewTemp;
    if (m_applyingViewTerms) return;
    m_applyingViewTerms = true;
    Options o = m_options;  // the parts that live in the options, applied once at the end

    // sort:, sort-ascending:, sort-descending: (several keys: the first sorts, the next two break ties).
    if (!t.sort.isEmpty() || t.sortOrder != 0) {
        if (!v.sort) v.sort = ViewTemp::Sort{m_sortColumn, int(m_sortOrder), m_thenSort, m_randomOrder};
        QList<QPair<int, bool>> keys;
        for (const ViewTerms::SortKey &k : t.sort) {
            int column = 0, order = -1;
            if (!CommandLine::sortFor(k.name, &column, &order)) continue;
            const bool descending = k.order != 0 ? k.order < 0 : (order >= 0 ? order == 1 : CommandLine::sortDescendingByDefault(column));
            keys.append({column, descending});
        }
        // sort-ascending: alone turns the sort there was.
        if (keys.isEmpty()) keys.append({v.sort->column, v.sort->order == Qt::DescendingOrder});
        if (t.sortOrder != 0 && (t.sort.isEmpty() || t.sort.first().order == 0)) keys.first().second = t.sortOrder < 0;
        m_randomOrder = false;
        m_sortColumn = keys.first().first;
        m_sortOrder = keys.first().second ? Qt::DescendingOrder : Qt::AscendingOrder;
        m_thenSort = keys.mid(1, 2);
        applySortOptions();
        m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    } else if (v.sort) {
        m_sortColumn = v.sort->column;
        m_sortOrder = static_cast<Qt::SortOrder>(v.sort->order);
        m_thenSort = v.sort->then;
        m_randomOrder = v.sort->random;
        v.sort.reset();
        applySortOptions();
        m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    }

    // sort-mix:, no-sort-mix:
    const auto setMix = [this](bool mix) {
        m_mixFiles = mix;
        if (m_mixAction) {
            const QSignalBlocker blocker(m_mixAction);
            m_mixAction->setChecked(mix);
        }
        applySortOptions();
    };
    if (t.sortMix) {
        if (!v.mix) v.mix = m_mixFiles;
        if (m_mixFiles != *t.sortMix) setMix(*t.sortMix);
    } else if (v.mix) {
        setMix(*v.mix);
        v.mix.reset();
    }

    // columns:, add-columns:, remove-columns: (the Name column always stays), with widths in logical pixels. Shown
    // after the options are applied below, which put the saved columns back.
    std::optional<QList<int>> columnsWanted;
    if (t.columns || !t.addColumns.isEmpty() || !t.removeColumns.isEmpty()) {
        if (!v.columns) v.columns = shownColumns();
        QList<int> list = *v.columns;
        QList<QPair<int, int>> widths;
        if (t.columns) {
            list.clear();
            for (const ViewTerms::Column &c : *t.columns) {
                const int column = CommandLine::columnForProperty(c.name);
                if (column < 0 || list.contains(column)) continue;
                list.append(column);
                if (c.width > 0) widths.append({column, c.width});
            }
            if (!list.contains(ResultModel::Name)) list.prepend(ResultModel::Name);
        }
        for (const ViewTerms::Column &c : t.addColumns) {
            const int column = CommandLine::columnForProperty(c.name);
            if (column < 0 || list.contains(column)) continue;
            if (c.position >= 0) list.insert(qMin(c.position, int(list.size())), column);
            else list.append(column);
            if (c.width > 0) widths.append({column, c.width});
        }
        for (const QString &name : t.removeColumns) {
            const int column = CommandLine::columnForProperty(name);
            if (column != ResultModel::Name) list.removeAll(column);
        }
        columnsWanted = list;
        QHeaderView *header = m_view->horizontalHeader();
        for (const auto &[column, width] : widths) {
            if (!v.widths.contains(column)) v.widths.insert(column, header->sectionSize(column));
            if (header->sectionSize(column) != width) header->resizeSection(column, width);
        }
    } else if (v.columns) {
        columnsWanted = *v.columns;
        for (auto it = v.widths.cbegin(); it != v.widths.cend(); ++it) m_view->horizontalHeader()->resizeSection(it.key(), it.value());
        v.columns.reset();
        v.widths.clear();
    }

    // details:, thumbnails:[size] (without a size, the last thumbnail size).
    if (t.view) {
        if (!v.thumbnailSize) v.thumbnailSize = m_options.thumbnailSize;
        const int last = m_options.lastThumbnailSize > 0 ? m_options.lastThumbnailSize : Options::ThumbnailPresets[2];
        o.thumbnailSize = *t.view == 0 ? 0 : qBound(int(Options::MinThumbnail), *t.view < 0 ? last : *t.view, int(Options::MaxThumbnail));
    } else if (v.thumbnailSize) {
        o.thumbnailSize = *v.thumbnailSize;
        v.thumbnailSize.reset();
    }

    // alternate-row-color:, no-alternate-row-color:
    if (t.alternateRows) {
        if (!v.alternateRows) v.alternateRows = m_options.alternateRows;
        o.alternateRows = *t.alternateRows;
    } else if (v.alternateRows) {
        o.alternateRows = *v.alternateRows;
        v.alternateRows.reset();
    }

    // on-top:, no-on-top: (updateOnTop follows the term while it is there).
    if (t.onTop) {
        v.onTop = *t.onTop;
        if (windowFlags().testFlag(Qt::WindowStaysOnTopHint) != *t.onTop) setAlwaysOnTop(*t.onTop);
    } else if (v.onTop) {
        v.onTop.reset();
        updateOnTop();
    }

    // layout:, add-layout:, remove-layout:, and the single switches for the preview and the sidebars.
    QHash<QString, bool> want;
    if (t.layout)
        for (const QString &item : LayoutItems)
            if (item != QLatin1String("bookmarks")) want.insert(item, t.layout->contains(item));
    for (const QString &item : t.addLayout) want.insert(item, true);
    for (const QString &item : t.removeLayout) want.insert(item, false);
    if (t.preview) want.insert(QStringLiteral("preview"), *t.preview);
    if (t.foldersSidebar) want.insert(QStringLiteral("folders"), *t.foldersSidebar);
    if (t.filtersSidebar) want.insert(QStringLiteral("filters"), *t.filtersSidebar);
    if (t.bookmarksSidebar) want.insert(QStringLiteral("bookmarks"), *t.bookmarksSidebar);
    const auto dockOf = [this](const QString &item) -> QDockWidget * {
        if (item == QLatin1String("folders")) return m_foldersDock;
        if (item == QLatin1String("filters")) return m_filtersDock;
        if (item == QLatin1String("bookmarks")) return m_bookmarksDock;
        return nullptr;
    };
    const auto shown = [&](const QString &item) -> bool {
        if (QDockWidget *dock = dockOf(item)) return !dock->isHidden();
        if (item == QLatin1String("menu")) return !menuBar()->isHidden();
        if (item == QLatin1String("fullscreen-menu")) return m_fullscreenMenu;
        if (item == QLatin1String("preview")) return o.showPreview;
        if (item == QLatin1String("filterbar")) return o.showFilterBar;
        if (item == QLatin1String("statusbar")) return o.showStatusBar;
        return !m_view->horizontalHeader()->isHidden();  // header
    };
    const auto show = [&](const QString &item, bool on) {
        if (QDockWidget *dock = dockOf(item)) dock->setVisible(on);
        else if (item == QLatin1String("menu")) { menuBar()->setVisible(on); fitTopMargin(this); }
        else if (item == QLatin1String("fullscreen-menu")) { m_fullscreenMenu = on; if (isFullScreen()) { menuBar()->setVisible(on); fitTopMargin(this); } }
        else if (item == QLatin1String("preview")) o.showPreview = on;
        else if (item == QLatin1String("filterbar")) o.showFilterBar = on;
        else if (item == QLatin1String("statusbar")) o.showStatusBar = on;
        else m_view->horizontalHeader()->setVisible(on);
    };
    for (const QString &item : LayoutItems) {
        if (want.contains(item)) {
            if (!v.shown.contains(item)) v.shown.insert(item, shown(item));
            if (shown(item) != want.value(item)) show(item, want.value(item));
        } else if (v.shown.contains(item)) {
            show(item, v.shown.take(item));
        }
    }

    if (!(o == m_options)) {
        applyOptions(o);
        if (m_previewAction) {
            const QSignalBlocker blocker(m_previewAction);
            m_previewAction->setChecked(m_options.showPreview);
        }
    }
    // Applying options shows the saved columns again: the term's (or the ones it replaced) go on top of that.
    if (columnsWanted && *columnsWanted != shownColumns()) {
        showColumns(*columnsWanted, false);
        updateWantProps();
    }
    m_applyingViewTerms = false;
}

void MainWindow::restoreViewTerms() { applyViewTerms(ViewTerms::Terms()); }

// The options as they are without what the search's UI functions changed for now, for anything that saves them.
Options MainWindow::optionsWithoutViewTerms() const {
    Options o = m_options;
    if (m_viewTemp.thumbnailSize) o.thumbnailSize = *m_viewTemp.thumbnailSize;
    if (m_viewTemp.alternateRows) o.alternateRows = *m_viewTemp.alternateRows;
    if (m_viewTemp.shown.contains(QStringLiteral("preview"))) o.showPreview = m_viewTemp.shown.value(QStringLiteral("preview"));
    if (m_viewTemp.shown.contains(QStringLiteral("filterbar"))) o.showFilterBar = m_viewTemp.shown.value(QStringLiteral("filterbar"));
    if (m_viewTemp.shown.contains(QStringLiteral("statusbar"))) o.showStatusBar = m_viewTemp.shown.value(QStringLiteral("statusbar"));
    return o;
}
