#include "windowsclipboard.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QTemporaryDir>

#include <objidl.h>
#include <ole2.h>
#include <shlobj.h>
#include <windows.h>

#include <cstdio>
#include <cstring>

namespace {

bool readNativeClipboard(QStringList *paths, DWORD *effect, bool *hasMimeUrls, QString *error) {
    OleInitialize(nullptr);
    IDataObject *object = nullptr;
    if (FAILED(OleGetClipboard(&object)) || !object) {
        *error = QStringLiteral("OleGetClipboard failed");
        return false;
    }
    FORMATETC dropFormat{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium{};
    if (FAILED(object->GetData(&dropFormat, &medium)) || medium.tymed != TYMED_HGLOBAL || !medium.hGlobal) {
        *error = QStringLiteral("no CF_HDROP on the clipboard");
        object->Release();
        return false;
    }
    auto *drop = static_cast<const DROPFILES *>(GlobalLock(medium.hGlobal));
    if (!drop || !drop->fWide) {
        if (drop) GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        object->Release();
        *error = QStringLiteral("CF_HDROP is not a wide file list");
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
    *hasMimeUrls = mime && mime->hasUrls();
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *message) {
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", message);
        failures += ok ? 0 : 1;
    };

    QTemporaryDir state;
    const QString firstFolder = state.path() + QStringLiteral("/one");
    const QString secondFolder = state.path() + QStringLiteral("/two");
    QDir().mkpath(firstFolder);
    QDir().mkpath(secondFolder);
    const QString first = firstFolder + QStringLiteral("/alpha.txt");
    const QString second = secondFolder + QStringLiteral("/beta.txt");
    for (const QString &path : {first, second}) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write("fixture") != 7) return 2;
    }
    const QStringList wanted = {first, second};

    QString error;
    check(WindowsClipboard::copyFiles(wanted, false, &error), "copy puts the files on the Windows clipboard");
    QStringList paths;
    DWORD effect = 0;
    bool mimeUrls = false;
    check(readNativeClipboard(&paths, &effect, &mimeUrls, &error), "the clipboard exposes CF_HDROP");
    check(paths.size() == 2, "both files are in the drop list");
    bool both = true;
    for (const QString &path : wanted)
        both = both && paths.contains(QDir::toNativeSeparators(path), Qt::CaseInsensitive);
    check(both, "the drop list holds both paths exactly once");
    check(effect == DROPEFFECT_COPY, "a copy says DROPEFFECT_COPY");
    check(mimeUrls, "the app's own Qt clipboard view still has the file URLs for Edit > Paste");
    check(!WindowsClipboard::isCutSelection(), "a copy is not a cut");

    check(WindowsClipboard::copyFiles(wanted, true, &error), "cut puts the files on the Windows clipboard");
    paths.clear();
    check(readNativeClipboard(&paths, &effect, &mimeUrls, &error), "the cut clipboard exposes CF_HDROP");
    check(effect == DROPEFFECT_MOVE, "a cut says DROPEFFECT_MOVE");
    check(WindowsClipboard::isCutSelection(), "the cut is recognized by the app");

    if (argc > 1) {
        const QStringList one = {QString::fromLocal8Bit(argv[1])};
        check(WindowsClipboard::copyFiles(one, false, &error), "left one real file on the clipboard for a paste test");
    }
    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}

