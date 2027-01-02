#include "settingsfile.h"
#include "files.h"
#include "i18n.h"
#include "toolsdialogs.h"
#include "tooltips.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QFrame>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <algorithm>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMutex>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QLineEdit>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "importer.h"
#include "protocol.h"
#include "resultmodel.h"
#include "spoken.h"

namespace DebugLog {
namespace {
QMutex g_lock;
QStringList g_lines;
bool g_verbose = false;
QFile g_file;
QtMessageHandler g_previous = nullptr;

void handler(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    if (type == QtDebugMsg && !g_verbose) {
        if (g_previous) g_previous(type, context, message);
        return;
    }
    static const char *names[] = {"debug", "warning", "critical", "fatal", "info"};
    add(QStringLiteral("[%1] %2").arg(QString::fromLatin1(names[type]), message));
    if (g_previous) g_previous(type, context, message);
}
}  // namespace

void install() { g_previous = qInstallMessageHandler(handler); }

QStringList lines() {
    QMutexLocker lock(&g_lock);
    return g_lines;
}

void add(const QString &line) {
    QMutexLocker lock(&g_lock);
    const QString stamped = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) + line;
    g_lines.append(stamped);
    while (g_lines.size() > 2000) g_lines.removeFirst();
    if (g_file.isOpen()) {
        g_file.write(stamped.toUtf8() + '\n');
        g_file.flush();
    }
}

void setVerbose(bool on) { g_verbose = on; }
bool verbose() { return g_verbose; }

bool startLogging(const QString &path) {
    QMutexLocker lock(&g_lock);
    if (g_file.isOpen()) g_file.close();
    g_file.setFileName(path);
    if (!g_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    for (const QString &l : std::as_const(g_lines)) g_file.write(l.toUtf8() + '\n');
    g_file.flush();
    return true;
}

void stopLogging() {
    QMutexLocker lock(&g_lock);
    if (g_file.isOpen()) g_file.close();
}

bool logging() {
    QMutexLocker lock(&g_lock);
    return g_file.isOpen();
}

QString logPath() { return g_file.fileName(); }
}  // namespace DebugLog

DebugConsole::DebugConsole(QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Debug Console - Everywhere"));
    auto *layout = new QVBoxLayout(this);
    m_text = new QPlainTextEdit;
    setSpokenName(m_text, QStringLiteral("Debug Console"));
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(m_text);
    auto *timer = new QTimer(this);
    auto refill = [this] {
        const QStringList lines = DebugLog::lines();
        const QString text = lines.join(QLatin1Char('\n'));
        if (m_text->toPlainText() != text) {
            m_text->setPlainText(text);
            m_text->moveCursor(QTextCursor::End);
        }
    };
    connect(timer, &QTimer::timeout, this, refill);
    timer->start(500);
    refill();
    resize(760, 420);
}

StatisticsDialog::StatisticsDialog(const QString &text, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Statistics - Everywhere"));
    auto *layout = new QVBoxLayout(this);
    auto *view = new QPlainTextEdit(text);
    setSpokenName(view, QStringLiteral("Statistics"));
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(view);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(760, 520);
}

