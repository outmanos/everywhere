#include "settingsfile.h"
#include "resultcolors.h"
#include "i18n.h"
#include "windowsstandalone.h"
#include "optionsdialog.h"
#include "indexpages.h"
#include "serverpages.h"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#undef far
#undef near
#endif
#include <QButtonGroup>
#include <QDesktopServices>
#include <QIcon>
#include <QUrl>
#include <QStyleHints>
#include <QScopedValueRollback>
#include <QGuiApplication>
#include <QRadioButton>
#include <QFileDialog>
#include <QStandardItemModel>
#include "choices.h"
#include "tooltips.h"

#include <QApplication>
#include <QAbstractButton>
#include <QTemporaryDir>
#include <QTimer>
#include "toolsdialogs.h"
#include <QCheckBox>
#include <QFontComboBox>
#include <QLineEdit>
#include <QKeyEvent>
#include <QShortcut>
#include <QTextDocument>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDir>
#include <QFontDatabase>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QPainter>
#include <QStyle>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QUrlQuery>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QListWidget>
#ifdef Q_OS_WIN
#include "pluginhost.h"
#endif
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QScrollArea>
#include <QScreen>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStackedLayout>
#include <QStyleFactory>
#include <QTableWidget>
#include <QHeaderView>
#include <QVBoxLayout>

#include "hotkey.h"
#include "resultmodel.h"
#include "spoken.h"

#include <QFile>
#include <QPushButton>
#include <QSettings>
#include <QStorageInfo>
#include <QTreeWidget>
#include <functional>

namespace {
QWidget *page(QFormLayout **form) {
    auto *w = new QWidget;
    *form = new QFormLayout(w);
    (*form)->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    (*form)->setLabelAlignment(Qt::AlignLeft);
    return w;
}

// The indexing modes as the Options dialog hands them to the main window: 0 manual, 1 helper,
// 2 administrator, 3 service.
int modeInt(WindowsStandalone::Mode mode) {
    switch (mode) {
    case WindowsStandalone::Mode::Helper: return 1;
    case WindowsStandalone::Mode::Administrator: return 2;
    case WindowsStandalone::Mode::Service: return 3;
    case WindowsStandalone::Mode::Manual: break;
    }
    return 0;
}

// Whether the service's installed/running state differs from what the mode asks for.
bool serviceChangePending(int chosenMode) {
    if (!WindowsStandalone::enabled) return false;
    if (chosenMode == 3)
        return !WindowsStandalone::serviceInstalled() || !WindowsStandalone::serviceRunning();
    return WindowsStandalone::serviceInstalled();
}
}  // namespace

OptionsDialog::OptionsDialog(const Options &current, const QString &socketPath, QWidget *parent, FilesystemApply filesystemApply) : QDialog(parent) {
    m_filesystemApply = filesystemApply ? std::move(filesystemApply) : IndexPages::applyFilesystemChanges;
    // The backend beside the window, as administrator: Windows asks the user first.
    m_elevated = [](const QStringList &arguments, QString *error) {
        const QString backend = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("everywhered.exe"));
        return WindowsStandalone::elevate(backend, arguments, true, error);
    };
    m_appliedOptions = current;
    QTemporaryDir defaults;
    QSettings defaultSettings(defaults.filePath(QStringLiteral("defaults.ini")), QSettings::IniFormat);
    Options().saveTo(defaultSettings);
    for (const QString &key : defaultSettings.allKeys()) m_settingDefaults.insert(key, defaultSettings.value(key));
    AppSettings stored;
    for (const QString &key : stored.allKeys())
        if (SettingsTransferDialog::isSetting(key)) m_storedSettings.insert(key, stored.value(key));
    setWindowTitle(QStringLiteral("Options"));
    setProperty("optionsTooltipScope", true);
    resize(780, 540);
    setSizeGripEnabled(true);
    m_tree = new QTreeWidget;
    setSpokenName(m_tree, QStringLiteral("Pages"));
    m_tree->setHeaderHidden(true);
    m_tree->setFixedWidth(200);
    m_stack = new QStackedWidget;
    // The pages in E0's tree: General (with its own pages below), History, Indexes (and its), Plug-ins and Advanced.
    // Pages E0 has no place for (Appearance, Preview) hang under General at the end.
    struct Node {
        QString name;
        QWidget *widget;
        int parent;  // index in this list, or -1
        int stack;   // the number showPage() uses (-1: none)
    };
    const QString windowsOnly = QStringLiteral("This page of Everything's Options is for Windows only: Everywhere has nothing to set here.");
    IndexPages::Actions indexActions;
    indexActions.socketPath = socketPath;
#ifdef Q_OS_LINUX
    if (socketPath == QLatin1String("/run/everywhere/everywhere.sock")) indexActions.restartService = [this] { emit restartServiceRequested(); };
#endif
    indexActions.rescanAll = [this] { emit rebuildRequested(); };
    indexActions.fileListEditor = [this] { emit fileListEditorRequested(); };
    indexActions.rescanMount = [this](const QString &mountPoint) { emit rescanMountRequested(mountPoint); };
    if (WindowsStandalone::ownsSocket(socketPath)) {
        indexActions.indexVolume = [this](const QString &root) { emit indexVolumeRequested(root); };
        const auto mode = WindowsStandalone::installedMode();
        indexActions.indexNetworkVolumes =
            mode == WindowsStandalone::Mode::Manual || mode == WindowsStandalone::Mode::Administrator;
    }
    indexActions.recentFileLists = AppSettings().value(QStringLiteral("recentFileLists")).toStringList();
    QWidget *indexesWidget = IndexPages::indexes(indexActions);
#ifdef Q_OS_LINUX
    IndexPages::FilesystemSettings filesystemSettings;
    if (socketPath == QLatin1String("/run/everywhere/everywhere.sock")) filesystemSettings = IndexPages::readFilesystemSettings();
    else filesystemSettings.error = QStringLiteral("These settings configure the system indexing service; this window is connected to a different service.");
    QWidget *networkWidget = IndexPages::linuxNetwork(indexActions, filesystemSettings);
#else
    QWidget *networkWidget = IndexPages::volumes(QStringLiteral("network"), indexActions);
#endif
    m_status = indexesWidget->findChild<QLabel *>(QStringLiteral("serviceStatus"));
    QList<Node> nodes = {
        {I18n::text("General"), generalPage(), -1, 0},
        {I18n::text("UI"), uiPage(), 0, 11},
        {I18n::text("Home"), homePage(), 0, 7},
        {I18n::text("Search"), searchPage(), 0, 2},
        {I18n::text("Results"), resultsPage(), 0, 3},
        {I18n::text("View"), viewPage(), 0, 6},
        {I18n::text("Context Menu"), contextPage(), 0, 12},
        {I18n::text("Fonts and Colors"), lookPage(), 0, 8},
        {I18n::text("Keyboard"), keysPage(), 0, 9},
        {I18n::text("Appearance"), interfacePage(), 0, 1},
        {I18n::text("Preview"), previewPage(), 0, 5},
        {I18n::text("History"), historyPage(), -1, 13},
        {I18n::text("Indexes"), indexesWidget, -1, 10},
        {I18n::text("FAT"), IndexPages::volumes(QStringLiteral("fat"), indexActions), 12, 14},
        {I18n::text("NTFS"), IndexPages::volumes(QStringLiteral("ntfs"), indexActions), 12, 15},
        {I18n::text("ReFS"), IndexPages::volumes(QStringLiteral("refs"), indexActions), 12, 16},
        {I18n::text("Network Drives"), networkWidget, 12, 17},
        {I18n::text("Folders"), IndexPages::folders(indexActions), 12, 18},
        {I18n::text("File Lists"), IndexPages::fileLists(indexActions), 12, 19},
        {I18n::text("Network Indexes"), IndexPages::networkIndexes(), 12, 20},
        {I18n::text("Properties"), IndexPages::properties(), 12, 21},
        {I18n::text("Exclude"), IndexPages::exclude(), 12, 22},
        {I18n::text("Plug-ins"), pluginsPage(), -1, 23},
        {I18n::text("Advanced"), advancedPage(), -1, 24},
    };
    // Search > Remember last search and Home > Search > (Use last value) are one setting.
    if (QCheckBox *remember = m_bools.value(QStringLiteral("homeSearchLast"))) {
        connect(remember, &QCheckBox::toggled, this, [this](bool on) { m_homeSearchMode->setCurrentIndex(on ? 0 : 1); });
        connect(m_homeSearchMode, &QComboBox::currentIndexChanged, this, [remember](int at) { remember->setChecked(at == 0); });
    }
    // The stack is in the order of the numbers.
#ifdef Q_OS_LINUX
    const QStringList kinds = {QStringLiteral("btrfs"), QStringLiteral("ext4"), QStringLiteral("xfs"), QStringLiteral("zfs")};
    const QStringList titles = {QStringLiteral("btrfs"), QStringLiteral("ext4"), QStringLiteral("XFS"), QStringLiteral("ZFS")};
    for (int i = 0; i < kinds.size(); ++i) nodes.insert(17 + i, {titles[i], IndexPages::linuxFilesystem(kinds[i], indexActions, filesystemSettings), 12, 25 + i});
#endif
    // The servers built into the backend, as Everything's plug-in pages under Plug-ins.
    for (int i = 0; i < nodes.size(); ++i)
        if (nodes[i].stack == 23) {
            nodes.insert(i + 1, {I18n::text("HTTP Server"), ServerPages::http(), i, 29});
            nodes.insert(i + 2, {I18n::text("ETP/FTP Server"), ServerPages::etp(), i, 30});
            break;
        }
    QList<QWidget *> byStack(31, nullptr);
    for (const Node &n : nodes)
        if (n.stack >= 0) byStack[n.stack] = n.widget;
    for (QWidget *w : std::as_const(byStack)) m_stack->addWidget(w ? w : new QWidget);
    m_pageItems = QList<QTreeWidgetItem *>(31, nullptr);
    QList<QTreeWidgetItem *> items;
    for (const Node &n : nodes) {
        auto *item = n.parent < 0 ? new QTreeWidgetItem(m_tree) : new QTreeWidgetItem(items[n.parent]);
        item->setText(0, n.name);
        item->setData(0, Qt::UserRole, n.stack);
        items.append(item);
        if (n.stack >= 0) m_pageItems[n.stack] = item;
    }
    m_tree->expandAll();
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *now) {
        if (!now) return;
        const int stack = now->data(0, Qt::UserRole).toInt();
        if (stack >= 0) { if (m_searchContent) m_searchContent->setCurrentIndex(0); m_stack->setCurrentIndex(stack); if (stack == 24) refreshAdvanced(); }
        else if (now->childCount() > 0) m_tree->setCurrentItem(now->child(0));  // a heading shows its first page
    });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply);
    // E0 uses Enter/Escape here; desktop-added Alt+O/C would conflict with page controls.
    buttons->button(QDialogButtonBox::Ok)->setText(I18n::text("OK"));
    buttons->button(QDialogButtonBox::Cancel)->setText(I18n::text("Cancel"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (applyPending()) accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *restoreDefaults = new QPushButton(I18n::text("&Restore Defaults"));
    connect(restoreDefaults, &QPushButton::clicked, this, &OptionsDialog::restorePageDefaults);
    m_apply = buttons->button(QDialogButtonBox::Apply);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    m_apply->setText(I18n::text("&Apply"));
    connect(m_apply, &QPushButton::clicked, this, [this] {
        const QString previous = m_appliedOptions.language;
        if (applyPending() && m_appliedOptions.language != previous) emit languageApplied();
    });
    // The pages are built before the buttons exist, so the admin mark is put on now.
    updateIndexModeShield();

    auto *body = new QHBoxLayout;
    body->addWidget(m_tree);
    auto *page = new QVBoxLayout;
    m_optionsSearch = new QLineEdit;
    m_optionsSearch->setObjectName(QStringLiteral("optionsSearch"));
    m_optionsSearch->setPlaceholderText(I18n::text("Search settings"));
    m_optionsSearch->setAccessibleName(I18n::text("Search settings"));
    addClearButton(m_optionsSearch);
    m_optionsSearch->setToolTip(I18n::text("Search setting names. If no names match, search their descriptions. Press Enter to go to a match. Ctrl+F focuses this box."));
    m_optionsSearch->installEventFilter(this);
    m_optionsMatches = new QListWidget;
    m_optionsMatches->setObjectName(QStringLiteral("optionsSearchResults"));
    m_optionsMatches->setAccessibleName(I18n::text("Matching settings"));
    m_optionsMatches->hide();
    m_optionsMatches->installEventFilter(this);
    m_optionsSearchNote = new QLabel;
    m_optionsSearchNote->setObjectName(QStringLiteral("optionsSearchNote"));
    m_optionsSearchNote->hide();
    // The box and the button stand in line with the pages' own controls, which are inset by the layout margin.
#ifdef Q_OS_WIN
    const int inset = style()->pixelMetric(QStyle::PM_LayoutLeftMargin, nullptr, this);
#else
    const int inset = 0;  // the desktop's own theme lays these out
#endif
    auto *searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(inset, 0, inset, 0);
    searchRow->addWidget(m_optionsSearch);
    page->addLayout(searchRow);
    auto *resultsPage = new QWidget;
    auto *resultsLayout = new QVBoxLayout(resultsPage);
    resultsLayout->setContentsMargins(0, 0, 0, 0);
    resultsLayout->addWidget(m_optionsSearchNote);
    resultsLayout->addWidget(m_optionsMatches, 1);
    auto *content = new QWidget;
    m_searchContent = new QStackedLayout(content);
    m_searchContent->setContentsMargins(0, 0, 0, 0);
    // The pages sit in a scroll area: the dialog's smallest size is not that of its largest page (which made it open very large and keep it),
    // and when it is made smaller than a page the page scrolls.
    auto *stackScroll = new QScrollArea;
    stackScroll->setFrameShape(QFrame::NoFrame);
    stackScroll->setWidgetResizable(true);
    stackScroll->setWidget(m_stack);
    // At full width from the first paint, in the native style's own look (not a hairline until the pointer finds it).
    stackScroll->verticalScrollBar()->setProperty("fullScrollBar", true);
    stackScroll->horizontalScrollBar()->setProperty("fullScrollBar", true);
    m_searchContent->addWidget(stackScroll);
    // Wide enough for the widest page in the language of the program (Russian needs more than English), so none scrolls
    // sideways. Some pages know what they need only once they are shown.
    const auto widen = [this, stackScroll] {
        const int has = stackScroll->viewport()->width() - (stackScroll->verticalScrollBar()->isVisible() ? 0 : stackScroll->verticalScrollBar()->sizeHint().width());
        const int more = m_stack->minimumSizeHint().width() - has;
        setProperty("widthWanted", width() + qMax(0, more));
        if (more > 0) resize(qMin(width() + more, qMax(width(), screen()->availableGeometry().width() - 40)), height());
    };
    QTimer::singleShot(0, this, widen);
    connect(m_stack, &QStackedWidget::currentChanged, this, widen, Qt::QueuedConnection);
    m_searchContent->addWidget(resultsPage);
    page->addWidget(content, 1);
    auto *findSettings = new QShortcut(QKeySequence::Find, this);
    findSettings->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findSettings, &QShortcut::activated, this, [this] {
        m_optionsSearch->setFocus(); m_optionsSearch->selectAll();
        if (!m_optionsSearch->text().isEmpty()) searchSettings(m_optionsSearch->text());
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this] { m_searchContent->setCurrentIndex(0); });
    connect(m_optionsSearch, &QLineEdit::textChanged, this, &OptionsDialog::searchSettings);
    connect(m_optionsMatches, &QListWidget::itemClicked, this, &OptionsDialog::activateSettingMatch);
    auto *defaultsRow = new QHBoxLayout;
    defaultsRow->setContentsMargins(inset, 0, inset, 0);
    defaultsRow->addStretch(1);
    defaultsRow->addWidget(restoreDefaults);
    page->addLayout(defaultsRow);
    body->addLayout(page, 1);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(buttons);
    const QPair<QWidget *, const char *> tooltipBindings[] = {
        {m_uiScale, "scale"}, {m_singleClick, "singleClickOpen"}, {m_underlineTitles, "underlineTitles"},
        {m_alternate, "alternateRows"}, {m_sizeStandard, "sizeStandard"}, {m_sizeFormat, "sizeFormat"},
        {m_delay, "searchDelayMs"}, {m_precedence, "operatorPrecedence"}, {m_homeSearch, "homeSearch"}, {m_homeFilter, "homeFilter"},
        {m_runHistory, "keepRunHistory"}, {m_modifiedOnly, "modifiedOnly"}, {m_settingsFilter, "settingsFilter"},
        {m_lookTheme, "lookTheme"}, {m_lookPart, "lookPart"}, {m_lookFamily, "lookFamily"}, {m_lookSize, "lookSize"},
        {m_lookAccent, "lookAccent"}, {m_lookFg, "lookForeground"}, {m_lookBg, "lookBackground"}, {m_customCommand, "customCommand"},
        {m_homeSearchMode, "homeSearchMode"}, {m_homeColumnsMode, "homeColumnsMode"}, {m_sortColumn, "homeSort"}, {m_sortOrder, "homeSortOrder"},
        {m_homeView, "homeView"}, {m_homeIndex, "homeIndex"}, {m_homeFileList, "homeFileList"},
        {m_historyDaysOn, "historyDaysOn"}, {m_historyDays, "historyDays"}, {m_historySort, "historySort"},
        {m_runDaysOn, "runDaysOn"}, {m_runDays, "runDays"},
        {m_hotkeyNew, "hotkeyNew"}, {m_hotkey, "hotkeyShow"}, {m_hotkeyToggle, "hotkeyToggle"}, {m_keyFilter, "keyFilter"},
        {m_shortcutAdd, "shortcutAdd"}, {m_shortcutEdit, "shortcutEdit"}, {m_shortcutRemove, "shortcutRemove"},
        {m_lookFgDefault, "lookFgDefault"}, {m_lookFgCustom, "lookFgCustom"}, {m_lookBgDefault, "lookBgDefault"}, {m_lookBgCustom, "lookBgCustom"},
        {m_lookStyleDefault, "lookStyleDefault"}, {m_lookStyleCustom, "lookStyleCustom"}, {m_lookBoldBox, "lookBold"}
    };
    for (const auto &[widget, key] : tooltipBindings) Tooltips::option(widget, QString::fromLatin1(key));
    for (int at = 0; at < m_homeRules.size(); ++at) Tooltips::option(m_homeRules[at], QStringLiteral("homeRule%1").arg(at));
    for (int at = 0; at < m_contextRadios.size(); ++at) Tooltips::option(m_contextRadios[at], QStringLiteral("contextShow%1").arg(at));
    const QStringList accentKeys = {QStringLiteral("lookAccentNone"), QStringLiteral("lookAccentDefault"), QStringLiteral("lookAccentCustom")};
    for (int at = 0; at < m_lookAccentModes.size(); ++at) Tooltips::option(m_lookAccentModes[at], accentKeys[at]);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this, restoreDefaults](QTreeWidgetItem *item) {
        if (!item) return;
        static const QMap<int, int> sourceIds = {{0, 1065}, {11, 1070}, {7, 1118}, {2, 1127}, {3, 1141}, {6, 1083}, {12, 1099}, {8, 1156}, {9, 1163}, {13, 1186}, {24, 1649}, {10, 1190}};
        const int page = item->data(0, Qt::UserRole).toInt();
        const QWidget *widget = m_stack->widget(page);
        const QVariant resettable = widget ? widget->property("optionsResettable") : QVariant();
        restoreDefaults->setEnabled(!resettable.isValid() || resettable.toBool());
        Tooltips::set(restoreDefaults, QStringLiteral("Restore the settings on this page to their defaults. Apply or OK commits the changes; Cancel discards them."),
                      QStringLiteral("options/page%1/restoreDefaults").arg(page), sourceIds.value(page));
    });
    load(Options());
    for (QWidget *control : m_stack->findChildren<QWidget *>()) {
        QByteArray property;
        if (qobject_cast<QAbstractButton *>(control)) property = "checked";
        else if (qobject_cast<QComboBox *>(control)) property = "currentIndex";
        else if (qobject_cast<QLineEdit *>(control)) property = "text";
        else if (qobject_cast<QSpinBox *>(control)) property = "value";
        else if (qobject_cast<QKeySequenceEdit *>(control)) property = "keySequence";
        if (!property.isEmpty()) m_pageDefaults.append({control, property, control->property(property.constData())});
    }
    load(current);
    indexSettings();
    m_loading = false;
    auto dirty = [this] { if (!m_loading) QTimer::singleShot(0, this, &OptionsDialog::updateDirty); };
    for (QAbstractButton *control : findChildren<QAbstractButton *>()) connect(control, &QAbstractButton::toggled, this, dirty);
    for (QLineEdit *control : findChildren<QLineEdit *>()) connect(control, &QLineEdit::textChanged, this, dirty);
    for (QComboBox *control : findChildren<QComboBox *>()) connect(control, &QComboBox::currentIndexChanged, this, dirty);
    for (QSpinBox *control : findChildren<QSpinBox *>()) connect(control, &QSpinBox::valueChanged, this, dirty);
    for (QKeySequenceEdit *control : findChildren<QKeySequenceEdit *>()) connect(control, &QKeySequenceEdit::keySequenceChanged, this, dirty);
    for (QTableWidget *control : findChildren<QTableWidget *>()) connect(control, &QTableWidget::itemChanged, this, dirty);
    for (QListWidget *changing : findChildren<QListWidget *>())
        if (const QString name = changing->objectName(); name == QLatin1String("excludeFolders") || name == QLatin1String("extraFolders") ||
                                                         name == QLatin1String("extraFileLists") || name == QLatin1String("networkIndexes") || name == QLatin1String("propIndexed") ||
                                                         name.startsWith(QLatin1String("volumes:"))) {
            connect(changing->model(), &QAbstractItemModel::rowsInserted, this, dirty);
            connect(changing->model(), &QAbstractItemModel::rowsRemoved, this, dirty);
            connect(changing->model(), &QAbstractItemModel::modelReset, this, dirty);
            connect(changing->model(), &QAbstractItemModel::dataChanged, this, dirty);
        }
    m_tree->setCurrentItem(m_pageItems[0]);
    IndexPages::rememberExtra(this);  // what the Folders and File Lists pages loaded, to tell a change
    updateDirty();
}

