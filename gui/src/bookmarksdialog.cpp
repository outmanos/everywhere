#include "i18n.h"
#include "bookmarksdialog.h"
#include "tooltips.h"
#include "importer.h"
#include "resultmodel.h"
#include "spoken.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QMessageBox>
#include <QMenu>
#include <QClipboard>
#include <QMimeData>
#include <QApplication>
#include <QTimer>
#include <QShortcut>
#include <algorithm>
#include <QSet>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QTreeWidget>
#include <QHeaderView>
#include <QSignalBlocker>
#include <QPushButton>
#include <QSaveFile>
#include <QUrl>
#include <QVBoxLayout>

// Keep the existing ordered-record operations while displaying native Name/Search/Macro columns.
using BookmarkItem = QTreeWidgetItem;
static QString bookmarkPath(const BookmarkItem *item) {
    const QString folder = item->data(0, Qt::UserRole + 2).toString();
    return folder.isEmpty() ? item->text(0) : folder + QLatin1Char('/') + item->text(0);
}
static void setBookmarkPath(BookmarkItem *item, const QString &path) {
    QString folder, name; splitBookmarkPath(path, &folder, &name);
    item->setData(0, Qt::UserRole + 2, folder); item->setText(0, name);
}
class BookmarkTable final : public QTreeWidget {
public:
    int count() const { return topLevelItemCount(); }
    int currentRow() const { return indexOfTopLevelItem(currentItem()); }
    BookmarkItem *currentItem() const { return static_cast<BookmarkItem *>(QTreeWidget::currentItem()); }
    BookmarkItem *item(int row) const { return static_cast<BookmarkItem *>(topLevelItem(row)); }
    BookmarkItem *takeItem(int row) { return static_cast<BookmarkItem *>(takeTopLevelItem(row)); }
    void insertItem(int row, BookmarkItem *item) { insertTopLevelItem(row, item); }
    void addItem(BookmarkItem *item) { addTopLevelItem(item); }
    void setCurrentRow(int row) { setCurrentItem(item(row)); }
    void editItem(BookmarkItem *item) { QTreeWidget::editItem(item, 0); }
};
QTreeWidget *BookmarksDialog::table() const { return m_list; }

