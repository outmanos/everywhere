#include "windowsstandalone.h"

#include <QElapsedTimer>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QLibrary>
#include <QSettings>
#include <QTimer>
#include <QUuid>
#include <functional>
#include <utility>

#include "i18n.h"
#include "protocol.h"

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#include <winsvc.h>
#endif

namespace WindowsStandalone {
namespace {
constexpr QLatin1String Prefix("everywhere-standalone-");
}

namespace {
int s_settingsPlace = -1;
}

void setSettingsPlace(int place) { s_settingsPlace = place; }

bool portableSettings(const QString &executableDirectory) {
    if (s_settingsPlace >= 0) return s_settingsPlace == 0;
    return QFileInfo(QDir(executableDirectory).filePath(QStringLiteral("portable-settings"))).isFile();
}

void configureSettings(const QString &executableDirectory) {
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString directory = portableSettings(executableDirectory) ? executableDirectory : qEnvironmentVariable("APPDATA");
    if (!directory.isEmpty()) QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory);
}

QString programFolder() {
    const QString test = qApp ? qApp->property("everywhereProgramFolder").toString() : QString();
    return test.isEmpty() ? QCoreApplication::applicationDirPath() : test;
}

QString appDataFolder() {
    const QString test = qApp ? qApp->property("everywhereAppData").toString() : QString();
    return test.isEmpty() ? QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA")) : test;
}

QString localAppDataFolder() {
    const QString test = qApp ? qApp->property("everywhereLocalAppData").toString() : QString();
    return test.isEmpty() ? QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) : test;
}

bool setPortableSettings(const QString &executableDirectory, bool portable, QString *error) {
    // A window test moves only settings of its own, never the user's.
    if (qApp && qApp->property("isolatedGuiTest").toBool() && qApp->property("everywhereProgramFolder").toString().isEmpty()) {
        if (error) *error = QStringLiteral("A test has no program folder of its own.");
        return false;
    }
    const QString marker = QDir(executableDirectory).filePath(QStringLiteral("portable-settings"));
    const QString inProgram = QDir(executableDirectory).filePath(QStringLiteral("Everywhere"));
    const QString settings = QDir(appDataFolder()).filePath(QStringLiteral("Everywhere"));
    const QString data = QDir(localAppDataFolder()).filePath(QStringLiteral("Everywhere"));
    // The settings are the .ini files and es's switches; the rest is data (the index, journal, run history, properties
    // and the backend's config file).
    auto isSetting = [](const QFileInfo &entry) {
        return entry.suffix().compare(QLatin1String("ini"), Qt::CaseInsensitive) == 0 || entry.fileName().compare(QLatin1String("es-settings.txt"), Qt::CaseInsensitive) == 0;
    };
    bool ok = true;
    // Every file of a folder, sub folders too, that `take` wants; what is there already is replaced.
    std::function<void(const QString &, const QString &, const std::function<bool(const QFileInfo &)> &)> copy =
        [&](const QString &source, const QString &target, const std::function<bool(const QFileInfo &)> &take) {
            if (!QFileInfo(source).isDir()) return;
            QDir().mkpath(target);
            for (const QFileInfo &entry : QDir(source).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
                const QString destination = QDir(target).filePath(entry.fileName());
                if (entry.isDir()) {
                    copy(entry.filePath(), destination, [](const QFileInfo &) { return true; });
                    continue;
                }
                if (!take(entry)) continue;
                QFile::remove(destination);
                ok &= QFile::copy(entry.filePath(), destination);
            }
        };
    if (portable) {
        copy(settings, inProgram, isSetting);
        if (QDir::cleanPath(data) != QDir::cleanPath(inProgram)) copy(data, inProgram, [&](const QFileInfo &e) { return !isSetting(e); });
        QFile file(marker);
        ok &= file.open(QIODevice::WriteOnly);
    } else {
        copy(inProgram, settings, isSetting);
        copy(inProgram, data, [&](const QFileInfo &e) { return !isSetting(e); });
        if (QFile::exists(marker)) ok &= QFile::remove(marker);
    }
    if (!ok && error)
        *error = I18n::text("The settings could not be stored in %1.").arg(QDir::toNativeSeparators(portable ? executableDirectory : settings));
    return ok;
}

