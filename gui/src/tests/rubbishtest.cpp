#include <QDirIterator>
#include <QElapsedTimer>
#include "files.h"
#include "tests.h"

#include "../appsettings.h"
#include "../bookmarksdialog.h"
#include "../editdialogs.h"
#include "../filtersdialog.h"
#include "../historydialog.h"
#include "../importer.h"
#include "../mainwindow.h"
#include "../omissionsdialog.h"
#include "../protocol.h"
#include "../resultmodel.h"
#include "../searchlists.h"
#include "../settingsfile.h"
#include "../toolsdialogs.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QScrollBar>
#include <QSettings>
#include <QTableView>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <thread>

// Gives the window what it should never get: answers of a service and of an ETP server that are damaged or make no sense,
// and damaged files to import. tools/window-rubbish.sh builds it with the sanitizers and runs it in a container.
namespace {

struct Chance {
    QRandomGenerator rng;
    explicit Chance(quint32 seed) : rng(seed) {}
    quint32 below(quint32 n) { return n ? rng.bounded(n) : 0; }
    bool one(quint32 in) { return below(in) == 0; }
    quint64 number() {
        static const quint64 odd[] = {0, 1, 2, 60, 127, 128, 255, 256, 65535, 65536, 0x7fffffff, 0x80000000u, 0xfffffffeu, 0xffffffffu, 0x100000000ull, 0x7fffffffffffffffull,
                                      0x8000000000000000ull, 0xffffffffffffffffull, 133700000000000000ull, 116444736000000000ull};
        switch (below(3)) {
        case 0: return odd[below(std::size(odd))];
        case 1: return below(300);
        default: return rng.generate64();
        }
    }
    QByteArray bytes(quint32 most) {
        QByteArray out(below(most + 1), Qt::Uninitialized);
        for (char &c : out) c = static_cast<char>(rng.generate());
        return out;
    }
    QByteArray text() {
        static const char *const parts[] = {"a", "/", "home", ".txt", " ", "\"", ",", "\xff\xfe", "\xe6\x97\xa5", "..", "\n", "\t", "%1", "&", "<b>", "C:\\", "\\\\host\\", "\xe2\x80\xae", "e\xcc\x81", "\xf0\x9f\x98\x80", "$o", ";", "="};
        QByteArray out;
        for (quint32 n = below(one(40) ? 3000 : 12); n; --n) out += parts[below(std::size(parts))];
        if (one(20)) out += '\0';
        return out;
    }
    // Some places of `from` changed: bytes, numbers, pieces taken out, put twice or cut off. `words` are put in now and then.
    QByteArray damaged(QByteArray from, const QList<QByteArray> &words = {}) {
        for (quint32 n = 1 + below(one(4) ? 30 : 4); n; --n) {
            const qsizetype at = below(quint32(from.size()) + 1), length = below(one(5) ? 2000 : 20);
            switch (below(words.isEmpty() ? 7 : 10)) {
            case 0: if (at < from.size()) from[at] = static_cast<char>(rng.generate()); break;
            case 1: from.remove(at, length); break;
            case 2: from.insert(at, bytes(12)); break;
            case 3: from.insert(at, from.mid(below(quint32(from.size()) + 1), length)); break;
            case 4: if (at + 4 <= from.size()) qToLittleEndian(quint32(number()), from.data() + at); break;
            case 5: if (at + 8 <= from.size()) qToLittleEndian(number(), from.data() + at); break;
            case 6: if (one(4)) from.truncate(at); break;
            case 7: from.insert(at, words[below(quint32(words.size()))]); break;
            case 8: from.insert(at, QByteArray::number(one(2) ? qint64(number()) : -qint64(below(100000)))); break;
            default: from.insert(at, text()); break;
            }
            if (from.size() > (4 << 20)) from.truncate(4 << 20);
        }
        return from;
    }
};

void put(QByteArray &out, quint32 v) { char b[4]; qToLittleEndian(v, b); out.append(b, 4); }
void put(QByteArray &out, quint64 v) { char b[8]; qToLittleEndian(v, b); out.append(b, 8); }
void putText(QByteArray &out, const QByteArray &text) { put(out, quint32(text.size())); out += text; }

// Frames of a length and a body that are read right but say what no service would, and some that are damaged.
struct Answers {
    Chance chance;
    quint64 total = 0, version = 1;
    explicit Answers(quint32 seed) : chance(seed) {}

