#include "shellintegration.h"

#include "behavior.h"
#include "hotkey.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVariant>

#ifdef Q_OS_WIN
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#endif

namespace ShellIntegration {
namespace {

// Folder is folders, drives and places such as the Recycle Bin. Everything's item is there as well, and its key is named
// by its text: Explorer orders what is there by the key's name, so the two are next to each other.
constexpr const char *FolderMenuKeys[] = {"Folder\\shell\\Search Everywhere...", "Directory\\Background\\shell\\Search Everywhere..."};
// Where it was until 1.0.0.
constexpr const char *OldFolderMenuKeys[] = {"Directory\\shell\\Everywhere", "Directory\\Background\\shell\\Everywhere", "Drive\\shell\\Everywhere"};
constexpr const char *FileListClass = "Everywhere.FileList";

#ifdef Q_OS_WIN
QString quoted(const QString &program) { return QLatin1Char('"') + QDir::toNativeSeparators(program) + QLatin1Char('"'); }

// The command each item runs; %1 (or %V for a folder's background) is what was clicked.
QString commandFor(Item item, const QString &program, bool background = false) {
    switch (item) {
    case Item::FolderMenu: return quoted(program) + (background ? QStringLiteral(" -path \"%V\"") : QStringLiteral(" -path \"%1\""));
    case Item::UrlProtocol: return quoted(program) + QStringLiteral(" -url \"%1\"");
    case Item::EfuAssociation: return quoted(program) + QStringLiteral(" -filelist \"%1\"");
    }
    return {};
}
#endif

// A test's own place for what would otherwise be the user's: the application property, or the environment for a copy of
// the program a test starts.
QString testPlace(const char *property, const char *variable) {
    const QString set = qApp ? qApp->property(property).toString() : QString();
    return set.isEmpty() ? qEnvironmentVariable(variable) : set;
}

QString shortcutRoot() { return testPlace("everywhereShortcutRoot", "EVERYWHERE_TEST_SHORTCUT_ROOT"); }

bool forAllUsers = false;

#ifdef Q_OS_WIN
std::wstring wide(const QString &text) { return text.toStdWString(); }

HKEY hive() { return forAllUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER; }

QString knownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    QString folder;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path))) folder = QDir::fromNativeSeparators(QString::fromWCharArray(path));
    CoTaskMemFree(path);
    return folder;
}

QString under(const QString &key) { return classesKey() + QLatin1Char('\\') + key; }

bool setValue(const QString &key, const QString &name, const QString &value) {
    HKEY handle = nullptr;
    if (RegCreateKeyExW(hive(), wide(under(key)).c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &handle, nullptr) != ERROR_SUCCESS) return false;
    const std::wstring data = wide(value);
    const LSTATUS status = RegSetValueExW(handle, name.isEmpty() ? nullptr : wide(name).c_str(), 0, REG_SZ, reinterpret_cast<const BYTE *>(data.c_str()),
                                          static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(handle);
    return status == ERROR_SUCCESS;
}

QString value(const QString &key, const QString &name = QString()) {
    wchar_t buffer[2048];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(hive(), wide(under(key)).c_str(), name.isEmpty() ? nullptr : wide(name).c_str(), RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(buffer);
}

bool removeTree(const QString &key) {
    const LSTATUS status = RegDeleteTreeW(hive(), wide(under(key)).c_str());
    if (status != ERROR_SUCCESS && status != ERROR_FILE_NOT_FOUND) return false;
    RegDeleteKeyW(hive(), wide(under(key)).c_str());
    return true;
}

// A command is Everywhere's when it runs a program of the same file name (another copy of it counts too).
bool ours(const QString &command, const QString &program) {
    return !command.isEmpty() && command.contains(QFileInfo(program).fileName(), Qt::CaseInsensitive);
}

// COM for this thread while a shortcut is made or read.
struct Com {
    bool owned = false;
    Com() { owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); }
    ~Com() {
        if (owned) CoUninitialize();
    }
};
#endif

}  // namespace

void setAllUsers(bool on) { forAllUsers = on; }
bool allUsers() { return forAllUsers; }

QString registryRoot() { return testPlace("everywhereRegistryRoot", "EVERYWHERE_TEST_REGISTRY_ROOT"); }