SettingsTransferDialog::SettingsTransferDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Import and Export Settings"));
    resize(600, 430);
    auto *layout = new QVBoxLayout(this);
    m_title = new QLabel(I18n::text("<b>Select Settings Action</b>"));
    m_title->setTextFormat(Qt::RichText);
    layout->addWidget(m_title);
    auto *rule = new QFrame; rule->setFrameShape(QFrame::HLine); layout->addWidget(rule);
    m_pages = new QStackedWidget;
    auto *choice = new QWidget;
    auto *choices = new QVBoxLayout(choice);
    choices->addStretch();
    m_export = new QRadioButton(I18n::text("&Export settings"));
    m_import = new QRadioButton(I18n::text("&Import settings"));
    m_reset = new QRadioButton(I18n::text("&Reset settings"));
    m_everything = new QRadioButton(I18n::text("Import from E&verything (its INI and CSV files)..."));
    m_export->setChecked(true);
    for (QRadioButton *r : {m_export, m_import, m_reset, m_everything}) choices->addWidget(r);
    choices->addStretch();
    auto *note = new QLabel(I18n::text("Search history, run history, filters and bookmarks are not included with settings."));
    note->setWordWrap(true); choices->addWidget(note); choices->addStretch();
    m_pages->addWidget(choice);
    auto *details = new QWidget;
    auto *body = new QVBoxLayout(details);
    m_pathPanel = new QWidget;
    auto *pathLayout = new QVBoxLayout(m_pathPanel);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    m_fileLabel = new QLabel;
    m_path = new QLineEdit;
    m_path->setObjectName(QStringLiteral("settingsTransferPath"));
    m_fileLabel->setBuddy(m_path);
    setSpokenName(m_path, QStringLiteral("File"));
    pathLayout->addWidget(m_fileLabel);
    auto *row = new QHBoxLayout;
    row->addWidget(m_path, 1);
    auto *browse = new QPushButton(I18n::text("&Browse...")); row->addWidget(browse);
    pathLayout->addLayout(row);
    body->addSpacing(35); body->addWidget(m_pathPanel);
    m_resetNotice = new QLabel(I18n::text("Everywhere will reset your settings to their default values."));
    m_resetNotice->setWordWrap(true); body->addWidget(m_resetNotice); body->addStretch();
    m_pages->addWidget(details);
    layout->addWidget(m_pages, 1);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    m_back = new QPushButton(I18n::text("&Back"));
    m_next = new QPushButton(I18n::text("&Next"));
    auto *cancel = new QPushButton(I18n::text("Cancel"));
    for (QPushButton *button : {m_back, m_next, cancel}) { button->setMinimumWidth(80); buttons->addWidget(button); }
    m_next->setDefault(true); m_back->hide();
    connect(m_next, &QPushButton::clicked, this, &SettingsTransferDialog::next);
    connect(m_back, &QPushButton::clicked, this, [this] {
        if (action() == Export) m_exportPath = m_path->text(); else m_importPath = m_path->text();
        m_pages->setCurrentIndex(0); m_title->setText(QStringLiteral("<b>Select Settings Action</b>"));
        m_back->hide(); m_next->setText(QStringLiteral("&Next")); m_next->setEnabled(true);
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_path, &QLineEdit::textChanged, this, [this] {
        if (m_pages->currentIndex() == 1 && action() != Reset) m_next->setEnabled(!m_path->text().trimmed().isEmpty());
    });
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = action() == Export
            ? QFileDialog::getSaveFileName(this, QStringLiteral("Export Settings"), m_path->text(), QStringLiteral("Settings (*.ini)"), nullptr, QFileDialog::DontConfirmOverwrite)
            : QFileDialog::getOpenFileName(this, QStringLiteral("Import Settings"), m_path->text(), QStringLiteral("Settings (*.ini);;All files (*)"));
        if (!path.isEmpty()) m_path->setText(path);
    });
    layout->addLayout(buttons);
}

