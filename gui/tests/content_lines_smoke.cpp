#include "previewpane.h"
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QTest>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); QTemporaryDir temporary;
    QFile file(temporary.filePath(QStringLiteral("text.txt"))); if (!file.open(QIODevice::WriteOnly)) return 1; file.write("nothing\nNEEDLE here\nlast needle"); file.close();
    ev::Row row; row.path = QFile::encodeName(file.fileName()); row.size = QFileInfo(file).size();
    PreviewPane preview; QSignalSpy loaded(&preview, &PreviewPane::loaded);
    int failures = 0;
    auto check = [&](bool ok, const char *text) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", text); failures += !ok; };
    preview.preview(&row, QStringLiteral("content:needle"));
    check(loaded.wait(5000) && preview.contentText() == QStringLiteral("2:1: NEEDLE here\n3:1: last needle"), "actual CLI helper supplies numbered matching excerpts asynchronously");
    check(preview.details().contains(QStringLiteral("first 1 MiB")), "preview explains its read and output bounds");
    preview.preview(&row, QStringLiteral("content:needle"), ev::MatchCase);
    check(loaded.wait(5000) && preview.contentText() == QStringLiteral("3:1: last needle"), "preview honors the current case option");
    preview.preview(&row, QStringLiteral("content:needle")); preview.preview(nullptr);
    QTest::qWait(100);
    check(preview.contentText().isEmpty() && preview.details().isEmpty(), "selection changes discard stale helper output");
    preview.preview(&row);
    check(loaded.wait(5000) && preview.contentText().startsWith(QStringLiteral("nothing")), "ordinary preview remains available outside content queries");
    return failures;
}
