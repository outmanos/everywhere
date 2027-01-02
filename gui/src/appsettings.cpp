#include "i18n.h"
#include "settingsfile.h"
#include "appsettings.h"
#include "resultcolors.h"

#include <QSet>
#include <QTemporaryDir>
#include <QDateTime>
#include <QSettings>
#include <algorithm>

namespace {
// Settings are kept in the "options" group; a value out of range falls back to the default.
template <typename T>
T clamped(const QVariant &v, T lo, T hi, T fallback) {
    bool ok = false;
    const int n = v.toInt(&ok);
    return ok && n >= lo && n <= hi ? static_cast<T>(n) : fallback;
}
}  // namespace

QList<Filter> defaultFilters() {
    // Everything's own filters: the search lists the extensions, and the macro is the word that stands for it (audio: and the like).
    // Each has Ctrl+Alt and the letter it starts with, except Executable, which has X because E is Everything's.
    auto make = [](const char *name, const char *query, const char *macro, const char *key) {
        Filter f{QString::fromLatin1(name), QString::fromLatin1(query), QString::fromLatin1(key)};
        f.macro = QString::fromLatin1(macro);
        return f;
    };
    return {make("Everything", "", "", "Ctrl+Alt+E"),
            make("Audio",
                 "ext:aac;ac3;adt;adts;aif;aifc;aiff;amr;ape;au;cda;dts;ec3;fla;flac;lpcm;m1a;m2a;m3u;m3u8;m4a;m4b;m4p;mid;midi;mka;mp2;mp3;mpa;mpc;oga;ogg;opus;ra;rmi;snd;wav;wax;weba;wma",
                 "audio", "Ctrl+Alt+A"),
            make("Compressed",
                 "ext:7z;ace;arj;bz2;cab;gz;gzip;jar;r00;r01;r02;r03;r04;r05;r06;r07;r08;r09;r10;r11;r12;r13;r14;r15;r16;r17;r18;r19;r20;r21;r22;r23;r24;r25;r26;r27;r28;r29;rar;tar;tgz;z;zip",
                 "zip", "Ctrl+Alt+C"),
            make("Document",
                 "ext:asm;c;cc;chm;cpp;cs;css;csv;cxx;doc;docm;docx;dot;dotm;dotx;efu;epub;h;hpp;htm;html;hxx;ini;java;js;json;lua;md;mht;mhtml;mobi;odp;ods;odt;pdf;php;pl;potm;potx;ppam;pps;ppsm;ppsx;ppt;pptm;pptx;ps1xml;pssc;pub;py;rtf;sldm;sldx;sql;tsv;txt;vb;vsd;wpd;wps;wri;xlam;xls;xlsb;xlsm;xlsx;xltm;xltx;xml;xsl",
                 "doc", "Ctrl+Alt+D"),
            make("Executable",
                 "ext:bat;cmd;exe;msi;msp;msu;ps1;scr;vbs",
                 "exe", "Ctrl+Alt+X"),
            make("Folder",
                 "folder:",
                 "dir", "Ctrl+Alt+F"),
            make("Image",
                 "ext:ani;apng;avif;avifs;bmp;bpg;cur;dds;gif;heic;heics;heif;heifs;hif;ico;jfi;jfif;jif;jpe;jpeg;jpg;jxl;jxr;pcx;png;psb;psd;svg;tga;tif;tiff;wdp;webp;wmf",
                 "image", "Ctrl+Alt+I"),
            make("Video",
                 "ext:3g2;3gp;3gp2;3gpp;amv;asf;asx;avi;bdmv;bik;d2v;divx;drc;dsa;dsm;dss;dsv;evo;f4v;flc;fli;flic;flv;hdmov;ifo;ivf;m1v;m2p;m2t;m2ts;m2v;m4v;mkv;mod;mov;mp2v;mp4;mp4v;mpe;mpeg;mpg;mpls;mpv2;mpv4;mts;ogm;ogv;ogx;pss;pva;qt;ram;ratdvd;rm;rmm;rmvb;roq;rpm;smil;smk;swf;tod;tp;tpr;ts;tts;uvu;vob;vp6;webm;wm;wmp;wmv;wmx;wvx",
                 "video", "Ctrl+Alt+V")};
}

void splitBookmarkPath(const QString &path, QString *folder, QString *name) {
    QString p = path.trimmed();
    while (p.endsWith(QLatin1Char('/'))) p.chop(1);
    const int at = p.lastIndexOf(QLatin1Char('/'));
    if (at < 0) {
        folder->clear();
        *name = p;
        return;
    }
    // Empty parts of a path ("a//b", a leading or trailing slash) are dropped.
    *name = p.mid(at + 1).trimmed();
    *folder = p.left(at).split(QLatin1Char('/'), Qt::SkipEmptyParts).join(QLatin1Char('/'));
    const QStringList parts = folder->split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList trimmed;
    for (const QString &part : parts)
        if (!part.trimmed().isEmpty()) trimmed << part.trimmed();
    *folder = trimmed.join(QLatin1Char('/'));
}

