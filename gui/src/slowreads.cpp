#include "slowreads.h"

#include "files.h"
#include "protocol.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QList>
#include <QMutex>
#include <QSemaphore>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace {

constexpr qint64 Stuck = 10000, Wait = 3000, Slow = 1500;

struct Mount {
    QByteArray point, kind, device = {};
};

struct Reading {
    quint64 number;
    const QThreadPool *pool;
    QByteArray mount;
    QElapsedTimer since;
};

struct Shared {
    QMutex lock;
    quint64 last = 0;
    QList<Reading> reading;
    QList<std::weak_ptr<QThreadPool>> pools;
    QList<std::shared_ptr<QThreadPool>> left;  // their owner is gone
    QByteArray table;
    std::function<void(const QString &)> ask;
};

// Never destroyed: a thread may come back after everything else is gone.
Shared &shared() {
    static Shared *const all = new Shared;
    return *all;
}

// What is mounted, from the kernel's list: asking a path itself could wait forever.
QList<Mount> mounts() {
    QList<Mount> out;
#ifndef Q_OS_WIN
    QByteArray table;
    {
        const QMutexLocker held(&shared().lock);
        table = shared().table;
    }
    if (table.isEmpty()) {
        QFile file(QStringLiteral("/proc/self/mountinfo"));
        if (file.open(QIODevice::ReadOnly)) table = file.readAll();
    }
    for (const QByteArray &line : table.split('\n')) {
        const QList<QByteArray> fields = line.split(' ');
        const qsizetype dash = fields.indexOf(QByteArray("-"), 6);
        if (dash < 0 || dash + 1 >= fields.size()) continue;
        QByteArray point;
        const QByteArray &written = fields[4];
        for (qsizetype i = 0; i < written.size(); ++i) {
            bool octal = false;
            const int code = written[i] == '\\' ? written.mid(i + 1, 3).toInt(&octal, 8) : 0;
            point += octal ? static_cast<char>(code) : written[i];
            if (octal) i += 3;
        }
        out.append({point, fields[dash + 1], fields.value(dash + 2)});
    }
#endif
    return out;
}

Mount mountOf(const QString &path, const QList<Mount> &all) {
#ifdef Q_OS_WIN
    Q_UNUSED(all);
    const QString plain = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
    // A share is \\server\name.
    if (plain.startsWith(QLatin1String("//"))) return {plain.section(QLatin1Char('/'), 0, 3).toUtf8(), "nfs"};
    return {plain.left(2).toUtf8(), QByteArray()};
#else
    const QByteArray wanted = ev::encodePath(path);
    Mount best;
    for (const Mount &m : all) {
        const bool holds = m.point == "/" || wanted == m.point || (wanted.startsWith(m.point) && wanted[m.point.size()] == '/');
        // The later one of two at the same place is the one seen.
        if (holds && m.point.size() >= best.point.size()) best = m;
    }
    return best;
#endif
}

// A thread of this drive that has not come back for `Stuck`, or `most` of them that take their time. With the lock held.
bool isStuck(const QByteArray &mount, int most) {
    int slow = 0;
    for (const Reading &r : shared().reading) {
        if (r.mount == mount && r.since.elapsed() > Stuck) return true;
        slow += r.mount == mount && r.since.elapsed() > Slow;
    }
    return slow >= most;
}

}  // namespace

SlowReads::SlowReads(int threads) : m_pool(std::make_shared<QThreadPool>()), m_threads(threads) {
    m_pool->setMaxThreadCount(threads);
    const QMutexLocker held(&shared().lock);
    shared().pools.removeIf([](const std::weak_ptr<QThreadPool> &pool) { return pool.expired(); });
    shared().pools.append(m_pool);
}

SlowReads::~SlowReads() {
    m_pool->clear();
    if (m_pool->waitForDone(200)) return;
    const QMutexLocker held(&shared().lock);
    shared().left.append(m_pool);
}

// One more thread for each that is kept waiting, so that the others get on.
void SlowReads::makeRoom(QThreadPool *pool, int threads) {
    int slow = 0;
    {
        const QMutexLocker held(&shared().lock);
        for (const Reading &r : std::as_const(shared().reading)) slow += r.pool == pool && r.since.elapsed() > Slow;
    }
    pool->setMaxThreadCount(threads + qMin(slow, 16));
}

