#include "commandline.h"
#include "windowsproperties.h"

#include <QStandardPaths>
#include <QCommandLineParser>
#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QTimer>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include "resultmodel.h"
#include "shellintegration.h"

namespace {
// Everything's window, view and search-text switches. A switch with no value is passed on as its name; one with a
// value as "name=value". MainWindow::applyActions understands them.
struct Switch {
    const char *name;
    const char *help;
    bool value;
};
const Switch switches[] = {
    {"diacritics", "Match diacritics.", false}, {"no-diacritics", "Ignore diacritics.", false},
    {"prefix", "Match the start of words.", false}, {"no-prefix", "Do not match the start of words.", false},
    {"suffix", "Match the end of words.", false}, {"no-suffix", "Do not match the end of words.", false},
    {"ignore-punctuation", "Ignore punctuation.", false}, {"no-ignore-punctuation", "Do not ignore punctuation.", false},
    {"ignore-whitespace", "Ignore white-space.", false}, {"no-ignore-whitespace", "Do not ignore white-space.", false},
    {"sort-ascending", "Sort in ascending order.", false}, {"sort-descending", "Sort in descending order.", false},
    {"sort-mix", "Mix files and folders in one order.", false}, {"no-sort-mix", "Keep files and folders apart.", false},
    {"secondary-sort", "Sort results equal in the first property by this one.", true},
    {"tertiary-sort", "Sort results equal in both by this one.", true},
    {"secondary-sort-ascending", "Order the second sort from lowest to highest.", false},
    {"secondary-sort-descending", "Order the second sort from highest to lowest.", false},
    {"tertiary-sort-ascending", "Order the third sort from lowest to highest.", false},
    {"tertiary-sort-descending", "Order the third sort from highest to lowest.", false},
    {"columns", "Set the result columns by property name, comma separated.", true},
    {"add-columns", "Add result columns by property name, comma separated.", true},
    {"remove-columns", "Remove result columns by property name, comma separated.", true},
    {"enable-result-omissions", "Hide the omitted results.", false}, {"disable-result-omissions", "Show the omitted results.", false},
    {"enable-temp-result-omissions", "Hide the temporarily omitted results.", false}, {"disable-temp-result-omissions", "Show the temporarily omitted results.", false},
    {"home", "Open the home search.", false}, {"bookmark", "Open the bookmark with this name.", true},
    {"filelist", "Open the file list with this filename.", true},
    {"no-new-window", "Use the open window (the default).", false}, {"no-new-tab", "Use the current tab (the default).", false},
    {"close", "Close the window.", false}, {"exit", "Exit the running program.", false},
    {"toggle-window", "Show the window, or hide it when it is already in front.", false}, {"minimize", "Minimize the window.", false}, {"unminimize", "Restore the window.", false},
    {"maximize", "Maximize the window.", false}, {"no-maximize", "Restore the window.", false},
    {"fullscreen", "Full screen.", false}, {"no-fullscreen", "Leave full screen.", false},
    {"fullscreen-menu", "Show the menu in full screen.", false}, {"no-fullscreen-menu", "Hide the menu in full screen.", false},
    {"on-top", "Keep the window on top.", false}, {"no-on-top", "Do not keep the window on top.", false},
    {"x", "Window position, in pixels.", true}, {"y", "Window position, in pixels.", true},
    {"width", "Window width, in pixels.", true}, {"height", "Window height, in pixels.", true},
    {"menu", "Show the menu.", false}, {"no-menu", "Hide the menu.", false},
    {"status-bar", "Show the status bar.", false}, {"no-status-bar", "Hide the status bar.", false},
    {"filter-bar", "Show the filter box.", false}, {"no-filter-bar", "Hide the filter box.", false},
    {"preview", "Show the preview pane, with the first result in it.", false}, {"no-preview", "Hide the preview.", false},
    {"filters-sidebar", "Show the filters sidebar.", false}, {"no-filters-sidebar", "Hide the filters sidebar.", false},
    {"bookmarks-sidebar", "Show the bookmarks sidebar.", false}, {"no-bookmarks-sidebar", "Hide the bookmarks sidebar.", false},
    {"focus-search", "Focus the search box.", false}, {"focus-results", "Focus the result list.", false},
    {"select-top-result", "Select the first result.", false}, {"select-bottom-result", "Select the last result.", false},
    {"select-random-result", "Select a result at random.", false}, {"select", "Select the result with this name.", true},
    {"select-most-run-result", "Select the result that has been opened most often.", false},
    {"select-last-run-result", "Select the result that was opened last.", false},
    {"close-all", "Close all windows of the running program.", false},
    {"minimize-all", "Minimize all windows of the running program.", false},
    {"unminimize-all", "Restore all windows of the running program.", false},
    {"new-tab-position", "Insert the new tab at this zero-based position.", true},
    {"folders-sidebar", "Show the folders sidebar.", false}, {"no-folders-sidebar", "Hide the folders sidebar.", false},
    {"explore", "Select this folder in the folders sidebar and show what is in it.", true},
    {"explore-parent", "Select the folder this path is in, in the folders sidebar.", true},
    {"explore-expand", "Expand the folder selected in the folders sidebar.", false},
    {"filelist-editor", "Show the file list editor.", false},
    {"edit", "Open this file list in the file list editor.", true},
    {"restore-previous-session", "Restore the tabs of the last run.", false},
    {"restore-session", "Restore the tabs of a session from this session JSON file (Everything's Session.json).", true},
    {"is-relaunch-command", "Do what a click on the taskbar button does: show the window.", false},
    {"command", "Run the command with this id, as Options > Keyboard lists it (such as File/New Tab), or with one of Everything's numeric command ids.", true},
    {"restart", "Restart the running program.", false},
    {"local", "Search the local index: leave a file list or an ETP server.", false},
    {"debug", "Show the debug console.", false}, {"verbose", "Keep debug messages too.", false},
    {"debug-log", "Write the debug messages to Everywhere Debug Log.txt in the user's cache folder (on Windows, the temporary folder).", false},
    {"monitor-pause", "Pause updating the results.", false}, {"monitor-resume", "Resume updating the results.", false},
    {"monitor-stop", "Stop updating the results.", false}, {"monitor-start", "Start updating the results again.", false},
    {"rescan-all", "Rescan every index.", false}, {"reindex", "Rebuild the index: rescan everything.", false},
    {"connect", "Connect to an ETP server: [user[:password]@]host[:port].", true},
    {"drive-links", "ETP results link to the server's own paths, such as C: drive paths.", false},
    {"ftp-links", "ETP results link to the server through FTP (the default).", false},
    {"server-share-links", "ETP results link to the server's Windows shares named after the drive (\\\\Server\\C).", false},
    {"admin-server-share-links", "ETP results link to the server's administrative drive shares (\\\\Server\\C$).", false},
    {"explore-sub-folders", "The folders sidebar searches the selected folder and its subfolders.", false},
    {"no-explore-sub-folders", "The folders sidebar searches only what is directly in the selected folder.", false},
    {"folders-sidebar-subfolders", "The folders sidebar searches the selected folder and its subfolders.", false},
    {"no-folders-sidebar-subfolders", "The folders sidebar searches only what is directly in the selected folder.", false},
    {"enable-update-notification", "Check for a newer release when the program starts.", false},
    {"disable-update-notification", "Do not check for a newer release when the program starts.", false},
    {"add-folder", "Add this folder to the index.", true}, {"folders", "Set the indexed folders: paths separated by semicolons.", true},
    {"add-filelist", "Add this file list to the index.", true}, {"filelists", "Set the indexed file lists: paths separated by semicolons.", true},
    {"add-network-index", "Add a network index: [username:password@]host[:port].", true},
    {"network-indexes", "Set the network indexes, separated by semicolons.", true},
    {"add-property", "Add a property (or several, separated by semicolons) to the indexed properties.", true},
    {"properties", "Set the indexed properties: names separated by semicolons.", true},
    {"add-exclude-folder", "Keep this folder out of the index.", true},
    {"exclude-folders", "Set the folders kept out of the index, separated by semicolons.", true},
    {"enable-auto-index-fat-volumes", "Index FAT volumes as they appear.", false},
    {"disable-auto-index-fat-volumes", "Do not index FAT volumes as they appear.", false},
    {"add-volume", "Add this volume to the index; new volumes are no longer added on their own.", true},
    {"volumes", "Set the indexed volumes, separated by semicolons; new volumes are no longer added on their own.", true},
    {"no-auto-index", "Do not add new volumes to the index on their own.", false},
    {"choose-volumes", "Do not add new volumes to the index on their own.", false},
    {"rescan", "Rescan the index that holds this path.", true},
    {"save-db", "Save what the index keeps in memory to disk.", false}, {"save-db-now", "Save what the index keeps in memory to disk.", false},
    {"create-usn-journal", "Create a USN journal: volume, maximum size and allocation delta in bytes.", true},
    {"delete-usn-journal", "Delete the USN journal of this volume.", true},
    {"rename", "Show the Advanced Rename dialog with these files.", true},
    {"copyto", "Show the Advanced Copy To dialog with these files.", true},
    {"moveto", "Show the Advanced Move To dialog with these files.", true},
    {"rename-list", "Show the Advanced Rename dialog with the files this text file lists, one per line.", true},
    {"copy-to-list", "Show the Advanced Copy To dialog with the files this text file lists, one per line.", true},
    {"move-to-list", "Show the Advanced Move To dialog with the files this text file lists, one per line.", true},
};

QCommandLineOption flag(std::initializer_list<const char *> names, const char *help) {
    QStringList list;
    for (const char *n : names) list << QString::fromLatin1(n);
    return QCommandLineOption(list, QString::fromLatin1(help));
}
}  // namespace