bool runningUnderWine() {
    static const bool wine = enabled && QLibrary::resolve(QStringLiteral("ntdll"), "wine_get_version");
    return wine;
}

bool ownsSocket(const QString &socket) { return enabled && socket.startsWith(Prefix); }

Mode installedMode() {
    if (!enabled) return Mode::Manual;
    QFile file(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("indexing-mode")));
    if (!file.open(QIODevice::ReadOnly)) return Mode::Manual;
    const QByteArray mode = file.read(32).trimmed();
    if (mode == "service") return Mode::Service;
    if (mode == "helper") return Mode::Helper;
    if (mode == "administrator") return Mode::Administrator;
    return Mode::Manual;
}

bool writeIndexingMode(Mode mode) {
    if (!enabled) return false;
    const char *value = mode == Mode::Service ? "service"
        : mode == Mode::Helper ? "helper"
        : mode == Mode::Administrator ? "administrator"
        : "manual";
    QFile file(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("indexing-mode")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray text(value);
    return file.write(text) == text.size();
}

bool serviceInstalled() {
#ifdef Q_OS_WIN
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    SC_HANDLE service = OpenServiceW(manager, L"EverywhereIndex", SERVICE_QUERY_STATUS);
    const bool found = service != nullptr;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return found;
#else
    return false;
#endif
}

bool serviceRunning() {
#ifdef Q_OS_WIN
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    SC_HANDLE service = OpenServiceW(manager, L"EverywhereIndex", SERVICE_QUERY_STATUS);
    bool running = false;
    if (service) {
        SERVICE_STATUS status{};
        running = QueryServiceStatus(service, &status) && status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return running;
#else
    return false;
#endif
}

#ifdef Q_OS_WIN
static bool runServiceCommand(const QString &flag, bool installing, QString *error) {
    const QString exe = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("everywhered.exe"));
    quint32 pid = 0;
    if (!elevate(exe, {flag}, true, error, &pid)) return false;
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        *error = I18n::text("Windows could not follow the administrator process (error %1).").arg(GetLastError());
        return false;
    }
    const DWORD waited = WaitForSingleObject(process, 120000);
    DWORD code = 1;
    if (waited == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    if (waited != WAIT_OBJECT_0) {
        *error = installing ? I18n::text("The Everywhere service did not finish installing in time.")
                            : I18n::text("The Everywhere service did not finish uninstalling in time.");
        return false;
    }
    if (code != 0) {
        *error = installing ? I18n::text("The Everywhere service could not be installed (error %1).").arg(code)
                            : I18n::text("The Everywhere service could not be uninstalled (error %1).").arg(code);
        return false;
    }
    return true;
}
#endif

bool installService(QString *error) {
#ifdef Q_OS_WIN
    return runServiceCommand(QStringLiteral("--install-service"), true, error);
#else
    Q_UNUSED(error);
    return false;
#endif
}

bool uninstallService(QString *error) {
#ifdef Q_OS_WIN
    return runServiceCommand(QStringLiteral("--uninstall-service"), false, error);
#else
    Q_UNUSED(error);
    return false;
#endif
}

ControlResult controlService(bool start, QString *error) {
#ifdef Q_OS_WIN
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        *error = I18n::text("Windows could not open the service manager (error %1).").arg(GetLastError());
        return ControlResult::Failed;
    }
    SC_HANDLE service = OpenServiceW(manager, L"EverywhereIndex", (start ? SERVICE_START : SERVICE_STOP) | SERVICE_QUERY_STATUS);
    if (!service) {
        const DWORD code = GetLastError();
        CloseServiceHandle(manager);
        if (code == ERROR_ACCESS_DENIED) return ControlResult::Denied;
        *error = code == ERROR_SERVICE_DOES_NOT_EXIST ? I18n::text("The Everywhere service is not installed.")
                                                      : I18n::text("Windows could not open the Everywhere service (error %1).").arg(code);
        return ControlResult::Failed;
    }
    SERVICE_STATUS status{};
    bool asked = start ? StartServiceW(service, 0, nullptr) : ControlService(service, SERVICE_CONTROL_STOP, &status);
    const DWORD code = asked ? 0 : GetLastError();
    // Already in the state asked for counts as done.
    if (!asked) asked = code == (start ? ERROR_SERVICE_ALREADY_RUNNING : ERROR_SERVICE_NOT_ACTIVE);
    const DWORD wanted = start ? SERVICE_RUNNING : SERVICE_STOPPED;
    bool reached = false;
    for (int tries = 0; asked && tries < 300 && !reached; ++tries) {
        reached = QueryServiceStatus(service, &status) && status.dwCurrentState == wanted;
        if (!reached) Sleep(100);
    }
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    if (!asked && code == ERROR_ACCESS_DENIED) return ControlResult::Denied;
    if (reached) return ControlResult::Done;
    *error = !asked ? I18n::text("Windows could not start or stop the Everywhere service (error %1).").arg(code)
                    : start ? I18n::text("The Everywhere service did not start in time.")
                            : I18n::text("The Everywhere service did not stop in time.");
    return ControlResult::Failed;
#else
    Q_UNUSED(start);
    *error = I18n::text("The Everywhere service is a Windows service.");
    return ControlResult::Failed;
#endif
}

