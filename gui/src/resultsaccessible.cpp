#include "resultsaccessible.h"
#include "files.h"
#include "resultmodel.h"
#include "windowsclipboard.h"

#include <QDragLeaveEvent>
#include <QPainter>
#include <QAbstractItemView>
#include <QAccessible>
#include <QAccessibleWidget>
#include <QDrag>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QDropEvent>
#include <QMimeData>
#include <QPointer>
#include <QUrl>
#include <QTableView>
#include <QWindow>

#include <deque>
#include <memory>
#include <limits>

namespace ResultsAccessible {
namespace {

constexpr char Mark[] = "resultsAccessible";
// The most cells kept at a time: a program that walks the whole list would have one made of every file.
constexpr size_t MostKept = 20000;
// The most cells named as selected at once.
constexpr int MostSelected = 1000;
bool g_installed = false;

class List;

// A cell, or the heading of a column (row -1). It is known by its place: what stands there may change.
class Cell : public QAccessibleInterface, public QAccessibleTableCellInterface, public QAccessibleActionInterface {
public:
    Cell(List *list, QAbstractItemView *view, int row, int column) : m_list(list), m_view(view), m_row(row), m_column(column) {}
    int row() const { return m_row; }
    int column() const { return m_column; }

    bool isValid() const override {
        const QAbstractItemModel *model = m_view ? m_view->model() : nullptr;
        return model && m_row < model->rowCount() && m_column < model->columnCount();
    }
    QObject *object() const override { return nullptr; }
    QWindow *window() const override { return m_view ? m_view->window()->windowHandle() : nullptr; }
    QAccessibleInterface *childAt(int, int) const override { return nullptr; }
    QAccessibleInterface *parent() const override;
    QAccessibleInterface *child(int) const override { return nullptr; }
    int childCount() const override { return 0; }
    int indexOfChild(const QAccessibleInterface *) const override { return -1; }
    void setText(QAccessible::Text, const QString &) override {}

    QString text(QAccessible::Text what) const override {
        if (!isValid()) return {};
        const auto data = [this](int role) { return m_row < 0 ? m_view->model()->headerData(m_column, Qt::Horizontal, role) : index().data(role); };
        if (what == QAccessible::Name) {
            const QString name = data(Qt::AccessibleTextRole).toString();
            return name.isEmpty() ? data(Qt::DisplayRole).toString() : name;
        }
        if (what == QAccessible::Description) return data(Qt::AccessibleDescriptionRole).toString();
        return {};
    }
    QRect rect() const override {
        if (!isValid()) return {};
        if (m_row < 0) {
            const auto *table = qobject_cast<QTableView *>(m_view);
            if (!table) return {};
            const QHeaderView *header = table->horizontalHeader();
            return {header->viewport()->mapToGlobal(QPoint(header->sectionViewportPosition(m_column), 0)), QSize(header->sectionSize(m_column), header->height())};
        }
        const QRect at = m_view->visualRect(index());
        return at.isNull() ? QRect() : QRect(m_view->viewport()->mapToGlobal(at.topLeft()), at.size());
    }
    QAccessible::Role role() const override {
        if (m_row < 0) return QAccessible::ColumnHeader;
        return qobject_cast<QTableView *>(m_view) ? QAccessible::Cell : QAccessible::ListItem;
    }
    QAccessible::State state() const override {
        QAccessible::State state;
        if (!isValid()) {
            state.invalid = true;
            return state;
        }
        const QWidget *on = m_view->viewport();
        // "Invisible" would have Qt go on to the next one, to the end of the list if need be.
        state.offscreen = m_row >= 0 && !m_view->visualRect(index()).intersects(on->rect());
        if (m_row < 0) return state;
        state.selectable = state.focusable = state.multiSelectable = state.extSelectable = true;
        state.selected = isSelected();
        state.focused = m_view->hasFocus() && m_view->currentIndex().row() == m_row && (role() == QAccessible::ListItem || m_view->currentIndex().column() == m_column);
        return state;
    }
    void *interface_cast(QAccessible::InterfaceType type) override {
        if (type == QAccessible::TableCellInterface && role() != QAccessible::ListItem) return static_cast<QAccessibleTableCellInterface *>(this);
        if (type == QAccessible::ActionInterface && m_row >= 0) return static_cast<QAccessibleActionInterface *>(this);
        return nullptr;
    }