QString SettingsTransferDialog::selectedPath() const { return m_path->text().trimmed(); }
void SettingsTransferDialog::next() {
    const Action selected = action();
    if (m_pages->currentIndex() == 0) {
        if (selected == ImportEverything) { accept(); return; }
        m_title->setText(selected == Export ? QStringLiteral("<b>Export Settings</b>") : selected == Import ? QStringLiteral("<b>Import Settings</b>") : QStringLiteral("<b>Reset Settings</b>"));
        m_fileLabel->setText(selected == Export ? QStringLiteral("Export file:") : QStringLiteral("Import file:"));
        m_pathPanel->setVisible(selected != Reset); m_resetNotice->setVisible(selected == Reset);
        m_path->setText(selected == Export ? m_exportPath : m_importPath);
        m_pages->setCurrentIndex(1); m_back->show();
        m_next->setText(selected == Export ? QStringLiteral("&Export") : selected == Import ? QStringLiteral("&Import") : QStringLiteral("&Reset"));
        m_next->setEnabled(selected == Reset || !selectedPath().isEmpty());
        if (selected != Reset) m_path->setFocus(); else m_next->setFocus();
        return;
    }
    const QFileInfo path(selectedPath());
    if (selected == Import && (!path.isFile() || !path.isReadable() || path.size() > (16 << 20))) {
        QMessageBox::warning(this, windowTitle(), I18n::text("Could not open %1").arg(selectedPath())); return;
    }
    if (selected == Export && path.exists() && QMessageBox::question(this, windowTitle(), I18n::text("Replace the existing settings export?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
    accept();
}

SettingsTransferDialog::Action SettingsTransferDialog::action() const {
    return m_import->isChecked() ? Import : m_reset->isChecked() ? Reset : m_everything->isChecked() ? ImportEverything : Export;
}

void SettingsTransferDialog::setAction(Action a) {
    (a == Import ? m_import : a == Reset ? m_reset : a == ImportEverything ? m_everything : m_export)->setChecked(true);
}

bool SettingsTransferDialog::isSetting(const QString &key) {
    static const QStringList not_settings = {QStringLiteral("history"), QStringLiteral("historyStats"), QStringLiteral("bookmarks"), QStringLiteral("filters"), QStringLiteral("tabs"),
                                             QStringLiteral("currentTab"), QStringLiteral("closedWindows"), QStringLiteral("closedTabs"), QStringLiteral("recentFileLists"), QStringLiteral("renamePresets"),
                                             QStringLiteral("omissions"), QStringLiteral("size"), QStringLiteral("headerState"), QStringLiteral("dockState")};
    for (const QString &n : not_settings)
        if (key == n || key.startsWith(n + QLatin1Char('/'))) return false;
    return true;
}

int SettingsTransferDialog::exportTo(const QString &path) {
    AppSettings source;
    if (QFileInfo(path).absoluteFilePath() == QFileInfo(source.fileName()).absoluteFilePath()) return -1;
    // The staging file is made, then let go of before QSettings writes it: Windows does not let QSettings replace a
    // file that a QTemporaryFile still holds, so the export failed there. It is removed on every way out.
    QString staged;
    {
        QTemporaryFile staging(QFileInfo(path).absolutePath() + QStringLiteral("/.everywhere-settings-XXXXXX.ini"));
        staging.setAutoRemove(false);
        if (!staging.open()) return -1;
        staged = staging.fileName();
    }
    const auto removeStaged = qScopeGuard([&staged] { QFile::remove(staged); });
    {
        QSettings out(staged, QSettings::IniFormat);
        for (const QString &key : source.allKeys()) if (isSetting(key)) out.setValue(key, source.value(key));
        out.sync(); if (out.status() != QSettings::NoError) return -1;
    }
    QFile input(staged);
    QSaveFile output(path);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return -1;
    const QByteArray bytes = input.readAll();
    if (output.write(bytes) != bytes.size() || !output.commit()) return -1;
    int n = 0;
    for (const QString &key : source.allKeys()) if (isSetting(key)) ++n;
    return n;
}

int SettingsTransferDialog::importFrom(const QString &path) {
    const QFileInfo file(path);
    if (!file.isFile() || !file.isReadable() || file.size() > (16 << 20)) return -1;
    QSettings in(path, QSettings::IniFormat);
    const QStringList keys = in.allKeys();
    if (in.status() != QSettings::NoError) return -1;
    AppSettings target;
    int n = 0;
    for (const QString &key : keys)
        if (isSetting(key)) {
            target.setValue(key, in.value(key));
            ++n;
        }
    target.sync();
    return target.status() == QSettings::NoError ? n : -1;
}

int SettingsTransferDialog::reset() {
    AppSettings s;
    int n = 0;
    for (const QString &key : s.allKeys())
        if (isSetting(key)) {
            s.remove(key);
            ++n;
        }
    s.sync();
    return s.status() == QSettings::NoError ? n : -1;
}

RunHistoryDialog::RunHistoryDialog(const QString &socketPath, const QList<Entry> &entries, QWidget *parent) : QDialog(parent), m_socket(socketPath), m_entries(entries) {
    setWindowTitle(QStringLiteral("Run History - Everywhere"));
    resize(900, 560);
    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    m_filter = new QLineEdit;
    auto *searchLabel = new QLabel(I18n::text("&Search:"));
    searchLabel->setBuddy(m_filter);
    Tooltips::set(m_filter, QStringLiteral("Narrow run history by the item name or path."), QStringLiteral("runHistory/search"), 1004);
    top->addWidget(searchLabel);
    top->addWidget(m_filter, 1);
    layout->addLayout(top);
    auto *middle = new QHBoxLayout;
    m_table = new QTableWidget(0, 4);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Run History"));
    m_table->setHorizontalHeaderLabels({I18n::text("Name"), I18n::text("Path"), I18n::text("Run Count"), I18n::text("Date Run")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(0, 220);
    m_table->setColumnWidth(1, 330);
    m_table->setColumnWidth(2, 90);
    middle->addWidget(m_table, 1);
    auto *side = new QVBoxLayout;
    auto button = [&](const QString &text) {
        auto *b = new QPushButton(text);
        side->addWidget(b);
        return b;
    };
    QPushButton *open = button(I18n::text("&Open"));
    open->setDefault(true);  // Enter opens what is selected, as in Everything
    QPushButton *openPath = button(I18n::text("Open &Path"));
    QPushButton *remove = button(I18n::text("&Remove"));
    side->addSpacing(16);
    QPushButton *import = button(I18n::text("&Import..."));
    QPushButton *exportButton = button(I18n::text("E&xport..."));
    QPushButton *removeAllButton = button(I18n::text("Remove &All"));
    Tooltips::set(open, QStringLiteral("Open the selected run-history items."), QStringLiteral("toolsdialogs/open"), 1006);
    Tooltips::set(openPath, QStringLiteral("Open the folder containing the selected item."), QStringLiteral("toolsdialogs/openPath"), 1007);
    Tooltips::set(remove, QStringLiteral("Remove the selected items from run history."), QStringLiteral("toolsdialogs/remove"), 1009);
    Tooltips::set(import, QStringLiteral("Merge run history from a CSV file."), QStringLiteral("toolsdialogs/import"), 1011);
    Tooltips::set(exportButton, QStringLiteral("Save run history to a CSV file."), QStringLiteral("toolsdialogs/export"), 1012);
    Tooltips::set(removeAllButton, QStringLiteral("Clear all run-history entries."), QStringLiteral("toolsdialogs/removeAll"), 1010);
    side->addStretch(1);
    middle->addLayout(side);
    layout->addLayout(middle, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    auto update = [this, open, openPath, remove, removeAllButton] {
        const bool any = !m_table->selectionModel()->selectedRows().isEmpty();
        for (QPushButton *b : {open, openPath, remove}) b->setEnabled(any);
        removeAllButton->setEnabled(m_table->rowCount() > 0);
    };
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this, update);
    connect(m_filter, &QLineEdit::textChanged, this, [this, update] {
        fill();
        update();
    });
    connect(open, &QPushButton::clicked, this, [this] { openSelected(false); });
    connect(openPath, &QPushButton::clicked, this, [this] { openSelected(true); });
    connect(remove, &QPushButton::clicked, this, [this, update] {
        removeSelected();
        update();
    });
    connect(removeAllButton, &QPushButton::clicked, this, [this, update] {
        removeAll();
        update();
    });
    connect(exportButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Run History"), QStringLiteral("Run History.csv"), QStringLiteral("CSV (*.csv)"));
        if (path.isEmpty()) return;
        Files::save(this, QStringLiteral("Export Run History"), path, exportCsv());
    });
    connect(import, &QPushButton::clicked, this, [this, update] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import Run History"), QString(), QStringLiteral("CSV (*.csv)"));
        QFile f(path);
        if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) return;
        importCsv(f.readAll());
        update();
    });
    fill();
    update();
}

bool RunHistoryDialog::load(const QString &socketPath, QList<Entry> *out, QString *error) {
    return ev::Client(socketPath).runs(out, error);
}

// No path and a count of 0 is the request for the whole history.
bool RunHistoryDialog::forgetAll(const QString &socketPath, QString *error) { return ev::Client::setRunCount(socketPath, QByteArray(), 0, error); }

int RunHistoryDialog::forget(const QString &socketPath, qint64 olderThan, QString *error) {
    QList<Entry> entries;
    if (!load(socketPath, &entries, error)) return -1;
    int gone = 0;
    for (const Entry &e : std::as_const(entries))
        if (e.filetime < olderThan && ev::Client::setRunCount(socketPath, e.path, 0, error)) ++gone;
    return gone;
}

// The entries that match the search box, newest run first.
void RunHistoryDialog::fill() {
    const QString find = m_filter->text().trimmed();
    QList<Entry> shown;
    for (const Entry &e : std::as_const(m_entries)) {
        if (m_allRemoved || m_removed.contains(e.path)) continue;
        if (!find.isEmpty() && !ev::decodePath(e.path).contains(find, Qt::CaseInsensitive)) continue;
        shown.append(e);
    }
    for (const Entry &e : std::as_const(m_imported))
        if (!m_removed.contains(e.path) && (find.isEmpty() || ev::decodePath(e.path).contains(find, Qt::CaseInsensitive))) shown.append(e);
    std::stable_sort(shown.begin(), shown.end(), [](const Entry &a, const Entry &b) { return a.filetime > b.filetime; });
    m_table->setRowCount(0);
    m_table->setRowCount(static_cast<int>(shown.size()));
    int row = -1;
    for (const Entry &e : std::as_const(shown)) {
        ++row;
        const QString full = ev::decodePath(e.path);
        auto *name = new QTableWidgetItem(QFileInfo(full).fileName());
        name->setData(Qt::UserRole, e.path);
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, new QTableWidgetItem(QFileInfo(full).absolutePath()));
        auto *count = new QTableWidgetItem(QString::number(e.count));
        count->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, 2, count);
        m_table->setItem(row, 3, new QTableWidgetItem(e.filetime > 0 ? ResultModel::formatTime(e.filetime) : QString()));
        if (e.found) continue;
        for (int column = 0; column < 4; ++column) {
            m_table->item(row, column)->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
            m_table->item(row, column)->setToolTip(I18n::text("This file is no longer in the index."));
        }
    }
}