void OptionsDialog::indexSettings() {
    auto plain = [](QString text) { text.remove(QLatin1Char('&')); return text.trimmed().remove(QChar(':')); };
    for (int page = 0; page < m_stack->count(); ++page) {
        auto *item = m_pageItems.value(page);
        if (!item) continue;
        QStringList parts;
        for (auto *ancestor = item; ancestor; ancestor = ancestor->parent()) parts.prepend(ancestor->text(0));
        const QString path = parts.join(QStringLiteral(" > "));
        auto *root = m_stack->widget(page);
        m_searchEntries.append({item->text(0), QString(), path, QString(), page, root});
        QSet<QWidget *> indexed;
        auto add = [&](const QString &label, QWidget *widget) {
            const QString name = plain(label);
            if (name.isEmpty() || !widget || indexed.contains(widget)) return;
            indexed.insert(widget);
            QTextDocument description;
            description.setHtml(widget->toolTip());
            m_searchEntries.append({name, description.toPlainText(), path, QString(), page, widget});
        };
        for (auto *label : root->findChildren<QLabel *>()) if (label->buddy()) add(label->text(), label->buddy());
        for (auto *button : root->findChildren<QAbstractButton *>()) add(button->text(), button);
        for (auto *group : root->findChildren<QGroupBox *>()) add(group->title(), group);
    }
    // Advanced keys have no individual form control, but remain searchable and editable on their own page.
    QVariantMap keys = m_settingDefaults;
    for (auto it = m_storedSettings.cbegin(); it != m_storedSettings.cend(); ++it) keys.insert(it.key(), it.value());
    for (auto it = keys.cbegin(); it != keys.cend(); ++it)
        if (SettingsTransferDialog::isSetting(it.key()))
            m_searchEntries.append({it.key(), QString(), QStringLiteral("Advanced"), it.key(), 24, m_advancedTable});
}

void OptionsDialog::searchSettings(const QString &query) {
    m_optionsMatches->clear();
    const QStringList words = query.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    m_searchContent->setCurrentIndex(words.isEmpty() ? 0 : 1);
    m_optionsMatches->setVisible(!words.isEmpty());
    m_optionsSearchNote->setVisible(!words.isEmpty());
    if (words.isEmpty()) return;
    auto matches = [&words](const QString &text) {
        for (const QString &word : words) if (!text.contains(word, Qt::CaseInsensitive)) return false;
        return true;
    };
    QList<int> found;
    for (int i = 0; i < m_searchEntries.size(); ++i)
        if (m_searchEntries[i].widget && matches(m_searchEntries[i].name)) found.append(i);
    const bool descriptions = found.isEmpty();
    if (descriptions)
        for (int i = 0; i < m_searchEntries.size(); ++i)
            if (m_searchEntries[i].widget && matches(m_searchEntries[i].description)) found.append(i);
    m_optionsSearchNote->setText(found.isEmpty() ? I18n::text("No matching settings") :
        descriptions ? I18n::text("Matches in descriptions") : I18n::text("Matches in setting names"));
    for (int index : found) {
        const auto &entry = m_searchEntries[index];
        auto *item = new QListWidgetItem(entry.name + QStringLiteral("  (") + entry.path + QLatin1Char(')'), m_optionsMatches);
        item->setData(Qt::UserRole, index);
        item->setToolTip(entry.description);
    }
    if (!found.isEmpty()) m_optionsMatches->setCurrentRow(0);
}

void OptionsDialog::activateSettingMatch() {
    const auto *item = m_optionsMatches->currentItem();
    if (!item) return;
    const auto entry = m_searchEntries.value(item->data(Qt::UserRole).toInt());
    if (!entry.widget) return;
    m_searchContent->setCurrentIndex(0);
    showPage(entry.page);
    if (!entry.key.isEmpty()) {
        m_modifiedOnly->setChecked(false);
        m_settingsFilter->setText(entry.key);
        refreshAdvanced();
        for (int row = 0; row < m_advancedTable->rowCount(); ++row)
            if (m_advancedTable->item(row, 0)->text() == entry.key) { m_advancedTable->setCurrentCell(row, 0); break; }
    }
    entry.widget->setFocus(Qt::ShortcutFocusReason);
}

