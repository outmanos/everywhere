#include "i18n.h"
#include "choices.h"
#include "editdialogs.h"
#include "appsettings.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QMenu>
#include <QKeySequence>
#include <QShortcut>
#include <QSignalBlocker>
#include <algorithm>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>

#include "resultmodel.h"
#include "windowsproperties.h"

namespace Choices {

namespace {
class ColumnsList final : public QListWidget {
protected:
    void contextMenuEvent(QContextMenuEvent *event) override {
        const QPoint point = event->reason() == QContextMenuEvent::Keyboard && currentItem() ? visualItemRect(currentItem()).center() : event->pos();
        emit customContextMenuRequested(point);
        event->accept();
    }
};
const int sortColumns[] = {ResultModel::Name, ResultModel::Path, ResultModel::Size, ResultModel::Extension, ResultModel::Type, ResultModel::Modified,
                           ResultModel::Created, ResultModel::Accessed, ResultModel::Attributes, ResultModel::RecentlyChanged, ResultModel::RunCount};
}

void fillSort(QComboBox *box) {
    box->clear();
    box->addItem(I18n::text("(No change)"), -1);
    for (int c : sortColumns) box->addItem(I18n::text(ResultModel::columnTitle(c)), c);
    box->addItem(I18n::text("Other..."), -2);
}

void selectSort(QComboBox *box, int column) {
    int at = box->findData(column);
    if (at < 0 && column >= 0) {
        // A column the list does not have: it goes in before Other....
        box->insertItem(box->count() - 1, I18n::text(ResultModel::columnTitle(column)), column);
        at = box->findData(column);
    }
    box->setCurrentIndex(qMax(0, at));
}

QList<QPair<QString, QString>> propertyRows() {
    QList<QPair<QString, QString>> rows;
    for (int c = 0; c < ResultModel::ColumnCount; ++c) {
        // Windows properties are listed under Windows Property System instead; an empty row keeps the numbering.
        if (ResultModel::isWindowsPropertyColumn(c)) { rows.append({QString(), QString()}); continue; }
        QString kind = QStringLiteral("Metadata");
        if (c <= ResultModel::Attributes || c == ResultModel::Type || (c >= ResultModel::SizeOnDisk && c <= ResultModel::HardLinkCount)) kind = QStringLiteral("File");
        if (c == ResultModel::Name || c == ResultModel::Path || c == ResultModel::Extension || c == ResultModel::FileListFilename || c == ResultModel::RecentlyChanged || c == ResultModel::RunCount || c == ResultModel::DateRun) kind = QStringLiteral("Index");
        if (c >= ResultModel::Md5 && c <= ResultModel::Crc32) kind = QStringLiteral("Content");
        rows.append({ResultModel::columnTitle(c), kind});
    }
    return rows;
}

QList<QPair<QString, QList<int>>> columnCategories() {
    using M = ResultModel;
    QList<QPair<QString, QList<int>>> all = {
        {I18n::text("Audio"),
         {M::Title, M::Artist, M::Album, M::AlbumArtist, M::Genre, M::Track, M::Year, M::Length, M::Rating, M::Comment, M::BitRate, M::AudioFormat, M::SampleRate, M::Channels,
          M::BitsPerSample, M::Composer, M::Conductor, M::BeatsPerMinute, M::InitialKey, M::Mood, M::Period, M::ParentalRating, M::PartOfSet, M::Description, M::Publisher,
          M::Producer, M::EncodedBy, M::Copyright}},
        {I18n::text("Content"), {M::Md5, M::Sha1, M::Sha256, M::Crc32}},
        {I18n::text("Document"),
         {M::Title, M::Subject, M::Keywords, M::Category, M::Comment, M::Authors, M::LastAuthor, M::Company, M::PageCount, M::SlideCount, M::WordCount, M::LineCount,
          M::TotalEditingTime, M::ContentStatus, M::DocumentContentType, M::Software, M::From, M::To, M::Description}},
        {I18n::text("File"),
         {M::Name, M::Path, M::Extension, M::Type, M::Size, M::SizeOnDisk, M::Modified, M::Created, M::Accessed, M::Changed, M::Attributes, M::FileId, M::ParentFileId,
          M::HardLinkCount}},
        {I18n::text("Image"),
         {M::Width, M::Height, M::AspectRatio, M::BitDepth, M::Orientation, M::FrameCount, M::HorizontalResolution, M::VerticalResolution, M::Title, M::Subject, M::Rating,
          M::Keywords, M::Comment, M::Description, M::Authors, M::DateTaken, M::Software, M::Copyright, M::CameraMaker, M::CameraModel, M::LensModel, M::IsoSpeed, M::FStop,
          M::MaxAperture, M::ExposureTime, M::ExposureBias, M::ExposureProgram, M::FocalLength, M::FocalLength35mm, M::FlashMode, M::MeteringMode, M::SubjectDistance,
          M::LightSource, M::WhiteBalance, M::Brightness, M::Contrast, M::Saturation, M::ExifVersion, M::Latitude, M::Longitude, M::Altitude}},
        {I18n::text("Index"), {M::RecentlyChanged, M::RunCount, M::DateRun, M::FileListFilename}},
        {I18n::text("Program"),
         {M::ProductName, M::ProductVersion, M::FileVersion, M::Description, M::Company, M::Copyright, M::Trademarks, M::SignatureName, M::Title, M::Subject, M::Comment,
          M::Authors, M::Software}},
        {I18n::text("Video"),
         {M::Title, M::Artist, M::Genre, M::Year, M::Length, M::Width, M::Height, M::AspectRatio, M::FrameRate, M::VideoFormat, M::VideoBitrate, M::TotalBitrate, M::AudioFormat,
          M::VideoTrackCount, M::AudioTrackCount, M::SubtitleTrackCount, M::Rating, M::Comment, M::Description, M::Director, M::Writer, M::Producer, M::Publisher, M::Composer,
          M::Conductor, M::ParentalRating, M::EncodedBy, M::Copyright}},
    };
    // A column without a title is not there on this system (Rating on Windows, where it is one of the system's own properties).
    for (auto &[name, columns] : all) columns.removeIf([](int c) { return M::columnTitle(c).isEmpty(); });
    return all;
}

int sortColumnOf(QWidget *parent, QComboBox *box) {
    const int data = box->currentData().toInt();
    if (data != -2) return data;
    SelectPropertyDialog dialog(propertyRows(), 0, parent, false, true);
    return dialog.exec() == QDialog::Accepted && dialog.selectedRow() >= 0 ? WindowsProperties::choiceColumn(dialog.selectedRow()) : -1;
}

void fillView(QComboBox *box) {
    box->clear();
    box->addItem(I18n::text("(No change)"), -1);
    box->addItem(I18n::text("Details"), 0);
    for (int px = 32; px <= 256; px += 16) {
        QString label = QStringLiteral("Thumbnails (%1 x %1)").arg(px);
        if (px == 64) label += QStringLiteral(" (Medium)");
        else if (px == 128) label += QStringLiteral(" (Large)");
        else if (px == 256) label += QStringLiteral(" (Extra Large)");
        box->addItem(label, px);
    }
}

QString columnsText(const QList<int> &columns) {
    QStringList names;
    for (int c : columns) names << ResultModel::columnTitle(c);
    return names.join(QLatin1Char(';'));
}

QList<int> pickColumns(QWidget *parent, const QList<int> &current, const QString &title, bool *accepted) {
    if (accepted) *accepted = false;
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto *list = new ColumnsList;
    list->setObjectName(QStringLiteral("organizedColumns"));
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setDragDropMode(QAbstractItemView::InternalMove);
    auto append = [list](int column) {
        if (column < 0 || column >= ResultModel::ColumnCount) return;
        for (int row = 0; row < list->count(); ++row) if (list->item(row)->data(Qt::UserRole).toInt() == column) { list->setCurrentRow(row, QItemSelectionModel::ClearAndSelect); return; }
        auto *item = new QListWidgetItem(I18n::text(ResultModel::columnTitle(column))); item->setData(Qt::UserRole, column); list->addItem(item); list->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
    };
    for (int column : current) append(column);
    if (list->count()) list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
    auto *layout = new QVBoxLayout(&dialog);
    auto *body = new QHBoxLayout;
    auto *left = new QVBoxLayout;
    left->addWidget(new QLabel(I18n::text("Column"))); left->addWidget(list, 1); body->addLayout(left, 1);
    auto *side = new QVBoxLayout;
    auto button = [&side](const QString &text) { auto *b = new QPushButton(text); side->addWidget(b); return b; };
    auto *add = button(I18n::text("&Add...")); side->addSpacing(12);
    auto *edit = button(I18n::text("&Edit..."));
    auto *up = button(I18n::text("Move &Up")); auto *down = button(I18n::text("&Move Down"));
    auto *remove = button(I18n::text("Remo&ve")); side->addSpacing(12); auto *reset = button(I18n::text("&Reset")); side->addStretch(); body->addLayout(side); layout->addLayout(body, 1);
    auto update = [list, edit, up, down, remove] {
        const auto selected = list->selectedItems();
        bool before = false, after = false;
        for (auto *item : selected) {
            const int row = list->row(item);
            before |= row > 0 && !list->item(row - 1)->isSelected();
            after |= row + 1 < list->count() && !list->item(row + 1)->isSelected();
        }
        edit->setEnabled(selected.size() == 1); remove->setEnabled(!selected.isEmpty());
        up->setEnabled(before); down->setEnabled(after);
    };
    auto choose = [&dialog, list, append](bool replace) {
        const int row = list->currentRow();
        if (replace && (row < 0 || list->selectedItems().size() != 1)) return;
        SelectPropertyDialog picker(propertyRows(), replace ? list->item(row)->data(Qt::UserRole).toInt() : 0, &dialog, true, true);
        if (picker.exec() != QDialog::Accepted || picker.selectedRows().isEmpty()) return;
        const auto chosen = picker.selectedRows();
        QList<int> columns;
        for (int id : chosen) if (const int column = WindowsProperties::choiceColumn(id); column >= 0) columns << column;
        if (!replace) { for (int column : columns) append(column); return; }
        delete list->takeItem(row);
        int next = row;
        for (int column : columns) {
            bool exists = false;
            for (int at = 0; at < list->count(); ++at) exists |= list->item(at)->data(Qt::UserRole).toInt() == column;
            if (exists) continue;
            auto *item = new QListWidgetItem(I18n::text(ResultModel::columnTitle(column))); item->setData(Qt::UserRole, column); list->insertItem(next++, item); list->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
        }
    };
    QObject::connect(add, &QPushButton::clicked, &dialog, [choose, update] { choose(false); update(); });
    QObject::connect(edit, &QPushButton::clicked, &dialog, [choose, update] { choose(true); update(); });
    QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, [choose] { choose(true); });
    auto move = [list, update](int step) {
        auto items = list->selectedItems();
        std::sort(items.begin(), items.end(), [list, step](QListWidgetItem *a, QListWidgetItem *b) { return step < 0 ? list->row(a) < list->row(b) : list->row(a) > list->row(b); });
        const QSignalBlocker blocker(list);
        for (auto *item : items) {
            const int row = list->row(item), next = row + step;
            if (next < 0 || next >= list->count() || items.contains(list->item(next))) continue;
            list->takeItem(row); list->insertItem(next, item); item->setSelected(true);
        }
        list->clearSelection();
        for (auto *item : items) item->setSelected(true);
        if (!items.isEmpty()) list->setCurrentItem(items.first(), QItemSelectionModel::NoUpdate);
        update();
    };
    QObject::connect(up, &QPushButton::clicked, &dialog, [move] { move(-1); });
    QObject::connect(down, &QPushButton::clicked, &dialog, [move] { move(1); });
    auto removeSelected = [list, update] { for (auto *item : list->selectedItems()) delete item; update(); };
    QObject::connect(remove, &QPushButton::clicked, &dialog, removeSelected);
    auto copy = [list] {
        auto items = list->selectedItems();
        std::sort(items.begin(), items.end(), [list](QListWidgetItem *a, QListWidgetItem *b) { return list->row(a) < list->row(b); });
        if (items.isEmpty()) return;
        QStringList names;
        for (auto *item : items) names << item->text();
        QApplication::clipboard()->setText(names.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n"));
    };
    auto paste = [list, update] {
        const QString text = QApplication::clipboard()->text();
        if (text.size() > 64 * 1024) return;
        int next = list->selectedItems().isEmpty() ? list->count() : qMax(0, list->currentRow());
        QList<QListWidgetItem *> added;
        for (const QString &name : text.split(QLatin1Char('\n'))) for (int c = 0; c < ResultModel::ColumnCount; ++c) {
            // An empty line is no column (a Windows property slot with nothing in it has an empty title).
            if (name.trimmed().isEmpty() || ResultModel::columnTitle(c).compare(name.trimmed(), Qt::CaseInsensitive) != 0) continue;
            bool exists = false;
            for (int row = 0; row < list->count(); ++row) exists |= list->item(row)->data(Qt::UserRole).toInt() == c;
            if (!exists) {
                auto *item = new QListWidgetItem(I18n::text(ResultModel::columnTitle(c))); item->setData(Qt::UserRole, c); list->insertItem(next++, item); added << item;
            }
            break;
        }
        if (!added.isEmpty()) {
            list->clearSelection();
            for (auto *item : added) item->setSelected(true);
            list->setCurrentItem(added.first(), QItemSelectionModel::NoUpdate);
        }
        update();
    };
    auto cut = [copy, removeSelected] { copy(); removeSelected(); };
    auto bind = [&dialog, list](const QKeySequence &key, const std::function<void()> &run) {
        auto *shortcut = new QShortcut(key, list); shortcut->setContext(Qt::WidgetShortcut); QObject::connect(shortcut, &QShortcut::activated, &dialog, run);
    };
    bind(QKeySequence::Cut, cut); bind(QKeySequence::Copy, copy); bind(QKeySequence::Paste, paste); bind(QKeySequence(Qt::Key_Delete), removeSelected);
    QObject::connect(list, &QWidget::customContextMenuRequested, &dialog, [&, list](const QPoint &point) {
        auto *target = list->itemAt(point);
        if (target && !target->isSelected()) list->setCurrentItem(target, QItemSelectionModel::ClearAndSelect);
        if (!target) list->clearSelection();
        QMenu menu(&dialog); menu.setObjectName(QStringLiteral("organizeColumnsMenu"));
        auto command = [&](const QString &text, int id, const std::function<void()> &run, bool enabled = true) {
            auto *a = menu.addAction(text, &dialog, run); a->setData(id); a->setEnabled(enabled); return a;
        };
        if (target) {
            auto *defaultAction = command(QStringLiteral("&Edit..."), 1001, [edit] { edit->click(); }, edit->isEnabled());
            menu.setDefaultAction(defaultAction);
            menu.addSeparator();
            command(QStringLiteral("Move &Up"), 1004, [up] { up->click(); }, up->isEnabled()); command(QStringLiteral("&Move Down"), 1005, [down] { down->click(); }, down->isEnabled());
            menu.addSeparator();
            command(QStringLiteral("Cu&t"), 1006, cut, remove->isEnabled()); command(QStringLiteral("&Copy"), 1007, copy, remove->isEnabled()); command(QStringLiteral("&Paste"), 1008, paste);
            menu.addSeparator(); command(QStringLiteral("Remo&ve"), 1003, removeSelected, remove->isEnabled());
            menu.addSeparator();
        } else {
            command(QStringLiteral("&Paste"), 1008, paste); menu.addSeparator();
        }
        command(QStringLiteral("&Add..."), 1002, [add] { add->click(); });
        menu.exec(list->viewport()->mapToGlobal(point));
    });
    QObject::connect(reset, &QPushButton::clicked, &dialog, [list, append, update] { list->clear(); for (int column : Options().columns) append(column); list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect); update(); });
    QObject::connect(list, &QListWidget::itemSelectionChanged, &dialog, update);
    QObject::connect(list->model(), &QAbstractItemModel::rowsMoved, &dialog, update); update();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons); dialog.resize(430, 500);
    if (dialog.exec() != QDialog::Accepted) return {};
    if (accepted) *accepted = true;
    QList<int> chosen;
    for (int row = 0; row < list->count(); ++row) chosen << list->item(row)->data(Qt::UserRole).toInt();
    return chosen;
}

}  // namespace Choices