int RunHistoryDialog::rowCount() const { return m_table->rowCount(); }
QString RunHistoryDialog::pathAt(int row) const { return ev::decodePath(m_table->item(row, 0)->data(Qt::UserRole).toByteArray()); }
bool RunHistoryDialog::isGray(int row) const { return !m_table->item(row, 0)->toolTip().isEmpty(); }
void RunHistoryDialog::selectRow(int row) { m_table->selectRow(row); }

void RunHistoryDialog::removeSelected() {
    for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) m_removed.insert(m_table->item(i.row(), 0)->data(Qt::UserRole).toByteArray());
    fill();
}

void RunHistoryDialog::removeAll() {
    for (const Entry &e : std::as_const(m_entries)) m_removed.insert(e.path);
    for (const Entry &e : std::as_const(m_imported)) m_removed.insert(e.path);
    m_allRemoved = true;
    fill();
}

QByteArray RunHistoryDialog::exportCsv() const {
    QByteArray out = "Filename,Run Count,Last Run Date\r\n";
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QByteArray path = m_table->item(row, 0)->data(Qt::UserRole).toByteArray();
        QString quoted = ev::decodePath(path);
        quoted.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        qint64 filetime = 0;
        quint32 count = m_table->item(row, 2)->text().toUInt();
        for (const Entry &e : m_entries + m_imported)
            if (e.path == path) filetime = e.filetime;
        out += ev::encodePath(QStringLiteral("\"%1\",%2,%3\r\n").arg(quoted).arg(count).arg(filetime));
    }
    return out;
}

