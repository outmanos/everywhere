#include "behavior.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *message) {
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", message);
        failures += ok ? 0 : 1;
    };
#ifndef Q_OS_WIN
    std::printf("skipped: the native paste is a Windows behavior\n");
    return 0;
#else
    QTemporaryDir state;
    const QString folder = state.path() + QStringLiteral("/in-place");
    QDir().mkpath(folder);
    const QString source = folder + QStringLiteral("/native-paste.txt");
    QFile file(source);
    if (!file.open(QIODevice::WriteOnly) || file.write("hello") != 5) return 2;
    file.close();

    // A paste into the folder the file is in must make Windows' own copy name, not skip it.
    const Behavior::PasteResult first = Behavior::pasteClipboardInto(folder, {source}, false);
    check(first.done == 1, "the first paste copies the file");
    check(QFile::exists(folder + QStringLiteral("/native-paste - Copy.txt")),
          "the first paste gets Windows' ' - Copy' name");
    const Behavior::PasteResult second = Behavior::pasteClipboardInto(folder, {source}, false);
    check(second.done == 1, "the second paste copies the file again");
    check(QFile::exists(folder + QStringLiteral("/native-paste - Copy (2).txt")),
          "the second paste gets Windows' ' - Copy (2)' name");
    check(first.made.size() == 1 && second.made.size() == 1, "both pastes report their destination for Undo");

    // Copying into another folder keeps the original name.
    const QString other = state.path() + QStringLiteral("/elsewhere");
    QDir().mkpath(other);
    const Behavior::PasteResult moved = Behavior::pasteClipboardInto(other, {source}, false);
    check(moved.done == 1 && QFile::exists(other + QStringLiteral("/native-paste.txt")),
          "a paste into another folder keeps the original name");
    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
#endif
}