QList<Bookmark> loadBookmarks() {
    AppSettings s;
    QList<Bookmark> out;
    const int n = s.beginReadArray(QStringLiteral("bookmarks"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        Bookmark b;
        b.name = s.value(QStringLiteral("name")).toString();
        b.etp = s.value(QStringLiteral("etp")).toBool();
        b.etpHost = s.value(QStringLiteral("etpHost")).toString();
        b.linkType = clamped(s.value(QStringLiteral("linkType")), 0, 3, 0);
        b.kind = clamped(s.value(QStringLiteral("kind")), 0, 2, 0);
        b.folder = s.value(QStringLiteral("folder")).toString();
        b.state.query = s.value(QStringLiteral("query")).toString();
        b.state.filter = qMax(0, s.value(QStringLiteral("filter")).toInt());
        b.state.matchCase = s.value(QStringLiteral("matchCase")).toBool();
        b.state.wholeWord = s.value(QStringLiteral("wholeWord")).toBool();
        b.state.matchOptions = clamped(s.value(QStringLiteral("matchOptions")), 0, 31, 0);
        b.state.matchPath = s.value(QStringLiteral("matchPath")).toBool();
        b.state.regex = s.value(QStringLiteral("regex")).toBool();
        b.state.sortColumn = clamped(s.value(QStringLiteral("sortColumn")), 0, 63, 0);
        b.state.sortOrder = clamped(s.value(QStringLiteral("sortOrder")), 0, 1, 0);
        if (s.value(QStringLiteral("v2")).toInt() == 2) {
            const QStringList modes = s.value(QStringLiteral("modes")).toString().split(QLatin1Char(','));
            for (int k = 0; k < 9 && k < modes.size(); ++k) b.modes[k] = qBound(-1, modes[k].toInt(), 1);
            b.filterName = s.value(QStringLiteral("filterName")).toString();
            for (const QString &col : s.value(QStringLiteral("columns")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts)) b.columns.append(col.toInt());
            b.sortColumn = clamped(s.value(QStringLiteral("saveSort")), -1, 63, -1);
            b.sortOrder = b.state.sortOrder;
            b.view = clamped(s.value(QStringLiteral("view")), -1, 1024, -1);
            if (b.view >= 1 && b.view <= 3) b.view = b.view == 1 ? 64 : (b.view == 2 ? 128 : 256);  // saved as a mode before it was a size
            b.fileList = s.value(QStringLiteral("fileList")).toString();
            b.fileListLocal = s.value(QStringLiteral("fileListLocal")).toBool();
            b.macro = s.value(QStringLiteral("macro")).toString();
            b.key = s.value(QStringLiteral("key")).toString();
            b.icon = s.value(QStringLiteral("icon")).toString();
        } else {
            // Saved before bookmarks chose what to keep: all of the options and the sort, and the filter by number.
            b.legacy = true;
            const bool legacyModes[] = {b.state.matchCase, b.state.wholeWord, b.state.matchPath, b.state.regex, bool(b.state.matchOptions & 1),
                                        bool(b.state.matchOptions & 2), bool(b.state.matchOptions & 4), bool(b.state.matchOptions & 8), bool(b.state.matchOptions & 16)};
            for (int k = 0; k < 9; ++k) b.modes[k] = legacyModes[k] ? 1 : 0;
            b.sortColumn = b.state.sortColumn;
            b.sortOrder = b.state.sortOrder;
        }
        if (!b.name.isEmpty()) out.append(b);
    }
    s.endArray();
    return out;
}

void saveBookmarks(const QList<Bookmark> &bookmarks) {
    AppSettings s;
    s.beginWriteArray(QStringLiteral("bookmarks"), static_cast<int>(bookmarks.size()));
    for (int i = 0; i < bookmarks.size(); ++i) {
        s.setArrayIndex(i);
        const Bookmark &b = bookmarks[i];
        s.setValue(QStringLiteral("kind"), b.kind);
        s.setValue(QStringLiteral("etp"), b.etp);
        s.setValue(QStringLiteral("etpHost"), b.etpHost);
        s.setValue(QStringLiteral("linkType"), b.linkType);
        s.setValue(QStringLiteral("name"), b.name);
        s.setValue(QStringLiteral("folder"), b.folder);
        s.setValue(QStringLiteral("query"), b.state.query);
        s.setValue(QStringLiteral("filter"), b.state.filter);
        s.setValue(QStringLiteral("matchCase"), b.state.matchCase);
        s.setValue(QStringLiteral("wholeWord"), b.state.wholeWord);
        s.setValue(QStringLiteral("matchOptions"), b.state.matchOptions);
        s.setValue(QStringLiteral("matchPath"), b.state.matchPath);
        s.setValue(QStringLiteral("regex"), b.state.regex);
        s.setValue(QStringLiteral("sortColumn"), b.state.sortColumn);
        s.setValue(QStringLiteral("sortOrder"), b.sortColumn >= 0 ? b.sortOrder : b.state.sortOrder);
        s.setValue(QStringLiteral("v2"), 2);
        QStringList modes;
        for (int m : b.modes) modes << QString::number(m);
        s.setValue(QStringLiteral("modes"), modes.join(QLatin1Char(',')));
        s.setValue(QStringLiteral("filterName"), b.filterName);
        QStringList columns;
        for (int col : b.columns) columns << QString::number(col);
        s.setValue(QStringLiteral("columns"), columns.join(QLatin1Char(',')));
        s.setValue(QStringLiteral("saveSort"), b.sortColumn);
        s.setValue(QStringLiteral("view"), b.view);
        s.setValue(QStringLiteral("fileList"), b.fileList);
        s.setValue(QStringLiteral("fileListLocal"), b.fileListLocal);
        s.setValue(QStringLiteral("macro"), b.macro);
        s.setValue(QStringLiteral("key"), b.key);
        s.setValue(QStringLiteral("icon"), b.icon);
    }
    s.endArray();
}

QString Omission::term() const {
    if (disabled) return {};
    const QString t = kind == FilePath || kind == FolderPath ? text : text.trimmed();
    if (t.isEmpty() || (kind != Filter && t.contains(QLatin1Char('"')))) return {};
    switch (kind) {
    case Extension: {
        QString ext = t;
        if (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
        return ext.contains(QLatin1Char(' ')) || ext.isEmpty() ? QString() : QStringLiteral("!ext:%1").arg(ext);
    }
    // The matching folder and everything at any depth below it (`**` crosses folders, `*` does not).
    // One without a wildcard is a part of the path, as in a search.
    case Pattern: if (!t.contains(QLatin1Char('*')) && !t.contains(QLatin1Char('?'))) return QStringLiteral("!path:\"%1\"").arg(t);
        return QStringLiteral("!wildcards:path:\"%1\" !wildcards:path:\"%1/**\"").arg(t);
    case Filter: {
        // A search inside a group; a group mark in the text could end it early.
        if (!filterUsable(t)) return {};
        const QString only = scope == Files ? QStringLiteral("file: ") : scope == Folders ? QStringLiteral("folder: ") : QString();
        return only.isEmpty() ? QStringLiteral("!<%1>").arg(t) : QStringLiteral("!<%1<%2>>").arg(only, t);
    }
    default: {
        QString p = t;
#ifdef Q_OS_WIN
        p = QDir::fromNativeSeparators(p);
#endif
        while (p.size() > 1 && p.endsWith(QLatin1Char('/'))) p.chop(1);
        if (kind == FilePath) return QStringLiteral("!<file: whole:path:\"%1\">").arg(p);
        const QString prefix = p.endsWith(QLatin1Char('/')) ? p : p + QLatin1Char('/');
        if (kind == FolderPath) return QStringLiteral("!<<folder: whole:path:\"%1\"> | startwith:path:\"%2\">").arg(p, prefix);
        return QStringLiteral("!<whole:path:\"%1\" | startwith:path:\"%2\">").arg(p, prefix);
    }
    }
}

bool Omission::filterUsable(const QString &text) {
    const QString t = text.trimmed();
    if (t.isEmpty()) return false;
    int depth = 0;
    bool quoted = false;
    for (int i = 0; i < t.size(); ++i) {
        const QChar c = t.at(i);
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
            continue;
        }
        if (quoted) continue;
        if (c != QLatin1Char('<') && c != QLatin1Char('>')) continue;
        if (i > 0 && t.at(i - 1) == QLatin1Char(':')) continue;                                  // size:>1gb
        if (i > 1 && t.at(i - 1) == QLatin1Char('=') && (t.at(i - 2) == QLatin1Char('<') || t.at(i - 2) == QLatin1Char('>'))) continue;
        if (c == QLatin1Char('<')) ++depth;
        else if (--depth < 0) return false;
    }
    return depth == 0 && !quoted;
}

QString omissionTerms(const QList<Omission> &omissions) {
    QString out;
    for (const Omission &o : omissions) {
        const QString term = o.term();
        if (!term.isEmpty()) out += QLatin1Char(' ') + term;
    }
    return out;
}

// Current: v2|kind|scope|added|disabled|text. Earlier character-prefixed formats still load.
QList<Omission> loadOmissions() {
    QList<Omission> out;
    for (const QString &line : AppSettings().value(QStringLiteral("omissions")).toStringList()) {
        if (line.size() < 3) continue;
        if (line.startsWith(QLatin1String("v2|"))) {
            if (line.count(QLatin1Char('|')) < 5) continue;
            bool kindOk = false, scopeOk = false, dateOk = false, disabledOk = false;
            Omission o;
            o.kind = line.section(QLatin1Char('|'), 1, 1).toInt(&kindOk);
            o.scope = line.section(QLatin1Char('|'), 2, 2).toInt(&scopeOk);
            o.added = line.section(QLatin1Char('|'), 3, 3).toLongLong(&dateOk);
            const int disabled = line.section(QLatin1Char('|'), 4, 4).toInt(&disabledOk);
            o.text = line.section(QLatin1Char('|'), 5);
            if (!kindOk || o.kind < Omission::Path || o.kind > Omission::FilePath || !scopeOk || o.scope < 0 || o.scope > 2 ||
                !dateOk || !disabledOk || (disabled != 0 && disabled != 1) || o.text.isEmpty()) continue;
            o.disabled = disabled != 0;
            out.append(o);
            continue;
        }
        const QChar letter = line.at(0);
        Omission o;
        o.kind = letter == QLatin1Char('e') ? Omission::Extension : letter == QLatin1Char('w') ? Omission::Pattern : letter == QLatin1Char('f') ? Omission::Filter : Omission::Path;
        if (line.at(1) == QLatin1Char('|')) {
            const QStringList parts = line.split(QLatin1Char('|')).mid(0, 3);
            if (parts.size() < 3) continue;
            const int head = parts.join(QLatin1Char('|')).size() + 1;
            o.scope = qBound(0, parts[1].toInt(), 2);
            o.added = parts[2].toLongLong();
            o.text = line.mid(head);
        } else {
            o.text = line.mid(2);
        }
        if (!o.text.isEmpty()) out.append(o);
    }
    return out;
}

void saveOmissions(const QList<Omission> &omissions) {
    QStringList lines;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const Omission &o : omissions) {
        lines << QStringLiteral("v2|%1|%2|%3|%4|%5").arg(o.kind).arg(o.scope).arg(o.added ? o.added : now).arg(o.disabled ? 1 : 0).arg(o.text);
    }
    AppSettings().setValue(QStringLiteral("omissions"), lines);
}

