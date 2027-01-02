#include "behavior.h"
#include "i18n.h"
#include "historydialog.h"
#include "files.h"
#include "tooltips.h"

#include <QLocale>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "importer.h"
#include "spoken.h"

namespace {
// A table item that sorts by a number, not by what it shows.
class SortItem : public QTableWidgetItem {
public:
    SortItem(const QString &text, qint64 key, qint64 tie = 0) : QTableWidgetItem(text), m_key(key), m_tie(tie) { setData(Qt::UserRole, key); setData(Qt::UserRole + 1, tie); }
    bool operator<(const QTableWidgetItem &o) const override {
        const qint64 other = o.data(Qt::UserRole).toLongLong();
        return m_key == other ? m_tie < o.data(Qt::UserRole + 1).toLongLong() : m_key < other;
    }

private:
    qint64 m_key, m_tie;
};
class SearchItem : public QTableWidgetItem {
public:
    explicit SearchItem(const QString &text) : QTableWidgetItem(text) {}
    bool operator<(const QTableWidgetItem &other) const override { return text().compare(other.text(), Qt::CaseInsensitive) < 0; }
};
}  // namespace

HistoryDialog::HistoryDialog(const QStringList &history, const SearchStats &stats, bool organize, QWidget *parent, int sortMode)
    : QDialog(parent), m_organize(organize), m_history(history), m_stats(stats) {
    setWindowTitle(organize ? QStringLiteral("Search History - Everywhere") : QStringLiteral("Select Search History"));
    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    auto *label = new QLabel(I18n::text("&Search:"));
    m_filter = new QLineEdit;
    label->setBuddy(m_filter);
    Tooltips::set(m_filter, QStringLiteral("Narrow the history list by its search text."), QStringLiteral("history/search"), organize ? 1001 : 1015);
    top->addWidget(label);
    top->addWidget(m_filter);
    layout->addLayout(top);

    m_table = new QTableWidget(0, 3);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Search history"));
    m_table->setHorizontalHeaderLabels({I18n::text("Search"), I18n::text("Search Count"), I18n::text("Last Search Date")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(organize ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->setShowGrid(false);
    m_table->setSortingEnabled(true);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    auto *middle = new QHBoxLayout;
    middle->addWidget(m_table, 1);
    auto *buttons = new QDialogButtonBox;
    if (organize) {
        auto *column = new QVBoxLayout;
        auto *open = new QPushButton(I18n::text("&Open"));
        open->setDefault(true);  // Enter opens what is selected, as in Everything
        auto *del = new QPushButton(I18n::text("&Delete"));
        auto *import = new QPushButton(I18n::text("&Import..."));
        auto *exp = new QPushButton(I18n::text("E&xport..."));
        auto *all = new QPushButton(I18n::text("Delete &All"));
        Tooltips::set(open, QStringLiteral("Open the selected search."), QStringLiteral("historydialog/open"), 1003);
        Tooltips::set(del, QStringLiteral("Remove the selected searches from history."), QStringLiteral("historydialog/delete"), 1004);
        Tooltips::set(all, QStringLiteral("Remove every search from history."), QStringLiteral("historydialog/deleteAll"), 1005);
        Tooltips::set(import, QStringLiteral("Read search history from a CSV file and merge its counts and dates."), QStringLiteral("historydialog/import"), 1006);
        Tooltips::set(exp, QStringLiteral("Save search history to a CSV file."), QStringLiteral("historydialog/export"), 1007);
        column->addWidget(open);
        column->addWidget(del);
        column->addSpacing(24);
        column->addWidget(import);
        column->addWidget(exp);
        column->addWidget(all);
        column->addStretch(1);
        middle->addLayout(column);
        connect(open, &QPushButton::clicked, this, &HistoryDialog::open);
        connect(del, &QPushButton::clicked, this, &HistoryDialog::deleteSelected);
        connect(all, &QPushButton::clicked, this, &HistoryDialog::deleteAll);
        connect(exp, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export Search History"), QStringLiteral("Search History.csv"), QStringLiteral("CSV (*.csv)"));
            if (file.isEmpty()) return;
            Files::save(this, QStringLiteral("Export Search History"), file, exportCsv());
        });
        connect(import, &QPushButton::clicked, this, [this] {
            const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Import Search History"), QString(), QStringLiteral("CSV (*.csv);;All files (*)"));
            QFile in(file);
            if (!file.isEmpty() && in.open(QIODevice::ReadOnly)) importCsv(in.readAll());
        });
    }
    layout->addLayout(middle, 1);
    buttons->setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(m_filter, &QLineEdit::textChanged, this, &HistoryDialog::applyFilter);
    connect(m_table, &QTableWidget::itemDoubleClicked, this, [this] { organizing() ? open() : accept(); });
    m_table->sortByColumn(sortMode == 1 ? 1 : sortMode == 2 ? 0 : 2, sortMode == 2 ? Qt::AscendingOrder : Qt::DescendingOrder);
    fill();
    resize(organize ? 640 : 560, 460);
}

void HistoryDialog::fill() {
    const int sortColumn = m_table->horizontalHeader()->sortIndicatorSection();
    const Qt::SortOrder sortOrder = m_table->horizontalHeader()->sortIndicatorOrder();
    m_table->setSortingEnabled(false);
    m_table->setRowCount(0);
    for (const QString &s : std::as_const(m_history)) {
        const SearchStat st = m_stats.value(s);
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        m_table->setItem(row, 0, new SearchItem(s));
        auto *count = new SortItem(QString::number(st.count), st.count);
        count->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, 1, count);
        // Searches with no date (from before dates were kept) sort by their place in the history: newest first.
        const qint64 key = st.last > 0 ? st.last : 0;
        m_table->setItem(row, 2, new SortItem(st.last > 0 ? QLocale().toString(QDateTime::fromSecsSinceEpoch(st.last), Behavior::systemDateTimeFormat()) : QString(), key, m_history.size() - row));
    }
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(sortColumn, sortOrder);
    if (m_table->rowCount() > 0) m_table->selectRow(0);
    applyFilter();
}

void HistoryDialog::applyFilter() {
    const QString text = m_filter->text().trimmed();
    for (int r = 0; r < m_table->rowCount(); ++r) m_table->setRowHidden(r, !text.isEmpty() && !m_table->item(r, 0)->text().contains(text, Qt::CaseInsensitive));
    // What is selected must be on show: otherwise OK would pick a search that is not in the list.
    const auto selected = m_table->selectionModel()->selectedRows();
    if (selected.isEmpty() || m_table->isRowHidden(selected.first().row())) {
        m_table->clearSelection();
        for (int r = 0; r < m_table->rowCount(); ++r)
            if (!m_table->isRowHidden(r)) {
                m_table->selectRow(r);
                break;
            }
    }
}

int HistoryDialog::rowCount() const {
    int n = 0;
    for (int r = 0; r < m_table->rowCount(); ++r) n += m_table->isRowHidden(r) ? 0 : 1;
    return n;
}

QString HistoryDialog::searchAt(int row) const {
    int seen = -1;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        if (m_table->isRowHidden(r)) continue;
        if (++seen == row) return m_table->item(r, 0)->text();
    }
    return {};
}