    QByteArray path() { return chance.one(15) ? chance.text() : "/home/" + chance.text() + "/file " + QByteArray::number(chance.below(1000)); }
    void ranges(QByteArray &out) {
        const quint32 n = chance.one(3) ? chance.below(6) : 0;
        put(out, n);
        for (quint32 i = 0; i < n; ++i) {
            const quint32 first = chance.one(3) ? quint32(chance.number()) : chance.below(300);
            put(out, first);
            put(out, chance.one(3) ? quint32(chance.number()) : first + chance.below(10));
        }
    }
    void rows(QByteArray &out, quint32 n) {
        put(out, n);
        for (quint32 i = 0; i < n; ++i) {
            out += char(chance.one(5) ? chance.below(256) : chance.below(2));
            for (int at = 0; at < 6; ++at) put(out, chance.number());
            put(out, quint32(chance.number()));
            put(out, 0xffffffffu);
            putText(out, path());
        }
    }
    QByteArray body(const QByteArray &request) {
        QByteArray out;
        const char tag = request.isEmpty() ? 0 : request[0];
        if (tag != 5 && tag != 8 && tag != 13 && chance.one(25)) return char(3) + chance.text();
        switch (tag) {
        case 1: {
            total = chance.one(4) ? chance.number() : chance.below(400);
            version = chance.one(4) ? chance.number() : version + 1;
            quint32 offset = 0, limit = 0;
            if (request.size() >= 16) { offset = qFromLittleEndian<quint32>(request.constData() + 8); limit = qFromLittleEndian<quint32>(request.constData() + 12); }
            out += char(1); put(out, total); put(out, version); ranges(out);
            const quint64 left = total > offset ? total - offset : 0;
            rows(out, chance.one(5) ? chance.below(700) : quint32(std::min<quint64>({left, limit, 500})));
            break;
        }
        case 2: out += char(2); put(out, chance.number()); put(out, chance.one(2) ? ++version : version); break;
        case 18: {
            out += char(8); put(out, chance.one(3) ? chance.number() : total); put(out, ++version);
            ranges(out); ranges(out); ranges(out); rows(out, chance.below(20));
            break;
        }
        case 4: case 19: case 23: {
            const quint32 n = chance.below(260);
            out += char(5); put(out, n);
            for (quint32 i = 0; i < n; ++i) { const QByteArray value = (chance.one(2) ? QByteArray(1, "ntbs"[chance.below(4)]) : QByteArray()) + chance.bytes(chance.one(2) ? 8 : 200); out += char(value.size()); out += value; }
            break;
        }
        case 14: {
            const quint32 n = chance.below(200);
            out += char(7); put(out, n);
            for (quint32 i = 0; i < n; ++i) { put(out, chance.number()); put(out, chance.number()); out += char(chance.below(chance.one(5) ? 256 : 6)); putText(out, path()); putText(out, chance.one(2) ? path() : QByteArray()); }
            break;
        }
        case 22: {
            const quint32 n = chance.below(200);
            out += char(9); put(out, chance.one(3) ? quint32(chance.number()) : n); put(out, n);
            for (quint32 i = 0; i < n; ++i) { put(out, quint32(chance.number())); put(out, chance.number()); out += char(chance.below(3)); putText(out, path()); }
            break;
        }
        default: out += char(4);
        }
        return out;
    }
    // Everything to send for one request; `close` when nothing may follow it.
    QByteArray frames(const QByteArray &request, bool *close) {
        QByteArray out;
        const bool progress = chance.one(10);
        for (quint32 n = progress ? chance.below(chance.one(10) ? 100000 : 20) : 0; n; --n) {
            put(out, quint32(18)); out += char(6); out += char(chance.below(4)); put(out, chance.number()); put(out, chance.number());
        }
        QByteArray answer = body(request);
        if (chance.one(6)) answer = chance.damaged(answer);
        quint32 length = quint32(answer.size());
        *close = false;
        if (chance.one(60)) { length = quint32(chance.number()); *close = true; }  // says another length, then goes away
        put(out, length);
        return out + answer;
    }
};

// Serves it all from a thread of its own, since the window waits for some answers.
class Servers : public QThread {
public:
    Servers(QString path, quint32 seed) : m_path(std::move(path)), m_seed(seed) {}
    std::atomic<quint16> port{0};
    std::atomic<bool> ready{false};
    std::atomic<qint64> answered{0}, remote{0};

protected:
    void run() override {
        Answers answers(m_seed);
        QLocalServer local;
        if (!local.listen(m_path)) { std::printf("FAIL: cannot listen at %s\n", qPrintable(m_path)); std::_Exit(2); }
        QObject::connect(&local, &QLocalServer::newConnection, &local, [&] {
            while (QLocalSocket *s = local.nextPendingConnection()) {
                QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
                auto buffer = std::make_shared<QByteArray>();
                QObject::connect(s, &QLocalSocket::readyRead, s, [this, s, buffer, &answers] {
                    *buffer += s->readAll();
                    while (buffer->size() >= 4) {
                        const quint32 size = qFromLittleEndian<quint32>(buffer->constData());
                        if (quint64(buffer->size()) < quint64(size) + 4) return;
                        const QByteArray request = buffer->mid(4, size);
                        buffer->remove(0, qsizetype(size) + 4);
                        ++answered;
                        bool close = false;
                        s->write(answers.frames(request, &close));
                        if (close || answers.chance.one(200)) { s->disconnectFromServer(); return; }
                    }
                });
            }
        });
        QTcpServer etp;
        if (etp.listen(QHostAddress::LocalHost)) port = etp.serverPort();
        QObject::connect(&etp, &QTcpServer::newConnection, &etp, [&] {
            while (QTcpSocket *s = etp.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                s->write(answers.chance.one(30) ? answers.chance.damaged("220 hello\r\n") : QByteArray("220 hello\r\n"));
                QObject::connect(s, &QTcpSocket::readyRead, s, [this, s, &answers] {
                    while (s->canReadLine()) {
                        const QByteArray line = s->readLine().trimmed();
                        Chance &chance = answers.chance;
                        QByteArray out = "200 ok\r\n";
                        if (line.startsWith("USER")) out = chance.one(3) ? "230 in\r\n" : "331 password\r\n";
                        else if (line.startsWith("PASS")) out = "230 in\r\n";
                        else if (line.endsWith("QUERY")) {
                            ++remote;
                            const quint32 n = chance.below(chance.one(20) ? 3000 : 40);
                            out = "200-Query results\r\n RESULT_COUNT " + QByteArray::number(chance.one(4) ? chance.number() : quint64(n)) + "\r\n";
                            for (quint32 i = 0; i < n; ++i) {
                                out += " PATH " + (chance.one(6) ? chance.text().replace('\n', ' ') : QByteArray("C:\\folder\\deep")) + "\r\n SIZE " + QByteArray::number(chance.number()) + "\r\n ATTRIBUTES "
                                    + QByteArray::number(quint32(chance.number())) + "\r\n DATE_MODIFIED " + QByteArray::number(chance.number() >> 1) + "\r\n" + (chance.one(3) ? " FOLDER " : " FILE ")
                                    + (chance.one(6) ? chance.text().replace('\n', ' ') : QByteArray("name.txt")) + "\r\n";
                            }
                            out += "200 End\r\n";
                        }
                        const bool wrong = chance.one(line.endsWith("QUERY") ? 3 : 60);
                        if (wrong) out = chance.damaged(out, {"200 ", "200-", "\r\n", " RESULT_COUNT ", " FILE ", "500 "});
                        s->write(out);
                        // What was cut short would be waited for.
                        if (wrong || chance.one(40)) { s->disconnectFromHost(); return; }
                    }
                });
            }
        });
        ready = true;
        exec();
    }

private:
    const QString m_path;
    const quint32 m_seed;
};

struct Rubbish {
    Chance chance;
    const QString socket, folder;
    Servers &servers;
    std::atomic<qint64> &steps;
    qint64 searches = 0, files = 0, taken = 0, remote = 0;
    QMap<QString, QByteArray> samples;

