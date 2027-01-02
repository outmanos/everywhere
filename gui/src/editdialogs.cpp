#include "behavior.h"
#include "settingsfile.h"
#include "files.h"
#include "protocol.h"
#include "i18n.h"
#include "editdialogs.h"
#include "windowsproperties.h"
#include "tooltips.h"

#include <QCheckBox>
#include <QShortcut>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QMenu>
#include <QSettings>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "importer.h"
#include "spoken.h"

#include <cerrno>
#include <bit>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace EditDialogs {

namespace {
// Bounded arithmetic parser. No scripting engine, function calls, or external reads.
class ResultExpression {
public:
    explicit ResultExpression(const QString &text) : m_text(text) {}
    double value() { return binary(0, 0); }
private:
    void spaces() { while (m_at < m_text.size() && m_text[m_at].isSpace()) ++m_at; }
    static qint64 integer(double value) {
        if (!std::isfinite(value) || value < -9223372036854775808.0 || value >= 9223372036854775808.0) return 0;
        return static_cast<qint64>(value);
    }
    double atom(int depth) {
        spaces(); if (depth > 32 || m_at >= m_text.size()) return 0;
        const QChar token = m_text[m_at];
        if (token == QLatin1Char('+') || token == QLatin1Char('-') || token == QLatin1Char('~')) {
            ++m_at; const double value = atom(depth + 1);
            return token == QLatin1Char('-') ? -value : token == QLatin1Char('~') ? static_cast<double>(~integer(value)) : value;
        }
        if (token == QLatin1Char('(')) {
            ++m_at; const double value = binary(0, depth + 1); spaces();
            if (m_at < m_text.size() && m_text[m_at] == QLatin1Char(')')) ++m_at;
            return value;
        }
        const int start = m_at;
        if (m_text.mid(m_at, 2).compare(QLatin1String("0x"), Qt::CaseInsensitive) == 0) {
            m_at += 2; const int digits = m_at;
            while (m_at < m_text.size() && (m_text[m_at].isDigit() || QStringLiteral("abcdefABCDEF").contains(m_text[m_at]))) ++m_at;
            return static_cast<double>(m_text.mid(digits, m_at - digits).toULongLong(nullptr, 16));
        }
        while (m_at < m_text.size() && (m_text[m_at].isDigit() || m_text[m_at] == QLatin1Char('.'))) ++m_at;
        return m_text.mid(start, m_at - start).toDouble();
    }
    double binary(int level, int depth) {
        if (depth > 32) return 0;
        if (level == 6) return atom(depth);
        static const QStringList operators[] = {{QStringLiteral("|")}, {QStringLiteral("^")}, {QStringLiteral("&")},
            {QStringLiteral("<<"), QStringLiteral(">>")}, {QStringLiteral("+"), QStringLiteral("-")}, {QStringLiteral("*"), QStringLiteral("/"), QStringLiteral("%")}};
        double left = binary(level + 1, depth);
        while (true) {
            spaces(); QString op;
            for (const QString &candidate : operators[level]) if (m_text.mid(m_at, candidate.size()) == candidate) { op = candidate; break; }
            if (op.isEmpty()) return left;
            m_at += op.size(); const double right = binary(level + 1, depth);
            if (op == QLatin1String("+")) left += right;
            else if (op == QLatin1String("-")) left -= right;
            else if (op == QLatin1String("*")) left *= right;
            else if (op == QLatin1String("/")) left /= right;
            else if (op == QLatin1String("%")) left = std::fmod(left, right);
            else {
                const qint64 a = integer(left), b = integer(right);
                if (op == QLatin1String("|")) left = static_cast<double>(a | b);
                else if (op == QLatin1String("^")) left = static_cast<double>(a ^ b);
                else if (op == QLatin1String("&")) left = static_cast<double>(a & b);
                else if (op == QLatin1String("<<")) left = b < 0 || b >= 64 ? 0 : static_cast<double>(std::bit_cast<qint64>(static_cast<quint64>(a) << b));
                else left = b < 0 || b >= 64 ? 0 : static_cast<double>(a >> b);
            }
        }
    }
    QString m_text;
    int m_at = 0;
};
// One character at a time, so positions stay the same: the base letter of an accented one, and case folded.
QString fold(const QString &s, bool matchCase, bool matchDiacritics) {
    QString out = s;
    for (int i = 0; i < out.size(); ++i) {
        QChar c = out[i];
        if (!matchDiacritics && c.unicode() > 127) {
            const QString d = QString(c).normalized(QString::NormalizationForm_D);
            if (!d.isEmpty()) c = d[0];
        }
        out[i] = matchCase ? c : c.toCaseFolded();
    }
    return out;
}
}  // namespace

int goToNumber(const QString &expression, int current, int results) {
    const QString text = expression.trimmed();
    if (text.size() > 4096) return 1;
    double value = ResultExpression(text).value();
    if (text.startsWith(QLatin1Char('+')) || text.startsWith(QLatin1Char('-'))) value += current;
    const int last = qMax(1, results);
    if (value <= 1) return 1;
    if (!std::isfinite(value) || value >= last) return last;
    return static_cast<int>(value);
}

QList<QPair<int, int>> findRanges(const QString &text, const QString &needle, bool matchCase, bool matchDiacritics, bool wholeWords) {
    QList<QPair<int, int>> out;
    if (needle.isEmpty() || text.isEmpty()) return out;
    const QString t = fold(text, matchCase, matchDiacritics), n = fold(needle, matchCase, matchDiacritics);
    const auto inWord = [&t](qsizetype at) { return at >= 0 && at < t.size() && (t[at].isLetterOrNumber() || t[at] == QLatin1Char('_')); };
    for (int at = t.indexOf(n); at >= 0; at = t.indexOf(n, at + n.size())) {
        // A whole word: no letter goes on where the text found begins and ends.
        if (wholeWords && ((inWord(at) && inWord(at - 1)) || (inWord(at + n.size() - 1) && inWord(at + n.size())))) continue;
        out.append({at, static_cast<int>(n.size())});
    }
    return out;
}

QStringList renameProperties() {
    return {QStringLiteral("Name"), QStringLiteral("Extension"), QStringLiteral("Path"), QStringLiteral("Size"), QStringLiteral("Date Modified"), QStringLiteral("Date Created"), QStringLiteral("Date Accessed")};
}

// $date-modified: is "Date Modified": lower case, dashes for spaces.
QString propertyToken(const QString &property) { return property.toLower().replace(QLatin1Char(' '), QLatin1Char('-')); }

QString propertyValue(const QString &property, const QString &path) {
    const QFileInfo info(path);
    const QString key = propertyToken(property);
    if (key == QLatin1String("name")) return info.completeBaseName();
    if (key == QLatin1String("extension")) return info.suffix();
    if (key == QLatin1String("path")) return info.absolutePath();
    if (key == QLatin1String("size")) return QString::number(info.size());
    auto date = [](const QDateTime &t) { return t.isValid() ? t.toString(QStringLiteral("yyyy-MM-dd")) : QString(); };
    if (key == QLatin1String("date-modified")) return date(info.lastModified());
    if (key == QLatin1String("date-created")) return date(info.birthTime());
    if (key == QLatin1String("date-accessed")) return date(info.lastRead());
    return QString();
}

namespace {
QString titleCase(const QString &s) {
    QString out = s.toLower();
    bool start = true;
    for (QChar &c : out) {
        if (start && c.isLetter()) c = c.toUpper();
        start = !c.isLetterOrNumber() && c != QLatin1Char('\'');
    }
    return out;
}

// $number:, $count:, $property: and the case conversions, in a new format that has had its groups put in.
QString finishFormat(const QString &in, int number, int count, const QString &path) {
    QString out = in;
    out.replace(QStringLiteral("$number:"), QString::number(number));
    out.replace(QStringLiteral("$count:"), QString::number(count));
    for (const QString &p : renameProperties()) out.replace(QLatin1Char('$') + propertyToken(p) + QLatin1Char(':'), propertyValue(p, path));
    static const QRegularExpression convert(QStringLiteral("<(uppercase|lowercase|titlecase):([^<>]*)>"));
    for (int guard = 0; guard < 20; ++guard) {
        const QRegularExpressionMatch m = convert.match(out);
        if (!m.hasMatch()) break;
        const QString kind = m.captured(1), text = m.captured(2);
        out.replace(m.capturedStart(0), m.capturedLength(0), kind == QLatin1String("uppercase") ? text.toUpper() : kind == QLatin1String("lowercase") ? text.toLower() : titleCase(text));
    }
    return out;
}
}  // namespace

