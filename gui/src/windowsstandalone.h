#pragma once

#include <QProcess>
#include <QStringList>
#include <functional>

namespace WindowsStandalone {
#ifdef Q_OS_WIN
inline constexpr bool enabled = true;
#else
inline constexpr bool enabled = false;
#endif

// -app-data (1) or -no-app-data (0) for this run: settings and data in %APPDATA% or beside the program, whatever the
// portable-settings file says. -1 leaves it to that file.
void setSettingsPlace(int place);
bool portableSettings(const QString &executableDirectory);
void configureSettings(const QString &executableDirectory);
/// The program's folder and %APPDATA%; a test names folders of its own ("everywhereProgramFolder", "everywhereAppData").
QString programFolder();
QString appDataFolder();
QString localAppDataFolder();  // a test names its own with "everywhereLocalAppData"
/// Options > General "Store settings and data in %APPDATA%": the settings folder is copied to the program's folder (with
/// portable-settings beside the program) or back to %APPDATA%. The next start uses it.
bool setPortableSettings(const QString &executableDirectory, bool portable, QString *error);
bool runningUnderWine();
bool ownsSocket(const QString &socket);

enum class Mode { Manual, Service, Helper, Administrator };
Mode installedMode();
/// Writes the indexing-mode file the next start reads, so the mode can also be chosen from the app.
bool writeIndexingMode(Mode mode);
/// Whether the EverywhereIndex service is registered with the Service Control Manager.
bool serviceInstalled();
/// Whether the EverywhereIndex service is registered and running.
bool serviceRunning();
/// Installs and starts the EverywhereIndex service from this folder, asking Windows for elevation.
bool installService(QString *error);
/// Stops and unregisters the EverywhereIndex service, asking Windows for elevation.
bool uninstallService(QString *error);
/// -start-service / -stop-service: starts or stops the EverywhereIndex service and waits until it has. Denied when this
/// account may not (an administrator's right), so the caller can ask Windows for elevation.
enum class ControlResult { Done, Denied, Failed };
ControlResult controlService(bool start, QString *error);
/// Runs this program elevated with these arguments, waits for it and returns its exit code (-1 when it did not run).
int runElevatedAndWait(const QStringList &arguments, QString *error);
bool isElevated();
bool elevate(const QString &exe, const QStringList &arguments, bool hidden, QString *error, quint32 *pid = nullptr);

class Backend {
public:
    Backend();
    ~Backend();
    const QString &socket() const { return m_socket; }
    bool start(Mode mode, const QString &folder, QString *error);
    /// Starts it without waiting: `done` is called once, when it has loaded the database or could not start (with the
    /// reason). Until then the window's requests are held (`ev::Client::setHeld`). `start` and `stop` end the wait.
    void begin(Mode mode, const QString &folder, std::function<void(const QString &error)> done);
    /// Stops the indexing process this window owns.
    void stop();
    /// Told of a drive or folder that could not be read, once the process runs.
    std::function<void(const QString &)> unread;

private:
    void readErrors();
    bool launch(Mode mode, const QString &folder, QString *error);
    bool saidReady();
    QString whyNot() const;
    void look();
    void finish(const QString &error);
    std::function<void(const QString &)> m_done;
    QString m_socket;
    bool m_ready = false;
    QProcess m_process;
};
}
