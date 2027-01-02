#include "i18n.h"
#include "resultmodel.h"
#include "windowsclipboard.h"
#include "fileicons.h"
#include "files.h"
#include "slowreads.h"
#include "windowsproperties.h"
#include <QDropEvent>
#include <QMimeData>
#include <QWidget>
#include <QUrl>

#include <QApplication>
#include <QGuiApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileIconProvider>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <QPainterPath>
#endif
#include <QPainter>
#include <QPalette>
#include <QPointer>
#include <QLocale>
#include <QMimeDatabase>
#include <QStyle>
#include <QtEndian>
#include <QSemaphore>
#include <QTimer>

#include "appsettings.h"
#include "behavior.h"
#include "serviceworker.h"
#include "thumbnails.h"

#ifdef Q_OS_WIN
namespace {
QIcon folderFallback() {
    QIcon icon;
    for (const int size : {16, 32, 48}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(QPen(QColor(141, 103, 32), 1));
        painter.setBrush(QColor(250, 202, 100));
        QPainterPath folder;
        folder.moveTo(1.5, 13.5);
        folder.lineTo(1.5, 3.5);
        folder.lineTo(7, 3.5);
        folder.lineTo(8.5, 5.5);
        folder.lineTo(14.5, 5.5);
        folder.lineTo(14.5, 13.5);
        folder.closeSubpath();
        painter.drawPath(folder);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}
}
#endif

ResultModel::ResultModel(const QString &socketPath, QObject *parent) : QAbstractTableModel(parent) {
    m_clock.start();
    m_folderIcon = QIcon::fromTheme(QStringLiteral("folder"), QApplication::style()->standardIcon(QStyle::SP_DirIcon));
    m_fileIcon = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
#ifdef Q_OS_WIN
    m_fileIcons = FileIcons::shared();
    if (m_fileIcons->folder.isNull()) {
        const QFileIconProvider nativeIcons;
        if (const QIcon folder = nativeIcons.icon(QFileIconProvider::Folder); !folder.isNull()) m_folderIcon = folder;
        if (const QIcon file = nativeIcons.icon(QFileIconProvider::File); !file.isNull()) m_fileIcon = file;
        if (m_folderIcon.isNull() || m_folderIcon.pixmap(16).toImage() == m_fileIcon.pixmap(16).toImage())
            m_folderIcon = folderFallback();
        m_fileIcons->folder = m_folderIcon;
        m_fileIcons->file = m_fileIcon;
    }
    m_folderIcon = m_fileIcons->folder;
    m_fileIcon = m_fileIcons->file;
    connect(m_fileIcons.get(), &FileIcons::ready, this, [this] {
        if (rowCount() > 0) emit dataChanged(index(0, Name), index(rowCount() - 1, Name), {Qt::DecorationRole});
    });
    m_folderIcon = FileIcons::kept(m_fileIcons, QStringLiteral(":folder"), m_folderIcon);
    m_fileIcon = FileIcons::kept(m_fileIcons, QStringLiteral(":file"), m_fileIcon);
#endif
    m_thumbs = new Thumbnails(this);
    connect(m_thumbs, &Thumbnails::ready, this, [this] {
        if (m_thumbSize > 0 && rowCount() > 0) emit dataChanged(index(0, Name), index(rowCount() - 1, Name), {Qt::DecorationRole});
    });

    qRegisterMetaType<QVector<ev::Row>>("QVector<ev::Row>");
    qRegisterMetaType<ev::Ranges>("ev::Ranges");
    qRegisterMetaType<ev::Update>("ev::Update");
    m_socketPath = socketPath;
    qRegisterMetaType<EtpConnection>("EtpConnection");
    m_worker = new ServiceWorker(socketPath, &m_requested, &m_unwanted, m_remoteCancelled);
    connect(this, &ResultModel::requestRemote, m_worker, &ServiceWorker::connectEtp);
    connect(this, &ResultModel::requestLocal, m_worker, &ServiceWorker::disconnectEtp);
    connect(m_worker, &ServiceWorker::remoteDone, this, [this](bool ok, const QString &error, const QString &host) {
        if (host.isEmpty()) m_remoteSettings = {};
        else if (ok) m_remoteSettings = m_remoteWanted;
        m_remoteWanted = {};
        emit remoteChanged(ok, error, host);
    });
    connect(m_worker, &ServiceWorker::progress, this, &ResultModel::searchProgress);
    connect(m_worker, &ServiceWorker::drivesRead, this, &ResultModel::drivesRead);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::started, m_worker, &ServiceWorker::start);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &ResultModel::requestSearch, m_worker, &ServiceWorker::search);
    connect(this, &ResultModel::requestPage, m_worker, &ServiceWorker::page);
    connect(this, &ResultModel::requestSelection, m_worker, &ServiceWorker::selection);
    connect(m_worker, &ServiceWorker::selectionTaken, this, &ResultModel::selectionTaken);
    connect(m_worker, &ServiceWorker::listReplaced, this, [this](quint64 generation) {
        if (generation == m_generation && !m_searching && !m_updating) emit listReplaced();
    });
    connect(this, &ResultModel::requestRan, m_worker, &ServiceWorker::ran);
    connect(this, &ResultModel::requestFileList, m_worker, &ServiceWorker::fileList);
    connect(m_worker, &ServiceWorker::fileListDone, this, &ResultModel::fileListChanged);
    connect(this, &ResultModel::requestPoll, m_worker, &ServiceWorker::poll);
    connect(this, &ResultModel::requestHashes, m_worker, &ServiceWorker::hashes);
    connect(m_worker, &ServiceWorker::hashesReady, this, &ResultModel::onHashes);
    connect(this, &ResultModel::requestTotalSize, m_worker, &ServiceWorker::totalSize);
    connect(m_worker, &ServiceWorker::totalSizeReady, this, &ResultModel::onTotalSize);
    connect(m_worker, &ServiceWorker::hinted, this, [this](quint64 generation, int kind, const QString &name, const QString &instead) {
        if (generation == m_generation) emit hintReady(kind, name, instead);
    });
    connect(m_worker, &ServiceWorker::searched, this, &ResultModel::onSearched);
    connect(this, &ResultModel::requestUpdate, m_worker, &ServiceWorker::update);
    connect(m_worker, &ServiceWorker::updated, this, &ResultModel::onUpdated);
    connect(m_worker, &ServiceWorker::pageReady, this, &ResultModel::onPage);
    connect(m_worker, &ServiceWorker::polled, this, [this](bool ok, const QString &error, quint64 entries, quint64 version) {
        if (ok) emit statusEntries(entries);
        emit statusPolled(ok, error, version);
    });
    m_thread.start();
}

ResultModel::~ResultModel() {
    // The thread is waited for, and with it a search nobody will see the end of.
    if (m_searching || m_updating) cancelSearch();
    makeWay();
    m_thread.requestInterruption();
    m_thread.quit();
    m_thread.wait();
}

void ResultModel::search(const QString &query, quint8 flags, quint8 sort, bool inPlace) {
    // One for another text or in another order would be waited for to its end, which can take the time a search may read files.
    // The worker tells the service, so that the window waits for nothing here.
    const bool text = query != m_asked.query, order = sort != m_asked.sort || ((flags ^ m_asked.flags) & ev::Descending);
    if ((m_searching || m_updating) && (text || order) && !isRemote()) {
        m_unwanted = m_requested.load();
        // Putting names in order is not stopped halfway: its answer is given the time it takes.
        if (text) m_worker->hurry();
    }
    const quint64 generation = ++m_requested;
    m_inPlaceGeneration = inPlace ? generation : 0;
    m_cancelAsked = false;
    m_again = 0;
    m_asked = {query, flags, sort};
    if (!m_searching) m_searchTimer.start();
    m_searching = true;
    noteLoading();
    makeWay();
    ++m_worker->waiting;
    emit requestSearch(generation, query, quint8(flags | (m_wantProps ? ev::WantProps : 0)), sort,
                       QDateTime::currentDateTime().offsetFromUtc());
}

bool ResultModel::update() {
    if (isRemote() || !m_fileListName.isEmpty() || m_searching || m_updating || m_generation == 0) return false;
    const quint64 next = ++m_requested;
    m_inPlaceGeneration = 0;
    // Quiet: not a search (no "Querying...", no asking to cancel it, not loading), but pages are not fetched while it
    // is out, since they would come from the list after it.
    m_updating = true;
    makeWay();
    ++m_worker->waiting;
    emit requestUpdate(m_generation, next);
    return true;
}

void ResultModel::onUpdated(quint64 generation, bool ok, const QString &, const ev::Update &update, qint64 milliseconds) {
    m_updating = false;
    // A search asked for since then has its own answer coming.
    if (generation != m_requested.load()) return;
    // The service's list is the new one now, whether or not this one can follow it.
    m_generation = generation;
    ok = ok && applyUpdate(update);
    if (ok) {
        m_version = update.version;
        m_lastMs = milliseconds;
        m_lastInPlace = true;
    }
    noteLoading();
    emit updateFinished(ok, milliseconds);
    // What was held back while the update was out goes now.
    pump();
    pumpHashes();
}