bool OptionsDialog::eventFilter(QObject *watched, QEvent *event) {
    if ((watched == m_optionsSearch || watched == m_optionsMatches) && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) { activateSettingMatch(); return true; }
        if (key->key() == Qt::Key_Escape && !m_optionsSearch->text().isEmpty()) {
            m_optionsSearch->clear(); m_optionsSearch->setFocus(); return true;
        }
        if (watched == m_optionsSearch && key->key() == Qt::Key_Down && m_optionsMatches->count()) {
            m_searchContent->setCurrentIndex(1);
            m_optionsMatches->setFocus(); return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void OptionsDialog::addBools(QFormLayout *f, const char *page) {
    addBoolOptions(f, [page](const Options::BoolOption &b) { return QLatin1String(b.page) == QLatin1String(page); });
}

void OptionsDialog::addBoolKeys(QFormLayout *f, const QStringList &keys) {
    for (const QString &key : keys)
        addBoolOptions(f, [&key](const Options::BoolOption &b) { return QLatin1String(b.key) == key; });
}

void OptionsDialog::addBoolOptions(QFormLayout *f, const std::function<bool(const Options::BoolOption &)> &wanted) {
    for (const Options::BoolOption &b : Options::boolOptions()) {
        if (!wanted(b)) continue;
        auto *box = new QCheckBox(I18n::text(b.label));
        if (b.tip[0]) box->setToolTip(I18n::text(b.tip));
        Tooltips::option(box, QString::fromLatin1(b.key));
        m_bools.insert(QString::fromLatin1(b.key), box);
        f->addRow(box);
    }
}

QWidget *OptionsDialog::generalPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    // E0's General page in its order. What Everywhere has no counterpart for stays, disabled, with the reason.
    auto unavailable = [](QWidget *control, const QString &key, int id, const QString &why) {
        control->setEnabled(false);
        Tooltips::set(control, why, QStringLiteral("options/") + key, id);
    };
    m_language = new QComboBox;
    const auto languages = I18n::languages(I18n::catalogs());
    const QString userDefault = I18n::text("User Default");
    const QString systemLanguage = I18n::defaultLanguage(languages);
    m_language->addItem(userDefault, QStringLiteral("default"));
    for (const auto &language : languages) {
        const QString label = language.code == systemLanguage
            ? language.label + QStringLiteral(" (%1)").arg(userDefault) : language.label;
        m_language->addItem(label, language.code);
    }
    m_language->setObjectName(QStringLiteral("generalLanguage"));
    Tooltips::set(m_language, I18n::text("Choose the display language or use the system default."),
                  QStringLiteral("options/generalLanguage"), 1064);
    auto *languageLabel = new QLabel(I18n::text("&Language:"));
    languageLabel->setBuddy(m_language);
    f->addRow(languageLabel, m_language);
    auto *download = new QPushButton(I18n::text("&Download..."));
    download->setObjectName(QStringLiteral("generalDownload"));
    Tooltips::set(download, I18n::text("Opens the download page for the language pack"),
                  QStringLiteral("options/generalDownload"), 1052);
    QObject::connect(download, &QPushButton::clicked, w, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/outmanos/everywhere/releases")));
    });
    // The translations were drafted with AI: the texts not yet read by a fluent speaker are listed, each with a link to an
    // issue that is already filled in (docs/translations).
    auto *improve = new QPushButton(I18n::text("&Improve Translation..."));
    improve->setObjectName(QStringLiteral("generalImproveTranslation"));
    Tooltips::set(improve, I18n::text("Lists the text of this language that was drafted with AI, so you can suggest better wording."),
                  QStringLiteral("options/generalImproveTranslation"), 0);
    QObject::connect(improve, &QPushButton::clicked, w, [this, w] {
        QString code = m_language->currentData().toString();
        if (code == QLatin1String("default")) code = I18n::defaultLanguage(I18n::languages(I18n::catalogs()));
        const auto drafted = I18n::draftedTexts(code);
        QDialog dialog(w);
        dialog.setObjectName(QStringLiteral("improveTranslation"));
        dialog.setWindowTitle(I18n::text("Improve Translation"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *intro = new QLabel(I18n::text("This text was drafted with AI and has not been read by a fluent speaker yet. Choose one and suggest better wording: an issue opens with it filled in."));
        intro->setWordWrap(true);
        layout->addWidget(intro);
        auto *filter = new QLineEdit;
        filter->setPlaceholderText(I18n::text("Search"));
        layout->addWidget(filter);
        auto *table = new QTableWidget(static_cast<int>(drafted.size()), 2);
        table->setTabKeyNavigation(false);  // Tab goes on to the next control
        table->setObjectName(QStringLiteral("draftedTexts"));
        table->setHorizontalHeaderLabels({I18n::text("English"), I18n::text("Translation")});
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        for (int row = 0; row < drafted.size(); ++row) {
            table->setItem(row, 0, new QTableWidgetItem(drafted[row].first));
            table->setItem(row, 1, new QTableWidgetItem(drafted[row].second));
        }
        layout->addWidget(table, 1);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        auto *suggest = buttons->addButton(I18n::text("&Suggest Better Wording..."), QDialogButtonBox::ActionRole);
        suggest->setObjectName(QStringLiteral("suggestWording"));
        suggest->setEnabled(false);
        layout->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(filter, &QLineEdit::textChanged, &dialog, [table](const QString &text) {
            for (int row = 0; row < table->rowCount(); ++row)
                table->setRowHidden(row, !text.isEmpty() && !table->item(row, 0)->text().contains(text, Qt::CaseInsensitive) &&
                                             !table->item(row, 1)->text().contains(text, Qt::CaseInsensitive));
        });
        QObject::connect(table, &QTableWidget::itemSelectionChanged, &dialog, [table, suggest] { suggest->setEnabled(!table->selectedItems().isEmpty()); });
        QObject::connect(suggest, &QPushButton::clicked, &dialog, [table, code] {
            const int row = table->currentRow();
            if (row < 0) return;
            QUrl url(QStringLiteral("https://github.com/outmanos/everywhere/issues/new"));
            QUrlQuery query;
            const QString english = table->item(row, 0)->text();
            query.addQueryItem(QStringLiteral("template"), QStringLiteral("translation.yml"));
            query.addQueryItem(QStringLiteral("title"), QStringLiteral("[Translation] %1: %2").arg(code, english.left(60)));
            query.addQueryItem(QStringLiteral("language"), code);
            query.addQueryItem(QStringLiteral("english"), english);
            query.addQueryItem(QStringLiteral("current"), table->item(row, 1)->text());
            url.setQuery(query);
            QDesktopServices::openUrl(url);
        });
        dialog.resize(760, 480);
        dialog.exec();
    });
    auto *languageButtons = new QHBoxLayout;
    languageButtons->addWidget(download);
    languageButtons->addWidget(improve);
    languageButtons->addStretch();
    f->addRow(languageButtons);
    auto *languageHint = new QLabel;
    languageHint->setObjectName(QStringLiteral("generalLanguageHint"));
    languageHint->setWordWrap(true);
    f->addRow(languageHint);
    auto updateLanguageHint = [languageHint, improve](QString code) {
        if (code.isEmpty() || code == QLatin1String("default")) code = I18n::defaultLanguage(I18n::languages(I18n::catalogs()));
        const bool shipped = code.startsWith(QLatin1String("en_")) || I18n::catalogs().contains(code);
        const qsizetype drafted = shipped ? I18n::draftedTexts(code).size() : 0;
        improve->setEnabled(drafted > 0);
        languageHint->setText(!shipped ? I18n::text("The language resources for this language are not installed. Use Download to get them from the releases page.")
                              : drafted > 0 ? I18n::text("This translation was drafted with AI. Improve Translation lists the %1 texts a fluent speaker has not read yet.").arg(drafted)
                                            : QString());
    };
    QObject::connect(m_language, &QComboBox::currentIndexChanged, w, [this, updateLanguageHint](int index) {
        updateLanguageHint(m_language->itemData(index).toString());
    });
    updateLanguageHint(m_language->currentData().toString());
    auto disabledBox = [&](const QString &caption, const QString &name, int id, const QString &why) {
        auto *box = new QCheckBox(caption);
        box->setObjectName(name);
        unavailable(box, name, id, why);
        f->addRow(box);
        return box;
    };
    if (WindowsStandalone::enabled) {
        // Where the settings are is a fact of this copy of the program (portable-settings beside it), not a setting.
        m_storeData = new QCheckBox(I18n::text("Store settings and data in %APPDATA%\\Everywhere"));
        m_storeData->setObjectName(QStringLiteral("generalStoreData"));
        m_storeDataWas = !WindowsStandalone::portableSettings(WindowsStandalone::programFolder());
        m_storeData->setChecked(m_storeDataWas);
        Tooltips::set(m_storeData, I18n::text("Off: the settings are kept beside the program, for a copy carried on a USB drive. Takes effect the next time Everywhere starts."),
                      QStringLiteral("options/generalStoreData"), 1053);
        f->addRow(m_storeData);
    } else {
        disabledBox(I18n::text("Store settings and data in the user data folder"), QStringLiteral("generalStoreData"), 1053,
                    I18n::text("Settings and data use the platform user directories. Portable storage is not configurable here."));
    }
    if (WindowsStandalone::enabled) {
        addBoolKeys(f, {QStringLiteral("checkUpdates")});
        if (QCheckBox *box = m_bools.value(QStringLiteral("checkUpdates"))) {
            box->setObjectName(QStringLiteral("generalUpdates"));
            Tooltips::set(box, I18n::text("Looks for a newer release of Everywhere when it starts, and says so in the status bar."), QStringLiteral("options/generalUpdates"), 1060);
        }
    } else disabledBox(I18n::text("Check for &updates on startup"), QStringLiteral("generalUpdates"), 1060, I18n::text("Everywhere has no update check: the package manager or install script updates it."));
    addBoolKeys(f, {"startOnLogin"});
    if (WindowsStandalone::enabled) {
        // On Windows the choice writes a sign-in entry, not a Linux launcher.
        if (QCheckBox *login = m_bools.value(QStringLiteral("startOnLogin")))
            Tooltips::set(login, I18n::text("Starts Everywhere when you sign in to Windows. Turn on the tray icon and Run in background to start it without a window."),
                          QStringLiteral("options/startOnLogin"), 1059);
        addBoolKeys(f, {"everythingIpc"});
    }
    if (WindowsStandalone::enabled) {
        auto *modeRow = new QWidget;
        auto *modeLayout = new QVBoxLayout(modeRow);
        modeLayout->setContentsMargins(0, 0, 0, 0);
        m_modeService = new QCheckBox(I18n::text("Everywhere Ser&vice"));
        m_modeHelper = new QCheckBox(I18n::text("Run inde&xing process as administrator"));
        m_modeAdmin = new QCheckBox(I18n::text("Ru&n as administrator"));
        m_modeService->setObjectName(QStringLiteral("generalService"));
        m_modeHelper->setObjectName(QStringLiteral("generalAdminIndexing"));
        m_modeAdmin->setObjectName(QStringLiteral("generalRunAdmin"));
        m_modeService->setTristate(true);
        for (QCheckBox *box : {m_modeService, m_modeHelper, m_modeAdmin}) {
            modeLayout->addWidget(box);
            connect(box, &QCheckBox::clicked, this, [this, box] { indexModeToggled(box); });
        }
        Tooltips::set(m_modeService, I18n::text("Install or uninstall the Everywhere service.\nThe Everywhere service or admin indexing process is required to index NTFS volumes with a standard user account.\nRunning the admin indexing process is not required when installing the Everywhere Service.\nRunning as administrator is not required when installing the Everywhere Service.\nEnabling the service will allow ALL local user accounts to index all filenames on NTFS volumes.\nUnchecked = not installed.\nTick-checked = installed and running.\nIndeterminate = installed and not running."),
                      QStringLiteral("options/generalService"), 1055);
        Tooltips::set(m_modeHelper, I18n::text("Starts an elevated indexing process when Everywhere starts; the window stays under your account."),
                      QStringLiteral("options/generalAdminIndexing"), 1598);
        Tooltips::set(m_modeAdmin, I18n::text("Runs the search window and the indexer elevated."),
                      QStringLiteral("options/generalRunAdmin"), 1054);
        refreshIndexingModeState();
        f->addRow(modeRow);
        updateIndexModeShield();
    } else {
        disabledBox(I18n::text("Everywhere Ser&vice"), QStringLiteral("generalService"), 1055, I18n::text("The indexing service is installed by the install script and managed by systemd. Indexes > Restart Service restarts it."));
        disabledBox(I18n::text("Run inde&xing process as administrator"), QStringLiteral("generalAdminIndexing"), 1598, I18n::text("Indexing runs through the installed service. A separate administrator indexing process is not available."));
        disabledBox(I18n::text("Ru&n as administrator"), QStringLiteral("generalRunAdmin"), 1054, I18n::text("The search window runs as your user. Elevated indexing is handled by the service."));
    }
    // Windows: the folder menu item, the es: protocol and the .efu association are registered for this user.
    auto registered = [&](const char *key, const QString &name, int id) {
        addBoolKeys(f, {QString::fromLatin1(key)});
        if (QCheckBox *box = m_bools.value(QString::fromLatin1(key))) {
            box->setObjectName(name);
            for (const Options::BoolOption &b : Options::boolOptions())
                if (qstrcmp(b.key, key) == 0) Tooltips::set(box, I18n::text(b.tip), QStringLiteral("options/") + name, id);
        }
    };
#ifndef Q_OS_WIN
    const bool registers = true;  // the freedesktop way, for this user (ShellIntegration)
#else
    const bool registers = WindowsStandalone::enabled;
#endif
    if (registers) registered("folderContextMenu", QStringLiteral("generalContextMenu"), 1061);
    else disabledBox(I18n::text("Show Search Everywhere folder context &menu item"), QStringLiteral("generalContextMenu"), 1061, I18n::text("KDE folder and Trash integration is installed separately. This checkbox does not configure file manager integrations yet."));
    addBoolKeys(f, {"startMenuShortcut", "desktopShortcut"});
    disabledBox(I18n::text("&Quick Launch shortcut"), QStringLiteral("generalQuickLaunch"), 1057, I18n::text("The Windows Quick Launch toolbar has no counterpart in this build."));
    if (registers) {
        registered("urlProtocol", QStringLiteral("generalUrl"), 1062);
        registered("efuAssociation", QStringLiteral("generalEfu"), 1063);
#ifndef Q_OS_WIN
        addBoolKeys(f, {"desktopSearch"});
#endif
    } else {
        disabledBox(I18n::text("es: URL &protocol"), QStringLiteral("generalUrl"), 1062, I18n::text("es: URLs are a Windows feature."));
        disabledBox(I18n::text("EFU &file association"), QStringLiteral("generalEfu"), 1063, I18n::text("On Linux, the file manager decides which program opens a file type."));
    }
    m_restoreTabs = new QCheckBox(I18n::text("Open the tabs that were open last time"));
    m_alwaysShowTabs = new QCheckBox(I18n::text("Show the tab bar even with one tab"));
    f->addRow(m_restoreTabs);
    f->addRow(m_alwaysShowTabs);
    addBoolKeys(f, {"escapeCloses", "omitResultsOnStart"});
    return w;
}

QWidget *OptionsDialog::interfacePage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    m_filterBox = new QComboBox;
    m_filterBox->addItems({I18n::text("Right of the search box"), I18n::text("Left of the search box")});
    m_grid = new QCheckBox(I18n::text("Show grid lines"));
    m_statusBar = new QCheckBox(I18n::text("Show the status bar"));
    m_filterBar = new QCheckBox(I18n::text("Show the filter bar"));
    m_rowHeight = new QSpinBox;
    m_rowHeight->setRange(14, 64);
    m_rowHeight->setSuffix(QStringLiteral(" px"));
    m_fontOffset = new QSpinBox;
    m_fontOffset->setRange(-4, 12);
    m_fontOffset->setPrefix(QStringLiteral("+"));
    m_fontOffset->setSuffix(QStringLiteral(" pt"));
    f->addRow(I18n::text("Filter list"), m_filterBox);
    m_titleFormat = new QLineEdit;
    m_titleFormat->setToolTip(I18n::text("$s search, $t Everywhere, $v version, $i instance name, $o results, $y results size, $x selected, $z selected size, $x?{text} when not empty, $$ a dollar"));
    f->addRow(I18n::text("Window title"), m_titleFormat);
    addBoolOptions(f, [](const Options::BoolOption &b) {
        return qstrcmp(b.page, "appearance") == 0 && qstrcmp(b.key, "menuBarInTitleBar") != 0 && qstrcmp(b.key, "titleBarShowsTitle") != 0;
    });
    addBoolKeys(f, {"menuBarInTitleBar", "titleBarShowsTitle"});
    auto *title = m_bools.value(QStringLiteral("titleBarShowsTitle"));
    f->removeWidget(title);
    auto *nested = new QWidget;
    auto *nestedLayout = new QHBoxLayout(nested);
    nestedLayout->setContentsMargins(24, 0, 0, 0);
    nestedLayout->addWidget(title);
    f->addRow(nested);
    auto *integrated = m_bools.value(QStringLiteral("menuBarInTitleBar"));
    connect(integrated, &QCheckBox::toggled, title, &QWidget::setEnabled);
    title->setEnabled(integrated->isChecked());
    const auto splitHelp = I18n::text("Set how many panes can fit side by side or stacked. Drag a tab to a pane edge to split it. Set both values to 1 to turn splitting off.");
    m_splitColumns = new QSpinBox;
    m_splitColumns->setRange(1, 3);
    m_splitColumns->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_splitColumns->setToolTip(splitHelp);
    f->addRow(I18n::text("Split view columns"), m_splitColumns);
    m_splitRows = new QSpinBox;
    m_splitRows->setRange(1, 2);
    m_splitRows->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_splitRows->setToolTip(splitHelp);
    f->addRow(I18n::text("Split view rows"), m_splitRows);
    m_statusFormat = new QLineEdit;
    m_statusFormat->setToolTip(I18n::text("Status bar with nothing selected: $o result count, $y total size (when every result has been loaded)"));
    f->addRow(I18n::text("Status bar, no selection"), m_statusFormat);
    m_statusSelectionFormat = new QLineEdit;
    m_statusSelectionFormat->setToolTip(I18n::text("Status bar with several items selected: $o $y $x selected count, $z selected size"));
    f->addRow(I18n::text("Status bar, several selected"), m_statusSelectionFormat);
    m_statusItemFormat = new QLineEdit;
    m_statusItemFormat->setToolTip(I18n::text("Status bar with one item selected: $f full path, $n name, $p folder, $s size, $e extension, $t type, $m modified, $c created, $a accessed, $b attributes, $d recently changed, $r run count, $u date run, $l file list, $o, $y"));
    f->addRow(I18n::text("Status bar, one selected"), m_statusItemFormat);
    m_externalManager = new QLineEdit;
    m_externalManager->setPlaceholderText(I18n::text("the desktop's file manager"));
    m_externalManager->setToolTip(I18n::text("A command that shows a folder; $path is the folder, for example: dolphin --select $path"));
    f->addRow(I18n::text("File manager"), m_externalManager);
    m_fontFamily = new QFontComboBox;
    f->addRow(I18n::text("Font"), m_fontFamily);
    connect(m_fontFamily, &QFontComboBox::currentFontChanged, this, [this] { m_fontFamily->setProperty("set", true); });
    f->addRow(m_grid);
    f->addRow(m_statusBar);
    f->addRow(m_filterBar);
    f->addRow(I18n::text("Row height"), m_rowHeight);
    f->addRow(I18n::text("Larger text"), m_fontOffset);
    return w;
}

QWidget *OptionsDialog::searchPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    m_delay = new QSpinBox;
    m_delay->setRange(0, 2000);
    m_delay->setSuffix(QStringLiteral(" milliseconds"));
    m_delay->setToolTip(I18n::text("How long typing must pause before a search starts"));
    m_precedence = new QComboBox;
    m_precedence->addItems({I18n::text("OR > AND"), I18n::text("AND > OR")});
    m_precedence->setToolTip(I18n::text("OR > AND: A B | C D is A (B | C) D. AND > OR: A B | C D is (A B) | (C D)."));
    m_refresh = new QSpinBox;
    m_refresh->setRange(1, 60);
    m_refresh->setSuffix(QStringLiteral(" s"));
    m_refresh->setToolTip(I18n::text("How often the list asks the service whether files changed"));
    addBools(f, "search0");
    f->addRow(I18n::text("Search &delay:"), m_delay);
    addBools(f, "search");
    f->addRow(I18n::text("&Operator precedence:"), m_precedence);
    f->addRow(I18n::text("Look for changes every"), m_refresh);
    const QString ceiling = QStringLiteral("The service lowers a value above its own limit.");
    m_readBudget = new QSpinBox;
    m_readBudget->setRange(1, 16384);
    m_readBudget->setSuffix(QStringLiteral(" MB"));
    m_readBudget->setToolTip(I18n::text("Most that one search reads from files (content:, hashes, duplicates by hash). ") + ceiling);
    m_readSeconds = new QSpinBox;
    m_readSeconds->setRange(1, 120);
    m_readSeconds->setSuffix(QStringLiteral(" s"));
    m_readSeconds->setToolTip(I18n::text("Longest that one search may spend reading files. ") + ceiling);
    m_readFile = new QSpinBox;
    m_readFile->setRange(1, 1024);
    m_readFile->setSuffix(QStringLiteral(" MB"));
    m_readFile->setToolTip(I18n::text("How much of the start of each file content: looks at. ") + ceiling);
    m_readPattern = new QSpinBox;
    m_readPattern->setRange(1, 256);
    m_readPattern->setSuffix(QStringLiteral(" MB"));
    m_readPattern->setToolTip(I18n::text("The same for regular expressions and whole words, which hold it in memory. ") + ceiling);
    f->addRow(I18n::text("A search reads at most"), m_readBudget);
    f->addRow(I18n::text("and for at most"), m_readSeconds);
    f->addRow(I18n::text("content: reads the first"), m_readFile);
    f->addRow(I18n::text("Patterns read the first"), m_readPattern);
    return w;
}

QWidget *OptionsDialog::resultsPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    addBools(f, "results");
    if (WindowsStandalone::enabled) addBoolKeys(f, {"backslashPaths"});
    m_singleClick = new QComboBox;
    m_singleClick->addItems({I18n::text("Use system settings"), I18n::text("Single click"), I18n::text("Double click")});
    m_underlineTitles = new QComboBox;
    m_underlineTitles->addItems({I18n::text("Use system settings"), I18n::text("Always"), I18n::text("Never"), I18n::text("Hover")});
    m_underlineTitles->setToolTip(I18n::text("Applies in single-click mode. System settings follows the Qt desktop style and underlines on hover."));
    f->addRow(I18n::text("Single click &open:"), m_singleClick);
    f->addRow(I18n::text("&Underline icon titles:"), m_underlineTitles);
    auto underlineEnabled = [this] {
        const int mode = m_singleClick->currentIndex();
        m_underlineTitles->setEnabled(mode == 1 || (mode == 0 && QApplication::style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick)));
    };
    connect(m_singleClick, &QComboBox::currentIndexChanged, this, underlineEnabled);
    underlineEnabled();
    m_dragAction = new QComboBox;
    m_dragAction->addItems({I18n::text("Move"), I18n::text("Copy"), I18n::text("System default")});
    m_dragAction->setToolTip(I18n::text("What dropping files on a folder does when no key is held. Shift always moves and Ctrl always copies. System default does what the desktop's file manager does without asking: move on the same drive, copy to another."));
    f->addRow(I18n::text("Dragging files"), m_dragAction);
    m_dateFormat = new QComboBox;
    m_dateFormat->addItems(Options::dateFormatNames());
    m_thousands = new QCheckBox(I18n::text("Group digits of large numbers"));
    m_customDate = new QLineEdit;
    m_customDate->setPlaceholderText(I18n::text("e.g. dd MMM yyyy HH:mm"));
    m_customDate->setToolTip(I18n::text("Overrides the list: d dd ddd dddd M MM MMM MMMM y yy yyyy gg h hh H HH m mm s ss t tt (AM/PM) SSS SSSSSSS 'text'"));
    f->addRow(I18n::text("Dates"), m_dateFormat);
    f->addRow(I18n::text("Date format"), m_customDate);
    f->addRow(m_thousands);
    return w;
}

QWidget *OptionsDialog::previewPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    m_showPreview = new QCheckBox(I18n::text("Show the preview pane"));
    m_previewPosition = new QComboBox;
    m_previewPosition->addItems({I18n::text("Right of the list"), I18n::text("Below the list")});
    m_previewKb = new QSpinBox;
    m_previewKb->setRange(1, 1024);
    m_previewKb->setSuffix(QStringLiteral(" KB"));
    m_previewKb->setToolTip(I18n::text("How much of the start of a text file is shown"));
    f->addRow(m_showPreview);
    f->addRow(I18n::text("Position"), m_previewPosition);
    f->addRow(I18n::text("Text shown up to"), m_previewKb);
    return w;
}

namespace {
// A swatch shows the color it holds, or the default one.
void paintSwatch(QPushButton *b, const QString &color, const QColor &fallback = QColor()) {
    const QColor shown = color.isEmpty() ? fallback : QColor(color);
    b->setText(QString());
    b->setProperty("color", color);
    b->setStyleSheet(shown.isValid() ? QStringLiteral("QPushButton { background-color: %1; border: 1px solid palette(mid); min-height: 18px; }").arg(shown.name()) : QString());
}
}  // namespace

