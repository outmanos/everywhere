#include "mainwindow.h"
#include "bookmarkeditor.h"
#include "bookmarksdialog.h"
#include <QApplication>
#include <QDialog>
#include <QLineEdit>
#include <QSpinBox>
#include <QComboBox>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QDir>
#include <QEventLoop>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state;
    app.setOrganizationName("EtpBookmarkSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    QString error; QStringList notes;
    const auto imported = Importer::bookmarksFromCsv("Name,Type,Search,Index,Host,Link Type\nETP fixture,0,fixture,2,127.0.0.1:45585,3\n", {}, &error, &notes);
    check(imported.size() == 1 && error.isEmpty() && notes.isEmpty(), "native ETP context imports without being discarded");
    if (imported.isEmpty()) return 1;
    const Bookmark remote = imported.first();
    BookmarksDialog organizer(imported);
    const auto back = Importer::bookmarksFromCsv(organizer.exportCsv(&error), {}, &error, &notes);
    saveBookmarks(imported); const auto saved = loadBookmarks();
    check(back.size() == 1 && back[0].etp && back[0].etpHost == remote.etpHost && back[0].linkType == 3 && saved.size() == 1 && saved[0].etp && saved[0].linkType == 3,
          "CSV and settings preserve the server, index and FTP link type");
    BookmarkEditor editor(remote, {}, {});
    auto *host = editor.findChild<QLineEdit *>("bookmarkEtpHost");
    auto *link = editor.findChild<QComboBox *>("bookmarkLinkType");
    check(host && host->isEnabled() && host->text() == remote.etpHost && link && link->isEnabled() && link->count() == 4 && link->currentIndex() == 3 && editor.bookmark().etp && editor.okEnabled(), "editor restores native server/link fields and choices");
    const QString captures = qEnvironmentVariable("EVERYWHERE_GUI_CAPTURE_DIR");
    if (!captures.isEmpty()) { QDir().mkpath(captures); editor.show(); QCoreApplication::processEvents(); editor.grab().save(captures + QStringLiteral("/etp-bookmark-editor.png")); editor.hide(); }
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock"));
    const QString original = window.query();
    QTimer::singleShot(0, [&] { if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject(); });
    window.openBookmark(remote);
    check(!window.model()->isRemote() && window.query() == original, "canceling connection leaves the current index and query intact");
    bool prefilled = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *h = dialog->findChild<QLineEdit *>("etpHost"); auto *p = dialog->findChild<QSpinBox *>("etpPort");
        prefilled = h && p && h->text() == QLatin1String("127.0.0.1") && p->value() == 45585;
        dialog->findChild<QLineEdit *>("etpUser")->setText("fixture");
        dialog->findChild<QLineEdit *>("etpPassword")->setText("fixture"); dialog->accept();
    });
    QEventLoop connected;
    const auto connection = QObject::connect(window.model(), &ResultModel::remoteChanged, &connected, &QEventLoop::quit);
    QTimer::singleShot(10000, &connected, &QEventLoop::quit);
    window.openBookmark(remote); connected.exec(); QObject::disconnect(connection);
    check(prefilled && window.model()->isRemote() && window.query() == QLatin1String("fixture"), "bookmark connects asynchronously and applies its query after login");
    window.openBookmark(remote);
    check(QApplication::activeModalWidget() == nullptr && window.model()->isRemote(), "same-server bookmark reuses the authenticated connection");
    Bookmark local; local.name = QStringLiteral("Local"); local.fileListLocal = true; local.state.query = QStringLiteral("ext:rs");
    QEventLoop disconnected;
    const auto dc = QObject::connect(window.model(), &ResultModel::remoteChanged, &disconnected, &QEventLoop::quit);
    QTimer::singleShot(10000, &disconnected, &QEventLoop::quit);
    window.openBookmark(local); disconnected.exec(); QObject::disconnect(dc);
    check(!window.model()->isRemote() && window.query() == QLatin1String("ext:rs"), "Local database bookmark disconnects and applies the local query");
    return failures;
}