namespace {
// Positions of the old list, taken in ascending order, to their places in the new list after an update (-1: taken out).
struct UpdateMap {
    const ev::Ranges &removed, &inserted;
    qsizetype r = 0, i = 0;
    qint64 gone = 0, shift = 0;
    qint64 operator()(qint64 q) {
        while (r < removed.size() && removed[r].second < q) gone += qint64(removed[r].second) - removed[r].first + 1, ++r;
        if (r < removed.size() && removed[r].first <= q) return -1;
        const qint64 t = q - gone;
        while (i < inserted.size() && inserted[i].first <= t + shift) shift += qint64(inserted[i].second) - inserted[i].first + 1, ++i;
        return t + shift;
    }
};

qint64 countOf(const ev::Ranges &ranges) {
    qint64 n = 0;
    for (const auto &r : ranges) n += qint64(r.second) - r.first + 1;
    return n;
}

// The pages of the new list that have something at each place, and how many places are filled.
template <typename T>
struct NewPages {
    QHash<int, QVector<T>> pages;
    QHash<int, QVector<bool>> set;
    QHash<int, int> filled;
    int pageSize;
    quint64 total;
    int length(int page) const { return quint64(page) * pageSize >= total ? 0 : int(qMin<quint64>(pageSize, total - quint64(page) * pageSize)); }
    void put(qint64 at, const T &value, bool replace) {
        // A place past the new list's end means the update does not fit this list; it is refused afterwards.
        if (at < 0 || quint64(at) >= total) return;
        const int page = int(at / pageSize), within = int(at % pageSize);
        auto it = pages.find(page);
        if (it == pages.end()) {
            it = pages.insert(page, QVector<T>(length(page)));
            set.insert(page, QVector<bool>(length(page)));
        }
        QVector<bool> &marks = set[page];
        if (marks[within] && !replace) return;
        (*it)[within] = value;
        if (!marks[within]) {
            marks[within] = true;
            ++filled[page];
        }
    }
    void clear(qint64 at) {
        const int page = int(at / pageSize), within = int(at % pageSize);
        auto it = set.find(page);
        if (it == set.end() || within >= it->size() || !(*it)[within]) return;
        (*it)[within] = false;
        pages[page][within] = T();
        --filled[page];
    }
    bool complete(int page) const { return filled.value(page) == length(page); }
};
}  // namespace

bool ResultModel::applyUpdate(const ev::Update &u) {
    const qint64 removed = countOf(u.removed), inserted = countOf(u.inserted), updated = countOf(u.updated);
    if (u.total > quint64(INT_MAX) || !ev::wellFormed(u.removed, m_total) || !ev::wellFormed(u.inserted, u.total) ||
        !ev::wellFormed(u.updated, u.total) || qint64(m_total) - removed + inserted != qint64(u.total) ||
        u.rows.size() != inserted + updated)
        return false;
    if (removed == 0 && inserted == 0 && updated == 0) return true;
    QVector<quint32> sent;  // the positions of the rows the service sent, in ascending order
    for (const ev::Ranges *ranges : {&u.inserted, &u.updated})
        for (const auto &r : *ranges)
            for (quint64 p = r.first; p <= r.second; ++p) sent.append(quint32(p));
    std::sort(sent.begin(), sent.end());
    emit rowsMoving(u, sent);

    // The rows that were here, at their new places, and the rows the service sent.
    NewPages<ev::Row> rows{{}, {}, {}, PageSize, u.total};
    QList<int> pages = m_pages.keys();
    std::sort(pages.begin(), pages.end());
    UpdateMap map{u.removed, u.inserted};
    for (int page : pages) {
        if (m_dirty.contains(page)) continue;
        const QVector<ev::Row> &old = m_pages[page];
        for (qsizetype k = 0; k < old.size(); ++k) {
            const qint64 at = map(qint64(page) * PageSize + k);
            if (at >= 0) rows.put(at, old[k], false);
        }
    }
    for (qsizetype k = 0; k < sent.size(); ++k) rows.put(sent[k], u.rows[k], true);

    // The same for the hash and number columns, the values shown before a refresh after the fresh ones; the rows sent
    // have theirs fetched again.
    QHash<int, QVector<QByteArray>> freshHashes, staleHashes;
    for (int kind = 0; kind < HashKindCount; ++kind) {
        // Those shown only until others come may be of other rows (a search in place leaves them where they were), so a page
        // with one of them is asked for again.
        NewPages<QByteArray> values{{}, {}, {}, PageSize, u.total}, known{{}, {}, {}, PageSize, u.total};
        for (const auto *from : {&m_hashes, &m_staleHashes}) {
            QList<int> pagesOfKind;
            for (auto it = from->cbegin(); it != from->cend(); ++it)
                if (it.key() % HashKindCount == kind) pagesOfKind.append(it.key() / HashKindCount);
            std::sort(pagesOfKind.begin(), pagesOfKind.end());
            UpdateMap hashMap{u.removed, u.inserted};
            for (int page : pagesOfKind) {
                const QVector<QByteArray> &old = (*from)[page * HashKindCount + kind];
                for (qsizetype k = 0; k < old.size(); ++k) {
                    const qint64 at = hashMap(qint64(page) * PageSize + k);
                    if (at < 0) continue;
                    values.put(at, old[k], false);
                    if (from == &m_hashes) known.put(at, old[k], false);
                }
            }
        }
        for (quint32 p : sent) {
            values.clear(p);
            known.clear(p);
        }
        for (auto it = values.pages.cbegin(); it != values.pages.cend(); ++it)
            (known.complete(it.key()) ? freshHashes : staleHashes).insert(it.key() * HashKindCount + kind, it.value());
    }

    m_pages.clear();
    m_order.clear();
    m_dirty.clear();
    for (auto it = rows.pages.cbegin(); it != rows.pages.cend(); ++it) {
        m_pages.insert(it.key(), it.value());
        m_order.append(it.key());
        // A page with gaps is shown as it is and fetched again.
        if (!rows.complete(it.key())) m_dirty.insert(it.key());
    }
    m_pending.clear();
    m_wanted.clear();
    m_inflight = -1;
    m_retries.clear();
    m_hashes = freshHashes;
    m_staleHashes = staleHashes;
    m_hashWanted.clear();
    m_hashInflight = -1;

    // Then the view hears of it: the rows that went, from the end, then the rows that came, from the start.
    for (qsizetype k = u.removed.size() - 1; k >= 0; --k) {
        beginRemoveRows(QModelIndex(), int(u.removed[k].first), int(u.removed[k].second));
        m_total -= quint64(u.removed[k].second) - u.removed[k].first + 1;
        endRemoveRows();
    }
    for (const auto &r : u.inserted) {
        beginInsertRows(QModelIndex(), int(r.first), int(r.second));
        m_total += quint64(r.second) - r.first + 1;
        endInsertRows();
    }
    for (const auto &r : u.updated) emit dataChanged(index(int(r.first), 0), index(int(r.second), ColumnCount - 1));
    return true;
}

void ResultModel::setMatchOverride(int options) { m_worker->setMatchOverride(options); }
void ResultModel::setSortOverride(quint64 packed) { m_worker->setSortOverride(packed); }
void ResultModel::setSortProperty(const QString &name) { m_worker->setSortProperty(name); }

void ResultModel::clearList() {
    if (m_total == 0) return;
    beginResetModel();
    m_generation = 0;  // pages still on their way are of no list
    m_total = 0;
    for (auto *pages : {&m_hashes, &m_staleHashes}) pages->clear();
    m_pages.clear();
    m_order.clear();
    m_dirty.clear();
    m_pending.clear();
    m_wanted.clear();
    m_hashWanted.clear();
    m_refusedHashes.clear();
    m_retries.clear();
    m_inflight = m_hashInflight = -1;
    endResetModel();
}

bool ResultModel::seedSnapshot(const ResultModel &source) {
    if (&source == this || source.isRemote() || isRemote() ||
        source.m_fileListName != m_fileListName) return false;
    ++m_requested;  // Old worker replies cannot overwrite the displayed snapshot.
    beginResetModel();
    m_generation = m_requested.load();
    m_total = source.m_total;
    m_version = source.m_version;
    m_lastMs = source.m_lastMs;
    m_pages = source.m_pages;
    m_order = source.m_order;
    m_hashes = source.m_hashes;
    m_staleHashes.clear();
    m_dirty.clear();
    for (auto it = m_pages.cbegin(); it != m_pages.cend(); ++it) m_dirty.insert(it.key());
    m_pending.clear(); m_wanted.clear(); m_retries.clear(); m_hashWanted.clear();
    m_inflight = m_hashInflight = -1;
    m_refusedHashes.clear();
    m_searching = true;  // Do not synchronously fetch from the previous worker session during handoff.
    m_searchTimer.start();
    m_inPlaceGeneration = 0;
    endResetModel();
    return true;
}

void ResultModel::cancelSearch() {
    ++m_cancelRequests;
    m_cancelAsked = true;
    if (isRemote()) { m_remoteCancelled->store(true); return; }
    m_unwanted = m_requested.load();
    QString error;
    ev::Client::cancelSearches(m_socketPath, &error, m_worker->name);
    m_worker->hurry();
}

void ResultModel::pollStatus() { emit requestPoll(); }

void ResultModel::setSelection(const ev::Ranges &ranges) { emit requestSelection(m_generation, ranges); }

void ResultModel::useFileList(const QString &path) { emit requestFileList(path); }

void ResultModel::recordRuns(const ev::Ranges &ranges) {
    emit requestRan(m_generation, ranges);
    refreshRuns();
}

void ResultModel::refreshRuns() {
    // What was fetched of the run columns is out of date now; they are fetched again as they come on screen.
    for (auto it = m_hashes.begin(); it != m_hashes.end();) {
        const int kind = it.key() % HashKindCount;
        it = (kind == RunCount - Md5 || kind == DateRun - Md5) ? m_hashes.erase(it) : std::next(it);
    }
    if (rowCount() > 0) {
        emit dataChanged(index(0, RunCount), index(rowCount() - 1, DateRun));
    }
}

