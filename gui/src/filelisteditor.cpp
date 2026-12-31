#include "toolsdialogs.h"
#include "i18n.h"
#include "importer.h"
#include "resultmodel.h"
#include "resultsexport.h"
#include "spoken.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QFileDialog>
#include <QFile>
#include <functional>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressDialog>
#include <QSaveFile>
#include <QStatusBar>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace {
constexpr int MaxEntries = 100000;
constexpr qint64 MaxListBytes = 256ll << 20;
QStringList defaultFields() { return {QStringLiteral("Filename"), QStringLiteral("Size"), QStringLiteral("Date Modified"), QStringLiteral("Date Created"), QStringLiteral("Attributes")}; }
QString csv(QString s) { s.replace(QLatin1Char('"'), QStringLiteral("\"\"")); return QLatin1Char('"') + s + QLatin1Char('"'); }
QString filetime(const QDateTime &date) { return date.isValid() ? QString::number((date.toMSecsSinceEpoch() + 11644473600000LL) * 10000) : QString(); }
// A drive letter as the list writes it: "D:" from "d", "D" or "D:"; empty when it is not one letter.
QString driveOf(QString text) {
    text = text.trimmed().toUpper();
    if (text.endsWith(QLatin1Char(':'))) text.chop(1);
    return text.size() == 1 && text[0] >= QLatin1Char('A') && text[0] <= QLatin1Char('Z') ? text + QLatin1Char(':') : QString();
}
QMap<QString, QString> information(const QString &path) {
    QFileInfo file(path);
    quint32 attributes = file.isDir() ? 16 : 32;
    if (file.isHidden()) attributes |= 2;
    if (file.isSymLink()) attributes |= 0x400;
    if (!file.isWritable()) attributes |= 1;
    return {{QStringLiteral("Filename"), file.absoluteFilePath()}, {QStringLiteral("Size"), file.isDir() ? QString() : QString::number(file.size())},
            {QStringLiteral("Date Modified"), filetime(file.lastModified())}, {QStringLiteral("Date Created"), filetime(file.birthTime())},
            {QStringLiteral("Attributes"), QString::number(attributes)}};
}
}

