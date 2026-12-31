#include "i18n.h"
#include "filtersdialog.h"
#include "tooltips.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QMessageBox>
#include <QSaveFile>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>

#include "filtereditor.h"
#include "importer.h"
#include "resultmodel.h"
#include "spoken.h"

FiltersDialog::FiltersDialog(const QList<Filter> &filters, QWidget *parent) : QDialog(parent), m_filters(filters) {
    setWindowTitle(QStringLiteral("Organize Filters - Everywhere"));
    auto *row = new QHBoxLayout;
    m_table = new QTableWidget(0, 4);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Filters"));
    m_table->setHorizontalHeaderLabels({I18n::text("Name"), I18n::text("Search"), I18n::text("Macro"), I18n::text("Key")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->setShowGrid(false);
    // The search is what varies in length (the extensions of a filter); the rest keep a width that shows them.
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 130);
    m_table->setColumnWidth(2, 100);
    m_table->setColumnWidth(3, 130);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    row->addWidget(m_table, 1);
    auto *column = new QVBoxLayout;
    auto button = [&](const QString &text) {
        auto *b = new QPushButton(text);
        column->addWidget(b);
        return b;
    };
    QPushButton *add = button(I18n::text("&New..."));
    QPushButton *edit = button(I18n::text("&Edit..."));
    edit->setDefault(true);  // Enter edits what is selected, as in Everything; OK closes the window
    QPushButton *up = button(I18n::text("Mo&ve Up"));
    QPushButton *down = button(I18n::text("&Move Down"));
    QPushButton *del = button(I18n::text("&Delete"));
    column->addSpacing(16);
    QPushButton *import = button(I18n::text("&Import..."));
    QPushButton *exp = button(I18n::text("E&xport..."));
    QPushButton *reset = button(I18n::text("&Reset"));
    Tooltips::set(add, QStringLiteral("Create a new filter."), QStringLiteral("filtersdialog/new"), 1010);
    Tooltips::set(edit, QStringLiteral("Edit the selected filter."), QStringLiteral("filtersdialog/edit"), 1011);
    Tooltips::set(del, QStringLiteral("Delete the selected filter. The Everything filter is retained."), QStringLiteral("filtersdialog/delete"), 1012);
    Tooltips::set(up, QStringLiteral("Move the selected filter one position earlier."), QStringLiteral("filtersdialog/up"), 1013);
    Tooltips::set(down, QStringLiteral("Move the selected filter one position later."), QStringLiteral("filtersdialog/down"), 1014);
    Tooltips::set(import, QStringLiteral("Read filters from a CSV file."), QStringLiteral("filtersdialog/import"), 1015);
    Tooltips::set(exp, QStringLiteral("Save filters to a CSV file."), QStringLiteral("filtersdialog/export"), 1016);
    Tooltips::set(reset, QStringLiteral("Replace the filter list with the default filters."), QStringLiteral("filtersdialog/reset"), 1018);
    column->addStretch(1);
    row->addLayout(column);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(row, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QPushButton *b : {edit, up, down, del}) b->setEnabled(false);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this, edit, up, down, del] {
        const auto rows = m_table->selectionModel()->selectedRows();
        const bool any = !rows.isEmpty();
        edit->setEnabled(any);
        del->setEnabled(any && rows.first().row() > 0);  // the first filter (Everything) stays
        up->setEnabled(any && rows.first().row() > 1);
        down->setEnabled(any && rows.first().row() > 0 && rows.first().row() < m_filters.size() - 1);
    });
    connect(add, &QPushButton::clicked, this, [this] {
        Filter f;
        FilterEditor editor(f, this);
        editor.setWindowTitle(I18n::text("New Filter"));
        if (editor.exec() == QDialog::Accepted) this->add(editor.filter());
    });
    auto editSelected = [this] {
        const auto rows = m_table->selectionModel()->selectedRows();
        if (rows.isEmpty()) return;
        FilterEditor editor(m_filters[rows.first().row()], this);
        editor.setWindowTitle(I18n::text("Edit Filter"));
        if (editor.exec() == QDialog::Accepted) {
            const int at = rows.first().row();
            m_filters[at] = editor.filter();
            fill();
            m_table->selectRow(at);
        }
    };
    connect(edit, &QPushButton::clicked, this, editSelected);
    connect(m_table, &QTableWidget::itemDoubleClicked, this, editSelected);
    connect(up, &QPushButton::clicked, this, [this] { moveSelected(-1); });
    connect(down, &QPushButton::clicked, this, [this] { moveSelected(1); });
    connect(del, &QPushButton::clicked, this, &FiltersDialog::deleteSelected);
    connect(reset, &QPushButton::clicked, this, &FiltersDialog::reset);
    connect(exp, &QPushButton::clicked, this, [this] {
        QString error;
        const QByteArray csv = exportCsv(&error);
        if (!error.isEmpty()) { QMessageBox::warning(this, windowTitle(), error); return; }
        const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export Filters"), QStringLiteral("Filters.csv"), QStringLiteral("CSV (*.csv)"));
        if (file.isEmpty()) return;
        QSaveFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(csv) != csv.size() || !out.commit())
            QMessageBox::warning(this, windowTitle(), out.errorString());
    });
    connect(import, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Import Filters"), QString(), QStringLiteral("CSV (*.csv);;All files (*)"));
        QFile in(file);
        if (!file.isEmpty() && in.open(QIODevice::ReadOnly)) importCsv(in.readAll());
    });
    fill();
    resize(720, 520);
}