QString renamed(const QString &text, const RenameRules &r, int number, int count, const QString &path) {
    if (r.oldFormat.isEmpty()) return text;
    // The extension is the last dot of the last part of the name (of the path, for Copy and Move).
    QString stem = text, ext;
    if (r.ignoreExtension) {
        const int dot = text.lastIndexOf(QLatin1Char('.'));
        if (dot > 0 && dot > text.lastIndexOf(QLatin1Char('/'))) {
            stem = text.left(dot);
            ext = text.mid(dot);
        }
    }
    QString pattern;
    QStringList variables;  // the groups of a plain old format, by the number the user gave them
    if (r.regex) {
        pattern = r.oldFormat;
    } else {
        pattern = QStringLiteral("^");
        for (int i = 0; i < r.oldFormat.size(); ++i) {
            const QChar c = r.oldFormat[i];
            if (c == QLatin1Char('%') && i + 1 < r.oldFormat.size() && r.oldFormat[i + 1] == QLatin1Char('%')) {
                pattern += QStringLiteral("%");
                ++i;
            } else if (c == QLatin1Char('%') && i + 1 < r.oldFormat.size() && r.oldFormat[i + 1].isDigit() && r.oldFormat[i + 1] != QLatin1Char('0')) {
                const QString v = r.oldFormat[++i];
                if (variables.contains(v)) pattern += QStringLiteral("\\%1").arg(variables.indexOf(v) + 1);
                else {
                    variables << v;
                    pattern += QStringLiteral("(.*?)");
                }
            } else {
                pattern += QRegularExpression::escape(QString(c));
            }
        }
        pattern += QStringLiteral("$");
    }
    QRegularExpression::PatternOptions options;
    if (!r.matchCase) options |= QRegularExpression::CaseInsensitiveOption;
    const QRegularExpression re(pattern, options);
    if (!re.isValid()) return text;
    // Without accents the match is made on the base letters; the positions are the same.
    const QString subject = fold(stem, true, r.matchDiacritics);
    const QRegularExpressionMatch m = re.match(subject);
    if (!m.hasMatch()) return text;
    auto group = [&](int n) { return n <= m.lastCapturedIndex() ? stem.mid(m.capturedStart(n), m.capturedLength(n)) : QString(); };
    QString replacement;
    for (int i = 0; i < r.newFormat.size(); ++i) {
        const QChar c = r.newFormat[i];
        if (r.regex && c == QLatin1Char('\\') && i + 1 < r.newFormat.size()) {
            const QChar n = r.newFormat[++i];
            replacement += n.isDigit() ? group(n.digitValue()) : QString(n);
        } else if (!r.regex && c == QLatin1Char('%') && i + 1 < r.newFormat.size()) {
            const QChar n = r.newFormat[++i];
            if (n == QLatin1Char('%')) replacement += QLatin1Char('%');
            else if (n.isDigit() && variables.contains(QString(n))) replacement += group(variables.indexOf(QString(n)) + 1);
            else replacement += QString(c) + n;
        } else {
            replacement += c;
        }
    }
    replacement = finishFormat(replacement, number, count, path);
    return stem.left(m.capturedStart(0)) + replacement + stem.mid(m.capturedEnd(0)) + ext;
}

}  // namespace EditDialogs

// ---- FindBar ----

FindBar::FindBar(QWidget *parent) : QWidget(parent) {
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(2, 2, 2, 2);
    m_text = new QLineEdit;
    setSpokenName(m_text, QStringLiteral("Find"));
    m_text->installEventFilter(this);
    row->addWidget(m_text, 1);
    auto *up = new QToolButton;
    up->setArrowType(Qt::UpArrow);
    setSpokenName(up, QStringLiteral("Previous match"));
    Tooltips::set(up, QStringLiteral("Find the preceding occurrence (Shift+F3)."), QStringLiteral("find/previous"), 10102);
    auto *down = new QToolButton;
    down->setArrowType(Qt::DownArrow);
    setSpokenName(down, QStringLiteral("Next match"));
    Tooltips::set(down, QStringLiteral("Find the next occurrence (F3)."), QStringLiteral("find/next"), 10103);
    row->addWidget(up);
    row->addWidget(down);
    m_highlight = new QCheckBox(I18n::text("Highlight &All"));
    m_highlight->setChecked(true);
    m_case = new QCheckBox(I18n::text("Match &Case"));
    m_diacritics = new QCheckBox(I18n::text("Match &Diacritics"));
    m_words = new QCheckBox(I18n::text("Match &whole words"));
    row->addWidget(m_highlight);
    row->addWidget(m_case);
    row->addWidget(m_words);
    row->addWidget(m_diacritics);
    auto *close = new QToolButton;
    close->setText(QStringLiteral("\u2715"));
    close->setAutoRaise(true);
    setSpokenName(close, QStringLiteral("Close"));
    Tooltips::set(close, QStringLiteral("Close the Find bar (Esc)."), QStringLiteral("find/close"), 10108);
    row->addWidget(close);
    connect(m_text, &QLineEdit::textChanged, this, &FindBar::changed);
    connect(m_highlight, &QCheckBox::toggled, this, &FindBar::changed);
    connect(m_case, &QCheckBox::toggled, this, &FindBar::changed);
    connect(m_diacritics, &QCheckBox::toggled, this, &FindBar::changed);
    connect(m_words, &QCheckBox::toggled, this, &FindBar::changed);
    connect(up, &QToolButton::clicked, this, [this] { emit step(false); });
    connect(down, &QToolButton::clicked, this, [this] { emit step(true); });
    connect(close, &QToolButton::clicked, this, &FindBar::closed);
    setFocusProxy(m_text);
}

QString FindBar::text() const { return m_text->text(); }
bool FindBar::highlightAll() const { return m_highlight->isChecked(); }
bool FindBar::matchCase() const { return m_case->isChecked(); }
bool FindBar::matchDiacritics() const { return m_diacritics->isChecked(); }
bool FindBar::wholeWords() const { return m_words->isChecked(); }
void FindBar::focusText() {
    m_text->setFocus();
    m_text->selectAll();
}
void FindBar::setText(const QString &text) { m_text->setText(text); }
void FindBar::setHighlightAll(bool on) { m_highlight->setChecked(on); }
void FindBar::setMatchCase(bool on) { m_case->setChecked(on); }

bool FindBar::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_text && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            emit closed();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            emit step(!(key->modifiers() & Qt::ShiftModifier));
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---- GoToDialog ----

GoToDialog::GoToDialog(int results, QWidget *parent, int current) : QDialog(parent), m_current(qBound(1, current, qMax(1, results))), m_results(results) {
    setWindowTitle(QStringLiteral("Go To Result"));
    auto *layout = new QVBoxLayout(this);
    auto *kindLabel = new QLabel(I18n::text("G&o to what:"));
    layout->addWidget(kindLabel);
    m_what = new QComboBox;
    kindLabel->setBuddy(m_what);
    m_what->addItems({QStringLiteral("File or folder"), QStringLiteral("File"), QStringLiteral("Folder")});
    layout->addWidget(m_what);
    layout->addWidget(new QLabel(I18n::text("Result number (1 - %1):").arg(results)));
    m_number = new QLineEdit(QString::number(m_current));
    setSpokenName(m_number, QStringLiteral("Result number"));
    m_number->setMaxLength(4096);
    Tooltips::set(m_number, QStringLiteral("Enter a result number or arithmetic expression, such as 1 + 2. A leading + or - moves relative to the current result, such as +5."), QStringLiteral("goTo/number"), 1000);
    layout->addWidget(m_number);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    m_number->setFocus();
    m_number->selectAll();
}