    void wait(int ms) { QElapsedTimer clock; clock.start(); do QApplication::processEvents(QEventLoop::AllEvents, 5); while (clock.elapsed() < ms); ++steps; }

    // Every request of the client, one after the other.
    void ask() {
        ev::Client client(socket);
        if (chance.one(2)) client.onProgress([](quint64, quint64, quint8) {});
        for (int i = 0; i < 30; ++i) {
            QString error;
            ev::Results results; ev::Update update; quint64 a = 0, b = 0; QList<ev::RunEntry> runs; QList<ev::JournalEntry> journal; QVector<QByteArray> values;
            const bool good = client.search(QStringLiteral("x"), ev::Fresh, ev::SortName, 0, chance.below(100), 100, &results, &error);
            for (const ev::Row &row : std::as_const(results.rows)) { row.name(); row.parent(); }
            searches += good;
            client.update(&update, &error); client.status(&a, &b, &error); client.runs(&runs, &error); client.journal(0, {}, 0, 100, &journal, &error);
            client.hashes(0, 0, 100, &values, &error); client.hint(QStringLiteral("x"), &values, &error); client.propertyValues(QStringLiteral("System.Author"), 0, 100, &values, &error);
            client.setSelection({{0, 5}}, &error); client.ran({{0, 0}}, &error); client.fileList(0, "x", &error);
            ++steps;
        }
        QString error;
        ev::Client::rescan(socket, &error); ev::Client::setRunCount(socket, "/x", 1, &error); ev::Client::importRuns(socket, {{"/x", 1, 1}}, &error);
        ev::Props props;
        ev::decodeProps(chance.damaged(samples.value(QStringLiteral("props"))), &props);
        for (int i = 0; i < 20; ++i) {
            EtpConnection settings; settings.host = QStringLiteral("127.0.0.1"); settings.port = servers.port; settings.linkType = int(chance.below(4));
            ev::Client far(socket);
            ev::Results results;
            if (far.connectEtp(settings, nullptr, &error) && far.search(QStringLiteral("x"), ev::Fresh, ev::SortName, 0, 0, 100, &results, &error)) ++remote;
            for (const ev::Row &row : std::as_const(results.rows)) { row.name(); row.parent(); }
            ++steps;
        }
    }

