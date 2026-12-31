#include "resultcolors.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include "i18n.h"
#include "look.h"
#include "resultmodel.h"

namespace ResultColors {
namespace {

constexpr int MaxRules = 1000;

QJsonArray list(const QString &json) { return QJsonDocument::fromJson(json.toUtf8()).array(); }

QString write(const QJsonArray &rows) {
    return rows.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

// 1 and 0, true and false, and either as text; `missing` when it is not there.
int flag(const QJsonValue &v, int missing) {
    if (v.isBool()) return v.toBool() ? 1 : 0;
    if (v.isDouble()) return v.toInt() != 0;
    if (v.isString() && !v.toString().trimmed().isEmpty()) return v.toString().trimmed() != QLatin1String("0");
    return missing;
}

void readColors(const QJsonObject &o, QString *light, QString *dark) {
    *light = Look::hexColorText(o.value(QStringLiteral("foreground_color")).toString());
    *dark = Look::hexColorText(o.value(QStringLiteral("foreground_dark_color")).toString());
    if (dark->isEmpty()) *dark = Look::hexColorText(o.value(QStringLiteral("dark_foreground_color")).toString());
}

void writeColors(QJsonObject *o, const QString &light, const QString &dark) {
    if (!light.isEmpty()) o->insert(QStringLiteral("foreground_color"), light);
    if (!dark.isEmpty()) o->insert(QStringLiteral("foreground_dark_color"), dark);
}

// The parts between semicolons; double quotes keep one, and `\` keeps the next character inside them.
QStringList parts(const QString &text) {
    QStringList out{QString()};
    bool quoted = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == QLatin1Char('"')) quoted = !quoted;
        else if (c == QLatin1Char('\\') && quoted && i + 1 < text.size()) out.last() += text[++i];
        else if (c == QLatin1Char(';') && !quoted) out << QString();
        else out.last() += c;
    }
    return out;
}

// A name's letters and digits only: "Date-Modified" is "Date Modified".
QString bare(const QString &name) {
    QString out;
    for (const QChar c : name)
        if (c.isLetterOrNumber()) out += c.toLower();
    return out;
}

}  // namespace

QList<ColumnColor> columnsFrom(const QString &json) {
    QList<ColumnColor> out;
    for (const QJsonValue &v : list(json)) {
        const QJsonObject o = v.toObject();
        ColumnColor c;
        c.name = o.value(QStringLiteral("name")).toString().trimmed().left(256);
        readColors(o, &c.light, &c.dark);
        c.bold = flag(o.value(QStringLiteral("bold")), -1);
        if (!c.name.isEmpty() && out.size() < MaxRules) out << c;
    }
    return out;
}

QString toJson(const QList<ColumnColor> &colors) {
    QJsonArray rows;
    for (const ColumnColor &c : colors) {
        QJsonObject o{{QStringLiteral("name"), QString(c.name).replace(QLatin1Char(' '), QLatin1Char('-'))}};
        writeColors(&o, c.light, c.dark);
        if (c.bold >= 0) o.insert(QStringLiteral("bold"), c.bold);
        rows << o;
    }
    return write(rows);
}

QList<Filter> filtersFrom(const QString &json) {
    QList<Filter> out;
    for (const QJsonValue &v : list(json)) {
        const QJsonObject o = v.toObject();
        Filter f;
        f.pattern = o.value(QStringLiteral("filter")).toString().left(4096);
        // With neither named, files: what the older lists meant by no type.
        const int files = flag(o.value(QStringLiteral("include_files")), -1), folders = flag(o.value(QStringLiteral("include_folders")), -1);
        f.folders = folders == 1;
        f.files = files == 1 || (files < 0 && folders < 0);
        readColors(o, &f.light, &f.dark);
        if (!f.pattern.isEmpty() && out.size() < MaxRules) out << f;
    }
    return out;
}

QString toJson(const QList<Filter> &filters) {
    QJsonArray rows;
    for (const Filter &f : filters) {
        QJsonObject o{{QStringLiteral("filter"), f.pattern}, {QStringLiteral("include_files"), f.files ? 1 : 0}, {QStringLiteral("include_folders"), f.folders ? 1 : 0}};
        writeColors(&o, f.light, f.dark);
        rows << o;
    }
    return write(rows);
}