QList<QCommandLineOption> CommandLine::options() {
    QList<QCommandLineOption> out;
    out << QCommandLineOption({QStringLiteral("s"), QStringLiteral("search"), QStringLiteral("query"), QStringLiteral("search-star"), QStringLiteral("s-star")},
                              QStringLiteral("Start with this search. Given more than once, each is a tab."), QStringLiteral("text"))
        << QCommandLineOption({QStringLiteral("filter")}, QStringLiteral("Choose a filter by name."), QStringLiteral("name"))
        << QCommandLineOption({QStringLiteral("sort")}, QStringLiteral("Sort by a property, e.g. size-descending."), QStringLiteral("property"))
        << flag({"i", "case"}, "Match case.") << flag({"nocase", "no-case"}, "Ignore case.")
        << flag({"regex"}, "Search with regular expressions.") << flag({"noregex", "no-regex"}, "Plain text search.")
        << flag({"matchpath", "match-path"}, "Match the full path.") << flag({"nomatchpath", "no-match-path"}, "Match names only.")
        << flag({"ww", "wholeword", "whole-word", "whole-words"}, "Match whole words.")
        << flag({"nowholeword", "no-whole-word", "no-whole-words", "no-ww"}, "Match parts of words.")
        << flag({"new-tab"}, "Open the search in a new tab.") << flag({"details"}, "Show results in the detailed list.")
        << flag({"thumbnails"}, "Show results as thumbnails.")
        << QCommandLineOption({QStringLiteral("thumbnail-size")}, QStringLiteral("Thumbnail size in pixels, 32 to 256."), QStringLiteral("size"));
    for (const Switch &sw : switches)
        out << (sw.value ? QCommandLineOption({QString::fromLatin1(sw.name)}, QString::fromLatin1(sw.help), QStringLiteral("value"))
                         : QCommandLineOption({QString::fromLatin1(sw.name)}, QString::fromLatin1(sw.help)));
    // Search for a file or folder by what the command line names: each turns into a search.
    out << QCommandLineOption({QStringLiteral("filename")}, QStringLiteral("Search for this file, or inside this folder."), QStringLiteral("path"))
        // -p is -path, as in Everything 1.5 (it is not match path: that is -match-path).
        << QCommandLineOption({QStringLiteral("path"), QStringLiteral("p")}, QStringLiteral("Search in this location."), QStringLiteral("path"))
        << QCommandLineOption({QStringLiteral("parent-path")}, QStringLiteral("Search in the parent of this location."), QStringLiteral("path"))
        << QCommandLineOption({QStringLiteral("parent")}, QStringLiteral("Search directly in this location."), QStringLiteral("path"))
        << QCommandLineOption({QStringLiteral("name-part")}, QStringLiteral("Search for the name part of this file name."), QStringLiteral("filename"))
        << QCommandLineOption({QStringLiteral("stem")}, QStringLiteral("Search for files with the stem of this file name."), QStringLiteral("filename"))
        << QCommandLineOption({QStringLiteral("extension")}, QStringLiteral("Search for files with the extension of this file name."), QStringLiteral("filename"))
        << QCommandLineOption({QStringLiteral("url")}, QStringLiteral("Search for what an es: URL names."), QStringLiteral("url"));
    return out;
}