QString classesKey() {
    const QString root = registryRoot();
    return root.isEmpty() ? QStringLiteral("Software\\Classes") : root + QStringLiteral("\\Classes");
}

QString runKey() {
    const QString root = registryRoot();
    return QString::fromLatin1(forAllUsers ? "HKEY_LOCAL_MACHINE\\" : "HKEY_CURRENT_USER\\") + (root.isEmpty() ? QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run") : root + QStringLiteral("\\Run"));
}

QString startMenuFolder() {
    const QString root = shortcutRoot();
    if (!root.isEmpty()) return root + (forAllUsers ? QStringLiteral("/AllUsers/Programs") : QStringLiteral("/Programs"));
#ifdef Q_OS_WIN
    if (forAllUsers) return knownFolder(FOLDERID_CommonPrograms);
#endif
    return QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
}

QString desktopFolder() {
    const QString root = shortcutRoot();
    if (!root.isEmpty()) return root + (forAllUsers ? QStringLiteral("/AllUsers/Desktop") : QStringLiteral("/Desktop"));
#ifdef Q_OS_WIN
    if (forAllUsers) return knownFolder(FOLDERID_PublicDesktop);
#endif
    return QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
}

QString autostartFolder() {
    const QString root = shortcutRoot();
    return (root.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) : root + QStringLiteral("/config")) + QStringLiteral("/autostart");
}

#ifdef Q_OS_WIN
QString shortcutPath(const QString &folder) { return QDir(folder).filePath(QStringLiteral("Everywhere.lnk")); }
#else
// A launcher (desktop entry) as Behavior::setLauncher writes it.
QString shortcutPath(const QString &folder) { return QDir(folder).filePath(QStringLiteral("everywhere.desktop")); }
#endif

QString searchFromUrl(const QString &url) {
    QString text = url.trimmed();
    if (text.startsWith(QLatin1String("es:"), Qt::CaseInsensitive)) text = text.mid(3);
    // A browser may write es://text/.
    if (text.startsWith(QLatin1String("//"))) {
        text = text.mid(2);
        if (text.endsWith(QLatin1Char('/'))) text.chop(1);
    }
    return QUrl::fromPercentEncoding(text.toUtf8());
}

#ifdef Q_OS_WIN
QStringList foldersOf(const QString &place) {
    // (The Recycle Bin of every drive has this name.)
    if (place.compare(QLatin1String("::{645FF040-5081-101B-9F08-00AA002F954E}"), Qt::CaseInsensitive) == 0) return {QStringLiteral("$Recycle.Bin")};
    QStringList folders;
    auto add = [&folders](IShellItem *item) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) folders << QDir::fromNativeSeparators(QString::fromWCharArray(path));
        CoTaskMemFree(path);
    };
    Com com;
    IShellItem *item = nullptr;
    if (FAILED(SHCreateItemFromParsingName(wide(place).c_str(), nullptr, IID_PPV_ARGS(&item)))) return {};
    IShellLibrary *library = nullptr;
    if (place.endsWith(QLatin1String(".library-ms"), Qt::CaseInsensitive) &&
        SUCCEEDED(CoCreateInstance(CLSID_ShellLibrary, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&library)))) {
        IShellItemArray *all = nullptr;
        if (SUCCEEDED(library->LoadLibraryFromItem(item, STGM_READ)) && SUCCEEDED(library->GetFolders(LFF_FORCEFILESYSTEM, IID_PPV_ARGS(&all)))) {
            DWORD count = 0;
            all->GetCount(&count);
            for (DWORD i = 0; i < count; ++i) {
                IShellItem *folder = nullptr;
                if (FAILED(all->GetItemAt(i, &folder))) continue;
                add(folder);
                folder->Release();
            }
            all->Release();
        }
        library->Release();
    } else {
        add(item);
    }
    item->Release();
    return folders;
}

QString command(Item item) {
    switch (item) {
    case Item::FolderMenu: return value(QString::fromLatin1(FolderMenuKeys[0]) + QStringLiteral("\\command"));
    case Item::UrlProtocol: return value(QStringLiteral("es\\shell\\open\\command"));
    case Item::EfuAssociation: {
        const QString type = value(QStringLiteral(".efu"));
        return type.isEmpty() ? QString() : value(type + QStringLiteral("\\shell\\open\\command"));
    }
    }
    return {};
}