    // The window itself on such a service: it lists, scrolls, selects, paints and sorts what it is told.
    void look(MainWindow &window) {
        static const char *const queries[] = {"a", "ext:txt", "", "size:>1", "x y", "folder:", "dupe:", "sort:size"};
        window.setQuery(QString::fromLatin1(queries[chance.below(std::size(queries))]) + QString::number(chance.below(50)));
        wait(20 + int(chance.below(60)));
        auto *list = window.findChild<QTableView *>();
        if (!list) return;
        QScrollBar *bar = list->verticalScrollBar();
        switch (chance.below(6)) {
        case 0: bar->setValue(bar->maximum()); break;
        case 1: bar->setValue(int(chance.below(quint32(bar->maximum()) + 1))); break;
        case 2: list->selectAll(); break;
        case 3: list->sortByColumn(int(chance.below(8)), chance.one(2) ? Qt::AscendingOrder : Qt::DescendingOrder); break;
        case 4: for (int key : {Qt::Key_End, Qt::Key_Up, Qt::Key_PageUp, Qt::Key_Home, Qt::Key_Down}) {
                QKeyEvent press(QEvent::KeyPress, key, chance.one(2) ? Qt::ShiftModifier : Qt::NoModifier);
                QApplication::sendEvent(list, &press);
            }
            break;
        default: break;
        }
        wait(int(chance.below(30)));
        window.grab();
        if (chance.one(8)) { IndexJournalDialog journal(socket); journal.show(); wait(20); journal.loadMore(); journal.grab(); }
        if (chance.one(8)) { QList<RunHistoryDialog::Entry> runs; QString error; if (RunHistoryDialog::load(socket, &runs, &error)) { RunHistoryDialog dialog(socket, runs); dialog.show(); wait(5); dialog.grab(); } }
        if (chance.one(8)) IndexJournalDialog::statistics(socket);
        ++steps;
    }

