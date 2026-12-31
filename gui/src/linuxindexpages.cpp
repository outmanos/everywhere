#include "i18n.h"
#include "indexpages.h"
#include "tooltips.h"
#include "spoken.h"
#include <QCheckBox>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <memory>

namespace IndexPages {
namespace {
QString valueText(const QJsonValue &value) {
    if (value.isUndefined() || value.isNull()) return QStringLiteral("default");
    if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) return QString::number(value.toInt());
    return value.toString();
}
QJsonValue jsonValue(const QString &option, const QString &value) {
    if (option == QLatin1String("include") || option == QLatin1String("monitor")) return value == QLatin1String("true");
    if (option == QLatin1String("rescan-seconds")) return value.toInt();
    return value;
}

// A page that scrolls down, and says how wide it must be not to scroll sideways, for Options to open so wide.
class PageScroll : public QScrollArea {
public:
    PageScroll() { setFrameShape(QFrame::NoFrame); setWidgetResizable(true); }
    QSize minimumSizeHint() const override {
        const int page = widget() ? widget()->minimumSizeHint().width() : 0;
        return QScrollArea::minimumSizeHint().expandedTo(QSize(page + verticalScrollBar()->sizeHint().width(), 0));
    }
};

// A page that edits the settings of mounts, staged as the assignments `es -set-index-settings` takes.
class MountsPage : public QWidget {
public:
    explicit MountsPage(const FilesystemSettings &settings) : m_baseline(settings.values), m_inventory(settings.mounts) {}
    virtual QStringList changes() const { return assignments(m_edits); }
    virtual void refreshVolumes() = 0;
    virtual void reset() = 0;
    virtual void applied() {
        QJsonObject volumes = m_baseline.value(QStringLiteral("volumes")).toObject();
        for (auto it = m_edits.cbegin(); it != m_edits.cend(); ++it) {
            const QString key = it.key().mid(7); const int split = key.lastIndexOf(QLatin1Char(':'));
            const QString point = key.left(split), option = key.mid(split + 1); QJsonObject values = volumes.value(point).toObject();
            if (it.value() == QLatin1String("default")) values.remove(option); else values.insert(option, jsonValue(option, it.value()));
            volumes.insert(point, values);
        }
        m_baseline.insert(QStringLiteral("volumes"), volumes); m_edits.clear();
    }
protected:
    static QString volumeKey(const QString &point, const QString &option) { return QStringLiteral("volume:") + point + QLatin1Char(':') + option; }
    static QStringList assignments(const QMap<QString, QString> &changed) {
        QStringList out; for (auto it = changed.cbegin(); it != changed.cend(); ++it) out << it.key() + QLatin1Char('=') + it.value();
        return out;
    }
    QJsonObject saved(const QString &point) const { return m_baseline.value(QStringLiteral("volumes")).toObject().value(point).toObject(); }
    // What is set for the mount, staged edits included; "default" for nothing.
    QString value(const QString &point, const QString &option) const { return m_edits.value(volumeKey(point, option), valueText(saved(point).value(option))); }
    void stage(const QString &point, const QString &option, const QString &value) {
        const QString key = volumeKey(point, option);
        if (valueText(saved(point).value(option)) == value) m_edits.remove(key); else m_edits.insert(key, value);
    }
    void stageDefaults(const QString &point) {
        const QJsonObject original = saved(point);
        for (const QString &option : original.keys()) stage(point, option, QStringLiteral("default"));
    }
    QJsonObject m_baseline;
    QMap<QString, QString> m_edits;
    QMap<QString, QStringList> m_inventory;
};

class FilesystemPage : public MountsPage {
public:
    FilesystemPage(const QString &kind, const Actions &actions, const FilesystemSettings &settings)
        : MountsPage(settings), m_kind(kind), m_actions(actions) {
        setObjectName(QStringLiteral("filesystemPage-") + kind);
        auto *box = new QVBoxLayout(this);
        auto *defaults = new QGroupBox(I18n::text("Filesystem defaults"));
        auto *form = new QFormLayout(defaults);
        m_include = new QCheckBox(I18n::text("&Include in database"));
        m_monitor = new QCheckBox(I18n::text("&Monitor changes"));
        m_include->setObjectName(QStringLiteral("filesystemInclude")); m_monitor->setObjectName(QStringLiteral("filesystemMonitor"));
        m_scan = new QComboBox;
        m_scan->setObjectName(QStringLiteral("filesystemScan"));
        m_scan->addItem(I18n::text("Automatic"), QStringLiteral("auto"));
        m_scan->addItem(I18n::text("Directory scan"), QStringLiteral("walk"));
        m_seconds = new QSpinBox;
        m_seconds->setObjectName(QStringLiteral("filesystemSeconds"));
        m_seconds->setRange(0, 86400); m_seconds->setSpecialValueText(I18n::text("Never")); m_seconds->setSuffix(QStringLiteral(" seconds"));
        const QJsonObject values = settings.values.value(kind).toObject();
        m_include->setChecked(values.value(QStringLiteral("include")).toBool());
        m_monitor->setChecked(values.value(QStringLiteral("monitor")).toBool());
        m_scan->setCurrentIndex(m_scan->findData(values.value(QStringLiteral("scan-method")).toString()));
        m_seconds->setValue(values.value(QStringLiteral("rescan-seconds")).toInt());
        m_include->setProperty("filesystemDefault", true); m_monitor->setProperty("filesystemDefault", true);
        m_scan->setProperty("filesystemDefault", 0); m_seconds->setProperty("filesystemDefault", kind == QLatin1String("zfs") ? 300 : 0);
        form->addRow(m_include); form->addRow(m_monitor);
        form->addRow(I18n::text("&Scan method:"), m_scan);
        form->addRow(I18n::text("Rescan &every:"), m_seconds);
        box->addWidget(defaults);
        const QString method = kind == QLatin1String("btrfs") || kind == QLatin1String("ext4") || kind == QLatin1String("xfs")
            ? I18n::text("Automatic uses the raw reader when available, with directory scanning as a fallback.")
            : I18n::text("Automatic and Directory scan both read the mounted filesystem through the kernel.");
        auto *methodLabel = new QLabel(method); methodLabel->setWordWrap(true); box->addWidget(methodLabel);
        m_volumes = new QListWidget;
        m_volumes->setMinimumHeight(70); m_volumes->setMaximumHeight(140);
        m_volumes->setObjectName(QStringLiteral("filesystemVolumes-") + kind);
        const QStringList names = settings.mounts.contains(kind) ? settings.mounts.value(kind) : mountedVolumes(kind);
        const QStringList points = settings.mounts.contains(kind) ? settings.mounts.value(kind) : mountPoints(kind);
        for (int i = 0; i < points.size(); ++i) {
            auto *item = new QListWidgetItem(names.value(i), m_volumes); item->setData(Qt::UserRole, points[i]);
        }
        auto *volumeLabel = new QLabel(kind == QLatin1String("zfs") ? I18n::text("&Local ZFS datasets:") : I18n::text("&Local volumes:"));
        volumeLabel->setBuddy(m_volumes); box->addWidget(volumeLabel); box->addWidget(m_volumes, 1);
        auto *buttons = new QHBoxLayout;
        m_rescan = new QPushButton(I18n::text("Rescan N&ow"));
        auto *all = new QPushButton(I18n::text("Rescan All &Now"));
        m_rescanAll = all;
        buttons->addWidget(m_rescan); buttons->addWidget(all); buttons->addStretch(1); box->addLayout(buttons);
        auto *restart = new QPushButton(I18n::text("Restart Ser&vice"));
        restart->setObjectName(QStringLiteral("restartService")); restart->setEnabled(static_cast<bool>(actions.restartService));
        Tooltips::set(restart, I18n::text("Restart the system indexing service using saved settings and discover mount changes. Requires administrator authorization. Pending edits remain unapplied."), QStringLiteral("options/filesystem/%1/restart").arg(kind));
        if (actions.restartService) connect(restart, &QPushButton::clicked, restart, actions.restartService);
        buttons->insertWidget(2, restart);
        m_selected = new QGroupBox(I18n::text("Settings for the selected volume"));
        auto *volumeForm = new QFormLayout(m_selected);
        auto choices = [](const QString &name) {
            auto *combo = new QComboBox; combo->setObjectName(name);
            combo->addItem(I18n::text("(Use filesystem default)"), QStringLiteral("default"));
            combo->addItem(I18n::text("Enabled"), QStringLiteral("true")); combo->addItem(I18n::text("Disabled"), QStringLiteral("false"));
            return combo;
        };
        m_volumeInclude = choices(QStringLiteral("volumeInclude")); m_volumeMonitor = choices(QStringLiteral("volumeMonitor"));
        m_volumeScan = new QComboBox; m_volumeScan->setObjectName(QStringLiteral("volumeScan"));
        m_volumeScan->addItem(I18n::text("(Use filesystem default)"), QStringLiteral("default"));
        m_volumeScan->addItem(I18n::text("Automatic"), QStringLiteral("auto")); m_volumeScan->addItem(I18n::text("Directory scan"), QStringLiteral("walk"));
        m_volumeInterval = new QComboBox; m_volumeInterval->setObjectName(QStringLiteral("volumeInterval"));
        m_volumeInterval->addItem(I18n::text("(Use filesystem default)")); m_volumeInterval->addItem(I18n::text("Custom"));
        m_volumeSeconds = new QSpinBox; m_volumeSeconds->setObjectName(QStringLiteral("volumeSeconds"));
        m_volumeSeconds->setRange(0, 86400); m_volumeSeconds->setSpecialValueText(I18n::text("Never")); m_volumeSeconds->setSuffix(QStringLiteral(" seconds"));
        auto *intervalRow = new QHBoxLayout; intervalRow->addWidget(m_volumeInterval); intervalRow->addWidget(m_volumeSeconds);
        volumeForm->addRow(I18n::text("Include in &database:"), m_volumeInclude);
        volumeForm->addRow(I18n::text("Monitor &changes:"), m_volumeMonitor);
        volumeForm->addRow(I18n::text("Scan met&hod:"), m_volumeScan);
        auto *intervalLabel = new QLabel(I18n::text("Rescan in&terval:")); intervalLabel->setBuddy(m_volumeInterval);
        setSpokenName(m_volumeSeconds, QStringLiteral("Rescan in&terval:"));
        volumeForm->addRow(intervalLabel, intervalRow);
        box->addWidget(m_selected);
        auto *notice = new QLabel(settings.error.isEmpty()
            ? I18n::text("Apply requires administrator authorization and restarts the indexing service. Volumes inherit the filesystem defaults unless overridden.")
            : I18n::text("Filesystem settings could not be read: %1").arg(settings.error));
        notice->setWordWrap(true); box->addWidget(notice);
        auto *cli = new QPushButton(I18n::text("Command Line..."));
        box->addWidget(cli, 0, Qt::AlignLeft);
        connect(cli, &QPushButton::clicked, this, [this] {
            QMessageBox::information(this, I18n::name("Command Line..."), QStringLiteral("View settings:\nes -index-settings\n\nSet filesystem defaults:\nsudo es -set-index-settings %1.include=yes %1.monitor=yes %1.scan-method=auto %1.rescan-seconds=%2\n\nOverride one volume:\nsudo es -set-index-settings 'volume:/mount-point:monitor=no'\n\nRemove an override:\nsudo es -set-index-settings 'volume:/mount-point:monitor=default'\n\nRescan a volume:\nes -rescan /mount-point\n\nChanges restart the indexing service.").arg(m_kind).arg(m_kind == QLatin1String("zfs") ? 300 : 0));
        });
        m_original = globalValues();
        const QList<QPair<QWidget *, QString>> help = {{m_include, QStringLiteral("Include volumes of this filesystem in the index unless a volume overrides it.")},
            {m_monitor, QStringLiteral("Attempt filesystem notifications. When monitoring is disabled or unavailable, periodic or manual rescans keep results current.")},
            {m_scan, method}, {m_seconds, QStringLiteral("Reconcile indexed volumes periodically. Zero disables periodic rescans; the maximum is one day.")},
            {m_volumeInclude, QStringLiteral("Use the filesystem inclusion default or override this mount point.")},
            {m_volumeMonitor, QStringLiteral("Use the filesystem monitoring default or override this mount point.")},
            {m_volumeScan, QStringLiteral("Use the filesystem scan method or override this mount point.")},
            {m_volumeInterval, QStringLiteral("Inherit the periodic rescan interval or set one for this mount point.")},
            {m_volumeSeconds, QStringLiteral("Periodic rescan interval for this mount point. Zero disables it.")}};
        for (int i = 0; i < help.size(); ++i) Tooltips::set(help[i].first, help[i].second, QStringLiteral("options/filesystem/%1/%2").arg(kind).arg(i));
        for (auto entry : {qMakePair(m_volumeInclude, QStringLiteral("include")), qMakePair(m_volumeMonitor, QStringLiteral("monitor")), qMakePair(m_volumeScan, QStringLiteral("scan-method"))})
            connect(entry.first, &QComboBox::currentIndexChanged, this, [this, entry] { storeOverride(entry.second, entry.first->currentData().toString()); });
        connect(m_volumeInterval, &QComboBox::currentIndexChanged, this, [this] { m_volumeSeconds->setEnabled(m_volumeInterval->currentIndex() == 1); storeInterval(); });
        connect(m_volumeSeconds, &QSpinBox::valueChanged, this, [this] { storeInterval(); });
        connect(m_volumes, &QListWidget::currentRowChanged, this, [this] { loadSelection(); });
        connect(m_rescan, &QPushButton::clicked, this, [this] { if (m_actions.rescanMount && m_volumes->currentItem()) m_actions.rescanMount(m_volumes->currentItem()->data(Qt::UserRole).toString()); });
        connect(all, &QPushButton::clicked, this, [this] {
            if (!m_actions.rescanMount) return;
            for (int i = 0; i < m_volumes->count(); ++i) { const QString point = m_volumes->item(i)->data(Qt::UserRole).toString(); if (included(point)) m_actions.rescanMount(point); }
        });
        m_available = settings.error.isEmpty() && !values.isEmpty(); defaults->setEnabled(m_available);
        setProperty("optionsResettable", m_available);
        all->setEnabled(m_actions.rescanMount && m_volumes->count() > 0);
        if (m_volumes->count()) m_volumes->setCurrentRow(0); else loadSelection();
    }

