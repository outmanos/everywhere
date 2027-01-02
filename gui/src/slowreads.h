#pragma once

#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <functional>
#include <memory>

// Threads for reading files that may never answer: a network drive whose server is gone keeps every thread that asks it.
// Such threads are left behind. They take nobody else's place, no more are sent to a drive that keeps one for ten seconds,
// and they do not keep the program from ending.
class SlowReads {
public:
    explicit SlowReads(int threads);
    ~SlowReads();
    SlowReads(const SlowReads &) = delete;
    SlowReads &operator=(const SlowReads &) = delete;
    // Runs `read` in a thread, then `then` in the main one, with whether it was read: not when its drive stopped answering
    // while it waited for its turn. False when the drive does not answer now.
    bool start(const QString &path, std::function<void()> read, std::function<void(bool)> then = {}, int priority = 0);

    // The first drive these paths are on that does not answer, empty when all do. Asked of network drives and those other
    // programs provide, which get three seconds; one that keeps somebody waiting is not asked again.
    static QString silent(const QStringList &paths);
    // Whether all of these are on the drive that folder is on, by the names of the drives: no disk is asked.
    static bool sameDrive(const QStringList &paths, const QString &folder);
    // Whether no thread is left that reads, after waiting for so long: else the program must end without them.
    static bool allDone(int milliseconds);
    // For tests: another mount table, and what is done to see whether a drive answers. Empty for the usual ones.
    static void pretend(const QByteArray &table, std::function<void(const QString &)> ask);

private:
    std::shared_ptr<QThreadPool> m_pool;
    int m_threads;
    bool m_looking = false;
    QObject m_owner;  // of the timer

    static void makeRoom(QThreadPool *pool, int threads);
    void lookAgain();
};
