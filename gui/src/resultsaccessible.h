#pragma once

#include "resultmodel.h"
#include <QMouseEvent>
#include <QPersistentModelIndex>
#include <QPixmap>
#include <QTableView>

#include <functional>

// What screen readers and voice control are told about the list of results. Qt's own description offers every cell of
// every column, shown or not, and calls the ones outside the window invisible: a program that asks for the last one, or for
// the one after the last on the screen, then waits until Qt has made an object of each cell on the way (#449).
// The children of ours are the headings and the cells on the screen, as other long lists in Windows do it: a program that goes
// through all of them is done at once. Every other cell is reached by its row and column, and by being selected or current.
namespace ResultsAccessible {
// Once, before the first window.
void install();
// This view shows results: it is to be described by ours. Before anything asks for its description.
void describe(QAbstractItemView *view);
// What is selected or current has changed. Qt's own messages number the children its way, so a view that is described by
// ours sends these instead. They return false where Qt describes the view: then it is Qt's to say.
bool tellCurrent(QAbstractItemView *view, const QModelIndex &current);
bool tellSelected(QAbstractItemView *view, const QItemSelection &selected, const QItemSelection &deselected);

// Drags what is selected in a view of results with a picture: on Windows as Explorer does; elsewhere, and for what Explorer
// does not know, the thumbnail of the current file, or what `otherwise` draws.
// False when there is neither; true also when the view went away meanwhile.
bool dragByPicture(QAbstractItemView *view, Qt::DropActions actions, const std::function<QPixmap()> &otherwise = {});

// The table of results.
class Table : public QTableView {
public:
    using QTableView::QTableView;
    // How a cell looks while files are dragged over the list: what takes them like a selected one, the rest of its row lightly.
    enum class DropMark { None, Row, Target };
    DropMark dropMark(const QModelIndex &cell) const {
        if (!m_dropAt.isValid() || cell.row() != m_dropAt.row()) return DropMark::None;
        return m_dropRow || cell.column() == m_dropAt.column() ? DropMark::Target : DropMark::Row;
    }

protected:
    void currentChanged(const QModelIndex &current, const QModelIndex &previous) override {
        if (tellCurrent(this, current)) QAbstractItemView::currentChanged(current, previous);
        else QTableView::currentChanged(current, previous);
    }
    void selectionChanged(const QItemSelection &selected, const QItemSelection &deselected) override {
        if (tellSelected(this, selected, deselected)) QAbstractItemView::selectionChanged(selected, deselected);
        else QTableView::selectionChanged(selected, deselected);
    }
    void startDrag(Qt::DropActions actions) override;
    void mouseMoveEvent(QMouseEvent *event) override {
        if (!dragEnded(event)) QTableView::mouseMoveEvent(event);
    }
    void mousePressEvent(QMouseEvent *event) override {
        m_dragged = false;
        QTableView::mousePressEvent(event);
    }
    // Moving on with the button down after one is no drag either. (Qt makes a press of one that is none, above.)
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        m_dragged = true;
        QTableView::mouseDoubleClickEvent(event);
    }
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void dropOver(const QModelIndex &at, bool row = false);
    ResultModel::DropIn dropIn(const QDropEvent *event);
    // A drag that was called off with the button still down: moving on must not select the rows on the way.
    bool dragEnded(const QMouseEvent *event) {
        if (!(event->buttons() & Qt::LeftButton)) m_dragged = false;
        return m_dragged;
    }
    bool m_dragged = false;
    QPersistentModelIndex m_dropAt;  // the cell that would take the files that are dragged over it
    bool m_dropRow = false;          // or its whole row, a folder
    bool m_dropRight = false;        // dragged with the right button
};
}  // namespace ResultsAccessible