    QString file(const QString &name, const QByteArray &bytes) {
        QFile out(folder + QLatin1Char('/') + name);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(bytes) != bytes.size()) { std::puts("FAIL: cannot write a sample"); std::_Exit(2); }
        return out.fileName();
    }
    // Each kind of file that comes from elsewhere, damaged.
    void import() {
        static const QList<QByteArray> words = {"\"", "\"\"", ",", "\r\n", "\n", "[", "]", "{", "}", "=", ";", "@Variant(", "@ByteArray(", "\\x", "\xef\xbb\xbf", "null", "Name", "Filename", "%s", "C:\\", ":\\", "\\\\"};
        const Importer::PathMap map = Importer::PathMap::parse(chance.one(2) ? QStringLiteral("C:=/home/user;E:=/mnt/e") : QString::fromUtf8(chance.text()));
        QStringList paths;
        QMap<QString, QByteArray> made;
        for (auto it = samples.cbegin(); it != samples.cend(); ++it) {
            made.insert(it.key(), chance.damaged(it.value(), words));
            if (it.key().contains(QLatin1Char('.'))) paths << file(it.key(), made.value(it.key()));
        }
        files += made.size();
        Importer::Plan plan = Importer::plan(paths, map, Options(), {});
        taken += !plan.empty();
        Importer::sessionPlan(made.value(QStringLiteral("Session.json")));
        const QByteArray csv = made.values()[int(chance.below(quint32(made.size())))];
        QString error, expanded; QStringList notes;
        Importer::bookmarksFromCsv(made.value(QStringLiteral("Bookmarks.csv")), map, &error, &notes);
        {
            QTemporaryDir other;  // the options that were read, kept and read again
            QSettings kept(other.filePath(QStringLiteral("a.ini")), QSettings::IniFormat);
            plan.options.saveTo(kept);
        }
        { FiltersDialog d({}); d.importCsv(made.value(QStringLiteral("Filters.csv"))); d.importCsv(csv); d.show(); wait(1); d.grab(); }
        { BookmarksDialog d({}); d.importCsv(made.value(QStringLiteral("Bookmarks.csv")), &error, &notes); d.importCsv(csv, &error, &notes); d.show(); wait(1); d.grab(); }
        { OmissionsDialog d({}); d.importCsv(made.value(QStringLiteral("omissions")), &error); d.importCsv(csv, &error); d.show(); wait(1); d.grab(); }
        { HistoryDialog d({}, {}, true); d.importCsv(made.value(QStringLiteral("Search History.csv"))); d.importCsv(csv); d.show(); wait(1); d.grab(); }
        { PresetsDialog d({}); d.importCsv(made.value(QStringLiteral("presets"))); d.importCsv(csv); d.show(); wait(1); d.grab(); }
        { RunHistoryDialog d(socket, {}); d.importCsv(made.value(QStringLiteral("Run History.csv"))); d.importCsv(csv); d.show(); wait(1); d.grab(); }
        { FileListEditor d; d.importText(made.value(QStringLiteral("list.efu")), true); d.importText(csv, false); d.removeDuplicates(); d.changeDriveLetter(QStringLiteral("C"), QStringLiteral("D")); d.show(); wait(1); d.grab(); }
        const QString list = file(QStringLiteral("names.csv"), made.value(QStringLiteral("list.efu")));
        SearchLists::expand(QStringLiteral("filelist:\"%1\"").arg(list), &expanded, &error);
        SettingsTransferDialog::importFrom(file(QStringLiteral("settings-export.ini"), made.value(QStringLiteral("settings.ini"))));
        { AppSettings settings; Options::loadFrom(settings); }
        for (const QString &path : std::as_const(paths)) QFile::remove(path);
        ++steps;
    }
};

}  // namespace

