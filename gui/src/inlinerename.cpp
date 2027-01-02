// Renaming a file in the list itself: with F2, or a click on the name of the one that is selected already.
#include "behavior.h"
#include "i18n.h"
#include "mainwindow.h"
#include "renamefield.h"
#include "spoken.h"

#include <QFileInfo>
#include <QHeaderView>
#include <QListView>
#include <QMessageBox>
#include <QMouseEvent>
#include <QScrollBar>
#include <QTableView>

// Where the icon or the text of a cell is drawn.
QRect MainWindow::contentsOf(const QAbstractItemView *view, const QModelIndex &index, bool icon) const {
    const auto *results = index.isValid() ? dynamic_cast<const Behavior::ResultDelegate *>(view->itemDelegateForIndex(index)) : nullptr;
    if (!results) return {};
    QStyleOptionViewItem option;
    option.initFrom(view->viewport());
    option.font = view->font();
    option.fontMetrics = QFontMetrics(option.font);
    option.widget = view;
    option.rect = view->visualRect(index);
    option.decorationSize = view->iconSize();
    if (!option.decorationSize.isValid()) {
        const int extent = view->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, view);
        option.decorationSize = QSize(extent, extent);
    }
    option.displayAlignment = Qt::AlignLeft | Qt::AlignVCenter;
    if (static_cast<const QAbstractItemView *>(m_view) != view) {
        option.decorationPosition = QStyleOptionViewItem::Top;
        option.displayAlignment = Qt::AlignCenter;
    }
    return results->contentRect(option, index, icon);
}

bool MainWindow::renameInPlace(const ev::Row &row, const QString &typed) {
    QAbstractItemView *view = activeView();
    const ev::Ranges chosen = selectedRanges();
    const int at = chosen.isEmpty() ? view->currentIndex().row() : static_cast<int>(chosen[0].first);
    const ev::Row *there = at >= 0 ? m_model->row(at) : nullptr;
    if (!there || there->path != row.path || !isVisible() || (view == m_view && m_view->isColumnHidden(ResultModel::Name))) return false;
    view->scrollTo(m_model->index(at, ResultModel::Name));
    dropRenameField();
    m_renameField = new RenameField(view->viewport());
    m_renameField->setObjectName(QStringLiteral("renameField"));
    m_renameRow = at;
    m_renamePath = row.path;
    setSpokenName(m_renameField, QStringLiteral("New name"));
    m_renameField->setFont(view->font());
    m_renameField->setPalette(QApplication::palette());
    const QString old = ev::decodePath(row.name());
    m_renameField->setText(old);
    const QString shown = m_renameField->text();
    if (!typed.isNull()) m_renameField->setText(typed);
    if (!placeRenameField()) {
        dropRenameField();
        return false;
    }
    // The name without its extension is what is selected, unless the extension should be too.
    const QString text = m_renameField->text();
    const int dot = static_cast<int>(text.lastIndexOf(QLatin1Char('.')));
    m_renameField->setSelection(0, !m_options.selectExtensionWhenRenaming && dot > 0 && !row.isDir() ? dot : static_cast<int>(text.size()));
    connect(m_renameField, &QLineEdit::textChanged, this, [this] { placeRenameField(); });
    m_renameField->ended = [this, row, old, shown](RenameField::End how) {
        const QPointer<RenameField> field = m_renameField;
        const QString name = field->text();
        const bool focused = field->hasFocus();
        const QString path = ev::decodePath(row.path);
        QString error;
        if (how == RenameField::End::Escape || name == shown || name == old || name.trimmed().isEmpty()) {
            dropRenameField();
        } else if (renameFile(path, name, &error)) {
            pushUndo(QStringLiteral("rename"), true, {{path, QFileInfo(path).absolutePath() + QLatin1Char('/') + name.trimmed()}});
            field->keepShown();
            // To the list it is another file, which is not selected.
            m_renamedTo = QFile::encodeName(QFileInfo(path).absolutePath() + QLatin1Char('/') + name.trimmed());
            m_renamedAt.start();
            QTimer::singleShot(2000, field, [this, field] { if (m_renameField == field) dropRenameField(); });
            // The index learns of it in a moment; the list is asked again meanwhile.
            QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
        } else {
            dropRenameField();
            // Not while the click that ended it is handled. After Enter what was typed can be put right.
            QTimer::singleShot(0, this, [this, row, name, error, how] {
                QMessageBox::warning(this, I18n::name("Rena&me"), error);
                if (how != RenameField::End::Left) renameInPlace(row, name);
            });
        }
        if (focused) activeView()->setFocus();
        if (!error.isEmpty() || (how != RenameField::End::Next && how != RenameField::End::Previous)) return;
        const int other = m_renameRow + (how == RenameField::End::Next ? 1 : -1);
        const ev::Row *then = other >= 0 && other < m_model->rowCount() ? m_model->loadedRow(other) : nullptr;
        if (!then) return;
        const ev::Row next = *then;
        selectOnly(other);
        renameInPlace(next);
    };
    m_renameField->show();
    m_renameField->setFocus();
    return true;
}

