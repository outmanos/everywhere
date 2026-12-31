// The Options dialog: a list of pages on the left, the page on the right, OK, Cancel and Apply.
#pragma once

#include <QMap>
#include <QSet>
#include <QVariantMap>
#include <QDialog>
#include <QPointer>
#include <functional>

#include "appsettings.h"
#include "look.h"

class QPushButton;
class QCheckBox;
class QComboBox;
class QFontComboBox;
class QFormLayout;
class QKeySequenceEdit;
class QLineEdit;
class QGroupBox;
class QRadioButton;
class QLabel;
class QListWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QSpinBox;
class QStackedWidget;
class QStackedLayout;
class QTableWidget;

class OptionsDialog : public QDialog {
    Q_OBJECT
public:
    using FilesystemApply = std::function<bool(const QStringList &, QWidget *)>;
    explicit OptionsDialog(const Options &current, const QString &socketPath, QWidget *parent = nullptr, FilesystemApply filesystemApply = {});
    // What runs a backend command as administrator (a test catches the commands instead of asking Windows).
    void setElevatedRunner(std::function<bool(const QStringList &, QString *)> run) { m_elevated = std::move(run); }
    // What OK and Apply show when they will ask for elevation: Windows' own shield.
    static QIcon elevationIcon();

    // What the controls say now.
    Options options() const;
    // Shown on the Indexes page.
    void setServiceStatus(bool ok, const QString &text);
    // The commands the Keys page lists.
    void setCommands(const QList<CommandInfo> &commands);
    // Shows the page numbered `page` (its place in the stack: General 0, Interface 1, Search 2, Results 3, (4 is unused: the filters are edited in Organize Filters), Preview 5, View 6, Home 7, Fonts and Colors 8, Keys 9, Indexes 10).
    void showPage(int page);
    int currentPage() const;
    // The names of the pages in the tree, with their depth, for tests.
    QStringList pageTree() const;

signals:
    void backendRestartRequested();  // the backend's config file changed: it reads it when it starts
    // OK and Apply: the new settings are to take effect.
    void applied(const Options &options);
    void languageApplied();
    // Clear Now on the History page: acted on at once, after the window has asked.
    void clearSearchHistoryRequested();
    void clearRunHistoryRequested();
    // Force Rebuild and Rescan All Now on the Indexes pages, and File List Editor on File Lists.
    void rebuildRequested();
    // Windows: the Exclude page was saved; the index is to be read again.
    void excludeApplied();
    void restartServiceRequested();
    void fileListEditorRequested();
    // Rescan Now for the volume chosen on the Folders and volume pages.
    void rescanMountRequested(const QString &mountPoint);
    void indexVolumeRequested(const QString &root);
    // A Windows indexing mode was chosen with OK or Apply: 0 manual, 1 helper, 2 administrator, 3 service.
    // uninstallService is set when the service should be stopped and removed.
    void indexingModeChosen(int mode, bool uninstallService);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct SettingSearchEntry { QString name, description, path, key; int page; QPointer<QWidget> widget; };
    QList<SettingSearchEntry> m_searchEntries;
    QStackedLayout *m_searchContent = nullptr;
    QLineEdit *m_optionsSearch = nullptr;
    QListWidget *m_optionsMatches = nullptr;
    QLabel *m_optionsSearchNote = nullptr;
    void indexSettings();
    void searchSettings(const QString &query);
    void activateSettingMatch();
    void load(const Options &o);
    bool applyPending();
    void indexModeToggled(QCheckBox *clicked);
    void refreshIndexingModeState();
    void updateIndexModeShield();
    void updateDirty();
    void restorePageDefaults();
    void refreshAdvanced();
    void updateAdvancedEditor();
    void stageAdvanced(const QString &key, const QVariant &value, bool reset);
    Options m_appliedOptions, m_workingOptions;
    std::function<void()> m_pluginsShow;  // Plug-ins page: shows m_workingOptions' plug-in choices
    QVariantMap m_settingDefaults, m_storedSettings, m_editedSettings;
    QSet<QString> m_resetSettings;
    struct PageDefault { QPointer<QWidget> widget; QByteArray property; QVariant value; };
    QList<PageDefault> m_pageDefaults;
    QPushButton *m_apply = nullptr;
    QPushButton *m_okButton = nullptr;
    QCheckBox *m_storeData = nullptr;  // Windows: settings in %APPDATA% (on) or beside the program
    bool m_storeDataWas = true;
    QCheckBox *m_modeService = nullptr;
    QCheckBox *m_modeHelper = nullptr;
    QCheckBox *m_modeAdmin = nullptr;
    int m_chosenIndexingMode = -1;
    // Whether the indexing mode boxes were changed in this dialog. Only then do OK and Apply change the mode or the
    // service: a mode file and a service that disagree (a service left installed beside a Manual window) must not be
    // "fixed", with elevation, by an OK given for another setting.
    bool m_modeTouched = false;
    bool modeChangePending() const;
    QTableWidget *m_advancedTable = nullptr;
    QCheckBox *m_modifiedOnly = nullptr;
    QLineEdit *m_settingsFilter = nullptr, *m_settingValue = nullptr;
    QWidget *m_settingBool = nullptr;
    QRadioButton *m_settingTrue = nullptr, *m_settingFalse = nullptr;
    QLabel *m_settingLabel = nullptr;
    bool m_loading = true;
    bool m_applying = false;
    FilesystemApply m_filesystemApply;
    std::function<bool(const QStringList &, QString *)> m_elevated;