BookmarksDialog::BookmarksDialog(const QList<Bookmark> &bookmarks, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Organize Bookmarks"));
    resize(900, 480);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("bookmarkSearch"));
    addClearButton(m_search);
    auto *searchLabel = new QLabel(I18n::text("&Search:"));
    searchLabel->setBuddy(m_search);
    m_list = new BookmarkTable;
    setSpokenName(m_list, QStringLiteral("Bookmarks"));
    m_list->setObjectName(QStringLiteral("bookmarkTable"));
    m_list->setRootIsDecorated(false); m_list->setItemsExpandable(false);
    m_list->setHeaderLabels({I18n::text("Name"), I18n::text("Search"), I18n::text("Macro"), I18n::text("Key")});
    m_list->setColumnWidth(0, 220); m_list->setColumnWidth(1, 250);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_folders = new QTreeWidget;
    setSpokenName(m_folders, QStringLiteral("Folders"));
    m_folders->setObjectName(QStringLiteral("bookmarkFolders")); m_folders->setHeaderHidden(true); m_folders->setMinimumWidth(150);
    connect(m_folders, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) { m_folder = item ? item->data(0, Qt::UserRole).toString() : QString(); filterBookmarks(false); });
    m_folders->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_folders, &QWidget::customContextMenuRequested, this, [this](const QPoint &point) {
        if (auto *item = m_folders->itemAt(point)) m_folders->setCurrentItem(item);
        folderMenuAt(m_folders->viewport()->mapToGlobal(point));
    });
    connect(m_folders, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
        if (column || !item || item == m_folders->topLevelItem(0)) return;
        const QString old = item->data(0, Qt::UserRole).toString();
        const QString name = item->text(0).trimmed();
        const int slash = old.lastIndexOf(QLatin1Char('/'));
        const QString renamed = (slash < 0 ? QString() : old.left(slash + 1)) + name;
        if (name.isEmpty() || name.contains(QLatin1Char('/'))) { const QSignalBlocker guard(m_folders); item->setText(0, old.section(QLatin1Char('/'), -1)); return; }
        if (old != renamed) QTimer::singleShot(0, this, [this, old, renamed] { renameFolder(old, renamed); });
    });
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint &point) {
        auto *item = point.x() < 0 || point.y() < 0 ? m_list->currentItem() : m_list->itemAt(point);
        if (!item && (point.x() < 0 || point.y() < 0)) { const auto rows = selectedRecordRows(); if (!rows.isEmpty()) item = m_list->item(rows.first()); }
        const bool blank = !item;
        if (blank) { m_list->clearSelection(); m_list->setCurrentItem(nullptr); }
        else if (!item->isSelected()) m_list->setCurrentItem(item);
        const QPoint at = point.x() < 0 || point.y() < 0 ? (item ? m_list->visualItemRect(item).center() : QPoint(5, 5)) : point;
        listMenuAt(m_list->viewport()->mapToGlobal(at), blank);
    });
    for (QTreeWidget *view : {static_cast<QTreeWidget *>(m_list), m_folders}) for (const auto &key : {QKeySequence::Copy, QKeySequence::Cut, QKeySequence::Paste}) {
        auto *shortcut = new QShortcut(QKeySequence(key), view); shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, key, view] {
            const bool tree = view == m_folders;
            if (key == QKeySequence::Paste) { pasteCurrent(tree); }
            else if (tree) { if (key != QKeySequence::Cut || !m_folder.isEmpty()) copyFolder(key == QKeySequence::Cut); }
            else copyCurrent(key == QKeySequence::Cut);
        });
    }
    for (QTreeWidget *view : {static_cast<QTreeWidget *>(m_list), m_folders}) {
        auto *remove = new QShortcut(QKeySequence::Delete, view); remove->setContext(Qt::WidgetShortcut);
        connect(remove, &QShortcut::activated, this, [this, view] { QTimer::singleShot(0, this, [this, view] { if (view == m_folders) deleteFolder(m_folder); else removeCurrent(); }); });
        auto *rename = new QShortcut(QKeySequence(Qt::Key_F2), view); rename->setContext(Qt::WidgetShortcut);
        connect(rename, &QShortcut::activated, this, [this, view] { if (view == m_folders) startFolderRename(); else m_rename->click(); });
    }
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (const Bookmark &bookmark : bookmarks) appendBookmark(bookmark);
    auto move = [this](int delta) { moveSelected(delta); };
    auto *import = new QPushButton(I18n::text("&Import..."));
    auto *exportButton = new QPushButton(I18n::text("E&xport..."));
    auto *add = m_new = new QPushButton(I18n::text("&New..."));
    auto *up = m_up = new QPushButton(I18n::text("Mo&ve Up"));
    auto *down = m_down = new QPushButton(I18n::text("&Move Down"));
    auto *edit = m_edit = new QPushButton(I18n::text("&Edit..."));
    m_edit->setDefault(true);  // Enter edits what is selected, as in Everything; OK closes the window
    auto *rename = m_rename = new QPushButton(I18n::text("&Rename"));
    auto *remove = m_remove = new QPushButton(I18n::text("&Delete"));
    Tooltips::set(import, QStringLiteral("Merge bookmarks from a CSV file, keeping existing folder/name pairs. Changes remain staged until OK."), QStringLiteral("bookmarksdialog/import"), 1036);
    Tooltips::set(exportButton, QStringLiteral("Save the bookmarks in this list to a CSV file that Everything can import."), QStringLiteral("bookmarksdialog/export"), 1037);
    Tooltips::set(add, QStringLiteral("Create a bookmark. Changes stay in this organizer until OK is chosen."), QStringLiteral("bookmarksdialog/new"), 1031);
    Tooltips::set(rename, QStringLiteral("Edit the selected bookmark name in place. Use Folder/Name to place it in a folder."), QStringLiteral("bookmarksdialog/rename"));
    Tooltips::set(up, QStringLiteral("Move the selected bookmark one position earlier."), QStringLiteral("bookmarksdialog/up"), 1034);
    Tooltips::set(down, QStringLiteral("Move the selected bookmark one position later."), QStringLiteral("bookmarksdialog/down"), 1035);
    Tooltips::set(edit, QStringLiteral("Edit the selected bookmark."), QStringLiteral("bookmarksdialog/edit"), 1032);
    Tooltips::set(remove, QStringLiteral("Delete the selected bookmark from this list."), QStringLiteral("bookmarksdialog/delete"), 1033);
    connect(import, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import Bookmarks"), QString(), QStringLiteral("CSV (*.csv);;All files (*)"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) { QMessageBox::warning(this, windowTitle(), file.errorString()); return; }
        const QByteArray bytes = file.read(Importer::BookmarkCsvMaxBytes + 1);
        if (file.error() != QFileDevice::NoError) { QMessageBox::warning(this, windowTitle(), file.errorString()); return; }
        QString error; QStringList notes;
        importCsv(bytes, &error, &notes);
        if (!error.isEmpty()) QMessageBox::warning(this, windowTitle(), error);
        else if (!notes.isEmpty()) QMessageBox::information(this, windowTitle(), notes.join(QLatin1Char('\n')));
    });
    connect(exportButton, &QPushButton::clicked, this, [this] {
        QString error;
        const QByteArray csv = exportCsv(&error);
        if (!error.isEmpty()) { QMessageBox::warning(this, windowTitle(), error); return; }
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Bookmarks"), QStringLiteral("Bookmarks.csv"), QStringLiteral("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(csv) != csv.size() || !out.commit())
            QMessageBox::warning(this, windowTitle(), out.errorString());
    });
    connect(add, &QPushButton::clicked, this, &BookmarksDialog::newBookmark);
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this] { updateActions(); });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] { updateActions(); });
    connect(m_list->model(), &QAbstractItemModel::rowsMoved, this, [this] { updateActions(); });
    connect(m_search, &QLineEdit::textChanged, this, [this] { filterBookmarks(); });
    connect(m_list->model(), &QAbstractItemModel::dataChanged, this, [this] { syncNames(); filterBookmarks(); });
    connect(m_list->model(), &QAbstractItemModel::rowsInserted, this, [this] { filterBookmarks(); });
    connect(m_list->model(), &QAbstractItemModel::rowsRemoved, this, [this] { filterBookmarks(); });
    connect(up, &QPushButton::clicked, this, [move] { move(-1); });
    connect(down, &QPushButton::clicked, this, [move] { move(1); });
    connect(rename, &QPushButton::clicked, this, [this] {
        if (auto *item = m_list->currentItem()) m_list->editItem(item);
    });
    connect(edit, &QPushButton::clicked, this, &BookmarksDialog::editCurrent);
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this] { editCurrent(); });
    connect(remove, &QPushButton::clicked, this, &BookmarksDialog::removeCurrent);
    auto *buttons = new QVBoxLayout;
    buttons->addWidget(add);
    buttons->addSpacing(16);
    buttons->addWidget(edit);
    buttons->addWidget(up);
    buttons->addWidget(down);
    buttons->addWidget(remove);
    buttons->addSpacing(16);
    buttons->addWidget(import);
    buttons->addWidget(exportButton);
    buttons->addSpacing(16);
    buttons->addWidget(rename);
    buttons->addStretch(1);
    auto *body = new QHBoxLayout;
    body->addWidget(m_folders);
    body->addWidget(m_list, 1);
    body->addLayout(buttons);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    auto *searchRow = new QHBoxLayout;
    searchRow->addWidget(searchLabel);
    searchRow->addWidget(m_search, 1);
    layout->addLayout(searchRow);
    layout->addWidget(new QLabel(I18n::text("Put a bookmark in a folder by naming it Folder/Name.")));
    layout->addLayout(body, 1);
    layout->addWidget(box);
    if (m_list->count()) m_list->setCurrentRow(0);
    rebuildFolders();
    updateActions();
}