    bool isSelected() const override { return isValid() && m_row >= 0 && m_view->selectionModel() && m_view->selectionModel()->isSelected(index()); }
    QList<QAccessibleInterface *> columnHeaderCells() const override;
    QList<QAccessibleInterface *> rowHeaderCells() const override { return {}; }
    int columnIndex() const override { return m_column; }
    int rowIndex() const override { return qMax(0, m_row); }
    int columnExtent() const override { return 1; }
    int rowExtent() const override { return 1; }
    QAccessibleInterface *table() const override { return parent(); }

    QStringList actionNames() const override { return {QStringLiteral("selectAction")}; }
    QStringList keyBindingsForAction(const QString &) const override { return {}; }
    void doAction(const QString &name) override {
        if (name == QLatin1String("selectAction")) select(!isSelected());
    }
    bool select(bool on) {
        if (!isValid() || m_row < 0 || !m_view->selectionModel()) return false;
        m_view->selectionModel()->select(index(), (on ? QItemSelectionModel::Select : QItemSelectionModel::Deselect) | QItemSelectionModel::Rows);
        return isSelected() == on;
    }

private:
    QModelIndex index() const { return m_view->model()->index(m_row, m_column); }

    List *m_list;
    QPointer<QAbstractItemView> m_view;
    int m_row, m_column;
};

class List : public QAccessibleWidget, public QAccessibleTableInterface, public QAccessibleSelectionInterface {
public:
    explicit List(QAbstractItemView *view) : QAccessibleWidget(view, qobject_cast<QTableView *>(view) ? QAccessible::Table : QAccessible::List), m_view(view), m_table(qobject_cast<QTableView *>(view)) {}
    ~List() override { forget(); }

    void *interface_cast(QAccessible::InterfaceType type) override {
        if (type == QAccessible::TableInterface) return static_cast<QAccessibleTableInterface *>(this);
        if (type == QAccessible::SelectionInterface) return static_cast<QAccessibleSelectionInterface *>(this);
        return QAccessibleWidget::interface_cast(type);
    }

    // The children: the headings that are shown, then the cells of the rows on the screen, row after row.
    int childCount() const override {
        const auto [first, last] = rowsOnScreen();
        return static_cast<int>((last - first + 1 + (m_table ? 1 : 0)) * shownColumns().size());
    }
    QAccessibleInterface *child(int at) const override {
        const QList<int> columns = shownColumns();
        if (at < 0 || columns.isEmpty()) return nullptr;
        const auto [first, last] = rowsOnScreen();
        const int row = first + static_cast<int>(at / columns.size()) - (m_table ? 1 : 0);
        if (row > last) return nullptr;
        return cell(row < first ? -1 : row, columns[at % columns.size()]);
    }
    int indexOfChild(const QAccessibleInterface *child) const override {
        const auto *one = dynamic_cast<const Cell *>(child);
        if (!one) return -1;
        const QList<int> columns = shownColumns();
        const int column = static_cast<int>(columns.indexOf(one->column()));
        if (column < 0) return -1;
        if (one->row() < 0) return column;
        const auto [first, last] = rowsOnScreen();
        if (one->row() < first || one->row() > last) return -1;
        return static_cast<int>((one->row() - first + (m_table ? 1 : 0)) * columns.size()) + column;
    }
    QAccessibleInterface *childAt(int x, int y) const override {
        const QPoint global(x, y);
        if (m_table && m_table->horizontalHeader()->isVisible()) {
            const QWidget *header = m_table->horizontalHeader()->viewport();
            const QPoint in = header->mapFromGlobal(global);
            if (header->rect().contains(in)) return cell(-1, m_table->horizontalHeader()->logicalIndexAt(in));
        }
        const QPoint in = m_view->viewport()->mapFromGlobal(global);
        const QModelIndex at = m_view->viewport()->rect().contains(in) ? m_view->indexAt(in) : QModelIndex();
        return at.isValid() ? cell(at.row(), m_table ? at.column() : 0) : nullptr;
    }
    QAccessibleInterface *focusChild() const override {
        const QModelIndex at = m_view->currentIndex();
        return m_view->hasFocus() && at.isValid() ? cell(at.row(), m_table ? at.column() : 0) : nullptr;
    }