void ResultModel::onSearched(quint64 generation, bool ok, const QString &error, quint64 total, quint64 version,
                             const ev::Ranges &selection, const QVector<ev::Row> &rows, qint64 milliseconds) {
    // An answer to a search that was overtaken says nothing: stay quiet and wait for the newer one.
    if (generation != m_requested.load()) return;
    // A cancel without a name stops every search of the user: nobody meant this one. (Not without end.)
    if (!ok && error == QLatin1String(ev::CancelledError) && !m_cancelAsked && !isRemote() && m_again < 20) {
        ++m_again;
        const quint64 next = ++m_requested;
        if (m_inPlaceGeneration == generation) m_inPlaceGeneration = next;
        ++m_worker->waiting;
        emit requestSearch(next, m_asked.query, quint8(m_asked.flags | (m_wantProps ? ev::WantProps : 0)), m_asked.sort,
                           QDateTime::currentDateTime().offsetFromUtc());
        return;
    }
    m_searching = false;
    if (!ok) {
        noteLoading();
        emit searchFinished(false, error, milliseconds);
        return;
    }
    // A refresh that finds as many results is put in place: the rows on screen stay until the new ones come.
    // Rows that come or go shift the ones after them for a moment, until the new pages arrive; that is better than an
    // empty list, and actions ignore the rows of pages that are kept from before (`loadedRow`).
    if (generation == m_inPlaceGeneration && m_total > 0 && total > 0) {
        m_generation = generation;
        m_version = version;
        if (total > m_total) {
            beginInsertRows(QModelIndex(), static_cast<int>(m_total), static_cast<int>(qMin<quint64>(total, INT_MAX) - 1));
            m_total = total;
            endInsertRows();
        } else if (total < m_total) {
            beginRemoveRows(QModelIndex(), static_cast<int>(total), static_cast<int>(qMin<quint64>(m_total, INT_MAX) - 1));
            m_total = total;
            endRemoveRows();
        }
        for (auto it = m_pages.cbegin(); it != m_pages.cend(); ++it)
            if (it.key() != 0) m_dirty.insert(it.key());
        m_dirty.remove(0);
        if (!m_pages.contains(0)) m_order.append(0);
        m_pages.insert(0, rows);
        m_pending.clear();
        m_wanted.clear();
        m_inflight = -1;
        for (auto it = m_hashes.cbegin(); it != m_hashes.cend(); ++it) m_staleHashes.insert(it.key(), it.value());
        m_hashes.clear();
        m_hashWanted.clear();
        m_hashInflight = -1;
        m_refusedHashes.clear();
        m_retries.clear();
        m_lastMs = milliseconds;
        m_lastInPlace = true;
        noteLoading();
        // The view asks again for what is on screen, and gets the old rows, and asks the service for new ones.
        emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
        // Also when nothing of it is left: the rows stayed selected by their place, where other files are now.
        emit selectionRestored(selection);
        emit searchFinished(true, QString(), milliseconds);
        return;
    }
    m_lastInPlace = false;
    beginResetModel();
    m_dirty.clear();
    m_generation = generation;
    m_total = total;
    m_version = version;
    m_pages.clear();
    m_order.clear();
    m_pending.clear();
    m_wanted.clear();
    m_inflight = -1;
    m_hashes.clear();
    m_staleHashes.clear();
    m_hashWanted.clear();
    m_hashInflight = -1;
    m_refusedHashes.clear();
    m_retries.clear();
    m_pages.insert(0, rows);
    m_order.append(0);
    endResetModel();
    m_lastMs = milliseconds;
    noteLoading();
    if (!selection.isEmpty()) emit selectionRestored(selection);
    emit searchFinished(true, QString(), milliseconds);
}

void ResultModel::onPage(quint64 generation, int page, bool ok, const QVector<ev::Row> &rows) {
    if (generation != m_generation) return;
    m_pending.remove(page);
    if (m_inflight == page) m_inflight = -1;
    if (ok) {
        if (!m_pages.contains(page)) {
            if (m_pages.size() >= MaxPages) m_pages.remove(m_order.takeFirst());
            m_order.append(page);
        }
        m_pages.insert(page, rows);
        m_dirty.remove(page);
    }
    pump();
    noteLoading();
    if (!ok) {
        // The service may have been busy: ask again a little later, for as long as the page is on screen.
        if (++m_retries[page] <= 5)
            QTimer::singleShot(500, this, [this, page] {
                const int first = page * PageSize;
                if (first < rowCount()) emit dataChanged(index(first, 0), index(qMin<int>(first + PageSize, rowCount()) - 1, ColumnCount - 1));
            });
        return;
    }
    const int first = page * PageSize;
    if (first < rowCount() && !rows.isEmpty())
        emit dataChanged(index(first, 0), index(qMin<int>(first + rows.size(), rowCount()) - 1, ColumnCount - 1));
}

void ResultModel::onTotalSize(quint64 generation, quint64 token, bool ok, quint64 bytes) {
    if (generation == m_generation) emit totalSizeReady(token, ok, bytes);
}

void ResultModel::pumpHashes() const {
    if (m_hashInflight >= 0 || m_hashWanted.isEmpty() || m_updating) return;
    // The newest ask is what is on screen now.
    m_hashInflight = m_hashWanted.takeLast();
    if (m_hashWanted.size() > 8) m_hashWanted.remove(0, m_hashWanted.size() - 8);
    const int kind = m_hashInflight % HashKindCount;
    const QString property = kind > ev::ParentFileIdValue ? WindowsProperties::nameOf(WindowsProperty0 + kind - ev::ParentFileIdValue - 1) : QString();
    emit const_cast<ResultModel *>(this)->requestHashes(m_generation, m_hashInflight / HashKindCount, kind, property);
}

void ResultModel::onHashes(quint64 generation, int page, int algo, bool ok, const QVector<QByteArray> &list, bool further) {
    if (generation != m_generation) return;
    const int key = page * HashKindCount + algo;
    if (m_hashInflight == key) m_hashInflight = -1;
    // The cells of a page that could not be read are empty. The service may have been busy: they are asked for again a little
    // later, then ever less often, for as long as they are on screen: a search of contents can keep it busy for minutes.
    // (The tries are counted beside those of the rows' pages, which are 0 and more.)
    // Whatever becomes of the list meanwhile: an update of it leaves the cells as they are (#370).
    if (ok) {
        m_hashes.insert(key, list);
        m_staleHashes.remove(key);
        m_refusedHashes.remove(key);
    } else {
        m_hashes.remove(key);
        // (Those that go on in a moment are still being read, "...".)
        if (!further && !m_staleHashes.contains(key)) m_staleHashes.insert(key, QVector<QByteArray>(PageSize));
        m_refusedHashes.insert(key);
        QTimer::singleShot(further ? 100 : 500 << qMin(m_retries[-1 - key]++, 4), this, [this, key, page] {
            if (!m_refusedHashes.remove(key)) return;
            const int first = page * PageSize;
            if (first < rowCount()) emit dataChanged(index(first, 0), index(qMin<int>(first + PageSize, rowCount()) - 1, ColumnCount - 1));
        });
    }
    pumpHashes();
    const int first = page * PageSize;
    if (first < rowCount()) {
        const int column = algo > ev::ParentFileIdValue ? WindowsProperty0 + algo - ev::ParentFileIdValue - 1 : algo == ev::ParentFileIdValue ? ParentFileId : Md5 + algo;
        emit dataChanged(index(first, column), index(qMin<int>(first + PageSize, rowCount()) - 1, column));
    }
}

namespace {
QString number(qulonglong n);  // as the system and the options write it
}

QVariant ResultModel::hashCell(int row, int column) const {
    const int key = (row / PageSize) * HashKindCount + hashKind(column);
    auto it = m_hashes.constFind(key);
    if (it == m_hashes.constEnd()) {
        if (key != m_hashInflight && !m_hashWanted.contains(key) && !m_refusedHashes.contains(key)) {
            m_hashWanted.append(key);
            pumpHashes();
        }
        it = m_staleHashes.constFind(key);
        if (it == m_staleHashes.constEnd()) return QStringLiteral("...");
    }
    const int within = row % PageSize;
    if (within >= it->size()) return {};
    const QByteArray &bytes = it->at(within);
    if (isWindowsPropertyColumn(column)) return propertyValue(bytes);
    if (column == SizeOnDisk || column == FileId || column == HardLinkCount || column == RunCount || column == DateRun || column == ParentFileId) {
        if (bytes.size() != 8) return {};
        const quint64 n = qFromLittleEndian<quint64>(bytes.constData());
        if (column == DateRun) return formatTime(static_cast<qint64>(n));
        return column == SizeOnDisk ? QVariant(formatSize(n)) : QVariant(column == FileId || column == ParentFileId ? QString::number(n) : number(n));
    }
    return QString::fromLatin1(bytes.toHex());
}

const ev::Row *ResultModel::loadedRow(int index) const {
    if (index < 0 || static_cast<quint64>(index) >= m_total) return nullptr;
    // A page kept from before a refresh is shown but not acted on: its rows may be where others now are.
    if (m_dirty.contains(index / PageSize)) return nullptr;
    const auto it = m_pages.constFind(index / PageSize);
    const int within = index % PageSize;
    return it != m_pages.constEnd() && within < it->size() ? &it->at(within) : nullptr;
}

void ResultModel::noteLoading() const {
    const bool now = isLoading();
    if (now == m_wasLoading) return;
    m_wasLoading = now;
    emit const_cast<ResultModel *>(this)->loadingChanged(now);
}

// Asks for a page that is not here, unless it is already on its way.
void ResultModel::wantPage(int page) const {
    if (page < 0 || static_cast<quint64>(page) * PageSize >= m_total || page == m_inflight) return;
    m_wanted.removeAll(page);
    m_wanted.append(page);
    m_pending.insert(page);
}

bool ResultModel::fetchNow(int page) const {
    // (A page already on its way is quick: the service answers one in a fraction of a millisecond.)
    if (m_searching || m_updating || m_hashInflight >= 0 || m_generation == 0 || m_clock.elapsed() < m_syncOffUntil) return false;
    // The worker may have other requests before this one, and each may wait many seconds for a service that is stuck:
    // the window waits a moment only. An answer that comes later finds nobody, so it is in memory of its own.
    struct Answer {
        QVector<ev::Row> rows;
        bool ok = false;
        QSemaphore here;
    };
    const auto answer = std::make_shared<Answer>();
    const quint64 generation = m_generation;
    QElapsedTimer took;
    took.start();
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, answer, generation, page] {
        answer->ok = worker->fetchPageNow(generation, page, &answer->rows);
        answer->here.release();
    }, Qt::QueuedConnection);
    const bool ok = answer->here.tryAcquire(1, 250) && answer->ok;
    // If it was very slow, go back to asking in the background for a couple of seconds: the window must not wait on a stuck service.
    if (!ok || took.elapsed() > 100) m_syncOffUntil = m_clock.elapsed() + 2000;
    if (!ok) return false;
    const QVector<ev::Row> &rows = answer->rows;
    // A page that was not here, or one kept from before a refresh (nothing holds a pointer into those: `loadedRow` hides
    // them). Dropping pages is left to the event loop (`trimPages`): code may hold pointers into the others.
    if (m_pages.contains(page) && !m_dirty.contains(page)) return false;
    if (!m_pages.contains(page)) m_order.append(page);
    m_pages.insert(page, rows);
    m_dirty.remove(page);
    m_pending.remove(page);
    if (!m_trimQueued) {
        m_trimQueued = true;
        QTimer::singleShot(0, const_cast<ResultModel *>(this), &ResultModel::trimPages);
    }
    return true;
}