QString FileListEditor::header() { return defaultFields().join(QLatin1Char(',')) + QStringLiteral("\r\n"); }
FileListEditor::FileListEditor(QWidget *parent) : QMainWindow(parent), m_fields(defaultFields()) {
    m_table = new QTableWidget;
    m_table->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_table, QStringLiteral("File list"));
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->setShowGrid(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    setCentralWidget(m_table);
    auto add = [this](QMenu *menu, const QString &caption, const QString &tip, const QKeySequence &key, const std::function<void()> &action) {
        QAction *item = menu->addAction(caption, key, this, action);
        item->setStatusTip(tip);
        return item;
    };
    QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
    add(file, QStringLiteral("&New"), QStringLiteral("Create an empty file list."), QKeySequence::New, [this] {
        if (!maybeSave()) return;
        m_entries.clear(); m_fields = defaultFields(); m_path.clear(); m_modified = false; rebuild();
    });
    add(file, QStringLiteral("&Open..."), QStringLiteral("Open an existing file list."), QKeySequence::Open, [this] {
        if (!maybeSave()) return;
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open File List"), {}, QStringLiteral("File lists (*.efu *.csv *.txt);;All files (*)"));
        if (!path.isEmpty() && !open(path)) QMessageBox::warning(this, windowTitle(), I18n::text("Could not open %1").arg(QDir::toNativeSeparators(path)));
    });
    add(file, QStringLiteral("&Save"), QStringLiteral("Save this file list."), QKeySequence::Save, [this] { saveCurrent(false); });
    add(file, QStringLiteral("Save &As..."), QStringLiteral("Save this list using a new filename."), {}, [this] { saveCurrent(true); });
    file->addSeparator();
    add(file, QStringLiteral("&Import..."), QStringLiteral("Append entries from another file list."), {}, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Import File List"), {}, QStringLiteral("File lists (*.efu *.csv *.txt);;All files (*)"));
        if (path.isEmpty()) return;
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly) || input.size() > MaxListBytes || !importText(input.readAll(), false))
            QMessageBox::warning(this, windowTitle(), I18n::text("Could not open %1").arg(QDir::toNativeSeparators(path)));
    });
    add(file, QStringLiteral("&Export..."), QStringLiteral("Export all or selected list entries."), {}, [this] {
        ResultsExport::Dialog dialog(this, QStringLiteral("Export File List"), !selectedEntries().isEmpty());
        const QString path = dialog.ask();
        if (path.isEmpty()) return;
        QString error;
        if (!exportTo(path, dialog.format(), dialog.selectionOnly(), &error)) QMessageBox::warning(this, windowTitle(), error);
    });
    file->addSeparator();
    add(file, QStringLiteral("&Close"), QStringLiteral("Close the file list editor."), QKeySequence(Qt::CTRL | Qt::Key_W), [this] { close(); });
    QMenu *edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    auto openEntries = [this](bool parent) {
        for (int row : selectedEntries()) {
            const QString path = m_entries[row].value(QStringLiteral("Filename"));
            QDesktopServices::openUrl(QUrl::fromLocalFile(parent ? QFileInfo(path).absolutePath() : path));
        }
    };
    add(edit, QStringLiteral("&Open"), QStringLiteral("Open the selected entry."), QKeySequence(Qt::Key_Return), [openEntries] { openEntries(false); });
    add(edit, QStringLiteral("Open Path"), QStringLiteral("Open the selected entry's folder."), QKeySequence(Qt::CTRL | Qt::Key_Return), [openEntries] { openEntries(true); });
    edit->addSeparator();
    add(edit, QStringLiteral("Add F&older..."), QStringLiteral("Add a folder and its contents to the list."), {}, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, QStringLiteral("Add Folder"));
        if (!path.isEmpty()) addFolder(path);
    });
    add(edit, QStringLiteral("Add F&ile(s)..."), QStringLiteral("Add references to files."), {}, [this] {
        for (const QString &path : QFileDialog::getOpenFileNames(this, QStringLiteral("Add Files"))) addPath(path);
    });
    edit->addSeparator();
    add(edit, QStringLiteral("Read Extended &Information"), QStringLiteral("Read the selected files' current metadata."), QKeySequence(Qt::CTRL | Qt::Key_E), [this] { readInformation(false); });
    edit->addSeparator();
    add(edit, QStringLiteral("Cu&t"), QStringLiteral("Cut entries from this list, leaving the files untouched."), QKeySequence::Cut, [this] { copyEntries(true); });
    add(edit, QStringLiteral("&Copy"), QStringLiteral("Copy selected list entries."), QKeySequence::Copy, [this] { copyEntries(false); });
    m_paste = add(edit, QStringLiteral("&Paste"), QStringLiteral("Paste list entries or file references."), QKeySequence::Paste, [this] { pasteEntries(); });
    edit->addSeparator();
    add(edit, QStringLiteral("&Remove"), QStringLiteral("Remove selected entries without deleting files."), QKeySequence(Qt::Key_Delete), [this] { removeEntries(); });
    add(edit, QStringLiteral("Rena&me Entry"), QStringLiteral("Change the filename stored in the list, without renaming a file."), QKeySequence(Qt::Key_F2), [this] {
        const QList<int> rows = selectedEntries();
        if (!rows.isEmpty()) m_table->editItem(m_table->item(rows.first(), 0));
    });
    edit->addSeparator();
    add(edit, QStringLiteral("Select &All"), QStringLiteral("Select every entry."), QKeySequence::SelectAll, [this] { m_table->selectAll(); });
    QMenu *tools = menuBar()->addMenu(QStringLiteral("&Tools"));
    add(tools, QStringLiteral("&Update"), QStringLiteral("Refresh listed files and add current contents of listed folders."), {}, [this] { updateList(); });
    add(tools, QStringLiteral("Calculate Folder &Size"), QStringLiteral("Calculate the sizes of selected folders."), {}, [this] { calculateFolderSizes(); });
    add(tools, QStringLiteral("Remove &Duplicates"), QStringLiteral("Keep the first entry for each filename."), {}, [this] { removeDuplicates(); });
    add(tools, QStringLiteral("Change Drive &Letter..."), QStringLiteral("Change the drive letter of the entries on one drive."), {}, [this] {
        bool ok = false;
        const QString from = QInputDialog::getText(this, QStringLiteral("Change Drive Letter"), QStringLiteral("Drive letter in the list:"), QLineEdit::Normal, QString(), &ok);
        if (!ok || from.isEmpty()) return;
        const QString to = QInputDialog::getText(this, QStringLiteral("Change Drive Letter"), QStringLiteral("New drive letter:"), QLineEdit::Normal, QString(), &ok);
        if (ok && !to.isEmpty() && changeDriveLetter(from, to) < 0) QMessageBox::warning(this, windowTitle(), I18n::text("A drive letter is one letter, such as D or D:."));
    });
    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    add(help, QStringLiteral("&Help Topics"), QStringLiteral("Show file list editor help."), QKeySequence::HelpContents, [this] {
        QMessageBox::information(this, windowTitle(), I18n::text("Add files or folders to make a list, or import another list. Removing and renaming change only the list, not the files."));
    });
    help->addSeparator();
    add(help, QStringLiteral("&About Everywhere File List Editor"), QStringLiteral("About this file list editor."), QKeySequence(Qt::CTRL | Qt::Key_F1), [this] {
        QMessageBox::about(this, windowTitle(), windowTitle() + QStringLiteral("\nGPL-3.0-or-later"));
    });
    connect(edit, &QMenu::aboutToShow, this, [this, edit] {
        const bool selected = !selectedEntries().isEmpty();
        const QSet<QString> always = {QStringLiteral("Add Folder..."), QStringLiteral("Add File(s)..."), QStringLiteral("Select All")};
        for (QAction *action : edit->actions()) {
            if (action->isSeparator()) continue;
            const QString name = QString(action->text()).remove(QLatin1Char('&'));
            if (!always.contains(name) && action != m_paste) action->setEnabled(selected);
        }
        const QMimeData *mime = QApplication::clipboard()->mimeData();
        m_paste->setEnabled(mime && (mime->hasUrls() || mime->hasText() || mime->hasFormat(QStringLiteral("application/x-everywhere-efu"))));
    });
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (item->column() != 0 || item->row() >= m_entries.size()) return;
        if (item->text().isEmpty()) { const QSignalBlocker block(m_table); item->setText(m_entries[item->row()].value(QStringLiteral("Filename"))); return; }
        m_entries[item->row()][QStringLiteral("Filename")] = item->text();
        m_modified = true; updateTitle();
    });
    connect(m_table, &QTableWidget::itemDoubleClicked, this, [openEntries] { openEntries(false); });
    resize(1000, 600);
    rebuild();
}