int GoToDialog::number() const { return EditDialogs::goToNumber(m_number->text(), m_current, m_results); }
int GoToDialog::kind() const { return m_what->currentIndex(); }

// ---- UndoHistoryDialog ----

UndoHistoryDialog::UndoHistoryDialog(const QList<Entry> &entries, QWidget *parent) : QDialog(parent), m_entries(entries) {
    setWindowTitle(QStringLiteral("Undo History - Everywhere"));
    auto *layout = new QVBoxLayout(this);
    auto *top = new QFormLayout;
    m_actions = new QComboBox;
    m_actions->addItem(I18n::text("All actions"));
    QStringList seen;
    for (const Entry &e : entries)
        if (!seen.contains(e.action)) seen << e.action;
    for (const QString &a : std::as_const(seen)) m_actions->addItem(a);
    m_search = new QLineEdit;
    Tooltips::set(m_search, QStringLiteral("Narrow recorded operations by their text."), QStringLiteral("undoHistory/search"), 1002);
    top->addRow(I18n::text("&Action:"), m_actions);
    top->addRow(I18n::text("&Search:"), m_search);
    layout->addLayout(top);
    m_table = new QTableWidget(0, 6);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Undo History"));
    m_table->setHorizontalHeaderLabels({I18n::text("Date"), I18n::text("Action"), I18n::text("Name"), I18n::text("Path"), I18n::text("New Name"), I18n::text("New Path")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->setShowGrid(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    auto *middle = new QHBoxLayout;
    middle->addWidget(m_table, 1);
    m_undo = new QPushButton(I18n::text("&Undo"));
    Tooltips::set(m_undo, QStringLiteral("Undo the selected recorded operations."), QStringLiteral("undoHistory/undo"), 1008);
    m_undo->setEnabled(false);
    auto *side = new QVBoxLayout;
    side->addWidget(m_undo);
    side->addStretch(1);
    middle->addLayout(side);
    layout->addLayout(middle, 1);
    m_count = new QLabel;
    layout->addWidget(m_count);
    connect(m_actions, &QComboBox::currentTextChanged, this, [this] { apply(); });
    connect(m_search, &QLineEdit::textChanged, this, [this] { apply(); });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { m_undo->setEnabled(!m_table->selectionModel()->selectedRows().isEmpty()); });
    connect(m_undo, &QPushButton::clicked, this, [this] {
        for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) {
            const int step = m_table->item(i.row(), 0)->data(Qt::UserRole).toInt();
            if (!m_chosen.contains(step)) m_chosen << step;
        }
        accept();
    });
    apply();
    resize(900, 480);
}

void UndoHistoryDialog::apply() {
    m_table->setRowCount(0);
    const QString action = m_actions->currentIndex() > 0 ? m_actions->currentText() : QString();
    const QString text = m_search->text().trimmed();
    for (int i = static_cast<int>(m_entries.size()) - 1; i >= 0; --i) {
        const Entry &e = m_entries[i];
        if (!action.isEmpty() && e.action != action) continue;
        if (!text.isEmpty() && !(e.name + QLatin1Char(' ') + e.path + QLatin1Char(' ') + e.newName + QLatin1Char(' ') + e.newPath).contains(text, Qt::CaseInsensitive)) continue;
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        const QStringList cells = {QLocale().toString(e.when, Behavior::systemDateTimeFormat(true)), e.action, e.name, e.path, e.newName, e.newPath};
        for (int c = 0; c < cells.size(); ++c) m_table->setItem(row, c, new QTableWidgetItem(cells[c]));
        m_table->item(row, 0)->setData(Qt::UserRole, e.step);
    }
    m_count->setText(QStringLiteral("%L1 items").arg(m_table->rowCount()));
}

int UndoHistoryDialog::rowCount() const { return m_table->rowCount(); }

void UndoHistoryDialog::setActionFilter(const QString &action) { m_actions->setCurrentText(action); }

// ---- SetFileTimeDialog ----

struct SetFileTimeDialog::Group {
    QList<QRadioButton *> radios;  // in the order of Choice, without the entry that is the group's own date
    QList<Choice> choices;
    QDateTimeEdit *custom = nullptr;
};

SetFileTimeDialog::SetFileTimeDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Set File Time"));
    auto *layout = new QVBoxLayout(this);
    const struct { const char *title; Choice self; } kinds[] = {{"Set date created", FromCreated}, {"Set date modified", FromModified}, {"Set date accessed", FromAccessed}};
    int kindIndex = 0;
    const char *captions[3][6] = {
        {"No &change", "", "&Date modified", "Date &accessed", "&Now", "C&ustom:"},
        {"No c&hange", "Date c&reated", "", "Date acce&ssed", "N&ow", "Cus&tom:"},
        {"No chan&ge", "Date cr&eated", "Date mod&ified", "", "No&w", "Custo&m:"},
    };
    for (const auto &k : kinds) {
        auto *box = new QGroupBox(QString::fromLatin1(k.title));
        auto *column = new QVBoxLayout(box);
        auto *group = new Group;
        const struct { const char *text; Choice choice; } options[] = {{"No change", NoChange}, {"Date created", FromCreated}, {"Date modified", FromModified}, {"Date accessed", FromAccessed}, {"Now", Now}};
        for (const auto &o : options) {
            if (o.choice == k.self) continue;
            auto *r = new QRadioButton(QString::fromLatin1(captions[kindIndex][o.choice]));
            if (o.choice == NoChange) r->setChecked(true);
            column->addWidget(r);
            group->radios << r;
            group->choices << o.choice;
        }
        auto *custom = new QHBoxLayout;
        auto *r = new QRadioButton(QString::fromLatin1(captions[kindIndex][Custom]));
        group->radios << r;
        group->choices << Custom;
        group->custom = new QDateTimeEdit(QDateTime::currentDateTime());
        group->custom->setAccessibleName(r->text().remove(QLatin1Char('&')));
        group->custom->setDisplayFormat(Behavior::systemDateTimeFormat(true));
        Tooltips::set(group->custom, QStringLiteral("Choose the local date and time to assign to this timestamp."), QStringLiteral("fileTime/custom%1").arg(kindIndex), 1005 + kindIndex * 6);
        group->custom->setEnabled(false);
        connect(r, &QRadioButton::toggled, group->custom, &QWidget::setEnabled);
        custom->addWidget(r);
        custom->addWidget(group->custom, 1);
        column->addLayout(custom);
        // The date created cannot be set on Linux: the group is shown, and off.
        if (k.self == FromCreated) {
            box->setEnabled(false);
            box->setToolTip(I18n::text("Linux does not allow the date created to be changed."));
        }
        m_groups << group;
        layout->addWidget(box);
        ++kindIndex;
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

SetFileTimeDialog::Plan SetFileTimeDialog::plan() const {
    Plan p;
    auto read = [](const Group *g, Choice *choice, QDateTime *custom) {
        for (int i = 0; i < g->radios.size(); ++i)
            if (g->radios[i]->isChecked()) *choice = g->choices[i];
        *custom = g->custom->dateTime();
    };
    read(m_groups[0], &p.created, &p.customCreated);
    read(m_groups[1], &p.modified, &p.customModified);
    read(m_groups[2], &p.accessed, &p.customAccessed);
    return p;
}

void SetFileTimeDialog::choose(int which, Choice choice, const QDateTime &custom) {
    Group *g = m_groups.value(which);
    if (!g) return;
    for (int i = 0; i < g->radios.size(); ++i)
        if (g->choices[i] == choice) g->radios[i]->setChecked(true);
    if (custom.isValid()) g->custom->setDateTime(custom);
}

bool SetFileTimeDialog::apply(const QString &path, const Plan &plan, QString *error) {
    const Files::Readable readable(path);
    const QFileInfo info(readable.path());
    const QDateTime created = info.birthTime(), modified = info.lastModified(), accessed = info.lastRead();
    auto pick = [&](Choice c, const QDateTime &custom, const QDateTime &now) -> QDateTime {
        switch (c) {
        case FromCreated: return created;
        case FromModified: return modified;
        case FromAccessed: return accessed;
        case Now: return now;
        case Custom: return custom;
        default: return QDateTime();
        }
    };
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime newModified = pick(plan.modified, plan.customModified, now), newAccessed = pick(plan.accessed, plan.customAccessed, now);
#ifdef Q_OS_UNIX
    // utimensat works on files and folders alike; UTIME_OMIT leaves a date as it is.
    timespec times[2];
    auto spec = [](const QDateTime &t) {
        timespec ts;
        if (!t.isValid()) {
            ts.tv_sec = 0;
            ts.tv_nsec = UTIME_OMIT;
        } else {
            const qint64 ms = t.toMSecsSinceEpoch();
            // (Before 1970 too the part of a second counts forward.)
            const qint64 part = (ms % 1000 + 1000) % 1000;
            ts.tv_sec = static_cast<time_t>((ms - part) / 1000);
            ts.tv_nsec = static_cast<long>(part * 1000000);
        }
        return ts;
    };
    times[0] = spec(newAccessed);
    times[1] = spec(newModified);
    if (!newAccessed.isValid() && !newModified.isValid()) return true;
    if (utimensat(AT_FDCWD, ev::encodePath(path).constData(), times, AT_SYMLINK_NOFOLLOW) != 0) {
        if (error) *error = QString::fromLocal8Bit(strerror(errno));
        return false;
    }
    return true;
#elif defined(Q_OS_WIN)
    // SetFileTime on a handle opened only to write attributes; the backup flag lets the handle be a folder. A date left
    // as it is goes in as null.
    const QDateTime newCreated = pick(plan.created, plan.customCreated, now);
    if (!newCreated.isValid() && !newModified.isValid() && !newAccessed.isValid()) return true;
    auto filetime = [](const QDateTime &t) {
        // 100-nanosecond steps since 1601-01-01 UTC.
        const quint64 steps = static_cast<quint64>(t.toMSecsSinceEpoch() + 11644473600000LL) * 10000ULL;
        FILETIME ft;
        ft.dwLowDateTime = static_cast<DWORD>(steps & 0xffffffffULL);
        ft.dwHighDateTime = static_cast<DWORD>(steps >> 32);
        return ft;
    };
    const FILETIME c = newCreated.isValid() ? filetime(newCreated) : FILETIME{}, m = newModified.isValid() ? filetime(newModified) : FILETIME{},
                   a = newAccessed.isValid() ? filetime(newAccessed) : FILETIME{};
    HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), FILE_WRITE_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error) *error = qt_error_string(int(GetLastError()));
        return false;
    }
    const bool ok = SetFileTime(file, newCreated.isValid() ? &c : nullptr, newAccessed.isValid() ? &a : nullptr, newModified.isValid() ? &m : nullptr);
    if (!ok && error) *error = qt_error_string(int(GetLastError()));
    CloseHandle(file);
    return ok;