void ResultModel::holdWorker(int ms) {
    QMetaObject::invokeMethod(m_worker, [ms] { QThread::msleep(ms); }, Qt::QueuedConnection);
}

void ResultModel::trimPages() {
    m_trimQueued = false;
    while (m_pages.size() > MaxPages && !m_order.isEmpty()) m_pages.remove(m_order.takeFirst());
}

bool ResultModel::rowsNow(const ev::Ranges &ranges, QList<ev::Row> *rows, const std::function<bool(qsizetype)> &next) const {
    constexpr quint32 most = 4096;  // fewer than the service sends at once
    struct Answer {
        QVector<ev::Row> rows;
        bool ok = false;
        QSemaphore here;
    };
    const quint64 generation = m_generation;
    for (const auto &range : ranges) {
        for (quint64 at = range.first; at <= range.second;) {
            if (const ev::Row *loaded = loadedRow(static_cast<int>(at)); loaded && !loaded->path.isEmpty()) {
                rows->append(*loaded);
                ++at;
                continue;
            }
            const quint32 count = static_cast<quint32>(qMin<quint64>(most, range.second - at + 1));
            const auto answer = std::make_shared<Answer>();
            QMetaObject::invokeMethod(m_worker, [worker = m_worker, answer, generation, at, count] {
                answer->ok = worker->fetchRowsNow(generation, static_cast<quint32>(at), count, &answer->rows);
                answer->here.release();
            }, Qt::QueuedConnection);
            QElapsedTimer waited;
            waited.start();
            while (!answer->here.tryAcquire(1, 50))
                if (waited.hasExpired(15000) || !next(rows->size()) || generation != m_generation) return false;
            // The list is another one when something ran meanwhile.
            if (!answer->ok || answer->rows.isEmpty() || answer->rows.size() > static_cast<qsizetype>(count) || !next(rows->size()) || generation != m_generation) return false;
            *rows += answer->rows;
            at += answer->rows.size();  // fewer than asked for when their paths are very long
        }
    }
    return true;
}

const ev::Row *ResultModel::row(int index) const {
    if (index < 0 || static_cast<quint64>(index) >= m_total) return nullptr;
    const int page = index / PageSize;
    auto it = m_pages.constFind(page);
    if ((it == m_pages.constEnd() || m_dirty.contains(page)) && fetchNow(page)) {
        it = m_pages.constFind(page);
        // The pages either side are asked for in the background, so that scrolling on finds them.
        for (int next : {page - 1, page + 1})
            if (!m_pages.contains(next) && !m_pending.contains(next)) wantPage(next);
        pump();
    }
    if (it == m_pages.constEnd() || m_dirty.contains(page)) {
        if (page != m_inflight && !(m_dirty.contains(page) && m_pending.contains(page))) {
            // The pages next to it go first in the line, so that scrolling on finds them there; this one is asked for
            // last and so is fetched first. A page kept from before a refresh is shown as it was while it is fetched again.
            for (int next : {page - 1, page + 1})
                if (!m_pages.contains(next) && !m_pending.contains(next)) wantPage(next);
            wantPage(page);
            pump();
            noteLoading();
        }
        if (it == m_pages.constEnd()) return nullptr;
    }
    const int within = index % PageSize;
    if (within >= it->size()) return nullptr;
    // A gap an update left in a page (an entry it had no row for) is not a row: it comes with the page asked for above.
    if (it->at(within).path.isEmpty()) return nullptr;
    return &it->at(within);
}

void ResultModel::makeWay() const {
    if (!m_worker->hashing || isRemote()) return;
    QString error;
    ev::Client::cancelSearches(m_socketPath, &error, m_worker->hashesName());
    m_worker->hurry();
}

void ResultModel::pump() const {
    // While an update is out, a page would come from the list after it: it is asked for once the update is in.
    if (m_inflight >= 0 || m_wanted.isEmpty() || m_updating) return;
    const int page = m_wanted.takeLast();
    // Pages far from the one needed last were scrolled past; they ask again if they come back into view.
    for (int i = m_wanted.size() - 1; i >= 0; --i) {
        if (qAbs(m_wanted[i] - page) > 2) {
            m_pending.remove(m_wanted[i]);
            m_wanted.removeAt(i);
        }
    }
    m_inflight = page;
    makeWay();
    ++m_worker->waiting;
    emit const_cast<ResultModel *>(this)->requestPage(m_generation, page);
}

bool ResultModel::searchAndWait(const QString &query, quint8 flags, quint8 sort, QString *error) {
    QEventLoop loop;
    bool done = false, success = false;
    const auto connection = connect(this, &ResultModel::searchFinished, &loop, [&](bool ok, const QString &e, qint64) {
        done = true;
        success = ok;
        *error = e;
        loop.quit();
    });
    search(query, flags, sort);
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!done) loop.exec();
    disconnect(connection);
    if (!done) *error = QStringLiteral("timed out");
    return done && success;
}

const ev::Row *ResultModel::waitForRow(int index, bool *ending) {
    // The row of the list as it is now: a page kept from before a refresh is shown while it is fetched again, but its
    // rows may be where others are now, so it is waited for too.
    if (const ev::Row *r = loadedRow(index)) return r;
    if (index < 0 || static_cast<quint64>(index) >= m_total) return nullptr;
    row(index);  // asks for the page
    QEventLoop loop;
    const auto connection = connect(this, &QAbstractItemModel::dataChanged, &loop, [&] {
        if (loadedRow(index)) loop.quit();
        else row(index);
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    // Once the program is ending no loop waits any more; a caller that goes through many rows stops then.
    if (!loadedRow(index) && loop.exec() != 0 && ending) *ending = true;
    disconnect(connection);
    return loadedRow(index);
}

int ResultModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(qMin<quint64>(m_total, INT_MAX));
}

int ResultModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : ColumnCount; }

namespace {
int g_sizeFormat = 0;
int g_dateFormat = 4;
QString g_systemDate;  // how the system writes dates, asked once: it is written for every row that is painted
bool g_thousands = true;
int g_sizeStandard = 0;
bool isTimeColumn(int column) {
    return column == ResultModel::Modified || column == ResultModel::Created || column == ResultModel::Accessed || column == ResultModel::Changed || column == ResultModel::RecentlyChanged ||
           column == ResultModel::DateRun || column == ResultModel::DateTaken;
}
int g_sizeAlign = 3, g_dateAlign = 1;
QString g_customDate;
bool g_sizesUp = true;
QString g_durationFormat;

QString number(qulonglong n) { return g_thousands ? QLocale().toString(n) : QString::number(n); }
}  // namespace

void ResultModel::setAlignment(int size, int date) {
    g_sizeAlign = size;
    g_dateAlign = date;
}

void ResultModel::setStandards(int sizeStandard, const QString &dateFormat) {
    g_sizeStandard = sizeStandard;
    g_customDate = dateFormat;
}

void ResultModel::setRounding(bool sizesUp, const QString &durationFormat) {
    g_sizesUp = sizesUp;
    g_durationFormat = durationFormat;
}

void ResultModel::setDupeLook(bool lines, bool colors) {
    if (lines == m_dupeLines && colors == m_dupeColors) return;
    m_dupeLines = lines;
    m_dupeColors = colors;
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1), {Qt::BackgroundRole});
}

void ResultModel::setThumbnailsWithout(const QString &files, const QString &folders) {
    m_noThumbnail = ResultColors::Matcher(ResultColors::filtersForNames(files, folders), false);
}

void ResultModel::setDisplay(int sizeFormat, int dateFormat, bool thousands) {
    g_sizeFormat = sizeFormat;
    g_dateFormat = dateFormat;
    g_systemDate = Behavior::systemDateTimeFormat();
    g_thousands = thousands;
}

QString ResultModel::formatSize(quint64 bytes) {
    // 1024 with KB (JEDEC) or KiB (IEC), or 1000 with kB (metric).
    const double step = g_sizeStandard == 2 ? 1000.0 : 1024.0;
    static const char *const jedec[] = {"KB", "MB", "GB", "TB", "PB"};
    static const char *const iec[] = {"KiB", "MiB", "GiB", "TiB", "PiB"};
    static const char *const metric[] = {"kB", "MB", "GB", "TB", "PB"};
    const char *const *units = g_sizeStandard == 1 ? iec : (g_sizeStandard == 2 ? metric : jedec);
    switch (g_sizeFormat) {
    case 1: {  // automatic units
        if (bytes < step) return QStringLiteral("%1 B").arg(bytes);
        double v = static_cast<double>(bytes);
        int u = -1;
        while (v >= step && u < 4) {
            v /= step;
            ++u;
        }
        return QStringLiteral("%1 %2").arg(QLocale().toString(v, 'f', v < 10 ? 2 : 1), QLatin1String(units[u]));
    }
    case 2: return number(bytes);
    case 3:  // whole megabytes, rounded up
    default: {  // like Everything's default: whole kilobytes, rounded up
        const quint64 unit = static_cast<quint64>(g_sizeFormat == 3 ? step * step : step);
        return number(bytes / unit + (g_sizesUp && bytes % unit != 0)) + QLatin1Char(' ') + QLatin1String(units[g_sizeFormat == 3 ? 1 : 0]);
    }
    }
}

namespace {
std::atomic_bool g_backslashPaths{false};
}

void ResultModel::setBackslashPaths(bool on) { g_backslashPaths = on; }