void HistoryDialog::selectRow(int row) {
    int seen = -1;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        if (m_table->isRowHidden(r)) continue;
        if (++seen == row) {
            m_table->selectRow(r);
            return;
        }
    }
}

void HistoryDialog::deleteSelected() {
    QStringList gone;
    for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) gone << m_table->item(i.row(), 0)->text();
    for (const QString &s : gone) {
        m_history.removeAll(s);
        m_stats.remove(s);
    }
    fill();
}

void HistoryDialog::deleteAll() {
    m_history.clear();
    m_stats.clear();
    fill();
}

QByteArray HistoryDialog::exportCsv() const {
    QByteArray out = "Search,Search Count,Last Search Date\r\n";
    for (const QString &s : m_history) {
        const SearchStat st = m_stats.value(s);
        QString quoted = s;
        quoted.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        const qint64 filetime = st.last > 0 ? (st.last + 11644473600LL) * 10000000 : 0;
        out += QStringLiteral("\"%1\",%2,%3\r\n").arg(quoted).arg(st.count).arg(filetime).toUtf8();
    }
    return out;
}

int HistoryDialog::importCsv(const QByteArray &bytes) {
    const QList<QStringList> rows = Importer::parseCsv(bytes);
    int added = 0;
    for (int i = 1; i < rows.size(); ++i) {
        const QStringList &row = rows[i];
        const QString search = row.value(0).trimmed();
        if (search.isEmpty()) continue;
        SearchStat in;
        in.count = qMax(1, row.value(1).toInt());
        in.last = Importer::unixOfFiletime(row.value(2).toLongLong());
        if (!m_history.contains(search)) {
            m_history.append(search);
            ++added;
        }
        SearchStat &now = m_stats[search];
        now.count = qMax(now.count, in.count);
        now.last = qMax(now.last, in.last);
    }
    fill();
    return added;
}

void HistoryDialog::open() {
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    m_chosen = m_table->item(rows.first().row(), 0)->text();
    QDialog::accept();
}

void HistoryDialog::accept() {
    const auto rows = m_table->selectionModel()->selectedRows();
    // Find picks the selected search; Organize's OK only keeps the changes.
    if (!m_organize && !rows.isEmpty()) m_chosen = m_table->item(rows.first().row(), 0)->text();
    QDialog::accept();
}