bool installed(Item item, const QString &program) { return command(item) == commandFor(item, program); }

bool setInstalled(Item item, bool on, const QString &program, QString *error) {
    const QString icon = QDir::toNativeSeparators(program) + QStringLiteral(",0");
    bool ok = true;
    switch (item) {
    case Item::FolderMenu:
        for (const char *key : FolderMenuKeys) {
            const QString k = QString::fromLatin1(key);
            if (on) {
                ok &= setValue(k, QString(), QStringLiteral("Search Everywhere...")) && setValue(k, QStringLiteral("Icon"), icon) &&
                      setValue(k + QStringLiteral("\\command"), QString(), commandFor(item, program, k.contains(QLatin1String("Background"))));
            } else if (ours(value(k + QStringLiteral("\\command")), program)) {
                ok &= removeTree(k);
            }
        }
        for (const char *key : OldFolderMenuKeys) {
            const QString k = QString::fromLatin1(key);
            if (ours(value(k + QStringLiteral("\\command")), program)) ok &= removeTree(k);
        }
        break;
    case Item::UrlProtocol:
        if (on) {
            ok = setValue(QStringLiteral("es"), QString(), QStringLiteral("URL:Search Everywhere")) && setValue(QStringLiteral("es"), QStringLiteral("URL Protocol"), QString()) &&
                 setValue(QStringLiteral("es\\DefaultIcon"), QString(), icon) && setValue(QStringLiteral("es\\shell\\open\\command"), QString(), commandFor(item, program));
        } else if (ours(command(item), program)) {
            ok = removeTree(QStringLiteral("es"));
        }
        break;
    case Item::EfuAssociation: {
        const QString type = QString::fromLatin1(FileListClass);
        if (on) {
            ok = setValue(QStringLiteral(".efu"), QString(), type) && setValue(type, QString(), QStringLiteral("Everywhere File List")) &&
                 setValue(type + QStringLiteral("\\DefaultIcon"), QString(), icon) && setValue(type + QStringLiteral("\\shell\\open\\command"), QString(), commandFor(item, program));
        } else {
            if (ours(value(type + QStringLiteral("\\shell\\open\\command")), program)) ok &= removeTree(type);
            if (value(QStringLiteral(".efu")) == type) ok &= removeTree(QStringLiteral(".efu"));
        }
        break;
    }
    }
    // Explorer reads file types and menus once; it is told they changed (only when the real ones did).
    if (classesKey() == QLatin1String("Software\\Classes")) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    if (!ok && error) *error = QStringLiteral("The registry could not be changed.");
    return ok;
}

bool setShortcut(const QString &linkPath, const QString &program, const QString &arguments, bool on, QString *error) {
    if (!on) {
        if (!QFile::exists(linkPath) || QFile::remove(linkPath)) return true;
        if (error) *error = QStringLiteral("%1 could not be removed.").arg(QDir::toNativeSeparators(linkPath));
        return false;
    }
    QDir().mkpath(QFileInfo(linkPath).absolutePath());
    Com com;
    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link)))) {
        if (error) *error = QStringLiteral("Windows could not make a shortcut.");
        return false;
    }
    const QString native = QDir::toNativeSeparators(program);
    link->SetPath(wide(native).c_str());
    link->SetArguments(wide(arguments).c_str());
    link->SetWorkingDirectory(wide(QDir::toNativeSeparators(QFileInfo(program).absolutePath())).c_str());
    link->SetIconLocation(wide(native).c_str(), 0);
    link->SetDescription(L"Find files and folders by name instantly");
    IPersistFile *file = nullptr;
    bool ok = SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file)));
    if (ok) {
        ok = SUCCEEDED(file->Save(wide(QDir::toNativeSeparators(linkPath)).c_str(), TRUE));
        file->Release();
    }
    link->Release();
    if (!ok && error) *error = QStringLiteral("%1 could not be written.").arg(QDir::toNativeSeparators(linkPath));
    return ok;
}