void BookmarksDialog::setEditor(std::function<bool(Bookmark *)> editor) {
    m_editor = std::move(editor);
    updateActions();
}

QList<int> BookmarksDialog::selectedRecordRows() const {
    QList<int> rows;
    for (int row = 0; row < m_list->count(); ++row) if (m_list->item(row)->isSelected() && !m_list->item(row)->isHidden()) rows.append(row);
    return rows;
}

void BookmarksDialog::updateActions() {
    if (m_batch) return;
    const auto rows = selectedRecordRows();
    const bool selected = !rows.isEmpty(), single = rows.size() == 1;
    const int kind = single ? m_original.value(m_list->item(rows.first())->data(0, Qt::UserRole).toInt()).kind : -1;
    m_new->setEnabled(static_cast<bool>(m_editor));
    m_edit->setEnabled(single && kind == 0 && static_cast<bool>(m_editor));
    m_remove->setEnabled(selected); m_rename->setEnabled(single && kind != 2);
    int first = 0, last = m_list->count() - 1;
    while (first < m_list->count() && m_list->item(first)->isHidden()) ++first;
    while (last >= 0 && m_list->item(last)->isHidden()) --last;
    m_up->setEnabled(selected && rows.first() > first); m_down->setEnabled(selected && rows.last() < last);
}

void BookmarksDialog::moveSelected(int delta) {
    if (delta < 0 ? !m_up->isEnabled() : !m_down->isEnabled()) return;
    QList<BookmarkItem *> selected;
    for (int row : selectedRecordRows()) selected.append(m_list->item(row));
    BookmarkItem *current = m_list->currentItem();
    if (delta > 0) std::reverse(selected.begin(), selected.end());
    m_batch = true;
    for (auto *item : selected) {
        const int row = m_list->indexOfTopLevelItem(item); int to = row + delta;
        while (to >= 0 && to < m_list->count() && m_list->item(to)->isHidden()) to += delta;
        if (to < 0 || to >= m_list->count()) continue;
        m_list->insertItem(to, m_list->takeItem(row));
    }
    for (int row = 0; row < m_list->count(); ++row) m_list->item(row)->setSelected(selected.contains(m_list->item(row)));
    m_list->setCurrentItem(current, 0, QItemSelectionModel::NoUpdate);
    m_batch = false; updateActions();
}

int BookmarksDialog::adjacentVisibleRow(int delta) const {
    for (int row = m_list->currentRow() + delta; row >= 0 && row < m_list->count(); row += delta)
        if (!m_list->item(row)->isHidden()) return row;
    return -1;
}

void BookmarksDialog::syncNames() {
    if (m_batch) return;
    const QSignalBlocker blocker(m_list->model());
    for (int row = 0; row < m_list->count(); ++row) {
        auto *item = m_list->item(row);
        const int at = item->data(0, Qt::UserRole).toInt();
        if (at < 0 || at >= m_original.size()) continue;
        Bookmark &original = m_original[at];
        const QString old = original.folder.isEmpty() ? original.name : original.folder + QLatin1Char('/') + original.name;
        const QString renamed = bookmarkPath(item).trimmed();
        if (renamed == old) continue;
        if (item->text(0).trimmed().isEmpty() || (original.kind == 1 && renamed.startsWith(old + QLatin1Char('/')))) {
            setBookmarkPath(item, old); continue;
        }
        if (original.kind == 1) {
            for (int child = 0; child < m_list->count(); ++child) {
                auto *entry = m_list->item(child);
                const QString folder = entry->data(0, Qt::UserRole + 2).toString();
                if (folder == old || folder.startsWith(old + QLatin1Char('/'))) {
                    const QString moved = renamed + folder.mid(old.size());
                    entry->setData(0, Qt::UserRole + 2, moved);
                    m_original[entry->data(0, Qt::UserRole).toInt()].folder = moved;
                }
            }
            if (m_folder == old || m_folder.startsWith(old + QLatin1Char('/'))) m_folder = renamed + m_folder.mid(old.size());
        }
        splitBookmarkPath(renamed, &original.folder, &original.name);
        setBookmarkPath(item, renamed);
    }
}

void BookmarksDialog::removeCurrent() {
    const auto selected = selectedRecordRows(); if (selected.isEmpty()) return;
    QStringList folders;
    for (int row : selected) if (m_original.value(m_list->item(row)->data(0, Qt::UserRole).toInt()).kind == 1) folders.append(bookmarkPath(m_list->item(row)));
    m_batch = true;
    for (int row = m_list->count() - 1; row >= 0; --row) {
        const QString parent = m_list->item(row)->data(0, Qt::UserRole + 2).toString();
        bool remove = selected.contains(row);
        for (const QString &folder : folders) remove |= parent == folder || parent.startsWith(folder + QLatin1Char('/'));
        if (remove) delete m_list->takeItem(row);
    }
    m_batch = false; filterBookmarks();
    const int nearest = qMin(selected.first(), m_list->count() - 1);
    int next = nearest;
    while (next < m_list->count() && next >= 0 && m_list->item(next)->isHidden()) ++next;
    if (next == m_list->count()) {
        next = nearest;
        while (next >= 0 && m_list->item(next)->isHidden()) --next;
    }
    if (next >= 0) m_list->setCurrentRow(next);
}