// Fonts and Colors, as E0 has it: the theme, the item (a part of the window), its font, the accent color, the item
// states and what is set for the state chosen, with a sample. The theme is the one of Options::colorScheme.
QWidget *OptionsDialog::lookPage() {
    auto *w = new QWidget;
    auto *box = new QVBoxLayout(w);
    auto *form = new QFormLayout;
    m_lookTheme = new QComboBox;
    m_lookTheme->setObjectName(QStringLiteral("lookTheme"));
    m_lookTheme->addItems({I18n::text("User Default"), I18n::text("Standard (User Default)"), I18n::text("Dark")});
    form->addRow(I18n::text("&Theme:"), m_lookTheme);
    m_lookPart = new QComboBox;
    m_lookPart->setObjectName(QStringLiteral("lookPart"));
    for (const Look::Part &p : Look::parts()) m_lookPart->addItem(QString::fromUtf8(p.title), QString::fromLatin1(p.id));
    form->addRow(I18n::text("Ite&m:"), m_lookPart);
    m_lookFamily = new QComboBox;
    m_lookFamily->addItem(I18n::text("(Default)"), QString());
    for (const QString &family : QFontDatabase::families()) m_lookFamily->addItem(family, family);
    m_lookSize = new QComboBox;
    m_lookSize->addItem(I18n::text("(Default)"), 0);
    for (int pt = 6; pt <= 24; ++pt) m_lookSize->addItem(QString::number(pt), pt);
    auto *fontRow = new QHBoxLayout;
    auto *fontLabel = new QLabel(I18n::text("&Font:"));
    fontLabel->setBuddy(m_lookFamily);
    auto *sizeLabel = new QLabel(I18n::text("&Size:"));
    sizeLabel->setBuddy(m_lookSize);
    fontRow->addWidget(m_lookFamily, 1);
    fontRow->addWidget(sizeLabel);
    fontRow->addWidget(m_lookSize);
    form->addRow(fontLabel, fontRow);
    // Accent: None, the desktop's own (Default) or a color.
    auto radios = [](const QStringList &names) {
        QList<QRadioButton *> out;
        for (const QString &n : names) out << new QRadioButton(n);
        return out;
    };
    m_lookAccentModes = radios({I18n::text("None"), I18n::text("Default"), I18n::text("Custom")});
    m_lookAccent = new QPushButton;
    m_lookAccent->setFixedWidth(110);
    auto *accentRow = new QHBoxLayout;
    auto *accentGroup = new QButtonGroup(this);
    for (QRadioButton *r : std::as_const(m_lookAccentModes)) {
        accentGroup->addButton(r);
        accentRow->addWidget(r);
    }
    accentRow->addWidget(m_lookAccent);
    accentRow->addStretch(1);
    auto *accentLabel = new QLabel(I18n::text("Acce&nt color:"));
    accentLabel->setBuddy(m_lookAccentModes[0]);
    setSpokenName(m_lookAccent, QStringLiteral("Acce&nt color:"));
    form->addRow(accentLabel, accentRow);
    box->addLayout(form);
    auto *statesLabel = new QLabel(I18n::text("&Item states:"));
    m_lookStates = new QListWidget;
    m_lookStates->setMaximumHeight(110);
    statesLabel->setBuddy(m_lookStates);
    setSpokenName(m_lookStates, QStringLiteral("&Item states:"));
    box->addWidget(statesLabel);
    box->addWidget(m_lookStates);
    m_lookGroup = new QGroupBox;
    auto *group = new QGridLayout(m_lookGroup);
    auto row = [&](int at, const QString &text, QWidget *first, QRadioButton **defaultRadio, QRadioButton **customRadio, QWidget *last) {
        auto *label = new QLabel(text);
        *defaultRadio = new QRadioButton(I18n::text("Default"));
        *customRadio = new QRadioButton(I18n::text("Custom"));
        label->setBuddy(*defaultRadio);
        // Each pair is its own choice, not part of one for the whole box.
        auto *pair = new QButtonGroup(m_lookGroup);
        pair->addButton(*defaultRadio);
        pair->addButton(*customRadio);
        group->addWidget(label, at, 0);
        group->addWidget(*defaultRadio, at, 1);
        group->addWidget(*customRadio, at, 2);
        if (last) group->addWidget(last, at, 3);
        Q_UNUSED(first);
    };
    m_lookFg = new QPushButton;
    m_lookBg = new QPushButton;
    for (QPushButton *b : {m_lookFg, m_lookBg}) b->setFixedWidth(110);
    setSpokenName(m_lookFg, QStringLiteral("Foreground &color:"));
    setSpokenName(m_lookBg, QStringLiteral("&Background color:"));
    m_lookBoldBox = new QCheckBox(I18n::text("Bold"));
    row(0, I18n::text("Foreground &color:"), nullptr, &m_lookFgDefault, &m_lookFgCustom, m_lookFg);
    row(1, I18n::text("&Background color:"), nullptr, &m_lookBgDefault, &m_lookBgCustom, m_lookBg);
    row(2, QStringLiteral("Font st&yle:"), nullptr, &m_lookStyleDefault, &m_lookStyleCustom, m_lookBoldBox);
    auto *sampleLabel = new QLabel(I18n::text("Sample:"));
    m_lookSample = new QLabel(I18n::text("AaBbYyZz"));
    m_lookSample->setFrameShape(QFrame::Panel);
    m_lookSample->setAlignment(Qt::AlignCenter);
    m_lookSample->setMinimumHeight(40);
    m_lookSample->setAutoFillBackground(true);
    group->addWidget(sampleLabel, 3, 0);
    group->addWidget(m_lookSample, 3, 1, 1, 3);
    group->setColumnStretch(3, 1);
    box->addWidget(m_lookGroup);
    // Text colors for single columns and for results by their name; each has a color for the dark theme of its own.
    auto *lists = new QHBoxLayout;
    auto edit = [&](const QString &text, const char *name, ResultColors::Editor::Kind kind, QString OptionsDialog::*json) {
        auto *button = new QPushButton(text);
        button->setObjectName(QString::fromLatin1(name));
        connect(button, &QPushButton::clicked, this, [this, kind, json] {
            ResultColors::Editor editor(kind, this->*json, this);
            if (editor.exec() != QDialog::Accepted) return;
            this->*json = editor.json();
            updateDirty();
        });
        lists->addWidget(button);
    };
    edit(I18n::text("Column Co&lors..."), "lookColumns", ResultColors::Editor::Columns, &OptionsDialog::m_columnColors);
    edit(I18n::text("Colo&r Filters..."), "lookFilters", ResultColors::Editor::Filters, &OptionsDialog::m_colorFilters);
    lists->addStretch(1);
    box->addLayout(lists);
    box->addStretch(1);

    connect(m_lookTheme, &QComboBox::currentIndexChanged, this, [this] { lookShow(); updateDirty(); });
    connect(m_lookPart, &QComboBox::currentIndexChanged, this, [this] { lookSelectionChanged(); });
    connect(m_lookStates, &QListWidget::currentRowChanged, this, [this] { lookShow(); });
    connect(m_lookFamily, &QComboBox::currentIndexChanged, this, [this] { lookStore(); });
    connect(m_lookSize, &QComboBox::currentIndexChanged, this, [this] { lookStore(); });
    connect(m_lookBoldBox, &QCheckBox::toggled, this, [this] { lookStore(); });
    // Default puts the setting back; Custom (or the swatch) asks for the color. A cancelled ask goes back to Default.
    auto choose = [this](QPushButton *swatch, QRadioButton *defaultRadio, QRadioButton *customRadio) {
        const QColor c = QColorDialog::getColor(QColor(swatch->property("color").toString()), this, I18n::text("Choose a color"));
        if (!c.isValid()) {
            if (swatch->property("color").toString().isEmpty()) defaultRadio->setChecked(true);
            return;
        }
        customRadio->setChecked(true);
        paintSwatch(swatch, Look::colorText(c));
        lookStore();
    };
    auto wire = [this, choose](QPushButton *swatch, QRadioButton *defaultRadio, QRadioButton *customRadio) {
        connect(defaultRadio, &QRadioButton::clicked, this, [this, swatch] {
            if (m_lookLoading) return;
            swatch->setProperty("color", QString());
            lookStore();
            lookShow();
        });
        connect(customRadio, &QRadioButton::clicked, this, [swatch, choose, defaultRadio, customRadio] { choose(swatch, defaultRadio, customRadio); });
        connect(swatch, &QPushButton::clicked, this, [swatch, choose, defaultRadio, customRadio] { choose(swatch, defaultRadio, customRadio); });
    };
    wire(m_lookFg, m_lookFgDefault, m_lookFgCustom);
    wire(m_lookBg, m_lookBgDefault, m_lookBgCustom);
    wire(m_lookAccent, m_lookAccentModes[1], m_lookAccentModes[2]);
    connect(m_lookAccentModes[0], &QRadioButton::clicked, this, [this] {
        if (m_lookLoading) return;
        m_lookAccent->setProperty("color", QString());
        lookStore();
        lookShow();
    });
    connect(m_lookAccentModes[1], &QRadioButton::clicked, this, [this] {
        if (m_lookLoading) return;
        m_lookAccent->setProperty("color", QStringLiteral("default"));
        lookStore();
        lookShow();
    });
    connect(m_lookStyleDefault, &QRadioButton::clicked, this, [this] { m_lookBoldBox->setChecked(false); lookStore(); lookShow(); });
    connect(m_lookStyleCustom, &QRadioButton::clicked, this, [this] { lookStore(); lookShow(); });
    lookSelectionChanged();
    return w;
}

// The theme whose colors the page shows: the one chosen, or the desktop's when it is User Default.
QString OptionsDialog::lookThemeKey() const {
    switch (m_lookTheme->currentIndex()) {
    case 2: return QStringLiteral("dark");
    case 1: return QStringLiteral("light");
    default: break;
    }
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark) return QStringLiteral("dark");
    if (scheme == Qt::ColorScheme::Light) return QStringLiteral("light");
    return QApplication::palette().color(QPalette::Window).lightness() < 128 ? QStringLiteral("dark") : QStringLiteral("light");
}

// The part changed: its states are listed, and the first is shown.
void OptionsDialog::lookSelectionChanged() {
    m_lookLoading = true;
    m_lookStates->clear();
    for (const Look::Part &p : Look::parts())
        if (m_lookPart->currentData().toString() == QLatin1String(p.id))
            for (const Look::State &s : p.states) {
                auto *item = new QListWidgetItem(QString::fromUtf8(s.title));
                item->setData(Qt::UserRole, QString::fromLatin1(s.id));
                m_lookStates->addItem(item);
            }
    if (m_lookStates->count()) m_lookStates->setCurrentRow(0);
    m_lookLoading = false;
    lookShow();
}

// Shows what is chosen for the theme, part and state that are selected.
void OptionsDialog::lookShow() {
    if (m_lookLoading) return;
    m_lookLoading = true;
    const QString theme = lookThemeKey(), part = m_lookPart->currentData().toString();
    const QString state = m_lookStates->currentItem() ? m_lookStates->currentItem()->data(Qt::UserRole).toString() : QStringLiteral("normal");
    auto text = [&](const QString &p, const QString &s, const QString &prop) { return m_look.value(Look::key(theme, p, s, prop)); };
    m_lookGroup->setTitle(QStringLiteral("Settings for %1 item state").arg(m_lookStates->currentItem() ? m_lookStates->currentItem()->text() : QStringLiteral("Normal")));
    const QString face = text(part, QStringLiteral("font"), QStringLiteral("face"));
    const int at = m_lookFamily->findData(face.section(QLatin1Char('|'), 0, 0));
    m_lookFamily->setCurrentIndex(at < 0 ? 0 : at);
    const int points = face.section(QLatin1Char('|'), 1, 1).toInt();
    if (points > 0 && m_lookSize->findData(points) < 0) m_lookSize->addItem(QString::number(points), points);
    m_lookSize->setCurrentIndex(qMax(0, m_lookSize->findData(points)));
    const QString accent = text(QStringLiteral("all"), QStringLiteral("accent"), QStringLiteral("bg"));
    m_lookAccent->setProperty("color", accent);
    m_lookAccentModes[accent.isEmpty() ? 0 : (accent == QLatin1String("default") ? 1 : 2)]->setChecked(true);
    paintSwatch(m_lookAccent, accent == QLatin1String("default") ? QString() : accent, QApplication::palette().color(QPalette::Highlight));
    m_lookAccent->setEnabled(m_lookAccentModes[2]->isChecked());
    const QString fg = text(part, state, QStringLiteral("fg")), bg = text(part, state, QStringLiteral("bg"));
    (fg.isEmpty() ? m_lookFgDefault : m_lookFgCustom)->setChecked(true);
    (bg.isEmpty() ? m_lookBgDefault : m_lookBgCustom)->setChecked(true);
    paintSwatch(m_lookFg, fg, QApplication::palette().color(QPalette::Text));
    paintSwatch(m_lookBg, bg, QApplication::palette().color(QPalette::Base));
    m_lookFg->setProperty("color", fg);
    m_lookBg->setProperty("color", bg);
    m_lookFg->setEnabled(!fg.isEmpty());
    m_lookBg->setEnabled(!bg.isEmpty());
    const QString b = text(part, state, QStringLiteral("bold"));
    (b.isEmpty() ? m_lookStyleDefault : m_lookStyleCustom)->setChecked(true);
    m_lookBoldBox->setChecked(b == QLatin1String("1"));
    m_lookBoldBox->setEnabled(!b.isEmpty());
    // Bold is applied to the whole item, or to the selected, mouseover and search term states.
    static const QStringList boldStates = {QStringLiteral("normal"), QStringLiteral("selected"), QStringLiteral("mouseover"), QStringLiteral("terms")};
    m_lookStyleDefault->setEnabled(boldStates.contains(state));
    m_lookStyleCustom->setEnabled(boldStates.contains(state));
    m_lookBoldBox->setEnabled(m_lookBoldBox->isEnabled() && boldStates.contains(state));
    // The sample: what these choices make of text.
    QFont font = m_lookSample->font();
    if (!m_lookFamily->currentData().toString().isEmpty()) font.setFamily(m_lookFamily->currentData().toString());
    if (m_lookSize->currentData().toInt() > 0) font.setPointSize(m_lookSize->currentData().toInt());
    font.setBold(b == QLatin1String("1"));
    m_lookSample->setFont(font);
    QPalette p = m_lookSample->palette();
    p.setColor(QPalette::WindowText, fg.isEmpty() ? QApplication::palette().color(QPalette::Text) : QColor(fg));
    p.setColor(QPalette::Window, bg.isEmpty() ? QApplication::palette().color(QPalette::Base) : QColor(bg));
    m_lookSample->setPalette(p);
    m_lookLoading = false;
}

// The controls into the map.
void OptionsDialog::lookStore() {
    if (m_lookLoading) return;
    const QString theme = lookThemeKey(), part = m_lookPart->currentData().toString();
    const QString state = m_lookStates->currentItem() ? m_lookStates->currentItem()->data(Qt::UserRole).toString() : QStringLiteral("normal");
    auto put = [&](const QString &k, const QString &v) {
        if (v.isEmpty()) m_look.remove(k);
        else m_look.insert(k, v);
    };
    const QString family = m_lookFamily->currentData().toString();
    const int points = m_lookSize->currentData().toInt();
    put(Look::key(theme, part, QStringLiteral("font"), QStringLiteral("face")), family.isEmpty() && points == 0 ? QString() : QStringLiteral("%1|%2").arg(family).arg(points));
    put(Look::key(theme, QStringLiteral("all"), QStringLiteral("accent"), QStringLiteral("bg")), m_lookAccent->property("color").toString());
    put(Look::key(theme, part, state, QStringLiteral("fg")), m_lookFgCustom->isChecked() ? m_lookFg->property("color").toString() : QString());
    put(Look::key(theme, part, state, QStringLiteral("bg")), m_lookBgCustom->isChecked() ? m_lookBg->property("color").toString() : QString());
    put(Look::key(theme, part, state, QStringLiteral("bold")), m_lookStyleCustom->isChecked() ? (m_lookBoldBox->isChecked() ? QStringLiteral("1") : QStringLiteral("0")) : QString());
    updateDirty();
    lookShow();
}

// A row of widgets whose label has an access key for the first of them.
static void addBuddyRow(QFormLayout *f, const QString &text, QWidget *buddy, QLayout *row) {
    auto *label = new QLabel(text);
    label->setBuddy(buddy);
    f->addRow(label, row);
}

