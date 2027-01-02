#include "behavior.h"
#include "i18n.h"
#include "omissionsdialog.h"
#include "tooltips.h"
#include "importer.h"
#include "spoken.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QShortcut>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <limits>

namespace {

enum Role { TextRole = Qt::UserRole, KindRole, ScopeRole, AddedRole };

// Sorts the Date Added column by the time, not by the words.
class RuleItem : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override {
        const int column = treeWidget() ? treeWidget()->sortColumn() : 0;
        if (column == 2) return data(0, AddedRole).toLongLong() < other.data(0, AddedRole).toLongLong();
        return text(column).compare(other.text(column), Qt::CaseInsensitive) < 0;
    }
};

Omission ruleOf(const QTreeWidgetItem *item) {
    Omission o;
    o.text = item->data(0, TextRole).toString();
    o.kind = item->data(0, KindRole).toInt();
    o.scope = item->data(0, ScopeRole).toInt();
    o.added = item->data(0, AddedRole).toLongLong();
    o.disabled = item->checkState(0) != Qt::Checked;
    return o;
}

void fillItem(QTreeWidgetItem *item, const Omission &o) {
    item->setData(0, TextRole, o.text);
    item->setData(0, KindRole, o.kind);
    item->setData(0, ScopeRole, o.scope);
    item->setData(0, AddedRole, o.added);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(0, o.disabled ? Qt::Unchecked : Qt::Checked);
    item->setText(0, o.kind == Omission::Extension ? QStringLiteral(".%1").arg(o.text.startsWith(QLatin1Char('.')) ? o.text.mid(1) : o.text) : o.text);
    item->setText(1, OmissionsDialog::typeName(o));
    item->setText(2, QLocale().toString(QDateTime::fromSecsSinceEpoch(o.added), Behavior::systemDateTimeFormat()));
    item->setToolTip(0, Tooltips::plain(OmissionsDialog::label(o)));
}

QString csvField(QString text) {
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

}  // namespace

QString OmissionsDialog::label(const Omission &o) {
    switch (o.kind) {
    case Omission::Extension: return QStringLiteral("Extension: .%1").arg(o.text.startsWith(QLatin1Char('.')) ? o.text.mid(1) : o.text);
    case Omission::Pattern: return QStringLiteral("Pattern: %1").arg(o.text);
    case Omission::Filter: return QStringLiteral("%1: %2").arg(typeName(o), o.text);
    default: return QStringLiteral("Path: %1").arg(o.text);
    }
}

QString OmissionsDialog::typeName(const Omission &o) {
    switch (o.kind) {
    case Omission::Extension: return QStringLiteral("Extension");
    case Omission::Pattern: return QStringLiteral("Pattern");
    case Omission::Filter: return o.scope == Omission::Folders ? QStringLiteral("Folder Filter") : o.scope == Omission::Files ? QStringLiteral("File Filter") : QStringLiteral("File and Folder Filter");
    case Omission::FolderPath: return QStringLiteral("Folder Filename");
    case Omission::FilePath: return QStringLiteral("File Filename");
    default: return QStringLiteral("Path");
    }
}

