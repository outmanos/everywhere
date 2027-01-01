#include "serviceworker.h"
#include "searchlists.h"

#include <QElapsedTimer>
#include <QtEndian>
#include <QFile>
#include <QRandomGenerator>
#include <QScopeGuard>

ServiceWorker::ServiceWorker(QString socketPath, const std::atomic<quint64> *latest, const std::atomic<quint64> *unwanted, std::shared_ptr<std::atomic_bool> cancelled)
    : name(QRandomGenerator::global()->generate64() | 3), m_cancelled(std::move(cancelled)), m_socketPath(std::move(socketPath)), m_latest(latest), m_unwanted(unwanted) {}

void ServiceWorker::start() {
    m_client = std::make_unique<ev::Client>(m_socketPath);
    m_client->setName(name);
    m_client->setPatient(true);
    m_waiting = m_client.get();
    // The window paints for each, so they are passed on 20 times a second at most, however many come.
    m_client->onProgress([this, last = QElapsedTimer(), before = -1](quint64 done, quint64 total, quint8 phase) mutable {
        if (phase == 2) {  // drives the first start still reads; with the answer that follows
            m_drives = {done, total};
            return;
        }
        if (last.isValid() && !last.hasExpired(50) && phase == before) return;
        last.start();
        before = phase;
        emit progress(done, total, phase);
    });
}

void ServiceWorker::connectEtp(const EtpConnection &settings) {
    QString error;
    const bool ok = m_client->connectEtp(settings, m_cancelled, &error);
    if (ok) m_generation = 0;
    emit remoteDone(ok, error, settings.host);
}
void ServiceWorker::disconnectEtp() {
    m_client->disconnectEtp(); m_generation = 0; m_fileList.clear();
    QString error; const bool ok = m_client->fileList(3, {}, &error);
    emit remoteDone(ok, error, QString());
}

void ServiceWorker::search(quint64 generation, const QString &query, quint8 flags, quint8 sort, qint32 utcOffset) {
    --waiting;
    // Typing makes searches faster than they run: only the newest is worth doing.
    if (generation != m_latest->load()) {
        emit searched(generation, false, QString(), 0, 0, {}, {}, 0);
        return;
    }
    if (generation <= m_unwanted->load()) {
        emit searched(generation, false, QString::fromLatin1(ev::CancelledError), 0, 0, {}, {}, 0);
        return;
    }
    m_client->stopWhen([this, generation] { return generation <= m_unwanted->load(); });
    const auto wanted = qScopeGuard([this] { m_client->stopWhen({}); });
    QElapsedTimer timer;
    timer.start();
    ev::Results first;
    QString error;
    QString expanded;
    m_client->setMatchOverride(m_matchOverride.load());
    tellSortOrder();
    bool ok = SearchLists::expand(query, &expanded, &error) && m_client->search(expanded, flags | ev::Fresh, sort, utcOffset, 0, PageSize, &first, &error);
    // A service that was started again was asked about the computer's files, since it does not have the file list.
    if (ok && !m_fileList.isEmpty() && !m_client->isRemote() && m_fileListConnection != m_client->connections()) {
        const QString list = m_fileList;
        first = {};
        ok = sendFileList(list, &error) && m_client->search(expanded, flags | ev::Fresh, sort, utcOffset, 0, PageSize, &first, &error);
        if (!ok) m_fileList = list;  // still the one to search, once that works
    }
    if (ok) {
        // The window has the rows that were selected until it hears of the new ones, and can look for them itself.
        if ((flags & ev::KeepSelection) && (m_selectionLost || m_connection != m_client->connections())) emit selectionTaken(false);
        m_connection = m_client->connections();
        m_version = first.version;
        m_selectionLost = false;
        m_generation = generation;
        m_query = expanded;
        m_flags = flags;
        m_sort = sort;
        m_utcOffset = utcOffset;
    }
    m_client->stopWhen({});
    emit searched(generation, ok, error, first.total, first.version, first.selection, first.rows, timer.elapsed());
    QVector<QByteArray> hint;
    if (ok && first.total == 0 && !(flags & ev::Regex) && m_client->hint(expanded, &hint, &error) && hint.size() == 3 && hint[0].size() == 1)
        emit hinted(generation, hint[0].at(0), QString::fromUtf8(hint[1]), QString::fromUtf8(hint[2]));
}

void ServiceWorker::update(quint64 generation, quint64 next) {
    --waiting;
    ev::Update changes;
    QString error;
    if (generation != m_generation || next != m_latest->load()) {
        emit updated(next, false, QString(), changes, 0);
        return;
    }
    QElapsedTimer timer;
    timer.start();
    m_client->stopWhen([this, next] { return next <= m_unwanted->load(); });
    const bool ok = m_client->update(&changes, &error);
    m_client->stopWhen({});
    // Whatever the answer, the service's list is the one of now: a failed update is followed by a search.
    m_generation = ok ? next : 0;
    if (ok) m_version = changes.version;
    emit updated(next, ok, error, changes, timer.elapsed());
}

void ServiceWorker::selection(quint64 generation, const ev::Ranges &ranges) {
    // The selection belongs to the list it was made on; a newer search has its own.
    if (generation != m_generation) {
        m_selectionLost = true;  // what the service has is older
        return;
    }
    QString error;
    const bool ok = m_client->setSelection(ranges, &error);
    if (ok) m_selectionLost = false;
    emit selectionTaken(ok);
}

void ServiceWorker::ran(quint64 generation, const ev::Ranges &ranges) {
    if (generation != m_generation) return;
    QString error;
    m_client->ran(ranges, &error);
}