#else
    Q_UNUSED(newModified)
    Q_UNUSED(newAccessed)
    if (error) *error = QStringLiteral("Changing dates is not supported on this platform yet.");
    return false;
#endif
}

// ---- presets, Select Property, Advanced Rename ----

QList<RenamePreset> loadRenamePresets(const QString &key) {
    QList<RenamePreset> out;
    AppSettings s;
    const int n = s.beginReadArray(QStringLiteral("renamePresets/") + key);
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        RenamePreset p;
        p.name = s.value(QStringLiteral("name")).toString();
        p.rules.oldFormat = s.value(QStringLiteral("old")).toString();
        p.rules.newFormat = s.value(QStringLiteral("new")).toString();
        p.rules.matchCase = s.value(QStringLiteral("case")).toBool();
        p.rules.matchDiacritics = s.value(QStringLiteral("diacritics")).toBool();
        p.rules.regex = s.value(QStringLiteral("regex")).toBool();
        p.rules.ignoreExtension = s.value(QStringLiteral("extension")).toBool();
        out.append(p);
    }
    s.endArray();
    return out;
}

void saveRenamePresets(const QString &key, const QList<RenamePreset> &presets) {
    AppSettings s;
    s.beginWriteArray(QStringLiteral("renamePresets/") + key, static_cast<int>(presets.size()));
    for (int i = 0; i < presets.size(); ++i) {
        s.setArrayIndex(i);
        const RenamePreset &p = presets[i];
        s.setValue(QStringLiteral("name"), p.name);
        s.setValue(QStringLiteral("old"), p.rules.oldFormat);
        s.setValue(QStringLiteral("new"), p.rules.newFormat);
        s.setValue(QStringLiteral("case"), p.rules.matchCase);
        s.setValue(QStringLiteral("diacritics"), p.rules.matchDiacritics);
        s.setValue(QStringLiteral("regex"), p.rules.regex);
        s.setValue(QStringLiteral("extension"), p.rules.ignoreExtension);
    }
    s.endArray();
}

PresetEditor::PresetEditor(const RenamePreset &preset, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("New Preset"));
    auto *form = new QFormLayout(this);
    m_name = new QLineEdit(preset.name.isEmpty() ? QStringLiteral("New Preset") : preset.name);
    m_name->selectAll();
    m_old = new QLineEdit(preset.rules.oldFormat);
    m_new = new QLineEdit(preset.rules.newFormat);
    form->addRow(I18n::text("&Name:"), m_name);
    form->addRow(I18n::text("Old &Format:"), m_old);
    form->addRow(I18n::text("New For&mat:"), m_new);
    m_case = new QCheckBox(I18n::text("Match c&ase"));
    m_diacritics = new QCheckBox(I18n::text("Match dia&critics"));
    m_regex = new QCheckBox(I18n::text("&Regular expressions"));
    m_extension = new QCheckBox(I18n::text("Ignore e&xtension"));
    m_case->setChecked(preset.rules.matchCase);
    m_diacritics->setChecked(preset.rules.matchDiacritics);
    m_regex->setChecked(preset.rules.regex);
    m_extension->setChecked(preset.rules.ignoreExtension);
    for (QCheckBox *c : {m_case, m_diacritics, m_regex, m_extension}) form->addRow(c);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(buttons);
}

RenamePreset PresetEditor::preset() const {
    RenamePreset p;
    p.name = m_name->text().trimmed();
    p.rules.oldFormat = m_old->text();
    p.rules.newFormat = m_new->text();
    p.rules.matchCase = m_case->isChecked();
    p.rules.matchDiacritics = m_diacritics->isChecked();
    p.rules.regex = m_regex->isChecked();
    p.rules.ignoreExtension = m_extension->isChecked();
    return p;
}