QString shortcutTarget(const QString &linkPath, QString *arguments) {
    if (!QFile::exists(linkPath)) return {};
    Com com;
    IShellLinkW *link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void **>(&link)))) return {};
    QString target;
    IPersistFile *file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void **>(&file)))) {
        if (SUCCEEDED(file->Load(wide(QDir::toNativeSeparators(linkPath)).c_str(), STGM_READ))) {
            wchar_t buffer[MAX_PATH * 4];
            if (SUCCEEDED(link->GetPath(buffer, MAX_PATH * 4, nullptr, SLGP_RAWPATH))) target = QString::fromWCharArray(buffer);
            if (arguments && SUCCEEDED(link->GetArguments(buffer, MAX_PATH * 4))) *arguments = QString::fromWCharArray(buffer);
        }
        file->Release();
    }
    link->Release();
    return target;
}
#else
// The same items the freedesktop way, for this user: the folder menu item is a KDE service menu, the es: protocol a desktop
// entry for x-scheme-handler/es, the .efu association a MIME type of its own with a desktop entry for it; the protocol and
// file type are made this user's default in mimeapps.list. A test's shortcut folder stands for the data and config homes.
namespace {
constexpr char FileListType[] = "application/x-everywhere-filelist";

QString dataHome() {
    const QString root = shortcutRoot();
    return root.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) : root + QStringLiteral("/data");
}
QString configHome() {
    const QString root = shortcutRoot();
    return root.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) : root + QStringLiteral("/config");
}

QString entryName(Item item) {
    switch (item) {
    case Item::FolderMenu: return QStringLiteral("everywhere-search.desktop");
    case Item::UrlProtocol: return QStringLiteral("everywhere-url.desktop");
    case Item::EfuAssociation: return QStringLiteral("everywhere-filelist.desktop");
    case Item::DesktopSearch: return QStringLiteral("everywhere.DesktopSearch.service");
    }
    return {};
}
QString entryPath(Item item) {
    const QString folder = item == Item::FolderMenu      ? QStringLiteral("/kio/servicemenus/")
                           : item == Item::DesktopSearch ? QStringLiteral("/dbus-1/services/")
                                                         : QStringLiteral("/applications/");
    return dataHome() + folder + entryName(item);
}
// GNOME Files runs what is in this folder from its Scripts menu; it takes no menu items from files, as Dolphin does.
QString nautilusScript() { return dataHome() + QStringLiteral("/nautilus/scripts/Search Everywhere"); }
QString runnerEntry() { return dataHome() + QStringLiteral("/krunner/dbusplugins/everywhere.desktop"); }
QString mimePackage() { return dataHome() + QStringLiteral("/mime/packages/everywhere-filelist.xml"); }

// A program in an Exec line: quoted when it has a character the desktop entry format reserves.
QString execProgram(const QString &program) {
    static const QString reserved = QStringLiteral(" \t\n\"'\\><~|&;$*?#()`");
    bool plain = true;
    for (const QChar c : program) plain = plain && !reserved.contains(c);
    if (plain) return program;
    QString escaped = program;
    for (const char *c : {"\\", "\"", "`", "$"}) escaped.replace(QLatin1String(c), QLatin1String("\\") + QLatin1String(c));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

QString linuxCommand(Item item, const QString &program) {
    switch (item) {
    case Item::FolderMenu: return execProgram(program) + QStringLiteral(" -path %f");
    case Item::UrlProtocol: return execProgram(program) + QStringLiteral(" -url %u");
    case Item::EfuAssociation: return execProgram(program) + QStringLiteral(" -filelist %f");
    case Item::DesktopSearch: return execProgram(program) + QStringLiteral(" --desktop-search");
    }
    return {};
}

QString execLine(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n')))
        if (line.startsWith(QLatin1String("Exec="))) return line.mid(5);
    return {};
}

bool writeFile(const QString &path, const QString &text, bool executable) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.write(text.toUtf8());
    if (!file.commit()) return false;
    // Plasma runs a service menu of the user's own only when it is marked executable.
    return !executable || QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner);
}