int rubbishTest(const QString &how) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (qEnvironmentVariable("EVERYWHERE_RANDOM_CONTAINER") != QLatin1String("1")) {
        std::puts("FAIL: this runs only through tools/window-rubbish.sh");
        return 2;
    }
    const int seconds = how.section(QLatin1Char(','), 0, 0).toInt();
    const quint32 seed = how.section(QLatin1Char(','), 1, 1).toUInt();
    const QString only = how.section(QLatin1Char(','), 2, 2);
    qApp->setProperty("isolatedGuiTest", true);
    QApplication::setQuitOnLastWindowClosed(false);
    QTemporaryDir folder;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path() + QStringLiteral("/settings"));
    const QString socket = folder.filePath(QStringLiteral("service"));
    Servers servers(socket, seed);
    servers.start();
    while (!servers.ready) QThread::msleep(5);
    std::atomic<qint64> steps{0};
    std::atomic<bool> done{false};
#ifdef Q_OS_UNIX
    const pthread_t window = pthread_self();
#endif
    std::thread watch([&] {
        for (qint64 seen = -1, still = 0; !done;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            still = steps == seen ? still + 1 : 0;
            seen = steps;
            if (still < 60) continue;
            std::puts("FAIL: no step for 60 s");
#ifdef Q_OS_UNIX
            pthread_kill(window, SIGSEGV);  // the report is then about the thread that is stuck
            std::this_thread::sleep_for(std::chrono::seconds(20));
#endif
            std::abort();
        }
    });
    Rubbish rubbish{Chance(seed), socket, folder.path(), servers, steps, 0, 0, 0, 0, {}};
    rubbish.samples = {
        {QStringLiteral("props"), QByteArray(400, '\0')},
        {QStringLiteral("Everything.ini"), "; settings\r\n[Everything]\r\nwindow_wide=1300\r\nwindow_high=900\r\nrun_in_background=1\r\nalternate_row_color=0\r\nstatusbar_format=$o things\r\nedit_copy_keys=4419\r\nfile_delete_keys=46\r\nhome_search=\"a b\"\r\nfont=Arial\r\nfont_size=10\r\ncolumns=1,2,3\r\n"},
        {QStringLiteral("Filters.csv"), "Name,Case,Whole Word,Path,Diacritics,Regex,Search,Macro,Key\r\n\"AUDIO\",0,0,0,0,0,\"ext:mp3;flac\",\"audio\",0\r\n\"VIDEO\",0,0,0,0,0,\"ext:avi;mkv\",\"video\",304\r\n"},
        {QStringLiteral("Bookmarks.csv"), "Name,Type,Folder,Search,Filter,Sort,Index,Key\r\n\"One\",0,\"A/B\",\"E:\\a b \"\"c\"\"\",\"AUDIO\",\"Size\",0,0\r\n\"A\",1,\"\",\"\",\"\",\"\",0,0\r\n"},
        {QStringLiteral("Search History.csv"), "Search,Search Count,Last Search Date\r\n\"one\",3,133700000000000000\r\n\"two, three\",1,0\r\n"},
        {QStringLiteral("Run History.csv"), "Filename,Run Count,Last Run Date\r\n\"C:\\a\\b.txt\",3,133700000000000000\r\n\"/home/x\",1,0\r\n"},
        {QStringLiteral("Session.json"), "{\"version\":1,\"tabs\":[{\"search\":\"a\",\"filter\":\"AUDIO\",\"sort\":\"Size\",\"columns\":[{\"name\":\"Name\",\"width\":200}]},{\"search\":\"b\"}],\"tab\":1}"},
        {QStringLiteral("omissions"), "Type,Filename,Date Added\r\n\"File\",\"/home/a\",133700000000000000\r\n\"Folder\",\"/x\",0\r\n"},
        {QStringLiteral("presets"), "Name,Old Format,New Format\r\n\"a\",\"%1.txt\",\"%1.md\"\r\n"},
        {QStringLiteral("list.efu"), "Filename,Size,Date Modified,Date Created,Attributes\r\n\"C:\\a\\b.txt\",12,133700000000000000,133700000000000000,32\r\n\"/x/y\",,,,16\r\n"},
        {QStringLiteral("settings.ini"), "[General]\nsearchDelayMs=60\nfontSize=12\ngeometry=@ByteArray(\\x1\\xd9\\xd0\\xcb)\ncolors=\"[{\\\"a\\\":1}]\"\n[filters]\n1\\name=A\n1\\query=ext:a\nsize=1\n"},
    };
    // The owner's own files, where they are.
    const QDir real(QStringLiteral("/samples"));
    for (const QString &name : real.entryList(QDir::Files))
        if (QFile in(real.filePath(name)); in.open(QIODevice::ReadOnly) && in.size() < (1 << 20)) rubbish.samples.insert(name.endsWith(QLatin1String(".ini")) ? QStringLiteral("Everything.ini") : name, in.readAll());
    QElapsedTimer clock;
    clock.start();
    qint64 rounds = 0;
    while (!clock.hasExpired(seconds * 1000LL)) {
        std::printf("round %lld from seed %u, %lld s\n", static_cast<long long>(rounds), seed, static_cast<long long>(clock.elapsed() / 1000));
        ++rounds;
        if (only.isEmpty() || only == QLatin1String("ask")) rubbish.ask();
        if (only.isEmpty() || only == QLatin1String("import")) for (int i = 0; i < 10; ++i) rubbish.import();
        if (only.isEmpty() || only == QLatin1String("window")) {
            QDir(folder.path() + QStringLiteral("/settings")).removeRecursively();  // not the ones just imported
            MainWindow window(socket);
            window.resize(900, 500);
            window.show();
            for (int i = 0; i < 40; ++i) rubbish.look(window);
        }
    }
    done = true;
    watch.join();
    std::printf("ok: %lld rounds from seed %u: %lld answers (%lld searches read), %lld of an ETP server (%lld read), %lld files (%lld imports took something)\n", static_cast<long long>(rounds), seed,
                static_cast<long long>(servers.answered), static_cast<long long>(rubbish.searches), static_cast<long long>(servers.remote), static_cast<long long>(rubbish.remote),
                static_cast<long long>(rubbish.files), static_cast<long long>(rubbish.taken));
    servers.quit();
    servers.wait();
    return 0;
}