PresetsDialog::PresetsDialog(const QList<RenamePreset> &presets, QWidget *parent) : QDialog(parent), m_presets(presets) {
    setWindowTitle(QStringLiteral("Organize Presets"));
    auto *row = new QHBoxLayout(this);
    m_table = new QTableWidget(0, 3);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Presets"));
    m_table->setHorizontalHeaderLabels({I18n::text("Name"), I18n::text("Old Format"), I18n::text("New Format")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);
    row->addWidget(m_table, 1);
    auto *column = new QVBoxLayout;
    auto button = [&](const QString &text) {
        auto *b = new QPushButton(text);
        column->addWidget(b);
        return b;
    };
    QPushButton *add = button(I18n::text("&New"));
    QPushButton *edit = button(I18n::text("&Edit..."));
    QPushButton *up = button(I18n::text("Mo&ve Up"));
    QPushButton *down = button(I18n::text("Move &Down"));
    QPushButton *del = button(I18n::text("De&lete"));
    column->addSpacing(16);
    QPushButton *import = button(I18n::text("&Import"));
    QPushButton *exp = button(I18n::text("E&xport"));
    column->addStretch(1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    column->addWidget(buttons);
    row->addLayout(column);
    for (QPushButton *b : {edit, up, down, del}) b->setEnabled(false);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this, edit, up, down, del] {
        const bool any = !m_table->selectionModel()->selectedRows().isEmpty();
        for (QPushButton *b : {edit, up, down, del}) b->setEnabled(any);
    });
    connect(add, &QPushButton::clicked, this, [this] {
        PresetEditor editor(RenamePreset{});
        if (editor.exec() == QDialog::Accepted && !editor.preset().name.isEmpty()) this->add(editor.preset());
    });
    connect(edit, &QPushButton::clicked, this, [this] {
        const auto rows = m_table->selectionModel()->selectedRows();
        if (rows.isEmpty()) return;
        PresetEditor editor(m_presets[rows.first().row()]);
        if (editor.exec() == QDialog::Accepted && !editor.preset().name.isEmpty()) {
            m_presets[rows.first().row()] = editor.preset();
            fill();
        }
    });
    connect(up, &QPushButton::clicked, this, [this] { moveSelected(-1); });
    connect(down, &QPushButton::clicked, this, [this] { moveSelected(1); });
    connect(del, &QPushButton::clicked, this, &PresetsDialog::deleteSelected);
    connect(exp, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export Presets"), QStringLiteral("Presets.csv"), QStringLiteral("CSV (*.csv)"));
        if (!file.isEmpty()) Files::save(this, QStringLiteral("Export Presets"), file, exportCsv());
    });
    connect(import, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Import Presets"), QString(), QStringLiteral("CSV (*.csv);;All files (*)"));
        QFile in(file);
        if (!file.isEmpty() && in.open(QIODevice::ReadOnly)) importCsv(in.readAll());
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    fill();
    resize(760, 460);
}

void PresetsDialog::fill() {
    m_table->setRowCount(0);
    for (const RenamePreset &p : std::as_const(m_presets)) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        m_table->setItem(row, 0, new QTableWidgetItem(p.name));
        m_table->setItem(row, 1, new QTableWidgetItem(p.rules.oldFormat));
        m_table->setItem(row, 2, new QTableWidgetItem(p.rules.newFormat));
    }
}

void PresetsDialog::add(const RenamePreset &p) {
    m_presets.append(p);
    fill();
}

void PresetsDialog::moveSelected(int by) {
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    const int at = rows.first().row(), to = at + by;
    if (to < 0 || to >= m_presets.size()) return;
    m_presets.swapItemsAt(at, to);
    fill();
    m_table->selectRow(to);
}

void PresetsDialog::deleteSelected() {
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    m_presets.removeAt(rows.first().row());
    fill();
}

static QString csvField(const QString &s) {
    QString q = s;
    q.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + q + QLatin1Char('"');
}

QByteArray PresetsDialog::exportCsv() const {
    QByteArray out = "Name,Old Format,New Format,Match Case,Match Diacritics,Regular Expressions,Ignore Extension\r\n";
    for (const RenamePreset &p : m_presets)
        out += (csvField(p.name) + QLatin1Char(',') + csvField(p.rules.oldFormat) + QLatin1Char(',') + csvField(p.rules.newFormat) + QStringLiteral(",%1,%2,%3,%4\r\n")
                    .arg(p.rules.matchCase).arg(p.rules.matchDiacritics).arg(p.rules.regex).arg(p.rules.ignoreExtension)).toUtf8();
    return out;
}

int PresetsDialog::importCsv(const QByteArray &bytes) {
    const QList<QStringList> rows = Importer::parseCsv(bytes);
    int added = 0;
    for (int i = 1; i < rows.size(); ++i) {
        const QStringList &r = rows[i];
        if (r.value(0).trimmed().isEmpty()) continue;
        RenamePreset p;
        p.name = r.value(0).trimmed();
        p.rules.oldFormat = r.value(1);
        p.rules.newFormat = r.value(2);
        p.rules.matchCase = r.value(3) == QLatin1String("1");
        p.rules.matchDiacritics = r.value(4) == QLatin1String("1");
        p.rules.regex = r.value(5) == QLatin1String("1");
        p.rules.ignoreExtension = r.value(6) == QLatin1String("1");
        m_presets.append(p);
        ++added;
    }
    fill();
    return added;
}

namespace {
QList<QPair<QString, QString>> renamePropertyRows() {
    QList<QPair<QString, QString>> rows;
    for (const QString &name : EditDialogs::renameProperties()) rows.append({name, QStringLiteral("File")});
    return rows;
}
struct PropertyFact { QString type, canonical, groups; bool advanced; };
const QMap<QString, PropertyFact> &propertyCatalog() {
    static const QMap<QString, PropertyFact> catalog = {
#include "propertycatalog.inc"
    };
    return catalog;
}
PropertyFact propertyFact(const QString &name, const QString &type) {
    static const QMap<QString, PropertyFact> facts = {
#include "propertyfacts.inc"
    };
    const PropertyFact alias = facts.value(name, {type, name, type == QLatin1String("Metadata") ? QStringLiteral("Document") : type, false});
    return propertyCatalog().value(alias.canonical, alias);
}

}
SelectPropertyDialog::SelectPropertyDialog(QWidget *parent) : SelectPropertyDialog(renamePropertyRows(), 0, parent) {
    for (int row = 0; row < m_table->rowCount(); ++row)
        m_table->item(row, 0)->setData(Qt::UserRole + 3, QLatin1Char('$') + EditDialogs::propertyToken(m_table->item(row, 0)->text()) + QLatin1Char(':'));
}