void FiltersDialog::fill() {
    m_table->setRowCount(0);
    for (const Filter &f : std::as_const(m_filters)) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        m_table->setItem(row, 0, new QTableWidgetItem(f.name));
        m_table->setItem(row, 1, new QTableWidgetItem(f.query));
        m_table->setItem(row, 2, new QTableWidgetItem(f.macro));
        m_table->setItem(row, 3, new QTableWidgetItem(f.key));
    }
}

void FiltersDialog::add(const Filter &f) {
    m_filters.append(f);
    fill();
    m_table->selectRow(static_cast<int>(m_filters.size()) - 1);
}

void FiltersDialog::moveSelected(int by) {
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    const int at = rows.first().row(), to = at + by;
    if (at < 1 || to < 1 || to >= m_filters.size()) return;  // the first filter stays first
    m_filters.swapItemsAt(at, to);
    fill();
    m_table->selectRow(to);
}

void FiltersDialog::deleteSelected() {
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty() || rows.first().row() < 1) return;
    m_filters.removeAt(rows.first().row());
    fill();
}

void FiltersDialog::reset() {
    m_filters = defaultFilters();
    fill();
}

static QString field(const QString &s) {
    QString q = s;
    q.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + q + QLatin1Char('"');
}

QByteArray FiltersDialog::exportCsv(QString *error) const {
    if (error) error->clear();
    QByteArray out = "Name,Case,Whole Word,Path,Diacritics,Prefix,Suffix,Ignore Punctuation,Ignore Whitespace,Regex,Search,Columns,Sort,Descending,View,Macro,Key\r\n";
    auto on = [](int mode) { return QString::number(mode == 1 ? 1 : 0); };
    for (const Filter &f : m_filters) {
        const int key = Importer::keyCode(f.key);
        if (!f.key.isEmpty() && !key) {
            if (error) *error = QStringLiteral("The shortcut for filter \"%1\" cannot be represented in Everything's CSV format. Choose one supported key combination before exporting.").arg(f.name);
            return {};
        }
        QStringList columns;
        for (int c : f.columns) columns << ResultModel::columnTitle(c);
        const QString sort = f.sortColumn >= 0 ? ResultModel::columnTitle(f.sortColumn) : QString();
        const QString line = field(f.name) + QLatin1Char(',') + on(f.matchCase) + QLatin1Char(',') + on(f.wholeWord) + QLatin1Char(',') + on(f.matchPath) + QLatin1Char(',') + on(f.options[0]) + QLatin1Char(',') + on(f.options[1]) +
                             QLatin1Char(',') + on(f.options[2]) + QLatin1Char(',') + on(f.options[3]) + QLatin1Char(',') + on(f.options[4]) + QLatin1Char(',') + on(f.regex) + QLatin1Char(',') + field(f.query) + QLatin1Char(',') +
                             field(columns.join(QLatin1Char(';'))) + QLatin1Char(',') + field(sort) + QLatin1Char(',') + QString::number(f.sortOrder == Qt::DescendingOrder ? 1 : 0) + QLatin1Char(',') +
                             (f.view >= 0 ? QString::number(f.view) : QString()) + QLatin1Char(',') + field(f.macro) + QLatin1Char(',') + (key ? QString::number(key) : QString());
        out += line.toUtf8() + "\r\n";
    }
    return out;
}

// The filters of a Filters.csv are added after the ones here (one with a name already here is left out).
int FiltersDialog::importCsv(const QByteArray &bytes) {
    QTemporaryDir dir;
    const QString path = dir.path() + QStringLiteral("/Filters.csv");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return 0;
    f.write(bytes);
    f.close();
    const Importer::Plan plan = Importer::plan({path}, Importer::PathMap(), Options(), {});
    int added = 0;
    for (const Filter &in : plan.filters) {
        bool have = false;
        for (const Filter &now : std::as_const(m_filters)) have = have || now.name.compare(in.name, Qt::CaseInsensitive) == 0;
        if (have) continue;
        m_filters.append(in);
        ++added;
    }
    fill();
    return added;
}