// Reads a Run History.csv (also one from Everything on Windows: drive paths become /mnt/<letter> paths).
int RunHistoryDialog::importCsv(const QByteArray &bytes) {
    const QList<QStringList> rows = Importer::parseCsv(bytes);
    if (rows.isEmpty()) return 0;
    const QStringList header = rows.first();
    const int path = static_cast<int>(header.indexOf(QStringLiteral("Filename"))), count = static_cast<int>(header.indexOf(QStringLiteral("Run Count"))),
              date = static_cast<int>(header.indexOf(QStringLiteral("Last Run Date")));
    if (path < 0) return 0;
    const Importer::PathMap map;
    int added = 0;
    for (int i = 1; i < rows.size(); ++i) {
        const QStringList &row = rows[i];
        const QString converted = map.convert(row.value(path).trimmed());
        if (converted.isEmpty()) continue;
        Entry e;
        e.path = ev::encodePath(converted);
        e.count = count >= 0 ? row.value(count).toUInt() : 1;
        e.filetime = date >= 0 ? row.value(date).toLongLong() : 0;
        m_removed.remove(e.path);
        m_imported.append(e);
        ++added;
    }
    fill();
    return added;
}

void RunHistoryDialog::openSelected(bool folder) {
    int opened = 0;
    for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) {
        if (opened++ >= 10) break;
        const QString full = ev::decodePath(m_table->item(i.row(), 0)->data(Qt::UserRole).toByteArray());
        QDesktopServices::openUrl(Files::url(folder ? QFileInfo(full).absolutePath() : full));
    }
}

