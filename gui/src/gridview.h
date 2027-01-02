#pragma once

#include "resultmodel.h"
#include "resultsaccessible.h"

#include <QDropEvent>
#include <QKeyEvent>
#include <QListView>
#include <QMouseEvent>
#include <QPointer>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyleOptionRubberBand>
#include <QStylePainter>

#include <algorithm>
#include <limits>

// The thumbnail grid. Picking a picture picks the whole row, as in the table. Every cell has the same size, so where one is
// follows from its number: QListView's own layout keeps a place for each, which for millions of files takes seconds at every
// change of size, and nothing of it is used here.
class GridView : public QListView {
public:
    using QListView::QListView;

    // How many times the cells have been laid out, for tests.
    int layouts = 0;
    void doItemsLayout() override {
        ++layouts;
        QAbstractItemView::doItemsLayout();  // the scroll bars and a repaint
    }
    // Drags started from the grid, for tests; with dryDrags none is carried out (a drag waits for the mouse).
    int drags = 0;
    bool dryDrags = false;
    // Dragged by the thumbnail, or by the cell as it is drawn. (QListView would look for the cells in its own layout.)
    void startDrag(Qt::DropActions actions) override {
        ++drags;
        const QPointer<GridView> alive(this);
        if (!dryDrags) ResultsAccessible::dragByPicture(this, actions, [this] { return cellPicture(); });
        if (alive) m_dragged = true;
    }
    QPixmap cellPicture() const {
        const QModelIndex index = currentIndex();
        if (!index.isValid() || !selectionModel()) return {};
        const QModelIndex cell = index.siblingAtColumn(modelColumn());
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = QRect(QPoint(), itemSize());
        option.state |= QStyle::State_Selected;
        QPixmap picture(option.rect.size() * devicePixelRatioF());
        picture.setDevicePixelRatio(devicePixelRatioF());
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        itemDelegateForIndex(cell)->paint(&painter, option, cell);
        painter.end();
        return ResultModel::withCount(picture, static_cast<int>(selectionModel()->selectedRows().size()));
    }

    QRect visualRect(const QModelIndex &index) const override {
        if (!index.isValid() || index.model() != model() || index.column() != modelColumn()) return {};
        const QRect cell = cellAt(index.row());
        const QSize size = itemSize();
        return {cell.x() + (cell.width() - size.width()) / 2, cell.y() + (cell.height() - size.height()) / 2, size.width(), size.height()};
    }
    QModelIndex indexAt(const QPoint &point) const override {
        const int row = rowNear(point);
        if (row < 0) return {};
        const QModelIndex index = model()->index(row, modelColumn());
        return visualRect(index).contains(point) ? index : QModelIndex();
    }
    void scrollTo(const QModelIndex &index, ScrollHint hint = EnsureVisible) override {
        if (!index.isValid() || index.model() != model()) return;
        // The place is counted in cells as they are now.
        if (model()->rowCount() != m_rows || gridSize().height() != m_high || columns() != m_wide) updateGeometries();
        const QSize grid = gridSize();
        const qint64 top = qint64(index.row() / columns()) * grid.height(), bottom = top + grid.height();
        const qint64 from = offset();
        const int page = viewport()->height();
        qint64 to = from;
        if (hint == PositionAtTop) to = top;
        else if (hint == PositionAtBottom) to = bottom - page;
        else if (hint == PositionAtCenter) to = top - (page - grid.height()) / 2;
        else if (top < from || grid.height() > page) to = top;
        else if (bottom > from + page) to = bottom - page;
        if (to != from) verticalScrollBar()->setValue(static_cast<int>(qMax<qint64>(0, to) / m_unit));
    }

