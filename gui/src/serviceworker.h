// Talks to the service on its own thread, so a slow search never freezes the window.
// It owns the one connection: the service keeps each connection's last result list, so
// searches and the page fetches that follow them must all go through the same one.
#pragma once

#include <QMutex>
#include <QObject>

#include <atomic>
#include <memory>

#include "protocol.h"

class ServiceWorker : public QObject {
    Q_OBJECT
public:
    // `latest` holds the number of the newest search asked for; older ones still waiting are skipped.
    ServiceWorker(QString socketPath, const std::atomic<quint64> *latest, const std::atomic<quint64> *unwanted, std::shared_ptr<std::atomic_bool> cancelled = {});

public slots:
    // Opens the connection. Run when the thread starts: a socket belongs to the thread that uses it.
    void start();
    void connectEtp(const EtpConnection &settings);
    void disconnectEtp();
    void search(quint64 generation, const QString &query, quint8 flags, quint8 sort, qint32 utcOffset);
    // The list of search `generation` again, as what moved in it (ev::Client::update); it becomes the list of `next`.
    void update(quint64 generation, quint64 next);
    void selection(quint64 generation, const ev::Ranges &ranges);
    // Entries of the current list were opened.
    void ran(quint64 generation, const ev::Ranges &ranges);
    // Sends the file at `path` as a file list to search (or, with an empty path, goes back to the machine's index).
    void fileList(const QString &path);
    void page(quint64 generation, int page);
    // The hashes of one page of the current list, for one algorithm.
    // `property`: a Windows property's values instead (algo is then only passed back).
    void hashes(quint64 generation, int page, int algo, const QString &property);
    // The size of the files in these ranges of the current list, added up by the service.
    void totalSize(quint64 generation, quint64 token, const ev::Ranges &ranges);
    void poll();

public:
    // What its connection is called when a search of this list is cancelled.
    const quint64 name;
    // And while a request for hashes is out: a cancel for that must not stop what comes after it, if it comes late.
    quint64 hashesName() const { return name - 1; }
    // A request for hashes is out, which may take many seconds.
    std::atomic_bool hashing = false;
    // Searches, updates and pages asked for and not begun. Hashes and values of columns, which may take many seconds, give
    // way to them, also those that are only taken up now (they were asked for before, or during a slow search).
    std::atomic_int waiting = 0;
    // From another thread, after a cancel: an answer is not waited for as long as before (ev::Client::hurry).
    void hurry() {
        if (ev::Client *client = m_waiting) client->hurry();
    }
    // This list's own matching rules (see ev::Client::setMatchOverride); -1 follows the global ones.
    // Kept here and handed to the connection before each search: the connection is made on the worker's own thread.
    void setMatchOverride(int options) { m_matchOverride = options; }
    // The same for the order beyond the key (ev::Client::setSortOverride).
    void setSortOverride(quint64 packed) { m_sortOverride = packed; }
    void setSortProperty(const QString &name) {
        const QMutexLocker lock(&m_sortPropertyLock);
        m_sortProperty = name;
    }
    // One page of the current list, fetched now. Called from the model with a blocking queued call, so that a row about
    // to be painted can be there. False if the list is not the one asked for.
    bool fetchPageNow(quint64 generation, int page, QVector<ev::Row> *rows);
    // The same for `count` rows from `first` on.
    bool fetchRowsNow(quint64 generation, quint32 first, quint32 count, QVector<ev::Row> *rows);

signals:
    void remoteDone(bool ok, const QString &error, const QString &host);
    void searched(quint64 generation, bool ok, const QString &error, quint64 total, quint64 version,
                  const ev::Ranges &selection, const QVector<ev::Row> &rows, qint64 milliseconds);
    // Whether the service took a selection: not after a rescan, when its list has other numbers.
    void selectionTaken(bool ok);
    void listReplaced(quint64 generation);  // the service has no more of this list, only another one
    // A search found nothing, perhaps because of a part of it (Request::Hint in the engine).
    void hinted(quint64 generation, int kind, const QString &name, const QString &instead);
    void updated(quint64 generation, bool ok, const QString &error, const ev::Update &update, qint64 milliseconds);
    void pageReady(quint64 generation, int page, bool ok, const QVector<ev::Row> &rows);
    // `further`: not all of them yet, but the same request again goes on.
    void hashesReady(quint64 generation, int page, int algo, bool ok, const QVector<QByteArray> &list, bool further);
    void totalSizeReady(quint64 generation, quint64 token, bool ok, quint64 bytes);
    // `name` is the list's path, empty after leaving the list.
    void fileListDone(bool ok, const QString &error, const QString &name);
    // How many of how many drives are in the index while the service reads them for the first time; 0 of 0 otherwise.
    void drivesRead(quint64 done, quint64 total);
    void polled(bool ok, const QString &error, quint64 entries, quint64 version);
    // How far a slow search is (see ev::Client::onProgress).
    void progress(quint64 done, quint64 total, int phase);

public:
    static constexpr int PageSize = 256;

private:
    std::shared_ptr<std::atomic_bool> m_cancelled;
    QString m_socketPath;
    const std::atomic<quint64> *m_latest;
    const std::atomic<quint64> *m_unwanted;  // searches up to this one are to end, wherever they are
    std::unique_ptr<ev::Client> m_client;
    std::atomic<ev::Client *> m_waiting = nullptr;  // the same, for `hurry`
    QPair<quint64, quint64> m_drives;
    std::atomic<int> m_matchOverride{-1};
    std::atomic<quint64> m_sortOverride{ev::Client::NoSortOverride};
    QMutex m_sortPropertyLock;
    QString m_sortProperty;
    void tellSortOrder() {
        const QMutexLocker lock(&m_sortPropertyLock);
        m_client->setSortOverride(m_sortOverride.load());
        m_client->setSortPropertyOverride(m_sortProperty);
    }
    // The search the service's result list belongs to.
    quint64 m_generation = 0;
    QString m_query;
    quint8 m_flags = 0, m_sort = 0;
    qint32 m_utcOffset = 0;
    // The service keeps the list and what is selected in it for one connection. On another one (the service was started
    // again) the same search may give another list, and rows by number would be other files.
    quint64 m_connection = 0, m_version = 0;
    bool m_selectionLost = false;
    bool ofThisList(quint64 version);
    bool listAgain();
    // The file list the service was sent, and the connection it was sent on.
    QString m_fileList;
    quint64 m_fileListConnection = 0;
    bool sendFileList(const QString &path, QString *error);
};