QString keyScopeName(KeyScope scope) {
    switch (scope) {
    case KeyScope::ResultList: return QStringLiteral("Result List");
    case KeyScope::SearchEdit: return QStringLiteral("Search Edit");
    default: return QStringLiteral("Global");
    }
}

QString KeyBinding::text() const {
    const QString k = key.toString(QKeySequence::PortableText);
    return scope == KeyScope::Global ? k : QLatin1Char('[') + keyScopeName(scope) + QLatin1Char(']') + k;
}

KeyBinding KeyBinding::parse(const QString &text) {
    KeyBinding b;
    QString rest = text;
    for (KeyScope s : {KeyScope::Global, KeyScope::ResultList, KeyScope::SearchEdit}) {
        const QString tag = QLatin1Char('[') + keyScopeName(s) + QLatin1Char(']');
        if (text.startsWith(tag)) {
            b.scope = s;
            rest = text.mid(tag.size());
            break;
        }
    }
    b.key = QKeySequence::fromString(rest, QKeySequence::PortableText);
    return b;
}

QStringList loadHistory() { return AppSettings().value(QStringLiteral("history")).toStringList(); }
void saveHistory(const QStringList &history) { AppSettings().setValue(QStringLiteral("history"), history); }

SearchStats loadSearchStats() {
    SearchStats out;
    AppSettings s;
    const int n = s.beginReadArray(QStringLiteral("historyStats"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        const QString text = s.value(QStringLiteral("search")).toString();
        if (text.isEmpty()) continue;
        out[text] = {s.value(QStringLiteral("count")).toInt(), s.value(QStringLiteral("last")).toLongLong()};
    }
    s.endArray();
    return out;
}

void saveSearchStats(const SearchStats &stats) {
    AppSettings s;
    s.beginWriteArray(QStringLiteral("historyStats"), static_cast<int>(stats.size()));
    int i = 0;
    for (auto it = stats.begin(); it != stats.end(); ++it, ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("search"), it.key());
        s.setValue(QStringLiteral("count"), it.value().count);
        s.setValue(QStringLiteral("last"), it.value().last);
    }
    s.endArray();
}

QStringList Options::dateFormatNames() {
    return {QStringLiteral("2026-11-13 14:05"), QStringLiteral("2026-11-13 14:05:09"), QStringLiteral("13/11/2026 14:05"),
            QStringLiteral("11/13/2026 2:05 PM"), I18n::text("System default")};
}

QString Options::dateFormatPattern(int index) {
    switch (index) {
    case 1: return QStringLiteral("yyyy-MM-dd HH:mm:ss");
    case 2: return QStringLiteral("dd/MM/yyyy HH:mm");
    case 3: return QStringLiteral("MM/dd/yyyy h:mm AP");
    case 4: return {};
    default: return QStringLiteral("yyyy-MM-dd HH:mm");
    }
}

const QList<Options::ContextItem> &Options::contextItems() {
    static const QList<ContextItem> list = {
        {"Open (Folders)", 1, true}, {"Open (Files)", 1, true}, {"Open Path", 1, true}, {"Search Column Value", 2, false},
        {"Search in Everywhere", 2, false}, {"Search in Everywhere (New Tab)", 2, false}, {"Search in Everywhere (New Window)", 2, false},
        {"Explore in Everywhere", 2, false}, {"Copy Name", 1, false}, {"Copy Path", 2, false}, {"Copy Column Value", 2, false},
        {"Copy Full Path", 1, false}, {"Parent Folders", 2, false}, {"Set Run Count...", 1, false}, {"Omit", 1, false}, {"Temporarily Omit", 1, false},
    };
    return list;
}