    // (QListView would lay its cells out to find these.)
    int verticalOffset() const override { return static_cast<int>(qMin<qint64>(offset(), std::numeric_limits<int>::max())); }
    int horizontalOffset() const override { return 0; }
    bool isIndexHidden(const QModelIndex &) const override { return false; }

protected:
    // Rows and pictures arrive all the time while scrolling. None of that changes where the cells are: a repaint is enough.
    void dataChanged(const QModelIndex &, const QModelIndex &, const QList<int> & = QList<int>()) override { viewport()->update(); }
    // The grid shares the selection of the rows, and what a screen reader is told of it is said there.
    void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override {
        ResultsAccessible::tellSelected(this, selected, deselected);
        QAbstractItemView::selectionChanged(selected, deselected);
    }
    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override {
        ResultsAccessible::tellCurrent(this, current);
        QAbstractItemView::currentChanged(current, previous);
    }
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex &index, const QEvent *event = nullptr) const override {
        auto flags = QListView::selectionCommand(index, event);
        if (flags != QItemSelectionModel::NoUpdate) flags |= QItemSelectionModel::Rows;
        return flags;
    }

    void updateGeometries() override {
        // The first file on the screen stays there when the cells get another size or go into other lines.
        const int high = qMax(1, gridSize().height()), wide = columns();
        const bool moved = m_high > 0 && (high != m_high || wide != m_wide);
        const qint64 first = moved ? offset() / m_high * m_wide : 0;
        m_high = high;
        m_wide = wide;
        m_rows = model() ? model()->rowCount() : 0;
        const qint64 lines = (qint64(m_rows) + columns() - 1) / columns();
        const int page = viewport()->height();
        const qint64 most = qMax<qint64>(0, lines * gridSize().height() - page);
        // A scroll bar counts to two billion: beyond that, several pixels a step.
        m_unit = most / std::numeric_limits<int>::max() + 1;
        QScrollBar *bar = verticalScrollBar();
        bar->setPageStep(static_cast<int>(page / m_unit));
        bar->setSingleStep(static_cast<int>(qMax<qint64>(1, gridSize().height() / m_unit)));
        bar->setRange(0, static_cast<int>((most + m_unit - 1) / m_unit));
        horizontalScrollBar()->setRange(0, 0);
        if (moved) {
            bar->setValue(static_cast<int>(first / wide * high / m_unit));
            viewport()->update();
        }
        QAbstractItemView::updateGeometries();
    }
    void resizeEvent(QResizeEvent *event) override {
        QAbstractItemView::resizeEvent(event);
        updateGeometries();
    }
    void scrollContentsBy(int dx, int dy) override {
        if (m_unit == 1) viewport()->scroll(dx, dy);
        else viewport()->update();
    }

    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers) override {
        const int rows = model() ? model()->rowCount() : 0;
        if (rows == 0) return {};
        const QModelIndex current = currentIndex();
        if (!current.isValid()) return model()->index(0, modelColumn());
        const int wide = columns(), page = qMax(1, viewport()->height() / qMax(1, gridSize().height())), at = current.row();
        qint64 to = at;
        switch (action) {
        case MoveUp: to = at >= wide ? at - wide : at; break;
        // In the line before the last there may be nothing below.
        case MoveDown: to = qint64(at) + wide < rows ? at + wide : (at / wide < (rows - 1) / wide ? rows - 1 : at); break;
        case MoveLeft: to = at + (isRightToLeft() ? 1 : -1); break;
        case MoveRight: to = at + (isRightToLeft() ? -1 : 1); break;
        case MovePrevious: to = at - 1; break;
        case MoveNext: to = at + 1; break;
        case MoveHome: to = 0; break;
        case MoveEnd: to = rows - 1; break;
        case MovePageUp: to = at - qMin<qint64>(at / wide, page) * wide; break;
        case MovePageDown: to = at + qint64(page) * wide; break;
        }
        return model()->index(static_cast<int>(qBound(qint64(0), to, qint64(rows - 1))), modelColumn());
    }

    void setSelection(const QRect &rect, QItemSelectionModel::SelectionFlags command) override {
        if (!selectionModel() || !model()) return;
        QItemSelection picked;
        const auto add = [&](int first, int last) { picked.append(QItemSelectionRange(model()->index(first, modelColumn()), model()->index(last, modelColumn()))); };
        if (state() == DragSelectingState) {
            for (const auto &[first, last] : rowsIn(rect.normalized())) add(first, last);
        } else {
            const QModelIndex from = indexAt(rect.topLeft()), to = indexAt(rect.bottomRight());
            if (from.isValid() && to.isValid()) add(qMin(from.row(), to.row()), qMax(from.row(), to.row()));
            else if (from.isValid() && rect.width() == 1 && rect.height() == 1) add(from.row(), from.row());
        }
        selectionModel()->select(picked, command);
    }
    QRegion visualRegionForSelection(const QItemSelection &selection) const override {
        // What changes is told of by range, and a range can be millions of files: only those on the screen are drawn.
        if (selection.isEmpty() || !model()) return {};
        const auto [first, last] = onScreen(viewport()->rect());
        QRegion region;
        for (int row = first; row <= last; ++row) {
            const QModelIndex index = model()->index(row, modelColumn());
            if (std::any_of(selection.begin(), selection.end(), [&](const QItemSelectionRange &range) { return range.top() <= row && row <= range.bottom(); })) region += visualRect(index);
        }
        return region;
    }

    // Without what QListView does for cells that can be moved about.
    void dragMoveEvent(QDragMoveEvent *event) override {
        auto *results = qobject_cast<ResultModel *>(model());
        if (results) results->dropIn(ResultModel::DropIn::Thumbnails);
        QAbstractItemView::dragMoveEvent(event);
        if (results) results->sayDropAction(event, indexAt(event->position().toPoint()), this);
        viewport()->update();
    }
    void dragLeaveEvent(QDragLeaveEvent *event) override {
        ResultModel::leaveDrop();
        QAbstractItemView::dragLeaveEvent(event);
    }
    void dropEvent(QDropEvent *event) override {
        auto *results = qobject_cast<ResultModel *>(model());
        if (results) results->dropIn(ResultModel::DropIn::Thumbnails);
        if (results && results->dropNatively(event, indexAt(event->position().toPoint()), this)) {
            QDragLeaveEvent ended;
            QAbstractItemView::dragLeaveEvent(&ended);
            return;
        }
        QAbstractItemView::dropEvent(event);
        ResultModel::answerDrop(event);
    }

    void mousePressEvent(QMouseEvent *event) override {
        m_dragged = false;
        m_bandFrom = {event->position().toPoint().x(), offset() + event->position().toPoint().y()};
        QAbstractItemView::mousePressEvent(event);
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        m_dragged = true;  // moving on with the button down after one is no drag
        QAbstractItemView::mouseDoubleClickEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        // A drag that was called off with the button still down: moving on must not select the files on the way.
        if (!(event->buttons() & Qt::LeftButton)) m_dragged = false;
        if (m_dragged) return;
        QAbstractItemView::mouseMoveEvent(event);
        if (state() != DragSelectingState) return;
        m_bandTo = {event->position().toPoint().x(), offset() + event->position().toPoint().y()};
        m_band = true;
        viewport()->update();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        QAbstractItemView::mouseReleaseEvent(event);
        if (std::exchange(m_band, false)) viewport()->update();
    }

    void paintEvent(QPaintEvent *event) override {
        if (!model()) return;
        QStyleOptionViewItem base;
        initViewItemOption(&base);
        QStylePainter painter(viewport());
        const QModelIndex current = currentIndex();
        const bool focus = (hasFocus() || viewport()->hasFocus()) && current.isValid();
        const QModelIndex hover = viewport()->testAttribute(Qt::WA_UnderMouse) ? indexAt(viewport()->mapFromGlobal(QCursor::pos())) : QModelIndex();
        const auto [first, last] = onScreen(event->rect());
        for (int row = first; row <= last; ++row) {
            const QModelIndex index = model()->index(row, modelColumn());
            QStyleOptionViewItem option = base;
            option.rect = visualRect(index);
            if (!option.rect.intersects(event->rect())) continue;
            option.state.setFlag(QStyle::State_Selected, selectionModel() && selectionModel()->isSelected(index));
            if (!(model()->flags(index) & Qt::ItemIsEnabled)) {
                option.state &= ~QStyle::State_Enabled;
                option.palette.setCurrentColorGroup(QPalette::Disabled);
            }
            option.state.setFlag(QStyle::State_HasFocus, focus && current.row() == row);
            option.state.setFlag(QStyle::State_MouseOver, index == hover);
            itemDelegateForIndex(index)->paint(&painter, option, index);
        }
        if (showDropIndicator() && state() == DraggingState) {
            const QModelIndex over = indexAt(viewport()->mapFromGlobal(QCursor::pos()));
            if (over.isValid() && (model()->flags(over) & Qt::ItemIsDropEnabled) && folderAt(over)) {
                QStyleOption option;
                option.initFrom(this);
                option.rect = visualRect(over);
                style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemDrop, &option, &painter, this);
            }
        }
        if (m_band) {
            QStyleOptionRubberBand option;
            option.initFrom(this);
            option.shape = QRubberBand::Rectangle;
            option.opaque = false;
            option.rect = bandRect().intersected(viewport()->rect().adjusted(-16, -16, 16, 16));
            painter.drawControl(QStyle::CE_RubberBand, option);
        }
    }