// Sets (or, with `on` false, takes away if it is ours) this user's default program for a MIME type in mimeapps.list,
// leaving the rest of the file as it was.
bool setDefault(const QString &type, const QString &entry, bool on) {
    const QString path = configHome() + QStringLiteral("/mimeapps.list");
    QStringList lines;
    {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    }
    while (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    const QString key = type + QLatin1Char('='), wanted = key + entry + QLatin1Char(';');
    int section = -1, end = lines.size(), found = -1;
    for (int i = 0; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.startsWith(QLatin1Char('['))) {
            if (section >= 0 && end == lines.size()) end = i;
            if (t == QLatin1String("[Default Applications]")) section = i, end = lines.size();
        } else if (section >= 0 && end == lines.size() && t.startsWith(key)) {
            found = i;
        }
    }
    if (on) {
        if (found >= 0) lines[found] = wanted;
        else if (section >= 0) lines.insert(end, wanted);
        else lines << QString() << QStringLiteral("[Default Applications]") << wanted;
        if (!lines.isEmpty() && lines.first().isEmpty()) lines.removeFirst();
    } else if (found >= 0 && lines.at(found).mid(key.size()).split(QLatin1Char(';')).first() == entry) {
        lines.removeAt(found);
    } else {
        return true;
    }
    return writeFile(path, lines.join(QLatin1Char('\n')) + QLatin1Char('\n'), false);
}

// A word of a shell script, whatever is in it.
QString shellWord(QString text) { return QLatin1Char('\'') + text.replace(QLatin1Char('\''), QLatin1String("'\\''")) + QLatin1Char('\''); }

QString fileText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// The search in the folder selected, or in the one that is open.
bool setNautilusScript(const QString &program, bool on) {
    const QString path = nautilusScript(), run = QStringLiteral("exec ") + shellWord(program) + QLatin1Char(' ');
    if (!on) return !fileText(path).contains(run) || QFile::remove(path);
    return writeFile(path,
                     QStringLiteral("#!/bin/sh\n# Made by Everywhere (Options > General).\nfolder=$(printf %s \"$NAUTILUS_SCRIPT_SELECTED_FILE_PATHS\" | head -n 1)\n"
                                    "[ -d \"$folder\" ] || folder=$PWD\n") +
                         run + QStringLiteral("-path \"$folder\"\n"),
                     true);
}

// GNOME shows a provider of this kind only once it is in this list. The provider itself is a file of the package, since
// GNOME looks for them only in the system's folders. Does nothing on another desktop, or in a test.
bool setGnomeProvider(bool on, QString *error) {
    if (!shortcutRoot().isEmpty() || Hotkey::desktopName() != QLatin1String("gnome")) return true;
    const QStringList key = {QStringLiteral("org.gnome.desktop.search-providers"), QStringLiteral("enabled")};
    if (on && QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("gnome-shell/search-providers/everywhere-search-provider.ini")).isEmpty()) {
        if (error) *error = QStringLiteral("GNOME looks for search providers only among installed programs: install Everywhere with its package or install.sh.");
        return false;
    }
    QProcess get;
    get.start(QStringLiteral("gsettings"), QStringList{QStringLiteral("get")} + key);
    if (!get.waitForFinished(5000) || get.exitCode() != 0) return false;
    return QProcess::execute(QStringLiteral("gsettings"), QStringList{QStringLiteral("set")} + key + QStringList{gnomeProviders(QString::fromUtf8(get.readAllStandardOutput()), on)}) == 0;
}

// The desktop's caches of desktop entries and MIME types, brought up to date for the real places only.
void refreshCaches(bool mime) {
    if (!shortcutRoot().isEmpty()) return;
    if (mime && !QStandardPaths::findExecutable(QStringLiteral("update-mime-database")).isEmpty())
        QProcess::execute(QStringLiteral("update-mime-database"), {dataHome() + QStringLiteral("/mime")});
    if (!QStandardPaths::findExecutable(QStringLiteral("update-desktop-database")).isEmpty())
        QProcess::execute(QStringLiteral("update-desktop-database"), {dataHome() + QStringLiteral("/applications")});
}
}  // namespace

