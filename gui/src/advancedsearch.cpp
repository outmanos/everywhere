#include "behavior.h"
#include "i18n.h"
#include "advancedsearch.h"
#include "tooltips.h"
#include "spoken.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QVBoxLayout>

namespace AdvancedSearch {
namespace {
// The modifiers of a part, in front of it: `<case:wholeword: ...>` makes them hold for that part only.
QString withMods(const QString &expr, const Mods &m) {
    QString prefix;
    if (m.matchCase) prefix += QStringLiteral("case:");
    if (m.diacritics) prefix += QStringLiteral("diacritics:");
    if (m.wholeWords) prefix += QStringLiteral("wholeword:");
    if (m.path) prefix += QStringLiteral("path:");
    return prefix.isEmpty() ? expr : QLatin1Char('<') + prefix + expr + QLatin1Char('>');
}

QString quoted(const QString &s) { return QLatin1Char('"') + QString(s).replace(QLatin1Char('"'), QString()) + QLatin1Char('"'); }

QString rangeOf(const QString &name, const Range &r, const QString &unitFrom = QString(), const QString &unitTo = QString()) {
    const bool lo = r.from >= 0, hi = r.to >= 0;
    if (!lo && !hi) return {};
    if (lo && hi) return QStringLiteral("%1:%2%3..%4%5").arg(name).arg(r.from).arg(unitFrom).arg(r.to).arg(unitTo);
    return lo ? QStringLiteral("%1:>=%2%3").arg(name).arg(r.from).arg(unitFrom) : QStringLiteral("%1:<=%2%3").arg(name).arg(r.to).arg(unitTo);
}

QString dateRange(const QString &name, const DateRange &r) {
    const QString fmt = QStringLiteral("yyyy-MM-dd");
    const bool lo = r.from.isValid(), hi = r.to.isValid();
    if (!lo && !hi) return {};
    if (lo && hi) return QStringLiteral("%1:%2..%3").arg(name, r.from.toString(fmt), r.to.toString(fmt));
    return lo ? QStringLiteral("%1:>=%2").arg(name, r.from.toString(fmt)) : QStringLiteral("%1:<=%2").arg(name, r.to.toString(fmt));
}
}  // namespace

QStringList typeTerms() {
    return {QString(), QStringLiteral("file:"), QStringLiteral("ext:"), QStringLiteral("folder:"), QStringLiteral("empty:"), QStringLiteral("root:")};
}

QString build(const Fields &f) {
    QStringList parts;
    auto add = [&](const QString &s) {
        if (!s.trimmed().isEmpty()) parts << s.trimmed();
    };
    if (!f.allWords.text.trimmed().isEmpty()) add(withMods(f.allWords.text.trimmed(), f.allWords.mods));
    if (!f.phrase.text.trimmed().isEmpty()) add(withMods(quoted(f.phrase.text.trimmed()), f.phrase.mods));
    const QStringList any = f.anyWords.text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (!any.isEmpty()) add(withMods(any.size() > 1 ? QLatin1Char('<') + any.join(QLatin1Char('|')) + QLatin1Char('>') : any[0], f.anyWords.mods));
    QStringList none;
    for (const QString &w : f.noneWords.text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) none << QLatin1Char('!') + w;
    if (!none.isEmpty()) add(withMods(none.join(QLatin1Char(' ')), f.noneWords.mods));
    if (!f.content.text.trimmed().isEmpty()) {
        const QStringList names = {QStringLiteral("content:"), QStringLiteral("utf8content:"), QStringLiteral("utf16content:"), QStringLiteral("utf16becontent:"), QStringLiteral("ansicontent:")};
        add(withMods(names.value(f.contentType, names[0]) + quoted(f.content.text.trimmed()), f.content.mods));
    }
    if (!f.folder.trimmed().isEmpty()) {
        QString dir = f.folder.trimmed();
        if (f.subfolders) add(quoted(dir.endsWith(QLatin1Char('/')) ? dir : dir + QLatin1Char('/')));
        else add(QStringLiteral("parent:") + quoted(dir.size() > 1 && dir.endsWith(QLatin1Char('/')) ? dir.chopped(1) : dir));
    }
    add(rangeOf(QStringLiteral("size"), f.size, f.sizeFromUnit.toLower(), f.sizeToUnit.toLower()));
    add(dateRange(I18n::text("dm"), f.modified));
    add(dateRange(I18n::text("dc"), f.created));
    add(dateRange(I18n::text("da"), f.accessed));
    add(typeTerms().value(f.type));
    if (!f.extension.text.trimmed().isEmpty()) add(withMods(QStringLiteral("ext:") + f.extension.text.trimmed().remove(QLatin1Char('.')).replace(QLatin1Char(' '), QLatin1Char(';')), Mods{f.extension.mods.matchCase, false, false, false}));
    if (!f.attributes.isEmpty()) add(QStringLiteral("attrib:") + f.attributes);
    if (!f.regex.text.trimmed().isEmpty()) add(withMods(QStringLiteral("regex:") + quoted(f.regex.text.trimmed()), Mods{f.regex.mods.matchCase, false, false, false}));
    add(rangeOf(f.nameLengthIncludePath ? QStringLiteral("path:len") : QStringLiteral("len"), f.nameLength));
    add(rangeOf(QStringLiteral("depth"), f.depth));
    add(rangeOf(QStringLiteral("runcount"), f.runCount));
    add(dateRange(I18n::text("daterun"), f.dateRun));
    if (!f.child.text.trimmed().isEmpty()) add(withMods(QStringLiteral("child:") + quoted(f.child.text.trimmed()), Mods{f.child.mods.matchCase, f.child.mods.diacritics, f.child.mods.wholeWords, false}));
    add(rangeOf(QStringLiteral("childcount"), f.childCount));
    add(rangeOf(QStringLiteral("childfilecount"), f.childFileCount));
    add(rangeOf(QStringLiteral("childfoldercount"), f.childFolderCount));
    if (!f.duplicated.isEmpty()) add(QStringLiteral("dupe:") + f.duplicated.join(QLatin1Char(';')));
    if (!f.fileListName.text.trimmed().isEmpty()) add(withMods(QStringLiteral("filelistfilename:") + quoted(f.fileListName.text.trimmed()), Mods{f.fileListName.mods.matchCase, f.fileListName.mods.diacritics, f.fileListName.mods.wholeWords, false}));
    if (!f.includeFileList.text.isEmpty()) add(withMods(QStringLiteral("includefilelist:") + quoted(f.includeFileList.text), Mods{f.includeFileList.mods.matchCase, false, false, false}));
    add(f.groupAdditional && !f.additional.trimmed().isEmpty() ? QLatin1Char('<') + f.additional + QLatin1Char('>') : f.additional);
    return parts.join(QLatin1Char(' '));
}

}  // namespace AdvancedSearch