void BookmarksDialog::rebuildFolders() {
    const QSignalBlocker blocker(m_folders);
    m_folders->clear();
    auto *root = new QTreeWidgetItem(m_folders, {QStringLiteral("Bookmarks")});
    QMap<QString, QTreeWidgetItem *> folders; folders.insert(QString(), root);
    QTreeWidgetItem *selected = root;
    for (int row = 0; row < m_list->count(); ++row) {
        QString path;
        QTreeWidgetItem *parent = root;
        const auto *item = m_list->item(row);
        const Bookmark b = m_original.value(item->data(0, Qt::UserRole).toInt());
        const QString folder = b.kind == 1 ? bookmarkPath(item) : item->data(0, Qt::UserRole + 2).toString();
        for (const QString &part : folder.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            path += (path.isEmpty() ? QString() : QStringLiteral("/")) + part;
            auto *child = folders.value(path);
            if (!child) { child = new QTreeWidgetItem(parent, {part}); child->setData(0, Qt::UserRole, path); child->setFlags(child->flags() | Qt::ItemIsEditable); folders.insert(path, child); }
            if (path == m_folder) selected = child;
            parent = child;
        }
    }
    if (selected == root && !m_folder.isEmpty()) m_folder.clear();
    m_folders->expandAll(); m_folders->setCurrentItem(selected);
}

void BookmarksDialog::filterBookmarks(bool rebuild) {
    if (m_batch) return;
    if (rebuild) rebuildFolders();
    const QString needle = m_search->text();
    for (int row = 0; row < m_list->count(); ++row) {
        BookmarkItem *item = m_list->item(row);
        const bool hidden = (!m_folder.isEmpty() && item->data(0, Qt::UserRole + 2).toString() != m_folder) ||
            !(bookmarkPath(item).contains(needle, Qt::CaseInsensitive) || item->QTreeWidgetItem::text(1).contains(needle, Qt::CaseInsensitive) || item->QTreeWidgetItem::text(2).contains(needle, Qt::CaseInsensitive) || item->QTreeWidgetItem::text(3).contains(needle, Qt::CaseInsensitive));
        item->setHidden(hidden);
        if (hidden) item->setSelected(false);
    }
    // A drop among hidden rows has no clear destination; buttons move between visible neighbors.
    m_list->setDragDropMode(needle.isEmpty() && m_folder.isEmpty() ? QAbstractItemView::InternalMove : QAbstractItemView::NoDragDrop);
    updateActions();
}

void BookmarksDialog::newBookmark() {
    if (!m_editor) return;
    Bookmark b; b.folder = m_folder;
    if (!m_editor(&b) || b.name.trimmed().isEmpty()) return;
    appendBookmark(b);
    m_list->setCurrentRow(m_list->count() - 1);
    filterBookmarks();
}

void BookmarksDialog::newFolder() {
    QString name = QStringLiteral("New Folder"); int suffix = 2;
    const auto all = bookmarks();
    auto occupied = [&](const QString &candidate) { const QString path = m_folder.isEmpty() ? candidate : m_folder + QLatin1Char('/') + candidate; for (const Bookmark &b : all) if ((b.folder == m_folder && b.name == candidate) || b.folder == path || b.folder.startsWith(path + QLatin1Char('/'))) return true; return false; };
    while (occupied(name)) name = QStringLiteral("New Folder (%1)").arg(suffix++);
    Bookmark b; b.kind = 1; b.name = name; b.folder = m_folder;
    appendBookmark(b); m_folder = b.folder.isEmpty() ? name : b.folder + QLatin1Char('/') + name;
    filterBookmarks(); startFolderRename();
}

void BookmarksDialog::newSeparator() {
    Bookmark b; b.kind = 2; b.name = QStringLiteral("(Separator)"); b.folder = m_folder;
    appendBookmark(b); filterBookmarks();
}

namespace { const char BookmarkFolderMime[] = "application/x-everywhere-bookmark-folder-csv"; const char BookmarkRowsMime[] = "application/x-everywhere-bookmark-rows-csv"; }

void BookmarksDialog::replaceRecords(const QList<Bookmark> &records) {
    m_batch = true; m_list->clear(); m_original.clear();
    for (const Bookmark &b : records) appendBookmark(b);
    m_batch = false; filterBookmarks();
}

void BookmarksDialog::renameFolder(const QString &old, const QString &renamed) {
    if (old.isEmpty() || old == renamed) return;
    QList<Bookmark> all = bookmarks();
    for (Bookmark &b : all) {
        if (b.kind == 1 && (b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name) == old)
            splitBookmarkPath(renamed, &b.folder, &b.name);
        else if (b.folder == old || b.folder.startsWith(old + QLatin1Char('/'))) b.folder = renamed + b.folder.mid(old.size());
    }
    m_folder = renamed; replaceRecords(all);
}

void BookmarksDialog::startFolderRename() {
    auto *item = m_folders->currentItem();
    if (item && item != m_folders->topLevelItem(0)) m_folders->editItem(item, 0);
}

void BookmarksDialog::deleteFolder(const QString &path) {
    if (path.isEmpty()) return;
    QList<Bookmark> kept;
    for (const Bookmark &b : bookmarks())
        if (!(b.kind == 1 && (b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name) == path) && b.folder != path && !b.folder.startsWith(path + QLatin1Char('/'))) kept.append(b);
    m_folder = path.section(QLatin1Char('/'), 0, -2); replaceRecords(kept);
}