    QAccessibleInterface *caption() const override { return nullptr; }
    QAccessibleInterface *summary() const override { return nullptr; }
    QAccessibleInterface *cellAt(int row, int column) const override { return row < 0 ? nullptr : cell(row, column); }
    QString columnDescription(int column) const override { return m_view->model() ? m_view->model()->headerData(column, Qt::Horizontal).toString() : QString(); }
    QString rowDescription(int) const override { return {}; }
    int columnCount() const override { return m_table && m_view->model() ? m_view->model()->columnCount() : 1; }
    int rowCount() const override { return m_view->model() ? m_view->model()->rowCount() : 0; }

    int selectedRowCount() const override {
        qint64 rows = 0;
        for (const QItemSelectionRange &range : ranges()) rows += range.height();
        return static_cast<int>(qMin<qint64>(rows, std::numeric_limits<int>::max()));
    }
    QList<int> selectedRows() const override {
        QList<int> rows;
        for (const QItemSelectionRange &range : ranges())
            for (int row = range.top(); row <= range.bottom() && rows.size() < MostSelected; ++row) rows << row;
        return rows;
    }
    int selectedCellCount() const override {
        return static_cast<int>(qMin<qint64>(qint64(selectedRowCount()) * shownColumns().size(), std::numeric_limits<int>::max()));
    }
    QList<QAccessibleInterface *> selectedCells() const override {
        QList<QAccessibleInterface *> cells;
        const QList<int> columns = shownColumns();
        for (int row : selectedRows())
            for (int column : columns)
                if (cells.size() < MostSelected) cells << cell(row, column);
        return cells;
    }
    int selectedColumnCount() const override { return 0; }
    QList<int> selectedColumns() const override { return {}; }
    bool isColumnSelected(int) const override { return false; }
    bool isRowSelected(int row) const override { return m_view->selectionModel() && m_view->selectionModel()->isSelected(m_view->model()->index(row, 0)); }
    bool selectRow(int row) override { return choose(row, true); }
    bool unselectRow(int row) override { return choose(row, false); }
    bool selectColumn(int) override { return false; }
    bool unselectColumn(int) override { return false; }
    void modelChange(QAccessibleTableModelChangeEvent *event) override {
        if (event->modelChangeType() != QAccessibleTableModelChangeEvent::DataChanged) forget();
    }

    int selectedItemCount() const override { return selectedCellCount(); }
    QList<QAccessibleInterface *> selectedItems() const override { return selectedCells(); }
    bool isSelected(QAccessibleInterface *child) const override {
        const auto *one = dynamic_cast<const Cell *>(child);
        return one && one->isSelected();
    }
    bool select(QAccessibleInterface *child) override {
        auto *one = dynamic_cast<Cell *>(child);
        return one && one->select(true);
    }
    bool unselect(QAccessibleInterface *child) override {
        auto *one = dynamic_cast<Cell *>(child);
        return one && one->select(false);
    }
    bool selectAll() override {
        m_view->selectAll();
        return true;
    }
    bool clear() override {
        m_view->clearSelection();
        return true;
    }

    // The cell there, made when it is first asked for; null where no column is shown.
    QAccessibleInterface *cell(int row, int column) const {
        if (row < -1 || row >= rowCount() || column < 0 || column >= columnCount()) return nullptr;
        if (m_table && m_table->isColumnHidden(column)) return nullptr;
        const qint64 key = (qint64(row) + 1) * width() + column;
        if (const auto known = m_cells.constFind(key); known != m_cells.cend()) return QAccessible::accessibleInterface(*known);
        while (m_order.size() >= MostKept) {
            QAccessible::deleteAccessibleInterface(m_cells.take(m_order.front()));
            m_order.pop_front();
        }
        auto *made = new Cell(const_cast<List *>(this), m_view, row, column);
        m_cells.insert(key, QAccessible::registerAccessibleInterface(made));
        m_order.push_back(key);
        return made;
    }