struct AdvancedSearchDialog::TextRow {
    QLineEdit *edit = nullptr;
    QCheckBox *matchCase = nullptr, *diacritics = nullptr, *wholeWords = nullptr, *path = nullptr;
    AdvancedSearch::Text value() const {
        AdvancedSearch::Text t;
        t.text = edit->text();
        t.mods.matchCase = matchCase && matchCase->isChecked();
        t.mods.diacritics = diacritics && diacritics->isChecked();
        t.mods.wholeWords = wholeWords && wholeWords->isChecked();
        t.mods.path = path && path->isChecked();
        return t;
    }
};

// A date that may be left out: Tab goes on from it then, which QDateEdit's own look for a next part of the date never does.
class MaybeDate : public QDateEdit {
public:
    using QDateEdit::QDateEdit;

protected:
    bool focusNextPrevChild(bool next) override {
        return date() == minimumDate() ? QAbstractSpinBox::focusNextPrevChild(next) : QDateEdit::focusNextPrevChild(next);
    }
};

// The boxes side by side, or in two lines in the languages where that is wider than the dialog.
static QGridLayout *inLines(const QList<QCheckBox *> &boxes) {
    int wide = 0;
    for (const QCheckBox *box : boxes) wide += box->sizeHint().width() + 8;
    const int perLine = static_cast<int>(wide > 680 ? (boxes.size() + 1) / 2 : boxes.size());
    auto *lines = new QGridLayout;
    for (int i = 0; i < boxes.size(); ++i) lines->addWidget(boxes[i], i / perLine, i % perLine);
    return lines;
}