// Home, as E0 has it: what a new tab or window starts with, each choice being "(Use last value)" or a setting. The nine
// matching rules are listed in E0's order; they are stored in `Options::homeRules` in E1's order.
QWidget *OptionsDialog::homePage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    struct Rule { const char *label; int stored; };
    static const Rule rules[] = {{"Match &case:", 0}, {"Match &diacritics:", 4}, {"Match &whole words:", 1}, {"Match &path:", 2}, {"&Match prefix:", 5},
                                 {"Matc&h suffix:", 6}, {"I&gnore punctuation:", 7}, {"Ign&ore white-space:", 8}, {"Regular e&xpressions:", 3}};
    m_homeRules = QList<QComboBox *>(9, nullptr);
    for (const Rule &rule : rules) {
        auto *box = new QComboBox;
        box->addItems({I18n::text("(Use last value)"), I18n::text("Enabled"), I18n::text("Disabled")});
        m_homeRules[rule.stored] = box;
        f->addRow(QString::fromLatin1(rule.label), box);
    }
    m_homeSearchMode = new QComboBox;
    m_homeSearchMode->setObjectName(QStringLiteral("homeSearchMode"));
    m_homeSearchMode->addItems({I18n::text("(Use last value)"), I18n::text("Custom")});
    m_homeSearch = new QLineEdit;
    setSpokenName(m_homeSearch, QStringLiteral("&Search:"));
    auto *searchRow = new QHBoxLayout;
    searchRow->addWidget(m_homeSearchMode);
    searchRow->addWidget(m_homeSearch, 1);
    addBuddyRow(f, I18n::text("&Search:"), m_homeSearchMode, searchRow);
    connect(m_homeSearchMode, &QComboBox::currentIndexChanged, this, [this](int at) { m_homeSearch->setEnabled(at == 1); });
    m_homeFilter = new QComboBox;
    f->addRow(I18n::text("&Filter:"), m_homeFilter);
    m_homeColumnsMode = new QComboBox;
    auto *selectColumns = new QPushButton(I18n::text("Select..."));
    Tooltips::option(selectColumns, QStringLiteral("homeSelectColumns"));
    auto *columnsRow = new QHBoxLayout;
    columnsRow->addWidget(m_homeColumnsMode, 1);
    columnsRow->addWidget(selectColumns);
    addBuddyRow(f, I18n::text("Col&umns:"), m_homeColumnsMode, columnsRow);
    connect(selectColumns, &QPushButton::clicked, this, [this] {
        const QList<int> chosen = Choices::pickColumns(this, m_homeColumns);
        if (chosen.isEmpty()) return;
        m_homeColumns = chosen;
        refreshHomeColumns();
        m_homeColumnsMode->setCurrentIndex(1);
    });
    connect(m_homeColumnsMode, &QComboBox::currentIndexChanged, this, [this] { updateDirty(); });
    m_sortColumn = new QComboBox;
    Choices::fillSort(m_sortColumn);
    m_sortColumn->setItemText(0, QStringLiteral("(Use last value)"));
    m_sortOrder = new QComboBox;
    m_sortOrder->addItems({I18n::text("Ascending"), I18n::text("Descending")});
    setSpokenName(m_sortOrder, QStringLiteral("Sort order"));
    auto *sortRow = new QHBoxLayout;
    sortRow->addWidget(m_sortColumn, 1);
    sortRow->addWidget(m_sortOrder);
    addBuddyRow(f, I18n::text("Sor&t:"), m_sortColumn, sortRow);
    connect(m_sortColumn, &QComboBox::activated, this, [this](int) {
        if (m_sortColumn->currentData().toInt() == -2) {
            const int column = Choices::sortColumnOf(this, m_sortColumn);
            if (column >= 0) Choices::selectSort(m_sortColumn, column);
            else m_sortColumn->setCurrentIndex(0);
        }
        m_sortOrder->setEnabled(m_sortColumn->currentData().toInt() >= 0);
    });
    m_homeView = new QComboBox;
    Choices::fillView(m_homeView);
    m_homeView->setItemText(0, QStringLiteral("(Use last value)"));
    f->addRow(I18n::text("&View:"), m_homeView);
    m_homeIndex = new QComboBox;
    m_homeIndex->addItem(I18n::text("(Use last value)"), -1);
    m_homeIndex->addItem(I18n::text("Local database"), 0);
    m_homeIndex->addItem(I18n::text("File list"), 1);
    m_homeIndex->addItem(I18n::text("ETP server"), 2);
    f->addRow(I18n::text("&Index:"), m_homeIndex);
    m_homeFileList = new QLineEdit;
    auto *browse = new QPushButton(I18n::text("&Browse..."));
    Tooltips::option(browse, QStringLiteral("homeBrowse"));
    auto *fileRow = new QHBoxLayout;
    fileRow->addWidget(m_homeFileList, 1);
    fileRow->addWidget(browse);
    addBuddyRow(f, I18n::text("File &list:"), m_homeFileList, fileRow);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Select a file list"), m_homeFileList->text(), QStringLiteral("File lists (*.efu *.txt);;All files (*)"));
        if (!path.isEmpty()) m_homeFileList->setText(path);
    });
    // An ETP server as -connect names one: [user[:password]@]host[:port].
    m_homeEtpServer = new QComboBox;
    m_homeEtpServer->setEditable(true);
    m_homeEtpServer->setObjectName(QStringLiteral("homeEtpServer"));
    m_homeEtpServer->lineEdit()->setPlaceholderText(QStringLiteral("user:password@host:port"));
    Tooltips::set(m_homeEtpServer, I18n::text("The ETP server a new window or tab searches: host, and optionally user, password and port (21 unless given)."),
                  QStringLiteral("options/homeEtpServer"), 1114);
    f->addRow(I18n::text("&ETP server:"), m_homeEtpServer);
    m_homeLinkType = new QComboBox;
    m_homeLinkType->setObjectName(QStringLiteral("homeLinkType"));
    m_homeLinkType->addItem(QStringLiteral("ftp://host/C:"), 0);
    m_homeLinkType->addItem(QStringLiteral("C:"), 1);
    m_homeLinkType->addItem(QStringLiteral("\\\\Server\\C"), 2);
    m_homeLinkType->addItem(QStringLiteral("\\\\Server\\C$"), 3);
    Tooltips::set(m_homeLinkType, I18n::text("How results link to their files: FTP links to the server, or the server's own paths for drives that are the same here."),
                  QStringLiteral("options/homeLinkType"), 1115);
    f->addRow(I18n::text("Lin&k type:"), m_homeLinkType);
    auto fileList = [this, browse](int) {
        const int index = m_homeIndex->currentData().toInt();
        m_homeFileList->setEnabled(index == 1);
        browse->setEnabled(index == 1);
        m_homeEtpServer->setEnabled(index == 2);
        m_homeLinkType->setEnabled(index == 2);
    };
    connect(m_homeIndex, &QComboBox::currentIndexChanged, this, fileList);
    fileList(0);
    return w;
}

void OptionsDialog::refreshHomeColumns() {
    const QSignalBlocker blocker(m_homeColumnsMode);
    const int mode = m_homeColumnsMode->currentIndex();
    m_homeColumnsMode->clear();
    m_homeColumnsMode->addItem(I18n::text("(Use last value)"));
    m_homeColumnsMode->addItem(Choices::columnsText(m_homeColumns));
    m_homeColumnsMode->setCurrentIndex(qMax(0, mode));
}

QWidget *OptionsDialog::viewPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    m_columns = new QListWidget(this);
    setSpokenName(m_columns, QStringLiteral("Columns"));
    for (int c = 0; c < ResultModel::ColumnCount; ++c) {
        auto *item = new QListWidgetItem(I18n::text(ResultModel::columnTitle(c)));
        item->setData(Qt::UserRole, c);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        if (c == ResultModel::Name) item->setFlags(item->flags() & ~Qt::ItemIsEnabled);  // always shown
        m_columns->addItem(item);
    }
    m_alternate = new QCheckBox(I18n::text("Alternate row &color"));
    f->addRow(m_alternate);
    addBools(f, "view");
    // The time a search took is Everywhere's own addition, after the canonical status switches.
    QWidget *timing = m_bools.value(QStringLiteral("searchTimeInStatusBar"));
    f->takeRow(timing);
    m_sizeStandard = new QComboBox;
    m_sizeStandard->addItems({I18n::text("JEDEC"), I18n::text("IEC"), I18n::text("Metric")});
    m_sizeFormat = new QComboBox;
    m_sizeFormat->addItem(I18n::text("Auto"), Options::SizeAuto);
    m_sizeFormat->addItem(I18n::text("bytes"), Options::SizeBytes);
    m_sizeFormat->addItem(I18n::text("KB"), Options::SizeKilobytes);
    m_sizeFormat->addItem(I18n::text("MB"), Options::SizeMegabytes);
    f->addRow(I18n::text("Size &standard:"), m_sizeStandard);
    f->addRow(I18n::text("Size &format:"), m_sizeFormat);
    f->addRow(timing);
    QWidget::setTabOrder({m_sizeStandard, m_sizeFormat, timing});  // it was made before the two above it
    m_columns->hide();  // the columns shown are chosen in the window; Home has the ones a new window starts with
    return w;
}

namespace {
// The scale under the slider: quiet 1 pixel ticks, every 5 percent a short one and every 25 (75, 100, 125 ...) a slightly longer one with its
// number in a small muted type; 100, the default, a little clearer than the rest. It lines up with the slider above it by the length of the
// slider's handle.
class TickRuler final : public QWidget {
public:
    TickRuler(QSlider *slider, QWidget *parent = nullptr) : QWidget(parent), m_slider(slider) {
        setFixedHeight(30);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const int lo = m_slider->minimum(), hi = m_slider->maximum();
        const int handle = m_slider->style()->pixelMetric(QStyle::PM_SliderLength, nullptr, m_slider);
        const int span = qMax(1, width() - handle);
        const QColor text = palette().color(QPalette::WindowText);
        QFont small = font();
        small.setPointSizeF(qMax(7.0, font().pointSizeF() * 0.85));
        p.setFont(small);
        for (int v = lo; v <= hi; v += 5) {
            const int x = handle / 2 + QStyle::sliderPositionFromValue(lo, hi, v, span);
            const bool major = (v % 25) == 0;
            QColor color = text;
            color.setAlphaF(v == 100 ? 0.7 : major ? 0.5 : 0.22);
            p.setPen(QPen(color, 1));
            p.drawLine(x, 2, x, major ? 8 : 5);
            if (!major) continue;
            color.setAlphaF(v == 100 ? 0.85 : 0.5);
            p.setPen(color);
            const QString label = QString::number(v);
            p.drawText(x - p.fontMetrics().horizontalAdvance(label) / 2, 11 + p.fontMetrics().ascent(), label);
        }
    }

private:
    QSlider *m_slider;
};
}  // namespace

QWidget *OptionsDialog::uiPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    // As in Everything: a slider from 75 to 200 percent (100 is the default) with a field beside it for typing the number, which keeps to the
    // same limits.
    m_uiScale = new QSpinBox;
    m_uiScale->setRange(75, 200);
    m_uiScale->setFixedWidth(64);
    m_uiScale->setAlignment(Qt::AlignRight);
    m_uiScale->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_uiScale->setKeyboardTracking(true);
    auto *scaleSlider = new QSlider(Qt::Horizontal);
    scaleSlider->setRange(75, 200);
    scaleSlider->setTickPosition(QSlider::NoTicks);
    scaleSlider->setPageStep(5);
    scaleSlider->setMinimumWidth(240);
    // The handle is drawn to the marked values (75, 100, 125 ...) when it is dragged close to one, and moves freely past them; the field and the
    // arrow keys still give every value.
    connect(scaleSlider, &QSlider::sliderMoved, scaleSlider, [scaleSlider](int value) {
        const int mark = (value + 12) / 25 * 25;
        if (mark >= scaleSlider->minimum() && mark <= scaleSlider->maximum() && qAbs(value - mark) <= 3 && value != mark) scaleSlider->setSliderPosition(mark);
    });
    connect(scaleSlider, &QSlider::valueChanged, m_uiScale, &QSpinBox::setValue);
    connect(m_uiScale, &QSpinBox::valueChanged, scaleSlider, &QSlider::setValue);
    auto *scaleRow = new QWidget;
    auto *scaleLayout = new QGridLayout(scaleRow);
    scaleLayout->setContentsMargins(0, 0, 0, 0);
    scaleLayout->setVerticalSpacing(0);
    scaleLayout->addWidget(scaleSlider, 0, 0);
    scaleLayout->addWidget(new TickRuler(scaleSlider), 1, 0);
    scaleLayout->addWidget(m_uiScale, 0, 1, Qt::AlignVCenter);
    scaleLayout->addWidget(new QLabel(QStringLiteral("%")), 0, 2, Qt::AlignVCenter);
    scaleLayout->setColumnStretch(0, 1);
    scaleRow->setToolTip(I18n::text("Size of windows and text; takes effect at the next start"));
    auto *scaleLabel = new QLabel(I18n::text("&Scale:"));
    scaleLabel->setBuddy(m_uiScale);
    setSpokenName(m_uiScale, QStringLiteral("&Scale:"));
    setSpokenName(scaleSlider, QStringLiteral("&Scale:"));
    f->addRow(scaleLabel, scaleRow);
    addBools(f, "ui");
    auto trayControls = [this](bool visible) {
        m_bools.value(QStringLiteral("singleClickTray"))->setEnabled(visible);
        m_bools.value(QStringLiteral("newWindowFromTray"))->setEnabled(visible);
    };
    connect(m_bools.value(QStringLiteral("showTrayIcon")), &QCheckBox::toggled, this, trayControls);
    trayControls(m_bools.value(QStringLiteral("showTrayIcon"))->isChecked());
    return w;
}

// History, as E0 has it: the search history (on or off, how long it is kept, suggestions, their order, clear it) and
// the run history in two boxes.
QWidget *OptionsDialog::historyPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    auto days = [](QCheckBox *on, QSpinBox *spin) {
        auto *row = new QHBoxLayout;
        row->addWidget(on);
        row->addWidget(spin);
        row->addWidget(new QLabel(I18n::text("days")));
        row->addStretch(1);
        QObject::connect(on, &QCheckBox::toggled, spin, &QWidget::setEnabled);
        spin->setEnabled(false);
        spin->setAccessibleName(on->text().remove(QLatin1Char('&')));
        return row;
    };
    auto *search = new QGroupBox(I18n::text("Search History"));
    auto *searchForm = new QFormLayout(search);
    addBools(searchForm, "history1");
    m_historyDaysOn = new QCheckBox(I18n::text("&Keep search history for"));
    m_historyDays = new QSpinBox;
    m_historyDays->setRange(1, 36500);
    m_historyDays->setValue(90);
    searchForm->addRow(days(m_historyDaysOn, m_historyDays));
    addBools(searchForm, "history2");
    m_historySort = new QComboBox;
    m_historySort->addItems({I18n::text("Date searched"), I18n::text("Search count"), I18n::text("Search")});
    searchForm->addRow(I18n::text("&Sort all search history results by:"), m_historySort);
    auto *clearSearch = new QPushButton(I18n::text("&Clear Now"));
    Tooltips::option(clearSearch, QStringLiteral("clearSearchHistory"));
    connect(clearSearch, &QPushButton::clicked, this, &OptionsDialog::clearSearchHistoryRequested);
    auto *searchClear = new QHBoxLayout;
    searchClear->addStretch(1);
    searchClear->addWidget(clearSearch);
    searchForm->addRow(searchClear);
    f->addRow(search);
    auto *run = new QGroupBox(I18n::text("Run History"));
    auto *runForm = new QFormLayout(run);
    m_runHistory = new QCheckBox(I18n::text("Enable run &history"));
    m_runHistory->setToolTip(I18n::text("The service keeps this for your user only: Run Count and Date Run"));
    runForm->addRow(m_runHistory);
    m_runDaysOn = new QCheckBox(I18n::text("Keep run history &for"));
    m_runDays = new QSpinBox;
    m_runDays->setRange(1, 36500);
    m_runDays->setValue(90);
    runForm->addRow(days(m_runDaysOn, m_runDays));
    auto *clearRun = new QPushButton(I18n::text("Clear &Now"));
    Tooltips::option(clearRun, QStringLiteral("clearRunHistory"));
    connect(clearRun, &QPushButton::clicked, this, &OptionsDialog::clearRunHistoryRequested);
    auto *runClear = new QHBoxLayout;
    runClear->addStretch(1);
    runClear->addWidget(clearRun);
    runForm->addRow(runClear);
    f->addRow(run);
    return w;
}

// The commands that Custom Open 1 to 12 and Custom Verb 1 to 12 run, which are commands with keys of their own.
// Context Menu, as E0 has it: the items of the result list's menu in E0's order, each shown, shown with Shift or left
// out, and the command of the ones that have one. The custom items E1 adds follow the E0 ones.
QWidget *OptionsDialog::contextPage() {
    auto *w = new QWidget;
    auto *box = new QVBoxLayout(w);
    auto *listLabel = new QLabel(I18n::text("Context menu &items:"));
    m_customList = new QListWidget;
    listLabel->setBuddy(m_customList);
    setSpokenName(m_customList, QStringLiteral("Context menu &items:"));
    for (const Options::ContextItem &i : Options::contextItems()) m_customList->addItem(QString::fromLatin1(i.name));
    for (const char *kind : {"Open", "Verb"})
        for (int i = 1; i <= 12; ++i) m_customList->addItem(QStringLiteral("Custom %1 %2").arg(QString::fromLatin1(kind)).arg(i));
    box->addWidget(listLabel);
    box->addWidget(m_customList, 1);
    m_contextGroup = new QGroupBox;
    auto *group = new QVBoxLayout(m_contextGroup);
    const QStringList captions = {I18n::text("&Show this item"), I18n::text("Show this item when the Shift &key is down"), I18n::text("Do not s&how this item"),
                                  I18n::text("(Use &default show)")};
    auto *radios = new QButtonGroup(this);
    for (int i = 0; i < captions.size(); ++i) {
        auto *r = new QRadioButton(captions[i]);
        m_contextRadios << r;
        radios->addButton(r, i);
        group->addWidget(r);
    }
    m_customCommand = new QLineEdit;
    m_customCommand->setPlaceholderText(I18n::text("\"%1\""));
    m_customCommand->setToolTip(I18n::text("%1 is the full path of each selected item; the command runs in the folder of the item. Empty: what the item does by itself."));
    auto *commandRow = new QHBoxLayout;
    auto *commandLabel = new QLabel(I18n::text("&Command:"));
    commandLabel->setBuddy(m_customCommand);
    commandRow->addWidget(commandLabel);
    commandRow->addWidget(m_customCommand, 1);
    group->addLayout(commandRow);
    box->addWidget(m_contextGroup);
    // The radios are in the order Show, Shift, Hide, Default; the stored values are 1, 2, 3 and none.
    auto showOf = [](int radio) { return radio == 3 ? 0 : radio + 1; };
    auto markBold = [this](QListWidgetItem *item) {
        const QString name = item->text();
        QFont font = item->font();
        font.setBold(m_customCommands.contains(name) || m_contextShow.contains(name));
        item->setFont(font);
    };
    auto showItem = [this](QListWidgetItem *item) {
        const QString name = item ? item->text() : QString();
        const QSignalBlocker blockCommand(m_customCommand);
        m_contextGroup->setTitle(name.isEmpty() ? QStringLiteral("Settings") : QStringLiteral("Settings for %1 context menu item").arg(name));
        m_customCommand->setText(m_customCommands.value(name));
        bool hasCommand = name.startsWith(QLatin1String("Custom "));
        for (const Options::ContextItem &i : Options::contextItems())
            if (name == QLatin1String(i.name)) hasCommand = i.hasCommand;
        m_customCommand->setEnabled(!name.isEmpty() && hasCommand);
        const int show = m_contextShow.value(name, 0);
        m_contextRadios[show == 0 ? 3 : show - 1]->setChecked(true);
        for (QRadioButton *r : std::as_const(m_contextRadios)) r->setEnabled(!name.isEmpty());
    };
    connect(m_customList, &QListWidget::currentItemChanged, this, [showItem](QListWidgetItem *now) { showItem(now); });
    connect(radios, &QButtonGroup::idClicked, this, [this, showOf, markBold](int id) {
        QListWidgetItem *item = m_customList->currentItem();
        if (!item) return;
        const int show = showOf(id);
        if (show == 0) m_contextShow.remove(item->text());
        else m_contextShow.insert(item->text(), show);
        markBold(item);
        updateDirty();
    });
    connect(m_customCommand, &QLineEdit::textChanged, this, [this, markBold](const QString &text) {
        QListWidgetItem *item = m_customList->currentItem();
        if (!item) return;
        if (text.isEmpty()) m_customCommands.remove(item->text());
        else m_customCommands.insert(item->text(), text);
        markBold(item);
        updateDirty();
    });
    m_customList->setCurrentRow(0);
    return w;
}