QChar ResultModel::pathSeparator() { return g_backslashPaths ? QLatin1Char('\\') : QLatin1Char('/'); }

QString ResultModel::displayPath(QString path) {
#ifdef Q_OS_WIN
    // A file list's entries hang under the engine's "/" root: "/C:/..." is shown as the drive path it is.
    if (path.size() >= 3 && (path[0] == QLatin1Char('/') || path[0] == QLatin1Char('\\')) && path[1].isLetter() && path[2] == QLatin1Char(':')
        && (path.size() == 3 || path[3] == QLatin1Char('/') || path[3] == QLatin1Char('\\')))
        path.remove(0, 1);
    // On Windows both slashes mean the same, so a path from anywhere (a drop, the file system, the index) is made to follow the option.
    path.replace(g_backslashPaths ? QLatin1Char('/') : QLatin1Char('\\'), pathSeparator());
#else
    if (g_backslashPaths) path.replace(QLatin1Char('/'), QLatin1Char('\\'));
    path = Files::shown(std::move(path));
#endif
    return path;
}

QString ResultModel::displayFolder(QString path) {
    path = displayPath(std::move(path));
    if (!path.endsWith(QLatin1Char('/')) && !path.endsWith(QLatin1Char('\\'))) path += pathSeparator();
    return path;
}

QString ResultModel::formatBytes(quint64 bytes) { return number(bytes) + (bytes == 1 ? QStringLiteral(" byte") : QStringLiteral(" bytes")); }

QString ResultModel::formatSizeAuto(quint64 bytes) {
    const double step = g_sizeStandard == 2 ? 1000.0 : 1024.0;
    if (bytes < static_cast<quint64>(step)) return formatBytes(bytes);
    static const char *const jedec[] = {"KB", "MB", "GB", "TB", "PB"};
    static const char *const iec[] = {"KiB", "MiB", "GiB", "TiB", "PiB"};
    static const char *const metric[] = {"kB", "MB", "GB", "TB", "PB"};
    const char *const *units = g_sizeStandard == 1 ? iec : (g_sizeStandard == 2 ? metric : jedec);
    const quint64 base = static_cast<quint64>(step);
    quint64 unit = base; int u = 0;
    while (bytes / unit >= base && u < 4) { unit *= base; ++u; }
    // Native automatic status sizes truncate to hundredths rather than rounding up.
    const double shown = static_cast<double>(bytes / unit) + static_cast<double>((bytes % unit) * 100 / unit) / 100.0;
    return QStringLiteral("%1 %2").arg(QLocale().toString(shown, 'f', 2), QLatin1String(units[u]));
}

quint8 ResultModel::sortKeyOf(int column) {
    if (isWindowsPropertyColumn(column)) return ev::SortProperty;
    if (column == Rating) return ev::SortRating;
    static const quint8 keys[ColumnCount] = {
        ev::SortName,     ev::SortPath,    ev::SortSize,     ev::SortModified,     ev::SortExtension,
        ev::SortCreated,  ev::SortAccessed, ev::SortChanged, ev::SortAttributes,   ev::SortTitle,
        ev::SortArtist,   ev::SortAlbum,   ev::SortGenre,    ev::SortTrack,        ev::SortYear,
        ev::SortLength,   ev::SortAudioBitrate, ev::SortWidth, ev::SortHeight, ev::SortRecentlyChanged,
        ev::SortName,     ev::SortName,    ev::SortName,     ev::SortName,         ev::SortSizeOnDisk,   ev::SortFileId, ev::SortHardLinkCount, ev::SortRunCount, ev::SortDateRun,
        ev::SortIsoSpeed, ev::SortFStop, ev::SortFocalLength, ev::SortExposureTime, ev::SortLensModel,
        ev::SortLatitude, ev::SortLongitude, ev::SortAltitude, ev::SortVideoFormat, ev::SortFrameRate,
        ev::SortFrameCount, ev::SortVideoTrackCount, ev::SortAudioTrackCount, ev::SortAuthors, ev::SortLastAuthor,
        ev::SortCompany, ev::SortPageCount, ev::SortSlideCount, ev::SortWordCount, ev::SortLineCount,
        ev::SortOrientation, ev::SortSubject, ev::SortKeywords, ev::SortCategory, ev::SortVideoBitrate,
        ev::SortExtension, ev::SortName, ev::SortAlbumArtist, ev::SortComment, ev::SortCameraMaker, ev::SortCameraModel, ev::SortAudioFormat, ev::SortSampleRate, ev::SortChannels, ev::SortBitsPerSample, ev::SortBitDepth, ev::SortDateTaken, ev::SortParentFileId, ev::SortComposer, ev::SortConductor, ev::SortCopyright, ev::SortDescription, ev::SortEncodedBy, ev::SortPublisher,
        ev::SortTotalBitrate, ev::SortAspectRatio, ev::SortHorizontalResolution, ev::SortVerticalResolution, ev::SortFocalLength35mm, ev::SortBrightness, ev::SortExposureBias, ev::SortMaxAperture, ev::SortSubjectDistance, ev::SortBeatsPerMinute, ev::SortTotalEditingTime, ev::SortContrast, ev::SortSaturation, ev::SortExposureProgram, ev::SortFlashMode, ev::SortLightSource, ev::SortMeteringMode, ev::SortWhiteBalance, ev::SortExifVersion, ev::SortSoftware, ev::SortInitialKey, ev::SortMood, ev::SortPeriod, ev::SortParentalRating, ev::SortPartOfSet, ev::SortDirector, ev::SortWriter, ev::SortProducer, ev::SortContentStatus, ev::SortDocumentContentType, ev::SortProductName, ev::SortProductVersion, ev::SortFileVersion, ev::SortTrademarks, ev::SortSignatureName, ev::SortFrom, ev::SortTo, ev::SortSubtitleTrackCount};
    return column >= 0 && column < ColumnCount ? keys[column] : static_cast<quint8>(ev::SortName);
}

QString ResultModel::typeName(const QString &name, bool isDir) {
#ifdef Q_OS_WIN
    // What Explorer's Type column shows, from the registry's associations: the same text `type:` matches. Only the
    // extension counts, so one answer per extension.
    static QHash<QString, QString> shellCache;
    const QString key = isDir ? QStringLiteral("/") : QFileInfo(name).suffix().toLower();
    auto found = shellCache.constFind(key);
    if (found == shellCache.constEnd()) {
        SHFILEINFOW info = {};
        const QString probe = isDir ? QStringLiteral("folder") : QFileInfo(name).fileName();
        const DWORD attributes = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        QString text;
        if (SHGetFileInfoW(reinterpret_cast<LPCWSTR>(probe.utf16()), attributes, &info, sizeof info, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
            text = QString::fromWCharArray(info.szTypeName);
        if (text.isEmpty()) text = isDir ? QStringLiteral("File folder") : key.isEmpty() ? QStringLiteral("File") : QStringLiteral("%1 File").arg(key.toUpper());
        found = shellCache.insert(key, text);
    }
    return *found;
#else
    if (isDir) return QStringLiteral("Folder");
    // One answer per extension: the MIME database is not cheap to ask for every row that scrolls by.
    static QHash<QString, QString> cache;
    const QString ext = QFileInfo(name).suffix().toLower();
    if (ext.isEmpty()) return QStringLiteral("File");
    auto it = cache.constFind(ext);
    if (it == cache.constEnd()) {
        const QMimeType type = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension);
        const QString text = type.isDefault() ? QStringLiteral("%1 file").arg(ext.toUpper()) : type.comment();
        it = cache.insert(ext, text);
    }
    return *it;
#endif
}

QVariant ResultModel::propertyValue(const QByteArray &bytes) {
    if (bytes.isEmpty()) return {};
    const QByteArray value = bytes.mid(1);
    switch (bytes.at(0)) {
    case ev::PropertyNumber: return value.size() == 8 ? QVariant(QLocale().toString(qFromLittleEndian<quint64>(value.constData()))) : QVariant();
    case ev::PropertyTime: return value.size() == 8 ? QVariant(formatTime(qFromLittleEndian<qint64>(value.constData()))) : QVariant();
    case ev::PropertyFlag: return value.isEmpty() ? QVariant() : QVariant(value.at(0) ? QStringLiteral("Yes") : QStringLiteral("No"));
    case ev::PropertyText: return QString::fromUtf8(value);
    default: return {};
    }
}

QString ResultModel::columnTitle(int column) {
    if (isWindowsPropertyColumn(column)) {
        const QString name = WindowsProperties::nameOf(column);
        return name.isEmpty() ? QString() : WindowsProperties::displayName(name);
    }
    if (column == Rating) {
#ifdef Q_OS_WIN
        return {};
#else
        return QStringLiteral("Rating");
#endif
    }
    static const char *const titles[ColumnCount] = {
        "Name",          "Path",         "Size",   "Date Modified", "Extension",    "Date Created", "Date Accessed",
        "Date Changed",  "Attributes",   "Title",  "Artist",        "Album",        "Genre",        "Track",
        "Year",          "Length",       "Bit Rate", "Width",       "Height",       "Date Recently Changed",
        "MD5",           "SHA-1",        "SHA-256", "CRC-32",      "Size on Disk", "File ID", "Hard Link Count", "Run Count", "Date Run",
        "ISO Speed", "F-stop", "Focal Length", "Exposure Time", "Lens Model", "Latitude", "Longitude", "Altitude", "Video Format", "Frame Rate", "Frame Count", "Video Track Count", "Audio Track Count", "Authors", "Last Author", "Company", "Page Count", "Slide Count", "Word Count", "Line Count", "Orientation", "Subject", "Keywords", "Category", "Video Bitrate", "Type", "File List Filename", "Album Artist", "Comment", "Camera Maker", "Camera Model", "Audio Format", "Audio Sample Rate", "Audio Channels", "Audio Bits Per Sample", "Bit Depth", "Date Taken", "Parent File ID", "Composer", "Conductor", "Copyright", "Description", "Encoded By", "Publisher",
        "Total Bitrate", "Aspect Ratio", "Horizontal Resolution", "Vertical Resolution", "35mm Focal Length", "Brightness", "Exposure Bias", "Max Aperture", "Subject Distance", "Beats Per Minute", "Total Editing Time", "Contrast", "Saturation", "Exposure Program", "Flash Mode", "Light Source", "Metering Mode", "White Balance", "EXIF Version", "Software", "Initial Key", "Mood", "Period", "Parental Rating", "Part Of Set", "Director", "Writer", "Producer", "Content Status", "Document Content Type", "Product Name", "Product Version", "Version", "Trademarks", "Digital Signature Name", "From", "To", "Subtitle Track Count"};
    return column >= 0 && column < ColumnCount ? QString::fromLatin1(titles[column]) : QString();
}

QString ResultModel::formatAttributes(quint32 attrs) {
    static const struct {
        quint32 bit;
        char letter;
    } letters[] = {{0x1, 'R'},    {0x2, 'H'},    {0x4, 'S'},     {0x10, 'D'},   {0x20, 'A'},   {0x100, 'T'},
                   {0x400, 'L'},  {0x800, 'C'},  {0x1000, 'O'},  {0x2000, 'I'}, {0x4000, 'E'}, {0x80000, 'P'},
                   {0x100000, 'U'}, {0x80, 'N'}};
    QString out;
    for (const auto &l : letters)
        if (attrs & l.bit) out += QLatin1Char(l.letter);
    return out;
}

QString ResultModel::formatLength(quint64 ms) {
    if (ms == 0) return {};
    if (!g_durationFormat.isEmpty()) return Behavior::formatDuration(ms, g_durationFormat);
    const quint64 s = ms / 1000;
    return s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s % 3600 / 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

QString ResultModel::formatTime(qint64 fileTime) {
    if (fileTime <= 0) return {};
    if (!g_customDate.isEmpty()) return Behavior::formatDate(fileTime, g_customDate);
    const qint64 epochSeconds = fileTime / 10000000 - 11644473600LL;
    const QDateTime when = QDateTime::fromSecsSinceEpoch(epochSeconds);
    const QString pattern = Options::dateFormatPattern(g_dateFormat);
    if (!pattern.isEmpty()) return when.toString(pattern);
    if (g_systemDate.isEmpty()) g_systemDate = Behavior::systemDateTimeFormat();
    return QLocale().toString(when, g_systemDate);
}

void ResultModel::setSortStyle(int column, const QColor &fg, const QColor &bg) {
    const bool changed = column != m_sortStyleColumn || fg != m_sortFg || bg != m_sortBg;
    m_sortStyleColumn = column;
    m_sortFg = fg;
    m_sortBg = bg;
    if (changed && rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1), {Qt::ForegroundRole, Qt::BackgroundRole});
}

void ResultModel::setTextColors(const QString &columnColors, const QString &colorFilters, bool dark) {
    const QString key = columnColors + QLatin1Char('\n') + colorFilters + (dark ? QLatin1Char('d') : QLatin1Char('l'));
    if (key == m_textColorsKey) return;
    m_textColorsKey = key;
    m_columnStyles.clear();
    for (const ResultColors::ColumnColor &c : ResultColors::columnsFrom(columnColors)) {
        const int column = ResultColors::columnOf(c.name);
        // Of two for one column the first counts, as of the filters.
        if (column >= 0 && !m_columnStyles.contains(column)) m_columnStyles.insert(column, {QColor(dark ? c.dark : c.light), c.bold});
    }
    m_colorFilters = ResultColors::Matcher(ResultColors::filtersFrom(colorFilters), dark);
    if (rowCount() > 0) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1), {Qt::ForegroundRole, Qt::FontRole});
}