void RunHistoryDialog::accept() {
    QString error;
    if (m_allRemoved) forgetAll(m_socket, &error);
    else
        for (const QByteArray &path : std::as_const(m_removed)) ev::Client::setRunCount(m_socket, path, 0, &error);
    QList<ev::Client::RunItem> items;
    for (const Entry &e : std::as_const(m_imported))
        if (!m_removed.contains(e.path)) items.append({e.path, e.count, e.filetime});
    for (int at = 0; at < items.size(); at += 500) ev::Client::importRuns(m_socket, items.mid(at, 500), &error);
    QDialog::accept();
}

IndexJournalDialog::IndexJournalDialog(const QString &socketPath, QWidget *parent) : QDialog(parent), m_socket(socketPath) {
    setWindowTitle(QStringLiteral("Index Journal - Everywhere"));
    resize(1000, 640);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    m_action = new QComboBox;
    m_action->addItem(I18n::text("All actions"), 0);
    m_action->addItem(I18n::text("Created"), 1);
    m_action->addItem(I18n::text("Modified"), 2);
    m_action->addItem(I18n::text("Deleted"), 3);
    m_action->addItem(I18n::text("Renamed"), 4);
    m_action->addItem(I18n::text("Moved"), 5);
    m_search = new QLineEdit;
    form->addRow(I18n::text("&Action:"), m_action);
    form->addRow(I18n::text("&Search:"), m_search);
    layout->addLayout(form);
    auto *middle = new QHBoxLayout;
    m_table = new QTableWidget(0, 4);
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("Index Journal"));
    m_table->setHorizontalHeaderLabels({I18n::text("ID"), I18n::text("Date"), I18n::text("Action"), I18n::text("Name")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(0, 90);
    m_table->setColumnWidth(1, 170);
    m_table->setColumnWidth(2, 90);
    middle->addWidget(m_table, 1);
    auto *side = new QVBoxLayout;
    m_open = new QPushButton(I18n::text("&Open Path"));
    m_undo = new QPushButton(I18n::text("&Undo"));
    m_delete = new QPushButton(I18n::text("&Delete"));
    auto *exportButton = new QPushButton(I18n::text("E&xport..."));
    m_undo->setEnabled(false);
    m_delete->setEnabled(false);
    Tooltips::set(m_search, QStringLiteral("Narrow recorded index changes by name or path."), QStringLiteral("indexJournal/search"));
    Tooltips::set(m_open, QStringLiteral("Open the folder containing the selected journal item."), QStringLiteral("indexJournal/openPath"), 1007);
    Tooltips::set(m_undo, QStringLiteral("Put the selected renamed or moved items back where they were."), QStringLiteral("indexJournal/undo"), 1008);
    Tooltips::set(m_delete, QStringLiteral("Move the files of the selected journal items to the Recycle Bin."), QStringLiteral("indexJournal/delete"), 1009);
    Tooltips::set(exportButton, QStringLiteral("Save the currently loaded journal rows to a CSV file."), QStringLiteral("indexJournal/export"), 1011);
    side->addWidget(m_open);
    side->addWidget(m_undo);
    side->addWidget(m_delete);
    side->addSpacing(16);
    side->addWidget(exportButton);
    side->addStretch(1);
    middle->addLayout(side);
    layout->addLayout(middle, 1);
    m_status = new QLabel;
    layout->addWidget(m_status);
    m_open->setEnabled(false);
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        const QModelIndexList rows = m_table->selectionModel()->selectedRows();
        m_open->setEnabled(!rows.isEmpty());
        // Only renames and moves can be undone: the rest have nothing to go back to.
        bool undoable = !rows.isEmpty();
        for (const QModelIndex &i : rows) undoable &= !oldPathAt(i.row()).isEmpty();
        m_undo->setEnabled(undoable);
        bool present = false;
        for (const QModelIndex &i : rows) present |= QFileInfo::exists(pathAt(i.row()));
        m_delete->setEnabled(present);
    });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const int count = m_table->selectionModel()->selectedRows().size();
        if (QMessageBox::question(this, I18n::name("&Delete"), I18n::text("Move the selected items to the trash?") + QStringLiteral(" (%L1)").arg(count)) != QMessageBox::Yes) return;
        QStringList failed;
        const int done = deleteSelected(&failed);
        m_status->setText(failed.isEmpty() ? QStringLiteral("%1 deleted").arg(done) : QStringLiteral("%1 deleted; could not delete %2").arg(done).arg(failed.join(QStringLiteral(", "))));
    });
    connect(m_undo, &QPushButton::clicked, this, [this] {
        QStringList failed;
        const int done = undoSelected(&failed);
        reload();
        m_status->setText(failed.isEmpty() ? QStringLiteral("%1 undone").arg(done) : QStringLiteral("%1 undone; could not undo %2").arg(done).arg(failed.join(QStringLiteral(", "))));
    });
    connect(m_open, &QPushButton::clicked, this, [this] {
        int opened = 0;
        for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) {
            if (opened++ >= 10) break;
            QDesktopServices::openUrl(Files::url(QFileInfo(pathAt(i.row())).absolutePath()));
        }
    });
    connect(exportButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Export Index Journal"), QStringLiteral("Index Journal.csv"), QStringLiteral("CSV (*.csv)"));
        if (!path.isEmpty()) Files::save(this, QStringLiteral("Export Index Journal"), path, exportCsv());
    });
    m_typing = new QTimer(this);
    m_typing->setSingleShot(true);
    m_typing->setInterval(250);
    connect(m_typing, &QTimer::timeout, this, [this] { reload(); });
    connect(m_search, &QLineEdit::textChanged, this, [this] { m_typing->start(); });
    connect(m_action, &QComboBox::currentIndexChanged, this, [this] { reload(); });
    // Older entries come when the list is scrolled to its end.
    connect(m_table->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_more && value >= m_table->verticalScrollBar()->maximum()) loadMore();
    });
    // New changes show up by themselves while the list is at the top.
    m_refresh = new QTimer(this);
    m_refresh->setInterval(3000);
    connect(m_refresh, &QTimer::timeout, this, [this] {
        if (m_table->verticalScrollBar()->value() == 0 && m_table->rowCount() <= 2000 && m_table->selectionModel()->selectedRows().isEmpty()) reload();
    });
    m_refresh->start();
    reload();
}

