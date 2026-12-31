#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class QThreadPool;
class QThread;
namespace ev {
struct Row;
}

// Answers the window-message IPC that programs written for Everything use (the query and version calls of its SDK),
// so they work when only Everywhere is installed. Windows only; it lives in the GUI process because window messages
// reach a window in the user's session, and the service runs in another one. Searches go to the service over the
// GUI's own connection, so every answer is filtered by the user the GUI runs as.
class EverythingIpc : public QObject {
    Q_OBJECT
public:
    explicit EverythingIpc(QString socketPath, QObject *parent = nullptr);
    ~EverythingIpc() override;

    // The window class clients look for: Everything's default instance when `instance` is empty, otherwise a named one.
    static QString className(const QString &instance);

    // For the window test: sends the window of `instance` the version call `what` (0 major, 1 minor) and returns the answer,
    // or -1 when there is no such window; and removes a key under the user's registry hive.
    static qint64 askWindow(const QString &instance, quint32 what);
    static void removeUserKey(const QString &subKey);

    // Creates the hidden window. Fails, saying why, when another window already has the class (a real Everything).
    // Also serves the version 3 named pipe of Everything 1.5 ("Everything IPC", or "Everything IPC (instance)"), unless a
    // running Everything has it already.
    bool start(const QString &instance, QString *error);
    void stop();
    bool running() const { return m_window != nullptr; }
    const QString &instanceClass() const { return m_class; }
    // The pipe's name, as clients open it, and whether it is served.
    static QString pipeName(const QString &instance);
    bool pipeRunning() const { return m_pipe != nullptr; }

    // Answers one message of the version 3 pipe: the command and its data, the reply's code and data. Public so the
    // window test can drive the same code; the pipe's thread calls it for each message.
    quint32 handlePipe(quint32 command, const QByteArray &data, QByteArray *reply);
    // READ_JOURNAL's stream: the changes from *next on, in the form Everything3.c reads them with these flags; *next moves
    // past them. A next of UINT64_MAX starts at the newest change.
    QByteArray pipeJournal(quint64 *next, quint32 flags);

    // Answers one request as the window procedure would; public so the window test can drive the same code.
    qint64 handleMessage(quint32 message, quint64 wparam, qint64 lparam);

signals:
    // A program asked Everything to exit (Everything_Exit): the program closes, as with -exit.
    void exitRequested();

private:
    struct Request;
    qint64 handleCopyData(quint64 wparam, qint64 lparam);
    void answer(const Request &request);
    // The run history of one file, by its full path (Everything's form, backslashes): how often it was opened, or
    // with `set` >= 0 that count set, or with `increment` one more opening noted (count and date). The count after.
    qint64 runCount(const QString &path, qint64 set, bool increment);
    // Forgets the whole run history of the user (Everything_DeleteRunHistory).
    bool deleteRunHistory();

    QString m_socket;
    QString m_class;
    void *m_window = nullptr;
    bool m_registered = false;
    std::unique_ptr<QThreadPool> m_pool;
    std::atomic_int m_pending{0};
    // The version 3 pipe's server, on a thread of its own so a search never holds up the window.
    QThread *m_pipe = nullptr;
    void startPipe(const QString &instance);
    void stopPipe();
    quint32 pipeSearch(const QByteArray &data, QByteArray *reply);
    quint32 pipeFind(const QByteArray &data, QByteArray *reply);
    // The entry at a full path (Everything's form), as the service has it; false when there is none.
    bool pipeEntry(const QString &path, ev::Row *out);

    friend struct IpcWindow;
};
