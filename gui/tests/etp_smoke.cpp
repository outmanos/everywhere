#include "etpclient.h"
#include "protocol.h"
#include <QCoreApplication>
#include <QUrl>
#include <QElapsedTimer>
#include <thread>
#include <chrono>
#include <cstdio>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    EtpClient client({QStringLiteral("127.0.0.1"), QStringLiteral("fixture"), QStringLiteral("fixture"), 45585}, cancelled);
    QString error; ev::Results r; int failures = 0;
    auto check = [&](bool okay, const char *name) { std::fprintf(stderr, "%s %s\n", okay ? "PASS" : "FAIL", name); failures += !okay; };
    check(client.open(&error), "login and ETP extension handshake");
    bool ok = client.search(QStringLiteral("fixture"), ev::Fresh, ev::SortSize, 0, 1, &r, &error);
    check(ok && r.total == 2 && r.rows.size() == 1 && r.rows[0].size == 42 && QUrl::fromEncoded(r.rows[0].remoteUrl).fileName() == QLatin1String("a #1.txt"), "paged result metadata and escaped FTP link");
    ok = client.search(QStringLiteral("fixture"), 0, ev::SortName, 1, 1, &r, &error);
    check(ok && r.rows.size() == 1 && r.rows[0].isDir(), "folder page");
    check(!client.search(QStringLiteral("bad\r\nSITE BAD"), 0, ev::SortName, 0, 1, &r, &error), "command injection rejected");
    check(!client.search(QStringLiteral("fixture"), 0, ev::SortRandom, 0, 1, &r, &error), "unsupported sorting rejected");
    check(!client.search(QStringLiteral("bad-number"), 0, ev::SortName, 0, 1, &r, &error) && !error.isEmpty(), "malformed numeric response rejected");
    QElapsedTimer elapsed; elapsed.start();
    std::thread cancel([&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); cancelled->store(true); });
    ok = client.search(QStringLiteral("wait"), 0, ev::SortName, 0, 1, &r, &error);
    cancel.join();
    check(!ok && error == QLatin1String("cancelled") && elapsed.elapsed() < 3000, "deterministic cancellation closes a blocked query");
    return failures;
}