QString gnomeProviders(const QString &printed, bool on) {
    const QString ours = QStringLiteral("'everywhere.desktop'");
    QStringList kept;
    const int open = printed.indexOf(QLatin1Char('[')), close = printed.lastIndexOf(QLatin1Char(']'));
    if (open >= 0 && close > open)
        for (const QString &p : printed.mid(open + 1, close - open - 1).split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (p.trimmed() != ours) kept << p.trimmed();
    if (on) kept << ours;
    return kept.isEmpty() ? QStringLiteral("@as []") : QStringLiteral("[%1]").arg(kept.join(QStringLiteral(", ")));
}

QString command(Item item) { return execLine(entryPath(item)); }
bool installed(Item item, const QString &program) { return command(item) == linuxCommand(item, program); }

bool setInstalled(Item item, bool on, const QString &program, QString *error) {
    const QString path = entryPath(item);
    bool ok = true;
    if (!on) {
        // Only what names this program, or the one it was renamed from, is taken away.
        const QString exec = command(item);
        const QString old = QDir(QFileInfo(program).absolutePath()).filePath(QString::fromLatin1(OldProgramName));
        const bool ours = exec.startsWith(execProgram(program) + QLatin1Char(' ')) || exec.startsWith(execProgram(old) + QLatin1Char(' '));
        if (ours) ok = QFile::remove(path);
        if (item == Item::FolderMenu) ok &= setNautilusScript(program, false);
        if (item == Item::DesktopSearch) {
            if (ours && QFile::exists(runnerEntry())) ok &= QFile::remove(runnerEntry());
            ok &= setGnomeProvider(false, error);
        }
        if (item == Item::UrlProtocol) ok &= setDefault(QStringLiteral("x-scheme-handler/es"), entryName(item), false);
        if (item == Item::EfuAssociation) {
            ok &= setDefault(QString::fromLatin1(FileListType), entryName(item), false);
            if (ours && QFile::exists(mimePackage())) ok &= QFile::remove(mimePackage());
        }
    } else {
        const QString exec = QStringLiteral("Exec=") + linuxCommand(item, program) + QLatin1Char('\n');
        switch (item) {
        case Item::FolderMenu:
            ok = writeFile(path,
                           QStringLiteral("[Desktop Entry]\nType=Service\nMimeType=inode/directory;\nActions=everywhereSearch;\nX-KDE-Priority=TopLevel\n\n"
                                          "[Desktop Action everywhereSearch]\nName=Search Everywhere...\nIcon=everywhere\n") +
                               exec,
                           true) &&
                 setNautilusScript(program, true);
            break;
        case Item::DesktopSearch:
            ok = writeFile(path, QStringLiteral("[D-BUS Service]\nName=everywhere.DesktopSearch\n") + exec, false) &&
                 writeFile(runnerEntry(),
                           QStringLiteral("[Desktop Entry]\nType=Service\nName=Everywhere\nComment=Files and folders, by name\nIcon=everywhere\nX-KDE-ServiceTypes=Plasma/Runner\n"
                                          "X-KDE-PluginInfo-Name=everywhere\nX-KDE-PluginInfo-EnabledByDefault=true\nX-Plasma-API=DBus\nX-Plasma-DBusRunner-Service=everywhere.DesktopSearch\n"
                                          "X-Plasma-DBusRunner-Path=/runner\nX-Plasma-Request-Actions-Once=true\nX-Plasma-Runner-Min-Letter-Count=2\n"),
                           false) &&
                 setGnomeProvider(true, error);
            break;
        case Item::UrlProtocol:
            ok = writeFile(path, QStringLiteral("[Desktop Entry]\nType=Application\nName=Everywhere\nComment=Search Everywhere for what an es: link names\nIcon=everywhere\nNoDisplay=true\nTerminal=false\nMimeType=x-scheme-handler/es;\n") + exec, false) &&
                 setDefault(QStringLiteral("x-scheme-handler/es"), entryName(item), true);
            break;
        case Item::EfuAssociation:
            ok = writeFile(mimePackage(),
                           QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
                                          "  <mime-type type=\"%1\">\n    <comment>Everywhere File List</comment>\n    <glob pattern=\"*.efu\"/>\n  </mime-type>\n</mime-info>\n")
                                   .arg(QString::fromLatin1(FileListType)),
                           false) &&
                 writeFile(path, QStringLiteral("[Desktop Entry]\nType=Application\nName=Everywhere\nComment=Open an EFU file list in Everywhere\nIcon=everywhere\nNoDisplay=true\nTerminal=false\nMimeType=%1;\n").arg(QString::fromLatin1(FileListType)) + exec, false) &&
                 setDefault(QString::fromLatin1(FileListType), entryName(item), true);
            break;
        }
    }
    if (item == Item::DesktopSearch) {
        // The message bus reads its services again; some buses do not notice a new file by themselves.
        if (shortcutRoot().isEmpty() && !QStandardPaths::findExecutable(QStringLiteral("busctl")).isEmpty())
            QProcess::execute(QStringLiteral("busctl"), {QStringLiteral("--user"), QStringLiteral("--quiet"), QStringLiteral("call"), QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                                         QStringLiteral("org.freedesktop.DBus"), QStringLiteral("ReloadConfig")});
    } else {
        refreshCaches(item == Item::EfuAssociation);
    }
    if (!ok && error && error->isEmpty()) *error = QStringLiteral("%1 could not be changed.").arg(path);
    return ok;
}