// The row a file is in, near the one where it was: further away it is not on the screen.
int MainWindow::rowNear(int was, const QByteArray &path) const {
    constexpr int Near = 300;
    for (int off = 0; off <= Near; ++off)
        for (const int row : {was - off, was + off})
            if (const ev::Row *r = row >= 0 && row < m_model->rowCount() ? m_model->loadedRow(row) : nullptr; r && r->path == path) return row;
    return -1;
}

// Puts the field over the name of its file, which can have gone to another row. False when that is not on the screen.
bool MainWindow::placeRenameField() {
    if (!m_renameField) return false;
    auto *view = qobject_cast<QAbstractItemView *>(m_renameField->parentWidget()->parentWidget());
    if (!view) return false;
    const int found = rowNear(m_renameRow, m_renamePath);
    if (found < 0) return false;
    m_renameRow = found;
    const QModelIndex index = m_model->index(found, ResultModel::Name);
    const QRect cell = view->visualRect(index), screen = view->viewport()->rect();
    if (!cell.intersects(screen)) return false;
    const QRect text = contentsOf(view, index, false);
    const int height = qMin(cell.height(), m_renameField->fontMetrics().height() + 6);
    const int wide = m_renameField->fontMetrics().horizontalAdvance(m_renameField->text()) + 24;
    QRect place;
    if (view == m_view) {
        // As wide as the name, over the next column where it needs to be.
        constexpr int Least = 60;
        // From the edge of the field to its text, as from the edge of the cell's text to what is drawn there.
        const int Before = 5 - (view->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, view) + 1);
        const bool mirrored = view->isRightToLeft();
        const int room = mirrored ? text.right() + Before : screen.right() - text.left() + Before;
        const int width = qBound(Least, wide, qMax(Least, room));
        place = QRect(mirrored ? text.right() + Before - width : text.left() - Before, cell.center().y() - height / 2, width, height);
    } else {
        place = QRect(cell.left() + 2, qMin(text.center().y() - height / 2, cell.bottom() - height), cell.width() - 4, height);
    }
    m_renameField->setGeometry(place);
    return true;
}

// The list was read again or scrolled.
void MainWindow::followRenameField(bool scrolled) {
    constexpr int Awaited = 5000;
    if (!m_renamedTo.isEmpty() && m_renamedAt.elapsed() > Awaited) m_renamedTo.clear();
    if (!m_renamedTo.isEmpty())
        if (const int row = rowNear(m_renameRow, m_renamedTo); row >= 0) {
            m_renamedTo.clear();
            if (!hasSelection()) selectOnly(row);
        }
    if (!m_renameField) return;
    const bool there = placeRenameField();
    if (!m_renameField->ended) {
        // Renamed: the list has the new name.
        const ev::Row *row = there ? nullptr : m_model->loadedRow(qBound(0, m_renameRow, qMax(0, m_model->rowCount() - 1)));
        if (row || m_model->rowCount() == 0 || (scrolled && !there)) dropRenameField();
        return;
    }
    // What is typed stays while the list changes below it; scrolled by the user it ends, as in Everything.
    if (scrolled) return endRename(true);
    // The list moved it off the screen: it comes back.
    if (const int row = there ? -1 : rowNear(m_renameRow, m_renamePath); row >= 0) {
        activeView()->scrollTo(m_model->index(row, ResultModel::Name));
        placeRenameField();
    }
}

void MainWindow::endRename(bool keep) {
    if (!m_renameField || !m_renameField->ended) return;
    std::exchange(m_renameField->ended, nullptr)(keep ? RenameField::End::Left : RenameField::End::Escape);
}