QString CommandLine::searchIn(QStringList folders) {
    for (QString &folder : folders) folder = QStringLiteral("path:\"") + folder.remove(QLatin1Char('"')) + QLatin1Char('"');
    const QString any = folders.join(QLatin1Char('|'));
    // In a group: what is typed after it is for all of them.
    return folders.size() > 1 ? QLatin1Char('<') + any + QLatin1Char('>') : any;
}

CommandLine CommandLine::fromParser(const QCommandLineParser &parser) {
    auto how = [&parser](const char *on, const char *off) {
        return parser.isSet(QString::fromLatin1(off)) ? 2 : (parser.isSet(QString::fromLatin1(on)) ? 1 : 0);
    };
    auto isSet = [&parser](const char *name) { return parser.isSet(QString::fromLatin1(name)); };
    auto value = [&parser](const char *name) { return parser.value(QString::fromLatin1(name)); };
    CommandLine request;
    const QStringList queries = parser.values(QStringLiteral("s"));
    request.hasSearch = !queries.isEmpty();
    request.search = queries.value(0);
    request.hasFilter = isSet("filter");
    request.filter = value("filter");
    request.hasSort = isSet("sort");
    request.sort = value("sort");
    request.matchCase = how("case", "no-case");
    request.regex = how("regex", "no-regex");
    request.matchPath = how("match-path", "no-match-path");
    request.wholeWord = how("ww", "no-ww");
    request.newTab = isSet("new-tab");
    request.view = isSet("thumbnails") ? 1 : (isSet("details") ? 0 : -1);
    request.thumbnailSize = qMax(0, value("thumbnail-size").toInt());
    for (const Switch &sw : switches) {
        if (!isSet(sw.name)) continue;
        QString given = sw.value ? value(sw.name) : QString();
        // A file list is opened by the running window, which may be in another folder: the path is made absolute here.
        if (qstrcmp(sw.name, "filelist") == 0 || qstrcmp(sw.name, "edit") == 0 || qstrcmp(sw.name, "explore") == 0 || qstrcmp(sw.name, "explore-parent") == 0 ||
            qstrcmp(sw.name, "restore-session") == 0)
            given = QDir::cleanPath(QFileInfo(given).absoluteFilePath());
        // The index lists' paths too, each of a list (an exclude pattern that starts with * stays as it is).
        if (qstrcmp(sw.name, "add-folder") == 0 || qstrcmp(sw.name, "folders") == 0 || qstrcmp(sw.name, "add-filelist") == 0 || qstrcmp(sw.name, "filelists") == 0 ||
            qstrcmp(sw.name, "add-exclude-folder") == 0 || qstrcmp(sw.name, "exclude-folders") == 0 || qstrcmp(sw.name, "rescan") == 0) {
            QStringList paths;
            for (const QString &path : given.split(QLatin1Char(';'), Qt::SkipEmptyParts))
                paths << (path.trimmed().startsWith(QLatin1Char('*')) ? path.trimmed() : QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path.trimmed()).absoluteFilePath())));
            given = paths.join(QLatin1Char(';'));
        }
        // -create-usn-journal <volume> <max-size-bytes> <allocation-delta-bytes>: the sizes come after it on their own.
        if (qstrcmp(sw.name, "create-usn-journal") == 0) given = (QStringList{given} + parser.positionalArguments().mid(0, 2)).join(QLatin1Char(' '));
        // -rename, -copyto, -moveto <file1> [file2] [...]: the files after the first come on their own; one action each,
        // made absolute here. The list forms name a text file.
        if (qstrcmp(sw.name, "rename") == 0 || qstrcmp(sw.name, "copyto") == 0 || qstrcmp(sw.name, "moveto") == 0) {
            for (const QString &file : QStringList{given} + parser.positionalArguments())
                request.actions << QStringLiteral("%1=%2").arg(QString::fromLatin1(sw.name), QDir::cleanPath(QFileInfo(file).absoluteFilePath()));
            continue;
        }
        if (qstrcmp(sw.name, "rename-list") == 0 || qstrcmp(sw.name, "copy-to-list") == 0 || qstrcmp(sw.name, "move-to-list") == 0)
            given = QDir::cleanPath(QFileInfo(given).absoluteFilePath());
        request.actions << (sw.value ? QStringLiteral("%1=%2").arg(QString::fromLatin1(sw.name), given) : QString::fromLatin1(sw.name));
    }
    // A file or folder given on its own (after -- too, which ends the switches): a file list opens, as Everything opens
    // one, and anything else is looked for as -filename does. Not when a switch took the words that follow it.
    const bool positionalTaken = isSet("rename") || isSet("copyto") || isSet("moveto") || isSet("create-usn-journal");
    const QString given = positionalTaken ? QString() : parser.positionalArguments().value(0);
    if (!given.isEmpty() && given.endsWith(QLatin1String(".efu"), Qt::CaseInsensitive))
        request.actions << QStringLiteral("filelist=") + QDir::cleanPath(QFileInfo(given).absoluteFilePath());
    if (!request.hasSearch) {
        // A path names what to look for; relative ones are made absolute here, since the window may be elsewhere.
        auto absolute = [](const QString &given) { return QDir::cleanPath(QFileInfo(given).absoluteFilePath()); };
        auto quoted = [](QString text) { return QLatin1Char('"') + text.remove(QLatin1Char('"')) + QLatin1Char('"'); };
        auto set = [&request](const QString &text) {
            request.hasSearch = true;
            request.search = text;
        };
        const QString filename = isSet("filename") ? value("filename") : given.endsWith(QLatin1String(".efu"), Qt::CaseInsensitive) ? QString() : given;
        if (!filename.isEmpty()) {
            const QString full = absolute(filename);
            set(QStringLiteral("path:") + quoted(QFileInfo(full).isDir() ? full + QLatin1Char('/') : full));
        } else if (isSet("path")) {
            QStringList folders = {value("path")};
#ifdef Q_OS_WIN
            // The folder menu's "C:\" comes as C:", the backslash taken as the quote's.
            if (folders[0].endsWith(QLatin1Char('"'))) folders[0].replace(folders[0].size() - 1, 1, QLatin1Char('\\'));
            // A place that is no folder: what it holds, or else everything.
            const bool place = folders[0].startsWith(QLatin1String("::{"));
            if (place) folders = ShellIntegration::foldersOf(folders[0]);
#else
            const bool place = false;
#endif
            if (!place) folders[0] = absolute(folders[0]);
            set(searchIn(folders));
        } else if (isSet("parent-path")) {
            set(QStringLiteral("path:") + quoted(QFileInfo(absolute(value("parent-path"))).absolutePath()));
        } else if (isSet("parent")) {
            set(QStringLiteral("parent:") + quoted(absolute(value("parent"))));
        } else if (isSet("name-part") || isSet("stem")) {
            const QString name = QFileInfo(isSet("stem") ? value("stem") : value("name-part")).completeBaseName();
            set(QStringLiteral("stem:") + quoted(name));
        } else if (isSet("extension")) {
            set(QStringLiteral("ext:") + QFileInfo(value("extension")).suffix());
        } else if (isSet("url")) {
            set(ShellIntegration::searchFromUrl(value("url")));
        }
    }
    return request;
}