const QList<Options::BoolOption> &Options::boolOptions() {
    static const QList<BoolOption> list = {
        {"optionsTooltips", &Options::optionsTooltips, "advanced", "Show tooltips in Options", ""},
        {"resultTooltips", &Options::resultTooltips, "advanced", "Show result tooltips", ""},
        {"fileListShellMenu", &Options::fileListShellMenu, "advanced", "Windows context menu for file list items", "Off: a simple menu that does not ask the files, which may not be on this machine."},
        {"fileListPreview", &Options::fileListPreview, "advanced", "Preview file list items", "Off: the Preview pane shows a file list item's details only."},
        {"fileListIcons", &Options::fileListIcons, "advanced", "Icons of their own for file list items", "On: programs, shortcuts and icons in a file list get the icon the file holds, which reads the file."},
        {"fileListThumbnails", &Options::fileListThumbnails, "advanced", "Thumbnails for file list items", "On: pictures in a file list get thumbnails, which reads the files."},
        {"runInBackground", &Options::runInBackground, "ui", "Run in &background", "Closing the window hides it; a new launch or desktop hotkey shows it again"},
        {"titleBarShowsTitle", &Options::titleBarShowsTitle, "appearance", "Show the window title in the title bar", ""},
        {"menuBarInTitleBar", &Options::menuBarInTitleBar, "appearance", "Menu bar in the &title bar (experimental)", ""},
        {"showTrayIcon", &Options::showTrayIcon, "ui", "Show tray &icon", ""},
        {"singleClickTray", &Options::singleClickTray, "ui", "Single click &tray", ""},
        {"newWindowFromTray", &Options::newWindowFromTray, "ui", "Create a new &window from the system tray", ""},
        {"newWindowOnRun", &Options::newWindowOnRun, "ui", "Create a &new window when running Everywhere", ""},
        {"startOnLogin", &Options::startOnLogin, "general", "&Start Everywhere on system startup", "Adds a launcher to ~/.config/autostart"},
        {"backslashPaths", &Options::backslashPaths, "windows-results", "Show paths with backslashes", "Paths are shown and copied with backslashes, as Windows writes them, instead of forward slashes. Searches accept either."},
        {"everythingIpc", &Options::everythingIpc, "general", "Let programs that use Everything use Everywhere", "Lets programs that use Everything's search (such as Start11) to use Everywhere's instead."},
        {"startMenuShortcut", &Options::startMenuShortcut, "general", "S&tart menu shortcut", "Adds a launcher to ~/.local/share/applications"},
        {"desktopShortcut", &Options::desktopShortcut, "general", "D&esktop shortcut", "Adds a launcher to the Desktop folder"},
        {"folderContextMenu", &Options::folderContextMenu, "general", "Show Search Everywhere folder context &menu item", "Adds Search Everywhere... to the menu of a folder in File Explorer."},
        {"urlProtocol", &Options::urlProtocol, "general", "es: URL &protocol", "Opens Everywhere from es: links, searching for what the link names."},
        {"checkUpdates", &Options::checkUpdates, "general", "Check for &updates on startup", "Looks for a newer release of Everywhere when it starts, and says so in the status bar."},
        {"efuAssociation", &Options::efuAssociation, "general", "EFU &file association", "Opens EFU file lists in Everywhere."},
#ifndef Q_OS_WIN
        {"desktopSearch", &Options::desktopSearch, "general", "Show results in the desktop's own searc&h", "KRunner in KDE Plasma and the overview in GNOME also show what Everywhere finds. The desktop may need a new login to notice."},
#endif
        {"escapeCloses", &Options::escapeCloses, "general", "Escape in an empty search box closes the window", ""},
        {"searchAsYouType", &Options::searchAsYouType, "search0", "&Search as you type", "Off: results update when Enter is pressed in the search box"},
        {"selectSearchOnClick", &Options::selectSearchOnClick, "search", "Select search on &mouse click", ""},
        {"focusSearchOnActivate", &Options::focusSearchOnActivate, "search", "Focus search on acti&vate", ""},
        // The same setting as Home > Search > (Use last value); the Options window keeps the two in step.
        {"homeSearchLast", &Options::homeSearchLast, "search", "&Remember last search", ""},
        {"wholeFilenameWildcards", &Options::wholeFilenameWildcards, "search", "Match &whole filename when using wildcards", "Off: a wildcard may match anywhere in a name"},
        {"operatorWords", &Options::operatorWords, "search", "Allow &literal operators", "Treat the words AND, OR and NOT as search operators; quote them to look for the words"},
        {"replaceSlashes", &Options::replaceSlashes, "search", "Replace &forward slashes with backslashes", "Can cause issues when searching for filenames that include a / character"},
        {"historyEnabled", &Options::historyEnabled, "history1", "&Enable search history", ""},
        {"historySuggestionsAlways", &Options::historySuggestionsAlways, "history2", "Always show search su&ggestions", "Off: suggestions are shown when asked for (Search > Search Suggestions)"},
        {"hideResultsWhenEmpty", &Options::hideResultsWhenEmpty, "results", "&Hide results when the search is empty", ""},
        {"clearSelectionOnSearch", &Options::clearSelectionOnSearch, "results", "Clear selectio&n on search", "When off, what was selected stays selected if it is still found"},
        {"closeWindowOnOpen", &Options::closeWindowOnOpen, "results", "&Close window on execute", ""},
        {"openPathOnPathClick", &Options::openPathOnPathClick, "results", "Open &path with double click in path column", "Double-click or Enter while the Path cell is current"},
        {"dragPathAsText", &Options::dragPathAsText, "results", "Drag path te&xt from the path column", "Dragging from a Path cell gives the folder paths as text instead of the files"},
        {"autoScrollDrag", &Options::autoScrollDrag, "results", "Automatically scroll &view", ""},
        // No page: Options > Advanced only.
        {"toggleFromTray", &Options::toggleFromTray, "advanced", "", ""},
        {"copyFolderSlash", &Options::copyFolderSlash, "advanced", "", ""},
        {"resetScrollOnSearch", &Options::resetScrollOnSearch, "advanced", "", ""},
        {"closeOnDeactivate", &Options::closeOnDeactivate, "advanced", "", ""},
        {"dupeGroupColors", &Options::dupeGroupColors, "advanced", "", ""},
        {"tabsInsertAfterCurrent", &Options::tabsInsertAfterCurrent, "advanced", "", ""},
        {"tabsCloseWindowWithLast", &Options::tabsCloseWindowWithLast, "advanced", "", ""},
        {"tabsDoubleClickClose", &Options::tabsDoubleClickClose, "advanced", "", ""},
        {"middleClickOpensPath", &Options::middleClickOpensPath, "advanced", "", ""},
        {"sizeCeil", &Options::sizeCeil, "advanced", "", ""},
        {"efuFolderSlash", &Options::efuFolderSlash, "advanced", "", ""},
        {"tsvFolderSlash", &Options::tsvFolderSlash, "advanced", "", ""},
        {"txtFolderSlash", &Options::txtFolderSlash, "advanced", "", ""},
        {"quoteCopiedPaths", &Options::quoteCopiedPaths, "results", "Double &quote copy as path", ""},
        {"selectExtensionWhenRenaming", &Options::selectExtensionWhenRenaming, "results", "Do not select &extension when renaming", "", true},
        {"dateNewestFirst", &Options::dateNewestFirst, "results", "Sort &date descending first", ""},
        {"sizeLargestFirst", &Options::sizeLargestFirst, "results", "Sort &size descending first", ""},
        {"dupeLines", &Options::dupeLines, "results", "Show duplicate &group lines", "Find Duplicates: a line above the first result of each group, while the results are sorted by its property"},
        {"dupeKeepSort", &Options::dupeKeepSort, "results", "&Keep sort when finding duplicates", "Off: Find Duplicates sorts the results by its property, so each group is together"},
        {"fullRowSelect", &Options::fullRowSelect, "results", "&Full row select", "When off, only the Name column is selectable"},
        {"rowMouseover", &Options::rowMouseover, "view", "Show row &mouseover", ""},
        {"highlightTerms", &Options::highlightTerms, "view", "Show &highlighted search terms", ""},
        {"itemInStatusBar", &Options::itemInStatusBar, "view", "Show selected item in status &bar", ""},
        {"totalSizeInStatusBar", &Options::totalSizeInStatusBar, "view", "Show total si&ze in status bar", "The size of the selection, or of all the results when nothing is selected"},
        {"searchTimeInStatusBar", &Options::searchTimeInStatusBar, "view", "Show search time in status bar", "How long the last search took, in ms"},
        {"omitResultsOnStart", &Options::omitResultsOnStart, "general", "Result omissions are on in a new window", "Index > Enable Result Omissions turns them on and off for the window that is open"},
        {"openSearchesInTabs", &Options::openSearchesInTabs, "ui", "&Open searches in tabs", "Otherwise it replaces the search of the current tab"},
        {"switchToNewTabs", &Options::switchToNewTabs, "ui", "Switch to new search tabs i&mmediately", ""},
    };
    return list;
}

Options Options::load() {
    AppSettings s;
    return loadFrom(s);
}

