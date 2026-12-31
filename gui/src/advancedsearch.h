// Advanced Search: the fields of E0's dialog, and the search they make in Everything's syntax.
#pragma once

#include <QDate>
#include <QDialog>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

namespace AdvancedSearch {

struct Mods {
    bool matchCase = false, diacritics = false, wholeWords = false, path = false;
};
struct Text {
    QString text;
    Mods mods;
};
// A range of whole numbers or dates; an end that is not set (-1, an invalid date) is open.
struct Range {
    qint64 from = -1, to = -1;
};
struct DateRange {
    QDate from, to;
};

struct Fields {
    Text allWords, phrase, anyWords, noneWords;
    Text content;
    int contentType = 0;  // 0 auto detect, 1 UTF-8, 2 UTF-16, 3 UTF-16 big endian, 4 one-byte text
    QString folder;
    bool subfolders = true;
    int type = 0;  // a place in typeTerms(): any, files, no extension, folders, empty folders, roots
    Range size;
    QString sizeFromUnit = QStringLiteral("MB"), sizeToUnit = QStringLiteral("MB");
    DateRange modified, created, accessed, dateRun;
    Text extension;
    QString attributes;  // letters: A C D E H I L N O R S T
    Text regex;
    Range nameLength, depth, runCount, childCount, childFileCount, childFolderCount;
    bool nameLengthIncludePath = false;
    QString additional;
    bool groupAdditional = false;
    Text child;
    QStringList duplicated;  // name, size, dm, dc, da
    Text fileListName;
    Text includeFileList;
};

// The search of each choice of Type.
QStringList typeTerms();
// The search the fields stand for (empty when they are all empty).
QString build(const Fields &fields);
// Extract representable conjunctions; keep other expressions intact in Additional search options.
Fields parse(const QString &query);

}  // namespace AdvancedSearch

class AdvancedSearchDialog : public QDialog {
    Q_OBJECT
public:
    // `filters` are the names of the filters, and `current` the one in use.
    AdvancedSearchDialog(const QStringList &filters, int current, QWidget *parent = nullptr, const QString &query = {});
    AdvancedSearch::Fields fields() const;
    QString query() const;
    int filterIndex() const;
    QLineEdit *allWordsBox() const { return m_all; }
    QLineEdit *folderBox() const { return m_folder; }

private:
    void setFields(const AdvancedSearch::Fields &fields);
    QString m_originalQuery, m_initialQuery;
    bool m_groupAdditional = false;
    struct TextRow;
    QLineEdit *m_all = nullptr, *m_folder = nullptr;
    QList<TextRow *> m_rows;
    TextRow *m_phrase = nullptr, *m_any = nullptr, *m_none = nullptr, *m_content = nullptr, *m_regex = nullptr, *m_extension = nullptr, *m_child = nullptr, *m_fileList = nullptr;
    TextRow *m_allRow = nullptr, *m_includeList = nullptr;
    QComboBox *m_contentType = nullptr, *m_filter = nullptr, *m_type = nullptr, *m_sizeFromUnit = nullptr, *m_sizeToUnit = nullptr;
    QCheckBox *m_subfolders = nullptr, *m_namePath = nullptr;
    QLineEdit *m_additional = nullptr;
    QLineEdit *m_sizeFrom = nullptr, *m_sizeTo = nullptr;
    QList<QLineEdit *> m_rangeBoxes;  // pairs: name length, depth, run count, child count, child file count, child folder count
    QList<class QDateEdit *> m_dates;  // pairs: modified, created, accessed, date run
    QList<QCheckBox *> m_attributes, m_dupes;
};
