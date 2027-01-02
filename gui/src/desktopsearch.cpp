#include "desktopsearch.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <algorithm>
#include <cstdio>
#include <utility>

#include "protocol.h"

// The structs of KRunner's interface: a(sss) and a(sssida{sv}).
struct RunnerAction {
    QString id, text, icon;
};
struct RunnerMatch {
    QString id, text, icon;
    int category = 0;
    double relevance = 0;
    QVariantMap properties;
};
Q_DECLARE_METATYPE(RunnerAction)
Q_DECLARE_METATYPE(RunnerMatch)

QDBusArgument &operator<<(QDBusArgument &out, const RunnerAction &a) {
    out.beginStructure();
    out << a.id << a.text << a.icon;
    out.endStructure();
    return out;
}
const QDBusArgument &operator>>(const QDBusArgument &in, RunnerAction &a) {
    in.beginStructure();
    in >> a.id >> a.text >> a.icon;
    in.endStructure();
    return in;
}
QDBusArgument &operator<<(QDBusArgument &out, const RunnerMatch &m) {
    out.beginStructure();
    out << m.id << m.text << m.icon << m.category << m.relevance << m.properties;
    out.endStructure();
    return out;
}
const QDBusArgument &operator>>(const QDBusArgument &in, RunnerMatch &m) {
    in.beginStructure();
    in >> m.id >> m.text >> m.icon >> m.category >> m.relevance >> m.properties;
    in.endStructure();
    return in;
}

namespace DesktopSearch {
namespace {

constexpr int MostResults = 10;
constexpr int LeastLetters = 2;
constexpr int IdleMinutes = 5;

struct Found {
    QByteArray path;
    bool isDir = false;
    int place = 0;  // 0 the whole name, 1 the start of the name, 2 words that start as typed, 3 anything else, 4 in the trash
};

QString urlOf(const QByteArray &path) { return QStringLiteral("file://") + QString::fromLatin1(path.toPercentEncoding("/")); }
QString nameOf(const QByteArray &path) { return QString::fromUtf8(path.mid(path.lastIndexOf('/') + 1)); }
QString folderOf(const QByteArray &path) { return QString::fromUtf8(path.left(qMax<qsizetype>(1, path.lastIndexOf('/')))); }

QString iconOf(const QByteArray &path, bool isDir) {
    if (isDir) return QStringLiteral("folder");
    // By the name alone: a search must not wait for the disk.
    const QString icon = QMimeDatabase().mimeTypeForFile(nameOf(path), QMimeDatabase::MatchExtension).iconName();
    return icon.isEmpty() ? QStringLiteral("unknown") : icon;
}

class Searcher {
public:
    explicit Searcher(const QString &socket) : m_client(socket) {
        // As much of files' contents as may be read for a search typed into a launcher.
        ev::Client::setLimits(64, 2, 0, 0);
    }

    // The newest files whose name is the text, then those it starts, those with words that start so, then what the text
    // finds as a search. What was thrown away comes last.
    QList<Found> find(const QString &typed) {
        const QString text = typed.trimmed();
        QList<Found> out;
        if (text.size() < LeastLetters) return out;
        QStringList searches;
        const bool plain = !text.contains(QLatin1Char('"'));
        const QString kept = QStringLiteral("!path:\"/Trash/files/\" !path:\"/Trash/info/\" !path:\"/.Trash-\" !path:\"/.Trash/\" ");
        // Nothing but words: each can be looked for where a word starts. ("move" is also in "steamoverlay".)
        static const QRegularExpression words(QStringLiteral("^[\\w ]+$"), QRegularExpression::UseUnicodePropertiesOption);
        const QString starts = words.match(text).hasMatch() ? QStringLiteral("prefix:") + text.split(QLatin1Char(' '), Qt::SkipEmptyParts).join(QLatin1String(" prefix:")) : QString();
        const bool whole = plain && !text.contains(QLatin1Char('<')) && !text.contains(QLatin1Char('>'));
        searches << (plain ? kept + QStringLiteral("wfn:\"%1\"").arg(text) : QString()) << (plain ? kept + QStringLiteral("startwith:\"%1\"").arg(text) : QString())
                 << (starts.isEmpty() ? QString() : kept + starts) << kept + (whole ? QLatin1Char('<') + text + QLatin1Char('>') : text) << text;
        for (int place = 0; place < searches.size() && out.size() < MostResults; ++place) {
            if (searches.at(place).isEmpty()) continue;
            ev::Results results;
            QString error;
            if (!m_client.search(searches.at(place), ev::Fresh | ev::Descending, ev::SortModified, QDateTime::currentDateTime().offsetFromUtc(), 0, MostResults, &results, &error)) {
                std::fprintf(stderr, "everywhere: %s\n", qPrintable(error));
                break;
            }
            for (const ev::Row &row : results.rows) {
                const bool known = std::any_of(out.cbegin(), out.cend(), [&](const Found &f) { return f.path == row.path; });
                if (!known && out.size() < MostResults) out.append({row.path, row.isDir(), place});
            }
        }
        return out;
    }