SelectPropertyDialog::SelectPropertyDialog(const QList<QPair<QString, QString>> &rows, int current, QWidget *parent, bool multiple, bool fullCatalog) : QDialog(parent) {
    setWindowTitle(I18n::text("Select Property"));
    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    auto *searchLabel = new QLabel(I18n::text("&Search:"));
    m_search = new QLineEdit; searchLabel->setBuddy(m_search);
    Tooltips::set(m_search, QStringLiteral("Type part of a property name to narrow the list."), QStringLiteral("selectProperty/search"), 1001);
    top->addWidget(searchLabel); top->addWidget(m_search, 1);
    auto *body = new QHBoxLayout;
    m_categories = new QTreeWidget; setSpokenName(m_categories, QStringLiteral("Categories")); m_categories->setHeaderHidden(true); m_categories->setFixedWidth(200);
    auto *root = new QTreeWidgetItem(m_categories, {QStringLiteral("Everything Properties")});
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Audio")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Content")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Document")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Exif")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("File")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("ID3")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Image")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Index")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("IPTC")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Program")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("QuickTime Metadata")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Search")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Shortcut")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Video")}); group->setData(0, Qt::UserRole, false); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Volume")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("Vorbis Comment")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("XMP")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/pdf")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/vnd.rar")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/x-7z-compressed")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/x-msdownload")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/x-ole-storage")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("application/zip")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/flac")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/midi")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/mpeg")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/ogg")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/wav")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("audio/x-ape")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/bmp")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/gif")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/jpeg")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/png")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/tiff")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/vnd.adobe.photoshop")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/webp")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/x-icon")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/x-pcx")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("image/x-tga")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("message/rfc822")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("text/plain")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("video/avi")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("video/mp4")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("video/x-flv")}); group->setData(0, Qt::UserRole, true); }
    { auto *group = new QTreeWidgetItem(root, {QStringLiteral("video/x-matroska")}); group->setData(0, Qt::UserRole, true); }
    auto *windows = new QTreeWidgetItem(m_categories, {QStringLiteral("Windows Property System")});
    windows->setData(0, Qt::UserRole + 1, true);
    if (!fullCatalog || WindowsProperties::all().isEmpty()) {
        windows->setDisabled(true);
        windows->setToolTip(0, fullCatalog ? QStringLiteral("Windows properties are only on Windows.") : QStringLiteral("Windows properties cannot be used here. Search any of them by its canonical name, such as System.Author:smith."));
    }
    root->setExpanded(true); m_categories->setCurrentItem(root);
    m_table = new QTableWidget(0, 3);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Properties"));
    m_table->setHorizontalHeaderLabels({I18n::text("Name"), I18n::text("Type"), I18n::text("Canonical Name")});
    m_table->setShowGrid(false);
    m_table->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 5);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(multiple ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide(); m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(0, 180); m_table->setColumnWidth(1, 90);
    QSet<QString> included;
    auto append = [&](const QString &label, const PropertyFact &fact, int id) {
        const int row = m_table->rowCount(); m_table->insertRow(row);
        included.insert(fact.canonical);
        auto *name = new QTableWidgetItem(I18n::text(fact.canonical));
        name->setData(Qt::UserRole, id);
        name->setData(Qt::UserRole + 1, fact.groups.split(QLatin1Char('|')));
        name->setData(Qt::UserRole + 2, fact.advanced);
        m_table->setItem(row, 0, name); m_table->setItem(row, 1, new QTableWidgetItem(I18n::text(fact.type)));
        m_table->setItem(row, 2, new QTableWidgetItem(fact.canonical));
        if (id < 0) {
            const QString reason = QStringLiteral("%1 is not supplied by the current Everywhere service. This property is listed for compatibility and cannot be added yet.").arg(label);
            for (int column = 0; column < 3; ++column) { auto *cell = m_table->item(row, column); cell->setFlags(cell->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable)); cell->setToolTip(reason); }
        }
    };
    for (int index = 0; index < rows.size(); ++index) if (!rows[index].first.isEmpty()) append(rows[index].first, propertyFact(rows[index].first, rows[index].second), index);
    // Windows' own properties, shown by the name Windows gives them; chosen ids map to column slots (WindowsProperties).
    if (fullCatalog) {
        const auto &properties = WindowsProperties::all();
        for (int at = 0; at < properties.size(); ++at) {
            const int row = m_table->rowCount(); m_table->insertRow(row);
            auto *name = new QTableWidgetItem(properties[at].display);
            name->setData(Qt::UserRole, WindowsProperties::ChoiceBase + at);
            name->setData(Qt::UserRole + 1, QStringList{QStringLiteral("Windows Property System")});
            name->setData(Qt::UserRole + 2, false);
            m_table->setItem(row, 0, name); m_table->setItem(row, 1, new QTableWidgetItem(I18n::text(properties[at].type)));
            m_table->setItem(row, 2, new QTableWidgetItem(properties[at].canonical));
        }
    }
    if (fullCatalog) for (auto it = propertyCatalog().cbegin(); it != propertyCatalog().cend(); ++it) if (!included.contains(it.value().canonical)) append(it.key(), it.value(), -1);
    m_table->setSortingEnabled(true); m_table->sortItems(0);
    body->addWidget(m_categories);
    auto *right = new QVBoxLayout; right->addLayout(top); right->addWidget(m_table, 1); body->addLayout(right, 1); layout->addLayout(body, 1);
    m_advanced = new QCheckBox(I18n::text("Show &advanced properties"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *footer = new QHBoxLayout; footer->addWidget(m_advanced); footer->addStretch(); footer->addWidget(buttons); layout->addLayout(footer);
    connect(m_search, &QLineEdit::textChanged, this, &SelectPropertyDialog::filterProperties);
    connect(m_categories, &QTreeWidget::currentItemChanged, this, &SelectPropertyDialog::filterProperties);
    connect(m_advanced, &QCheckBox::toggled, this, &SelectPropertyDialog::filterProperties);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { m_ok->setEnabled(selectedRow() >= 0); });
    connect(m_table, &QTableWidget::itemDoubleClicked, this, [this] { if (selectedRow() >= 0) accept(); });
    for (int row = 0; row < m_table->rowCount(); ++row) if (m_table->item(row, 0)->data(Qt::UserRole).toInt() == current) {
        m_advanced->setChecked(m_table->item(row, 0)->data(Qt::UserRole + 2).toBool());
        m_table->selectRow(row); break;
    }
    filterProperties(); resize(800, 500);
}
void SelectPropertyDialog::filterProperties() {
    QTreeWidgetItem *root = m_categories->topLevelItem(0);
    for (int at = 0; at < root->childCount(); ++at) {
        QTreeWidgetItem *category = root->child(at);
        const bool hidden = !m_advanced->isChecked() && category->data(0, Qt::UserRole).toBool();
        if (hidden && m_categories->currentItem() == category) { m_categories->setCurrentItem(root); return; }
        category->setHidden(hidden);
    }
    const QTreeWidgetItem *current = m_categories->currentItem();
    const bool windows = current && current->data(0, Qt::UserRole + 1).toBool();
    const QString group = windows || (current && current->parent()) ? current->text(0) : QString();
    const QString needle = m_search->text().trimmed();
    int first = -1;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QTableWidgetItem *name = m_table->item(row, 0);
        // Everything Properties lists its own; Windows Property System only Windows'.
        const bool windowsRow = name->data(Qt::UserRole).toInt() >= WindowsProperties::ChoiceBase;
        const bool matches = (group.isEmpty() ? !windowsRow : name->data(Qt::UserRole + 1).toStringList().contains(group)) &&
                             (m_advanced->isChecked() || !name->data(Qt::UserRole + 2).toBool()) &&
                             (needle.isEmpty() || name->text().contains(needle, Qt::CaseInsensitive) || m_table->item(row, 2)->text().contains(needle, Qt::CaseInsensitive));
        m_table->setRowHidden(row, !matches);
        if (matches && first < 0 && name->flags().testFlag(Qt::ItemIsSelectable) && name->flags().testFlag(Qt::ItemIsEnabled)) first = row;
    }
    if (selectedRow() < 0) {
        m_table->clearSelection(); if (first >= 0) m_table->selectRow(first);
    }
    m_ok->setEnabled(selectedRow() >= 0);
}
QList<int> SelectPropertyDialog::selectedRows() const {
    auto rows = m_table->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(), [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
    QList<int> out;
    for (const auto &row : rows) if (!m_table->isRowHidden(row.row())) { const auto *item = m_table->item(row.row(), 0); if (item->flags().testFlag(Qt::ItemIsSelectable) && item->flags().testFlag(Qt::ItemIsEnabled) && item->data(Qt::UserRole).toInt() >= 0) out << item->data(Qt::UserRole).toInt(); }
    return out;
}
int SelectPropertyDialog::selectedRow() const {
    const QList<int> rows = selectedRows();
    return rows.isEmpty() ? -1 : rows.first();
}

QString SelectPropertyDialog::property() const {
    const auto rows = m_table->selectionModel()->selectedRows();
    return selectedRow() < 0 ? QString() : m_table->item(rows.first().row(), 0)->data(Qt::UserRole + 3).toString();
}

AdvancedRenameDialog::AdvancedRenameDialog(const QStringList &paths, bool fullPath, const QString &title, const QString &presetKey, QWidget *parent)
    : QDialog(parent), m_paths(paths), m_key(presetKey), m_full(fullPath) {
    setWindowTitle(title);
    for (const QString &p : paths) m_names << (fullPath ? p : QFileInfo(p).fileName());
    auto *layout = new QVBoxLayout(this);
    auto *oldNamesLabel = new QLabel(I18n::text("&Old filenames:"));
    layout->addWidget(oldNamesLabel);
    auto *oldNames = new QPlainTextEdit(m_names.join(QLatin1Char('\n')));
    oldNames->setReadOnly(true);
    oldNames->setLineWrapMode(QPlainTextEdit::NoWrap);
    oldNamesLabel->setBuddy(oldNames);
    layout->addWidget(oldNames, 1);
    auto *form = new QGridLayout;
    auto arrow = [] {
        auto *b = new QToolButton;
        b->setArrowType(Qt::RightArrow);
        b->setPopupMode(QToolButton::InstantPopup);
        return b;
    };
    m_old = new QComboBox;
    m_old->setEditable(true);
    m_new = new QComboBox;
    m_new->setEditable(true);
    auto *oldArrow = arrow(), *newArrow = arrow();
    setSpokenName(oldArrow, QStringLiteral("Old &format:"), QStringLiteral("Expressions"));
    setSpokenName(newArrow, QStringLiteral("New for&mat:"), QStringLiteral("Expressions"));
    m_oldMenu = new QMenu(oldArrow);
    m_newMenu = new QMenu(newArrow);
    oldArrow->setMenu(m_oldMenu);
    newArrow->setMenu(m_newMenu);
    Tooltips::set(oldArrow, QStringLiteral("Open the old-format expression menu (Ctrl+Space)."), QStringLiteral("rename/oldMenu"), 1003);
    Tooltips::set(newArrow, QStringLiteral("Open the new-format expression menu (Ctrl+Space)."), QStringLiteral("rename/newMenu"), 1008);
    auto expressionKey = [](QComboBox *box, QToolButton *button) {
        auto *shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Space), box);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        QObject::connect(shortcut, &QShortcut::activated, button, &QToolButton::showMenu);
    };
    expressionKey(m_old, oldArrow); expressionKey(m_new, newArrow);
    Tooltips::set(m_old, QStringLiteral("Pattern used to match existing filenames. Captures can be referenced by the new format."), QStringLiteral("rename/oldFormat"), 1002);
    Tooltips::set(m_new, QStringLiteral("Pattern used to generate new filenames for the entries matching the old format. Review the preview before applying."), QStringLiteral("rename/newFormat"), 1007);

    auto *oldLabel = new QLabel(I18n::text("Old &format:"));
    oldLabel->setBuddy(m_old);
    auto *newLabel = new QLabel(I18n::text("New for&mat:"));
    newLabel->setBuddy(m_new);
    form->addWidget(oldLabel, 0, 0);
    form->addWidget(m_old, 0, 1);
    form->addWidget(oldArrow, 0, 2);
    form->addWidget(newLabel, 1, 0);
    form->addWidget(m_new, 1, 1);
    form->addWidget(newArrow, 1, 2);
    form->setColumnStretch(1, 1);
    layout->addLayout(form);
    m_case = new QCheckBox(I18n::text("Match &case"));
    m_diacritics = new QCheckBox(I18n::text("Match &diacritics"));
    m_regex = new QCheckBox(I18n::text("&Regular expressions"));
    m_extension = new QCheckBox(I18n::text("Ignore &extension"));
    for (QCheckBox *c : {m_case, m_diacritics, m_regex, m_extension}) layout->addWidget(c);
    Tooltips::set(m_case, QStringLiteral("Distinguish uppercase and lowercase when matching the old format."), QStringLiteral("rename/case"), 1010);
    Tooltips::set(m_diacritics, QStringLiteral("Distinguish accented and unaccented characters when matching the old format."), QStringLiteral("rename/diacritics"), 1070);
    Tooltips::set(m_regex, QStringLiteral("Treat the old format as a regular expression."), QStringLiteral("rename/regex"), 1011);
    Tooltips::set(m_extension, QStringLiteral("Keep file extensions separate from the filename pattern."), QStringLiteral("rename/extension"), 1083);

    auto *newNamesLabel = new QLabel(I18n::text("&New filenames:"));
    layout->addWidget(newNamesLabel);
    m_preview = new QPlainTextEdit;
    m_preview->setReadOnly(true);
    m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    newNamesLabel->setBuddy(m_preview);
    layout->addWidget(m_preview, 1);
    auto *bottom = new QHBoxLayout;
    auto *presets = new QPushButton(I18n::text("&Presets"));
    Tooltips::set(presets, QStringLiteral("Load, save, or organize a reusable operation preset."), QStringLiteral("rename/presets"), 1084);
    m_presetsMenu = new QMenu(presets);
    presets->setMenu(m_presetsMenu);
    bottom->addWidget(presets);
    bottom->addStretch(1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    bottom->addWidget(buttons);
    layout->addLayout(bottom);
    // As in E0 both formats begin as the (first) name.
    m_old->setEditText(m_names.value(0, QStringLiteral("%1")));
    m_new->setEditText(m_names.value(0, QStringLiteral("%1")));
    buttons->button(QDialogButtonBox::Ok)->setEnabled(!m_names.isEmpty());
    connect(m_old, &QComboBox::editTextChanged, this, [this] { update(); });
    connect(m_new, &QComboBox::editTextChanged, this, [this] { update(); });
    for (QCheckBox *c : {m_case, m_diacritics, m_regex, m_extension}) connect(c, &QCheckBox::toggled, this, [this] { update(); });
    // The menus depend on whether regular expressions are on, and the presets on what is saved.
    connect(m_regex, &QCheckBox::toggled, this, [this] {
        buildOld();
        buildNew();
    });
    connect(m_presetsMenu, &QMenu::aboutToShow, this, [this] { buildPresets(); });
    buildOld();
    buildNew();
    buildPresets();
    update();
    resize(640, 560);
}