    QStringList changes() const override {
        QMap<QString, QString> changed = m_edits;
        const QJsonObject values = globalValues();
        if (m_available) for (auto it = values.begin(); it != values.end(); ++it)
            if (it.value() != m_original.value(it.key())) changed.insert(m_kind + QLatin1Char('.') + it.key(), valueText(it.value()));
        return assignments(changed);
    }
    void refreshVolumes() override {
        const QString selected = m_volumes->currentItem() ? m_volumes->currentItem()->data(Qt::UserRole).toString() : QString();
        const QStringList names = m_inventory.contains(m_kind) ? m_inventory.value(m_kind) : mountedVolumes(m_kind);
        const QStringList points = m_inventory.contains(m_kind) ? m_inventory.value(m_kind) : mountPoints(m_kind);
        {
            const QSignalBlocker blocked(m_volumes);
            m_volumes->clear(); int selection = 0;
            for (int i = 0; i < points.size(); ++i) {
                auto *item = new QListWidgetItem(names.value(i), m_volumes); item->setData(Qt::UserRole, points[i]);
                if (points[i] == selected) selection = i;
            }
            if (m_volumes->count()) m_volumes->setCurrentRow(selection);
        }
        loadSelection();
    }
    void reset() override {
        if (!m_available) return;
        m_include->setChecked(true); m_monitor->setChecked(true); m_scan->setCurrentIndex(0); m_seconds->setValue(m_kind == QLatin1String("zfs") ? 300 : 0);
        m_edits.clear();
        for (int i = 0; i < m_volumes->count(); ++i) stageDefaults(m_volumes->item(i)->data(Qt::UserRole).toString());
        loadSelection();
    }
    void applied() override {
        MountsPage::applied();
        m_original = globalValues(); m_baseline.insert(m_kind, m_original); loadSelection();
    }
private:
    QJsonObject globalValues() const { return {{QStringLiteral("include"), m_include->isChecked()}, {QStringLiteral("monitor"), m_monitor->isChecked()}, {QStringLiteral("scan-method"), m_scan->currentData().toString()}, {QStringLiteral("rescan-seconds"), m_seconds->value()}}; }
    bool included(const QString &point) const { return saved(point).value(QStringLiteral("include")).toBool(m_original.value(QStringLiteral("include")).toBool()); }
    void storeInterval() { storeOverride(QStringLiteral("rescan-seconds"), m_volumeInterval->currentIndex() == 0 ? QStringLiteral("default") : QString::number(m_volumeSeconds->value())); }
    void storeOverride(const QString &option, const QString &value) {
        if (m_loading || !m_available || !m_volumes->currentItem()) return;
        stage(m_volumes->currentItem()->data(Qt::UserRole).toString(), option, value);
    }
    void loadSelection() {
        m_loading = true;
        const QString point = m_volumes->currentItem() ? m_volumes->currentItem()->data(Qt::UserRole).toString() : QString();
        m_selected->setEnabled(m_available && !point.isEmpty()); m_rescan->setEnabled(m_actions.rescanMount && !point.isEmpty() && included(point));
        bool anyIncluded = false;
        for (int i = 0; i < m_volumes->count(); ++i) anyIncluded |= included(m_volumes->item(i)->data(Qt::UserRole).toString());
        m_rescanAll->setEnabled(m_actions.rescanMount && anyIncluded);
        m_selected->setTitle(point.isEmpty() ? I18n::text("Settings for the selected volume") : I18n::text("Settings for %1").arg(QString(point).replace(QLatin1Char('&'), QStringLiteral("&&"))));
        for (auto entry : {qMakePair(m_volumeInclude, QStringLiteral("include")), qMakePair(m_volumeMonitor, QStringLiteral("monitor")), qMakePair(m_volumeScan, QStringLiteral("scan-method"))}) entry.first->setCurrentIndex(qMax(0, entry.first->findData(value(point, entry.second))));
        const QString interval = value(point, QStringLiteral("rescan-seconds")); m_volumeInterval->setCurrentIndex(interval == QLatin1String("default") ? 0 : 1);
        m_volumeSeconds->setValue(interval == QLatin1String("default") ? m_seconds->value() : interval.toInt()); m_volumeSeconds->setEnabled(m_volumeInterval->currentIndex() == 1);
        m_loading = false;
    }
    QString m_kind;
    QJsonObject m_original;
    Actions m_actions;
    bool m_loading = false, m_available = false;
    QCheckBox *m_include, *m_monitor;
    QComboBox *m_scan, *m_volumeInclude, *m_volumeMonitor, *m_volumeScan, *m_volumeInterval;
    QSpinBox *m_seconds, *m_volumeSeconds;
    QListWidget *m_volumes;
    QPushButton *m_rescan, *m_rescanAll;
    QGroupBox *m_selected;
};

// Network drives: each one is left out until it is named here (docs/decisions/0019).
class NetworkPage : public MountsPage {
public:
    NetworkPage(const Actions &actions, const FilesystemSettings &settings) : MountsPage(settings), m_actions(actions) {
        setObjectName(QStringLiteral("networkPage"));
        m_available = settings.error.isEmpty() && !settings.values.isEmpty();
        auto *box = new QVBoxLayout(this);
        // Shown for what they are here: a drive is included by its own name only, and leaves the results with its mount.
        auto fixed = [](QAbstractButton *b, bool on) { b->setChecked(on); b->setEnabled(false); return b; };
        box->addWidget(fixed(new QCheckBox(I18n::text("Automaticall&y include new mapped network drives")), false));
        box->addWidget(fixed(new QCheckBox(I18n::text("Automatically remo&ve offline mapped network drives")), true));
        m_volumes = new QListWidget; m_volumes->setObjectName(QStringLiteral("networkVolumes"));
        m_volumes->setMinimumHeight(70);
        auto *label = new QLabel(I18n::text("Mapped networ&k drives:")); label->setBuddy(m_volumes); box->addWidget(label);
        auto *middle = new QHBoxLayout; middle->addWidget(m_volumes, 1);
        auto *column = new QVBoxLayout;
        m_remove = new QPushButton(I18n::text("&Remove")); m_rescan = new QPushButton(I18n::text("Rescan N&ow"));
        auto *all = new QPushButton(I18n::text("Rescan All &Now")); all->setEnabled(static_cast<bool>(actions.rescanAll));
        for (QPushButton *b : {m_remove, m_rescan, all}) column->addWidget(b);
        column->addStretch(1); middle->addLayout(column); box->addLayout(middle, 1);
        m_include = new QCheckBox(I18n::text("&Include in database")); m_include->setObjectName(QStringLiteral("networkInclude"));
        box->addWidget(m_include);
        auto row = [](QLayout *into, const QString &text, QWidget *field, const QString &after = QString()) {
            auto *line = new QHBoxLayout; auto *name = new QLabel(text); name->setBuddy(field);
            line->addWidget(name); line->addWidget(field); if (!after.isEmpty()) line->addWidget(new QLabel(after));
            if (!qobject_cast<QLineEdit *>(field)) line->addStretch(1);
            static_cast<QBoxLayout *>(into)->addLayout(line);
        };
        m_readAs = new QLineEdit; m_readAs->setObjectName(QStringLiteral("networkReadAs"));
        m_readAs->setPlaceholderText(I18n::text("the service's own account"));
        row(box, I18n::text("Read &as:"), m_readAs);
        Tooltips::set(m_readAs, I18n::text("The account this drive is read as. Its files are then shown to that account and root only. Empty: the service reads it, and the permissions the drive shows decide who sees what."), QStringLiteral("options/network/readAs"));
        auto *only = new QLineEdit; only->setEnabled(false); row(box, I18n::text("Inclu&de only:"), only);
        auto *group = new QGroupBox(I18n::text("Settings for the volume")); auto *in = new QVBoxLayout(group);
        in->addWidget(fixed(new QCheckBox(I18n::text("Attempt to &monitor changes")), false));
        auto *buffer = new QSpinBox; buffer->setRange(0, 64); buffer->setValue(64); buffer->setEnabled(false);
        row(in, I18n::text("Buffer si&ze:"), buffer, I18n::text("KB"));
        in->addWidget(fixed(new QCheckBox(I18n::text("Rescan on full &buffer")), false));
        in->addWidget(fixed(new QCheckBox(I18n::text("&Fast rescan")), false));
        in->addWidget(fixed(new QRadioButton(I18n::text("Res&can")), false));
        m_every = new QRadioButton(I18n::text("Rescan &every")); m_every->setChecked(true);
        m_minutes = new QSpinBox; m_minutes->setObjectName(QStringLiteral("networkMinutes"));
        setSpokenName(m_minutes, QStringLiteral("Rescan &every"));
        m_minutes->setRange(5, 1440); m_minutes->setSuffix(I18n::text(" minutes"));
        auto *every = new QHBoxLayout; every->addWidget(m_every); every->addWidget(m_minutes); every->addStretch(1); in->addLayout(every);
        in->addWidget(fixed(new QRadioButton(I18n::text("Never re&scan")), false));
        box->addWidget(group);
        auto *notice = new QLabel(settings.error.isEmpty()
            ? I18n::text("Apply requires administrator authorization and restarts the indexing service. A server does not report changes, so a drive is read again at the interval set. Contents and properties are not searched on network drives.")
            : I18n::text("Filesystem settings could not be read: %1").arg(settings.error));
        notice->setWordWrap(true); box->addWidget(notice);
        connect(m_volumes, &QListWidget::currentRowChanged, this, [this] { loadSelection(); });
        // Left out is how a drive starts, so nothing is kept in the file for it.
        connect(m_include, &QCheckBox::toggled, this, [this](bool on) { edit(QStringLiteral("include"), on ? QStringLiteral("true") : QStringLiteral("default")); });
        connect(m_readAs, &QLineEdit::textChanged, this, [this](const QString &text) { edit(QStringLiteral("read-as"), text.trimmed().isEmpty() ? QStringLiteral("default") : text.trimmed()); });
        connect(m_minutes, &QSpinBox::valueChanged, this, [this](int minutes) { edit(QStringLiteral("rescan-seconds"), minutes == Hourly ? QStringLiteral("default") : QString::number(minutes * 60)); });
        connect(m_remove, &QPushButton::clicked, this, [this] { m_edits.removeIf([this](auto it) { return it.key().startsWith(volumeKey(current(), QString())); }); stageDefaults(current()); loadSelection(); });
        connect(m_rescan, &QPushButton::clicked, this, [this] { if (m_actions.rescanMount) m_actions.rescanMount(current()); });
        connect(all, &QPushButton::clicked, this, [this] { if (m_actions.rescanAll) m_actions.rescanAll(); });
        setProperty("optionsResettable", m_available);
        refreshVolumes();
    }
    // The drives mounted now, and those that have settings while they are not.
    void refreshVolumes() override {
        const QString kind = QStringLiteral("network"), selected = current();
        const bool given = m_inventory.contains(kind);
        const QStringList points = given ? m_inventory.value(kind) : mountPoints(kind), names = given ? points : mountedVolumes(kind);
        const QStringList all = given ? points : mountPoints(QStringLiteral("*"));
        {
            const QSignalBlocker blocked(m_volumes);
            m_volumes->clear();
            auto add = [&](const QString &name, const QString &point, bool mounted) {
                auto *item = new QListWidgetItem(name, m_volumes); item->setData(Qt::UserRole, point); item->setData(Qt::UserRole + 1, mounted);
                if (point == selected) m_volumes->setCurrentItem(item);
            };
            for (int i = 0; i < points.size(); ++i) add(names.value(i), points[i], true);
            const QJsonObject volumes = m_baseline.value(QStringLiteral("volumes")).toObject();
            for (auto it = volumes.begin(); it != volumes.end(); ++it) {
                const QJsonObject values = it.value().toObject();
                if (!all.contains(it.key()) && (values.value(QStringLiteral("include")).toBool() || values.contains(QStringLiteral("read-as"))))
                    add(I18n::text("%1   (not mounted)").arg(it.key()), it.key(), false);
            }
            if (!m_volumes->currentItem() && m_volumes->count()) m_volumes->setCurrentRow(0);
        }
        loadSelection();
    }
    void reset() override {
        if (!m_available) return;
        m_edits.clear();
        for (int i = 0; i < m_volumes->count(); ++i) stageDefaults(m_volumes->item(i)->data(Qt::UserRole).toString());
        loadSelection();
    }
    void applied() override { MountsPage::applied(); refreshVolumes(); }
private:
    static constexpr int Hourly = 60;
    QString current() const { return m_volumes->currentItem() ? m_volumes->currentItem()->data(Qt::UserRole).toString() : QString(); }
    void edit(const QString &option, const QString &value) {
        if (m_loading || !m_available || current().isEmpty()) return;
        stage(current(), option, value);
        m_remove->setEnabled(true);
    }
    void loadSelection() {
        m_loading = true;
        const QString point = current(), as = value(point, QStringLiteral("read-as")), seconds = value(point, QStringLiteral("rescan-seconds"));
        const bool on = m_available && !point.isEmpty();
        for (QWidget *w : QList<QWidget *>{m_include, m_readAs, m_every, m_minutes}) w->setEnabled(on);
        m_include->setChecked(value(point, QStringLiteral("include")) == QLatin1String("true"));
        m_readAs->setText(as == QLatin1String("default") ? QString() : as);
        m_minutes->setValue(seconds == QLatin1String("default") ? Hourly : seconds.toInt() / 60);
        m_remove->setEnabled(on && !saved(point).isEmpty());
        m_rescan->setEnabled(on && m_actions.rescanMount && saved(point).value(QStringLiteral("include")).toBool() && m_volumes->currentItem()->data(Qt::UserRole + 1).toBool());
        m_loading = false;
    }
    Actions m_actions;
    bool m_loading = false, m_available = false;
    QListWidget *m_volumes;
    QPushButton *m_remove, *m_rescan;
    QCheckBox *m_include;
    QLineEdit *m_readAs;
    QRadioButton *m_every;
    QSpinBox *m_minutes;
};
}