AdvancedSearchDialog::AdvancedSearchDialog(const QStringList &filters, int current, QWidget *parent, const QString &query) : QDialog(parent), m_originalQuery(query) {
    setWindowTitle(QStringLiteral("Advanced Search"));
    auto *outer = new QVBoxLayout(this);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *page = new QWidget;
    auto *column = new QVBoxLayout(page);
    scroll->setWidget(page);
    outer->addWidget(scroll, 1);

    // A heading, a line to type in and the switches that go with it (those a row has).
    auto heading = [&](const QString &text) {
        auto *l = new QLabel(QStringLiteral("<b>%1</b>").arg(text));
        l->setTextFormat(Qt::RichText);
        column->addWidget(l);
        return l;
    };
    auto row = [&](const QString &label, bool matchCase, bool diacritics, bool whole, bool path) {
        auto *r = new TextRow;
        auto *lab = new QLabel(label);
        r->edit = new QLineEdit;
        lab->setBuddy(r->edit);
        column->addWidget(lab);
        column->addWidget(r->edit);
        QList<QCheckBox *> boxes;
        auto sw = [&](const QString &t, QCheckBox **slot, bool want) {
            if (want) boxes << (*slot = new QCheckBox(t));
        };
        sw(I18n::text("Match case"), &r->matchCase, matchCase);
        sw(I18n::text("Match diacritics"), &r->diacritics, diacritics);
        sw(I18n::text("Match whole words"), &r->wholeWords, whole);
        sw(I18n::text("Match path"), &r->path, path);
        QGridLayout *line = inLines(boxes);
        line->setColumnStretch(line->columnCount(), 1);
        column->addLayout(line);
        m_rows << r;
        return r;
    };
    heading(I18n::text("Filenames containing..."));
    m_allRow = row(I18n::text("&all these words:"), true, true, true, true);
    m_all = m_allRow->edit;
    m_phrase = row(I18n::text("this &exact phrase:"), true, true, true, true);
    m_any = row(I18n::text("any &of these words:"), true, true, true, true);
    m_none = row(I18n::text("&none of these words:"), true, true, true, true);
    auto *contentLabel = heading(I18n::text("A word or phrase &in the file:"));
    m_content = row(QString(), true, true, true, false);
    contentLabel->setBuddy(m_content->edit);
    setSpokenName(m_content->edit, QStringLiteral("A word or phrase &in the file:"));
    auto *type = new QHBoxLayout;
    type->addWidget(new QLabel(I18n::text("Content type:")));
    m_contentType = new QComboBox;
    m_contentType->addItems({QStringLiteral("Auto detect"), QStringLiteral("UTF-8"), QStringLiteral("UTF-16"), QStringLiteral("UTF-16 big endian"), QStringLiteral("ANSI")});
    setSpokenName(m_contentType, QStringLiteral("Content type:"));
    type->addWidget(m_contentType);
    type->addStretch(1);
    column->addLayout(type);
    auto *folderLabel = heading(I18n::text("&Located in:"));
    auto *where = new QHBoxLayout;
    m_folder = new QLineEdit;
    folderLabel->setBuddy(m_folder);
    setSpokenName(m_folder, QStringLiteral("&Located in:"));  // the heading has marks of its bold letters
    auto *browse = new QPushButton(I18n::text("Bro&wse..."));
    where->addWidget(m_folder, 1);
    where->addWidget(browse);
    column->addLayout(where);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("Select Folder"));
        if (!dir.isEmpty()) m_folder->setText(dir);
    });
    m_subfolders = new QCheckBox(I18n::text("Include subfolders"));
    m_subfolders->setChecked(true);
    column->addWidget(m_subfolders);

    auto *form = new QFormLayout;
    auto numberRange = [&](const QString &label, bool includePath = false) {
        auto *line = new QHBoxLayout;
        auto *from = new QLineEdit, *to = new QLineEdit;
        line->addWidget(from);
        line->addWidget(new QLabel(I18n::text("to")));
        line->addWidget(to);
        if (includePath) {
            m_namePath = new QCheckBox(I18n::text("Include path"));
            Tooltips::set(m_namePath, QStringLiteral("Count characters in the full path instead of only the filename."), QStringLiteral("advancedSearch/nameLength/path"), 1093);
            line->addWidget(m_namePath);
        }
        auto *caption = new QLabel(label); caption->setBuddy(from);
        setSpokenName(to, label, QStringLiteral("to"));
        form->addRow(caption, line);
        m_rangeBoxes << from << to;
    };
    auto dateRange = [&](const QString &label) {
        auto *line = new QHBoxLayout;
        QDateEdit *pair[2];
        for (QDateEdit *&d : pair) {
            d = new MaybeDate(QDate(1970, 1, 1));
            d->setMinimumDate(QDate(1970, 1, 1));
            d->setSpecialValueText(QStringLiteral(" "));  // the earliest date means "not set"
            d->setDisplayFormat(Behavior::systemDateFormat());
            d->setCalendarPopup(true);
        }
        line->addWidget(pair[0]);
        line->addWidget(new QLabel(I18n::text("to")));
        line->addWidget(pair[1]);
        auto *caption = new QLabel(label); caption->setBuddy(pair[0]);
        setSpokenName(pair[1], label, QStringLiteral("to"));
        form->addRow(caption, line);
        m_dates << pair[0] << pair[1];
    };
    // Size: a number and a unit at each end.
    {
        auto *line = new QHBoxLayout;
        m_sizeFrom = new QLineEdit;
        m_sizeTo = new QLineEdit;
        m_sizeFromUnit = new QComboBox;
        m_sizeToUnit = new QComboBox;
        for (QComboBox *u : {m_sizeFromUnit, m_sizeToUnit}) {
            u->addItems({QStringLiteral("B"), QStringLiteral("KB"), QStringLiteral("MB"), QStringLiteral("GB"), QStringLiteral("TB")});
            u->setCurrentText(QStringLiteral("MB"));
        }
        line->addWidget(m_sizeFrom);
        line->addWidget(m_sizeFromUnit);
        line->addWidget(new QLabel(I18n::text("to")));
        line->addWidget(m_sizeTo);
        line->addWidget(m_sizeToUnit);
        auto *caption = new QLabel(I18n::text("&Size:")); caption->setBuddy(m_sizeFrom);
        setSpokenName(m_sizeTo, QStringLiteral("&Size:"), QStringLiteral("to"));
        setSpokenName(m_sizeFromUnit, QStringLiteral("&Size:"), QStringLiteral("Unit"));
        setSpokenName(m_sizeToUnit, QStringLiteral("&Size:"), QStringLiteral("Unit"));
        form->addRow(caption, line);
    }
    dateRange(I18n::text("&Date modified:"));
    dateRange(I18n::text("Date created:"));
    dateRange(I18n::text("Date last accessed:"));
    m_filter = new QComboBox;
    m_filter->addItems(filters);
    m_filter->setCurrentIndex(qMax(0, current));
    form->addRow(I18n::text("&Filter:"), m_filter);
    auto *fileType = m_type = new QComboBox;
    fileType->addItems({I18n::text("(All Files and Folders)"), I18n::text("All File Types"), I18n::text("Files with no Extension"), I18n::text("Folders"), I18n::text("Empty Folders"), I18n::text("Roots")});
    Tooltips::set(fileType, QStringLiteral("Find only files, only folders, or one kind of them."), QStringLiteral("advancedSearch/type"), 1055);
    form->addRow(I18n::text("&Type:"), fileType);
    column->addLayout(form);
    m_extension = row(I18n::text("E&xtension:"), true, false, false, false);
    auto *attributesLabel = heading(I18n::text("Attri&butes:"));
    {
        auto *grid = new QGridLayout;
        const struct { QString name; char letter; int id; } names[] = {
            {I18n::text("Archive"), 'A', 1070}, {I18n::text("Compressed"), 'C', 1071}, {I18n::text("Directory"), 'D', 1072}, {I18n::text("Encrypted"), 'E', 1073}, {I18n::text("Hidden"), 'H', 1074},
            {I18n::text("Integrity Stream"), 0, 1083}, {I18n::text("No Scrub Data"), 0, 1084}, {I18n::text("Normal"), 'N', 1077}, {I18n::text("Not Content Indexed"), 'I', 1075},
            {I18n::text("Offline"), 'O', 1078}, {I18n::text("Pinned"), 'P', 1150}, {I18n::text("Read Only"), 'R', 1080}, {I18n::text("Recall on Data Access"), 0, 1151},
            {I18n::text("Reparse Point"), 'L', 1076}, {I18n::text("System"), 'S', 1081}, {I18n::text("Temporary"), 'T', 1082}, {I18n::text("Unpinned"), 'U', 1149}};
        int i = 0;
        for (const auto &n : names) {
            auto *c = new QCheckBox(n.name);
            c->setProperty("attributeLetter", n.letter ? QString(QLatin1Char(n.letter)) : QString());
            c->setEnabled(n.letter != 0);
            Tooltips::set(c, n.letter ? QStringLiteral("Require this attribute. Leave unchecked for no restriction.") : QStringLiteral("Searching this Windows attribute is not available yet."),
                         QStringLiteral("advancedSearch/attribute%1").arg(i), n.id);
            m_attributes << c;
            grid->addWidget(c, i / 3, i % 3);
            if (i == 0) attributesLabel->setBuddy(c);
            ++i;
        }
        column->addLayout(grid);
    }
    m_regex = row(I18n::text("Matches this &regular expression:"), true, false, false, false);
    auto *systemQuery = row(I18n::text("Matches this advanced &query on the system index:"), false, false, false, false);
    systemQuery->edit->setEnabled(false);
    Tooltips::set(systemQuery->edit, QStringLiteral("Windows system-index advanced queries are not available in this build."), QStringLiteral("advancedSearch/systemQuery"), 1144);
    auto *more = new QFormLayout;
    form = more;
    numberRange(I18n::text("File na&me length:"), true);
    numberRange(I18n::text("Folder de&pth:"));
    numberRange(I18n::text("R&un count:"));
    dateRange(I18n::text("Date run:"));
    column->addLayout(more);
    m_child = row(I18n::text("Folders where the name of a &child subfolder or file contains:"), true, true, true, false);
    auto *counts = new QFormLayout;
    form = counts;
    numberRange(I18n::text("Folders with this many subfolders and files:"));
    numberRange(I18n::text("Folders with this many files:"));
    numberRange(I18n::text("Folders with this many subfolders:"));
    column->addLayout(counts);
    heading(I18n::text("Duplicated:"));
    {
        for (const QString &n : {I18n::text("Name"), I18n::text("Date modified"), I18n::text("Date created"), I18n::text("Date last accessed"), I18n::text("Size")}) {
            m_dupes << new QCheckBox(n);
        }
        auto *attributes = new QCheckBox(I18n::text("Attributes"));
        m_dupes << attributes;
        Tooltips::set(attributes, QStringLiteral("Find results sharing the same indexed file attributes."), QStringLiteral("advancedSearch/duplicateAttributes"), 1134);
        column->addLayout(inLines(m_dupes));
    }
    m_fileList = row(I18n::text("File list filename containin&g:"), true, true, true, false);
    m_includeList = row(I18n::text("Searc&h for a list of filenames:"), true, false, false, false);
    Tooltips::set(m_includeList->edit, QStringLiteral("Search names or full paths loaded from a TXT, CSV or EFU file."), QStringLiteral("advancedSearch/filenames"), 1137);
    Tooltips::set(m_includeList->matchCase, QStringLiteral("Distinguish uppercase and lowercase names in the external list."), QStringLiteral("advancedSearch/filenames/case"), 1139);
    auto *browseList = new QPushButton(I18n::text("Browse..."));
    Tooltips::set(browseList, QStringLiteral("Choose a TXT filename list or a CSV/EFU file with a Filename column."), QStringLiteral("advancedSearch/browseList"), 1138);
    connect(browseList, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select Filename List"), m_includeList->edit->text(), QStringLiteral("Filename lists (*.txt *.csv *.efu);;All files (*)"));
        if (!path.isEmpty()) m_includeList->edit->setText(path);
    });
    column->addWidget(browseList, 0, Qt::AlignLeft);
    auto *additionalLabel = new QLabel(I18n::text("Additional search options:"));
    m_additional = new QLineEdit; additionalLabel->setBuddy(m_additional);
    Tooltips::set(m_additional, QStringLiteral("Append an additional Everything search expression to the fields above."), QStringLiteral("advancedSearch/additional"), 1141);
    column->addWidget(additionalLabel); column->addWidget(m_additional);
    column->addStretch(1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(buttons);
    auto validNumbers = [this, buttons] {
        bool valid = true;
        for (auto *field : m_rangeBoxes) {
            bool okay = false;
            const qint64 value = field->text().toLongLong(&okay);
            valid &= field->text().isEmpty() || (okay && value >= 0);
        }
        for (auto *field : {m_sizeFrom, m_sizeTo}) {
            bool okay = false;
            const qint64 value = field->text().toLongLong(&okay);
            valid &= field->text().isEmpty() || (field->hasAcceptableInput() && okay && value >= 0);
        }
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
    };
    for (auto *field : m_rangeBoxes) {
        field->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]+")), field));
        connect(field, &QLineEdit::textChanged, this, validNumbers);
    }
    for (auto *field : {m_sizeFrom, m_sizeTo}) {
        field->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]+")), field));
        connect(field, &QLineEdit::textChanged, this, validNumbers);
    }
    validNumbers();
    auto tip = [](QWidget *widget, const QString &key, int id, const QString &text) {
        Tooltips::set(widget, text, QStringLiteral("advancedSearch/") + key, id);
    };
    struct RowHelp { TextRow *row; const char *key; int id; int mods[4]; const char *text; };
    const RowHelp help[] = {
        {m_allRow, "allWords", 1004, {1005,1006,1007,1145}, "Require every space-separated word. Use * for any number of characters and ? for one character."},
        {m_phrase, "phrase", 1009, {1010,1011,1012,1146}, "Match the phrase with its spaces and word order."},
        {m_any, "anyWords", 1014, {1015,1016,1017,1147}, "Match at least one of the space-separated words."},
        {m_none, "noneWords", 1019, {1020,1021,1022,1148}, "Exclude results containing any of the space-separated words."},
        {m_content, "content", 1025, {1026,1027,1028,0}, "Find this text in file contents. Files are read on demand; narrow the other search fields to reduce the work."},
        {m_extension, "extension", 1059, {1060,0,0,0}, "Match these filename extensions. Separate extensions with semicolons and leave out the dot."},
        {m_regex, "regex", 1087, {1088,0,0,0}, "Match the filename with this regular expression."},
        {m_child, "child", 1099, {1100,1101,1102,0}, "Find folders containing a file or subfolder whose name matches this text."},
        {m_fileList, "fileList", 1116, {1117,1118,1119,0}, "In the file-list index, match the name of the source list."}
    };
    const char *modifierKeys[] = {"case", "diacritics", "wholeWords", "path"};
    const char *modifierText[] = {"Distinguish uppercase and lowercase for this field.", "Distinguish accented and unaccented characters for this field.", "Require whole words for this field instead of matching text inside words.", "Match the full path for this field instead of only the filename."};
    for (const RowHelp &entry : help) {
        const QString key = QString::fromLatin1(entry.key);
        tip(entry.row->edit, key, entry.id, QString::fromUtf8(entry.text));
        QCheckBox *switches[] = {entry.row->matchCase, entry.row->diacritics, entry.row->wholeWords, entry.row->path};
        for (int at = 0; at < 4; ++at) if (switches[at]) tip(switches[at], key + QLatin1Char('/') + QString::fromLatin1(modifierKeys[at]), entry.mods[at], QString::fromUtf8(modifierText[at]));
    }
    tip(m_contentType, QStringLiteral("encoding"), 1030, QStringLiteral("Choose automatic text decoding or a specific encoding for the content search."));
    tip(m_folder, QStringLiteral("folder"), 1032, QStringLiteral("Limit the search to this folder."));
    tip(browse, QStringLiteral("browseFolder"), 1033, QStringLiteral("Choose the folder to search."));
    tip(m_subfolders, QStringLiteral("subfolders"), 1034, QStringLiteral("Include descendants of the selected folder. Turn this off to search only its immediate contents."));
    tip(m_filter, QStringLiteral("filter"), 1057, QStringLiteral("Apply a predefined filter in addition to these search fields."));
    for (auto *widget : {m_sizeFrom, m_sizeTo}) tip(widget, widget == m_sizeFrom ? QStringLiteral("size/from") : QStringLiteral("size/to"), widget == m_sizeFrom ? 1063 : 1066,
        QStringLiteral("Set a size bound. A minimum alone means at least that size; a maximum alone means at most that size. Leave both blank for no size restriction."));
    for (auto *widget : {m_sizeFromUnit, m_sizeToUnit}) tip(widget, widget == m_sizeFromUnit ? QStringLiteral("size/fromUnit") : QStringLiteral("size/toUnit"), widget == m_sizeFromUnit ? 1064 : 1067,
        QStringLiteral("Choose the unit for this bound. KB is 1024 bytes, MB is 1024 KB, and GB is 1024 MB."));
    const int dateIds[] = {1036,1038,1041,1043,1046,1048,1125,1127};
    for (int at = 0; at < m_dates.size(); ++at) tip(m_dates[at], QStringLiteral("date%1").arg(at), dateIds[at],
        QStringLiteral("Set this date bound. The start alone means on or after; the end alone means on or before. Use the blank value to leave a bound unset."));
    const int rangeIds[] = {1090,1092,1095,1097,1121,1123,1104,1106,1108,1110,1112,1114};
    const char *rangeText[] = {"Number of characters in the filename.", "Number of folders between a result and the filesystem root.", "This user's recorded count of opens for the result.", "Number of immediate files and subfolders in a folder.", "Number of immediate files in a folder.", "Number of immediate subfolders in a folder."};
    for (int at = 0; at < m_rangeBoxes.size(); ++at) tip(m_rangeBoxes[at], QStringLiteral("range%1").arg(at), rangeIds[at],
        QString::fromUtf8(rangeText[at / 2]) + QStringLiteral(" Leave the bound blank when it should not restrict the search."));
    const int duplicateIds[] = {1129,1131,1132,1133,1130,1134};
    for (int at = 0; at < m_dupes.size(); ++at) tip(m_dupes[at], at == 5 ? QStringLiteral("duplicateAttributes") : QStringLiteral("duplicate%1").arg(at), duplicateIds[at], QStringLiteral("Find results sharing this property value with another result."));
    setFields(AdvancedSearch::parse(query));
    m_initialQuery = AdvancedSearch::build(fields());
    m_all->setFocus(); m_all->selectAll();
    // Wider where a language needs it (Tamil), so that the page does not scroll sideways.
    const QMargins around = outer->contentsMargins();
    resize(qMax(760, page->minimumSizeHint().width() + style()->pixelMetric(QStyle::PM_ScrollBarExtent) + 2 * scroll->frameWidth() + around.left() + around.right()), 640);
}

