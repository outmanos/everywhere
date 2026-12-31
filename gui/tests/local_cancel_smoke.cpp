#include "protocol.h"
#include <QCoreApplication>
#include <cstdio>
// This transport test has one literal query. External-list expansion is tested separately.
namespace SearchLists {
bool expand(const QString &query, QString *out, QString *error) {
    if (query != QStringLiteral("held-fixture")) { *error = QStringLiteral("unexpected fixture"); return false; }
    *out = query; return true;
}
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc != 2) return 2;
    const QString socket = QString::fromLocal8Bit(argv[1]);
    ev::Client client(socket);
    bool progress = false, cancelled = false;
    QString cancelError;
    client.onProgress([&](quint64, quint64 total, int) {
        if (progress) return;
        progress = total == 42;
        cancelled = ev::Client::cancelSearches(socket, &cancelError);
    });
    ev::Results result; QString error;
    const bool ok = client.search(QStringLiteral("held-fixture"), ev::Fresh, ev::SortName, 0, 0, 10, &result, &error);
    const bool passed = progress && cancelled && cancelError.isEmpty() && !ok && error == QStringLiteral("cancelled");
    std::printf("%s: local progress invokes cancellation on a separate connection and terminates the held search\n", passed ? "ok" : "FAIL");
    return passed ? 0 : 1;
}