bool IndexJournalDialog::fetch(quint64 before, QString *error) {
    QString local;
    if (!error) error = &local;
    ev::Client client(m_socket);
    QList<ev::JournalEntry> entries;
    if (!client.journal(static_cast<quint8>(m_action->currentData().toInt()), m_search->text().trimmed(), before, 2000, &entries, error)) {
        m_status->setText(*error);
        return false;
    }
    m_more = entries.size() >= 2000;
    m_table->setUpdatesEnabled(false);
    if (before == 0) m_table->setRowCount(0);
    for (const ev::JournalEntry &e : entries) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto *id = new QTableWidgetItem(QString::number(e.id));
        id->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, 0, id);
        m_table->setItem(row, 1, new QTableWidgetItem(ResultModel::formatTime(e.filetime)));
        static const char *const names[] = {"Changed", "Created", "Modified", "Deleted", "Renamed", "Moved"};
        auto *action = new QTableWidgetItem(QString::fromLatin1(names[e.action < 6 ? e.action : 0]));
        m_table->setItem(row, 2, action);
        auto *name = new QTableWidgetItem(ResultModel::displayPath(ev::decodePath(e.path)));  // backslashes on Windows, as everywhere
        if (!e.old.isEmpty()) {
            const QString old = ResultModel::displayPath(ev::decodePath(e.old));
            name->setData(Qt::UserRole, old);
            name->setToolTip(QStringLiteral("From %1").arg(old));
        }
        m_table->setItem(row, 3, name);
        m_last = e.id;
    }
    m_table->setUpdatesEnabled(true);
    m_status->setText(statusText());
    return true;
}

