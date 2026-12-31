#include "i18n.h"
#include "bookmarkeditor.h"
#include "tooltips.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "choices.h"
#include "resultmodel.h"
#include "spoken.h"

namespace {
QString columnsText(const QList<int> &columns) {
    QStringList names;
    for (int c : columns) names << ResultModel::columnTitle(c);
    return names.join(QLatin1Char(';'));
}
}  // namespace

BookmarkEditor::BookmarkEditor(const Bookmark &start, const QStringList &filters, const QList<int> &columns, QWidget *parent)
    : QDialog(parent), m_start(start) {
    setWindowTitle(QStringLiteral("New Bookmark"));
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_name = new QLineEdit(start.folder.isEmpty() ? start.name : start.folder + QLatin1Char('/') + start.name);
    m_name->setToolTip(I18n::text("Folder/Name puts the bookmark in a folder"));
    form->addRow(I18n::text("&Name:"), m_name);
    m_iconLabel = new QLabel;
    m_iconLabel->setFixedSize(22, 22);
    auto *pick = new QPushButton(I18n::text("Select..."));
    setSpokenName(pick, QStringLiteral("Icon:"), QStringLiteral("Select..."));
    auto *iconRow = new QHBoxLayout;
    iconRow->addWidget(m_iconLabel);
    iconRow->addWidget(pick);
    iconRow->addStretch(1);
    form->addRow(I18n::text("Icon:"), iconRow);
    setIcon(start.icon);
    connect(pick, &QPushButton::clicked, this, &BookmarkEditor::chooseIcon);
    const char *titles[9] = {"Match &case:", "Match &diacritics:", "Match &whole word:", "Match &path:", "M&atch prefix:", "Matc&h suffix:", "I&gnore punctuation:", "Ign&ore whitespace:", "Regular e&xpressions:"};
    // Our order of the nine (case, whole word, path, regex, diacritics, prefix, suffix, punctuation, white-space) against the order shown.
    const int shown[9] = {0, 4, 1, 2, 5, 6, 7, 8, 3};
    for (int row = 0; row < 9; ++row) {
        auto *box = new QComboBox;
        box->addItems({QStringLiteral("(No change)"), QStringLiteral("Enabled"), QStringLiteral("Disabled")});
        const int mode = start.modes[shown[row]];
        box->setCurrentIndex(mode < 0 ? 0 : (mode == 1 ? 1 : 2));
        m_modes[shown[row]] = box;
        form->addRow(QString::fromLatin1(titles[row]), box);
    }
    m_searchKind = new QComboBox;
    m_searchKind->addItems({QStringLiteral("(No change)"), QStringLiteral("Custom")});
    m_search = new QLineEdit(start.state.query);
    setSpokenName(m_search, QStringLiteral("&Search:"));
    m_searchKind->setCurrentIndex(start.state.query.isEmpty() ? 0 : 1);
    auto *searchRow = new QHBoxLayout;
    searchRow->addWidget(m_searchKind);
    searchRow->addWidget(m_search, 1);
    auto *labelsearchKind = new QLabel(I18n::text("&Search:")); labelsearchKind->setBuddy(m_searchKind);
    form->addRow(labelsearchKind, searchRow);
    m_filter = new QComboBox;
    m_filter->addItem(I18n::text("(No change)"), QString());
    for (const QString &f : filters) m_filter->addItem(f, f);
    m_filter->setCurrentIndex(qMax(0, m_filter->findData(start.filterName)));
    form->addRow(I18n::text("&Filter:"), m_filter);
    m_columnList = start.columns;
    m_columns = new QComboBox;
    m_columns->addItem(I18n::text("(No change)"));
    m_columns->addItem(columnsText(columns), QVariant::fromValue(columns));
    if (!start.columns.isEmpty() && start.columns != columns) m_columns->addItem(columnsText(start.columns), QVariant::fromValue(start.columns));
    m_columns->setCurrentIndex(start.columns.isEmpty() ? 0 : m_columns->count() - 1);
    auto *selectColumns = new QPushButton(I18n::text("Select..."));
    auto *columnsRow = new QHBoxLayout;
    columnsRow->addWidget(m_columns, 1);
    columnsRow->addWidget(selectColumns);
    auto *labelcolumns = new QLabel(I18n::text("Col&umns:")); labelcolumns->setBuddy(m_columns);
    form->addRow(labelcolumns, columnsRow);
    connect(selectColumns, &QPushButton::clicked, this, &BookmarkEditor::chooseColumns);
    m_sort = new QComboBox;
    Choices::fillSort(m_sort);
    Choices::selectSort(m_sort, start.sortColumn);
    m_order = new QComboBox;
    m_order->addItems({QStringLiteral("Ascending"), QStringLiteral("Descending")});
    setSpokenName(m_order, QStringLiteral("Sort order"));
    m_order->setCurrentIndex(start.sortOrder == Qt::DescendingOrder ? 1 : 0);
    m_order->setEnabled(m_sort->currentData().toInt() >= 0);
    connect(m_sort, &QComboBox::activated, this, [this](int) {
        if (m_sort->currentData().toInt() == -2) {
            const int column = Choices::sortColumnOf(this, m_sort);
            if (column >= 0) Choices::selectSort(m_sort, column);
            else m_sort->setCurrentIndex(0);
        }
        m_order->setEnabled(m_sort->currentData().toInt() >= 0);
    });
    auto *sortRow = new QHBoxLayout;
    sortRow->addWidget(m_sort, 1);
    sortRow->addWidget(m_order);
    auto *labelsort = new QLabel(I18n::text("Sor&t:")); labelsort->setBuddy(m_sort);
    form->addRow(labelsort, sortRow);
    m_view = new QComboBox;
    Choices::fillView(m_view);
    m_view->setCurrentIndex(qMax(0, m_view->findData(start.view)));
    form->addRow(I18n::text("&View:"), m_view);
    m_index = new QComboBox;
    m_index->addItems({QStringLiteral("(No change)"), QStringLiteral("Local database"), QStringLiteral("File List"), QStringLiteral("ETP Server")});
    m_index->setCurrentIndex(start.etp ? 3 : start.fileList.isEmpty() ? (start.fileListLocal ? 1 : 0) : 2);
    form->addRow(I18n::text("&Index:"), m_index);
    m_fileList = new QLineEdit(start.fileList);
    m_browse = new QPushButton(I18n::text("&Browse..."));
    auto *listRow = new QHBoxLayout;
    listRow->addWidget(m_fileList, 1);
    listRow->addWidget(m_browse);
    auto *labelfileList = new QLabel(I18n::text("File &list:")); labelfileList->setBuddy(m_fileList);
    form->addRow(labelfileList, listRow);
    connect(m_browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("File list"), QString(), QStringLiteral("File lists (*.efu *.txt);;All files (*)"));
        if (!path.isEmpty()) m_fileList->setText(path);
    });
    m_etpHost = new QLineEdit(start.etpHost); m_etpHost->setObjectName(QStringLiteral("bookmarkEtpHost"));
    form->addRow(I18n::text("&ETP server:"), m_etpHost);
    m_linkType = new QComboBox; m_linkType->setObjectName(QStringLiteral("bookmarkLinkType"));
    m_linkType->addItems({QStringLiteral("C:"), QStringLiteral("\\\\Server\\C"), QStringLiteral("\\\\Server\\C$"), QStringLiteral("ftp://host/C:")});
    m_linkType->setCurrentIndex(start.linkType);
    form->addRow(I18n::text("Link t&ype:"), m_linkType);
    m_macro = new QLineEdit(start.macro);
    m_macro->setToolTip(I18n::text("A word: typing word: in the search box stands for this bookmark's search"));
    form->addRow(I18n::text("&Macro:"), m_macro);
    m_key = new QKeySequenceEdit(QKeySequence::fromString(start.key, QKeySequence::PortableText));
    m_key->setMaximumSequenceLength(1);
    setSpokenName(m_key, QStringLiteral("&Keyboard shortcut:"));
    form->addRow(I18n::text("&Keyboard shortcut:"), m_key);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);
    for (QLineEdit *e : {m_name, m_fileList, m_etpHost}) connect(e, &QLineEdit::textChanged, this, [this] { updateOk(); });
    connect(m_index, &QComboBox::currentIndexChanged, this, [this] { updateOk(); });
    connect(m_searchKind, &QComboBox::currentIndexChanged, this, [this](int i) { m_search->setEnabled(i == 1); });
    m_search->setEnabled(m_searchKind->currentIndex() == 1);
    auto tip = [](QWidget *widget, const QString &key, int id, const QString &text) { Tooltips::set(widget, text, QStringLiteral("bookmark/") + key, id); };
    tip(m_name, QStringLiteral("name"), 1000, QStringLiteral("Name this bookmark. Folder/Name places it inside a bookmark folder."));
    tip(pick, QStringLiteral("icon"), 1107, QStringLiteral("Choose an icon for this bookmark."));
    const int modeIds[] = {1045,1049,1051,1061,1047,1053,1055,1057,1059};
    const char *ruleNames[] = {"case", "whole-word", "path", "regular-expression", "diacritics", "prefix", "suffix", "punctuation", "whitespace"};
    for (int at = 0; at < 9; ++at) tip(m_modes[at], QStringLiteral("mode%1").arg(at), modeIds[at], QStringLiteral("Keep, enable, or disable %1 matching when this bookmark is opened.").arg(QString::fromLatin1(ruleNames[at])));
    tip(m_searchKind, QStringLiteral("searchMode"), 1063, QStringLiteral("Choose whether this bookmark supplies custom search text."));
    tip(m_search, QStringLiteral("search"), 1013, QStringLiteral("Use this search when the bookmark opens. An empty value leaves the current search unchanged."));
    tip(m_filter, QStringLiteral("filter"), 1026, QStringLiteral("Optionally apply this filter when opening the bookmark."));
    tip(m_columns, QStringLiteral("columns"), 1042, QStringLiteral("Optionally restore this column set when opening the bookmark."));
    tip(selectColumns, QStringLiteral("selectColumns"), 1043, QStringLiteral("Choose columns and their display order."));
    tip(m_sort, QStringLiteral("sort"), 1012, QStringLiteral("Optionally sort by this property when the bookmark opens."));
    tip(m_order, QStringLiteral("sortOrder"), 1039, QStringLiteral("Choose the ascending or descending order for this bookmark's sort."));
    tip(m_view, QStringLiteral("view"), 1028, QStringLiteral("Optionally restore details or a thumbnail size when the bookmark opens."));
    tip(m_index, QStringLiteral("index"), 1040, QStringLiteral("Keep the current index, switch to the local database, open a file list or connect to an ETP server."));
    tip(m_etpHost, QStringLiteral("etpHost"), 1020, QStringLiteral("The ETP server hostname and optional port. Credentials are requested when connecting and are not stored in bookmarks."));
    tip(m_linkType, QStringLiteral("linkType"), 1022, QStringLiteral("FTP links are supported. Drive and network-share choices are preserved for native transfer but cannot currently be opened here."));
    tip(m_fileList, QStringLiteral("fileList"), 1017, QStringLiteral("Open this file list when applying the bookmark."));
    tip(m_browse, QStringLiteral("browseFileList"), 1018, QStringLiteral("Choose an EFU file list."));
    tip(m_macro, QStringLiteral("macro"), 1023, QStringLiteral("Type this word followed by a colon in the search field to expand the bookmark's search. Leave empty for no macro."));
    tip(m_key, QStringLiteral("shortcut"), 1024, QStringLiteral("Record a keyboard shortcut for opening this bookmark."));
    updateOk();
}

