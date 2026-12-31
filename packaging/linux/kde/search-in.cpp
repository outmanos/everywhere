#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>
#include <KIO/StatJob>
#include <cstdio>
#include <unistd.h>

namespace {
QString term(QString path) {
    // Decode once in the query parser. Escape ampersands before introducing entities.
    path.replace(QLatin1Char('&'), QStringLiteral("&#38:"));
    path.replace(QLatin1Char('"'), QStringLiteral("&quot:"));
    return QStringLiteral("case:infolder:\"%1\"").arg(path);
}
QStringList trashFolders() {
    QStringList folders{QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Trash/files")};
    const QString uid = QString::number(getuid());
    for (const auto &volume : QStorageInfo::mountedVolumes()) {
        if (!volume.isValid() || !volume.isReady()) continue;
        const QDir root(volume.rootPath());
        for (const QString &relative : {QStringLiteral(".Trash/") + uid, QStringLiteral(".Trash-") + uid}) {
            const QFileInfo trash(root.filePath(relative));
            const QString files = QDir(trash.filePath()).filePath(QStringLiteral("files"));
            if (trash.isDir() && !trash.isSymLink() && trash.ownerId() == getuid() && QFileInfo(files).isDir()) folders << files;
        }
    }
    for (QString &folder : folders) {
        const QString canonical = QFileInfo(folder).canonicalFilePath();
        if (!canonical.isEmpty()) folder = canonical;
    }
    folders.removeDuplicates();
    return folders;
}
QString queryFor(const QUrl &url, QString *error) {
    if (!url.isValid() || !url.userInfo().isEmpty() || (!url.isLocalFile() && url.scheme() != QLatin1String("trash")) || !url.query().isEmpty() || !url.fragment().isEmpty() ||
        (!url.host().isEmpty() && url.host() != QLatin1String("localhost"))) {
        *error = QStringLiteral("Select a local folder or a folder in Trash.");
        return {};
    }
    if (url.scheme() == QLatin1String("trash") && (url.path().isEmpty() || url.path() == QLatin1String("/"))) {
        QStringList terms;
        for (const QString &path : trashFolders()) terms << term(path);
        return QLatin1Char('<') + terms.join(QLatin1Char('|')) + QLatin1Char('>');
    }
    QUrl local = url;
    if (!local.isLocalFile()) {
        auto *job = KIO::mostLocalUrl(url, KIO::HideProgressInfo);
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, job, [job] { job->kill(KJob::EmitResult); });
        timeout.start(10000);
        if (!job->exec()) { *error = job->errorString(); return {}; }
        local = job->mostLocalUrl();
    }
    if (local.host() == QLatin1String("localhost")) local.setHost(QString());
    const QFileInfo folder(local.toLocalFile());
    if (!local.isLocalFile() || !folder.isDir()) { *error = QStringLiteral("The selected folder is not available on this computer."); return {}; }
    return term(folder.canonicalFilePath());
}
}
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("everywhere-search-in"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Search a local or KDE Trash folder in Everywhere."));
    parser.addHelpOption();
    QCommandLineOption print(QStringLiteral("print-query"), QStringLiteral("Print the resolved query without opening a window."));
    parser.addOption(print);
    parser.addPositionalArgument(QStringLiteral("url"), QStringLiteral("Folder URL supplied by the file manager."));
    parser.process(app);
    QString error;
    QString query;
    if (parser.positionalArguments().size() == 1) query = queryFor(QUrl::fromUserInput(parser.positionalArguments().first(), QDir::currentPath(), QUrl::AssumeLocalFile), &error);
    else error = QStringLiteral("Select one folder to search.");
    if (error.isEmpty() && parser.isSet(print)) { std::printf("%s\n", qPrintable(query)); return 0; }
    if (error.isEmpty() && QProcess::startDetached(QStringLiteral("everywhere"), {QStringLiteral("--new-tab"), QStringLiteral("--search"), query})) return 0;
    if (error.isEmpty()) error = QStringLiteral("Could not start Everywhere. Check that everywhere is installed.");
    std::fprintf(stderr, "everywhere-search-in: %s\n", qPrintable(error));
    if (!parser.isSet(print)) QMessageBox::warning(nullptr, QStringLiteral("Search in Everywhere"), error);
    return 1;
}