bool setShortcut(const QString &linkPath, const QString &program, const QString &arguments, bool on, QString *error) {
    const QString command = arguments.isEmpty() ? execProgram(program) : execProgram(program) + QLatin1Char(' ') + arguments;
    const bool ok = Behavior::setLauncher(QFileInfo(linkPath).absolutePath(), command, on);
    if (!ok && error) *error = QStringLiteral("%1 could not be changed.").arg(linkPath);
    return ok;
}

QString shortcutTarget(const QString &linkPath, QString *arguments) {
    QString exec = execLine(linkPath).trimmed(), program;
    if (exec.startsWith(QLatin1Char('"'))) {
        int i = 1;
        for (; i < exec.size() && exec.at(i) != QLatin1Char('"'); ++i)
            if (exec.at(i) == QLatin1Char('\\') && i + 1 < exec.size()) program += exec.at(++i);
            else program += exec.at(i);
        exec = exec.mid(i + 1).trimmed();
    } else {
        program = exec.section(QLatin1Char(' '), 0, 0);
        exec = exec.section(QLatin1Char(' '), 1).trimmed();
    }
    if (arguments) *arguments = exec;
    return program;
}
#endif

QStringList followRename(const QString &program) {
    const QFileInfo info(program);
    const QString oldName = QString::fromLatin1(OldProgramName);
    if (info.fileName().compare(oldName, Qt::CaseInsensitive) == 0) return {};
    const QString old = QDir::toNativeSeparators(info.dir().filePath(oldName));
    QStringList failed;
#ifdef Q_OS_WIN
    auto names = [&](const QString &text) { return text.contains(old, Qt::CaseInsensitive); };
    for (Item item : {Item::FolderMenu, Item::UrlProtocol, Item::EfuAssociation}) {
        QString why;
        if (names(command(item)) && !setInstalled(item, true, program, &why)) failed << why;
    }
    const QString before = value(QString::fromLatin1(OldFolderMenuKeys[0]) + QStringLiteral("\\command"));
    if (QString why; (names(before) || before == commandFor(Item::FolderMenu, program)) && !setInstalled(Item::FolderMenu, true, program, &why)) failed << why;
    if (names(QSettings(runKey(), QSettings::NativeFormat).value(QStringLiteral("Everywhere")).toString()) &&
        !Behavior::setRunEntry(runKey(), QStringLiteral("Everywhere"), Behavior::signInCommand(program), true))
        failed << QStringLiteral("The sign-in entry could not be changed.");
    for (const QString &folder : {startMenuFolder(), desktopFolder()}) {
        const QString link = shortcutPath(folder);
        QString arguments, why;
        if (QDir::toNativeSeparators(shortcutTarget(link, &arguments)).compare(old, Qt::CaseInsensitive) == 0 && !setShortcut(link, program, arguments, true, &why))
            failed << why;
    }
#else
    // The launchers Options > General writes: at login, in the menu and on the desktop.
    const QString autostart = autostartFolder();
    for (const QString &dir : {autostart, startMenuFolder(), desktopFolder()}) {
        QFile file(QDir(dir).filePath(QStringLiteral("everywhere.desktop")));
        if (!file.open(QIODevice::ReadOnly)) continue;
        const bool names = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n')).contains(QStringLiteral("Exec=") + old);
        file.close();
        if (!names) continue;
        const bool ok = dir == autostart ? Behavior::setAutostart(dir, program, true) : Behavior::setLauncher(dir, program, true);
        if (!ok) failed << QStringLiteral("%1 could not be changed.").arg(file.fileName());
    }
#endif
    return failed;
}

}  // namespace ShellIntegration