    QModelIndex inShownColumn(const QModelIndex &at) const {
        if (!at.isValid() || !m_table || !m_table->isColumnHidden(at.column())) return at;
        const QList<int> columns = shownColumns();
        return columns.isEmpty() ? QModelIndex() : at.siblingAtColumn(columns.first());
    }

private:
    // The first and the last row of which something shows; the last is before the first when there is none.
    std::pair<int, int> rowsOnScreen() const {
        const int rows = rowCount(), height = m_view->viewport()->height();
        if (rows == 0 || height <= 0 || m_view->isHidden()) return {0, -1};
        if (m_table) {
            const int first = m_table->rowAt(0), last = m_table->rowAt(height - 1);
            return first < 0 ? std::pair(0, -1) : std::pair(first, last < 0 ? rows - 1 : last);
        }
        // Pictures stand in rows from the top down, so both ends are found by halving.
        const auto before = [&](auto &&is) {
            int from = 0, to = rows;
            while (from < to) {
                const int middle = from + (to - from) / 2;
                if (is(m_view->visualRect(m_view->model()->index(middle, 0)))) from = middle + 1;
                else to = middle;
            }
            return from;
        };
        const int first = before([](const QRect &at) { return at.bottom() < 0; });
        return {first, before([&](const QRect &at) { return at.top() < height; }) - 1};
    }
    int width() const { return m_table ? columnCount() + 1 : 1; }
    QItemSelection ranges() const { return m_view->selectionModel() ? m_view->selectionModel()->selection() : QItemSelection(); }
    QList<int> shownColumns() const {
        QList<int> columns;
        for (int column = 0; column < columnCount(); ++column)
            if (!m_table || !m_table->isColumnHidden(column)) columns << column;
        return columns;
    }
    bool choose(int row, bool on) {
        if (!m_view->selectionModel() || row < 0 || row >= rowCount()) return false;
        m_view->selectionModel()->select(m_view->model()->index(row, 0), (on ? QItemSelectionModel::Select : QItemSelectionModel::Deselect) | QItemSelectionModel::Rows);
        return true;
    }
    void forget() {
        for (QAccessible::Id id : std::as_const(m_cells)) QAccessible::deleteAccessibleInterface(id);
        m_cells.clear();
        m_order.clear();
    }

    QAbstractItemView *m_view;
    QTableView *m_table;
    mutable QHash<qint64, QAccessible::Id> m_cells;
    mutable std::deque<qint64> m_order;  // the oldest first
};

QAccessibleInterface *Cell::parent() const { return m_view ? m_list : nullptr; }

QList<QAccessibleInterface *> Cell::columnHeaderCells() const {
    QAccessibleInterface *heading = isValid() && m_row >= 0 ? m_list->cell(-1, m_column) : nullptr;
    return heading ? QList<QAccessibleInterface *>{heading} : QList<QAccessibleInterface *>();
}

QAccessibleInterface *make(const QString &, QObject *object) {
    auto *view = qobject_cast<QAbstractItemView *>(object);
    return view && view->property(Mark).toBool() ? new List(view) : nullptr;
}

}  // namespace

void install() {
    // Only tried on Windows so far.
#ifdef Q_OS_WIN
    QAccessible::installFactory(make);
    g_installed = true;
#else
    Q_UNUSED(make)
#endif
}

void describe(QAbstractItemView *view) { view->setProperty(Mark, true); }

namespace {
void tell(QAbstractItemView *view, QAccessible::Event what, const QModelIndex &at) {
    if (!at.isValid()) return;
    const auto *list = dynamic_cast<const List *>(QAccessible::queryAccessibleInterface(view));
    const QModelIndex shown = list ? list->inShownColumn(at) : QModelIndex();
    if (!shown.isValid()) return;
    if (QAccessibleInterface *cell = list->cellAt(shown.row(), shown.column())) {
        QAccessibleEvent event(cell, what);
        QAccessible::updateAccessibility(&event);
    }
}
QModelIndex firstOf(const QItemSelection &selection) { return selection.isEmpty() ? QModelIndex() : QModelIndex(selection.first().topLeft()); }
}  // namespace

bool tellCurrent(QAbstractItemView *view, const QModelIndex &current) {
    if (!g_installed || !view->property(Mark).toBool()) return false;
    if (QAccessible::isActive() && view->hasFocus()) tell(view, QAccessible::Focus, current);
    return true;
}

bool tellSelected(QAbstractItemView *view, const QItemSelection &selected, const QItemSelection &deselected) {
    if (!g_installed || !view->property(Mark).toBool()) return false;
    // (The table and the grid share a selection: the one on the screen speaks.)
    if (QAccessible::isActive() && !view->isHidden()) {
        tell(view, QAccessible::SelectionAdd, firstOf(selected));
        tell(view, QAccessible::SelectionRemove, firstOf(deselected));
    }
    return true;
}

bool dragByPicture(QAbstractItemView *view, Qt::DropActions actions, const std::function<QPixmap()> &otherwise) {
    auto *results = qobject_cast<ResultModel *>(view->model());
    const QModelIndexList rows = view->selectionModel() ? view->selectionModel()->selectedRows() : QModelIndexList();
    if (!results || rows.isEmpty()) return false;
    // First: the list may change while the picture is read.
    std::unique_ptr<QMimeData> mime(results->mimeData(rows));
    if (!mime) return false;
#ifdef Q_OS_WIN
    // Files and nothing else beside them (a drag from the Path column says more, or is text).
    if (mime->hasUrls() && mime->formats().size() == 1) {
        QStringList paths;
        for (const QUrl &url : mime->urls())
            if (url.isLocalFile()) paths << Files::fromUrl(url);
        if (paths.size() == mime->urls().size() && WindowsClipboard::dragFiles(view->window()->winId(), paths, actions)) return true;
    }
#endif
    const QPixmap drawn = otherwise ? otherwise() : QPixmap();
    const QPointer<QAbstractItemView> alive(view);
    QPixmap picture = results->dragPicture(view->currentIndex().row(), static_cast<int>(rows.size()));
    if (!alive) return true;
    if (picture.isNull()) picture = drawn;
    if (picture.isNull()) return false;
    auto *drag = new QDrag(view);
    drag->setMimeData(mime.release());
    drag->setPixmap(picture);
    const QSizeF size = picture.deviceIndependentSize();
    drag->setHotSpot(QPoint(qRound(size.width() / 2), qRound(size.height() * 0.8)));
    drag->exec(actions, actions & Qt::CopyAction ? Qt::CopyAction : Qt::IgnoreAction);
    return true;
}

// A file with a thumbnail is dragged by it, as from the thumbnail view; anything else as Qt does it, by its row.
void Table::startDrag(Qt::DropActions actions) {
    const QPointer<Table> alive(this);
    if (!dragByPicture(this, actions)) QTableView::startDrag(actions);
    if (alive) m_dragged = true;
}

void Table::dropOver(const QModelIndex &at) {
    if (m_dropAt == at) return;
    m_dropAt = at;
    viewport()->update();
}

// As in Everything: files are easily dropped on a list by mistake, so a key has to say what is meant (or a menu asks).
static bool dropAsked(const QDropEvent *event) {
    return event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier) || event->buttons() & Qt::RightButton;
}