// E0's Plug-ins page. On Windows it lists the Everything plug-in DLLs in the plug-in folders (decision 0005): each runs only once
// turned on here, in a host process of its own. Elsewhere every control is disabled.
QWidget *OptionsDialog::pluginsPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
#ifdef Q_OS_WIN
    const bool available = true;
    const QString why = QStringLiteral("Everywhere has no plug-ins in this version.");
#else
    const bool available = false;
    const QString why = QStringLiteral("Everything plug-ins are Windows DLLs.");
#endif
    auto *enable = new QCheckBox(I18n::text("&Enable plug-ins"));
    enable->setObjectName(QStringLiteral("pluginsEnable"));
    f->addRow(enable);
    auto *listLabel = new QLabel(I18n::text("&Plug-ins:"));
    auto *list = new QListWidget;
    list->setObjectName(QStringLiteral("pluginsList"));
    listLabel->setBuddy(list);
    setSpokenName(list, QStringLiteral("&Plug-ins:"));
    // Not taller: the stack is as tall as its tallest page, and the form would hand the rest to this row as gaps.
    list->setFixedHeight(120);
    list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *listBox = new QVBoxLayout;
    listBox->setSpacing(2);
    listBox->addWidget(listLabel);
    listBox->addWidget(list);
    f->addRow(listBox);
    auto *remove = new QPushButton(I18n::text("&Remove"));
    remove->setObjectName(QStringLiteral("pluginsRemove"));
    auto *settings = new QPushButton(I18n::text("Settings for selected plug-in"));
    settings->setObjectName(QStringLiteral("pluginsSettings"));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(remove);
    buttons->addWidget(settings);
    buttons->addStretch(1);
    f->addRow(buttons);
    const std::pair<const char *, const char *> details[] = {{"&Description:", "pluginsDescription"}, {"Auth&or:", "pluginsAuthor"}, {"&Version:", "pluginsVersion"}, {"&Link:", "pluginsLink"}};
    QList<QLineEdit *> fields;
    for (const auto &d : details) {
        auto *label = new QLabel(QString::fromLatin1(d.first));
        auto *field = new QLineEdit;
        field->setObjectName(QString::fromLatin1(d.second));
        field->setReadOnly(true);
        label->setBuddy(field);
        f->addRow(label, field);
        fields << field;
    }
    auto *enableOne = new QCheckBox(I18n::text("E&nable plug-in"));
    enableOne->setObjectName(QStringLiteral("pluginsEnableOne"));
    f->addRow(enableOne);
    auto *more = new QPushButton(I18n::text("&Find more plug-ins..."));
    more->setObjectName(QStringLiteral("pluginsFind"));
    f->addRow(more);
    auto *note = new QLabel;
    note->setObjectName(QStringLiteral("pluginsNote"));
    note->setWordWrap(true);
    f->addRow(note);
    // Not yet: removing a DLL and the plug-in directory. A plug-in's own page is shown on Windows (below).
    for (QWidget *control : QList<QWidget *>{remove, settings, more}) {
        control->setEnabled(false);
        control->setToolTip(why);
    }
    Tooltips::set(remove, why, QStringLiteral("options/pluginsRemove"), 1519);
    Tooltips::set(more, why, QStringLiteral("options/pluginsFind"), 1530);
    if (!available) {
        for (QWidget *control : QList<QWidget *>{enable, list, listLabel, enableOne}) {
            control->setEnabled(false);
            control->setToolTip(why);
        }
        for (QLineEdit *field : fields) field->setEnabled(false);
        Tooltips::set(enable, why, QStringLiteral("options/pluginsEnable"), 1514);
        Tooltips::set(enableOne, why, QStringLiteral("options/pluginsEnableOne"), 1529);
        note->setText(why);
        w->setProperty("optionsResettable", false);
        return w;
    }
#ifdef Q_OS_WIN
    Tooltips::set(enable, I18n::text("Load and run the plug-ins turned on below, in a process of their own."), QStringLiteral("options/pluginsEnable"), 1514);
    Tooltips::set(enableOne, I18n::text("Run the selected plug-in. A DLL that changes is off again until turned on."), QStringLiteral("options/pluginsEnableOne"), 1529);
    Tooltips::set(settings, I18n::text("Show the selected plug-in's own settings. The plug-in must be running: turn it on and apply first."),
                  QStringLiteral("options/pluginsSettings"), 0);
    auto showSelected = [this, list, fields, enableOne, settings] {
        const QListWidgetItem *item = list->currentItem();
        const QString key = item ? item->data(Qt::UserRole).toString() : QString();
        const QString path = item ? item->data(Qt::UserRole + 1).toString() : QString();
        Plugins::Loaded info;
        if (Plugins::Manager *manager = Plugins::Manager::instance())
            for (const Plugins::Loaded &l : manager->loaded())
                if (l.path.compare(path, Qt::CaseInsensitive) == 0) info = l;
        fields[0]->setText(!info.error.isEmpty() ? info.error + (info.missing.isEmpty() ? QString() : QStringLiteral(" (") + info.missing.join(QStringLiteral(", ")) + QLatin1Char(')'))
                                                 : info.description);
        settings->setEnabled(info.loaded);
        fields[1]->setText(info.author);
        fields[2]->setText(info.version);
        fields[3]->setText(info.link);
        const QSignalBlocker block(enableOne);
        enableOne->setEnabled(item != nullptr);
        enableOne->setChecked(m_workingOptions.pluginsOn.contains(key, Qt::CaseInsensitive));
    };
    m_pluginsShow = [this, enable, list, note, showSelected] {
        const QString selected = list->currentItem() ? list->currentItem()->data(Qt::UserRole + 1).toString() : QString();
        {
            const QSignalBlocker block(enable);
            enable->setChecked(m_workingOptions.pluginsEnabled);
        }
        const QSignalBlocker block(list);
        list->clear();
        Plugins::Manager *manager = Plugins::Manager::instance();
        for (const Plugins::Found &found : Plugins::discover(m_workingOptions.pluginsOn)) {
            QString name = found.fileName;
            if (manager)
                for (const Plugins::Loaded &l : manager->loaded())
                    if (l.path.compare(found.path, Qt::CaseInsensitive) == 0 && !l.name.isEmpty()) name = l.name + QStringLiteral(" (") + found.fileName + QLatin1Char(')');
            auto *item = new QListWidgetItem(name, list);
            item->setData(Qt::UserRole, found.key());
            item->setData(Qt::UserRole + 1, found.path);
            item->setToolTip(Tooltips::plain(found.path));
            if (found.path == selected) list->setCurrentItem(item);
        }
        if (!list->currentItem() && list->count()) list->setCurrentRow(0);
        if (qApp->property("everywhereSafeMode").toBool()) note->setText(I18n::text("No plug-ins run with -safe-mode."));
        else
            note->setText(I18n::text("Plug-ins are taken from %1. Each runs only once turned on, in a process of its own.")
                              .arg(Plugins::folders().join(I18n::text(" and "))));
        showSelected();
    };
    connect(list, &QListWidget::currentRowChanged, this, showSelected);
    connect(settings, &QPushButton::clicked, this, [this, list] {
        Plugins::Manager *manager = Plugins::Manager::instance();
        const QListWidgetItem *item = list->currentItem();
        if (!manager || !item) return;
        const QString path = item->data(Qt::UserRole + 1).toString();
        for (const Plugins::PageInfo &page : manager->pages())
            if (page.plugin.compare(path, Qt::CaseInsensitive) == 0) {
                Plugins::showPage(this, page);
                return;
            }
        QMessageBox::information(this, windowTitle(), I18n::text("This plug-in has no settings page."));
    });
    connect(enable, &QCheckBox::toggled, this, [this](bool on) { m_workingOptions.pluginsEnabled = on; });
    connect(enableOne, &QCheckBox::toggled, this, [this, list](bool on) {
        const QListWidgetItem *item = list->currentItem();
        if (!item) return;
        const QString key = item->data(Qt::UserRole).toString();
        // A plug-in is kept by its file name and hash, so a replaced DLL is off again: the old entries of that name go.
        const QString name = key.section(QLatin1Char('|'), 0, 0);
        m_workingOptions.pluginsOn.removeIf([&name](const QString &k) { return k.section(QLatin1Char('|'), 0, 0).compare(name, Qt::CaseInsensitive) == 0; });
        if (on) m_workingOptions.pluginsOn << key;
    });
    if (Plugins::Manager *manager = Plugins::Manager::instance())
        connect(manager, &Plugins::Manager::changed, this, [this] {
            if (m_pluginsShow) m_pluginsShow();
        });
#endif
    w->setProperty("optionsResettable", false);
    return w;
}

QWidget *OptionsDialog::notePage(const QString &title, const QString &text) {
    QFormLayout *f;
    QWidget *w = page(&f);
    auto *heading = new QLabel(I18n::text("<b>%1</b>").arg(title));
    heading->setTextFormat(Qt::RichText);
    f->addRow(heading);
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    f->addRow(label);
    w->setProperty("optionsResettable", false);
    return w;
}

// The file systems the service indexes: the mounted local ones.
// Advanced: the stored settings with their values; one can be reset (it goes back to its default when the window is opened again).
QWidget *OptionsDialog::advancedPage() {
    QFormLayout *f;
    QWidget *w = page(&f);
    m_modifiedOnly = new QCheckBox(I18n::text("Show only &modified settings"));
    m_settingsFilter = new QLineEdit;
    f->addRow(m_modifiedOnly);
    f->addRow(I18n::text("&Show settings containing:"), m_settingsFilter);
    m_advancedTable = new QTableWidget(0, 2);
    m_advancedTable->setTabKeyNavigation(false);  // Tab goes on to the next control
    setSpokenName(m_advancedTable, QStringLiteral("Settings"));
    m_advancedTable->setHorizontalHeaderLabels({I18n::text("Name"), I18n::text("Value")});
    m_advancedTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_advancedTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_advancedTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_advancedTable->verticalHeader()->hide();
    m_advancedTable->horizontalHeader()->setStretchLastSection(true);
    f->addRow(m_advancedTable);
    m_settingLabel = new QLabel(I18n::text("Value:"));
    m_settingValue = new QLineEdit;
    m_settingLabel->setBuddy(m_settingValue);
    m_settingBool = new QWidget;
    auto *boolRow = new QHBoxLayout(m_settingBool);
    boolRow->setContentsMargins(0, 0, 0, 0);
    m_settingTrue = new QRadioButton(I18n::text("&true"));
    m_settingFalse = new QRadioButton(I18n::text("&false"));
    boolRow->addWidget(m_settingTrue);
    boolRow->addWidget(m_settingFalse);
    boolRow->addStretch(1);
    f->addRow(m_settingLabel, m_settingValue);
    f->addRow(m_settingBool);
    auto *reset = new QPushButton(I18n::text("R&eset"));
    Tooltips::option(reset, QStringLiteral("settingReset"));
    f->addRow(reset);
    auto selectedKey = [this] {
        const int row = m_advancedTable->currentRow();
        return row < 0 ? QString() : m_advancedTable->item(row, 0)->text();
    };
    connect(m_modifiedOnly, &QCheckBox::toggled, this, &OptionsDialog::refreshAdvanced);
    connect(m_settingsFilter, &QLineEdit::textChanged, this, &OptionsDialog::refreshAdvanced);
    connect(m_advancedTable, &QTableWidget::currentCellChanged, this, &OptionsDialog::updateAdvancedEditor);
    connect(m_settingValue, &QLineEdit::editingFinished, this, [this, selectedKey] {
        const QString key = selectedKey();
        if (key.isEmpty()) return;
        const QVariant original = m_settingDefaults.value(key, m_storedSettings.value(key));
        QVariant value = m_settingValue->text();
        if (original.metaType().id() == QMetaType::Int) {
            bool ok = false;
            value = m_settingValue->text().toInt(&ok);
            if (!ok) return;
        }
        if (original.metaType().id() == QMetaType::QStringList) value = m_settingValue->text().split(QLatin1Char(';'), Qt::SkipEmptyParts);
        stageAdvanced(key, value, false);
    });
    connect(m_settingTrue, &QRadioButton::clicked, this, [this, selectedKey] { stageAdvanced(selectedKey(), true, false); });
    connect(m_settingFalse, &QRadioButton::clicked, this, [this, selectedKey] { stageAdvanced(selectedKey(), false, false); });
    connect(reset, &QPushButton::clicked, this, [this, selectedKey] { stageAdvanced(selectedKey(), {}, true); });
    return w;
}

void OptionsDialog::refreshAdvanced() {
    if (!m_advancedTable || m_loading) return;
    const QString keep = m_advancedTable->currentRow() < 0 ? QString() : m_advancedTable->item(m_advancedTable->currentRow(), 0)->text();
    QVariantMap values = m_settingDefaults;
    for (auto it = m_storedSettings.cbegin(); it != m_storedSettings.cend(); ++it) values.insert(it.key(), it.value());
    for (auto it = m_editedSettings.cbegin(); it != m_editedSettings.cend(); ++it) values.insert(it.key(), it.value());
    for (const QString &key : m_resetSettings) {
        if (m_settingDefaults.contains(key)) values.insert(key, m_settingDefaults.value(key));
        else values.remove(key);
    }
    QTemporaryDir temp;
    QSettings pending(temp.filePath(QStringLiteral("pending.ini")), QSettings::IniFormat);
    options().saveTo(pending);
    for (const QString &key : pending.allKeys()) values.insert(key, pending.value(key));
    QSignalBlocker blocker(m_advancedTable);
    m_advancedTable->setRowCount(0);
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (!SettingsTransferDialog::isSetting(it.key()) || !it.key().contains(m_settingsFilter->text(), Qt::CaseInsensitive)) continue;
        if (m_modifiedOnly->isChecked() && m_settingDefaults.contains(it.key()) && it.value() == m_settingDefaults.value(it.key())) continue;
        const int row = m_advancedTable->rowCount();
        m_advancedTable->insertRow(row);
        m_advancedTable->setItem(row, 0, new QTableWidgetItem(it.key()));
        const QString text = it.value().metaType().id() == QMetaType::QStringList ? it.value().toStringList().join(QLatin1Char(';')) : it.value().toString();
        m_advancedTable->setItem(row, 1, new QTableWidgetItem(text));
        if (it.key() == keep) m_advancedTable->setCurrentCell(row, 0);
    }
    blocker.unblock();
    updateAdvancedEditor();
}

void OptionsDialog::updateAdvancedEditor() {
    const int row = m_advancedTable->currentRow();
    const QString key = row < 0 ? QString() : m_advancedTable->item(row, 0)->text();
    const QVariant original = m_settingDefaults.value(key, m_storedSettings.value(key));
    const QString text = row < 0 ? QString() : m_advancedTable->item(row, 1)->text();
    const bool boolean = original.metaType().id() == QMetaType::Bool;
    const QSignalBlocker textBlock(m_settingValue), trueBlock(m_settingTrue), falseBlock(m_settingFalse);
    m_settingLabel->setText(key.isEmpty() ? I18n::text("Value:") : QStringLiteral("%1 (%2):").arg(I18n::text("Value"), key));
    m_settingLabel->setBuddy(boolean ? static_cast<QWidget *>(m_settingTrue) : static_cast<QWidget *>(m_settingValue));
    m_settingValue->setVisible(!boolean);
    m_settingBool->setVisible(boolean);
    m_settingValue->setEnabled(!key.isEmpty());
    m_settingBool->setEnabled(!key.isEmpty());
    m_settingValue->setText(text);
    m_settingTrue->setChecked(text == QLatin1String("true"));
    m_settingFalse->setChecked(text != QLatin1String("true"));
}