// (Not deleted at once: it can be the one a key is handled by.)
void MainWindow::dropRenameField() {
    if (!m_renameField) return;
    RenameField *field = std::exchange(m_renameField, nullptr);
    field->ended = nullptr;
    field->setObjectName(QString());
    field->hide();
    field->deleteLater();
}

// A click on the name of the one file that is selected renames it, unless it was the first of a double click or began a drag.
void MainWindow::renameByClick(const QEvent *event, const QWidget *viewport) {
    QAbstractItemView *view = activeView();
    const auto *mouse = static_cast<const QMouseEvent *>(event);
    const auto chosen = [this] {
        const ev::Ranges ranges = selectedRanges();
        return ranges.size() == 1 && ranges[0].first == ranges[0].second ? static_cast<int>(ranges[0].first) : -1;
    };
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        m_renameTimer.stop();
        m_renameClick.clear();
        const QPoint at = mouse->position().toPoint();
        const QModelIndex index = view->indexAt(at);
        // The click that brought the window to the front or the keyboard to the list is for that.
        constexpr int JustCame = 150;
        const bool here = view->hasFocus() && isActiveWindow() && (!m_listFocused.isValid() || m_listFocused.elapsed() > JustCame);
        if (!here || mouse->button() != Qt::LeftButton || mouse->modifiers() != Qt::NoModifier || index.column() != ResultModel::Name || index.row() != chosen() ||
            m_model->isRemote() || Behavior::singleClickEnabled(view))
            return;
        if (!contentsOf(view, index, false).adjusted(-4, -4, 4, 4).contains(at)) return;
        if (const ev::Row *row = m_model->loadedRow(index.row())) m_renameClick = row->path;
        m_renameFrom = at;
        return;
    }
    case QEvent::MouseMove:
        if (!m_renameClick.isEmpty() && (mouse->position().toPoint() - m_renameFrom).manhattanLength() >= QApplication::startDragDistance()) m_renameClick.clear();
        return;
    case QEvent::MouseButtonRelease:
        if (!m_renameClick.isEmpty() && viewport->rect().contains(mouse->position().toPoint())) m_renameTimer.start(QApplication::doubleClickInterval());
        return;
    default:  // a double click, or a key
        m_renameTimer.stop();
        m_renameClick.clear();
    }
}

void MainWindow::setupRenaming() {
    m_renameTimer.setSingleShot(true);
    connect(&m_renameTimer, &QTimer::timeout, this, [this] {
        const QByteArray path = std::exchange(m_renameClick, {});
        const ev::Ranges chosen = selectedRanges();
        if (path.isEmpty() || !activeView()->hasFocus() || QApplication::activePopupWidget() || QApplication::activeModalWidget()) return;
        if (chosen.size() != 1 || chosen[0].first != chosen[0].second) return;
        const ev::Row *row = m_model->loadedRow(static_cast<int>(chosen[0].first));
        if (row && row->path == path) renameInPlace(ev::Row(*row));
    });
    // Once the list and the views are done with a change, not in the middle of it.
    m_renameFollow.setSingleShot(true);
    m_renameFollow.setInterval(0);
    connect(&m_renameFollow, &QTimer::timeout, this, [this] { followRenameField(std::exchange(m_scrolledByHand, false)); });
    const auto follow = [this] { if (m_renameField || !m_renamedTo.isEmpty()) m_renameFollow.start(); };
    connect(m_model, &QAbstractItemModel::modelReset, this, follow);
    connect(m_model, &QAbstractItemModel::dataChanged, this, follow);
    connect(m_view->horizontalHeader(), &QHeaderView::sectionResized, this, follow);
    for (const QAbstractItemView *view : {static_cast<QAbstractItemView *>(m_view), static_cast<QAbstractItemView *>(m_grid)})
        for (const QScrollBar *bar : {view->horizontalScrollBar(), view->verticalScrollBar()}) {
            connect(bar, &QScrollBar::valueChanged, this, follow);
            // The wheel or the mouse on the bar, not a list that moves by itself; only when there is somewhere to go.
            connect(bar, &QScrollBar::actionTriggered, this, [this, bar, follow] {
                if (bar->sliderPosition() == bar->value() || !m_renameField) return;
                m_scrolledByHand = true;
                follow();
            });
        }
}
