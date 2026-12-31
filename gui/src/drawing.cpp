#include "drawing.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QProcess>

#include <csignal>
#include <cstdio>
#include <cstring>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#else
#include <sys/prctl.h>
#include <sys/resource.h>
#endif

namespace {
constexpr int Seconds = 5;
constexpr qint64 LargestFile = 32 << 20;
}

bool Drawing::is(const QImageReader &reader) {
    const QByteArray format = reader.format().toLower();
    return format == "svg" || format == "svgz";
}

QImage Drawing::read(const QString &path, const QSize &most, QSize *full) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray data = file.read(LargestFile + 1);
    if (data.isEmpty() || data.size() > LargestFile) return {};
    QProcess process;
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--draw"), QString::number(most.width()), QString::number(most.height())});
    if (!process.waitForStarted()) return {};
    process.write(data);
    process.closeWriteChannel();
    // Less than the ten seconds after which SlowReads takes the drive for one that does not answer.
    if (!process.waitForFinished((Seconds + 3) * 1000)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return {};
    const QByteArray out = process.readAllStandardOutput();
    const qsizetype end = out.indexOf('\n');
    const QList<QByteArray> size = out.left(qMax<qsizetype>(end, 0)).split(' ');
    if (size.size() != 2) return {};
    if (full) *full = QSize(size[0].toInt(), size[1].toInt());
    return QImage::fromData(out.mid(end + 1), "PNG");
}

bool Drawing::asked(int argc, char **argv) { return argc == 4 && std::strcmp(argv[1], "--draw") == 0; }

int Drawing::draw(int argc, char **argv) {
#ifndef Q_OS_WIN
    const rlimit time{Seconds, Seconds}, memory{1 << 30, 1 << 30}, files{0, 0};
    ::setrlimit(RLIMIT_CPU, &time);
    ::setrlimit(RLIMIT_AS, &memory);
    ::setrlimit(RLIMIT_CORE, &files);
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    qputenv("QT_QPA_PLATFORM", "offscreen");
#else
    // (The installer has only Qt's own platform there, which shows nothing without a window.)
    ::_setmode(::_fileno(stdin), _O_BINARY);
    ::_setmode(::_fileno(stdout), _O_BINARY);
#endif
    qunsetenv("QT_SCALE_FACTOR");
    const QSize most(atoi(argv[2]), atoi(argv[3]));
    QGuiApplication app(argc, argv);
    QFile in, out;
    if (!in.open(stdin, QIODevice::ReadOnly) || !out.open(stdout, QIODevice::WriteOnly)) return 1;
    QByteArray data = in.readAll();
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QSize full = reader.size();
    if (!is(reader) || most.isEmpty() || full.isEmpty()) return 1;
    if (full.width() > most.width() || full.height() > most.height()) reader.setScaledSize(full.scaled(most, Qt::KeepAspectRatio).expandedTo({1, 1}));
    const QImage image = reader.read();
    if (image.isNull()) return 1;
    out.write(QByteArray::number(full.width()) + ' ' + QByteArray::number(full.height()) + '\n');
    return image.save(&out, "PNG", 1) ? 0 : 1;
}