bool ServiceWorker::sendFileList(const QString &path, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("cannot read %1: %2").arg(path, file.errorString());
        return false;
    }
    // The service takes a frame at a time and keeps at most 256 MiB.
    constexpr qint64 Piece = 60 * 1024, Most = 256ll << 20;
    if (file.size() > Most) {
        *error = QStringLiteral("the file list is larger than 256 MB");
        return false;
    }
    bool ok = m_client->fileList(0, ev::encodePath(path), error);
    while (ok && !file.atEnd()) ok = m_client->fileList(1, file.read(Piece), error);
    if (ok) ok = m_client->fileList(2, {}, error);
    if (ok) {
        m_fileList = path;
        m_fileListConnection = m_client->connections();
    } else {
        QString ignored;
        m_client->fileList(3, {}, &ignored);  // do not leave a half-sent list behind
        m_fileList.clear();
    }
    return ok;
}

void ServiceWorker::fileList(const QString &path) {
    if (m_client->isRemote()) { m_client->disconnectEtp(); emit remoteDone(true, QString(), QString()); }
    QString error;
    if (path.isEmpty()) {
        const bool ok = m_client->fileList(3, {}, &error);
        m_fileList.clear();
        m_generation = 0;
        emit fileListDone(ok, error, QString());
        return;
    }
    const bool ok = sendFileList(path, &error);
    m_generation = 0;
    emit fileListDone(ok, ok ? QString() : error, path);
}

// Whether a page is of the list the window has: on a new connection it is when the index is still the same.
bool ServiceWorker::ofThisList(quint64 version) {
    if (m_connection == m_client->connections()) {
        if (version == m_version) return true;
        // The index was read again, and the service made the search anew for this page. Its rows are at other places, and
        // the next update would find nothing changed.
        emit listReplaced(m_generation);
        m_generation = 0;
        return false;
    }
    m_selectionLost = true;
    if (version == m_version && m_fileList.isEmpty()) {
        m_connection = m_client->connections();
        return true;
    }
    m_generation = 0;
    return false;
}

// What a service that was started again refuses, since it has no list on the new connection: whether it has the same list
// now, so that it can be asked again.
bool ServiceWorker::listAgain() {
    if (m_connection == m_client->connections()) return false;
    ev::Results r;
    QString error;
    m_client->setMatchOverride(m_matchOverride.load());
    tellSortOrder();
    return m_client->search(m_query, m_flags, m_sort, m_utcOffset, 0, 1, &r, &error) && ofThisList(r.version);
}

void ServiceWorker::page(quint64 generation, int page) {
    --waiting;
    // A page of an older search would come from the wrong list.
    if (generation != m_generation) {
        emit pageReady(generation, page, false, {});
        return;
    }
    ev::Results r;
    QString error;
    m_client->setMatchOverride(m_matchOverride.load());
    tellSortOrder();
    const bool ok = m_client->search(m_query, m_flags, m_sort, m_utcOffset, static_cast<quint32>(page) * PageSize,
                                     PageSize, &r, &error) && ofThisList(r.version);
    emit pageReady(generation, page, ok, r.rows);
}

bool ServiceWorker::fetchPageNow(quint64 generation, int page, QVector<ev::Row> *rows) {
    return fetchRowsNow(generation, static_cast<quint32>(page) * PageSize, PageSize, rows);
}

bool ServiceWorker::fetchRowsNow(quint64 generation, quint32 first, quint32 count, QVector<ev::Row> *rows) {
    if (generation != m_generation) return false;
    ev::Results r;
    QString error;
    m_client->setMatchOverride(m_matchOverride.load());
    tellSortOrder();
    if (!m_client->search(m_query, m_flags, m_sort, m_utcOffset, first, count, &r, &error) || !ofThisList(r.version)) return false;
    *rows = r.rows;
    return true;
}

void ServiceWorker::hashes(quint64 generation, int page, int algo, const QString &property) {
    if (generation != m_generation) {
        emit hashesReady(generation, page, algo, false, {}, false);
        return;
    }
    if (waiting > 0) {
        emit hashesReady(generation, page, algo, false, {}, true);
        return;
    }
    QVector<QByteArray> list;
    QString error;
    m_client->rename(hashesName());
    hashing = true;
    m_client->stopWhen([this] { return waiting > 0; });
    const auto ask = [&] {
        return property.isEmpty()
            ? m_client->hashes(static_cast<quint8>(algo), static_cast<quint32>(page) * PageSize, PageSize, &list, &error)
            : m_client->propertyValues(property, static_cast<quint32>(page) * PageSize, PageSize, &list, &error);
    };
    const bool ok = ask() || (listAgain() && ask());
    m_client->stopWhen({});
    hashing = false;
    m_client->rename(name);
    emit hashesReady(generation, page, algo, ok, list, error == QLatin1String(ev::NotAllReadError) || error == QLatin1String(ev::CancelledError));
}

void ServiceWorker::totalSize(quint64 generation, quint64 token, const ev::Ranges &ranges) {
    quint64 bytes = 0;
    bool ok = generation == m_generation;
    for (const auto &range : ranges) {
        if (!ok) break;
        QVector<QByteArray> list;
        QString error;
        const auto ask = [&] { return m_client->hashes(9, range.first, range.second - range.first + 1, &list, &error); };
        ok = (ask() || (listAgain() && ask())) && list.size() == 1 && list[0].size() == 8;
        if (ok) bytes += qFromLittleEndian<quint64>(list[0].constData());
    }
    emit totalSizeReady(generation, token, ok, bytes);
}

void ServiceWorker::poll() {
    quint64 entries = 0, version = 0;
    QString error;
    m_drives = {};
    const bool ok = m_client->status(&entries, &version, &error);
    emit drivesRead(m_drives.first, m_drives.second);
    emit polled(ok, error, entries, version);
}