void ResultModel::setThumbnailSize(int px) {
    if (px == m_thumbSize) return;
    m_thumbSize = px;
    if (rowCount() > 0) emit dataChanged(index(0, Name), index(rowCount() - 1, Name), {Qt::DecorationRole});
}

QIcon ResultModel::shellIcon(const QString &path) {
    // -safe-mode: the shell is not asked, so no icon handler of another program is loaded.
    if (qApp->property("everywhereSafeMode").toBool()) return QIcon();
    const QFileIconProvider provider;
    return provider.icon(QFileInfo(path));
}

QIcon ResultModel::iconFor(const ev::Row &row) const {
    if (!row.remoteUrl.isEmpty()) return row.isDir() ? m_folderIcon : m_fileIcon;
    if (qApp->property("everywhereSafeMode").toBool()) return row.isDir() ? m_folderIcon : m_fileIcon;
    if (row.isDir()) {
#ifdef Q_OS_WIN
        // A drive root gets its drive icon, as in Explorer, not the plain folder.
        const QString path = ev::decodePath(row.path);
        if (path.size() == 3 && path[1] == QLatin1Char(':') && (path[2] == QLatin1Char('/') || path[2] == QLatin1Char('\\'))) {
            const QString key = QStringLiteral("drive:") + path.left(2).toUpper();
            auto it = m_icons.constFind(key);
            if (it == m_icons.constEnd()) it = m_icons.insert(key, FileIcons::own(m_fileIcons, path, 0, m_folderIcon));
            return *it;
        }
#endif
        return m_folderIcon;
    }
    // The icon follows the file's type, read from its name alone: asking the disk for every row would not be quick.
    const QString name = QString::fromUtf8(row.name());
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    const QString suffix = dot > 0 ? name.mid(dot + 1).toLower() : QString();
    const QString key = suffix.isEmpty() ? QStringLiteral(":file") : suffix;
    auto it = m_icons.constFind(key);
#ifdef Q_OS_WIN
    if (it == m_icons.constEnd()) {
        // The shell icon for the type: the icon of the program the type opens with (MusicBee for FLAC, say), or
        // the type's own icon, which is what Explorer shows.
        it = m_icons.insert(key, suffix.isEmpty() ? m_fileIcon : FileIcons::ofType(m_fileIcons, suffix, m_fileIcon));
    }
    // A few file kinds carry an icon of their own rather than their type's.
    if ((suffix == QLatin1String("exe") || suffix == QLatin1String("lnk") || suffix == QLatin1String("ico") ||
         suffix == QLatin1String("url")) && readsRowFiles(false))
        return FileIcons::own(m_fileIcons, ev::decodePath(row.path), row.changed ? row.changed : row.mtime, *it);
#else
    if (it != m_icons.constEnd()) return *it;
    const QString type = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension).iconName();
    QIcon icon = QIcon::fromTheme(type, m_fileIcon);
    it = m_icons.insert(key, icon);
#endif
    return *it;
}

QVariant ResultModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid()) return {};
    if (role == Qt::TextAlignmentRole && (index.column() == Size || index.column() == SizeOnDisk || isTimeColumn(index.column()))) {
        const int how = isTimeColumn(index.column()) ? g_dateAlign : g_sizeAlign;
        const bool rightToLeft = QGuiApplication::isRightToLeft();
        const bool right = how == 2 || (how == 0 && rightToLeft) || (how == 3 && !rightToLeft);
        return QVariant((right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignAbsolute | Qt::AlignVCenter);
    }
    if (role == Qt::TextAlignmentRole && (index.column() == FileId || index.column() == ParentFileId || index.column() == HardLinkCount || index.column() == RunCount || index.column() == IsoSpeed || index.column() == FrameCount || index.column() == VideoTrackCount ||
                                          index.column() == AudioTrackCount || index.column() == SubtitleTrackCount || index.column() == PageCount || index.column() == SlideCount || index.column() == WordCount ||
                                          index.column() == LineCount || index.column() == VideoBitrate || index.column() == Track || index.column() == Year ||
                                          index.column() == Length || index.column() == BitRate ||
                                          index.column() == Width || index.column() == Height))
        return QVariant(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::ForegroundRole && !m_colorFilters.isEmpty()) {
        // A row that has not arrived is not asked for on a color's account: its text is asked for too.
        if (const ev::Row *r = loadedRow(index.row())) {
            const QColor color = m_colorFilters.color(ev::decodePath(r->path), r->isDir());
            if (color.isValid()) return QBrush(color);
        }
    }
    if (role == Qt::ForegroundRole || role == Qt::FontRole) {
        const auto style = m_columnStyles.constFind(index.column());
        if (style != m_columnStyles.constEnd()) {
            if (role == Qt::ForegroundRole && style->color.isValid()) return QBrush(style->color);
            if (role == Qt::FontRole && style->bold >= 0) {
                QFont font;
                font.setBold(style->bold == 1);
                return font;
            }
        }
    }
    if (index.column() == m_sortStyleColumn) {
        if (role == Qt::ForegroundRole && m_sortFg.isValid()) return QBrush(m_sortFg);
        if (role == Qt::BackgroundRole && m_sortBg.isValid()) return QBrush(m_sortBg);
    }
    if (role == Qt::BackgroundRole && m_dupeColors && m_dupeColumn >= 0) {
        // The color comes from what the group shares, so it is the same whatever part of the list has arrived.
        const QVariant key = dupeKey(index.row());
        if (key.isValid()) return QBrush(QColor::fromHsv(static_cast<int>(qHash(key.toString(), 0) % 360), 200, 220, 56));
    }
    if (role == DupeStartRole) {
        if (!m_dupeLines || m_dupeColumn < 0 || index.row() == 0) return false;
        const QVariant here = dupeKey(index.row()), above = dupeKey(index.row() - 1);
        return here.isValid() && above.isValid() && here != above;
    }
    // A screen reader hears the name and then its folder; in another column, the value and then the column's name.
    if (role == Qt::AccessibleDescriptionRole && index.column() != Name) return I18n::text(columnTitle(index.column()));
    if (role != Qt::DisplayRole && role != Qt::DecorationRole && role != Qt::ToolTipRole && role != Qt::AccessibleDescriptionRole) return {};
    const ev::Row *r = row(index.row());
    if (!r) return {};
    if (role == Qt::DecorationRole) {
        if (index.column() != Name) return QVariant();
        if (m_thumbSize > 0 && !r->isDir() && r->remoteUrl.isEmpty() && readsRowFiles(true) &&
            !m_noThumbnail.color(ev::decodePath(r->path), false).isValid()) {
            // By the date changed: a program can put another picture in its place and set the date modified back.
            const QPixmap picture = m_thumbs->lookup(ev::decodePath(r->path), r->changed ? r->changed : r->mtime, m_thumbSize, qApp->devicePixelRatio());
            if (!picture.isNull()) return picture;
        }
        return QVariant(iconFor(*r));
    }
    if (role == Qt::AccessibleDescriptionRole) return rowValue(*r, Path);
    if (role == Qt::ToolTipRole) return displayPath(ev::decodePath(r->path));
    const int column = index.column();
    if (hashKind(column) >= 0)
        return r->isDir() && column != FileId && column != RunCount && column != DateRun && column != ParentFileId && !isWindowsPropertyColumn(column)
                   ? QVariant() : hashCell(index.row(), column);
    if (column == FileListFilename) return QFileInfo(m_fileListName).fileName();
    return rowValue(*r, column);
}