QList<int> FileListEditor::selectedEntries() const {
    QList<int> rows;
    for (const QModelIndex &row : m_table->selectionModel()->selectedRows()) rows << row.row();
    std::sort(rows.begin(), rows.end());
    return rows;
}
void FileListEditor::updateTitle() {
    setWindowTitle(QStringLiteral("%1%2 - Everywhere File List Editor").arg(m_path.isEmpty() ? QStringLiteral("Untitled") : QFileInfo(m_path).fileName(), m_modified ? QStringLiteral(" *") : QString()));
}
void FileListEditor::rebuild() {
    const QSignalBlocker block(m_table);
    const QStringList shown = {QStringLiteral("Filename"), QStringLiteral("Size"), QStringLiteral("Extension"), QStringLiteral("Type"), QStringLiteral("Date Modified"), QStringLiteral("Date Created"), QStringLiteral("Attributes")};
    m_table->setColumnCount(shown.size()); m_table->setHorizontalHeaderLabels(shown); m_table->setRowCount(m_entries.size());
    for (int row = 0; row < m_entries.size(); ++row) {
        const auto &entry = m_entries[row];
        const QString path = entry.value(QStringLiteral("Filename"));
        const bool folder = (entry.value(QStringLiteral("Attributes")).toUInt() & 16) != 0;
        QStringList cells = {path, entry.value(QStringLiteral("Size")).isEmpty() ? QString() : ResultModel::formatSize(entry.value(QStringLiteral("Size")).toULongLong()),
                             folder ? QString() : QFileInfo(path).suffix(), ResultModel::typeName(path, folder),
                             ResultModel::formatTime(entry.value(QStringLiteral("Date Modified")).toLongLong()), ResultModel::formatTime(entry.value(QStringLiteral("Date Created")).toLongLong()), ResultModel::formatAttributes(entry.value(QStringLiteral("Attributes")).toUInt())};
        for (int col = 0; col < cells.size(); ++col) m_table->setItem(row, col, new QTableWidgetItem(cells[col]));
    }
    m_table->setColumnWidth(0, 400);
    statusBar()->showMessage(I18n::text(m_entries.size() == 1 ? "$o item" : "$o items").replace(QStringLiteral("$o"), QLocale().toString(m_entries.size())));
    updateTitle();
}
QString FileListEditor::textFor(const QList<int> &rows) const {
    QStringList headings;
    for (const QString &field : m_fields) headings << (field.contains(QLatin1Char(',')) || field.contains(QLatin1Char('"')) || field.contains(QLatin1Char('\n')) ? csv(field) : field);
    QString output = headings.join(QLatin1Char(',')) + QStringLiteral("\r\n");
    for (int row : rows) {
        QStringList values;
        for (const QString &field : m_fields) {
            const QString value = m_entries[row].value(field);
            values << (field == QLatin1String("Filename") || value.contains(QLatin1Char(',')) || value.contains(QLatin1Char('"')) || value.contains(QLatin1Char('\n')) ? csv(value) : value);
        }
        output += values.join(QLatin1Char(',')) + QStringLiteral("\r\n");
    }
    return output;
}
QString FileListEditor::text() const { QList<int> rows; for (int i = 0; i < m_entries.size(); ++i) rows << i; return textFor(rows); }
void FileListEditor::setText(const QString &text) { importText(text.toUtf8(), true); }
bool FileListEditor::importText(const QByteArray &bytes, bool replace) {
    if (bytes.size() > MaxListBytes) return false;
    const auto rows = Importer::parseCsv(bytes);
    if (rows.isEmpty() || rows.size() > MaxEntries + 1) return false;
    QStringList fields = rows.first();
    const auto has = [&fields](const QString &name) { return std::any_of(fields.cbegin(), fields.cend(), [&name](const QString &f) { return f.compare(name, Qt::CaseInsensitive) == 0; }); };
    const bool header = has(QStringLiteral("Filename")) || (has(QStringLiteral("Name")) && has(QStringLiteral("Path")));
    if (!header) {
        const QStringList lines = QString::fromUtf8(bytes).split(QLatin1Char('\n'));
        if (lines.size() > MaxEntries + 1 || (!replace && m_entries.size() + lines.size() > MaxEntries + 1)) return false;
        QList<QMap<QString, QString>> entries;
        for (QString line : lines) {
            if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
            if (line.startsWith(QLatin1Char('"')) && line.endsWith(QLatin1Char('"'))) {
                const auto quoted = Importer::parseCsv(line.toUtf8());
                if (quoted.size() == 1 && quoted.first().size() == 1) line = quoted.first().first();
            }
            if (!line.isEmpty()) entries << QMap<QString, QString>{{QStringLiteral("Filename"), line}};
        }
        if (replace) { m_entries.clear(); m_fields = defaultFields(); }
        m_entries.append(entries); m_modified = true; rebuild(); return true;
    }
    QStringList knownFields = defaultFields(); knownFields << QStringLiteral("Name") << QStringLiteral("Path");
    for (QString &field : fields) for (const QString &known : knownFields) if (field.compare(known, Qt::CaseInsensitive) == 0) field = known;
    QList<QMap<QString, QString>> entries;
    for (int i = header ? 1 : 0; i < rows.size(); ++i) {
        QMap<QString, QString> entry;
        for (int col = 0; col < fields.size(); ++col) entry.insert(fields[col], rows[i].value(col));
        if (entry.value(QStringLiteral("Filename")).isEmpty() && !entry.value(QStringLiteral("Name")).isEmpty()) {
            QString path = entry.value(QStringLiteral("Path"));
            if (!path.isEmpty() && !path.endsWith(QLatin1Char('/')) && !path.endsWith(QLatin1Char('\\'))) path += path.contains(QLatin1Char('\\')) ? QLatin1Char('\\') : QLatin1Char('/');
            entry[QStringLiteral("Filename")] = path + entry.value(QStringLiteral("Name"));
        }
        // Dates as FILETIME, or written out (ISO 8601, with or without the T), are kept as FILETIME.
        for (const QString &field : {QStringLiteral("Date Modified"), QStringLiteral("Date Created")}) {
            bool numeric = false; const QString text = entry.value(field); text.toLongLong(&numeric);
            if (!numeric && !text.isEmpty()) {
                QDateTime date = QDateTime::fromString(text, Qt::ISODate);
                if (!date.isValid()) date = QDateTime::fromString(text, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
                if (date.isValid()) entry[field] = filetime(date);
            }
        }
        // Attributes in hexadecimal (0x10) are kept in decimal, as the list writes them.
        if (const QString attributes = entry.value(QStringLiteral("Attributes")).trimmed(); attributes.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
            bool ok = false; const uint value = attributes.mid(2).toUInt(&ok, 16);
            if (ok) entry[QStringLiteral("Attributes")] = QString::number(value);
        }
        if (!entry.value(QStringLiteral("Filename")).isEmpty()) entries << entry;
    }
    if ((!replace && m_entries.size() + entries.size() > MaxEntries) || fields.size() > 256) return false;
    if (replace) { m_entries.clear(); m_fields = defaultFields(); }
    for (const QString &field : fields) if (!m_fields.contains(field)) m_fields << field;
    m_entries.append(entries); m_modified = true; rebuild(); return true;
}
void FileListEditor::addPath(const QString &path) {
    if (!QFileInfo::exists(path) || m_entries.size() >= MaxEntries) return;
    m_entries << information(path); m_modified = true; rebuild();
}
// The loops below let events through only once their progress window is there, which keeps the editor from being closed
// under them.
void FileListEditor::addFolder(const QString &path) {
    addPath(path);
    QProgressDialog progress(QStringLiteral("Adding folder entries..."), QStringLiteral("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    QDirIterator files(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    int count = 0;
    while (files.hasNext() && m_entries.size() < MaxEntries) {
        m_entries << information(files.next());
        if (++count % 256 == 0) { progress.show(); QApplication::processEvents(); if (progress.wasCanceled()) break; }
    }
    m_modified = true; rebuild();
    if (files.hasNext() && !progress.wasCanceled()) QMessageBox::warning(this, windowTitle(), I18n::text("The list is full. It is not complete."));
}
void FileListEditor::removeEntries() {
    QList<int> rows = selectedEntries();
    if (rows.isEmpty()) return;
    for (auto it = rows.crbegin(); it != rows.crend(); ++it) m_entries.removeAt(*it);
    m_modified = true; rebuild();
}
void FileListEditor::copyEntries(bool cut) {
    const QList<int> rows = selectedEntries(); if (rows.isEmpty()) return;
    auto *mime = new QMimeData;
    const QByteArray bytes = textFor(rows).toUtf8();
    mime->setData(QStringLiteral("application/x-everywhere-efu"), bytes); mime->setText(QString::fromUtf8(bytes));
    QList<QUrl> urls;
    for (int row : rows) { const QString path = m_entries[row].value(QStringLiteral("Filename")); if (QFileInfo(path).isAbsolute()) urls << QUrl::fromLocalFile(path); }
    mime->setUrls(urls); QApplication::clipboard()->setMimeData(mime);
    if (cut) removeEntries();
}
void FileListEditor::pasteEntries() {
    const QMimeData *mime = QApplication::clipboard()->mimeData(); if (!mime) return;
    bool ok = true;
    if (mime->hasFormat(QStringLiteral("application/x-everywhere-efu"))) ok = importText(mime->data(QStringLiteral("application/x-everywhere-efu")), false);
    else if (mime->hasUrls()) for (const QUrl &url : mime->urls()) { if (url.isLocalFile()) addPath(url.toLocalFile()); }
    else if (mime->hasText()) ok = importText(mime->text().toUtf8(), false);
    if (!ok) QMessageBox::warning(this, windowTitle(), I18n::text("What is on the clipboard cannot be added to the list."));
}

void FileListEditor::readInformation(bool all) {
    QList<int> rows = selectedEntries(); if (all) { rows.clear(); for (int i = 0; i < m_entries.size(); ++i) rows << i; }
    for (int row : rows) {
        const QString path = m_entries[row].value(QStringLiteral("Filename"));
        if (!QFileInfo::exists(path)) continue;  // offline list entries are not silently discarded
        const auto values = information(path);
        for (auto it = values.cbegin(); it != values.cend(); ++it) m_entries[row][it.key()] = it.value();
    }
    if (!rows.isEmpty()) { m_modified = true; rebuild(); }
}
void FileListEditor::removeDuplicates() {
    QSet<QString> seen; QList<QMap<QString, QString>> unique;
    for (const auto &entry : std::as_const(m_entries)) { const QString path = entry.value(QStringLiteral("Filename")); if (!seen.contains(path)) { unique << entry; seen.insert(path); } }
    if (unique.size() == m_entries.size()) return;
    m_entries = std::move(unique); m_modified = true; rebuild();
}
int FileListEditor::changeDriveLetter(const QString &from, const QString &to) {
    const QString old = driveOf(from), now = driveOf(to);
    if (old.isEmpty() || now.isEmpty()) return -1;
    int changed = 0;
    for (auto &entry : m_entries) {
        QString &path = entry[QStringLiteral("Filename")];
        if (path.size() >= 2 && path.left(2).compare(old, Qt::CaseInsensitive) == 0 && (path.size() == 2 || path[2] == QLatin1Char('\\') || path[2] == QLatin1Char('/'))) {
            path.replace(0, 2, now);
            ++changed;
        }
    }
    if (changed) { m_modified = true; rebuild(); }
    return changed;
}
void FileListEditor::updateList() {
    // What is gone from the disk leaves the list; entries that are not paths on this machine (relative names, URLs) stay.
    const int before = m_entries.size();
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const QMap<QString, QString> &entry) {
        const QString path = entry.value(QStringLiteral("Filename"));
        return QFileInfo(path).isAbsolute() && !path.contains(QLatin1String("://")) && !QFileInfo::exists(path);
    }), m_entries.end());
    if (m_entries.size() != before) m_modified = true;
    readInformation(true);
    QSet<QString> known;
    QStringList folders;
    for (const auto &entry : std::as_const(m_entries)) {
        const QString path = entry.value(QStringLiteral("Filename"));
        known.insert(path);
        if (QFileInfo(path).isDir() && !QFileInfo(path).isSymLink()) folders << QDir::cleanPath(path);
    }
    std::sort(folders.begin(), folders.end(), [](const QString &a, const QString &b) { return a.size() < b.size(); });
    QStringList roots;
    for (const QString &path : folders)
        if (!std::any_of(roots.cbegin(), roots.cend(), [&path](const QString &root) { return path == root || path.startsWith(root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')); })) roots << path;
    QProgressDialog progress(QStringLiteral("Updating file list..."), QStringLiteral("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    int visited = 0;
    bool full = false;
    for (const QString &path : roots) {
        QDirIterator files(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString entry = files.next();
            if (!known.contains(entry)) {
                if (m_entries.size() >= MaxEntries) { full = true; break; }
                m_entries << information(entry); known.insert(entry); m_modified = true;
            }
            if (++visited % 256 == 0) { progress.show(); QApplication::processEvents(); if (progress.wasCanceled()) break; }
        }
        if (full || progress.wasCanceled()) break;
    }
    rebuild();
    if (full) QMessageBox::warning(this, windowTitle(), I18n::text("The list is full. It is not complete."));
}

void FileListEditor::calculateFolderSizes() {
    const QList<int> selected = selectedEntries();
    QProgressDialog progress(QStringLiteral("Calculating folder sizes..."), QStringLiteral("Cancel"), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    for (int row : selected) {
        const QString path = m_entries[row].value(QStringLiteral("Filename")); if (!QFileInfo(path).isDir() || QFileInfo(path).isSymLink()) continue;
        quint64 total = 0; int visited = 0;
        QDirIterator files(path, QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            files.next(); const QFileInfo entry = files.fileInfo(); if (!entry.isSymLink()) total += static_cast<quint64>(qMax<qint64>(0, entry.size()));
            if (++visited % 256 == 0) { progress.show(); QApplication::processEvents(); if (progress.wasCanceled()) return; }
        }
        m_entries[row][QStringLiteral("Size")] = QString::number(total); m_modified = true;
    }
    rebuild();
}
bool FileListEditor::open(const QString &path) {
    QFile input(path); if (!input.open(QIODevice::ReadOnly) || input.size() > MaxListBytes) return false;
    if (!importText(input.readAll(), true)) return false;
    m_path = path; m_modified = false; updateTitle(); return true;
}
bool FileListEditor::save(const QString &path) {
    QSaveFile output(path); if (!output.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes = text().toUtf8(); if (output.write(bytes) != bytes.size() || !output.commit()) return false;
    m_path = path; m_modified = false; updateTitle(); return true;
}
bool FileListEditor::saveCurrent(bool newPath) {
    const QString path = newPath || m_path.isEmpty() ? QFileDialog::getSaveFileName(this, QStringLiteral("Save File List"), m_path.isEmpty() ? QStringLiteral("Untitled.efu") : m_path, QStringLiteral("File lists (*.efu)")) : m_path;
    if (path.isEmpty()) return false;
    if (save(path)) return true;
    QMessageBox::warning(this, windowTitle(), I18n::text("Could not write %1").arg(QDir::toNativeSeparators(path))); return false;
}
bool FileListEditor::maybeSave() {
    if (!m_modified) return true;
    const auto answer = QMessageBox::question(this, windowTitle(), I18n::text("Save changes to this file list?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && saveCurrent(false));
}
void FileListEditor::closeEvent(QCloseEvent *event) { if (maybeSave()) event->accept(); else event->ignore(); }
bool FileListEditor::exportTo(const QString &path, ResultsExport::Format format, bool selectedOnly, QString *error) const {
    if (format == ResultsExport::Format::Auto) format = ResultsExport::formatForPath(path);
    QList<int> rows = selectedEntries(); if (!selectedOnly) { rows.clear(); for (int i = 0; i < m_entries.size(); ++i) rows << i; }
    QSaveFile output(path); if (!output.open(QIODevice::WriteOnly)) { *error = output.errorString(); return false; }
    ResultsExport::Writer writer(output, format, m_fields);
    for (int row : rows) {
        const auto &entry = m_entries[row]; QList<QVariant> values;
        for (const QString &field : m_fields) {
            const QString value = entry.value(field);
            const bool number = field == QLatin1String("Size") || field == QLatin1String("Attributes") || field.startsWith(QLatin1String("Date "));
            values << (value.isEmpty() ? QVariant() : number ? QVariant::fromValue(value.toULongLong()) : QVariant(value));
        }
        if (!writer.row(entry.value(QStringLiteral("Filename")), (entry.value(QStringLiteral("Attributes")).toUInt() & 16) != 0, values)) { *error = output.errorString(); return false; }
    }
    if (!writer.finish() || !output.commit()) { *error = output.errorString(); return false; }
    return true;
}