    // Opens a result, or shows it in its folder. `token` lets the program that opens come to the front on Wayland.
    void open(const QString &id, bool inFolder, const QString &token) {
        const QByteArray path = pathOf(id);
        if (!path.startsWith('/')) return;
        if (inFolder) {
            QDBusMessage show = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
                                                               QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
            show << QStringList{urlOf(path)} << token;
            if (QDBusConnection::sessionBus().call(show, QDBus::Block, 5000).type() != QDBusMessage::ErrorMessage) return;
        }
        QProcess opener;
        opener.setProgram(QStringLiteral("xdg-open"));
        opener.setArguments({urlOf(inFolder ? path.left(qMax<qsizetype>(1, path.lastIndexOf('/'))) : path)});
        if (!token.isEmpty()) {
            QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
            environment.insert(QStringLiteral("XDG_ACTIVATION_TOKEN"), token);
            opener.setProcessEnvironment(environment);
        }
        opener.startDetached();
    }

private:
    ev::Client m_client;
};

void stayAwake() {
    static QTimer *idle = [] {
        auto *t = new QTimer(qApp);
        t->setSingleShot(true);
        QObject::connect(t, &QTimer::timeout, qApp, &QCoreApplication::quit);
        return t;
    }();
    idle->start(IdleMinutes * 60 * 1000);
}

}  // namespace

QString idOf(const QByteArray &path) { return QString::fromLatin1(path.toPercentEncoding("/")); }
QByteArray pathOf(const QString &id) { return QByteArray::fromPercentEncoding(id.toLatin1()); }

class Runner : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.krunner1")
public:
    explicit Runner(Searcher *searcher) : m_searcher(searcher) {}
public slots:
    QList<RunnerAction> Actions() { return {{QStringLiteral("folder"), QStringLiteral("Show in Folder"), QStringLiteral("document-open-folder")}}; }
    QList<RunnerMatch> Match(const QString &query) {
        stayAwake();
        QList<RunnerMatch> out;
        const QList<Found> found = m_searcher->find(query);
        for (int i = 0; i < found.size(); ++i) {
            const Found &f = found.at(i);
            RunnerMatch m;
            m.id = idOf(f.path);
            m.text = nameOf(f.path);
            m.icon = iconOf(f.path, f.isDir);
            m.category = f.place == 0 ? 50 : 30;  // KRunner's Moderate and Low: below programs and settings of that name
            m.relevance = 1.0 - 0.15 * f.place - 0.01 * i;
            m.properties = {{QStringLiteral("subtext"), folderOf(f.path)}, {QStringLiteral("urls"), QStringList{urlOf(f.path)}}};
            out.append(m);
        }
        return out;
    }
    void SetActivationToken(const QString &token) { m_token = token; }
    void Run(const QString &id, const QString &action) {
        stayAwake();
        m_searcher->open(id, action == QLatin1String("folder"), std::exchange(m_token, {}));
    }

private:
    Searcher *m_searcher;
    QString m_token;
};

class Provider : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.gnome.Shell.SearchProvider2")
public:
    explicit Provider(Searcher *searcher) : m_searcher(searcher) {}
public slots:
    QStringList GetInitialResultSet(const QStringList &terms) {
        stayAwake();
        QStringList out;
        for (const Found &f : m_searcher->find(terms.join(QLatin1Char(' ')))) {
            // GNOME asks for a result's name and icon by its id alone, so the id says whether it is a folder.
            out << (f.isDir ? QStringLiteral("d") : QStringLiteral("f")) + idOf(f.path);
        }
        return out;
    }
    QStringList GetSubsearchResultSet(const QStringList &, const QStringList &terms) { return GetInitialResultSet(terms); }
    QList<QVariantMap> GetResultMetas(const QStringList &ids) {
        QList<QVariantMap> out;
        for (const QString &id : ids) {
            const QByteArray path = pathOf(id.mid(1));
            out.append({{QStringLiteral("id"), id}, {QStringLiteral("name"), nameOf(path)}, {QStringLiteral("description"), folderOf(path)},
                        {QStringLiteral("gicon"), iconOf(path, id.startsWith(QLatin1Char('d')))}});
        }
        return out;
    }
    void ActivateResult(const QString &id, const QStringList &, uint) {
        stayAwake();
        m_searcher->open(id.mid(1), false, QString());
    }
    void LaunchSearch(const QStringList &terms, uint) {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {QStringLiteral("-s"), terms.join(QLatin1Char(' '))});
    }

private:
    Searcher *m_searcher;
};

int run(int argc, char **argv, const QString &socket) {
    QCoreApplication app(argc, argv);
    qDBusRegisterMetaType<RunnerAction>();
    qDBusRegisterMetaType<QList<RunnerAction>>();
    qDBusRegisterMetaType<RunnerMatch>();
    qDBusRegisterMetaType<QList<RunnerMatch>>();
    qDBusRegisterMetaType<QList<QVariantMap>>();
    Searcher searcher(socket);
    Runner runner(&searcher);
    Provider provider(&searcher);
    QDBusConnection bus = QDBusConnection::sessionBus();
    // The objects before the name: whoever waits for the name finds them there.
    if (!bus.registerObject(QStringLiteral("/runner"), &runner, QDBusConnection::ExportAllSlots) ||
        !bus.registerObject(QStringLiteral("/SearchProvider"), &provider, QDBusConnection::ExportAllSlots) || !bus.registerService(QString::fromLatin1(BusName))) {
        std::fprintf(stderr, "everywhere: the desktop's search cannot be answered: %s\n", qPrintable(bus.lastError().message()));
        return 1;
    }
    // The session is over: nobody is left to answer.
    bus.connect(QString(), QStringLiteral("/org/freedesktop/DBus/Local"), QStringLiteral("org.freedesktop.DBus.Local"), QStringLiteral("Disconnected"), &app, SLOT(quit()));
    stayAwake();
    return app.exec();
}

}  // namespace DesktopSearch

#include "desktopsearch.moc"