private:
    bool m_dragged = false;
    bool folderAt(const QModelIndex &at) const {
        const auto *results = qobject_cast<const ResultModel *>(model());
        return !results || !results->dropFolder(at).isEmpty();
    }
    struct Place { int x = 0; qint64 y = 0; };
    static constexpr qint64 Far = 1 << 30;

    qint64 offset() const { return qint64(verticalScrollBar()->value()) * m_unit; }
    int columns() const { return qMax(1, viewport()->width() / qMax(1, gridSize().width())); }
    QSize itemSize() const { return itemDelegate() ? itemDelegate()->sizeHint(QStyleOptionViewItem(), QModelIndex()).boundedTo(gridSize()) : gridSize(); }
    // Where a cell is on the screen; far outside it as far as an int goes.
    QRect cellAt(int row) const {
        const QSize grid = gridSize();
        const int wide = columns(), x = (row % wide) * grid.width();
        const qint64 y = qint64(row / wide) * grid.height() - offset();
        return {isRightToLeft() ? viewport()->width() - x - grid.width() : x, static_cast<int>(qBound(-Far, y, Far)), grid.width(), grid.height()};
    }
    int rowNear(const QPoint &point) const {
        if (!model() || point.x() < 0) return -1;
        const QSize grid = gridSize();
        const int x = isRightToLeft() ? viewport()->width() - 1 - point.x() : point.x();
        const qint64 y = offset() + point.y();
        if (x < 0 || y < 0 || grid.isEmpty() || x / grid.width() >= columns()) return -1;
        const qint64 row = y / grid.height() * columns() + x / grid.width();
        return row < model()->rowCount() ? static_cast<int>(row) : -1;
    }
    // The first and the last file of the lines that `rect` touches.
    std::pair<int, int> onScreen(const QRect &rect) const {
        const int rows = model()->rowCount(), high = qMax(1, gridSize().height());
        const qint64 first = qMax<qint64>(0, offset() + rect.top()) / high * columns();
        const qint64 last = (qMax<qint64>(0, offset() + rect.bottom()) / high + 1) * columns() - 1;
        return {static_cast<int>(qMin<qint64>(first, rows)), static_cast<int>(qMin<qint64>(last, rows - 1))};
    }
    QRect bandRect() const {
        const auto at = [this](const Place &place) { return QPoint(place.x, static_cast<int>(qBound(-Far, place.y - offset(), Far))); };
        return QRect(at(m_bandFrom), at(m_bandTo)).normalized();
    }
    // The files a rectangle on the screen touches, line by line.
    QList<std::pair<int, int>> rowsIn(const QRect &rect) const {
        QList<std::pair<int, int>> out;
        const auto [first, last] = onScreen(rect);
        const int wide = columns();
        int from = -1, to = -1;
        for (int column = 0; column < wide; ++column) {
            const QRect cell = cellAt(column);
            const int gap = (cell.width() - itemSize().width()) / 2;
            if (rect.right() < cell.left() + gap || rect.left() > cell.right() - gap) continue;
            if (from < 0) from = column;
            to = column;
        }
        if (from < 0) return out;
        const int gap = (gridSize().height() - itemSize().height()) / 2;
        for (qint64 line = first / wide; line <= last / wide && line * wide + from <= last; ++line) {
            const QRect cell = cellAt(static_cast<int>(line * wide));
            if (rect.bottom() < cell.top() + gap || rect.top() > cell.bottom() - gap) continue;
            const int a = static_cast<int>(line * wide + from), b = static_cast<int>(qMin<qint64>(line * wide + to, last));
            if (!out.isEmpty() && out.last().second + 1 == a) out.last().second = b;
            else out.append({a, b});
        }
        return out;
    }

    int m_rows = 0;
    int m_high = 0, m_wide = 0;  // the height of a cell and the cells in a line, when last asked
    qint64 m_unit = 1;  // pixels a step of the scroll bar is
    Place m_bandFrom, m_bandTo;
    bool m_band = false;
};