QString AdvancedSearchDialog::query() const {
    const QString generated = AdvancedSearch::build(fields());
    return generated == m_initialQuery ? m_originalQuery : generated;
}

void AdvancedSearchDialog::setFields(const AdvancedSearch::Fields &f) {
    auto text = [](TextRow *row, const AdvancedSearch::Text &value) {
        row->edit->setText(value.text);
        if (row->matchCase) row->matchCase->setChecked(value.mods.matchCase);
        if (row->diacritics) row->diacritics->setChecked(value.mods.diacritics);
        if (row->wholeWords) row->wholeWords->setChecked(value.mods.wholeWords);
        if (row->path) row->path->setChecked(value.mods.path);
    };
    text(m_allRow, f.allWords); text(m_phrase, f.phrase); text(m_any, f.anyWords); text(m_none, f.noneWords);
    text(m_content, f.content); text(m_extension, f.extension); text(m_regex, f.regex); text(m_child, f.child); text(m_fileList, f.fileListName); text(m_includeList, f.includeFileList);
    m_contentType->setCurrentIndex(f.contentType);
    m_type->setCurrentIndex(f.type);
    m_folder->setText(f.folder); m_subfolders->setChecked(f.subfolders);
    auto number = [](QLineEdit *edit, qint64 value) { edit->setText(value >= 0 ? QString::number(value) : QString()); };
    number(m_sizeFrom, f.size.from); number(m_sizeTo, f.size.to);
    m_sizeFromUnit->setCurrentText(f.sizeFromUnit); m_sizeToUnit->setCurrentText(f.sizeToUnit);
    const AdvancedSearch::Range ranges[] = {f.nameLength, f.depth, f.runCount, f.childCount, f.childFileCount, f.childFolderCount};
    for (int at = 0; at < 6; ++at) { number(m_rangeBoxes[2 * at], ranges[at].from); number(m_rangeBoxes[2 * at + 1], ranges[at].to); }
    m_namePath->setChecked(f.nameLengthIncludePath);
    m_additional->setText(f.additional); m_groupAdditional = f.groupAdditional;
    for (auto *box : m_attributes) box->setChecked(box->isEnabled() && f.attributes.contains(box->property("attributeLetter").toString()) && !box->property("attributeLetter").toString().isEmpty());
    const QStringList duplicates{QStringLiteral("name"), QStringLiteral("dm"), QStringLiteral("dc"), QStringLiteral("da"), QStringLiteral("size"), QStringLiteral("attributes")};
    for (int at = 0; at < m_dupes.size(); ++at) m_dupes[at]->setChecked(f.duplicated.contains(duplicates[at]));
}