QByteArray CommandLine::toBytes() const {
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s << quint32(4) << hasSearch << search << hasFilter << filter << hasSort << sort << qint32(matchCase)
      << qint32(wholeWord) << qint32(matchPath) << qint32(regex) << newTab << qint32(view) << qint32(thumbnailSize) << actions << activation;
    return out;
}

bool CommandLine::fromBytes(const QByteArray &bytes, CommandLine *out) {
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_6_0);
    quint32 version = 0;
    qint32 c = 0, w = 0, p = 0, r = 0, v = -1, px = 0;
    CommandLine cl;
    s >> version >> cl.hasSearch >> cl.search >> cl.hasFilter >> cl.filter >> cl.hasSort >> cl.sort >> c >> w >> p >> r >> cl.newTab >> v >> px >> cl.actions >> cl.activation;
    // Anything but exactly what was written is not a request: a program that is not us may be connecting.
    if (s.status() != QDataStream::Ok || version != 4 || !s.atEnd()) return false;
    auto valid = [](qint32 v) { return v >= 0 && v <= 2; };
    if (!valid(c) || !valid(w) || !valid(p) || !valid(r) || cl.search.size() > 4096 || cl.filter.size() > 256 || cl.sort.size() > 64 || v < -1 || v > 1 || px < 0 || px > 4096 || cl.actions.size() > 64 || cl.activation.size() > 512)
        return false;
    for (const QString &a : std::as_const(cl.actions))
        if (a.size() > 4200) return false;
    cl.view = v;
    cl.thumbnailSize = px;
    cl.matchCase = c;
    cl.wholeWord = w;
    cl.matchPath = p;
    cl.regex = r;
    *out = cl;
    return true;
}

