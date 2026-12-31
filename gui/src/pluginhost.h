#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;
class QWidget;

// Everything plug-in DLLs (decision 0005). They run in a process of their own, `everywhere --plugin-host`, which loads
// only the DLLs the user turned on, answers the host functions they ask for, and reports each one on its standard
// output as a line of JSON. Windows only.
namespace Plugins {

// A DLL found in one of the plug-in folders.
struct Found {
    QString path, fileName, sha256;
    bool on = false;
    QString key() const { return fileName + QLatin1Char('|') + sha256; }
};

// What the host said about a plug-in it was asked to load.
struct Loaded {
    QString path, name, description, author, version, link, error;
    QStringList missing;  // host functions it asked for that Everywhere does not have
    bool loaded = false;
};

// An Options page a running plug-in adds (shown by Settings for selected plug-in).
struct PageInfo {
    int id = -1;
    QString plugin, name;  // the DLL's path, the page's title
};

// The folders plug-ins are taken from: <program folder>/Plugins (written only by an administrator when installed) and
// Plugins beside the settings file (the user's own).
QStringList folders();
// The settings file plug-ins keep their settings in (Everything's Plugins.ini, one section per DLL).
QString settingsFile();
// Every DLL in the folders, marked on when `on` holds its name and hash (Found::key).
QList<Found> discover(const QStringList &on);

// The host process's own main: loads `dlls`, reports them, runs them until its standard input closes or says "stop".
int runHost(const QStringList &dlls, const QString &settings);

// The window's side: starts the host with the DLLs that are on, reads what it reports, stops it.
class Manager : public QObject {
    Q_OBJECT
public:
    explicit Manager(QObject *parent = nullptr);
    ~Manager() override;
    static Manager *instance();

    // Starts the host for these settings (plug-ins on at all, and which), or stops it when none should run. `-safe-mode`
    // runs none.
    void apply(bool enabled, const QStringList &on);
    // The backend pipe the host searches through (the `db_*` host functions).
    void setSocket(const QString &socket) { m_socket = socket; }
    void stop();
    bool running() const;
    const QList<Loaded> &loaded() const { return m_loaded; }
    // For the window test: waits until the host has reported every plug-in, or exited.
    bool waitReady(int ms);
    // The pages the running plug-ins add.
    QList<PageInfo> pages();
    // A command for the host's pages ("load 0 ...", see pluginhost.cpp) and its answer; empty when there is none in `ms`.
    // Events are handled while waiting, so the host can make windows inside this process's.
    QJsonObject request(const QString &command, int ms = 10000);

signals:
    void changed();
    // A plug-in's page says something changed (it enabled the Options window's Apply).
    void pageApplyEnabled();

private:
    void read();
    qint64 m_sequence = 0;
    QHash<qint64, QJsonObject> m_replies;
    QProcess *m_process = nullptr;
    QList<Loaded> m_loaded;
    QString m_socket;
    QStringList m_running;  // the DLLs the current host was given
    bool m_ready = false;
    QByteArray m_buffer;
};

// Shows a plug-in's own Options page in a dialog of its own, with OK, Cancel and Apply; true when it was shown.
bool showPage(QWidget *parent, const PageInfo &page);

}  // namespace Plugins