// Puts text into a format box at the cursor; the cursor then goes back `cursorBack` characters.
void AdvancedRenameDialog::insertInto(QComboBox *box, const QString &text, int cursorBack) {
    QLineEdit *edit = box->lineEdit();
    edit->insert(text);
    if (cursorBack > 0) edit->setCursorPosition(edit->cursorPosition() - cursorBack);
    edit->setFocus();
}

void AdvancedRenameDialog::buildOld() {
    m_oldMenu->clear();
    auto item = [this](const QString &label, const QString &text, int back = 0) { m_oldMenu->addAction(label, this, [this, text, back] { insertInto(m_old, text, back); }); };
    if (!m_regex->isChecked()) {
        for (int i = 1; i <= 9; ++i) item(QStringLiteral("%%1   Match any number of characters and save the match in variable %1").arg(i), QStringLiteral("%%1").arg(i));
        m_oldMenu->addSeparator();
        item(QStringLiteral("%%   Match a single literal %"), QStringLiteral("%%"));
        return;
    }
    item(QStringLiteral("(.*?) Match and save any number of characters (lazy)"), QStringLiteral("(.*?)"));
    item(QStringLiteral("(.*)  Match and save any number of characters (greedy)"), QStringLiteral("(.*)"));
    m_oldMenu->addSeparator();
    item(QStringLiteral(".    Any single character"), QStringLiteral("."));
    item(QStringLiteral("*    Zero or more times"), QStringLiteral("*"));
    item(QStringLiteral("+    One or more times"), QStringLiteral("+"));
    item(QStringLiteral("^    Beginning of filename"), QStringLiteral("^"));
    item(QStringLiteral("$    End of filename"), QStringLiteral("$"));
    item(QStringLiteral("\\b   Word boundary"), QStringLiteral("\\b"));
    m_oldMenu->addSeparator();
    item(QStringLiteral("[ ]  Any one character in the set"), QStringLiteral("[]"), 1);
    item(QStringLiteral("[^ ] Any one character not in the set"), QStringLiteral("[^]"), 1);
    item(QStringLiteral("|    Or"), QStringLiteral("|"));
    item(QStringLiteral("\\    Escape special character"), QStringLiteral("\\"));
    item(QStringLiteral("( )  Save the subexpression match"), QStringLiteral("()"), 1);
    m_oldMenu->addSeparator();
    QAction *help = m_oldMenu->addAction(QStringLiteral("Help..."), this, [this] {
        QDialog d(this);
        d.setWindowTitle(I18n::text("Regular Expression Syntax"));
        auto *l = new QVBoxLayout(&d);
        auto *t = new QPlainTextEdit(QStringLiteral(". any character\n* zero or more times\n+ one or more times\n? zero or one time (or lazy after * or +)\n^ beginning of the name\n$ end of the name\n\\b word boundary\n[abc] one of a set, [^abc] not in the set\na|b either\n(...) save the match: \\1 to \\9 in the new format\n\\0 in the new format is all that matched"));
        t->setReadOnly(true);
        l->addWidget(t);
        auto *b = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);
        l->addWidget(b);
        d.resize(460, 320);
        d.exec();
    });
    help->setShortcut(QKeySequence(Qt::Key_F1));
}