int transferTest(const QString &how, const QStringList &paths) {
    if (how == QLatin1String("trash") && !paths.isEmpty()) {
        // All to the trash and back, as Delete and Undo do.
        QElapsedTimer clock;
        clock.start();
        QList<QPair<QString, QString>> trashed;
        int failed = 0;
        for (const QString &path : paths) {
            QStringList all{path};
            if (path.endsWith(QLatin1Char('/'))) {
                all.clear();
                QDirIterator it(path, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
                while (it.hasNext()) all << it.next();
            }
            for (const QString &one : std::as_const(all)) {
                QString where;
                if (Files::trash(one, &where)) trashed.append({one, where});
                else ++failed;
            }
        }
        if (failed > 0 && trashed.isEmpty()) {
            QFile one(paths[0]);
            if (!one.moveToTrash()) std::printf("Qt says: %s\n", qPrintable(one.errorString()));
        }
        std::printf("%lld in the trash (%s), %d not, %lld ms\n", static_cast<long long>(trashed.size()), qPrintable(trashed.value(0).second), failed, static_cast<long long>(clock.restart()));
        qsizetype back = 0;
        for (const auto &[from, to] : std::as_const(trashed)) {
            if (!Files::move(to, from)) continue;
            Files::forgetTrashed(to);
            ++back;
        }
        std::printf("%lld back, %lld ms\n", static_cast<long long>(back), static_cast<long long>(clock.elapsed()));
        return failed > 0 || back != trashed.size() ? 1 : 0;
    }
    if (paths.size() != 2) return 2;
    Files::Transfer transfer;
    const bool ok = how == QLatin1String("move") ? Files::move(paths[0], paths[1], &transfer) : Files::copy(paths[0], paths[1], &transfer);
    for (const QString &line : std::as_const(transfer.leftOut)) std::printf("left out: %s\n", qPrintable(line));
    if (!transfer.error.isEmpty()) std::printf("error: %s\n", qPrintable(transfer.error));
    std::printf("%s\n", ok ? "done" : "not done");
    return ok ? 0 : 1;
}