int runElevatedAndWait(const QStringList &arguments, QString *error) {
#ifdef Q_OS_WIN
    quint32 pid = 0;
    if (!elevate(QCoreApplication::applicationFilePath(), arguments, true, error, &pid)) return -1;
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        *error = I18n::text("Windows could not follow the administrator process (error %1).").arg(GetLastError());
        return -1;
    }
    DWORD code = 1;
    if (WaitForSingleObject(process, 120000) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return static_cast<int>(code);
#else
    Q_UNUSED(arguments);
    *error = I18n::text("Windows administrator indexing is unavailable.");
    return -1;
#endif
}

bool isElevated() {
#ifdef Q_OS_WIN
    static const bool elevated = [] {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
        TOKEN_ELEVATION information = {};
        DWORD bytes = 0;
        const bool valid = GetTokenInformation(token, TokenElevation, &information, sizeof(information), &bytes);
        CloseHandle(token);
        return valid && information.TokenIsElevated;
    }();
    return elevated;
#else
    return false;
#endif
}

#ifdef Q_OS_WIN
static QString quoteArgument(const QString &argument) {
    QString result(QLatin1Char('"'));
    int slashes = 0;
    for (QChar ch : argument) {
        if (ch == QLatin1Char('\\')) {
            ++slashes;
            continue;
        }
        if (ch == QLatin1Char('"')) result += QString(slashes + 1, QLatin1Char('\\'));
        result += QString(slashes, QLatin1Char('\\'));
        result += ch;
        slashes = 0;
    }
    return result + QString(slashes * 2, QLatin1Char('\\')) + QLatin1Char('"');
}
#endif

bool elevate(const QString &exe, const QStringList &arguments, bool hidden, QString *error, quint32 *pid) {
#ifdef Q_OS_WIN
    QStringList quoted;
    for (const QString &argument : arguments) quoted.push_back(quoteArgument(argument));
    const std::wstring params = quoted.join(QLatin1Char(' ')).toStdWString();
    const std::wstring program = QDir::toNativeSeparators(exe).toStdWString();
    const std::wstring directory = QDir::toNativeSeparators(QFileInfo(exe).absolutePath()).toStdWString();
    SHELLEXECUTEINFOW launch = {};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | (pid ? SEE_MASK_NOCLOSEPROCESS : 0);
    launch.lpVerb = L"runas";
    launch.lpFile = program.c_str();
    launch.lpDirectory = directory.c_str();
    launch.lpParameters = params.c_str();
    launch.nShow = hidden ? SW_HIDE : SW_SHOWNORMAL;
    if (!ShellExecuteExW(&launch)) {
        *error = I18n::text("Windows could not start the administrator process (error %1).").arg(GetLastError());
        return false;
    }
    if (!pid) return true;
    *pid = launch.hProcess ? GetProcessId(launch.hProcess) : 0;
    if (launch.hProcess) CloseHandle(launch.hProcess);
    if (*pid) return true;
    *error = I18n::text("Windows could not identify the administrator indexing process.");
#else
    Q_UNUSED(exe);
    Q_UNUSED(arguments);
    Q_UNUSED(hidden);
    Q_UNUSED(pid);
    *error = I18n::text("Windows administrator indexing is unavailable.");
#endif
    return false;
}

Backend::Backend() : m_socket(Prefix + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    QObject::connect(&m_process, &QProcess::readyReadStandardError, &m_process, [this] { readErrors(); });
    QObject::connect(&m_process, &QProcess::readyReadStandardOutput, &m_process, [this] { look(); });
    QObject::connect(&m_process, &QProcess::stateChanged, &m_process, [this] { look(); });
}