// The name is needed, and a file list when that is the index.
void BookmarkEditor::updateOk() {
    const bool list = m_index->currentIndex() == 2;
    m_fileList->setEnabled(list);
    m_browse->setEnabled(list);
    m_etpHost->setEnabled(m_index->currentIndex() == 3);
    m_linkType->setEnabled(m_index->currentIndex() == 3);
    m_ok->setEnabled(okEnabled());
}

bool BookmarkEditor::okEnabled() const { return !m_name->text().trimmed().isEmpty() && (m_index->currentIndex() != 2 || !m_fileList->text().trimmed().isEmpty()) && (m_index->currentIndex() != 3 || !m_etpHost->text().trimmed().isEmpty()); }

QString BookmarkEditor::nameText() const { return m_name->text().trimmed(); }

void BookmarkEditor::setNameText(const QString &text) { m_name->setText(text); }

void BookmarkEditor::setIcon(const QString &icon) {
    m_icon = icon;
    const QIcon i = icon.isEmpty() ? QIcon::fromTheme(QStringLiteral("text-x-generic")) : (QIcon::fromTheme(icon).isNull() ? QIcon(icon) : QIcon::fromTheme(icon));
    m_iconLabel->setPixmap(i.pixmap(20, 20));
}

void BookmarkEditor::chooseIcon() {
    const QStringList common = {QString(), QStringLiteral("bookmark-new"), QStringLiteral("folder"), QStringLiteral("text-x-generic"), QStringLiteral("image-x-generic"),
                                QStringLiteral("audio-x-generic"), QStringLiteral("video-x-generic"), QStringLiteral("package-x-generic"), QStringLiteral("applications-system"),
                                QStringLiteral("starred"), QStringLiteral("emblem-favorite"), QStringLiteral("user-home")};
    bool ok = false;
    const QString chosen = QInputDialog::getItem(this, QStringLiteral("Icon"), QStringLiteral("An icon name from your icon theme, or the path of an image (empty: the default):"), common,
                                                 qMax(0, static_cast<int>(common.indexOf(m_icon))), true, &ok);
    if (ok) setIcon(chosen.trimmed());
}