int AdvancedSearchDialog::filterIndex() const { return m_filter->currentIndex(); }

AdvancedSearch::Fields AdvancedSearchDialog::fields() const {
    using namespace AdvancedSearch;
    Fields f;
    f.allWords = m_allRow->value();
    f.phrase = m_phrase->value();
    f.anyWords = m_any->value();
    f.noneWords = m_none->value();
    f.content = m_content->value();
    f.contentType = m_contentType->currentIndex();
    f.type = m_type->currentIndex();
    f.folder = m_folder->text();
    f.subfolders = m_subfolders->isChecked();
    auto number = [](QLineEdit *e) { return e->text().trimmed().isEmpty() ? qint64(-1) : e->text().trimmed().toLongLong(); };
    f.size = {number(m_sizeFrom), number(m_sizeTo)};
    f.sizeFromUnit = m_sizeFromUnit->currentText();
    f.sizeToUnit = m_sizeToUnit->currentText();
    auto date = [](QDateEdit *d) { return d->date() > QDate(1970, 1, 1) ? d->date() : QDate(); };
    f.modified = {date(m_dates[0]), date(m_dates[1])};
    f.created = {date(m_dates[2]), date(m_dates[3])};
    f.accessed = {date(m_dates[4]), date(m_dates[5])};
    f.dateRun = {date(m_dates[6]), date(m_dates[7])};
    f.extension = m_extension->value();
    for (int i = 0; i < m_attributes.size(); ++i)
        if (m_attributes[i]->isChecked() && m_attributes[i]->isEnabled()) f.attributes += m_attributes[i]->property("attributeLetter").toString();
    f.regex = m_regex->value();
    f.nameLength = {number(m_rangeBoxes[0]), number(m_rangeBoxes[1])};
    f.nameLengthIncludePath = m_namePath->isChecked();
    f.additional = m_additional->text();
    f.groupAdditional = m_groupAdditional;
    f.depth = {number(m_rangeBoxes[2]), number(m_rangeBoxes[3])};
    f.runCount = {number(m_rangeBoxes[4]), number(m_rangeBoxes[5])};
    f.child = m_child->value();
    f.childCount = {number(m_rangeBoxes[6]), number(m_rangeBoxes[7])};
    f.childFileCount = {number(m_rangeBoxes[8]), number(m_rangeBoxes[9])};
    f.childFolderCount = {number(m_rangeBoxes[10]), number(m_rangeBoxes[11])};
    static const char *dupe[] = {"name", "dm", "dc", "da", "size", "attributes"};
    for (int i = 0; i < m_dupes.size(); ++i)
        if (m_dupes[i]->isChecked()) f.duplicated << QString::fromLatin1(dupe[i]);
    f.fileListName = m_fileList->value();
    f.includeFileList = m_includeList->value();
    return f;
}
