// The small windows of the Edit menu, after E0's: the inline Find bar, Go To Result, Undo History, Set File Time and
// the rename format (Advanced Rename, and the names for Advanced Copy and Move).
#pragma once

#include <QDateTime>
#include <QDialog>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QRadioButton;
class QLabel;
class QMenu;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;
class QTableWidget;
class QToolButton;

namespace EditDialogs {

// Where `needle` is in `text`: pairs of start and length, none when it is not there. Case and accents can be ignored.
QList<QPair<int, int>> findRanges(const QString &text, const QString &needle, bool matchCase, bool matchDiacritics, bool wholeWords = false);
// Arithmetic result index; a leading +/- offsets current. Bounds follow the result list.
int goToNumber(const QString &expression, int current, int results);

// What a name becomes under an old format and a new format (see AdvancedRename).
struct RenameRules {
    QString oldFormat, newFormat;
    bool matchCase = false, matchDiacritics = false, regex = false, ignoreExtension = false;
};
// What `text` (a name, or a whole path for Copy and Move) becomes. Without regular expressions the old format is the
// whole name with %1 to %9 standing for any run of characters that the new format brings back as %1 to %9 (%% is a
// percent sign). With them the first match is replaced, and \0 to \9 in the new format are the match and its groups.
// Either way the new format has $number: (place in the list), $count:, $property: for a property of `path`, and
// <uppercase:...>, <lowercase:...> and <titlecase:...>.
QString renamed(const QString &text, const RenameRules &rules, int number = 1, int count = 1, const QString &path = QString());
// The properties $name: can bring in, by their menu name.
QStringList renameProperties();
QString propertyValue(const QString &property, const QString &path);
QString propertyToken(const QString &property);

}  // namespace EditDialogs

// The bar under the results: the text to find, the arrows, and the three switches.
class FindBar : public QWidget {
    Q_OBJECT
public:
    explicit FindBar(QWidget *parent = nullptr);
    QString text() const;
    bool highlightAll() const;
    bool matchCase() const;
    bool matchDiacritics() const;
    bool wholeWords() const;
    void focusText();
    void setText(const QString &text);
    void setHighlightAll(bool on);
    void setMatchCase(bool on);
    QLineEdit *edit() const { return m_text; }
signals:
    void changed();            // the text or a switch changed
    void step(bool forward);   // Enter, Shift+Enter, or an arrow
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QLineEdit *m_text;
    QCheckBox *m_highlight, *m_case, *m_diacritics, *m_words;
};

// Go To Result: a result by its number.
class GoToDialog : public QDialog {
    Q_OBJECT
public:
    GoToDialog(int results, QWidget *parent = nullptr, int current = 1);
    int number() const;  // 1-based
    int kind() const;    // 0 file or folder, 1 file, 2 folder
    QLineEdit *numberBox() const { return m_number; }

private:
    QLineEdit *m_number;
    QComboBox *m_what;
    int m_current, m_results;
};

// Undo History: what was done to files, newest first; Undo takes back the actions of the rows selected.
class UndoHistoryDialog : public QDialog {
    Q_OBJECT
public:
    struct Entry {
        int step;
        QDateTime when;
        QString action, name, path, newName, newPath;
    };
    UndoHistoryDialog(const QList<Entry> &entries, QWidget *parent = nullptr);
    QList<int> chosenSteps() const { return m_chosen; }
    int rowCount() const;
    QTableWidget *table() const { return m_table; }
    QPushButton *undoButton() const { return m_undo; }
    void setActionFilter(const QString &action);

private:
    void apply();
    QList<Entry> m_entries;
    QList<int> m_chosen;
    QComboBox *m_actions;
    QLineEdit *m_search;
    QTableWidget *m_table;
    QPushButton *m_undo;
    QLabel *m_count;
};

// Set File Time: each of the dates stays, becomes another of the file's dates, now, or a date typed.
class SetFileTimeDialog : public QDialog {
    Q_OBJECT
public:
    enum Choice { NoChange = 0, FromCreated, FromModified, FromAccessed, Now, Custom };
    struct Plan {
        Choice created = NoChange, modified = NoChange, accessed = NoChange;
        QDateTime customCreated, customModified, customAccessed;
    };
    explicit SetFileTimeDialog(QWidget *parent = nullptr);
    Plan plan() const;
    void choose(int which, Choice choice, const QDateTime &custom = QDateTime());  // 0 created, 1 modified, 2 accessed
    // Sets the dates of one file; returns false (with the reason) if it cannot. The dates the choices point at are
    // the file's own dates as they were before.
    static bool apply(const QString &path, const Plan &plan, QString *error);

private:
    struct Group;
    QList<Group *> m_groups;
};