void OptionsDialog::stageAdvanced(const QString &key, const QVariant &value, bool reset) {
    if (key.isEmpty()) return;
    if (reset) { m_resetSettings.insert(key); m_editedSettings.remove(key); }
    else { m_resetSettings.remove(key); m_editedSettings.insert(key, value); }
    QTemporaryDir temp;
    QSettings pending(temp.filePath(QStringLiteral("pending.ini")), QSettings::IniFormat);
    options().saveTo(pending);
    if (reset) pending.remove(key);
    else pending.setValue(key, value);
    m_loading = true;
    load(Options::loadFrom(pending));
    m_loading = false;
    updateDirty();
    refreshAdvanced();
}

void OptionsDialog::indexModeToggled(QCheckBox *clicked) {
    if (m_loading) return;
    if (clicked == m_modeService) {
        // Everything's checkbox: any checked state means install and run the service; unchecked
        // means stop and uninstall it.
        if (m_modeService->checkState() == Qt::Unchecked) {
            m_chosenIndexingMode = 0;
        } else {
            if (m_modeService->checkState() != Qt::Checked) m_modeService->setCheckState(Qt::Checked);
            m_chosenIndexingMode = 3;
        }
        m_modeHelper->setChecked(false);
        m_modeAdmin->setChecked(false);
    } else {
        m_modeService->setCheckState(Qt::Unchecked);
        m_chosenIndexingMode = clicked->isChecked() ? (clicked == m_modeAdmin ? 2 : 1) : 0;
    }
    m_modeTouched = true;
    updateIndexModeShield();
    updateDirty();
}

void OptionsDialog::refreshIndexingModeState() {
    if (!WindowsStandalone::enabled) return;
    const auto installed = WindowsStandalone::installedMode();
    m_chosenIndexingMode = modeInt(installed);
    m_modeTouched = false;
    m_modeHelper->setChecked(installed == WindowsStandalone::Mode::Helper);
    m_modeAdmin->setChecked(installed == WindowsStandalone::Mode::Administrator);
    if (installed == WindowsStandalone::Mode::Service && WindowsStandalone::serviceInstalled())
        m_modeService->setCheckState(WindowsStandalone::serviceRunning() ? Qt::Checked : Qt::PartiallyChecked);
    else
        m_modeService->setCheckState(Qt::Unchecked);
    updateIndexModeShield();
    updateDirty();
}

QIcon OptionsDialog::elevationIcon() {
#ifdef Q_OS_WIN
    // Windows' own shield, the stock icon it puts on buttons that ask for elevation, small and large.
    QIcon icon;
    for (const UINT size : {UINT(SHGSI_SMALLICON), UINT(SHGSI_LARGEICON)}) {
        SHSTOCKICONINFO info = {};
        info.cbSize = sizeof(info);
        if (SUCCEEDED(SHGetStockIconInfo(SIID_SHIELD, SHGSI_ICON | size, &info)) && info.hIcon) {
            icon.addPixmap(QPixmap::fromImage(QImage::fromHICON(info.hIcon)));
            DestroyIcon(info.hIcon);
        }
    }
    if (!icon.isNull()) return icon;
#endif
    return QIcon(QStringLiteral(":/icons/resources/glyphs/shield.svg"));
}

void OptionsDialog::updateIndexModeShield() {
    if (!WindowsStandalone::enabled) return;
    // Only when OK or Apply will ask Windows for elevation: the indexing mode changes to the helper, administrator or
    // the service, or the service is removed. Another setting changed alone asks for nothing.
    const bool needsElevation = modeChangePending() && (m_chosenIndexingMode > 0 || WindowsStandalone::serviceInstalled());
    const QIcon icon = needsElevation ? elevationIcon() : QIcon();
    if (m_okButton) m_okButton->setIcon(icon);
    if (m_apply) m_apply->setIcon(icon);
}

bool OptionsDialog::modeChangePending() const {
    return m_modeTouched && m_chosenIndexingMode >= 0
        && (m_chosenIndexingMode != modeInt(WindowsStandalone::installedMode()) || serviceChangePending(m_chosenIndexingMode));
}

void OptionsDialog::updateDirty() {
    if (m_loading || !m_apply) return;
    m_apply->setEnabled(!(options() == m_appliedOptions) || !m_editedSettings.isEmpty() || !m_resetSettings.isEmpty() || !IndexPages::filesystemChanges(this).isEmpty()
                        || IndexPages::excludeChanged(this) || IndexPages::storeChanged(this) || IndexPages::extraChanged(this) || ServerPages::changed(this) || modeChangePending() || (m_storeData && m_storeData->isChecked() != m_storeDataWas));
}

bool OptionsDialog::applyPending() {
    if (m_applying) return false;
    QScopedValueRollback<bool> applying(m_applying, true);
    const QStringList filesystemChanges = IndexPages::filesystemChanges(this);
    if (!filesystemChanges.isEmpty()) {
        if (!m_filesystemApply(filesystemChanges, this)) return false;
        IndexPages::acceptFilesystemChanges(this);
    }
    // Windows: the Exclude page is saved to the backend's config file, and the index read again with it.
    if (IndexPages::excludeChanged(this)) {
        QString error;
        if (!IndexPages::applyExcludeChanges(this, &error)) {
            QMessageBox::warning(this, I18n::text("Exclude"), error);
            return false;
        }
        emit excludeApplied();
    }
    // Windows: the Indexes page's database and journal settings and the servers' pages, taken by the backend when it
    // starts: the window restarts it.
    bool restart = false;
    if (IndexPages::storeChanged(this)) {
        QString error;
        if (!IndexPages::applyStoreChanges(this, &error)) {
            QMessageBox::warning(this, I18n::text("Indexes"), error);
            return false;
        }
        restart = true;
    }
    if (IndexPages::extraChanged(this)) {
        QString error;
        if (!IndexPages::applyExtraChanges(this, &error)) {
            QMessageBox::warning(this, I18n::text("Folders"), error);
            return false;
        }
        restart = true;
        // A USN journal turned on, off or resized: the backend does it as administrator (Windows asks).
        for (const QStringList &command : IndexPages::usnCommands(this)) {
            QString why;
            if (!m_elevated(command, &why)) {
                QMessageBox::warning(this, I18n::text("USN Journal"), why);
                return false;
            }
        }
        IndexPages::rememberUsn(this);
    }
    if (ServerPages::changed(this)) {
        QString error;
        if (!ServerPages::apply(this, &error)) {
            QMessageBox::warning(this, I18n::text("Servers"), error);
            return false;
        }
        restart = true;
    }
    if (restart) emit backendRestartRequested();
    if (m_storeData && m_storeData->isChecked() != m_storeDataWas) {
        QString error;
        if (!WindowsStandalone::setPortableSettings(WindowsStandalone::programFolder(), !m_storeData->isChecked(), &error)) {
            QMessageBox::warning(this, I18n::text("General"), error);
            return false;
        }
        m_storeDataWas = m_storeData->isChecked();
    }
    const Options pending = options();
    emit applied(pending);
    AppSettings stored;
    for (auto it = m_editedSettings.cbegin(); it != m_editedSettings.cend(); ++it)
        if (!it.key().startsWith(QLatin1String("options/")) && it.key() != QLatin1String("columns")) stored.setValue(it.key(), it.value());
    for (const QString &key : m_resetSettings) stored.remove(key);
    m_appliedOptions = pending;
    m_editedSettings.clear();
    m_resetSettings.clear();
    m_storedSettings.clear();
    for (const QString &key : stored.allKeys()) m_storedSettings.insert(key, stored.value(key));
    updateDirty();
    refreshAdvanced();
    if (WindowsStandalone::enabled && modeChangePending()) {
        // The window writes the mode, installs or removes the service and restarts its indexer; the
        // shield on OK and Apply says it asks for elevation.
        const bool uninstall = WindowsStandalone::serviceInstalled() && m_chosenIndexingMode != 3;
        emit indexingModeChosen(m_chosenIndexingMode, uninstall);
        refreshIndexingModeState();
    }
    return true;
}

void OptionsDialog::restorePageDefaults() {
    QWidget *current = m_stack->currentWidget();
    m_loading = true;
    if (IndexPages::resetFilesystemPage(current)) {
        m_loading = false;
        updateDirty();
        return;
    }
    for (const PageDefault &entry : std::as_const(m_pageDefaults))
        if (entry.widget && current->isAncestorOf(entry.widget.data())) entry.widget->setProperty(entry.property.constData(), entry.value);
    const int index = m_stack->currentIndex();
    if (current->isAncestorOf(m_homeSearchMode)) {
        m_homeColumns = Options().homeColumns;
        m_homeColumnsMode->setCurrentIndex(0);
        refreshHomeColumns();
        m_homeSearch->setEnabled(false);
        m_homeFileList->setEnabled(false);
        m_homeEtpServer->setEnabled(false);
        m_homeLinkType->setEnabled(false);
        m_sortOrder->setEnabled(false);
    }
    if (index == 1) m_fontFamily->setProperty("set", false);
    if (index == 6)
        for (int i = 0; i < m_columns->count(); ++i) m_columns->item(i)->setCheckState(Options().columns.contains(i) ? Qt::Checked : Qt::Unchecked);
    if (index == 8) { m_look.clear(); m_columnColors.clear(); m_colorFilters.clear(); lookShow(); }
    if (index == 9) {
        m_keys.clear();
        m_hotkey->clear();
        m_hotkeyNew->clear();
        m_hotkeyToggle->clear();
        refreshKeys();
    }
    if (index == 12) {
        m_customCommands.clear();
        m_contextShow.clear();
        m_customCommand->clear();
        m_contextRadios[3]->setChecked(true);
        for (int i = 0; i < m_customList->count(); ++i) {
            QFont font = m_customList->item(i)->font();
            font.setBold(false);
            m_customList->item(i)->setFont(font);
        }
    }
    m_loading = false;
    updateDirty();
    refreshAdvanced();
}

// The words a command is listed under: "Edit | Advanced | Set File Time...".
static QString commandWords(const QString &id) {
    QString text = id;
    text.replace(QLatin1Char('/'), QStringLiteral(" | "));
    return text;
}

// Keyboard, as E0 has it: the hotkeys the desktop is asked for, a filter, the commands, and the shortcuts of the one
// chosen with Add..., Edit... and Remove.
QWidget *OptionsDialog::keysPage() {
    auto *w = new QWidget;
    auto *box = new QVBoxLayout(w);
    auto *form = new QFormLayout;
    for (QKeySequenceEdit **edit : {&m_hotkeyNew, &m_hotkey, &m_hotkeyToggle}) {
        *edit = new QKeySequenceEdit;
        (*edit)->setMaximumSequenceLength(1);
    }
    form->addRow(I18n::text("&New window Hotkey:"), m_hotkeyNew);
    form->addRow(I18n::text("&Show window Hotkey:"), m_hotkey);
    form->addRow(I18n::text("&Toggle window Hotkey:"), m_hotkeyToggle);
    setSpokenName(m_hotkeyNew, QStringLiteral("&New window Hotkey:"));
    setSpokenName(m_hotkey, QStringLiteral("&Show window Hotkey:"));
    setSpokenName(m_hotkeyToggle, QStringLiteral("&Toggle window Hotkey:"));
    // The desktop owns such keys: they are registered there where it can be told from here, or set by hand.
    auto *registerKeys = new QPushButton(I18n::text("Register with the desktop"));
    auto *settings = new QPushButton(I18n::text("Open the keyboard settings"));
    m_hotkeyNote = new QLabel(I18n::text("Desktop: %1").arg(Hotkey::desktopName().isEmpty() ? QStringLiteral("unknown") : Hotkey::desktopName()));
    m_hotkeyNote->setWordWrap(true);
    auto *desktopRow = new QHBoxLayout;
    desktopRow->addWidget(registerKeys);
    desktopRow->addWidget(settings);
    desktopRow->addStretch(1);
    form->addRow(m_hotkeyNote);
    form->addRow(desktopRow);
#ifdef Q_OS_WIN
    // Windows takes the keys from the program itself when OK or Apply is pressed, as in Everything: no desktop to tell.
    for (QWidget *linuxOnly : {static_cast<QWidget *>(registerKeys), static_cast<QWidget *>(settings), static_cast<QWidget *>(m_hotkeyNote)})
        linuxOnly->hide();
#endif
    m_keyFilter = new QLineEdit;
    addClearButton(m_keyFilter);
    m_keyFilter->setObjectName(QStringLiteral("keyFilter"));
    form->addRow(I18n::text("Show &commands containing:"), m_keyFilter);
    box->addLayout(form);
    m_keyList = new QListWidget;
    setSpokenName(m_keyList, QStringLiteral("Commands"));
    m_keyList->setObjectName(QStringLiteral("keyList"));
    box->addWidget(m_keyList, 1);
    m_shortcutBox = new QGroupBox;
    auto *inner = new QHBoxLayout(m_shortcutBox);
    m_shortcutList = new QListWidget;
    setSpokenName(m_shortcutList, QStringLiteral("Keyboard shortcuts"));
    m_shortcutList->setObjectName(QStringLiteral("shortcutList"));
    inner->addWidget(m_shortcutList, 1);
    auto *column = new QVBoxLayout;
    m_shortcutAdd = new QPushButton(I18n::text("A&dd..."));
    m_shortcutEdit = new QPushButton(I18n::text("&Edit..."));
    m_shortcutRemove = new QPushButton(I18n::text("Remo&ve"));
    m_shortcutAdd->setObjectName(QStringLiteral("shortcutAdd"));
    m_shortcutEdit->setObjectName(QStringLiteral("shortcutEdit"));
    m_shortcutRemove->setObjectName(QStringLiteral("shortcutRemove"));
    for (QPushButton *b : {m_shortcutAdd, m_shortcutEdit, m_shortcutRemove}) column->addWidget(b);
    column->addStretch(1);
    inner->addLayout(column);
    box->addWidget(m_shortcutBox);

    connect(m_keyFilter, &QLineEdit::textChanged, this, [this] { refreshKeys(); });
    connect(m_keyList, &QListWidget::currentRowChanged, this, [this] { refreshShortcuts(); });
    connect(m_shortcutList, &QListWidget::currentRowChanged, this, [this] { refreshShortcuts(true); });
    connect(m_shortcutAdd, &QPushButton::clicked, this, [this] { shortcutDialog(-1); });
    connect(m_shortcutEdit, &QPushButton::clicked, this, [this] { shortcutDialog(m_shortcutList->currentRow()); });
    connect(m_shortcutList, &QListWidget::itemDoubleClicked, this, [this] { shortcutDialog(m_shortcutList->currentRow()); });
    connect(m_shortcutRemove, &QPushButton::clicked, this, [this] {
        const QString id = currentCommand();
        QList<KeyBinding> now = bindingsOf(id);
        const int at = m_shortcutList->currentRow();
        if (id.isEmpty() || at < 0 || at >= now.size()) return;
        now.removeAt(at);
        QStringList texts;
        for (const KeyBinding &b : now) texts << b.text();
        m_keys.insert(id, texts.join(QLatin1Char(';')));
        refreshKeys();
    });
    connect(registerKeys, &QPushButton::clicked, this, [this] {
        // The program with what each key asks of it; the first key keeps its place on the desktop.
        const QString program = QCoreApplication::applicationFilePath();
        const struct { QKeySequenceEdit *edit; QString command, slot; } keys[] = {
            {m_hotkey, program, QString()}, {m_hotkeyNew, program + QStringLiteral(" --new-window"), QStringLiteral("new-window")},
            {m_hotkeyToggle, program + QStringLiteral(" --toggle-window"), QStringLiteral("toggle-window")}};
        QStringList said;
        bool ok = true, any = false;
        for (const auto &k : keys) {
            const QString key = k.edit->keySequence().toString(QKeySequence::PortableText);
            if (key.isEmpty()) continue;
            any = true;
            QString message;
            ok &= Hotkey::registerNow(key, k.command, &message, k.slot);
            said << message;
        }
        m_hotkeyNote->setText(any ? said.join(QLatin1Char(' ')) : QStringLiteral("Press the key you want in a box first."));
        m_hotkeyNote->setStyleSheet(ok && any ? QString() : QStringLiteral("color: #d33;"));
    });
    connect(settings, &QPushButton::clicked, this, [this] {
        QString message;
        const bool ok = Hotkey::openSettings(&message);
        m_hotkeyNote->setText(message);
        m_hotkeyNote->setStyleSheet(ok ? QString() : QStringLiteral("color: #d33;"));
    });
    return w;
}