bool SlowReads::sameDrive(const QStringList &paths, const QString &folder) {
    const QList<Mount> all = mounts();
    // Two mounts of one drive (subvolumes of btrfs) have the same device. Windows has no such list, only the letter.
    const auto drive = [&all](const QString &path) {
        const Mount mount = mountOf(path, all);
        return mount.device.isEmpty() ? mount.point.toLower() : mount.device;
    };
    const QByteArray there = drive(folder);
    return std::all_of(paths.begin(), paths.end(), [&](const QString &path) { return drive(path) == there; });
}

bool SlowReads::start(const QString &path, std::function<void()> read, std::function<void(bool)> then, int priority) {
    const QByteArray mount = mountOf(path, mounts()).point;
    {
        const QMutexLocker held(&shared().lock);
        if (isStuck(mount, qMax(1, m_threads / 2))) return false;
    }
    makeRoom(m_pool.get(), m_threads);
    m_pool->start([pool = m_pool.get(), most = qMax(1, m_threads / 2), mount, read = std::move(read), then = std::move(then)] {
        quint64 number = 0;
        {
            const QMutexLocker held(&shared().lock);
            if (!isStuck(mount, most)) {
                shared().reading.append({number = ++shared().last, pool, mount, {}});
                shared().reading.last().since.start();
            }
        }
        if (number) read();
        // Before the thread counts as done, or the program could end in between.
        if (then) QMetaObject::invokeMethod(qApp, [then, done = number != 0] { then(done); }, Qt::QueuedConnection);
        const QMutexLocker held(&shared().lock);
        shared().reading.removeIf([number](const Reading &r) { return r.number == number; });
    }, priority);
    // What waits in the queue has nobody else to ask for more threads.
    if (!m_looking && QThread::currentThread() == qApp->thread()) {
        m_looking = true;
        QTimer::singleShot(Slow + 100, &m_owner, [this] { lookAgain(); });
    }
    return true;
}

void SlowReads::lookAgain() {
    makeRoom(m_pool.get(), m_threads);
    m_looking = m_pool->activeThreadCount() > 0;
    if (m_looking) QTimer::singleShot(Slow + 100, &m_owner, [this] { lookAgain(); });
}

QString SlowReads::silent(const QStringList &paths) {
    static const QList<QByteArray> remote = {"nfs", "nfs4", "cifs", "smb3", "smbfs", "9p", "ceph", "afs", "autofs", "ncpfs", "virtiofs", "davfs", "glusterfs"};
    static SlowReads asking(4);
    const QList<Mount> all = mounts();
    QSet<QByteArray> answered;
    QStringView folder;
    for (const QString &path : paths) {
        const QStringView above = QStringView(path).left(path.lastIndexOf(QLatin1Char('/')));
        if (!folder.isNull() && above == folder) continue;  // most are beside the one before
        folder = above;
        const Mount mount = mountOf(path, all);
        if (answered.contains(mount.point)) continue;
        answered.insert(mount.point);
        if (!remote.contains(mount.kind) && !mount.kind.startsWith("fuse")) continue;
        std::function<void(const QString &)> ask;
        bool waited = false;  // somebody waits for it already
        {
            const QMutexLocker held(&shared().lock);
            ask = shared().ask;
            for (const Reading &r : std::as_const(shared().reading)) waited |= r.mount == mount.point && r.since.elapsed() > Wait * 2 / 3;
        }
        const auto done = std::make_shared<QSemaphore>();
        const bool ok = !waited && asking.start(path, [path, ask, done] {
            if (ask) ask(path);
            else Files::taken(path);
            done->release();
        }) && done->tryAcquire(1, static_cast<int>(Wait));
        if (!ok) return Files::shown(ev::decodePath(mount.point));
    }
    return {};
}

bool SlowReads::allDone(int milliseconds) {
    QElapsedTimer clock;
    clock.start();
    QList<std::shared_ptr<QThreadPool>> pools;
    {
        const QMutexLocker held(&shared().lock);
        pools = shared().left;
        for (const auto &pool : std::as_const(shared().pools))
            if (auto there = pool.lock(); there && !pools.contains(there)) pools.append(there);
    }
    bool done = true;
    for (const auto &pool : std::as_const(pools)) done = pool->waitForDone(static_cast<int>(qMax<qint64>(0, milliseconds - clock.elapsed()))) && done;
    if (!done) {
        // Kept, so that none is waited for when it is destroyed.
        const QMutexLocker held(&shared().lock);
        shared().left = pools;
    }
    return done;
}

void SlowReads::pretend(const QByteArray &table, std::function<void(const QString &)> ask) {
    const QMutexLocker held(&shared().lock);
    shared().table = table;
    shared().ask = std::move(ask);
}