bool CommandLine::sortDescendingByDefault(int column) {
    return column == ResultModel::Size || column == ResultModel::Modified || column == ResultModel::Created ||
           column == ResultModel::Accessed || column == ResultModel::RecentlyChanged;
}

bool CommandLine::sortFor(const QString &spec, int *column, int *order) {
    QString name = spec.toLower();
    *order = -1;
    for (const auto &[suffix, value] : {std::pair{QStringLiteral("-ascending"), 0}, {QStringLiteral("-descending"), 1}}) {
        if (name.endsWith(suffix)) {
            name.chop(suffix.size());
            *order = value;
        }
    }
    static const QHash<QString, int> columns = {
        {QStringLiteral("name"), ResultModel::Name},
        {QStringLiteral("path"), ResultModel::Path},
        {QStringLiteral("size"), ResultModel::Size},
        {QStringLiteral("date-modified"), ResultModel::Modified},
        {QStringLiteral("dm"), ResultModel::Modified},
        {QStringLiteral("extension"), ResultModel::Extension},
        {QStringLiteral("ext"), ResultModel::Extension},
        {QStringLiteral("type"), ResultModel::Type},
        {QStringLiteral("date-created"), ResultModel::Created},
        {QStringLiteral("dc"), ResultModel::Created},
        {QStringLiteral("date-accessed"), ResultModel::Accessed},
        {QStringLiteral("da"), ResultModel::Accessed},
        {QStringLiteral("date-changed"), ResultModel::Changed},
        {QStringLiteral("attributes"), ResultModel::Attributes},
        {QStringLiteral("date-recently-changed"), ResultModel::RecentlyChanged},
        {QStringLiteral("rc"), ResultModel::RecentlyChanged},
        {QStringLiteral("title"), ResultModel::Title},
        {QStringLiteral("artist"), ResultModel::Artist},
        {QStringLiteral("album"), ResultModel::Album},
        {QStringLiteral("genre"), ResultModel::Genre},
        {QStringLiteral("track"), ResultModel::Track},
        {QStringLiteral("year"), ResultModel::Year},
        {QStringLiteral("length"), ResultModel::Length},
        {QStringLiteral("audio-bitrate"), ResultModel::BitRate},
        {QStringLiteral("width"), ResultModel::Width},
        {QStringLiteral("height"), ResultModel::Height},
        {QStringLiteral("album-artist"), ResultModel::AlbumArtist},
        {QStringLiteral("comment"), ResultModel::Comment},
        {QStringLiteral("camera-maker"), ResultModel::CameraMaker},
        {QStringLiteral("camera-model"), ResultModel::CameraModel},
        {QStringLiteral("audio-format"), ResultModel::AudioFormat},
        {QStringLiteral("audio-sample-rate"), ResultModel::SampleRate},
        {QStringLiteral("audio-channels"), ResultModel::Channels},
        {QStringLiteral("audio-bits-per-sample"), ResultModel::BitsPerSample},
        {QStringLiteral("bit-depth"), ResultModel::BitDepth},
        {QStringLiteral("date-taken"), ResultModel::DateTaken},
        {QStringLiteral("parent-file-id"), ResultModel::ParentFileId},
        {QStringLiteral("parentfrn"), ResultModel::ParentFileId},
        {QStringLiteral("iso-speed"), ResultModel::IsoSpeed},
        {QStringLiteral("f-stop"), ResultModel::FStop},
        {QStringLiteral("focal-length"), ResultModel::FocalLength},
        {QStringLiteral("exposure-time"), ResultModel::ExposureTime},
        {QStringLiteral("lens-model"), ResultModel::LensModel},
        {QStringLiteral("latitude"), ResultModel::Latitude},
        {QStringLiteral("longitude"), ResultModel::Longitude},
        {QStringLiteral("altitude"), ResultModel::Altitude},
        {QStringLiteral("video-format"), ResultModel::VideoFormat},
        {QStringLiteral("frame-rate"), ResultModel::FrameRate},
        {QStringLiteral("frame-count"), ResultModel::FrameCount},
        {QStringLiteral("video-track-count"), ResultModel::VideoTrackCount},
        {QStringLiteral("audio-track-count"), ResultModel::AudioTrackCount},
        {QStringLiteral("authors"), ResultModel::Authors},
        {QStringLiteral("last-author"), ResultModel::LastAuthor},
        {QStringLiteral("company"), ResultModel::Company},
        {QStringLiteral("page-count"), ResultModel::PageCount},
        {QStringLiteral("slide-count"), ResultModel::SlideCount},
        {QStringLiteral("word-count"), ResultModel::WordCount},
        {QStringLiteral("line-count"), ResultModel::LineCount},
        {QStringLiteral("orientation"), ResultModel::Orientation},
        {QStringLiteral("subject"), ResultModel::Subject},
        {QStringLiteral("keywords"), ResultModel::Keywords},
        {QStringLiteral("category"), ResultModel::Category},
        {QStringLiteral("video-bitrate"), ResultModel::VideoBitrate},
        {QStringLiteral("composer"), ResultModel::Composer},
        {QStringLiteral("conductor"), ResultModel::Conductor},
        {QStringLiteral("copyright"), ResultModel::Copyright},
        {QStringLiteral("description"), ResultModel::Description},
        {QStringLiteral("encoded-by"), ResultModel::EncodedBy},
        {QStringLiteral("publisher"), ResultModel::Publisher},
        {QStringLiteral("total-bitrate"), ResultModel::TotalBitrate},
        {QStringLiteral("aspect-ratio"), ResultModel::AspectRatio},
        {QStringLiteral("horizontal-resolution"), ResultModel::HorizontalResolution},
        {QStringLiteral("vertical-resolution"), ResultModel::VerticalResolution},
        {QStringLiteral("35mm-focal-length"), ResultModel::FocalLength35mm},
        {QStringLiteral("brightness"), ResultModel::Brightness},
        {QStringLiteral("exposure-bias"), ResultModel::ExposureBias},
        {QStringLiteral("max-aperture"), ResultModel::MaxAperture},
        {QStringLiteral("subject-distance"), ResultModel::SubjectDistance},
        {QStringLiteral("beats-per-minute"), ResultModel::BeatsPerMinute},
        {QStringLiteral("total-editing-time"), ResultModel::TotalEditingTime},
        {QStringLiteral("contrast"), ResultModel::Contrast},
        {QStringLiteral("saturation"), ResultModel::Saturation},
        {QStringLiteral("exposure-program"), ResultModel::ExposureProgram},
        {QStringLiteral("flash-mode"), ResultModel::FlashMode},
        {QStringLiteral("light-source"), ResultModel::LightSource},
        {QStringLiteral("metering-mode"), ResultModel::MeteringMode},
        {QStringLiteral("white-balance"), ResultModel::WhiteBalance},
        {QStringLiteral("exif-version"), ResultModel::ExifVersion},
        {QStringLiteral("software"), ResultModel::Software},
        {QStringLiteral("initial-key"), ResultModel::InitialKey},
        {QStringLiteral("mood"), ResultModel::Mood},
        {QStringLiteral("period"), ResultModel::Period},
        {QStringLiteral("parental-rating"), ResultModel::ParentalRating},
        {QStringLiteral("part-of-set"), ResultModel::PartOfSet},
        {QStringLiteral("director"), ResultModel::Director},
        {QStringLiteral("writer"), ResultModel::Writer},
        {QStringLiteral("producer"), ResultModel::Producer},
        {QStringLiteral("content-status"), ResultModel::ContentStatus},
        {QStringLiteral("document-content-type"), ResultModel::DocumentContentType},
        {QStringLiteral("product-name"), ResultModel::ProductName},
        {QStringLiteral("product-version"), ResultModel::ProductVersion},
        {QStringLiteral("version"), ResultModel::FileVersion},
        {QStringLiteral("trademarks"), ResultModel::Trademarks},
        {QStringLiteral("digital-signature-name"), ResultModel::SignatureName},
        {QStringLiteral("from"), ResultModel::From},
        {QStringLiteral("to"), ResultModel::To},
        {QStringLiteral("subtitle-track-count"), ResultModel::SubtitleTrackCount},
#ifndef Q_OS_WIN
        {QStringLiteral("rating"), ResultModel::Rating},
#endif
    };
    const auto it = columns.constFind(name);
    if (it == columns.constEnd()) return false;
    *column = *it;
    return true;
}