QString OptionsDialog::currentCommand() const {
    const QListWidgetItem *item = m_keyList->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QList<KeyBinding> OptionsDialog::bindingsOf(const QString &id) const {
    QList<KeyBinding> out;
    for (const QString &t : keysOf(id).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const KeyBinding b = KeyBinding::parse(t);
        if (!b.key.isEmpty()) out << b;
    }
    return out;
}

// The shortcut form: where it works, the key, and what else uses that key there. `at` is the shortcut to change, -1 to add one.
bool OptionsDialog::shortcutDialog(int at) {
    const QString id = currentCommand();
    if (id.isEmpty()) return false;
    QList<KeyBinding> now = bindingsOf(id);
    if (at >= now.size()) return false;
    QDialog dialog(this);
    dialog.setWindowTitle(at < 0 ? QStringLiteral("Add Keyboard Shortcut") : QStringLiteral("Edit Keyboard Shortcut"));
    auto *scope = new QComboBox;
    for (KeyScope sc : {KeyScope::Global, KeyScope::ResultList, KeyScope::SearchEdit}) scope->addItem(keyScopeName(sc), int(sc));
    auto *key = new QKeySequenceEdit;
    key->setMaximumSequenceLength(1);
    auto *usedBy = new QListWidget;
    auto *scopeLabel = new QLabel(I18n::text("&Use shortcut in:"));
    scopeLabel->setBuddy(scope);
    auto *keyLabel = new QLabel(I18n::text("Shortcut &key:"));
    keyLabel->setBuddy(key);
    setSpokenName(key, QStringLiteral("Shortcut &key:"));
    auto *usedLabel = new QLabel(I18n::text("Shortcut key &currently used by:"));
    usedLabel->setBuddy(usedBy);
    auto *grid = new QGridLayout(&dialog);
    grid->addWidget(scopeLabel, 0, 0);
    grid->addWidget(keyLabel, 0, 1);
    grid->addWidget(scope, 1, 0);
    grid->addWidget(key, 1, 1);
    grid->addWidget(usedLabel, 2, 0, 1, 2);
    grid->addWidget(usedBy, 3, 0, 1, 2);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    grid->addWidget(buttons, 4, 0, 1, 2);
    grid->setColumnStretch(1, 1);
    if (at >= 0) {
        scope->setCurrentIndex(scope->findData(int(now[at].scope)));
        key->setKeySequence(now[at].key);
    }
    auto update = [&] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!key->keySequence().isEmpty());
        usedBy->clear();
        if (key->keySequence().isEmpty()) return;
        const KeyScope here = KeyScope(scope->currentData().toInt());
        QStringList names;
        for (const CommandInfo &c : m_commands)
            for (const KeyBinding &b : bindingsOf(c.id))
                if (b.key == key->keySequence() && (b.scope == here || b.scope == KeyScope::Global || here == KeyScope::Global))
                    names << QStringLiteral("%1 (%2)").arg(commandWords(c.id), keyScopeName(b.scope));
        names.sort(Qt::CaseInsensitive);
        usedBy->addItems(names);
    };
    connect(key, &QKeySequenceEdit::keySequenceChanged, &dialog, update);
    connect(scope, &QComboBox::currentIndexChanged, &dialog, update);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    dialog.resize(440, 300);
    if (dialog.exec() != QDialog::Accepted) return false;
    KeyBinding b;
    b.key = key->keySequence();
    b.scope = KeyScope(scope->currentData().toInt());
    if (b.key.isEmpty()) return false;
    if (at >= 0) now[at] = b;
    else now << b;
    QStringList texts;
    for (const KeyBinding &k : std::as_const(now))
        if (!texts.contains(k.text())) texts << k.text();
    m_keys.insert(id, texts.join(QLatin1Char(';')));
    refreshKeys();
    return true;
}

QString OptionsDialog::keysOf(const QString &id) const {
    if (m_keys.contains(id)) return m_keys.value(id);
    for (const CommandInfo &c : m_commands)
        if (c.id == id) return c.defaults.join(QLatin1Char(';'));
    return {};
}

// The commands that match the filter, in the order E0 lists them, and the shortcuts of the one chosen.
void OptionsDialog::refreshKeys() {
    const QString keep = currentCommand();
    const QString find = m_keyFilter->text().trimmed();
    QList<QPair<QString, QString>> rows;
    for (const CommandInfo &c : m_commands) {
        const QString words = commandWords(c.id);
        if (find.isEmpty() || words.contains(find, Qt::CaseInsensitive)) rows.append({words, c.id});
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.first.compare(b.first, Qt::CaseInsensitive) < 0; });
    const QSignalBlocker blocker(m_keyList);
    m_keyList->clear();
    int select = 0;
    for (int i = 0; i < rows.size(); ++i) {
        auto *item = new QListWidgetItem(rows[i].first);
        item->setData(Qt::UserRole, rows[i].second);
        if (m_keys.contains(rows[i].second)) {
            QFont f = item->font();
            f.setBold(true);  // changed from the default
            item->setFont(f);
        }
        m_keyList->addItem(item);
        if (rows[i].second == keep) select = i;
    }
    if (!rows.isEmpty()) m_keyList->setCurrentRow(select);
    refreshShortcuts();
}

void OptionsDialog::refreshShortcuts(bool onlyButtons) {
    const QString id = currentCommand();
    if (!onlyButtons) {
        const int keep = m_shortcutList->currentRow();
        const QSignalBlocker blocker(m_shortcutList);
        m_shortcutList->clear();
        for (const KeyBinding &b : bindingsOf(id))
            m_shortcutList->addItem(I18n::text("%1 (%2)").arg(b.key.toString(QKeySequence::NativeText), keyScopeName(b.scope)));
        if (m_shortcutList->count()) m_shortcutList->setCurrentRow(qBound(0, keep, m_shortcutList->count() - 1));
        m_shortcutBox->setTitle(id.isEmpty() ? QStringLiteral("Shortcuts") : QStringLiteral("Shortcuts for %1 command").arg(commandWords(id)));
    }
    m_shortcutAdd->setEnabled(!id.isEmpty());
    m_shortcutEdit->setEnabled(m_shortcutList->currentRow() >= 0);
    m_shortcutRemove->setEnabled(m_shortcutList->currentRow() >= 0);
}

int OptionsDialog::currentPage() const { return m_stack->currentIndex(); }

void OptionsDialog::showPage(int page) {
    if (page >= 0 && page < m_pageItems.size() && m_pageItems[page]) m_tree->setCurrentItem(m_pageItems[page]);
}

QStringList OptionsDialog::pageTree() const {
    QStringList out;
    std::function<void(QTreeWidgetItem *, int)> walk = [&](QTreeWidgetItem *item, int depth) {
        out << QString(depth * 2, QLatin1Char(' ')) + item->text(0);
        for (int i = 0; i < item->childCount(); ++i) walk(item->child(i), depth + 1);
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) walk(m_tree->topLevelItem(i), 0);
    return out;
}

void OptionsDialog::setCommands(const QList<CommandInfo> &commands) {
    m_commands = commands;
    refreshKeys();
}

void OptionsDialog::setServiceStatus(bool ok, const QString &text) {
    m_status->setText(text);
    m_status->setStyleSheet(ok ? QString() : QStringLiteral("color: #d33;"));
}

void OptionsDialog::load(const Options &o) {
    m_workingOptions = o;
    if (m_pluginsShow) m_pluginsShow();
    const int language = m_language->findData(o.language);
    if (language < 0) m_language->addItem(I18n::text("Unavailable language (%1)").arg(o.language), o.language);
    m_language->setCurrentIndex(language < 0 ? m_language->count() - 1 : language);
    for (auto it = m_bools.cbegin(); it != m_bools.cend(); ++it)
        for (const Options::BoolOption &b : Options::boolOptions())
            if (QString::fromLatin1(b.key) == it.key()) it.value()->setChecked((o.*(b.member)) != b.inverted);
    m_look = o.look;
    m_columnColors = o.columnColors;
    m_colorFilters = o.colorFilters;
    lookShow();
    m_homeSearch->setText(o.homeSearch);
    m_customCommands = o.customCommands;
    m_contextShow = o.contextShow;
    for (int i = 0; i < m_customList->count(); ++i) {
        QFont font = m_customList->item(i)->font();
        font.setBold(m_customCommands.contains(m_customList->item(i)->text()) || m_contextShow.contains(m_customList->item(i)->text()));
        m_customList->item(i)->setFont(font);
    }
    if (m_customList->currentItem()) {
        const QString name = m_customList->currentItem()->text();
        const QSignalBlocker blocker(m_customCommand);
        m_customCommand->setText(m_customCommands.value(name));
        m_contextRadios[m_contextShow.value(name, 0) == 0 ? 3 : m_contextShow.value(name) - 1]->setChecked(true);
    }
    for (int i = 0; i < m_homeRules.size() && i < o.homeRules.size(); ++i) m_homeRules[i]->setCurrentIndex(o.homeRules[i]);
    m_homeSearchMode->setCurrentIndex(o.homeSearchLast ? 0 : 1);
    m_homeSearch->setEnabled(!o.homeSearchLast);
    m_homeFilter->clear();
    m_homeFilter->addItem(I18n::text("(Use last value)"), QString());
    for (const Filter &f : o.filters) m_homeFilter->addItem(f.name, f.name);
    // A filter named before is still chosen; no name meant the first filter.
    m_homeFilter->setCurrentIndex(o.homeFilterLast ? 0 : qMax(m_homeFilter->count() > 1 ? 1 : 0, m_homeFilter->findData(o.homeFilter)));
    m_homeColumns = o.homeColumns;
    m_homeColumnsMode->setCurrentIndex(o.homeColumnsLast ? 0 : 1);
    refreshHomeColumns();
    m_homeColumnsMode->setCurrentIndex(o.homeColumnsLast ? 0 : 1);
    Choices::selectSort(m_sortColumn, o.homeSortLast ? -1 : o.sortColumn);
    m_sortOrder->setCurrentIndex(o.sortOrder);
    m_sortOrder->setEnabled(!o.homeSortLast);
    m_homeView->setCurrentIndex(qMax(0, m_homeView->findData(o.homeView)));
    m_homeIndex->setCurrentIndex(qMax(0, m_homeIndex->findData(o.homeIndex)));
    m_homeFileList->setText(o.homeFileList);
    m_homeEtpServer->setCurrentText(o.homeEtpServer);
    m_homeLinkType->setCurrentIndex(qMax(0, m_homeLinkType->findData(o.homeLinkType)));
    m_homeEtpServer->setEnabled(o.homeIndex == 2);
    m_homeLinkType->setEnabled(o.homeIndex == 2);
    m_titleFormat->setText(o.titleFormat);
    m_statusFormat->setText(o.statusFormat);
    m_statusSelectionFormat->setText(o.statusSelectionFormat);
    m_statusItemFormat->setText(o.statusItemFormat);
    m_externalManager->setText(o.externalFileManager);
    m_customDate->setText(o.customDateFormat);
    {
        const QSignalBlocker blocker(m_fontFamily);
        m_fontFamily->setCurrentFont(QFont(o.fontFamily.isEmpty() ? QApplication::font().family() : o.fontFamily));
    }
    m_fontFamily->setProperty("set", !o.fontFamily.isEmpty());
    m_singleClick->setCurrentIndex(o.singleClickOpen);
    m_underlineTitles->setCurrentIndex(o.underlineTitles);
    m_sizeStandard->setCurrentIndex(o.sizeStandard);
    m_uiScale->setValue(o.uiScalePercent);
    m_historyDaysOn->setChecked(o.historyDaysOn);
    m_historyDays->setValue(o.historyDays);
    m_runDaysOn->setChecked(o.runHistoryDaysOn);
    m_runDays->setValue(o.runHistoryDays);
    m_historySort->setCurrentIndex(o.historySort);
    m_restoreTabs->setChecked(o.restoreTabs);
    m_hotkey->setKeySequence(QKeySequence::fromString(o.globalHotkey, QKeySequence::PortableText));
    m_hotkeyNew->setKeySequence(QKeySequence::fromString(o.hotkeyNewWindow, QKeySequence::PortableText));
    m_hotkeyToggle->setKeySequence(QKeySequence::fromString(o.hotkeyToggle, QKeySequence::PortableText));
    m_alwaysShowTabs->setChecked(o.alwaysShowTabs);
    m_lookTheme->setCurrentIndex(o.colorScheme);
    m_alternate->setChecked(o.alternateRows);
    m_grid->setChecked(o.showGrid);
    m_statusBar->setChecked(o.showStatusBar);
    m_filterBar->setChecked(o.showFilterBar);
    m_filterBox->setCurrentIndex(o.filterBoxLeft ? 1 : 0);
    m_rowHeight->setValue(o.rowHeight);
    m_fontOffset->setValue(o.fontOffset);
    m_delay->setValue(o.searchDelayMs);
    m_precedence->setCurrentIndex(o.operatorPrecedence);
    m_refresh->setValue(o.refreshSeconds);
    m_splitColumns->setValue(o.splitColumns);
    m_splitRows->setValue(o.splitRows);
    m_dragAction->setCurrentIndex(o.dragAction);
    m_keys = o.shortcuts;
    refreshKeys();
    m_runHistory->setChecked(o.keepRunHistory);
    m_readBudget->setValue(o.readBudgetMb);
    m_readSeconds->setValue(o.readSeconds);
    m_readFile->setValue(o.readFileMb);
    m_readPattern->setValue(o.readPatternMb);
    m_sizeFormat->setCurrentIndex(m_sizeFormat->findData(o.sizeFormat));
    m_dateFormat->setCurrentIndex(o.dateFormat);
    m_thousands->setChecked(o.thousands);
    m_showPreview->setChecked(o.showPreview);
    m_filterList = o.filters;
    m_previewPosition->setCurrentIndex(o.previewPosition);
    m_previewKb->setValue(o.previewTextKb);
    for (int i = 0; i < m_columns->count(); ++i) {
        QListWidgetItem *item = m_columns->item(i);
        item->setCheckState(o.columns.contains(item->data(Qt::UserRole).toInt()) || i == ResultModel::Name ? Qt::Checked
                                                                                                          : Qt::Unchecked);
    }
}

Options OptionsDialog::options() const {
    Options o = m_workingOptions;
    o.language = m_language->currentData().toString();
    for (auto it = m_bools.cbegin(); it != m_bools.cend(); ++it)
        for (const Options::BoolOption &b : Options::boolOptions())
            if (QString::fromLatin1(b.key) == it.key()) o.*(b.member) = it.value()->isChecked() != b.inverted;
    o.look = m_look;
    o.columnColors = m_columnColors;
    o.colorFilters = m_colorFilters;
    o.homeSearch = m_homeSearch->text();
    o.customCommands = m_customCommands;
    o.contextShow = m_contextShow;
    for (int i = 0; i < m_homeRules.size(); ++i) o.homeRules[i] = m_homeRules[i]->currentIndex();
    o.homeFilterLast = m_homeFilter->currentIndex() == 0;
    o.homeFilter = o.homeFilterLast ? QString() : m_homeFilter->currentData().toString();
    o.homeSearchLast = m_homeSearchMode->currentIndex() == 0;
    o.homeColumnsLast = m_homeColumnsMode->currentIndex() == 0;
    o.homeColumns = m_homeColumns;
    o.homeView = m_homeView->currentData().toInt();
    o.homeIndex = m_homeIndex->currentData().toInt() == 2 ? -1 : m_homeIndex->currentData().toInt();
    o.homeFileList = m_homeFileList->text().trimmed();
    o.homeEtpServer = m_homeEtpServer->currentText().trimmed();
    o.homeLinkType = m_homeLinkType->currentData().toInt();
    o.titleFormat = m_titleFormat->text();
    o.statusFormat = m_statusFormat->text();
    o.statusSelectionFormat = m_statusSelectionFormat->text();
    o.statusItemFormat = m_statusItemFormat->text();
    o.externalFileManager = m_externalManager->text().trimmed();
    o.customDateFormat = m_customDate->text().trimmed();
    // The font box always shows some font; only a choice the user made is kept.
    o.fontFamily = m_fontFamily->property("set").toBool() ? m_fontFamily->currentFont().family() : QString();
    o.singleClickOpen = m_singleClick->currentIndex();
    o.underlineTitles = m_underlineTitles->currentIndex();
    o.sizeStandard = m_sizeStandard->currentIndex();
    o.uiScalePercent = m_uiScale->value();
    o.historyDaysOn = m_historyDaysOn->isChecked();
    o.historyDays = m_historyDays->value();
    o.runHistoryDaysOn = m_runDaysOn->isChecked();
    o.runHistoryDays = m_runDays->value();
    o.historySort = m_historySort->currentIndex();
    o.restoreTabs = m_restoreTabs->isChecked();
    o.globalHotkey = m_hotkey->keySequence().toString(QKeySequence::PortableText);
    o.hotkeyNewWindow = m_hotkeyNew->keySequence().toString(QKeySequence::PortableText);
    o.hotkeyToggle = m_hotkeyToggle->keySequence().toString(QKeySequence::PortableText);
    o.alwaysShowTabs = m_alwaysShowTabs->isChecked();
    o.colorScheme = m_lookTheme->currentIndex();
    o.alternateRows = m_alternate->isChecked();
    o.showGrid = m_grid->isChecked();
    o.showStatusBar = m_statusBar->isChecked();
    o.showFilterBar = m_filterBar->isChecked();
    o.filterBoxLeft = m_filterBox->currentIndex() == 1;
    o.rowHeight = m_rowHeight->value();
    o.fontOffset = m_fontOffset->value();
    o.searchDelayMs = m_delay->value();
    o.operatorPrecedence = m_precedence->currentIndex();
    o.refreshSeconds = m_refresh->value();
    o.dragAction = m_dragAction->currentIndex();
    o.splitColumns = m_splitColumns->value();
    o.splitRows = m_splitRows->value();
    o.shortcuts = m_keys;
    o.keepRunHistory = m_runHistory->isChecked();
    o.readBudgetMb = m_readBudget->value();
    o.readSeconds = m_readSeconds->value();
    o.readFileMb = m_readFile->value();
    o.readPatternMb = m_readPattern->value();
    o.sizeFormat = m_sizeFormat->currentData().toInt();
    o.dateFormat = m_dateFormat->currentIndex();
    o.thousands = m_thousands->isChecked();
    o.showPreview = m_showPreview->isChecked();
    o.filters = m_filterList.isEmpty() ? defaultFilters() : m_filterList;
    o.previewPosition = m_previewPosition->currentIndex();
    o.previewTextKb = m_previewKb->value();
    o.columns.clear();
    for (int i = 0; i < m_columns->count(); ++i)
        if (m_columns->item(i)->checkState() == Qt::Checked) o.columns.append(m_columns->item(i)->data(Qt::UserRole).toInt());
    o.homeSortLast = m_sortColumn->currentData().toInt() < 0;
    if (!o.homeSortLast) o.sortColumn = m_sortColumn->currentData().toInt();
    o.sortOrder = m_sortOrder->currentIndex();
    return o;
}