bool BookmarksDialog::copyFolder(bool cut) {
    const QString path = m_folder;
    const QString name = path.isEmpty() ? QStringLiteral("Bookmarks") : path.section(QLatin1Char('/'), -1);
    QList<Bookmark> copied; Bookmark root;
    if (!path.isEmpty()) for (const Bookmark &b : bookmarks()) if (b.kind == 1 && (b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name) == path) { root = b; break; }
    root.kind = 1; root.name = name; root.folder.clear(); copied.append(root);
    for (Bookmark b : bookmarks()) {
        if (path.isEmpty() || b.folder == path || b.folder.startsWith(path + QLatin1Char('/'))) {
            b.folder = name + (path.isEmpty() ? (b.folder.isEmpty() ? QString() : QLatin1Char('/') + b.folder) : b.folder.mid(path.size()));
            copied.append(b);
        }
    }
    BookmarksDialog transfer(copied, this); QString error;
    const QByteArray bytes = transfer.exportCsv(&error);
    if (!error.isEmpty() || bytes.size() > Importer::BookmarkCsvMaxBytes) { QMessageBox::warning(this, windowTitle(), error.isEmpty() ? I18n::text("This is too large for the clipboard.") : error); return false; }
    auto *mime = new QMimeData; mime->setData(BookmarkFolderMime, bytes); mime->setText(QString::fromUtf8(bytes)); QApplication::clipboard()->setMimeData(mime);
    if (cut && !path.isEmpty()) deleteFolder(path);
    return true;
}

void BookmarksDialog::pasteFolder(bool afterSelection) {
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasFormat(BookmarkFolderMime)) return;
    QString error; const auto incoming = Importer::bookmarksFromCsv(mime->data(BookmarkFolderMime), {}, &error);
    if (!error.isEmpty() || incoming.isEmpty() || incoming.first().kind != 1 || !incoming.first().folder.isEmpty()) return;
    QList<Bookmark> all = bookmarks(); const QString base = incoming.first().name;
    QString name = base; int suffix = 2;
    auto occupied = [&](const QString &candidate) { const QString path = m_folder.isEmpty() ? candidate : m_folder + QLatin1Char('/') + candidate; for (const Bookmark &b : all) if ((b.folder == m_folder && b.name == candidate) || b.folder == path || b.folder.startsWith(path + QLatin1Char('/'))) return true; return false; };
    while (occupied(name)) name = base + QStringLiteral(" (%1)").arg(suffix++);
    const QString destination = m_folder.isEmpty() ? name : m_folder + QLatin1Char('/') + name;
    const auto selected = selectedRecordRows();
    int at = afterSelection && !selected.isEmpty() ? selected.last() + 1 : all.size();
    for (int i = 0; i < incoming.size(); ++i) {
        Bookmark b = incoming[i];
        if (!i) { b.folder = m_folder; b.name = name; }
        else { if (b.folder != base && !b.folder.startsWith(base + QLatin1Char('/'))) return; b.folder = destination + b.folder.mid(base.size()); }
        all.insert(at++, b);
    }
    replaceRecords(all);
}

void BookmarksDialog::folderMenuAt(const QPoint &global) {
    auto *item = m_folders->currentItem(); if (!item) return;
    const bool root = item == m_folders->topLevelItem(0);
    QList<Bookmark> opening;
    for (const Bookmark &b : bookmarks()) if (b.kind == 0 && (m_folder.isEmpty() || b.folder == m_folder || b.folder.startsWith(m_folder + QLatin1Char('/')))) opening.append(b);
    const bool local = std::all_of(opening.cbegin(), opening.cend(), [](const Bookmark &b) { return !b.etp && b.fileList.isEmpty(); });
    QMenu menu(this); menu.setObjectName(QStringLiteral("bookmarkFolderMenu"));
    auto *collapse = menu.addAction(item->isExpanded() ? QStringLiteral("Coll&apse") : QStringLiteral("Exp&and")); menu.setDefaultAction(collapse);
    auto *open = menu.addAction(QStringLiteral("Open A&ll Bookmarks")); open->setEnabled(m_opener && !opening.isEmpty() && local);
    if (!local) open->setToolTip(QStringLiteral("Opening multiple remote/file-list indexes together is not supported yet."));
    menu.addSeparator();
    auto *cut = menu.addAction(QStringLiteral("Cu&t")); cut->setEnabled(!root);
    auto *copy = menu.addAction(QStringLiteral("&Copy"));
    auto *paste = menu.addAction(QStringLiteral("&Paste")); paste->setEnabled(QApplication::clipboard()->mimeData() && (QApplication::clipboard()->mimeData()->hasFormat(BookmarkFolderMime) || QApplication::clipboard()->mimeData()->hasFormat(BookmarkRowsMime)));
    menu.addSeparator();
    auto *remove = menu.addAction(QStringLiteral("&Delete")); remove->setEnabled(!root);
    auto *rename = menu.addAction(QStringLiteral("&Rename")); rename->setEnabled(!root);
    auto *sort = menu.addAction(QStringLiteral("Sort by &Name"));
    menu.addSeparator();
    auto *add = menu.addAction(QStringLiteral("New &Bookmark...")); add->setEnabled(static_cast<bool>(m_editor));
    auto *folder = menu.addAction(QStringLiteral("New &Folder..."));
    auto *separator = menu.addAction(QStringLiteral("New &Separator"));
    QAction *chosen = menu.exec(global);
    if (chosen == collapse) item->setExpanded(!item->isExpanded());
    else if (chosen == open) { if (m_opener) m_opener(opening); }
    else if (chosen == copy) copyFolder(false);
    else if (chosen == cut) QTimer::singleShot(0, this, [this] { copyFolder(true); });
    else if (chosen == paste) QTimer::singleShot(0, this, [this] { pasteCurrent(true); });
    else if (chosen == remove) { const QString path = m_folder; QTimer::singleShot(0, this, [this, path] { deleteFolder(path); }); }
    else if (chosen == rename) QTimer::singleShot(0, this, [this] { startFolderRename(); });
    else if (chosen == sort) { const QString path = m_folder; QTimer::singleShot(0, this, [this, path] { sortFolder(path); }); }
    else if (chosen == add) QTimer::singleShot(0, this, &BookmarksDialog::newBookmark);
    else if (chosen == folder) QTimer::singleShot(0, this, &BookmarksDialog::newFolder);
    else if (chosen == separator) QTimer::singleShot(0, this, &BookmarksDialog::newSeparator);
}