bool OmissionsDialog::askFilter(QWidget *parent, Omission *o, const QString &title) {
    QDialog dialog(parent);
    dialog.setWindowTitle(title.isEmpty() ? QStringLiteral("Add Omit Result Filter") : title);
    auto *label = new QLabel(I18n::text("&Filter:"));
    auto *text = new QLineEdit(o->text);
    text->setObjectName(QStringLiteral("omitFilter"));
    label->setBuddy(text);
    auto *both = new QRadioButton(I18n::text("Omit files &and folders"));
    auto *folders = new QRadioButton(I18n::text("&Omit folders"));
    auto *files = new QRadioButton(I18n::text("Omit fil&es"));
    both->setObjectName(QStringLiteral("omitBoth")); folders->setObjectName(QStringLiteral("omitFolders")); files->setObjectName(QStringLiteral("omitFiles"));
    (o->kind == Omission::Filter && o->scope == Omission::FilesAndFolders ? both : o->kind == Omission::Filter && o->scope == Omission::Folders ? folders : files)->setChecked(true);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton *ok = box->button(QDialogButtonBox::Ok);
    auto gate = [text, ok] {
        // A stray group mark in a filter could end the group the search is wrapped in.
        ok->setEnabled(Omission::filterUsable(text->text()));
    };
    connect(text, &QLineEdit::textChanged, &dialog, gate);
    gate();
    connect(box, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    for (QWidget *w : QList<QWidget *>{label, text, both, folders, files}) layout->addWidget(w);
    layout->addWidget(box);
    dialog.resize(420, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted) return false;
    o->kind = Omission::Filter;
    o->text = text->text().trimmed();
    o->scope = both->isChecked() ? Omission::FilesAndFolders : folders->isChecked() ? Omission::Folders : Omission::Files;
    return true;
}

OmissionsDialog::OmissionsDialog(const QList<Omission> &omissions, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Organize Result Omissions"));
    resize(640, 400);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("omissionSearch"));
    addClearButton(m_search);
    auto *searchLabel = new QLabel(I18n::text("&Search:"));
    searchLabel->setBuddy(m_search);
    m_list = new QTreeWidget;
    setSpokenName(m_list, QStringLiteral("Omissions"));
    m_list->setColumnCount(3);
    m_list->setHeaderLabels({I18n::text("Filename"), I18n::text("Type"), I18n::text("Date Added")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(0, Qt::AscendingOrder);
    for (const Omission &o : omissions) add(o);
    auto *folder = new QPushButton(I18n::text("Add &Folder..."));
    auto *file = new QPushButton(I18n::text("A&dd File(s)..."));
    auto *extension = new QPushButton(I18n::text("Add Ex&tension..."));
    auto *pattern = new QPushButton(I18n::text("Add Fi&lter..."));
    auto *remove = new QPushButton(I18n::text("Remo&ve"));
    auto *removeAll = new QPushButton(I18n::text("&Remove All"));
    auto *edit = new QPushButton(I18n::text("&Edit..."));
    auto *import = new QPushButton(I18n::text("&Import..."));
    auto *exportButton = new QPushButton(I18n::text("E&xport..."));
    Tooltips::set(edit, QStringLiteral("Change the selected omission rule."), QStringLiteral("omissions/edit"), 1004);
    Tooltips::set(import, QStringLiteral("Add the omission rules of a CSV file. Rules already listed are skipped."), QStringLiteral("omissions/import"), 1014);
    Tooltips::set(exportButton, QStringLiteral("Save the omission rules in this list to a CSV file."), QStringLiteral("omissions/export"), 1015);
    Tooltips::set(folder, QStringLiteral("Add a folder to the omitted paths, including its descendants."), QStringLiteral("omissions/folder"), 1005);
    Tooltips::set(file, QStringLiteral("Choose one or more files to omit from results."), QStringLiteral("omissions/file"), 1006);
    Tooltips::set(pattern, QStringLiteral("Add a search filter, such as ext:tmp, that leaves out the files, the folders or both that it finds."), QStringLiteral("omissions/pattern"), 1007);
    Tooltips::set(remove, QStringLiteral("Remove the selected omission rules from the list."), QStringLiteral("omissions/remove"), 1012);
    Tooltips::set(removeAll, QStringLiteral("Clear every omission rule in this list."), QStringLiteral("omissions/removeAll"), 1013);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &needle) {
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_list->topLevelItem(i);
            bool hit = needle.isEmpty();
            for (int c = 0; c < 3 && !hit; ++c) hit = item->text(c).contains(needle, Qt::CaseInsensitive);
            item->setHidden(!hit);
            if (!hit) item->setSelected(false);
        }
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Omit a folder"));
        if (!dir.isEmpty()) add({Omission::FolderPath, dir});
    });
    connect(file, &QPushButton::clicked, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, QStringLiteral("Open"));
        for (const QString &path : paths) add({Omission::FilePath, path});
    });
    connect(extension, &QPushButton::clicked, this, [this] {
        const QString ext = QInputDialog::getText(this, QStringLiteral("Omit an extension"), QStringLiteral("Extension (without the dot):")).trimmed();
        if (!ext.isEmpty()) add({Omission::Extension, ext});
    });
    connect(pattern, &QPushButton::clicked, this, [this] {
        Omission o;
        if (askFilter(this, &o)) add(o);
    });
    connect(edit, &QPushButton::clicked, this, [this] {
        const QList<QTreeWidgetItem *> chosen = m_list->selectedItems();
        if (chosen.size() != 1) return;
        QTreeWidgetItem *item = chosen.first();
        Omission o = ruleOf(item);
        if (o.kind == Omission::Filter) {
            if (askFilter(this, &o, QStringLiteral("Edit Omit Result Filter"))) replace(item, o);
            return;
        }
        const QString title = o.kind == Omission::Extension ? QStringLiteral("Edit extension") : o.kind == Omission::Pattern ? QStringLiteral("Edit pattern") : QStringLiteral("Edit path");
        QString text = QInputDialog::getText(this, title, QStringLiteral("Omit:"), QLineEdit::Normal, o.text);
        if (o.kind != Omission::FilePath && o.kind != Omission::FolderPath) text = text.trimmed();
        if (!text.isEmpty()) { o.text = text; replace(item, o); }
    });
    connect(import, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, windowTitle(), QString(), QStringLiteral("CSV (*.csv);;All files (*)"));
        if (path.isEmpty()) return;
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly)) { QMessageBox::warning(this, windowTitle(), in.errorString()); return; }
        QString error;
        importCsv(in.read(Importer::BookmarkCsvMaxBytes + 1), &error);
        if (!error.isEmpty()) QMessageBox::warning(this, windowTitle(), error);
    });
    connect(exportButton, &QPushButton::clicked, this, [this] {
        QString error;
        const QByteArray csv = exportCsv(&error);
        if (!error.isEmpty()) { QMessageBox::warning(this, windowTitle(), error); return; }
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Result Omissions"), QStringLiteral("Omissions.csv"), QStringLiteral("CSV (*.csv)"));
        if (path.isEmpty()) return;
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || out.write(csv) != csv.size() || !out.commit())
            QMessageBox::warning(this, windowTitle(), out.errorString());
    });
    connect(remove, &QPushButton::clicked, this, [this] { qDeleteAll(m_list->selectedItems()); });
    connect(removeAll, &QPushButton::clicked, this, &OmissionsDialog::removeAll);
    auto *side = new QVBoxLayout;
    for (QPushButton *b : {folder, file, pattern}) side->addWidget(b);
    side->addSpacing(16);
    side->addWidget(edit);
    side->addWidget(remove);
    side->addSpacing(16);
    for (QPushButton *b : {import, exportButton, removeAll}) side->addWidget(b);
    side->addSpacing(16);
    side->addWidget(extension);
    auto *enable = new QAction(QStringLiteral("E&nable"), m_list);
    auto *disable = new QAction(QStringLiteral("D&isable"), m_list);
    enable->setObjectName(QStringLiteral("enableOmission"));
    disable->setObjectName(QStringLiteral("disableOmission"));
    auto route = [this](QPushButton *button) {
        auto *action = new QAction(button->text(), m_list);
        connect(action, &QAction::triggered, button, &QPushButton::click);
        return action;
    };
    auto *editAction = route(edit);
    auto *cut = new QAction(QStringLiteral("Cu&t"), m_list);
    auto *copy = new QAction(QStringLiteral("&Copy"), m_list);
    auto *paste = new QAction(QStringLiteral("&Paste"), m_list);
    auto *removeAction = route(remove);
    auto separator = [this] { auto *action = new QAction(m_list); action->setSeparator(true); return action; };
    m_list->addActions({editAction, enable, disable, separator(), cut, copy, paste, separator(), removeAction,
                        separator(), route(folder), route(file), route(pattern)});
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QTreeWidget::customContextMenuRequested, this, [this, editAction](const QPoint &point) {
        QMenu menu(this);
        menu.addActions(m_list->actions());
        menu.setDefaultAction(editAction);
        menu.exec(m_list->viewport()->mapToGlobal(point));
    });
    const QString clipboardType = QStringLiteral("application/x-everywhere-omissions-csv");
    auto copySelection = [this, clipboardType](bool cutting) {
        QList<Omission> rows;
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            const auto *item = m_list->topLevelItem(i);
            if (!item->isSelected() || item->isHidden()) continue;
            rows.append(ruleOf(item));
        }
        if (rows.isEmpty()) return;
        OmissionsDialog transfer(rows);
        QString error;
        const QByteArray bytes = transfer.exportCsv(&error);
        if (!error.isEmpty() || bytes.size() > Importer::BookmarkCsvMaxBytes) {
            QMessageBox::warning(this, windowTitle(), error.isEmpty() ? I18n::text("This is too large for the clipboard.") : error);
            return;
        }
        auto *mime = new QMimeData;
        mime->setData(clipboardType, bytes); mime->setText(QString::fromUtf8(bytes));
        QApplication::clipboard()->setMimeData(mime);
        if (cutting) qDeleteAll(m_list->selectedItems());
    };
    connect(copy, &QAction::triggered, this, [copySelection] { copySelection(false); });
    connect(cut, &QAction::triggered, this, [copySelection] { copySelection(true); });
    connect(paste, &QAction::triggered, this, [this, clipboardType] {
        const auto *mime = QApplication::clipboard()->mimeData();
        if (!mime || !mime->hasFormat(clipboardType)) return;
        QString error;
        importCsv(mime->data(clipboardType), &error);
        if (!error.isEmpty()) QMessageBox::warning(this, windowTitle(), error);
    });
    for (const auto &binding : {qMakePair(QKeySequence(Qt::CTRL | Qt::Key_X), cut), qMakePair(QKeySequence(Qt::CTRL | Qt::Key_C), copy),
                                qMakePair(QKeySequence(Qt::CTRL | Qt::Key_V), paste), qMakePair(QKeySequence(Qt::Key_Delete), removeAction)}) {
        auto *shortcut = new QShortcut(binding.first, m_list);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, binding.second, [action = binding.second] { if (action->isEnabled()) action->trigger(); });
    }
    connect(enable, &QAction::triggered, this, [this] {
        for (QTreeWidgetItem *item : m_list->selectedItems()) item->setCheckState(0, Qt::Checked);
    });
    connect(disable, &QAction::triggered, this, [this] {
        for (QTreeWidgetItem *item : m_list->selectedItems()) item->setCheckState(0, Qt::Unchecked);
    });
    auto updateActions = [this, edit, remove, removeAll, exportButton, enable, disable, editAction, cut, copy, paste, removeAction, clipboardType] {
        edit->setEnabled(m_list->selectedItems().size() == 1);
        remove->setEnabled(!m_list->selectedItems().isEmpty());
        exportButton->setEnabled(m_list->topLevelItemCount() > 0);
        removeAll->setEnabled(m_list->topLevelItemCount() > 0);
        editAction->setEnabled(edit->isEnabled()); removeAction->setEnabled(remove->isEnabled());
        cut->setEnabled(remove->isEnabled()); copy->setEnabled(remove->isEnabled());
        const auto *mime = QApplication::clipboard()->mimeData();
        paste->setEnabled(mime && mime->hasFormat(clipboardType));
        bool canEnable = false, canDisable = false;
        for (const QTreeWidgetItem *item : m_list->selectedItems()) {
            canEnable |= item->checkState(0) != Qt::Checked;
            canDisable |= item->checkState(0) == Qt::Checked;
        }
        enable->setEnabled(canEnable);
        disable->setEnabled(canDisable);
    };
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, updateActions);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, updateActions);
    connect(m_search, &QLineEdit::textChanged, this, updateActions);
    connect(m_list->model(), &QAbstractItemModel::rowsInserted, this, updateActions);
    connect(m_list->model(), &QAbstractItemModel::rowsRemoved, this, updateActions);
    connect(m_list->model(), &QAbstractItemModel::modelReset, this, updateActions);
    connect(m_list, &QTreeWidget::itemChanged, this, [updateActions](QTreeWidgetItem *, int column) {
        if (column == 0) updateActions();
    });
    updateActions();
    side->addStretch(1);
    auto *top = new QHBoxLayout;
    top->addWidget(searchLabel);
    top->addWidget(m_search, 1);
    auto *body = new QHBoxLayout;
    body->addWidget(m_list, 1);
    body->addLayout(side);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addLayout(body, 1);
    layout->addWidget(buttons);
}

