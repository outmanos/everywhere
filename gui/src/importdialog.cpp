#include "i18n.h"
#include "importdialog.h"
#include "spoken.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

ImportDialog::ImportDialog(const Options &current, const QList<CommandInfo> &commands, QWidget *parent)
    : QDialog(parent), m_current(current), m_commands(commands) {
    setWindowTitle(QStringLiteral("Import Everything Settings"));
    resize(680, 560);
    auto *intro = new QLabel(QStringLiteral("Choose Everything's files: Everything.ini, Filters.csv, Bookmarks.csv, Search History.csv, Run History.csv "
                                            "and Session.json, or the folder that has them (on Windows, %APPDATA%\\Everything)."));
    intro->setWordWrap(true);
    m_files = new QListWidget;
    setSpokenName(m_files, QStringLiteral("Files"));
    m_files->setMaximumHeight(110);
    auto *addFiles = new QPushButton(I18n::text("Add Files..."));
    auto *addFolder = new QPushButton(I18n::text("Add Folder..."));
    auto *remove = new QPushButton(I18n::text("Remove"));
    auto *side = new QVBoxLayout;
    for (QPushButton *b : {addFiles, addFolder, remove}) side->addWidget(b);
    side->addStretch(1);
    auto *top = new QHBoxLayout;
    top->addWidget(m_files, 1);
    top->addLayout(side);
    m_drives = new QLineEdit;
    m_drives->setPlaceholderText(QStringLiteral("E:=/mnt/music;C:=/home/me   (others: C: becomes /mnt/c)"));
    m_drives->setToolTip(QStringLiteral("Where each Windows drive is here. A drive that is not listed becomes /mnt/<letter>."));
    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Drives"), m_drives);
    m_settings = new QCheckBox(I18n::text("Settings"));
    m_keys = new QCheckBox(I18n::text("Keyboard shortcuts"));
    m_filters = new QCheckBox(I18n::text("Filters"));
    m_bookmarks = new QCheckBox(I18n::text("Bookmarks"));
    m_history = new QCheckBox(I18n::text("Search history"));
    m_runs = new QCheckBox(I18n::text("Run history (Run Count and Date Run)"));
    m_tabs = new QCheckBox(I18n::text("Tabs of the last session"));
    auto *ticks = new QHBoxLayout;
    auto *left = new QVBoxLayout, *right = new QVBoxLayout;
    for (QCheckBox *b : {m_settings, m_keys, m_filters, m_bookmarks}) left->addWidget(b);
    for (QCheckBox *b : {m_history, m_runs, m_tabs}) right->addWidget(b);
    ticks->addLayout(left);
    ticks->addLayout(right);
    for (QCheckBox *b : {m_settings, m_keys, m_filters, m_bookmarks, m_history, m_runs, m_tabs}) b->setChecked(true);
    m_report = new QPlainTextEdit;
    setSpokenName(m_report, QStringLiteral("Report"));
    m_report->setReadOnly(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Import"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(top);
    layout->addLayout(form);
    layout->addLayout(ticks);
    layout->addWidget(m_report, 1);
    layout->addWidget(buttons);
    connect(addFiles, &QPushButton::clicked, this, [this] {
        for (const QString &f : QFileDialog::getOpenFileNames(this, QStringLiteral("Everything's files"), QString(),
                                                              QStringLiteral("Everything files (*.ini *.csv *.json);;All files (*)")))
            addPath(f);
    });
    connect(addFolder, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("The folder with Everything's files"));
        if (!dir.isEmpty()) addPath(dir);
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        qDeleteAll(m_files->selectedItems());
        replan();
    });
    connect(m_drives, &QLineEdit::editingFinished, this, [this] { replan(); });
    replan();
}

void ImportDialog::addPath(const QString &path) {
    for (int i = 0; i < m_files->count(); ++i)
        if (m_files->item(i)->text() == path) return;
    m_files->addItem(path);
    replan();
}

void ImportDialog::setPathMap(const QString &text) {
    m_drives->setText(text);
    replan();
}

void ImportDialog::replan() {
    QStringList paths;
    for (int i = 0; i < m_files->count(); ++i) paths << m_files->item(i)->text();
    m_plan = Importer::plan(paths, Importer::PathMap::parse(m_drives->text()), m_current, m_commands);
    QStringList lines = m_plan.notes;
    if (paths.isEmpty()) lines << QStringLiteral("Add the files to see what they hold.");
    else if (m_plan.empty()) lines << QStringLiteral("Nothing to import was found in them.");
    m_report->setPlainText(lines.join(QLatin1Char('\n')));
    m_settings->setEnabled(m_plan.settingsChanged > 0);
    m_keys->setEnabled(m_plan.keysChanged > 0);
    m_filters->setEnabled(m_plan.filtersRead);
    m_bookmarks->setEnabled(!m_plan.bookmarks.isEmpty());
    m_history->setEnabled(!m_plan.history.isEmpty());
    m_runs->setEnabled(!m_plan.runs.isEmpty());
    m_tabs->setEnabled(!m_plan.tabs.isEmpty());
}

bool ImportDialog::wantSettings() const { return m_settings->isEnabled() && m_settings->isChecked(); }
bool ImportDialog::wantKeys() const { return m_keys->isEnabled() && m_keys->isChecked(); }
bool ImportDialog::wantFilters() const { return m_filters->isEnabled() && m_filters->isChecked(); }
bool ImportDialog::wantBookmarks() const { return m_bookmarks->isEnabled() && m_bookmarks->isChecked(); }
bool ImportDialog::wantHistory() const { return m_history->isEnabled() && m_history->isChecked(); }
bool ImportDialog::wantRuns() const { return m_runs->isEnabled() && m_runs->isChecked(); }
bool ImportDialog::wantTabs() const { return m_tabs->isEnabled() && m_tabs->isChecked(); }