// The value a duplicate group shares in the dupe column: exact sizes, names without case (as dupe: compares them), else
// the cell as shown. Invalid while the row has not arrived.
QVariant ResultModel::dupeKey(int index) const {
    const ev::Row *r = loadedRow(index);
    if (!r) return {};
    switch (m_dupeColumn) {
    case Size: return QVariant::fromValue(r->size);
    case Name: return QString::fromUtf8(r->name()).toCaseFolded();
    case Path: return displayPath(ev::decodePath(r->parent())).toCaseFolded();
    case Extension: return rowValue(*r, Extension).toString().toCaseFolded();
    default: return hashKind(m_dupeColumn) >= 0 ? hashCell(index, m_dupeColumn) : rowValue(*r, m_dupeColumn);
    }
}

QList<int> ResultModel::tooltipColumns(const QList<int> &visible, const QStringList &extra) {
    const auto normalize = [](const QString &text) {
        QString key;
        for (QChar c : text) if (c.isLetterOrNumber()) key += c.toLower();
        return key;
    };
    static const QHash<QString, int> properties = [normalize] {
        QHash<QString, int> out;
        for (int column = 0; column < ColumnCount; ++column) out.insert(normalize(columnTitle(column)), column);
        return out;
    }();
    QList<int> out = visible;
    for (const QString &property : extra.mid(0, 256)) {
        if (property.size() > 128) continue;
        const int column = properties.value(normalize(property), -1);
        if (column >= 0 && !out.contains(column)) out << column;
    }
    return out;
}

QString ResultModel::detailedToolTip(int rowNumber, const QList<int> &columns) const {
    const ev::Row *value = loadedRow(rowNumber);
    if (!value) return {};
    QStringList lines{data(index(rowNumber, Name), Qt::DisplayRole).toString()};
    for (int column : columns) {
        if (column == Name || column < 0 || column >= ColumnCount) continue;
        const QString text = column == Size ? formatBytes(value->size) : data(index(rowNumber, column), Qt::DisplayRole).toString();
        if (!text.isEmpty()) lines << I18n::text(columnTitle(column)) + QStringLiteral(": ") + text;
    }
    return lines.join(QLatin1Char('\n'));
}

QVariant ResultModel::rowValue(const ev::Row &value, int column) {
    const ev::Row *r = &value;
    switch (column) {
    case Name: return QString::fromUtf8(r->name());
    case Path: return displayPath(QString::fromUtf8(r->parent()));
    case Size: return QVariant(formatSize(r->size));
    case Modified: return formatTime(r->mtime);
    case Extension: {
        if (r->isDir()) return QVariant();
        const QByteArray name = r->name();
        const qsizetype dot = name.lastIndexOf('.');
        return dot > 0 ? QString::fromUtf8(name.mid(dot + 1)) : QString();
    }
    case Created: return formatTime(r->created);
    case Accessed: return formatTime(r->accessed);
    case Changed: return formatTime(r->changed);
    case Attributes: return formatAttributes(r->attrs);
    case Type: return typeName(QString::fromUtf8(r->name()), r->isDir());
    case FileListFilename: return QString();  // the model fills this in: the list belongs to it
    case RecentlyChanged: return formatTime(r->recent);

    }
    if (!r->hasProps) return {};
    const auto number = [](quint32 n) { return n ? QVariant(n) : QVariant(); };
    switch (column) {
    case AlbumArtist: return r->props.albumArtist;
    case Comment: return r->props.comment;
    case CameraMaker: return r->props.cameraMaker;
    case CameraModel: return r->props.cameraModel;
    case AudioFormat: return r->props.audioFormat;
    case SampleRate: return number(r->props.sampleRate);
    case Channels: return number(r->props.channels);
    case BitsPerSample: return number(r->props.bitsPerSample);
    case BitDepth: return number(r->props.bitDepth);
    case DateTaken: return formatTime(r->props.dateTaken);
    case Title: return r->props.title;
    case Artist: return r->props.artist;
    case Album: return r->props.album;
    case Genre: return r->props.genre;
    case Track: return number(r->props.track);
    case Year: return number(r->props.year);
    case Length: return formatLength(r->props.lengthMs);
    case BitRate: return r->props.audioBitrate ? QVariant(QStringLiteral("%1 kbps").arg(r->props.audioBitrate)) : QVariant();
    case Width: return number(r->props.width);
    case Height: return number(r->props.height);
    case IsoSpeed: return number(r->props.isoSpeed);
    case FStop: return r->props.fStop ? QVariant(QStringLiteral("f/%L1").arg(r->props.fStop / 100.0, 0, 'g', 3)) : QVariant();
    case FocalLength: return r->props.focalLength ? QVariant(QStringLiteral("%L1 mm").arg(r->props.focalLength / 100.0, 0, 'g', 4)) : QVariant();
    case ExposureTime: {
        const quint32 us = r->props.exposureUs;
        if (us == 0) return {};
        return us < 1000000 ? QVariant(QStringLiteral("1/%L1").arg((1000000 + us / 2) / us)) : QVariant(QStringLiteral("%L1 s").arg(us / 1e6, 0, 'g', 3));
    }
    case LensModel: return r->props.lensModel;
    case Latitude:
        return r->props.latitude ? QVariant(QStringLiteral("%L1 %2").arg(qAbs(r->props.latitude) / 1e6, 0, 'f', 6).arg(r->props.latitude < 0 ? 'S' : 'N')) : QVariant();
    case Longitude:
        return r->props.longitude ? QVariant(QStringLiteral("%L1 %2").arg(qAbs(r->props.longitude) / 1e6, 0, 'f', 6).arg(r->props.longitude < 0 ? 'W' : 'E')) : QVariant();
    case Altitude: return r->props.altitude ? QVariant(QStringLiteral("%L1 m").arg(r->props.altitude / 100.0, 0, 'f', 1)) : QVariant();
    case VideoFormat: return r->props.videoFormat;
    case FrameRate: return r->props.frameRate ? QVariant(QStringLiteral("%L1 fps").arg(r->props.frameRate / 1000.0, 0, 'g', 4)) : QVariant();
    case FrameCount: return number(r->props.frameCount);
    case VideoTrackCount: return number(r->props.videoTracks);
    case AudioTrackCount: return number(r->props.audioTracks);
    case Authors: return r->props.authors;
    case LastAuthor: return r->props.lastAuthor;
    case Company: return r->props.company;
    case PageCount: return number(r->props.pageCount);
    case SlideCount: return number(r->props.slideCount);
    case WordCount: return number(r->props.wordCount);
    case LineCount: return number(r->props.lineCount);
    case Orientation: return r->props.orientation;
    case Subject: return r->props.subject;
    case Keywords: return r->props.keywords;
    case Category: return r->props.category;
    case VideoBitrate: return r->props.videoBitrate ? QVariant(QStringLiteral("%1 kbps").arg(r->props.videoBitrate)) : QVariant();
    case Composer: return r->props.composer;
    case Conductor: return r->props.conductor;
    case Copyright: return r->props.copyright;
    case Description: return r->props.description;
    case EncodedBy: return r->props.encodedBy;
    case Publisher: return r->props.publisher;
    case TotalBitrate: return r->props.lengthMs ? QVariant(QStringLiteral("%1 kbps").arg(r->size * 8 / r->props.lengthMs)) : QVariant();
    case AspectRatio: return r->props.width && r->props.height ? QVariant(QStringLiteral("%L1:1").arg(double(r->props.width) / r->props.height, 0, 'f', 2)) : QVariant();
    case HorizontalResolution: return r->props.horizontalResolution ? QVariant(QStringLiteral("%1 dpi").arg(r->props.horizontalResolution)) : QVariant();
    case VerticalResolution: return r->props.verticalResolution ? QVariant(QStringLiteral("%1 dpi").arg(r->props.verticalResolution)) : QVariant();
    case FocalLength35mm: return r->props.focalLength35mm ? QVariant(QStringLiteral("%1 mm").arg(r->props.focalLength35mm)) : QVariant();
    case Brightness: return r->props.brightness ? QVariant(QLocale().toString(r->props.brightness / 1000.0, 'g', 4)) : QVariant();
    case ExposureBias: return r->props.exposureBias ? QVariant(QStringLiteral("%L1 EV").arg(r->props.exposureBias / 1000.0, 0, 'g', 3)) : QVariant();
    case MaxAperture: return r->props.maxAperture ? QVariant(QStringLiteral("f/%L1").arg(r->props.maxAperture / 100.0, 0, 'g', 3)) : QVariant();
    case SubjectDistance: return r->props.subjectDistance ? QVariant(QStringLiteral("%L1 m").arg(r->props.subjectDistance / 100.0, 0, 'f', 2)) : QVariant();
    case BeatsPerMinute: return number(r->props.beatsPerMinute);
    case TotalEditingTime: return formatLength(r->props.totalEditingTimeMs);
    case Contrast: return r->props.contrast;
    case Saturation: return r->props.saturation;
    case ExposureProgram: return r->props.exposureProgram;
    case FlashMode: return r->props.flashMode;
    case LightSource: return r->props.lightSource;
    case MeteringMode: return r->props.meteringMode;
    case WhiteBalance: return r->props.whiteBalance;
    case ExifVersion: return r->props.exifVersion;
    case Software: return r->props.software;
    case InitialKey: return r->props.initialKey;
    case Mood: return r->props.mood;
    case Period: return r->props.period;
    case ParentalRating: return r->props.parentalRating;
    case PartOfSet: return r->props.partOfSet;
    case Director: return r->props.director;
    case Writer: return r->props.writer;
    case Producer: return r->props.producer;
    case ContentStatus: return r->props.contentStatus;
    case DocumentContentType: return r->props.documentContentType;
    case ProductName: return r->props.productName;
    case ProductVersion: return r->props.productVersion;
    case FileVersion: return r->props.fileVersion;
    case Trademarks: return r->props.trademarks;
    case SignatureName: return r->props.signatureName;
    case From: return r->props.from;
    case To: return r->props.to;
    case SubtitleTrackCount: return number(r->props.subtitleTracks);
    case Rating: {
        // Windows' 1 to 99 as its stars: 1, 25, 50, 75 and 99, and what is between goes to the nearest.
        const int stars = r->props.rating == 0 ? 0 : qMin(5, (r->props.rating + 12) / 25 + 1);
        return stars == 0 ? QVariant() : QVariant(QString(stars, QChar(0x2605)));
    }
    }
    return {};
}