void Table::dragMoveEvent(QDragMoveEvent *event) {
    auto *results = qobject_cast<ResultModel *>(model());
    if (results) results->dropInList(true);
    setDropIndicatorShown(true);  // Qt goes by it to see what is under the files
    QTableView::dragMoveEvent(event);
    if (!dropAsked(event)) event->ignore();
    const QModelIndex at = indexAt(event->position().toPoint());
    if (results) results->sayDropAction(event, at, this);
    dropOver(event->isAccepted() ? at : QModelIndex());
    setDropIndicatorShown(false);  // the row is marked instead of Qt's frame around the cell
}

void Table::dragLeaveEvent(QDragLeaveEvent *event) {
    ResultModel::leaveDrop();
    dropOver({});
    QTableView::dragLeaveEvent(event);
}

void Table::dropEvent(QDropEvent *event) {
    dropOver({});
    auto *results = qobject_cast<ResultModel *>(model());
    if (results) results->dropInList(true);
    if (results && results->dropNatively(event, indexAt(event->position().toPoint()), this)) {
        QDragLeaveEvent ended;
        QTableView::dragLeaveEvent(&ended);
        return;
    }
    QTableView::dropEvent(event);
    ResultModel::answerDrop(event);
}

// The whole row is marked, and the cell that takes the files a little more.
void Table::paintEvent(QPaintEvent *event) {
    QTableView::paintEvent(event);
    if (!m_dropAt.isValid()) return;
    const QRect cell = visualRect(m_dropAt);
    QColor color = palette().color(QPalette::Active, QPalette::Highlight);
    QPainter painter(viewport());
    color.setAlphaF(0.35f);
    painter.fillRect(QRect(0, cell.top(), viewport()->width(), cell.height()), color);
    color.setAlphaF(0.3f);
    painter.fillRect(cell, color);
}

}  // namespace ResultsAccessible