Backend::~Backend() { stop(); }

void Backend::stop() {
    if (std::exchange(m_done, {})) ev::Client::setHeld(false);
    if (m_process.state() == QProcess::NotRunning) return;
    m_process.closeWriteChannel();
    if (m_process.waitForFinished(500)) return;
    m_process.kill();
    m_process.waitForFinished(2000);
}

void Backend::readErrors() {
    // Until it is ready, `start` reads them: they are why it did not start.
    if (!m_ready) return;
    m_process.setReadChannel(QProcess::StandardError);
    while (m_process.canReadLine()) {
        const QString line = QString::fromUtf8(m_process.readLine()).trimmed(), start = QStringLiteral("everywhere: ");
        if (unread && line.startsWith(start + QLatin1String("cannot index "))) unread(line.mid(start.size()));
    }
    m_process.setReadChannel(QProcess::StandardOutput);
}

void Backend::begin(Mode mode, const QString &folder, std::function<void(const QString &)> done) {
    QString error;
    const bool launched = launch(mode, folder, &error);
    m_done = std::move(done);
    ev::Client::setHeld(true);
    // Not from in here: whoever called has more to set up.
    if (!launched) QTimer::singleShot(0, &m_process, [this, error] { finish(error); });
    else QTimer::singleShot(0, &m_process, [this] { look(); });
}

QString Backend::whyNot() const {
    const QString why = m_process.errorString();
    return m_process.error() == QProcess::FailedToStart ? QDir::toNativeSeparators(m_process.program()) + QStringLiteral(": ") + why : why;
}

bool Backend::saidReady() {
    while (m_process.canReadLine())
        if (m_process.readLine().trimmed() == "ready") return true;
    return false;
}

// However long a big database takes: the window can be used meanwhile.
void Backend::look() {
    if (!m_done) return;
    if (saidReady()) {
        m_ready = true;
        finish(QString());
    } else if (m_process.state() == QProcess::NotRunning) {
        const QString details = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
        finish(details.isEmpty() ? whyNot() : details);
    }
}

void Backend::finish(const QString &error) {
    const auto done = std::exchange(m_done, {});
    if (!done) return;
    ev::Client::setHeld(false);
    done(error);
}

bool Backend::launch(Mode mode, const QString &folder, QString *error) {
    stop();
    m_ready = false;
    const QString exe = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("everywhered.exe"));
    QStringList arguments;
    switch (mode) {
    case Mode::Manual: arguments = {QStringLiteral("--standalone"), m_socket}; break;
    case Mode::Service: arguments = {QStringLiteral("--service-client"), m_socket}; break;
    case Mode::Administrator: arguments = {QStringLiteral("--administrator"), m_socket}; break;
    case Mode::Helper: {
        const QString helper = QStringLiteral("everywhere-index-helper-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        quint32 pid = 0;
        if (!elevate(exe, {QStringLiteral("--index-as-admin"), helper}, true, error, &pid)) return false;
        arguments = {QStringLiteral("--helper-client"), m_socket, helper, QString::number(pid)};
        break;
    }
    }
    if (!folder.isEmpty()) arguments << QDir::toNativeSeparators(folder);
    m_process.start(exe, arguments);
    return true;
}

bool Backend::start(Mode mode, const QString &folder, QString *error) {
    if (!launch(mode, folder, error)) return false;
    if (m_process.waitForStarted(3000)) {
        // Wait for its "ready" line. A note on its error output (a resumed index, the drives kept) comes before it and
        // wakes the wait too, so the wait goes on until "ready", the process ends, or 15 s have passed (asking the
        // service for the journals can take a few seconds when it is busy).
        QElapsedTimer waited;
        waited.start();
        while (m_process.state() == QProcess::Running && waited.elapsed() < 15000) {
            if (saidReady()) return m_ready = true;
            m_process.waitForReadyRead(static_cast<int>(qMax<qint64>(1, 15000 - waited.elapsed())));
        }
        if (saidReady()) return m_ready = true;
    }
    const QString details = QString::fromUtf8(m_process.readAllStandardError()).trimmed();
    *error = details.isEmpty() ? whyNot() : details;
    stop();
    return false;
}
}