QVariant ResultModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) return {};
    return section >= 0 && section < ColumnCount ? QVariant(I18n::text(columnTitle(section))) : QVariant();
}

Qt::ItemFlags ResultModel::flags(const QModelIndex &index) const {
    Qt::ItemFlags f = QAbstractTableModel::flags(index);
    // Not for what comes from another computer: its paths are not files here.
    if (index.isValid() && !isRemote()) f |= Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
    return f;
}

QStringList ResultModel::mimeTypes() const { return {QStringLiteral("text/uri-list")}; }

namespace {
std::atomic_bool g_dragPathAsText{false};
std::atomic_int g_dropDefault{0};
}

void ResultModel::setDragPathAsText(bool on) { g_dragPathAsText = on; }
void ResultModel::setDropDefault(int action) { g_dropDefault = action; }

QPixmap ResultModel::dragPicture(int at, int count, int wait) {
    constexpr int px = 96;
    const ev::Row *r = at >= 0 && at < rowCount() && m_dragColumn != Path ? loadedRow(at) : nullptr;
    if (!r || r->isDir() || !r->remoteUrl.isEmpty() || !readsRowFiles(true)) return {};
    const QString path = ev::decodePath(r->path);
    if (m_noThumbnail.color(path, false).isValid()) return {};
    const qint64 stamp = r->changed ? r->changed : r->mtime;
    const qreal ratio = qApp->devicePixelRatio();
    QPixmap picture = m_thumbs->lookup(path, stamp, px, ratio);
    if (picture.isNull() && m_thumbs->isPending(path, stamp)) {
        QEventLoop loop;
        connect(m_thumbs, &Thumbnails::ready, &loop, &QEventLoop::quit);
        connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
        QTimer::singleShot(wait, &loop, &QEventLoop::quit);
        const QPointer<ResultModel> alive(this);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (!alive) return {};
        picture = m_thumbs->lookup(path, stamp, px, ratio);
    }
    return withCount(picture, count);
}

QPixmap ResultModel::withCount(QPixmap picture, int count) {
    if (picture.isNull() || count < 2) return picture;
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    const QString text = QLocale().toString(count);
    const QSizeF size = picture.deviceIndependentSize();
    const QFontMetricsF metrics(painter.font());
    const qreal high = metrics.height() + 4, wide = qMin(size.width(), qMax(high, metrics.horizontalAdvance(text) + 12));
    const QRectF badge(size.width() - wide, size.height() - high, wide, high);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QApplication::palette().highlight());
    painter.drawRoundedRect(badge, 3, 3);
    painter.setPen(QApplication::palette().highlightedText().color());
    painter.drawText(badge, Qt::AlignCenter, text);
    return picture;
}

QMimeData *ResultModel::mimeData(const QModelIndexList &indexes) const {
    if (m_dragColumn == Path && g_dragPathAsText) {
        // The paths as the column shows them, one a line, each folder once.
        QStringList folders;
        QSet<int> rows;
        for (const QModelIndex &i : indexes) {
            if (!i.isValid() || rows.contains(i.row())) continue;
            rows.insert(i.row());
            if (const ev::Row *r = row(i.row())) {
                const QString folder = displayPath(ev::decodePath(r->parent()));
                if (!folders.contains(folder)) folders << folder;
            }
        }
        if (folders.isEmpty()) return nullptr;
        auto *mime = new QMimeData;
        mime->setText(folders.join(QLatin1Char('\n')));
        return mime;
    }
    QList<QUrl> urls;
    QSet<int> seen;
    for (const QModelIndex &i : indexes) {
        if (!i.isValid() || seen.contains(i.row())) continue;
        seen.insert(i.row());
        if (const ev::Row *r = row(i.row())) urls << Files::url(ev::decodePath(r->path));
    }
    if (urls.isEmpty()) return nullptr;
    auto *mime = new QMimeData;
    mime->setUrls(urls);
    if (m_dragColumn == Path) mime->setData(QString::fromLatin1(SearchParentMime), "1");
    return mime;
}

bool ResultModel::canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) const {
    if (isRemote() || !data || !data->hasUrls()) return false;
    const QString folder = dropFolder(parent);
    if (folder.isEmpty()) return false;
    const QList<QUrl> urls = data->urls();
    // A folder dragged a little and let go is still over itself.
    constexpr qsizetype Looked = 1000;
    for (const QUrl &u : urls.first(qMin(Looked, urls.size())))
        if (u.isLocalFile() && QDir::cleanPath(Files::fromUrl(u)) == QDir::cleanPath(QDir::fromNativeSeparators(folder))) return false;
    return std::any_of(urls.begin(), urls.end(), [](const QUrl &u) { return u.isLocalFile(); });
}

bool ResultModel::dropsInto(const QModelIndex &at) const {
    const ev::Row *target = at.isValid() ? row(at.row()) : nullptr;
    return target && target->isDir() && !(m_dropIn == DropIn::ListByKey && at.column() == Path);
}

QString ResultModel::dropFolder(const QModelIndex &at) const {
    const ev::Row *target = at.isValid() ? row(at.row()) : nullptr;
    if (!target) return {};
    if (dropsInto(at)) return ev::decodePath(target->path);
    return m_dropIn == DropIn::ListByKey && at.column() == Path ? ev::decodePath(target->parent()) : QString();
}

void ResultModel::leaveDrop() {
#ifdef Q_OS_WIN
    WindowsClipboard::folderLeave();
#endif
}

bool ResultModel::dropNatively(QDropEvent *event, const QModelIndex &at, const QWidget *view) {
#ifdef Q_OS_WIN
    const QString folder = canDropMimeData(event->mimeData(), event->dropAction(), -1, -1, at) ? dropFolder(at) : QString();
    if (folder.isEmpty()) return false;
    // For a name that is there already Windows asks what to do: where that file went is not known, and it cannot be undone.
    QList<QPair<QString, QString>> pairs;
    for (const QUrl &url : event->mimeData()->urls()) {
        const QString from = url.isLocalFile() ? QDir::cleanPath(Files::fromUrl(url)) : QString();
        const QString to = QDir(folder).filePath(QFileInfo(from).fileName());
        if (!from.isEmpty()) pairs.append({from, Files::taken(to) ? QString() : to});
    }
    const QPointer<ResultModel> alive(this);
    const auto dropped = WindowsClipboard::folderDrop(view->window()->winId(), *event, folder, g_dropDefault);
    if (!dropped) return false;
    event->setDropAction(dropped->done == Qt::MoveAction ? Qt::TargetMoveAction : dropped->done);
    event->setAccepted(dropped->done != Qt::IgnoreAction);
    if (alive && !pairs.isEmpty() && (dropped->meant == Qt::MoveAction || dropped->meant == Qt::CopyAction)) emit filesTaken(pairs, dropped->meant == Qt::MoveAction);
    return true;
#else
    Q_UNUSED(event) Q_UNUSED(at) Q_UNUSED(view)
    return false;
#endif
}

void ResultModel::sayDropAction(QDropEvent *event, const QModelIndex &at, [[maybe_unused]] const QWidget *view) const {
    if (!event->isAccepted() || !at.isValid()) {
        leaveDrop();
        return;
    }
#ifdef Q_OS_WIN
    if (const auto does = WindowsClipboard::folderOver(view->window()->winId(), *event, dropFolder(at), g_dropDefault)) {
        if (*does == Qt::IgnoreAction) event->ignore();
        else event->setDropAction(*does);
        return;
    }
#endif
    if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) return;
    bool moves = g_dropDefault == 0;
    if (g_dropDefault == 2) {
        const QString folder = dropFolder(at);
        if (folder.isEmpty()) return;
        QStringList files;
        for (const QUrl &url : event->mimeData()->urls()) files << Files::fromUrl(url);
        moves = SlowReads::sameDrive(files, folder);
    }
    event->setDropAction(moves ? Qt::MoveAction : Qt::CopyAction);
}

void ResultModel::answerDrop(QDropEvent *event) {
    if (event->isAccepted() && event->dropAction() == Qt::MoveAction) event->setDropAction(Qt::TargetMoveAction);
}

bool ResultModel::dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) {
    if (!canDropMimeData(data, action, row, column, parent)) return false;
    const QString folder = dropFolder(parent);
    QStringList sources;
    for (const QUrl &u : data->urls())
        if (u.isLocalFile()) sources << Files::fromUrl(u);
    if (sources.isEmpty()) return false;
    // Handled after the drag has ended: the copy may ask questions, and the list changes under it.
    const bool explicitChoice = QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    QMetaObject::invokeMethod(this, [this, sources, folder, move = action == Qt::MoveAction, explicitChoice] { emit filesDropped(sources, folder, move, explicitChoice); }, Qt::QueuedConnection);
    return true;
}