int CommandLine::columnForProperty(const QString &given) {
    static const QHash<QString, int> columns = {
        {QStringLiteral("name"), ResultModel::Name},
        {QStringLiteral("path"), ResultModel::Path},
        {QStringLiteral("size"), ResultModel::Size},
        {QStringLiteral("date-modified"), ResultModel::Modified},
        {QStringLiteral("dm"), ResultModel::Modified},
        {QStringLiteral("modified"), ResultModel::Modified},
        {QStringLiteral("extension"), ResultModel::Extension},
        {QStringLiteral("ext"), ResultModel::Extension},
        {QStringLiteral("type"), ResultModel::Type},
        {QStringLiteral("date-created"), ResultModel::Created},
        {QStringLiteral("dc"), ResultModel::Created},
        {QStringLiteral("created"), ResultModel::Created},
        {QStringLiteral("date-accessed"), ResultModel::Accessed},
        {QStringLiteral("da"), ResultModel::Accessed},
        {QStringLiteral("accessed"), ResultModel::Accessed},
        {QStringLiteral("date-changed"), ResultModel::Changed},
        {QStringLiteral("changed"), ResultModel::Changed},
        {QStringLiteral("attributes"), ResultModel::Attributes},
        {QStringLiteral("attribs"), ResultModel::Attributes},
        {QStringLiteral("attrib"), ResultModel::Attributes},
        {QStringLiteral("date-recently-changed"), ResultModel::RecentlyChanged},
        {QStringLiteral("rc"), ResultModel::RecentlyChanged},
        {QStringLiteral("size-on-disk"), ResultModel::SizeOnDisk},
        {QStringLiteral("sizeondisk"), ResultModel::SizeOnDisk},
        {QStringLiteral("file-id"), ResultModel::FileId},
        {QStringLiteral("frn"), ResultModel::FileId},
        {QStringLiteral("parent-file-id"), ResultModel::ParentFileId},
        {QStringLiteral("parentfrn"), ResultModel::ParentFileId},
        {QStringLiteral("hard-link-count"), ResultModel::HardLinkCount},
        {QStringLiteral("run-count"), ResultModel::RunCount},
        {QStringLiteral("date-run"), ResultModel::DateRun},
        {QStringLiteral("dr"), ResultModel::DateRun},
        {QStringLiteral("file-list-filename"), ResultModel::FileListFilename},
        {QStringLiteral("filelist-filename"), ResultModel::FileListFilename},
        {QStringLiteral("md5"), ResultModel::Md5},
        {QStringLiteral("sha1"), ResultModel::Sha1},
        {QStringLiteral("sha256"), ResultModel::Sha256},
        {QStringLiteral("crc32"), ResultModel::Crc32},
        {QStringLiteral("title"), ResultModel::Title},
        {QStringLiteral("artist"), ResultModel::Artist},
        {QStringLiteral("album"), ResultModel::Album},
        {QStringLiteral("album-artist"), ResultModel::AlbumArtist},
        {QStringLiteral("genre"), ResultModel::Genre},
        {QStringLiteral("comment"), ResultModel::Comment},
        {QStringLiteral("track"), ResultModel::Track},
        {QStringLiteral("year"), ResultModel::Year},
        {QStringLiteral("length"), ResultModel::Length},
        {QStringLiteral("duration"), ResultModel::Length},
        {QStringLiteral("audio-bitrate"), ResultModel::BitRate},
        {QStringLiteral("bitrate"), ResultModel::BitRate},
        {QStringLiteral("audio-format"), ResultModel::AudioFormat},
        {QStringLiteral("audio-sample-rate"), ResultModel::SampleRate},
        {QStringLiteral("audio-channels"), ResultModel::Channels},
        {QStringLiteral("audio-bits-per-sample"), ResultModel::BitsPerSample},
        {QStringLiteral("bit-depth"), ResultModel::BitDepth},
        {QStringLiteral("bpp"), ResultModel::BitDepth},
        {QStringLiteral("date-taken"), ResultModel::DateTaken},
        {QStringLiteral("camera-maker"), ResultModel::CameraMaker},
        {QStringLiteral("camera-model"), ResultModel::CameraModel},
        {QStringLiteral("iso-speed"), ResultModel::IsoSpeed},
        {QStringLiteral("f-stop"), ResultModel::FStop},
        {QStringLiteral("focal-length"), ResultModel::FocalLength},
        {QStringLiteral("exposure-time"), ResultModel::ExposureTime},
        {QStringLiteral("lens-model"), ResultModel::LensModel},
        {QStringLiteral("latitude"), ResultModel::Latitude},
        {QStringLiteral("longitude"), ResultModel::Longitude},
        {QStringLiteral("altitude"), ResultModel::Altitude},
        {QStringLiteral("video-format"), ResultModel::VideoFormat},
        {QStringLiteral("video-bitrate"), ResultModel::VideoBitrate},
        {QStringLiteral("frame-rate"), ResultModel::FrameRate},
        {QStringLiteral("frame-count"), ResultModel::FrameCount},
        {QStringLiteral("video-track-count"), ResultModel::VideoTrackCount},
        {QStringLiteral("audio-track-count"), ResultModel::AudioTrackCount},
        {QStringLiteral("authors"), ResultModel::Authors},
        {QStringLiteral("author"), ResultModel::Authors},
        {QStringLiteral("last-author"), ResultModel::LastAuthor},
        {QStringLiteral("company"), ResultModel::Company},
        {QStringLiteral("page-count"), ResultModel::PageCount},
        {QStringLiteral("slide-count"), ResultModel::SlideCount},
        {QStringLiteral("word-count"), ResultModel::WordCount},
        {QStringLiteral("line-count"), ResultModel::LineCount},
        {QStringLiteral("orientation"), ResultModel::Orientation},
        {QStringLiteral("subject"), ResultModel::Subject},
        {QStringLiteral("keywords"), ResultModel::Keywords},
        {QStringLiteral("category"), ResultModel::Category},
        {QStringLiteral("composer"), ResultModel::Composer},
        {QStringLiteral("conductor"), ResultModel::Conductor},
        {QStringLiteral("copyright"), ResultModel::Copyright},
        {QStringLiteral("description"), ResultModel::Description},
        {QStringLiteral("encoded-by"), ResultModel::EncodedBy},
        {QStringLiteral("publisher"), ResultModel::Publisher},
        {QStringLiteral("total-bitrate"), ResultModel::TotalBitrate},
        {QStringLiteral("aspect-ratio"), ResultModel::AspectRatio},
        {QStringLiteral("horizontal-resolution"), ResultModel::HorizontalResolution},
        {QStringLiteral("vertical-resolution"), ResultModel::VerticalResolution},
        {QStringLiteral("35mm-focal-length"), ResultModel::FocalLength35mm},
        {QStringLiteral("brightness"), ResultModel::Brightness},
        {QStringLiteral("exposure-bias"), ResultModel::ExposureBias},
        {QStringLiteral("max-aperture"), ResultModel::MaxAperture},
        {QStringLiteral("subject-distance"), ResultModel::SubjectDistance},
        {QStringLiteral("beats-per-minute"), ResultModel::BeatsPerMinute},
        {QStringLiteral("total-editing-time"), ResultModel::TotalEditingTime},
        {QStringLiteral("contrast"), ResultModel::Contrast},
        {QStringLiteral("saturation"), ResultModel::Saturation},
        {QStringLiteral("exposure-program"), ResultModel::ExposureProgram},
        {QStringLiteral("flash-mode"), ResultModel::FlashMode},
        {QStringLiteral("light-source"), ResultModel::LightSource},
        {QStringLiteral("metering-mode"), ResultModel::MeteringMode},
        {QStringLiteral("white-balance"), ResultModel::WhiteBalance},
        {QStringLiteral("exif-version"), ResultModel::ExifVersion},
        {QStringLiteral("software"), ResultModel::Software},
        {QStringLiteral("initial-key"), ResultModel::InitialKey},
        {QStringLiteral("mood"), ResultModel::Mood},
        {QStringLiteral("period"), ResultModel::Period},
        {QStringLiteral("parental-rating"), ResultModel::ParentalRating},
        {QStringLiteral("part-of-set"), ResultModel::PartOfSet},
        {QStringLiteral("director"), ResultModel::Director},
        {QStringLiteral("writer"), ResultModel::Writer},
        {QStringLiteral("producer"), ResultModel::Producer},
        {QStringLiteral("content-status"), ResultModel::ContentStatus},
        {QStringLiteral("document-content-type"), ResultModel::DocumentContentType},
        {QStringLiteral("product-name"), ResultModel::ProductName},
        {QStringLiteral("product-version"), ResultModel::ProductVersion},
        {QStringLiteral("version"), ResultModel::FileVersion},
        {QStringLiteral("trademarks"), ResultModel::Trademarks},
        {QStringLiteral("digital-signature-name"), ResultModel::SignatureName},
        {QStringLiteral("from"), ResultModel::From},
        {QStringLiteral("to"), ResultModel::To},
        {QStringLiteral("subtitle-track-count"), ResultModel::SubtitleTrackCount},
#ifndef Q_OS_WIN
        {QStringLiteral("rating"), ResultModel::Rating},
#endif
    };
    const int known = columns.value(given.trimmed().toLower(), -1);
    if (known >= 0) return known;
    // A Windows property by its canonical name (System.Author), as a column of its own (Windows).
    for (const WindowsProperties::Property &property : WindowsProperties::all())
        if (property.canonical.compare(given.trimmed(), Qt::CaseInsensitive) == 0) return WindowsProperties::column(property.canonical);
    return -1;
}