void BookmarksDialog::sortFolder(const QString &folderPath) {
        auto all = bookmarks(); QList<int> positions; QList<Bookmark> sorted;
        for (int i = 0; i < all.size(); ++i) if (folderPath.isEmpty() || all[i].folder == folderPath || all[i].folder.startsWith(folderPath + QLatin1Char('/'))) { positions.append(i); sorted.append(all[i]); }
        auto key = [folderPath](const Bookmark &b) { return b.folder == folderPath ? b.name : b.folder.mid(folderPath.isEmpty() ? 0 : folderPath.size() + 1).section(QLatin1Char('/'), 0, 0); };
        std::stable_sort(sorted.begin(), sorted.end(), [key](const Bookmark &a, const Bookmark &b) { return QString::localeAwareCompare(key(a), key(b)) < 0; });
        for (int i = 0; i < positions.size(); ++i) all[positions[i]] = sorted[i];
    replaceRecords(all);
}

void BookmarksDialog::copyCurrent(bool cut) {
    const auto selected = selectedRecordRows(); if (selected.isEmpty()) return;
    const auto all = bookmarks();
    if (selected.size() == 1 && all[selected.first()].kind == 1) { const QString previous = m_folder; m_folder = bookmarkPath(m_list->item(selected.first())); copyFolder(cut); m_folder = previous; filterBookmarks(); return; }
    QStringList folders;
    for (int row : selected) if (all[row].kind == 1) folders.append(bookmarkPath(m_list->item(row)));
    auto covered = [&](const QString &parent) { for (const QString &folder : folders) if (parent == folder || parent.startsWith(folder + QLatin1Char('/'))) return true; return false; };
    QList<Bookmark> copied;
    for (int row : selected) {
        Bookmark b = all[row]; if (covered(b.folder)) continue;
        const QString path = b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name;
        b.folder.clear(); copied.append(b);
        if (b.kind == 1) for (Bookmark child : all) if (child.folder == path || child.folder.startsWith(path + QLatin1Char('/'))) { child.folder = b.name + child.folder.mid(path.size()); copied.append(child); }
    }
    BookmarksDialog transfer(copied, this); QString error; const QByteArray bytes = transfer.exportCsv(&error);
    if (!error.isEmpty() || bytes.size() > Importer::BookmarkCsvMaxBytes) { QMessageBox::warning(this, windowTitle(), error.isEmpty() ? I18n::text("This is too large for the clipboard.") : error); return; }
    auto *mime = new QMimeData; mime->setData(BookmarkRowsMime, bytes); mime->setText(QString::fromUtf8(bytes)); QApplication::clipboard()->setMimeData(mime);
    if (cut) removeCurrent();
}

void BookmarksDialog::pasteCurrent(bool atEnd) {
    const auto *mime = QApplication::clipboard()->mimeData(); if (!mime) return;
    if (mime->hasFormat(BookmarkFolderMime)) { pasteFolder(!atEnd); return; }
    if (!mime->hasFormat(BookmarkRowsMime)) return;
    QString error; auto incoming = Importer::bookmarksFromCsv(mime->data(BookmarkRowsMime), {}, &error);
    if (!error.isEmpty()) return;
    auto all = bookmarks(); const auto selected = selectedRecordRows();
    int at = atEnd || selected.isEmpty() ? all.size() : selected.last() + 1;
    const int first = at; QMap<QString, QString> renamed;
    auto occupied = [&](const QString &name) { const QString path = m_folder.isEmpty() ? name : m_folder + QLatin1Char('/') + name; for (const Bookmark &b : all) if ((b.folder == m_folder && b.name == name) || b.folder == path || b.folder.startsWith(path + QLatin1Char('/'))) return true; return false; };
    for (Bookmark b : incoming) {
        if (b.folder.isEmpty()) {
            if (b.kind == 1) { const QString original = b.name; int suffix = 2; while (occupied(b.name)) b.name = original + QStringLiteral(" (%1)").arg(suffix++); renamed.insert(original, b.name); }
            b.folder = m_folder;
        } else {
            const QString root = b.folder.section(QLatin1Char('/'), 0, 0); if (!renamed.contains(root)) return;
            b.folder = (m_folder.isEmpty() ? QString() : m_folder + QLatin1Char('/')) + renamed.value(root) + b.folder.mid(root.size());
        }
        all.insert(at++, b);
    }
    replaceRecords(all);
    if (!incoming.isEmpty()) { m_list->setCurrentItem(m_list->item(first), 0, QItemSelectionModel::NoUpdate); for (int row = first; row < at; ++row) m_list->item(row)->setSelected(!m_list->item(row)->isHidden()); }

}