QList<Filter> filtersFromLists(const QString &patterns, const QString &light, const QString &dark, const QString &types) {
    const QStringList names = parts(patterns), lights = parts(light), darks = parts(dark), kinds = parts(types);
    QList<Filter> out;
    for (int i = 0; i < names.size() && out.size() < MaxRules; ++i) {
        // 1 is folders, 2 files and 3 both; 0 is files too.
        const int kind = kinds.value(i).trimmed().toInt();
        Filter f;
        f.pattern = names[i].trimmed().left(4096);
        f.files = kind != 1;
        f.folders = kind == 1 || kind == 3;
        f.light = Look::hexColorText(lights.value(i));
        f.dark = Look::hexColorText(darks.value(i));
        if (!f.pattern.isEmpty()) out << f;
    }
    return out;
}

int columnOf(const QString &name) {
    static const QHash<QString, int> known = [] {
        QHash<QString, int> out;
        for (int c = 0; c < ResultModel::ColumnCount; ++c) {
            const QString title = bare(ResultModel::columnTitle(c));
            if (!title.isEmpty() && !out.contains(title)) out.insert(title, c);
        }
        // The short names a search has for them.
        const struct { const char *name; const char *title; } others[] = {
            {"dm", "datemodified"}, {"dc", "datecreated"}, {"da", "dateaccessed"}, {"rc", "daterecentlychanged"}, {"dr", "daterun"},
            {"ext", "extension"}, {"attr", "attributes"}, {"attrib", "attributes"}, {"attribute", "attributes"}, {"location", "path"}};
        for (const auto &o : others)
            if (out.contains(QLatin1String(o.title)) && !out.contains(QLatin1String(o.name))) out.insert(QLatin1String(o.name), out.value(QLatin1String(o.title)));
        return out;
    }();
    return known.value(bare(name), -1);
}

QList<Filter> filtersForNames(const QString &files, const QString &folders) {
    QList<Filter> out;
    const auto add = [&out](const QString &pattern) {
        Filter f;
        f.pattern = pattern;
        f.light = f.dark = QStringLiteral("#000000");
        out << f;
    };
    for (const QString &file : files.split(QLatin1Char(';'), Qt::SkipEmptyParts))
        if (!file.trimmed().isEmpty()) add(file.trimmed());
    for (QString folder : folders.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        folder = folder.trimmed();
        if (folder.isEmpty()) continue;
        while (folder.endsWith(QLatin1Char('/')) || folder.endsWith(QLatin1Char('\\'))) folder.chop(1);
        add(folder + QStringLiteral("/**"));
    }
    return out;
}