void OmissionsDialog::add(const Omission &rule) {
    Omission o = rule;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i)
        if (ruleOf(m_list->topLevelItem(i)) == o) return;
    if (!o.added) o.added = QDateTime::currentSecsSinceEpoch();
    auto *item = new RuleItem;
    fillItem(item, o);
    m_list->addTopLevelItem(item);
    item->setHidden(!m_search->text().isEmpty() && !item->text(0).contains(m_search->text(), Qt::CaseInsensitive) && !item->text(1).contains(m_search->text(), Qt::CaseInsensitive) &&
                    !item->text(2).contains(m_search->text(), Qt::CaseInsensitive));
}

void OmissionsDialog::removeAll() { m_list->clear(); }

void OmissionsDialog::replace(QTreeWidgetItem *item, const Omission &o) {
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *other = m_list->topLevelItem(i);
        if (other != item && ruleOf(other) == o) return;
    }
    Omission next = o;
    next.added = ruleOf(item).added;
    fillItem(item, next);
}

QByteArray OmissionsDialog::exportCsv(QString *error) const {
    if (error) error->clear();
    QByteArray out = "Filename,Type,Date Added,Disabled\r\n";
    for (const Omission &o : omissions()) {
        int type = 3;
        QString text = o.text;
        if (o.kind == Omission::FolderPath) type = 1;
        else if (o.kind == Omission::FilePath) type = 2;
        else if (o.kind == Omission::Filter) type = o.scope == Omission::Folders ? 4 : o.scope == Omission::Files ? 5 : 3;
        else {
            // E1's extra rule kinds have no native type; export their equivalent positive search.
            Omission active = o;
            active.disabled = false;
            const QString term = active.term();
            if (term.isEmpty()) {
                if (error) *error = QStringLiteral("An omission rule cannot be represented as a native search filter. Edit it before exporting.");
                return {};
            }
            if (o.kind == Omission::Pattern && term.contains(QLatin1String("wildcards:"))) text = QStringLiteral("<wildcards:path:\"%1\" | wildcards:path:\"%1/**\">").arg(o.text.trimmed());
            else text = term.mid(1);
        }
        constexpr qint64 epoch = 11644473600LL;
        constexpr quint64 ticks = 10000000;
        const qint64 seconds = o.added ? o.added : QDateTime::currentSecsSinceEpoch();
        if (seconds < -epoch || seconds > static_cast<qint64>(std::numeric_limits<quint64>::max() / ticks) - epoch) {
            if (error) *error = QStringLiteral("An omission date is outside the native FILETIME range.");
            return {};
        }
        out += (csvField(text) + QLatin1Char(',') + QString::number(type) + QLatin1Char(',') +
                QString::number(static_cast<quint64>(seconds + epoch) * ticks) + QLatin1Char(',') + (o.disabled ? QLatin1Char('1') : QLatin1Char('0'))).toUtf8() + "\r\n";
    }
    return out;
}