void AdvancedRenameDialog::buildNew() {
    m_newMenu->clear();
    auto item = [this](const QString &label, const QString &text, int back = 0) { m_newMenu->addAction(label, this, [this, text, back] { insertInto(m_new, text, back); }); };
    if (!m_regex->isChecked()) {
        for (int i = 1; i <= 9; ++i) item(QStringLiteral("%%1   replace with saved match in variable %1").arg(i), QStringLiteral("%%1").arg(i));
        m_newMenu->addSeparator();
        item(QStringLiteral("%%   A single literal %"), QStringLiteral("%%"));
    } else {
        item(QStringLiteral("\\0   Text matched in old format"), QStringLiteral("\\0"));
        for (int i = 1; i <= 9; ++i) item(QStringLiteral("\\%1   Saved match %1").arg(i), QStringLiteral("\\%1").arg(i));
        m_newMenu->addSeparator();
        item(QStringLiteral("\\    Escape special character"), QStringLiteral("\\"));
    }
    m_newMenu->addSeparator();
    item(QStringLiteral("$number:   The order number of the filename"), QStringLiteral("$number:"));
    item(QStringLiteral("$count:   The total number of filenames"), QStringLiteral("$count:"));
    item(QStringLiteral("<uppercase:...>   Convert to uppercase"), QStringLiteral("<uppercase:>"), 1);
    item(QStringLiteral("<lowercase:...>   Convert to lowercase"), QStringLiteral("<lowercase:>"), 1);
    item(QStringLiteral("<titlecase:...>   Convert to title case"), QStringLiteral("<titlecase:>"), 1);
    m_newMenu->addAction(QStringLiteral("Insert Property..."), this, [this] {
        SelectPropertyDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted && !dialog.property().isEmpty()) insertInto(m_new, dialog.property());
    });
}

void AdvancedRenameDialog::buildPresets() {
    m_presetsMenu->clear();
    const QList<RenamePreset> presets = loadRenamePresets(m_key);
    for (const RenamePreset &p : presets) m_presetsMenu->addAction(QString(p.name).replace(QLatin1Char('&'), QStringLiteral("&&")), this, [this, p] { setRules(p.rules); });
    if (!presets.isEmpty()) m_presetsMenu->addSeparator();
    m_presetsMenu->addAction(QStringLiteral("Add to Presets..."), this, [this] {
        RenamePreset current;
        current.rules = rules();
        PresetEditor editor(current, this);
        if (editor.exec() != QDialog::Accepted || editor.preset().name.isEmpty()) return;
        QList<RenamePreset> all = loadRenamePresets(m_key);
        all.append(editor.preset());
        saveRenamePresets(m_key, all);
    });
    m_presetsMenu->addAction(QStringLiteral("Organize Presets..."), this, [this] {
        PresetsDialog dialog(loadRenamePresets(m_key), this);
        if (dialog.exec() == QDialog::Accepted) saveRenamePresets(m_key, dialog.presets());
    });
}

EditDialogs::RenameRules AdvancedRenameDialog::rules() const {
    EditDialogs::RenameRules r;
    r.oldFormat = m_old->currentText();
    r.newFormat = m_new->currentText();
    r.matchCase = m_case->isChecked();
    r.matchDiacritics = m_diacritics->isChecked();
    r.regex = m_regex->isChecked();
    r.ignoreExtension = m_extension->isChecked();
    return r;
}

void AdvancedRenameDialog::setRules(const EditDialogs::RenameRules &r) {
    m_case->setChecked(r.matchCase);
    m_diacritics->setChecked(r.matchDiacritics);
    m_regex->setChecked(r.regex);
    m_extension->setChecked(r.ignoreExtension);
    setFormats(r.oldFormat, r.newFormat);
}

QStringList AdvancedRenameDialog::newNames() const {
    QStringList out;
    const EditDialogs::RenameRules r = rules();
    for (int i = 0; i < m_names.size(); ++i) out << EditDialogs::renamed(m_names[i], r, i + 1, static_cast<int>(m_names.size()), m_paths[i]);
    return out;
}

void AdvancedRenameDialog::setFormats(const QString &oldFormat, const QString &newFormat) {
    m_old->setEditText(oldFormat);
    m_new->setEditText(newFormat);
}

void AdvancedRenameDialog::update() { m_preview->setPlainText(newNames().join(QLatin1Char('\n'))); }

AdvancedSortDialog::AdvancedSortDialog(const QList<QPair<int, QString>> &choices, const QList<QPair<int, bool>> &current, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Advanced Sort"));
    setMinimumWidth(420);
    auto *layout = new QVBoxLayout(this);
    for (int level = 0; level < 3; ++level) {
        auto *box = new QGroupBox(level == 0 ? QStringLiteral("Sort by") : QStringLiteral("Then by"));
        auto *row = new QHBoxLayout(box);
        m_combo[level] = new QComboBox;
        m_combo[level]->setAccessibleName(box->title());
        m_combo[level]->addItem(I18n::text("(none)"), -1);
        for (const auto &c : choices) m_combo[level]->addItem(c.second, c.first);
        m_ascending[level] = new QRadioButton(I18n::text("Ascending"));
        m_descending[level] = new QRadioButton(I18n::text("Descending"));
        Tooltips::set(m_combo[level], QStringLiteral("Choose the %1 sort property.").arg(level == 0 ? QStringLiteral("primary") : level == 1 ? QStringLiteral("secondary") : QStringLiteral("tertiary")), QStringLiteral("advancedSort/property%1").arg(level), 1001 + level * 4);
        Tooltips::set(m_ascending[level], QStringLiteral("Order this property from lowest to highest."), QStringLiteral("advancedSort/ascending%1").arg(level), 1002 + level * 4);
        Tooltips::set(m_descending[level], QStringLiteral("Order this property from highest to lowest."), QStringLiteral("advancedSort/descending%1").arg(level), 1003 + level * 4);
        m_ascending[level]->setChecked(true);
        auto *order = new QVBoxLayout;
        order->addWidget(m_ascending[level]);
        order->addWidget(m_descending[level]);
        row->addWidget(m_combo[level], 1);
        row->addLayout(order);
        layout->addWidget(box);
        if (level < current.size()) {
            m_combo[level]->setCurrentIndex(qMax(0, m_combo[level]->findData(current[level].first)));
            (current[level].second ? m_descending[level] : m_ascending[level])->setChecked(true);
        }
        connect(m_combo[level], &QComboBox::currentIndexChanged, this, [this] { update(); });
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    update();
}

// A level can be set only when the one before it is, and the order matters only for a level that is set.
void AdvancedSortDialog::update() {
    bool open = true;
    for (int level = 0; level < 3; ++level) {
        m_combo[level]->setEnabled(open);
        const bool set = open && m_combo[level]->currentData().toInt() >= 0;
        m_ascending[level]->setEnabled(set);
        m_descending[level]->setEnabled(set);
        if (!set && level > 0 && m_combo[level]->currentIndex() != 0) {
            const QSignalBlocker block(m_combo[level]);
            m_combo[level]->setCurrentIndex(0);
        }
        open = set;
    }
    m_ok->setEnabled(m_combo[0]->currentData().toInt() >= 0);
}

QList<QPair<int, bool>> AdvancedSortDialog::keys() const {
    QList<QPair<int, bool>> out;
    for (int level = 0; level < 3; ++level) {
        const int column = m_combo[level]->currentData().toInt();
        if (column < 0 || !m_combo[level]->isEnabled()) break;
        out.append({column, m_descending[level]->isChecked()});
    }
    return out;
}