Matcher::Matcher(const QList<Filter> &filters, bool dark) {
    for (const Filter &f : filters) {
        // A rule without a color for this theme leaves the results it matches to the rules after it.
        const QColor color(dark ? f.dark : f.light);
        if (!color.isValid() || (!f.files && !f.folders)) continue;
        static const QString prefix = QStringLiteral("regex:");
        QString pattern = f.pattern;
        bool wholePath;
        if (pattern.startsWith(prefix, Qt::CaseInsensitive)) {
            pattern.remove(0, prefix.size());
            // An escaped `\` is the separator of a pattern written on Windows; paths have `/` here.
            wholePath = pattern.contains(QLatin1Char('/')) || pattern.contains(QLatin1String("\\\\"));
            pattern.replace(QLatin1String("\\\\"), QLatin1String("/"));
        } else {
            pattern.replace(QLatin1Char('\\'), QLatin1Char('/'));
            wholePath = pattern.contains(QLatin1Char('/'));
            QString text;
            for (int i = 0; i < pattern.size(); ++i) {
                const QChar c = pattern[i];
                if (c == QLatin1Char('*')) {
                    const bool all = i + 1 < pattern.size() && pattern[i + 1] == QLatin1Char('*');
                    while (i + 1 < pattern.size() && pattern[i + 1] == QLatin1Char('*')) ++i;
                    text += all ? QStringLiteral(".*") : QStringLiteral("[^/]*");
                } else if (c == QLatin1Char('?')) {
                    text += QStringLiteral("[^/]");
                } else {
                    text += QRegularExpression::escape(QString(c));
                }
            }
            pattern = QRegularExpression::anchoredPattern(text);
        }
        const QRegularExpression made(pattern, QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
        if (made.isValid()) m_rules.append({made, wholePath, f.files, f.folders, color});
    }
}

QColor Matcher::color(const QString &path, bool folder) const {
    if (m_rules.isEmpty()) return {};
    const QString key = (folder ? QLatin1Char('d') : QLatin1Char('f')) + path;
    const auto known = m_known.constFind(key);
    if (known != m_known.constEnd()) return *known;
    const QString name = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
    QColor found;
    for (const Rule &rule : m_rules) {
        if (!(folder ? rule.folders : rule.files) || !rule.pattern.match(rule.wholePath || name.isEmpty() ? path : name).hasMatch()) continue;
        found = rule.color;
        break;
    }
    // Every cell of the rows on screen asks, again with each repaint.
    if (m_known.size() > 5000) m_known.clear();
    m_known.insert(key, found);
    return found;
}

namespace {
// The table's columns.
enum { NameCell = 0 };
int lightCell(Editor::Kind kind) { return kind == Editor::Columns ? 1 : 3; }
int darkCell(Editor::Kind kind) { return lightCell(kind) + 1; }
constexpr int BoldCell = 3, FilesCell = 1, FoldersCell = 2;

QTableWidgetItem *checkItem(bool on) {
    auto *item = new QTableWidgetItem;
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    return item;
}
}  // namespace

Editor::Editor(Kind kind, const QString &json, QWidget *parent) : QDialog(parent), m_kind(kind) {
    setWindowTitle(kind == Columns ? I18n::text("Column Colors") : I18n::text("Color Filters"));
    resize(620, 360);
    auto *box = new QVBoxLayout(this);
    auto *hint = new QLabel(kind == Columns
                                ? I18n::text("The text color of a column. A color left empty is the usual one.")
                                : I18n::text("The text color of results by their name: wildcards, or regex: and a regular expression. With a / the whole path is "
                                             "compared: /folder/* is what is directly in the folder, /folder/** everything below it. The first that matches counts."));
    hint->setWordWrap(true);
    box->addWidget(hint);
    m_table = new QTableWidget(0, kind == Columns ? 4 : 5);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    m_table->setObjectName(kind == Columns ? QStringLiteral("columnColors") : QStringLiteral("colorFilters"));
    m_table->setAccessibleName(windowTitle());
    m_table->setHorizontalHeaderLabels(kind == Columns
                                           ? QStringList{I18n::text("Column"), I18n::text("Color"), I18n::text("Dark color"), I18n::text("Bold")}
                                           : QStringList{I18n::text("Filter"), I18n::text("Files"), I18n::text("Folders"), I18n::text("Color"), I18n::text("Dark color")});
    m_table->horizontalHeader()->setSectionResizeMode(NameCell, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    box->addWidget(m_table, 1);
    auto *row = new QHBoxLayout;
    auto button = [&](const QString &text, const char *name, auto what) {
        auto *b = new QPushButton(text);
        b->setObjectName(QString::fromLatin1(name));
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, what);
        row->addWidget(b);
    };
    button(I18n::text("&Add"), "add", [this] {
        addRow(m_table->rowCount());
        m_table->setCurrentCell(m_table->rowCount() - 1, NameCell);
    });
    button(I18n::text("&Remove"), "remove", [this] { m_table->removeRow(m_table->currentRow()); });
    button(I18n::text("Move &Up"), "up", [this] { move(-1); });
    button(I18n::text("Move &Down"), "down", [this] { move(1); });
    button(I18n::text("&Choose Color..."), "choose", [this] { chooseColor(); });
    row->addStretch(1);
    box->addLayout(row);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    box->addWidget(buttons);
    connect(m_table, &QTableWidget::cellChanged, this, [this](int at, int column) { showColor(at, column); });

    if (kind == Columns) {
        for (const ColumnColor &c : columnsFrom(json)) {
            const int at = m_table->rowCount();
            addRow(at);
            auto *names = static_cast<QComboBox *>(m_table->cellWidget(at, NameCell));
            const int column = columnOf(c.name), index = column < 0 ? -1 : names->findData(column);
            if (index < 0) names->addItem(c.name, -1);
            names->setCurrentIndex(index < 0 ? names->count() - 1 : index);
            m_table->item(at, lightCell(kind))->setText(c.light);
            m_table->item(at, darkCell(kind))->setText(c.dark);
            static_cast<QComboBox *>(m_table->cellWidget(at, BoldCell))->setCurrentIndex(c.bold + 1);
        }
    } else {
        for (const Filter &f : filtersFrom(json)) {
            const int at = m_table->rowCount();
            addRow(at);
            m_table->item(at, NameCell)->setText(f.pattern);
            m_table->item(at, FilesCell)->setCheckState(f.files ? Qt::Checked : Qt::Unchecked);
            m_table->item(at, FoldersCell)->setCheckState(f.folders ? Qt::Checked : Qt::Unchecked);
            m_table->item(at, lightCell(kind))->setText(f.light);
            m_table->item(at, darkCell(kind))->setText(f.dark);
        }
    }
}

void Editor::addRow(int at) {
    m_table->insertRow(at);
    for (int c = 0; c < m_table->columnCount(); ++c) m_table->setItem(at, c, new QTableWidgetItem);
    if (m_kind == Filters) {
        m_table->setItem(at, FilesCell, checkItem(true));
        m_table->setItem(at, FoldersCell, checkItem(false));
        return;
    }
    auto *names = new QComboBox;
    QMap<QString, int> titles;
    for (int c = 0; c < ResultModel::ColumnCount; ++c) {
        const QString title = I18n::text(ResultModel::columnTitle(c));
        if (!title.isEmpty() && !titles.contains(title)) titles.insert(title, c);
    }
    for (auto it = titles.cbegin(); it != titles.cend(); ++it) names->addItem(it.key(), it.value());
    names->setCurrentIndex(names->findData(int(ResultModel::Name)));
    names->setAccessibleName(I18n::text("Column"));
    m_table->setCellWidget(at, NameCell, names);
    auto *bold = new QComboBox;
    bold->addItems({I18n::text("Default"), I18n::text("Normal"), I18n::text("Bold")});
    bold->setAccessibleName(I18n::text("Bold"));
    m_table->setCellWidget(at, BoldCell, bold);
}

// The rows are read, put in their new order and shown again: a table cannot move a row with the boxes in it.
void Editor::move(int by) {
    const int from = m_table->currentRow(), to = from + by, column = m_table->currentColumn();
    if (from < 0 || to < 0 || to >= m_table->rowCount()) return;
    for (int c = 0; c < m_table->columnCount(); ++c) {
        auto *a = m_table->takeItem(from, c), *b = m_table->takeItem(to, c);
        m_table->setItem(from, c, b);
        m_table->setItem(to, c, a);
        auto *first = static_cast<QComboBox *>(m_table->cellWidget(from, c)), *second = static_cast<QComboBox *>(m_table->cellWidget(to, c));
        if (!first || !second) continue;
        // A name that is no column here is only in the box that shows it.
        for (auto [one, other] : {std::pair{first, second}, std::pair{second, first}})
            for (int i = 0; i < one->count(); ++i)
                if (other->findText(one->itemText(i)) < 0) other->addItem(one->itemText(i), one->itemData(i));
        const QString text = first->currentText();
        first->setCurrentText(second->currentText());
        second->setCurrentText(text);
    }
    m_table->setCurrentCell(to, column);
}

void Editor::chooseColor() {
    const int row = m_table->currentRow();
    if (row < 0) return;
    int column = m_table->currentColumn();
    if (column != darkCell(m_kind)) column = lightCell(m_kind);
    const QColor c = QColorDialog::getColor(QColor(m_table->item(row, column)->text()), this, I18n::text("Choose a color"));
    if (c.isValid()) m_table->item(row, column)->setText(Look::colorText(c));
}

// A color is shown on itself; text that is none is taken out.
void Editor::showColor(int row, int column) {
    if (column != lightCell(m_kind) && column != darkCell(m_kind)) return;
    QTableWidgetItem *item = m_table->item(row, column);
    if (!item) return;
    const QSignalBlocker quiet(m_table);
    item->setText(Look::hexColorText(item->text()));
    const QColor c(item->text());
    item->setBackground(c.isValid() ? QBrush(c) : QBrush());
    item->setForeground(c.isValid() ? QBrush(qGray(c.rgb()) < 128 ? Qt::white : Qt::black) : QBrush());
}

QString Editor::json() const {
    auto color = [this](int row, int column) { return Look::hexColorText(m_table->item(row, column)->text()); };
    if (m_kind == Columns) {
        QList<ColumnColor> out;
        for (int r = 0; r < m_table->rowCount(); ++r) {
            const auto *names = static_cast<QComboBox *>(m_table->cellWidget(r, NameCell));
            const int column = names->currentData().toInt();
            out << ColumnColor{column < 0 ? names->currentText() : ResultModel::columnTitle(column), color(r, lightCell(m_kind)), color(r, darkCell(m_kind)),
                               static_cast<QComboBox *>(m_table->cellWidget(r, BoldCell))->currentIndex() - 1};
        }
        return toJson(out);
    }
    QList<Filter> out;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        const QString pattern = m_table->item(r, NameCell)->text();
        if (pattern.trimmed().isEmpty()) continue;
        out << Filter{pattern, m_table->item(r, FilesCell)->checkState() == Qt::Checked, m_table->item(r, FoldersCell)->checkState() == Qt::Checked,
                      color(r, lightCell(m_kind)), color(r, darkCell(m_kind))};
    }
    return toJson(out);
}

}  // namespace ResultColors