QString SingleInstance::defaultName() {
#ifdef Q_OS_UNIX
    return QStringLiteral("everywhere-gui-%1").arg(getuid());
#else
    return QStringLiteral("everywhere-gui-%1").arg(qEnvironmentVariable("USERNAME"));
#endif
}

// Where an instance is asked for: on Unix a socket in the folder only this account can enter. Under /tmp, where Qt puts one
// with a plain name, another account could make it first and be told what is searched for.
QString SingleInstance::address(const QString &name) {
#ifdef Q_OS_UNIX
    const QString own = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (own.isEmpty()) return {};
    return own + QLatin1Char('/') + QString(name).replace(QLatin1Char('/'), QLatin1Char('_'));
#else
    return name;
#endif
}

bool SingleInstance::listen(const QString &named) {
    const QString name = address(named);
    if (name.isEmpty()) return false;
#ifdef Q_OS_WIN
    // A named pipe takes a second server under the same name without complaint, so the name being answered
    // already is asked first: otherwise two instances would both listen and a request could reach either.
    {
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(300)) return false;
    }
#endif
    if (!m_server.listen(name)) {
        // A crashed instance leaves its socket behind: if nobody answers on it, it is stale.
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(500)) return false;
        QLocalServer::removeServer(name);
        if (!m_server.listen(name)) return false;
    }
    // (Not UserAccessOption on Unix: Qt then moves its socket over the one of an instance that runs. The folder is private.)
#ifdef Q_OS_WIN
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
#endif
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::readyRead, socket, [this, socket] {
                // A request is small; anything big is not one.
                if (socket->bytesAvailable() > 64 * 1024) {
                    socket->abort();
                    return;
                }
                CommandLine request;
                const bool good = CommandLine::fromBytes(socket->readAll(), &request);
                socket->disconnectFromServer();
                // Later: the window may ask something first, and by the time that is answered this socket is gone.
                if (good) QTimer::singleShot(0, this, [this, request] { emit received(request); });
            });
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        }
    });
    return true;
}

bool SingleInstance::forward(const QString &name, const CommandLine &request) {
    QLocalSocket socket;
    socket.connectToServer(address(name));
    if (!socket.waitForConnected(500)) return false;
    socket.write(request.toBytes());
    // There is nothing to wait for when the window was quicker, and has read it and closed the connection already: that is
    // no window that did not answer, which would open a second one.
    return socket.waitForBytesWritten(2000) || socket.bytesToWrite() == 0;
}