bool IndexJournalDialog::reload(QString *error) {
    m_last = 0;
    return fetch(0, error);
}

bool IndexJournalDialog::loadMore(QString *error) { return m_more && m_last > 1 ? fetch(m_last, error) : true; }

QString IndexJournalDialog::statusText() const { return QStringLiteral("%L1 items").arg(m_table->rowCount()); }
int IndexJournalDialog::rowCount() const { return m_table->rowCount(); }
QString IndexJournalDialog::pathAt(int row) const { return m_table->item(row, 3)->text(); }
QString IndexJournalDialog::actionAt(int row) const { return m_table->item(row, 2)->text(); }
QString IndexJournalDialog::oldPathAt(int row) const { return m_table->item(row, 3)->data(Qt::UserRole).toString(); }

int IndexJournalDialog::undoSelected(QStringList *failed) {
    QList<int> rows;
    for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) rows.append(i.row());
    std::sort(rows.begin(), rows.end());  // the list is newest first: undo the latest change first
    int done = 0;
    for (int row : rows) {
        const QString now = pathAt(row), old = oldPathAt(row);
        if (old.isEmpty()) continue;
        // Not over something that has taken the old name since.
        if (Files::exists(now) && !Files::exists(old) && Files::rename(now, old)) ++done;
        else if (failed) failed->append(QFileInfo(now).fileName());
    }
    return done;
}

int IndexJournalDialog::deleteSelected(QStringList *failed) {
    int done = 0;
    QSet<QString> seen;
    for (const QModelIndex &i : m_table->selectionModel()->selectedRows()) {
        const QString path = pathAt(i.row());
        if (seen.contains(path)) continue;
        seen.insert(path);
        if (!QFileInfo::exists(path)) continue;  // gone already, or a deletion row
        if (Files::trash(path, nullptr)) ++done;
        else if (failed) failed->append(QFileInfo(path).fileName());
    }
    return done;
}

QStringList IndexJournalDialog::statistics(const QString &socketPath) {
    QStringList lines{QStringLiteral("Index Journal")};
    ev::Client client(socketPath);
    QString error;
    quint64 counts[6] = {};
    quint64 total = 0, newest = 0, oldest = 0, before = 0;
    qint64 newestTime = 0, oldestTime = 0;
    // Newest first, a page at a time; a journal is bounded by its size setting.
    for (int page = 0; page < 500; ++page) {
        QList<ev::JournalEntry> entries;
        if (!client.journal(0, QString(), before, 2000, &entries, &error)) {
            lines << QStringLiteral("Not available:\t%1").arg(error);
            return lines;
        }
        for (const ev::JournalEntry &e : std::as_const(entries)) {
            ++counts[e.action < 6 ? e.action : 0];
            ++total;
            if (!newest) { newest = e.id; newestTime = e.filetime; }
            oldest = e.id;
            oldestTime = e.filetime;
        }
        if (entries.size() < 2000 || oldest <= 1) break;
        before = oldest;
    }
    lines << QStringLiteral("Changes kept:\t%1").arg(total);
    static const char *const names[] = {"Changed", "Created", "Modified", "Deleted", "Renamed", "Moved"};
    for (int kind : {1, 2, 3, 4, 5, 0})
        if (kind || counts[0]) lines << QStringLiteral("%1:\t%2").arg(QString::fromLatin1(names[kind])).arg(counts[kind]);
    if (total) {
        lines << QStringLiteral("Change IDs:\t%1 to %2").arg(oldest).arg(newest);
        lines << QStringLiteral("Oldest change:\t%1").arg(ResultModel::formatTime(oldestTime));
        lines << QStringLiteral("Newest change:\t%1").arg(ResultModel::formatTime(newestTime));
    }
    return lines;
}

QByteArray IndexJournalDialog::exportCsv() const {
    QByteArray out = "ID,Date,Action,Name\r\n";
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QString name = pathAt(row);
        name.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        out += QStringLiteral("%1,%2,%3,\"%4\"\r\n").arg(m_table->item(row, 0)->text(), m_table->item(row, 1)->text(), actionAt(row), name).toUtf8();
    }
    return out;
}