void BookmarkEditor::chooseColumns() {
    const QList<int> now = m_columns->currentIndex() > 0 ? m_columns->currentData().value<QList<int>>() : m_columnList;
    const QList<int> chosen = Choices::pickColumns(this, now);
    if (chosen.isEmpty()) return;
    m_columnList = chosen;
    m_columns->addItem(columnsText(chosen), QVariant::fromValue(chosen));
    m_columns->setCurrentIndex(m_columns->count() - 1);
}

Bookmark BookmarkEditor::bookmark() const {
    Bookmark b = m_start;
    b.legacy = false;
    // Everything puts a bookmark in a folder with a backslash in its name; a slash does the same here.
    splitBookmarkPath(QString(m_name->text()).replace(QLatin1Char('\\'), QLatin1Char('/')), &b.folder, &b.name);
    b.icon = m_icon;
    for (int i = 0; i < 9; ++i) {
        const int at = m_modes[i]->currentIndex();
        b.modes[i] = at == 0 ? -1 : (at == 1 ? 1 : 0);
    }
    b.state.query = m_searchKind->currentIndex() == 1 ? m_search->text() : QString();
    b.filterName = m_filter->currentData().toString();
    b.columns = m_columns->currentIndex() > 0 ? m_columns->currentData().value<QList<int>>() : QList<int>();
    b.sortColumn = m_sort->currentData().toInt() >= 0 ? m_sort->currentData().toInt() : -1;
    b.sortOrder = m_order->currentIndex() == 1 ? Qt::DescendingOrder : Qt::AscendingOrder;
    b.view = m_view->currentData().toInt();
    b.etp = m_index->currentIndex() == 3;
    b.etpHost = m_etpHost->text().trimmed();
    b.linkType = m_linkType->currentIndex();
    b.fileListLocal = m_index->currentIndex() == 1;
    b.fileList = m_index->currentIndex() == 2 ? m_fileList->text().trimmed() : QString();
    b.macro = m_macro->text().trimmed();
    b.key = m_key->keySequence().toString(QKeySequence::PortableText);
    return b;
}