// `es` next to this program, then on the PATH, then where the installer puts it by default.
static QString esProgram() {
    QString found = QStandardPaths::findExecutable(QStringLiteral("es"), {QCoreApplication::applicationDirPath()});
    if (found.isEmpty()) found = QStandardPaths::findExecutable(QStringLiteral("es"));
    return found.isEmpty() ? QStringLiteral("/usr/local/bin/es") : found;
}

FilesystemSettings readFilesystemSettings() {
    FilesystemSettings result;
#ifdef Q_OS_LINUX
    QProcess process; process.start(esProgram(), {QStringLiteral("-index-settings"), QStringLiteral("-json")});
    if (!process.waitForFinished(5000)) { process.kill(); process.waitForFinished(); result.error = QStringLiteral("The settings command did not finish."); return result; }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) { result.error = QString::fromUtf8(process.readAllStandardError()).left(4096).trimmed(); return result; }
    QJsonParseError error; result.values = QJsonDocument::fromJson(process.readAllStandardOutput(), &error).object();
    if (error.error != QJsonParseError::NoError || result.values.isEmpty()) result.error = QStringLiteral("The settings command returned invalid data.");
#else
    result.error = QStringLiteral("The indexing backend does not support these settings on this platform.");
#endif
    return result;
}
QWidget *linuxFilesystem(const QString &kind, const Actions &a, const FilesystemSettings &settings) {
    auto *scroll = new PageScroll;
    auto *page = new FilesystemPage(kind, a, settings);
    scroll->setWidget(page); scroll->setProperty("optionsResettable", page->property("optionsResettable")); return scroll;
}
QWidget *linuxNetwork(const Actions &a, const FilesystemSettings &settings) {
    auto *scroll = new PageScroll;
    auto *page = new NetworkPage(a, settings);
    scroll->setWidget(withHelp(page, QStringLiteral("network"))); scroll->setProperty("optionsResettable", page->property("optionsResettable")); return scroll;
}
QStringList filesystemChanges(QWidget *root) { QStringList out; for (QWidget *w : root->findChildren<QWidget *>()) if (auto *page = dynamic_cast<MountsPage *>(w)) out << page->changes(); return out; }
bool resetFilesystemPage(QWidget *page) {
    if (auto *filesystem = dynamic_cast<MountsPage *>(page)) { filesystem->reset(); return true; }
    for (QWidget *child : page->findChildren<QWidget *>()) if (auto *filesystem = dynamic_cast<MountsPage *>(child)) { filesystem->reset(); return true; }
    return false;
}
void acceptFilesystemChanges(QWidget *root) { for (QWidget *w : root->findChildren<QWidget *>()) if (auto *page = dynamic_cast<MountsPage *>(w)) page->applied(); }
void refreshFilesystemVolumes(QWidget *root) { for (QWidget *w : root->findChildren<QWidget *>()) if (auto *page = dynamic_cast<MountsPage *>(w)) page->refreshVolumes(); }
// The program pkexec runs as root must be one no other account can have replaced: root's own, in a folder that is root's
// and that nobody else can write to. The `es` beside a development build, or one in the user's own bin folder, is not.
static bool rootsAlone(const QString &path) {
    const QFileInfo file(QFileInfo(path).canonicalFilePath());
    const QFileInfo folder(file.absolutePath());
    const auto others = QFileDevice::WriteGroup | QFileDevice::WriteOther;
    return file.isFile() && file.ownerId() == 0 && !(file.permissions() & others) && folder.ownerId() == 0 &&
           !(folder.permissions() & others);
}
static QString trustedAdministratorEs() {
    for (const QString &candidate : {esProgram(), QStringLiteral("/usr/bin/es"), QStringLiteral("/usr/local/bin/es")})
        if (rootsAlone(candidate)) return QFileInfo(candidate).canonicalFilePath();
    return {};
}
static bool administratorCommand(const QStringList &command, const QString &title, const QString &message, QWidget *parent,
                                 const QByteArray &input = QByteArray()) {
    auto owned = std::make_unique<QProcess>();
    QProcess &process = *owned;
    QProgressDialog progress(message, QString(), 0, 0, parent);
    progress.setCancelButton(nullptr); progress.setWindowModality(Qt::WindowModal); progress.setMinimumDuration(0);
    // The window test names a program to run in place of pkexec, to see the command the administrator would run.
    const bool testing = qEnvironmentVariableIsSet("EVERYWHERE_TEST_ADMIN_COMMAND");
    const QString es = testing ? esProgram() : trustedAdministratorEs();
    if (es.isEmpty()) {
        QMessageBox::warning(parent, title, I18n::text("This is done only with an es that belongs to root and that no other account can change. Install it with packaging/linux/install.sh."));
        return false;
    }
    QStringList arguments = {es}; arguments << command;
    process.start(qEnvironmentVariable("EVERYWHERE_TEST_ADMIN_COMMAND", QStringLiteral("/usr/bin/pkexec")), arguments);
    if (process.waitForStarted(3000)) {
        process.write(input);
        process.closeWriteChannel();
    }
    while (process.state() != QProcess::NotRunning) {
        // Closed with Esc or its close button, the dialog comes again: the command goes on, and there is nothing to stop it
        // with. Without it `parent` could be closed, which would delete the dialog here. (The button only says `canceled`.)
        QEventLoop wait;
        QObject::connect(&process, &QProcess::finished, &wait, &QEventLoop::quit);
        QObject::connect(&progress, &QDialog::finished, &wait, &QEventLoop::quit);
        QObject::connect(&progress, &QProgressDialog::canceled, &wait, &QEventLoop::quit);
        progress.show();
        if (wait.exec() != 0) {
            // The program is ending, and the command may still wait for a password: it is left to itself (its object is not
            // deleted, which would kill it).
            owned.release();
            return false;
        }
    }
    progress.hide();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || process.error() == QProcess::FailedToStart) {
        QMessageBox::warning(parent, title, (I18n::text("The operation did not complete.") + QStringLiteral("\n%1")).arg(QString::fromUtf8(process.readAllStandardError()).left(4096).trimmed())); return false;
    }
    return true;
}
bool applyFilesystemChanges(const QStringList &changes, QWidget *parent) {
    if (changes.isEmpty()) return true;
    QStringList command = {QStringLiteral("-set-index-settings")}; command << changes;
    return administratorCommand(command, QStringLiteral("Filesystem settings"), QStringLiteral("Applying filesystem settings and restarting the indexing service..."), parent);
}
bool applyServerSettings(const QString &prefix, const QString &lines, QWidget *parent) {
    return administratorCommand({QStringLiteral("-set-server-settings"), prefix}, I18n::text("Servers"),
                                I18n::text("Applying server settings and restarting the indexing service..."), parent, lines.toUtf8());
}
bool applyExcludeSettings(const QStringList &keys, const QString &lines, QWidget *parent) {
    QStringList command = {QStringLiteral("-set-exclude-settings")};
    command << keys;
    return administratorCommand(command, I18n::text("Exclude"), I18n::text("Applying the exclusion settings and restarting the indexing service..."), parent,
                                lines.toUtf8());
}
bool applyStoreSettings(const QStringList &keys, const QString &lines, QWidget *parent) {
    QStringList command = {QStringLiteral("-set-store-settings")};
    command << keys;
    return administratorCommand(command, I18n::text("Indexes"), I18n::text("Applying the index settings and restarting the indexing service..."), parent,
                                lines.toUtf8());
}
bool restartService(QWidget *parent) {
    return administratorCommand({QStringLiteral("-restart-service")}, I18n::text("Restart Service"), I18n::text("Restarting the indexing service..."), parent);
}
}