void BookmarksDialog::listMenuAt(const QPoint &global, bool blank) {
    if (blank) { m_list->clearSelection(); m_list->setCurrentItem(nullptr); }
    auto *item = m_list->currentItem();
    const auto selectedRows = selectedRecordRows();
    if ((!item || item->isHidden() || !item->isSelected()) && !selectedRows.isEmpty()) item = m_list->item(selectedRows.first());
    const bool selected = !blank && !selectedRows.isEmpty();
    const bool multiple = selectedRows.size() > 1;
    Bookmark b; if (selected) { b = m_original.value(item->data(0, Qt::UserRole).toInt()); splitBookmarkPath(bookmarkPath(item), &b.folder, &b.name); }
    const bool folder = selected && !multiple && b.kind == 1;
    const auto *mime = QApplication::clipboard()->mimeData();
    const bool canPaste = mime && (mime->hasFormat(BookmarkRowsMime) || mime->hasFormat(BookmarkFolderMime));
    QMenu menu(this); menu.setObjectName(QStringLiteral("bookmarkListMenu"));
    QAction *edit = nullptr, *open = nullptr, *tab = nullptr, *window = nullptr, *append = nullptr, *all = nullptr, *up = nullptr, *down = nullptr, *cut = nullptr, *copy = nullptr, *remove = nullptr, *rename = nullptr, *sort = nullptr;
    QList<Bookmark> opening;
    if (selected) {
        edit = menu.addAction(QStringLiteral("&Edit...")); edit->setEnabled(!multiple && b.kind == 0 && static_cast<bool>(m_editor));
        menu.addSeparator();
        if (multiple) {
            const auto records = bookmarks(); QStringList includedFolders; QSet<int> included;
            for (int row : selectedRows) {
                const Bookmark &entry = records[row];
                if (entry.kind == 0) included.insert(row);
                else if (entry.kind == 1) includedFolders.append(entry.folder.isEmpty() ? entry.name : entry.folder + QLatin1Char('/') + entry.name);
            }
            for (int row = 0; row < records.size(); ++row) for (const QString &path : includedFolders) if (records[row].kind == 0 && (records[row].folder == path || records[row].folder.startsWith(path + QLatin1Char('/')))) included.insert(row);
            for (int row = 0; row < records.size(); ++row) if (included.contains(row)) opening.append(records[row]);
            all = menu.addAction(QStringLiteral("&Open All Bookmarks")); all->setEnabled(m_opener && !opening.isEmpty() && std::all_of(opening.cbegin(), opening.cend(), [](const Bookmark &entry) { return !entry.etp && entry.fileList.isEmpty(); }));
        } else {
        open = menu.addAction(QStringLiteral("&Open")); open->setEnabled(folder || (b.kind == 0 && static_cast<bool>(m_rowOpener))); menu.setDefaultAction(folder ? open : edit);
        if (folder) {
            const QString path = bookmarkPath(item);
            for (const Bookmark &entry : bookmarks()) if (entry.kind == 0 && (entry.folder == path || entry.folder.startsWith(path + QLatin1Char('/')))) opening.append(entry);
            all = menu.addAction(QStringLiteral("Open A&ll Bookmarks")); all->setEnabled(m_opener && !opening.isEmpty() && std::all_of(opening.cbegin(), opening.cend(), [](const Bookmark &entry) { return !entry.etp && entry.fileList.isEmpty(); }));
        } else {
            tab = menu.addAction(QStringLiteral("Open in a Ne&w Tab")); tab->setEnabled(b.kind == 0 && static_cast<bool>(m_rowOpener));
            window = menu.addAction(QStringLiteral("Open in a &New Window")); window->setEnabled(tab->isEnabled());
            append = menu.addAction(QStringLiteral("&Append to Search")); append->setEnabled(tab->isEnabled() && !b.state.query.isEmpty());
        }
        }
        menu.addSeparator(); up = menu.addAction(QStringLiteral("Mo&ve Up")); up->setEnabled(m_up->isEnabled()); down = menu.addAction(QStringLiteral("&Move Down")); down->setEnabled(m_down->isEnabled());
        menu.addSeparator(); cut = menu.addAction(QStringLiteral("Cu&t")); copy = menu.addAction(QStringLiteral("&Copy"));
    }
    auto *paste = menu.addAction(QStringLiteral("&Paste")); paste->setEnabled(canPaste); menu.addSeparator();
    if (selected) {
        remove = menu.addAction(QStringLiteral("&Delete")); rename = menu.addAction(QStringLiteral("&Rename")); rename->setEnabled(!multiple && b.kind != 2);
        if (folder) sort = menu.addAction(QStringLiteral("Sort by &Name"));
        menu.addSeparator();
    }
    auto *add = menu.addAction(QStringLiteral("New &Bookmark...")); add->setEnabled(static_cast<bool>(m_editor));
    auto *newFolder = menu.addAction(QStringLiteral("New &Folder...")); auto *separator = menu.addAction(QStringLiteral("New &Separator"));
    QAction *chosen = menu.exec(global); if (!chosen) return;
    QTimer::singleShot(0, this, [=, this] {
        if (chosen == edit) editCurrent();
        else if (chosen == open) { if (folder) { m_folder = b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name; filterBookmarks(); } else if (m_rowOpener) m_rowOpener(b, 0); }
        else if (chosen == tab && m_rowOpener) m_rowOpener(b, 1);
        else if (chosen == window && m_rowOpener) m_rowOpener(b, 2);
        else if (chosen == append && m_rowOpener) m_rowOpener(b, 3);
        else if (chosen == all && m_opener) m_opener(opening);
        else if (chosen == up) m_up->click(); else if (chosen == down) m_down->click();
        else if (chosen == cut) copyCurrent(true); else if (chosen == copy) copyCurrent(false); else if (chosen == paste) pasteCurrent();
        else if (chosen == remove) removeCurrent(); else if (chosen == rename) m_rename->click();
        else if (chosen == sort) sortFolder(b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name);
        else if (chosen == add) newBookmark(); else if (chosen == newFolder) this->newFolder(); else if (chosen == separator) newSeparator();
    });
}

