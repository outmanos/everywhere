#include "mainwindow.h"
#include "resultmodel.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#include <objidl.h>
#include <ole2.h>
#include <shlobj.h>
#include <windows.h>

namespace {

bool readNativeClipboard(QStringList *paths, DWORD *effect, bool *mimeUrls, QString *error) {
    OleInitialize(nullptr);
    IDataObject *object = nullptr;
    if (FAILED(OleGetClipboard(&object)) || !object) {
        *error = QStringLiteral("OleGetClipboard failed");
        return false;
    }
    FORMATETC dropFormat{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (FAILED(object->GetData(&dropFormat, &medium)) || medium.tymed != TYMED_HGLOBAL || !medium.hGlobal) {
        object->Release();
        *error = QStringLiteral("no CF_HDROP");
        return false;
    }
    auto *drop = static_cast<const DROPFILES *>(GlobalLock(medium.hGlobal));
    if (!drop || !drop->fWide) {
        if (drop) GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        object->Release();
        *error = QStringLiteral("CF_HDROP is not wide");
        return false;
    }
    auto *cursor = reinterpret_cast<const wchar_t *>(reinterpret_cast<const BYTE *>(drop) + drop->pFiles);
    while (*cursor) {
        paths->append(QString::fromWCharArray(cursor));
        cursor += wcslen(cursor) + 1;
    }
    GlobalUnlock(medium.hGlobal);
    ReleaseStgMedium(&medium);

    FORMATETC effectFormat{RegisterClipboardFormatW(L"Preferred DropEffect"), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM effectMedium{};
    *effect = DROPEFFECT_COPY;
    if (SUCCEEDED(object->GetData(&effectFormat, &effectMedium))) {
        if (effectMedium.tymed == TYMED_HGLOBAL && effectMedium.hGlobal) {
            const auto *value = static_cast<const DWORD *>(GlobalLock(effectMedium.hGlobal));
            if (value) {
                *effect = *value;
                GlobalUnlock(effectMedium.hGlobal);
            }
        }
        ReleaseStgMedium(&effectMedium);
    }
    object->Release();
    const QMimeData *mime = QApplication::clipboard()->mimeData();
    *mimeUrls = mime && mime->hasUrls();
    return true;
}

QAction *actionInMenu(QMenu *menu, const QString &text) {
    for (QAction *action : menu->actions())
        if (!action->isSeparator() && action->text() == text) return action;
    return nullptr;
}

}  // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state;
    app.setOrganizationName("ResultCopySmoke");
    app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());

    int failures = 0;
    auto check = [&](bool ok, const char *message) {
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", message);
        failures += ok ? 0 : 1;
    };

    QDir().mkpath(state.path() + QStringLiteral("/fixtures"));
    const QString file = state.path() + QStringLiteral("/fixtures/native-copy.txt");
    QFile data(file);
    if (!data.open(QIODevice::WriteOnly) || data.write("hello") != 5) return 2;
    const QString efu = state.path() + QStringLiteral("/copy.efu");
    QFile list(efu);
    if (!list.open(QIODevice::WriteOnly)) return 2;
    QByteArray forward = QDir::toNativeSeparators(file).toUtf8();
    list.write("Filename,Size,Date Modified,Attributes\n");
    list.write(forward);
    list.write(",5,134390000000000000,32\n");
    list.close();

    const QString socket = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("/run/everywhere/everywhere.sock");
    MainWindow window(socket);
    window.show();
    QEventLoop loaded;
    QObject::connect(window.model(), &ResultModel::fileListChanged, &loaded, &QEventLoop::quit);
    QTimer::singleShot(10000, &loaded, &QEventLoop::quit);
    window.openFileList(efu);
    loaded.exec();
    QString error;
    const bool loadedOk = window.model()->searchAndWait(QString(), ev::Fresh, ev::SortName, &error);
    if (!loadedOk) std::printf("load error: %s\n", qPrintable(error));
    check(loadedOk, "the file list loads");
    check(window.model()->rowCount() >= 1, "the fixture row is shown");
    window.selectOnly(0);
    QString expected;
    if (const ev::Row *selected = window.model()->row(0)) expected = ev::decodePath(selected->path);
    check(!expected.isEmpty(), "the first row has a path");
    QCoreApplication::processEvents();

    QMenu *edit = nullptr;
    for (QAction *top : window.menuBar()->actions())
        if (top->menu() && top->text() == QStringLiteral("&Edit")) edit = top->menu();
    check(edit != nullptr, "the Edit menu exists");
    QAction *copy = edit ? actionInMenu(edit, QStringLiteral("&Copy")) : nullptr;
    QAction *cut = edit ? actionInMenu(edit, QStringLiteral("Cu&t")) : nullptr;
    check(copy && cut, "the Copy and Cut actions exist");
    QApplication::clipboard()->clear();
    if (copy) copy->trigger();
    QStringList paths;
    DWORD effect = 0;
    bool mimeUrls = false;
    check(readNativeClipboard(&paths, &effect, &mimeUrls, &error), "Copy puts CF_HDROP on the clipboard");
    check(paths.size() == 1 && QDir::toNativeSeparators(paths.value(0)) == QDir::toNativeSeparators(expected),
          "Copy puts the selected file on the clipboard");
    check(effect == DROPEFFECT_COPY, "Copy sets the copy drop effect");
    check(mimeUrls, "the Qt clipboard still exposes the file URLs");
    if (cut) cut->trigger();
    paths.clear();
    check(readNativeClipboard(&paths, &effect, &mimeUrls, &error), "Cut puts CF_HDROP on the clipboard");
    check(effect == DROPEFFECT_MOVE, "Cut sets the move drop effect");
    QApplication::clipboard()->clear();

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}