Options Options::loadFrom(QSettings &s) {
    const Options d;
    Options o;
    s.beginGroup(QStringLiteral("options"));
    o.language = s.value(QStringLiteral("language"), d.language).toString();
    o.restoreTabs = s.value(QStringLiteral("restoreTabs"), d.restoreTabs).toBool();
    o.globalHotkey = s.value(QStringLiteral("globalHotkey")).toString();
    o.hotkeyNewWindow = s.value(QStringLiteral("hotkeyNewWindow")).toString().left(64);
    o.hotkeyToggle = s.value(QStringLiteral("hotkeyToggle")).toString().left(64);
    for (const BoolOption &b : boolOptions()) o.*(b.member) = s.value(QString::fromLatin1(b.key), d.*(b.member)).toBool();
    // Up to 1.0.1 the extension was selected unless told otherwise.
    if (!s.contains(QStringLiteral("renameDefaults"))) o.selectExtensionWhenRenaming = d.selectExtensionWhenRenaming;
    o.homeSearch = s.value(QStringLiteral("homeSearch")).toString();
    s.beginGroup(QStringLiteral("contextShow"));
    for (const QString &key : s.childKeys()) {
        const int v = s.value(key).toInt();
        if (v >= 1 && v <= 3) o.contextShow.insert(key, v);
    }
    s.endGroup();
    s.beginGroup(QStringLiteral("customCommands"));
    for (const QString &key : s.childKeys())
        if (!s.value(key).toString().isEmpty()) o.customCommands.insert(key, s.value(key).toString());
    s.endGroup();
    o.homeFilter = s.value(QStringLiteral("homeFilter")).toString();
    o.homeSearchLast = s.value(QStringLiteral("homeSearchLast"), d.homeSearchLast).toBool();
    // A filter chosen before this setting existed stays chosen.
    o.homeFilterLast = s.value(QStringLiteral("homeFilterLast"), o.homeFilter.isEmpty() && d.homeFilterLast).toBool();
    o.homeColumnsLast = s.value(QStringLiteral("homeColumnsLast"), d.homeColumnsLast).toBool();
    o.homeSortLast = s.value(QStringLiteral("homeSortLast"), d.homeSortLast).toBool();
    o.homeView = clamped(s.value(QStringLiteral("homeView")), -1, 4096, d.homeView);
    o.homeIndex = clamped(s.value(QStringLiteral("homeIndex")), -1, 2, d.homeIndex);
    o.homeFileList = s.value(QStringLiteral("homeFileList")).toString().left(4096);
    o.homeEtpServer = s.value(QStringLiteral("homeEtpServer")).toString().left(1024);
    o.homeLinkType = qBound(0, s.value(QStringLiteral("homeLinkType"), 0).toInt(), 3);
    {
        o.homeColumns.clear();
        for (const QString &c : s.value(QStringLiteral("homeColumns")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const int column = c.toInt();
            if (column >= 0 && column < 128 && !o.homeColumns.contains(column)) o.homeColumns << column;
        }
        if (o.homeColumns.isEmpty()) o.homeColumns = d.homeColumns;
    }
    {
        s.beginGroup(QStringLiteral("look"));
        for (const QString &k : s.childKeys()) {
            const QString v = s.value(k).toString();
            if (!v.isEmpty() && v.size() < 200) o.look.insert(QString(k).replace(QLatin1Char('~'), QLatin1Char('/')), v);
        }
        s.endGroup();
    }
    {
        const QStringList rules = s.value(QStringLiteral("homeRules")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (int i = 0; i < o.homeRules.size() && i < rules.size(); ++i) o.homeRules[i] = qBound(0, rules[i].toInt(), 2);
    }
    o.titleFormat = s.value(QStringLiteral("titleFormat"), d.titleFormat).toString();
    o.menuHelpInStatusBar = s.value(QStringLiteral("menuHelpInStatusBar"), d.menuHelpInStatusBar).toBool();
    o.statusFormat = s.value(QStringLiteral("statusFormat"), d.statusFormat).toString();
    o.statusSelectionFormat = s.value(QStringLiteral("statusSelectionFormat"), d.statusSelectionFormat).toString();
    // The texts these were saved as before the default said "items".
    if (o.statusFormat == QLatin1String("$o objects")) o.statusFormat = d.statusFormat;
    if (o.statusSelectionFormat == QLatin1String("$x of $o objects selected$z?{, $z}")) o.statusSelectionFormat = d.statusSelectionFormat;
    o.statusItemFormat = s.value(QStringLiteral("statusItemFormat"), d.statusItemFormat).toString();
    if (o.statusSelectionFormat == QLatin1String("$x of $o items selected$z?{, $z}")) o.statusSelectionFormat = d.statusSelectionFormat;
    if (o.statusItemFormat == QLatin1String("$f  -  $s  -  $m") || o.statusItemFormat == QLatin1String("$o items   |   Size: $s   |   Path: $p")) o.statusItemFormat = d.statusItemFormat;
    o.externalFileManager = s.value(QStringLiteral("externalFileManager")).toString();
    o.customDateFormat = s.value(QStringLiteral("customDateFormat")).toString();
    o.fontFamily = s.value(QStringLiteral("fontFamily")).toString();
    o.sizeStandard = clamped(s.value(QStringLiteral("sizeStandard")), 0, 2, d.sizeStandard);
    o.uiScalePercent = clamped(s.value(QStringLiteral("uiScalePercent")), 75, 200, d.uiScalePercent);
    o.openManyWarning = clamped(s.value(QStringLiteral("openManyWarning")), 0, 1000000, d.openManyWarning);
    o.sizeAlign = clamped(s.value(QStringLiteral("sizeAlign")), 0, 3, d.sizeAlign);
    o.dateAlign = clamped(s.value(QStringLiteral("dateAlign")), 0, 3, d.dateAlign);
    o.wrapFocus = clamped(s.value(QStringLiteral("wrapFocus")), 0, 2, d.wrapFocus);
    o.pasteLines = clamped(s.value(QStringLiteral("pasteLines")), 0, 1, d.pasteLines);
    {
        const int enter = clamped(s.value(QStringLiteral("searchEnter")), 0, 7, d.searchEnter);
        o.searchEnter = enter == 2 ? d.searchEnter : enter;
    }
    o.durationFormat = s.value(QStringLiteral("durationFormat")).toString();
    o.previewExcludeFiles = s.value(QStringLiteral("previewExcludeFiles")).toString();
    o.previewExcludeFolders = s.value(QStringLiteral("previewExcludeFolders")).toString();
    o.thumbnailExcludeFiles = s.value(QStringLiteral("thumbnailExcludeFiles")).toString();
    o.thumbnailExcludeFolders = s.value(QStringLiteral("thumbnailExcludeFolders")).toString();
    o.historyKeep = clamped(s.value(QStringLiteral("historyKeep")), 10, 1000, d.historyKeep);
    o.historyDaysOn = s.value(QStringLiteral("historyDaysOn"), d.historyDaysOn).toBool();
    o.historyDays = clamped(s.value(QStringLiteral("historyDays")), 1, 36500, d.historyDays);
    o.runHistoryDaysOn = s.value(QStringLiteral("runHistoryDaysOn"), d.runHistoryDaysOn).toBool();
    o.runHistoryDays = clamped(s.value(QStringLiteral("runHistoryDays")), 1, 36500, d.runHistoryDays);
    o.historySort = clamped(s.value(QStringLiteral("historySort")), 0, 2, d.historySort);
    o.alwaysShowTabs = s.value(QStringLiteral("alwaysShowTabs"), d.alwaysShowTabs).toBool();
    o.colorScheme = clamped(s.value(QStringLiteral("colorScheme")), 0, 2, d.colorScheme);
    o.alternateRows = s.value(QStringLiteral("alternateRows"), d.alternateRows).toBool();
    o.showGrid = s.value(QStringLiteral("showGrid"), d.showGrid).toBool();
    o.showStatusBar = s.value(QStringLiteral("showStatusBar"), d.showStatusBar).toBool();
    o.showFilterBar = s.value(QStringLiteral("showFilterBar"), d.showFilterBar).toBool();
    o.rowHeight = clamped(s.value(QStringLiteral("rowHeight")), 14, 64, d.rowHeight);
    o.fontOffset = clamped(s.value(QStringLiteral("fontOffset")), -4, 12, d.fontOffset);
    o.tooltipInitialMs = clamped(s.value(QStringLiteral("tooltipInitialMs")), 0, 32767, d.tooltipInitialMs);
    const QVariant detailedTips = s.value(QStringLiteral("detailedResultTooltips"));
    const QString detailedText = detailedTips.toString().toLower();
    o.detailedResultTooltips = detailedText == QLatin1String("true") || detailedText == QLatin1String("false") ? static_cast<int>(detailedTips.toBool()) : clamped(detailedTips, 0, 4, d.detailedResultTooltips);
    o.tooltipReshowMs = clamped(s.value(QStringLiteral("tooltipReshowMs")), 0, 32767, d.tooltipReshowMs);
    o.tooltipDurationMs = clamped(s.value(QStringLiteral("tooltipDurationMs")), 0, 32767, d.tooltipDurationMs);
    o.resultTooltipInitialMs = clamped(s.value(QStringLiteral("resultTooltipInitialMs")), 0, 32767, d.resultTooltipInitialMs);
    o.detailedTooltipInitialMs = clamped(s.value(QStringLiteral("detailedTooltipInitialMs")), 0, 32767, d.detailedTooltipInitialMs);
    o.tooltipTheme = clamped(s.value(QStringLiteral("tooltipTheme")), 0, 2, d.tooltipTheme);
    o.tooltipFontFamily = s.value(QStringLiteral("tooltipFontFamily")).toString().left(256);
    o.columnColors = ResultColors::toJson(ResultColors::columnsFrom(s.value(QStringLiteral("columnColors")).toString()));
    o.colorFilters = ResultColors::toJson(ResultColors::filtersFrom(s.value(QStringLiteral("colorFilters")).toString()));
    o.tooltipBorderColor = Look::hexColorText(s.value(QStringLiteral("tooltipBorderColor")).toString());
    o.tooltipBorderDarkColor = Look::hexColorText(s.value(QStringLiteral("tooltipBorderDarkColor")).toString());
    o.tooltipBackgroundColor = Look::hexColorText(s.value(QStringLiteral("tooltipBackgroundColor")).toString());
    o.tooltipBackgroundDarkColor = Look::hexColorText(s.value(QStringLiteral("tooltipBackgroundDarkColor")).toString());
    o.tooltipForegroundColor = Look::hexColorText(s.value(QStringLiteral("tooltipForegroundColor")).toString());
    o.tooltipForegroundDarkColor = Look::hexColorText(s.value(QStringLiteral("tooltipForegroundDarkColor")).toString());
    o.tooltipFontPixels = clamped(s.value(QStringLiteral("tooltipFontPixels")), 0, 512, d.tooltipFontPixels);
    o.resultTooltipMaxWidth = clamped(s.value(QStringLiteral("resultTooltipMaxWidth")), 0, 32767, d.resultTooltipMaxWidth);
    o.pluginsEnabled = s.value(QStringLiteral("pluginsEnabled"), d.pluginsEnabled).toBool();
    for (const QString &plugin : s.value(QStringLiteral("pluginsOn")).toStringList().mid(0, 256))
        if (plugin.size() <= 400 && plugin.count(QLatin1Char('|')) == 1) o.pluginsOn << plugin;
    for (const QString &property : s.value(QStringLiteral("detailedTooltipProperties")).toStringList().mid(0, 256))
        if (!property.trimmed().isEmpty() && property.trimmed().size() <= 128) o.detailedTooltipProperties << property.trimmed();
    o.filterBoxLeft = s.value(QStringLiteral("filterBoxLeft"), d.filterBoxLeft).toBool();
    o.searchDelayMs = clamped(s.value(QStringLiteral("searchDelayMs")), 0, 2000, d.searchDelayMs);
    o.operatorPrecedence = clamped(s.value(QStringLiteral("operatorPrecedence")), 0, 1, d.operatorPrecedence);
    o.refreshSeconds = clamped(s.value(QStringLiteral("refreshSeconds")), 1, 60, d.refreshSeconds);
    o.dragAction = clamped(s.value(QStringLiteral("dragAction")), 0, 2, d.dragAction);
    o.splitColumns = clamped(s.value(QStringLiteral("splitColumns")), 1, 3, d.splitColumns);
    o.splitRows = clamped(s.value(QStringLiteral("splitRows")), 1, 2, d.splitRows);
    o.keepRunHistory = s.value(QStringLiteral("keepRunHistory"), d.keepRunHistory).toBool();
    o.readBudgetMb = clamped(s.value(QStringLiteral("readBudgetMb")), 1, 16384, d.readBudgetMb);
    o.readSeconds = clamped(s.value(QStringLiteral("readSeconds")), 1, 120, d.readSeconds);
    o.readFileMb = clamped(s.value(QStringLiteral("readFileMb")), 1, 1024, d.readFileMb);
    o.readPatternMb = clamped(s.value(QStringLiteral("readPatternMb")), 1, 256, d.readPatternMb);
    o.singleClickOpen = clamped(s.value(QStringLiteral("singleClickOpen")), 0, 2, d.singleClickOpen);
    o.underlineTitles = clamped(s.value(QStringLiteral("underlineTitles")), 0, 3, d.underlineTitles);
    o.sizeFormat = clamped(s.value(QStringLiteral("sizeFormat")), 0, 3, d.sizeFormat);
    o.dateFormat = clamped(s.value(QStringLiteral("dateFormat")), 0, int(dateFormatNames().size()) - 1, d.dateFormat);
    o.thousands = s.value(QStringLiteral("thousands"), d.thousands).toBool();
    // Every option is saved, chosen or not: what 1.0.0 saved as its own default becomes the system's way, once.
    if (!s.contains(QStringLiteral("systemDefaults"))) {
        if (o.dateFormat == 0) o.dateFormat = d.dateFormat;
        if (o.dragAction == 0) o.dragAction = d.dragAction;
    }
    o.showPreview = s.value(QStringLiteral("showPreview"), d.showPreview).toBool();
    o.thumbnailSize = s.contains(QStringLiteral("thumbnailSize")) ? clamped(s.value(QStringLiteral("thumbnailSize")), 0, Options::MaxThumbnail, 0)
                                                                    // before sizes were free: a mode
                                                                    : Options::ThumbnailPresets[clamped(s.value(QStringLiteral("viewMode")), 0, 3, 0)];
    if (o.thumbnailSize > 0 && o.thumbnailSize < Options::MinThumbnail) o.thumbnailSize = Options::MinThumbnail;
    o.lastThumbnailSize = clamped(s.value(QStringLiteral("lastThumbnailSize")), Options::MinThumbnail, Options::MaxThumbnail, d.lastThumbnailSize);
    o.previewPosition = clamped(s.value(QStringLiteral("previewPosition")), 0, 1, d.previewPosition);
    o.previewTextKb = clamped(s.value(QStringLiteral("previewTextKb")), 1, 1024, d.previewTextKb);
    o.sortColumn = clamped(s.value(QStringLiteral("sortColumn")), 0, 63, d.sortColumn);
    o.sortOrder = clamped(s.value(QStringLiteral("sortOrder")), 0, 1, d.sortOrder);
    s.beginGroup(QStringLiteral("shortcuts"));
    for (const QString &key : s.allKeys()) o.shortcuts.insert(key, s.value(key).toString());
    s.endGroup();
    const int nf = s.beginReadArray(QStringLiteral("filters"));
    if (nf > 0) {
        o.filters.clear();
        for (int i = 0; i < nf; ++i) {
            s.setArrayIndex(i);
            const QString name = s.value(QStringLiteral("name")).toString();
            if (name.isEmpty()) continue;
            Filter f;
            f.name = name;
            f.query = s.value(QStringLiteral("query")).toString();
            if (s.contains(QStringLiteral("key"))) {
                f.key = s.value(QStringLiteral("key")).toString();
            } else {
                // Saved before filters had keys: a default filter gets its default key, any other none.
                for (const Filter &d : defaultFilters())
                    if (d.name == f.name && (d.query == f.query || d.macro + QLatin1Char(':') == f.query)) f.key = d.key;
            }
            auto mode = [&s](const char *key) { return clamped(s.value(QString::fromLatin1(key)), -1, 1, -1); };
            f.matchCase = mode("matchCase");
            f.wholeWord = mode("wholeWord");
            f.matchPath = mode("matchPath");
            f.regex = mode("regex");
            f.macro = s.value(QStringLiteral("macro")).toString();
            // A default filter saved when it searched "audio:" and had no macro becomes Everything's: the extensions and the macro.
            if (f.macro.isEmpty())
                for (const Filter &d : defaultFilters())
                    if (d.name == f.name && (d.query == f.query || d.macro + QLatin1Char(':') == f.query)) { f.query = d.query; f.macro = d.macro; }
            for (const QString &col : s.value(QStringLiteral("columns")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts)) f.columns.append(col.toInt());
            f.sortColumn = clamped(s.value(QStringLiteral("sortColumn")), -1, 63, -1);
            f.sortOrder = clamped(s.value(QStringLiteral("sortOrder")), 0, 1, 0);
            f.view = clamped(s.value(QStringLiteral("view")), -1, 1024, -1);
            for (int k = 0; k < 5; ++k) f.options[k] = mode(QByteArray("option" + QByteArray::number(k)).constData());
            o.filters.append(f);
        }
    }
    s.endArray();
    if (o.filters.isEmpty()) o.filters = defaultFilters();
    s.endGroup();
    // The visible columns have always been kept under "columns" at the top level.
    const QStringList shown = s.value(QStringLiteral("columns")).toStringList();
    if (!shown.isEmpty()) {
        o.columns.clear();
        for (const QString &c : shown) o.columns.append(c.toInt());
    }
    return o;
}

Options Options::withChanges(const Options &from, const Options &to, bool ofWindow) const {
    static const QSet<QString> windows = {QStringLiteral("columns"), QStringLiteral("options/columns"), QStringLiteral("options/sortColumn"), QStringLiteral("options/sortOrder"),
                                           QStringLiteral("options/showPreview"), QStringLiteral("options/thumbnailSize"), QStringLiteral("options/lastThumbnailSize"),
                                           QStringLiteral("options/splitColumns"), QStringLiteral("options/splitRows"), QStringLiteral("options/showStatusBar"), QStringLiteral("options/showFilterBar")};
    // As they are written to the settings file, so that none is left out.
    QTemporaryDir place;
    if (!place.isValid()) return ofWindow ? to : *this;  // without a name of its own each of the three would be the same file
    QSettings mine(place.filePath(QStringLiteral("mine")), QSettings::IniFormat), before(place.filePath(QStringLiteral("before")), QSettings::IniFormat),
        after(place.filePath(QStringLiteral("after")), QSettings::IniFormat);
    saveTo(mine);
    from.saveTo(before);
    to.saveTo(after);
    const QStringList old = before.allKeys(), now = after.allKeys();
    // The filters are one list: those of two would be mixed.
    const QString filters = QStringLiteral("options/filters/");
    bool otherFilters = false;
    for (const QString &key : QSet<QString>(old.cbegin(), old.cend()) + QSet<QString>(now.cbegin(), now.cend())) {
        const QVariant value = after.value(key);
        if ((!ofWindow && windows.contains(key)) || before.value(key) == value) continue;
        if (key.startsWith(filters)) otherFilters = true;
        else if (value.isValid()) mine.setValue(key, value);
        else mine.remove(key);
    }
    if (otherFilters) {
        mine.remove(filters.chopped(1));
        for (const QString &key : now)
            if (key.startsWith(filters)) mine.setValue(key, after.value(key));
    }
    const Options made = loadFrom(mine);
    // There may be a server's password in them: emptied before they are written, nothing of them comes to the disk.
    for (QSettings *each : {&mine, &before, &after}) each->clear();
    return made;
}

void Options::save() const {
    AppSettings s;
    saveTo(s);
}

void Options::saveTo(QSettings &s) const {
    s.beginGroup(QStringLiteral("options"));
    s.setValue(QStringLiteral("language"), language);
    s.setValue(QStringLiteral("tooltipInitialMs"), tooltipInitialMs);
    s.setValue(QStringLiteral("detailedResultTooltips"), detailedResultTooltips);
    s.setValue(QStringLiteral("tooltipReshowMs"), tooltipReshowMs);
    s.setValue(QStringLiteral("tooltipDurationMs"), tooltipDurationMs);
    s.setValue(QStringLiteral("resultTooltipInitialMs"), resultTooltipInitialMs);
    s.setValue(QStringLiteral("detailedTooltipInitialMs"), detailedTooltipInitialMs);
    s.setValue(QStringLiteral("tooltipTheme"), tooltipTheme);
    s.setValue(QStringLiteral("tooltipFontFamily"), tooltipFontFamily);
    s.setValue(QStringLiteral("columnColors"), columnColors);
    s.setValue(QStringLiteral("colorFilters"), colorFilters);
    s.setValue(QStringLiteral("tooltipBorderColor"), tooltipBorderColor);
    s.setValue(QStringLiteral("tooltipBorderDarkColor"), tooltipBorderDarkColor);
    s.setValue(QStringLiteral("tooltipBackgroundColor"), tooltipBackgroundColor);
    s.setValue(QStringLiteral("tooltipBackgroundDarkColor"), tooltipBackgroundDarkColor);
    s.setValue(QStringLiteral("tooltipForegroundColor"), tooltipForegroundColor);
    s.setValue(QStringLiteral("tooltipForegroundDarkColor"), tooltipForegroundDarkColor);
    s.setValue(QStringLiteral("tooltipFontPixels"), tooltipFontPixels);
    s.setValue(QStringLiteral("resultTooltipMaxWidth"), resultTooltipMaxWidth);
    s.setValue(QStringLiteral("detailedTooltipProperties"), detailedTooltipProperties);
    s.setValue(QStringLiteral("pluginsEnabled"), pluginsEnabled);
    s.setValue(QStringLiteral("pluginsOn"), pluginsOn);
    s.setValue(QStringLiteral("restoreTabs"), restoreTabs);
    s.setValue(QStringLiteral("globalHotkey"), globalHotkey);
    s.setValue(QStringLiteral("hotkeyNewWindow"), hotkeyNewWindow);
    s.setValue(QStringLiteral("hotkeyToggle"), hotkeyToggle);
    for (const BoolOption &b : boolOptions()) s.setValue(QString::fromLatin1(b.key), this->*(b.member));
    s.setValue(QStringLiteral("homeSearch"), homeSearch);
    s.remove(QStringLiteral("contextShow"));
    for (auto it = contextShow.cbegin(); it != contextShow.cend(); ++it) s.setValue(QStringLiteral("contextShow/") + it.key(), it.value());
    s.remove(QStringLiteral("customCommands"));
    for (auto it = customCommands.cbegin(); it != customCommands.cend(); ++it)
        if (!it.value().isEmpty()) s.setValue(QStringLiteral("customCommands/") + it.key(), it.value());
    s.setValue(QStringLiteral("homeFilter"), homeFilter);
    s.setValue(QStringLiteral("homeSearchLast"), homeSearchLast);
    s.setValue(QStringLiteral("homeFilterLast"), homeFilterLast);
    s.setValue(QStringLiteral("homeColumnsLast"), homeColumnsLast);
    s.setValue(QStringLiteral("homeSortLast"), homeSortLast);
    s.setValue(QStringLiteral("homeView"), homeView);
    s.setValue(QStringLiteral("homeIndex"), homeIndex);
    s.setValue(QStringLiteral("homeFileList"), homeFileList);
    s.setValue(QStringLiteral("homeEtpServer"), homeEtpServer);
    s.setValue(QStringLiteral("homeLinkType"), homeLinkType);
    {
        QStringList columns;
        for (int c : homeColumns) columns << QString::number(c);
        s.setValue(QStringLiteral("homeColumns"), columns.join(QLatin1Char(',')));
    }
    {
        s.beginGroup(QStringLiteral("look"));
        s.remove(QString());
        for (auto it = look.cbegin(); it != look.cend(); ++it) s.setValue(QString(it.key()).replace(QLatin1Char('/'), QLatin1Char('~')), it.value());
        s.endGroup();
    }
    {
        QStringList rules;
        for (int r : homeRules) rules << QString::number(r);
        s.setValue(QStringLiteral("homeRules"), rules.join(QLatin1Char(',')));
    }
    s.setValue(QStringLiteral("titleFormat"), titleFormat);
    s.setValue(QStringLiteral("menuHelpInStatusBar"), menuHelpInStatusBar);
    s.setValue(QStringLiteral("statusFormat"), statusFormat);
    s.setValue(QStringLiteral("statusSelectionFormat"), statusSelectionFormat);
    s.setValue(QStringLiteral("statusItemFormat"), statusItemFormat);
    s.setValue(QStringLiteral("externalFileManager"), externalFileManager);
    s.setValue(QStringLiteral("customDateFormat"), customDateFormat);
    s.setValue(QStringLiteral("fontFamily"), fontFamily);
    s.setValue(QStringLiteral("sizeStandard"), sizeStandard);
    s.setValue(QStringLiteral("uiScalePercent"), uiScalePercent);
    s.setValue(QStringLiteral("openManyWarning"), openManyWarning);
    s.setValue(QStringLiteral("sizeAlign"), sizeAlign);
    s.setValue(QStringLiteral("dateAlign"), dateAlign);
    s.setValue(QStringLiteral("wrapFocus"), wrapFocus);
    s.setValue(QStringLiteral("pasteLines"), pasteLines);
    s.setValue(QStringLiteral("searchEnter"), searchEnter);
    s.setValue(QStringLiteral("durationFormat"), durationFormat);
    s.setValue(QStringLiteral("previewExcludeFiles"), previewExcludeFiles);
    s.setValue(QStringLiteral("previewExcludeFolders"), previewExcludeFolders);
    s.setValue(QStringLiteral("thumbnailExcludeFiles"), thumbnailExcludeFiles);
    s.setValue(QStringLiteral("thumbnailExcludeFolders"), thumbnailExcludeFolders);
    s.setValue(QStringLiteral("historyKeep"), historyKeep);
    s.setValue(QStringLiteral("historyDaysOn"), historyDaysOn);
    s.setValue(QStringLiteral("historyDays"), historyDays);
    s.setValue(QStringLiteral("runHistoryDaysOn"), runHistoryDaysOn);
    s.setValue(QStringLiteral("runHistoryDays"), runHistoryDays);
    s.setValue(QStringLiteral("historySort"), historySort);
    s.setValue(QStringLiteral("alwaysShowTabs"), alwaysShowTabs);
    s.setValue(QStringLiteral("colorScheme"), colorScheme);
    s.setValue(QStringLiteral("alternateRows"), alternateRows);
    s.setValue(QStringLiteral("showGrid"), showGrid);
    s.setValue(QStringLiteral("showStatusBar"), showStatusBar);
    s.setValue(QStringLiteral("showFilterBar"), showFilterBar);
    s.setValue(QStringLiteral("rowHeight"), rowHeight);
    s.setValue(QStringLiteral("fontOffset"), fontOffset);
    s.setValue(QStringLiteral("filterBoxLeft"), filterBoxLeft);
    s.setValue(QStringLiteral("searchDelayMs"), searchDelayMs);
    s.setValue(QStringLiteral("operatorPrecedence"), operatorPrecedence);
    s.setValue(QStringLiteral("refreshSeconds"), refreshSeconds);
    s.setValue(QStringLiteral("dragAction"), dragAction);
    s.setValue(QStringLiteral("splitColumns"), splitColumns);
    s.setValue(QStringLiteral("splitRows"), splitRows);
    s.setValue(QStringLiteral("keepRunHistory"), keepRunHistory);
    s.setValue(QStringLiteral("readBudgetMb"), readBudgetMb);
    s.setValue(QStringLiteral("readSeconds"), readSeconds);
    s.setValue(QStringLiteral("readFileMb"), readFileMb);
    s.setValue(QStringLiteral("readPatternMb"), readPatternMb);
    s.setValue(QStringLiteral("singleClickOpen"), singleClickOpen);
    s.setValue(QStringLiteral("underlineTitles"), underlineTitles);
    s.setValue(QStringLiteral("sizeFormat"), sizeFormat);
    s.setValue(QStringLiteral("dateFormat"), dateFormat);
    s.setValue(QStringLiteral("systemDefaults"), true);  // see loadFrom
    s.setValue(QStringLiteral("renameDefaults"), true);
    s.setValue(QStringLiteral("thousands"), thousands);
    s.setValue(QStringLiteral("showPreview"), showPreview);
    s.setValue(QStringLiteral("thumbnailSize"), thumbnailSize);
    s.setValue(QStringLiteral("lastThumbnailSize"), lastThumbnailSize);
    s.setValue(QStringLiteral("previewPosition"), previewPosition);
    s.setValue(QStringLiteral("previewTextKb"), previewTextKb);
    s.setValue(QStringLiteral("sortColumn"), sortColumn);
    s.setValue(QStringLiteral("sortOrder"), sortOrder);
    s.remove(QStringLiteral("shortcuts"));
    s.beginGroup(QStringLiteral("shortcuts"));
    for (auto it = shortcuts.cbegin(); it != shortcuts.cend(); ++it) s.setValue(it.key(), it.value());
    s.endGroup();
    s.beginWriteArray(QStringLiteral("filters"), static_cast<int>(filters.size()));
    for (int i = 0; i < filters.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("name"), filters[i].name);
        s.setValue(QStringLiteral("query"), filters[i].query);
        s.setValue(QStringLiteral("key"), filters[i].key);
        s.setValue(QStringLiteral("macro"), filters[i].macro);
        QStringList columns;
        for (int col : filters[i].columns) columns << QString::number(col);
        s.setValue(QStringLiteral("columns"), columns.join(QLatin1Char(',')));
        s.setValue(QStringLiteral("sortColumn"), filters[i].sortColumn);
        s.setValue(QStringLiteral("sortOrder"), filters[i].sortOrder);
        s.setValue(QStringLiteral("view"), filters[i].view);
        s.setValue(QStringLiteral("matchCase"), filters[i].matchCase);
        s.setValue(QStringLiteral("wholeWord"), filters[i].wholeWord);
        s.setValue(QStringLiteral("matchPath"), filters[i].matchPath);
        s.setValue(QStringLiteral("regex"), filters[i].regex);
        for (int k = 0; k < 5; ++k) s.setValue(QStringLiteral("option%1").arg(k), filters[i].options[k]);
    }
    s.endArray();
    s.endGroup();
    QStringList shown;
    for (int c : columns) shown << QString::number(c);
    s.setValue(QStringLiteral("columns"), shown);
}

bool Options::operator==(const Options &o) const {
    if (language != o.language) return false;
    if (columnColors != o.columnColors || colorFilters != o.colorFilters) return false;
    if (tooltipBorderColor != o.tooltipBorderColor || tooltipBorderDarkColor != o.tooltipBorderDarkColor || tooltipBackgroundColor != o.tooltipBackgroundColor || tooltipBackgroundDarkColor != o.tooltipBackgroundDarkColor || tooltipForegroundColor != o.tooltipForegroundColor || tooltipForegroundDarkColor != o.tooltipForegroundDarkColor) return false;
    if (tooltipTheme != o.tooltipTheme) return false;
    if (pluginsEnabled != o.pluginsEnabled || pluginsOn != o.pluginsOn) return false;
    if (tooltipFontFamily != o.tooltipFontFamily || tooltipFontPixels != o.tooltipFontPixels || resultTooltipMaxWidth != o.resultTooltipMaxWidth || detailedTooltipProperties != o.detailedTooltipProperties) return false;
    if (detailedResultTooltips != o.detailedResultTooltips || tooltipInitialMs != o.tooltipInitialMs || tooltipReshowMs != o.tooltipReshowMs || tooltipDurationMs != o.tooltipDurationMs ||
        resultTooltipInitialMs != o.resultTooltipInitialMs || detailedTooltipInitialMs != o.detailedTooltipInitialMs) return false;
    // The columns are a set: the order they are listed in means nothing.
    QList<int> mine = columns, theirs = o.columns;
    std::sort(mine.begin(), mine.end());
    std::sort(theirs.begin(), theirs.end());
    for (const BoolOption &b : boolOptions())
        if (this->*(b.member) != o.*(b.member)) return false;
    if (menuHelpInStatusBar != o.menuHelpInStatusBar || homeSearch != o.homeSearch || customCommands != o.customCommands || contextShow != o.contextShow || homeRules != o.homeRules || look != o.look || homeFilter != o.homeFilter || statusFormat != o.statusFormat || statusSelectionFormat != o.statusSelectionFormat || statusItemFormat != o.statusItemFormat || titleFormat != o.titleFormat || externalFileManager != o.externalFileManager || customDateFormat != o.customDateFormat || fontFamily != o.fontFamily ||
        openManyWarning != o.openManyWarning || sizeAlign != o.sizeAlign || dateAlign != o.dateAlign || wrapFocus != o.wrapFocus || pasteLines != o.pasteLines ||
        searchEnter != o.searchEnter || durationFormat != o.durationFormat || previewExcludeFiles != o.previewExcludeFiles || previewExcludeFolders != o.previewExcludeFolders || thumbnailExcludeFiles != o.thumbnailExcludeFiles || thumbnailExcludeFolders != o.thumbnailExcludeFolders ||
        sizeStandard != o.sizeStandard || uiScalePercent != o.uiScalePercent || historyKeep != o.historyKeep ||
        historyDaysOn != o.historyDaysOn || homeSearchLast != o.homeSearchLast || homeFilterLast != o.homeFilterLast || homeColumnsLast != o.homeColumnsLast || homeColumns != o.homeColumns ||
        homeSortLast != o.homeSortLast || homeView != o.homeView || homeIndex != o.homeIndex || homeFileList != o.homeFileList || homeEtpServer != o.homeEtpServer || homeLinkType != o.homeLinkType || historyDays != o.historyDays || runHistoryDaysOn != o.runHistoryDaysOn || runHistoryDays != o.runHistoryDays || historySort != o.historySort)
        return false;
    return mine == theirs && restoreTabs == o.restoreTabs && globalHotkey == o.globalHotkey && hotkeyNewWindow == o.hotkeyNewWindow && hotkeyToggle == o.hotkeyToggle && alwaysShowTabs == o.alwaysShowTabs && colorScheme == o.colorScheme &&
           alternateRows == o.alternateRows && showGrid == o.showGrid &&
           showStatusBar == o.showStatusBar && showFilterBar == o.showFilterBar && rowHeight == o.rowHeight && fontOffset == o.fontOffset &&
           filterBoxLeft == o.filterBoxLeft && searchDelayMs == o.searchDelayMs && operatorPrecedence == o.operatorPrecedence && refreshSeconds == o.refreshSeconds && dragAction == o.dragAction && splitColumns == o.splitColumns && splitRows == o.splitRows && keepRunHistory == o.keepRunHistory && readBudgetMb == o.readBudgetMb &&
           readSeconds == o.readSeconds && readFileMb == o.readFileMb && readPatternMb == o.readPatternMb && singleClickOpen == o.singleClickOpen && underlineTitles == o.underlineTitles && sizeFormat == o.sizeFormat &&
           dateFormat == o.dateFormat && thousands == o.thousands && showPreview == o.showPreview && thumbnailSize == o.thumbnailSize && lastThumbnailSize == o.lastThumbnailSize && filters == o.filters &&
           previewPosition == o.previewPosition && previewTextKb == o.previewTextKb &&
           sortColumn == o.sortColumn && sortOrder == o.sortOrder && shortcuts == o.shortcuts;
}