int OmissionsDialog::importCsv(const QByteArray &bytes, QString *error) {
    if (error) error->clear();
    if (bytes.size() > Importer::BookmarkCsvMaxBytes) {
        if (error) *error = QStringLiteral("The omissions CSV exceeds the 4 MiB import limit.");
        return 0;
    }
    bool complete = false;
    QList<QStringList> rows = Importer::parseCsv(bytes, &complete);
    if (!complete || rows.isEmpty()) {
        if (error) *error = QStringLiteral("The omissions CSV is empty or has an unfinished quoted field.");
        return 0;
    }
    const QStringList header = rows.takeFirst();
    auto column = [&header](const QString &name) {
        for (int i = 0; i < header.size(); ++i) if (header[i].trimmed().compare(name, Qt::CaseInsensitive) == 0) return i;
        return -1;
    };
    const int name = column(QStringLiteral("Filename")), type = column(QStringLiteral("Type")), scope = column(QStringLiteral("Scope")),
              date = column(QStringLiteral("Date Added")), disabled = column(QStringLiteral("Disabled"));
    if (name < 0) {
        if (error) *error = QStringLiteral("The omissions CSV must contain a Filename column.");
        return 0;
    }
    QList<Omission> parsed;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (int i = 0; i < rows.size(); ++i) {
        const QStringList &row = rows[i];
        Omission o;
        o.text = row.value(name);
        if (o.text.isEmpty()) continue;
        const QString kind = type >= 0 ? row.value(type).trimmed() : QString();
        const QString word = kind.toLower();
        bool numeric = false;
        const int code = kind.toInt(&numeric);
        const bool legacy = type < 0 || scope >= 0 || (!kind.isEmpty() && !numeric);
        auto fail = [&](const QString &why) {
            if (error) *error = QStringLiteral("Omissions CSV row %1: %2").arg(i + 2).arg(why);
            return 0;
        };
        o.added = now;
        if (legacy) {
            if (word == QLatin1String("extension")) o.kind = Omission::Extension;
            else if (word == QLatin1String("pattern")) o.kind = Omission::Pattern;
            else if (word == QLatin1String("filter")) o.kind = Omission::Filter;
            else if (!word.isEmpty() && word != QLatin1String("path")) return fail(QStringLiteral("unknown legacy rule type."));
            o.text = o.text.trimmed();
            if (o.text.isEmpty()) continue;
            const QString where = scope >= 0 ? row.value(scope).trimmed().toLower() : QString();
            if (o.kind == Omission::Filter) {
                if (where == QLatin1String("folders")) o.scope = Omission::Folders;
                else if (where == QLatin1String("files")) o.scope = Omission::Files;
                else if (!where.isEmpty() && where != QLatin1String("all")) return fail(QStringLiteral("unknown legacy filter scope."));
            }
            if (date >= 0 && !row.value(date).trimmed().isEmpty()) {
                bool ok = false;
                o.added = row.value(date).trimmed().toLongLong(&ok);
                if (!ok) return fail(QStringLiteral("invalid legacy date."));
            }
        } else {
            if (!numeric && !kind.isEmpty()) return fail(QStringLiteral("invalid native rule type."));
            switch (code) {
            case 1: o.kind = Omission::FolderPath; break;
            case 2: o.kind = Omission::FilePath; break;
            case 0: case 3: o.kind = Omission::Filter; break;  // E0 normalizes an imported 0 to 3.
            case 4: o.kind = Omission::Filter; o.scope = Omission::Folders; break;
            case 5: o.kind = Omission::Filter; o.scope = Omission::Files; break;
            default: return fail(QStringLiteral("unsupported native rule type."));
            }
            // Native import assigns a new Date Added, even when the CSV supplies an older FILETIME.
        }
        const QString state = disabled >= 0 ? row.value(disabled).trimmed() : QString();
        if (state == QLatin1String("1")) o.disabled = true;
        else if (!state.isEmpty() && state != QLatin1String("0")) return fail(QStringLiteral("Disabled must be 0 or 1."));
        parsed.append(o);
    }
    const int before = m_list->topLevelItemCount();
    for (const Omission &o : parsed) add(o);
    return m_list->topLevelItemCount() - before;
}

QList<Omission> OmissionsDialog::omissions() const {
    QList<Omission> out;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) out.append(ruleOf(m_list->topLevelItem(i)));
    return out;
}