void BookmarksDialog::appendBookmark(const Bookmark &bookmark) {
    auto *item = new BookmarkItem;
    setBookmarkPath(item, bookmark.folder.isEmpty() ? bookmark.name : bookmark.folder + QLatin1Char('/') + bookmark.name);
    item->setData(0, Qt::UserRole, m_original.size());
    item->setToolTip(0, Tooltips::plain(bookmark.state.query));
    item->QTreeWidgetItem::setText(1, bookmark.state.query); item->QTreeWidgetItem::setText(2, bookmark.macro); item->QTreeWidgetItem::setText(3, bookmark.key);
    item->setFlags((item->flags() | Qt::ItemIsEditable) & ~Qt::ItemIsDropEnabled);
    m_original.append(bookmark);
    m_list->addItem(item);
}

int BookmarksDialog::importCsv(const QByteArray &bytes, QString *error, QStringList *notes) {
    const QList<Bookmark> imported = Importer::bookmarksFromCsv(bytes, {}, error, notes);
    using Key = QPair<int, QPair<QString, QString>>;
    QMap<Key, int> existing, incoming;
    for (const Bookmark &bookmark : bookmarks()) ++existing[{bookmark.kind, {bookmark.folder, bookmark.name}}];
    int added = 0;
    for (const Bookmark &bookmark : imported) {
        const Key key{bookmark.kind, {bookmark.folder, bookmark.name}};
        const int seen = ++incoming[key];
        if (seen <= existing.value(key) || (bookmark.kind != 2 && seen > 1)) continue;
        appendBookmark(bookmark); ++added;
    }
    if (m_list->currentRow() < 0 && added) m_list->setCurrentRow(0);
    filterBookmarks();
    return added;
}

QByteArray BookmarksDialog::exportCsv(QString *error) const {
    if (error) error->clear();
    auto field = [](QString text) { text.replace(QLatin1Char('"'), QStringLiteral("\"\"")); return QLatin1Char('"') + text + QLatin1Char('"'); };
    auto mode = [](int m) { return m < 0 ? QString() : QString::number(m == 1 ? 1 : 0); };
    QByteArray out = "Name,Type,Folder,Case,Whole Word,Path,Diacritic,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Filter,Columns,Sort,Descending,View,Index,File List,Host,Link Type,Macro,Key,Icon\r\n";
    for (const Bookmark &b : bookmarks()) {
        int key = 0;
        if (!b.key.isEmpty()) {
            key = Importer::keyCode(KeyBinding::parse(b.key).key.toString(QKeySequence::PortableText));
            if (!key) {
                if (error) *error = QStringLiteral("The shortcut for bookmark \"%1\" cannot be represented in Everything's CSV format. Choose one supported key combination before exporting.").arg(b.name);
                return {};
            }
        }
        QStringList columns;
        for (int c : b.columns) columns << ResultModel::columnTitle(c);
        QStringList folders;
        for (const QString &part : b.folder.split(QLatin1Char('/'))) folders << QString::fromLatin1(QUrl::toPercentEncoding(part));
        const QString index = b.etp ? QStringLiteral("2") : !b.fileList.isEmpty() ? QStringLiteral("1") : b.fileListLocal ? QStringLiteral("0") : QString();
        const QStringList cells = {field(b.name), QString::number(b.kind), field(folders.join(QLatin1Char('/'))), mode(b.modes[0]), mode(b.modes[1]), mode(b.modes[2]), mode(b.modes[4]), mode(b.modes[5]), mode(b.modes[6]),
                                   mode(b.modes[7]), mode(b.modes[8]), mode(b.modes[3]), field(b.state.query), field(b.filterName), field(columns.join(QLatin1Char(';'))),
                                   field(b.sortColumn >= 0 ? ResultModel::columnTitle(b.sortColumn) : QString()), b.sortColumn >= 0 ? QString::number(b.sortOrder == Qt::DescendingOrder ? 1 : 0) : QString(),
                                   b.view >= 0 ? QString::number(b.view) : QString(), index, field(b.fileList), field(b.etpHost), QString::number(b.linkType), field(b.macro), key ? QString::number(key) : QString(), field(b.icon)};
        out += cells.join(QLatin1Char(',')).toUtf8() + "\r\n";
    }
    return out;
}

void BookmarksDialog::editCurrent() {
    BookmarkItem *item = m_list->currentItem();
    if (!item || item->isHidden() || !item->isSelected() || selectedRecordRows().size() != 1 || !m_editor) return;
    const int at = item->data(0, Qt::UserRole).toInt();
    Bookmark b = m_original.value(at);
    if (b.kind != 0) return;
    // What the list shows now (it may have been renamed) is what the editor starts from.
    splitBookmarkPath(bookmarkPath(item), &b.folder, &b.name);
    if (!m_editor(&b)) return;
    m_original[at] = b;
    setBookmarkPath(item, b.folder.isEmpty() ? b.name : b.folder + QLatin1Char('/') + b.name);
    item->setToolTip(0, Tooltips::plain(b.state.query));
    item->QTreeWidgetItem::setText(1, b.state.query); item->QTreeWidgetItem::setText(2, b.macro); item->QTreeWidgetItem::setText(3, b.key);
}

QList<Bookmark> BookmarksDialog::bookmarks() const {
    QList<Bookmark> out;
    for (int i = 0; i < m_list->count(); ++i) {
        const BookmarkItem *item = m_list->item(i);
        Bookmark b = m_original.value(item->data(0, Qt::UserRole).toInt());
        QString folder, name;
        splitBookmarkPath(bookmarkPath(item), &folder, &name);
        if (!name.isEmpty()) {
            b.name = name;
            b.folder = folder;
        }
        out.append(b);
    }
    return out;
}