// A named pair of formats and the four switches, kept for Advanced Rename, Copy and Move.
struct RenamePreset {
    QString name;
    EditDialogs::RenameRules rules;
};
QList<RenamePreset> loadRenamePresets(const QString &key);
void saveRenamePresets(const QString &key, const QList<RenamePreset> &presets);

// New Preset: a name, the two formats and the switches.
class PresetEditor : public QDialog {
    Q_OBJECT
public:
    PresetEditor(const RenamePreset &preset, QWidget *parent = nullptr);
    RenamePreset preset() const;

private:
    QLineEdit *m_name, *m_old, *m_new;
    QCheckBox *m_case, *m_diacritics, *m_regex, *m_extension;
};

// Organize Presets: New, Edit, Move Up, Move Down, Delete, Import, Export (a CSV).
class PresetsDialog : public QDialog {
    Q_OBJECT
public:
    PresetsDialog(const QList<RenamePreset> &presets, QWidget *parent = nullptr);
    QList<RenamePreset> presets() const { return m_presets; }
    QTableWidget *table() const { return m_table; }
    void add(const RenamePreset &p);
    void moveSelected(int by);
    void deleteSelected();
    QByteArray exportCsv() const;
    int importCsv(const QByteArray &bytes);

private:
    void fill();
    QList<RenamePreset> m_presets;
    QTableWidget *m_table;
};

// View > Sort By > Advanced Sort: up to three properties to sort by, each ascending or descending; the second
// decides between entries equal on the first, and so on. `choices` are the properties it offers (a column number and
// a title); a key is a column and whether it is descending.
class AdvancedSortDialog : public QDialog {
    Q_OBJECT
public:
    AdvancedSortDialog(const QList<QPair<int, QString>> &choices, const QList<QPair<int, bool>> &current, QWidget *parent = nullptr);
    // The keys chosen, in order; empty while the first is (none).
    QList<QPair<int, bool>> keys() const;
    QComboBox *combo(int level) const { return m_combo[level]; }
    QRadioButton *descending(int level) const { return m_descending[level]; }
    QPushButton *okButton() const { return m_ok; }

private:
    void update();
    QComboBox *m_combo[3];
    QRadioButton *m_ascending[3];
    QRadioButton *m_descending[3];
    QPushButton *m_ok;
};

// Select Property: a list of properties with a search box (for Insert Property in the new format).
class QTreeWidget;
class SelectPropertyDialog : public QDialog {
    Q_OBJECT
public:
    explicit SelectPropertyDialog(QWidget *parent = nullptr);
    // A list of properties to choose from instead of the ones the new format can use: each row is a name and a type
    // (File, Index, Content, Metadata). `selectedRow()` is the place of the one chosen in `rows` (-1 when none).
    SelectPropertyDialog(const QList<QPair<QString, QString>> &rows, int current, QWidget *parent = nullptr, bool multiple = false, bool fullCatalog = false);
    int selectedRow() const;
    QList<int> selectedRows() const;
    QString property() const;
    QLineEdit *searchBox() const { return m_search; }
    QTableWidget *table() const { return m_table; }

private:
    void filterProperties();
    QLineEdit *m_search;
    QTableWidget *m_table;
    QTreeWidget *m_categories;
    QCheckBox *m_advanced;
    QPushButton *m_ok;

};

// Advanced Rename (the names), and Advanced Copy and Move (whole paths): the old names, the old and the new format
// with the menus that insert their parts, presets, and the new names as they will be.
class AdvancedRenameDialog : public QDialog {
    Q_OBJECT
public:
    // `paths` are the full paths; `fullPath` makes the formats apply to them (the new ones are where the items go).
    AdvancedRenameDialog(const QStringList &paths, bool fullPath, const QString &title, const QString &presetKey, QWidget *parent = nullptr);
    QStringList newNames() const;
    EditDialogs::RenameRules rules() const;
    void setRules(const EditDialogs::RenameRules &r);
    void setFormats(const QString &oldFormat, const QString &newFormat);
    QMenu *oldMenu() const { return m_oldMenu; }
    QMenu *newMenu() const { return m_newMenu; }
    QMenu *presetsMenu() const { return m_presetsMenu; }
    QComboBox *oldBox() const { return m_old; }
    QComboBox *newBox() const { return m_new; }
    QCheckBox *regexBox() const { return m_regex; }

private:
    void update();
    void buildOld();
    void buildNew();
    void buildPresets();
    void insertInto(QComboBox *box, const QString &text, int cursorBack = 0);
    QStringList m_paths, m_names;
    QString m_key;
    bool m_full;
    QComboBox *m_old, *m_new;
    QMenu *m_oldMenu, *m_newMenu, *m_presetsMenu;
    QCheckBox *m_case, *m_diacritics, *m_regex, *m_extension;
    QPlainTextEdit *m_preview;
};