    QWidget *generalPage();
    QWidget *interfacePage();
    QWidget *searchPage();
    QWidget *resultsPage();
    QWidget *previewPage();
    QWidget *viewPage();
    QWidget *homePage();
    QWidget *uiPage();
    QWidget *historyPage();
    QWidget *contextPage();
    QWidget *notePage(const QString &title, const QString &text);
    QWidget *advancedPage();
    QWidget *keysPage();
    void refreshKeys();
    QString keysOf(const QString &id) const;

    QTreeWidget *m_tree;
    QList<QTreeWidgetItem *> m_pageItems;  // by the page's number in the stack
    QStackedWidget *m_stack;
    // General
    QCheckBox *m_restoreTabs, *m_alwaysShowTabs;
    QMap<QString, QCheckBox *> m_bools;  // by Options::BoolOption::key
    QLineEdit *m_homeSearch, *m_externalManager, *m_titleFormat, *m_customDate, *m_statusFormat, *m_statusSelectionFormat, *m_statusItemFormat;
    QFontComboBox *m_fontFamily;
    QComboBox *m_language = nullptr;
    QComboBox *m_sizeStandard;
    QComboBox *m_precedence = nullptr;
    QSpinBox *m_uiScale, *m_historyDays = nullptr, *m_runDays = nullptr;
    QCheckBox *m_historyDaysOn = nullptr, *m_runDaysOn = nullptr;
    QComboBox *m_historySort = nullptr;
    void addBools(QFormLayout *f, const char *page);
    void addBoolKeys(QFormLayout *f, const QStringList &keys);
    void addBoolOptions(QFormLayout *f, const std::function<bool(const Options::BoolOption &)> &wanted);
    QWidget *pluginsPage();
    QKeySequenceEdit *m_hotkey;
    QLabel *m_hotkeyNote;
    // Interface
    QCheckBox *m_alternate, *m_grid, *m_statusBar, *m_filterBar;
    QSpinBox *m_rowHeight, *m_fontOffset;
    // Search
    QSpinBox *m_delay, *m_refresh;
    QSpinBox *m_splitColumns, *m_splitRows;
    QComboBox *m_dragAction = nullptr;
    QCheckBox *m_runHistory;
    QSpinBox *m_readBudget, *m_readSeconds, *m_readFile, *m_readPattern;
    // Results
    QComboBox *m_sizeFormat, *m_dateFormat;
    QCheckBox *m_thousands;
    // The filters are edited in Organize Filters; the dialog carries them through.
    QList<Filter> m_filterList;
    QComboBox *m_filterBox;
    // Preview
    QCheckBox *m_showPreview;
    QComboBox *m_previewPosition;
    QSpinBox *m_previewKb;
    // View
    QListWidget *m_columns;
    QComboBox *m_sortColumn, *m_sortOrder;
    // Fonts and colors: the choices are edited in `m_look`, a part and state at a time
    QWidget *lookPage();
    Look::Map m_look;
    QString m_columnColors, m_colorFilters;  // as resultcolors.h writes them
    QComboBox *m_lookTheme = nullptr, *m_lookPart = nullptr, *m_lookFamily = nullptr, *m_lookSize = nullptr;
    QListWidget *m_lookStates = nullptr;
    QGroupBox *m_lookGroup = nullptr;
    QLabel *m_lookSample = nullptr;
    QCheckBox *m_lookBoldBox = nullptr;
    QList<QRadioButton *> m_lookAccentModes;
    QRadioButton *m_lookFgDefault = nullptr, *m_lookFgCustom = nullptr, *m_lookBgDefault = nullptr, *m_lookBgCustom = nullptr, *m_lookStyleDefault = nullptr, *m_lookStyleCustom = nullptr;
    QString lookThemeKey() const;
    QComboBox *m_singleClick = nullptr, *m_underlineTitles = nullptr;
    QPushButton *m_lookFg = nullptr, *m_lookBg = nullptr, *m_lookAccent = nullptr;
    bool m_lookLoading = false;
    void lookSelectionChanged();
    void lookStore();
    void lookShow();
    // Home: what a new tab does with each matching rule, and which filter it starts with
    QList<QComboBox *> m_homeRules;
    QComboBox *m_homeFilter = nullptr, *m_homeSearchMode = nullptr, *m_homeColumnsMode = nullptr, *m_homeView = nullptr, *m_homeIndex = nullptr;
    QLineEdit *m_homeFileList = nullptr;
    QComboBox *m_homeEtpServer = nullptr, *m_homeLinkType = nullptr;
    QList<int> m_homeColumns;
    void refreshHomeColumns();
    // Keys
    QLineEdit *m_keyFilter = nullptr;
    QListWidget *m_keyList = nullptr, *m_shortcutList = nullptr;
    QGroupBox *m_shortcutBox = nullptr;
    QPushButton *m_shortcutAdd = nullptr, *m_shortcutEdit = nullptr, *m_shortcutRemove = nullptr;
    QKeySequenceEdit *m_hotkeyNew = nullptr, *m_hotkeyToggle = nullptr;
    QString currentCommand() const;
    QList<KeyBinding> bindingsOf(const QString &id) const;
    bool shortcutDialog(int at);
    void refreshShortcuts(bool onlyButtons = false);
    QListWidget *m_customList;
    QLineEdit *m_customCommand;
    QMap<QString, QString> m_customCommands;
    QMap<QString, int> m_contextShow;
    QGroupBox *m_contextGroup = nullptr;
    QList<QRadioButton *> m_contextRadios;
    QList<CommandInfo> m_commands;
    QMap<QString, QString> m_keys;  // what the user changed, like Options::shortcuts
    // Indexes
    QLabel *m_status;
};
