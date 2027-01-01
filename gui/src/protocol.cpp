#include "protocol.h"
#include "searchlists.h"

#include <QWaitCondition>
#include <QThread>
#include <QtEndian>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QUrl>
#include <QMutex>

#include <atomic>
#include <cctype>
#include <cstring>
#ifdef __GLIBC__
#include <langinfo.h>
#include <locale.h>
#endif

namespace ev {

QString decodePath(const QByteArray &path) {
#ifdef Q_OS_WIN
    // A file list's entries hang under the engine's "/" root, so a Windows path in one comes back as "/C:/...".
    if (path.size() >= 3 && (path[0] == '/' || path[0] == '\\') && std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':'
        && (path.size() == 3 || path[3] == '/' || path[3] == '\\'))
        return QString::fromUtf8(path.mid(1));
    return QString::fromUtf8(path);
#else
    // A name is any bytes here. One that is not UTF-8 keeps each byte that belongs to no character as a lone surrogate,
    // which no UTF-8 can hold, so that encodePath gives back the same name and not another one.
    const QString text = QString::fromUtf8(path);
    if (!text.contains(QChar(QChar::ReplacementCharacter))) return text;
    QString out;
    for (qsizetype i = 0; i < path.size();) {
        const uchar first = static_cast<uchar>(path[i]);
        const qsizetype length = first < 0x80 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
        const QByteArray one = path.mid(i, length);
        const QString character = QString::fromUtf8(one);
        if (character.contains(QChar(QChar::ReplacementCharacter)) && one != "\xef\xbf\xbd") {
            out += QChar(0xdc00 + first);
            ++i;
        } else {
            out += character;
            i += length;
        }
    }
    return out;
#endif
}

QByteArray encodePath(const QString &path) {
#ifdef Q_OS_WIN
    return path.toUtf8();
#else
    QByteArray out;
    qsizetype from = 0;
    for (qsizetype i = 0; i < path.size(); ++i) {
        const char16_t c = path[i].unicode();
        if (QChar::isHighSurrogate(c) && i + 1 < path.size() && path[i + 1].isLowSurrogate()) ++i;
        else if (c >= 0xdc80 && c <= 0xdcff) {
            out += QStringView(path).mid(from, i - from).toUtf8() + char(c - 0xdc00);
            from = i + 1;
        }
    }
    return out + QStringView(path).mid(from).toUtf8();
#endif
}

QByteArray Row::name() const {
    if (!remoteUrl.isEmpty()) return QUrl::fromEncoded(remoteUrl).fileName().toUtf8();
#ifdef Q_OS_WIN
    if (path.size() == 3 && path[1] == ':' && path[2] == '/') return path;
#endif
    const int at = path.lastIndexOf('/');
    return (at < 0 || path.size() == 1) ? path : path.mid(at + 1);
}

QByteArray Row::parent() const {
    const int at = path.lastIndexOf('/');
    if (at < 0 || path.size() == 1) return {};
#ifdef Q_OS_WIN
    if (at == 2 && path[1] == ':') return path.size() == 3 ? QByteArray() : path.left(3);
#endif
    return at == 0 ? QByteArray("/") : path.left(at);
}

bool wellFormed(const Ranges &ranges, quint64 end) {
    for (qsizetype k = 0; k < ranges.size(); ++k) {
        if (ranges[k].first > ranges[k].second || ranges[k].second >= end) return false;
        if (k > 0 && ranges[k].first <= ranges[k - 1].second) return false;
    }
    return true;
}

namespace {

// What searches may read from files, shared by every connection (see Request::Limits in proto.rs).
std::atomic<quint32> g_limits[4];
std::atomic<quint32> g_limitsVersion{0};
std::atomic<quint8> g_matchOptions{0};
// Request::SortOptions as bytes: mix, how many keys, then each key and whether it is descending.
std::atomic<quint64> g_sortOptions{0};
std::atomic<quint32> g_sortVersion{0};
// Request::SortProperty: the name, sent with the sort options.
QMutex g_sortPropertyLock;
QString g_sortProperty;

// Request::Dates from this account's locale for dates (`locale_dates` in everywhere-sys does the same for es): whether it
// writes the day before the month, and the first day of its week, 0 for Monday. The Linux service cannot see the locale;
// the Windows backend asks it itself. Empty when it is as the service takes it.
QByteArray dateOrder() {
#ifdef __GLIBC__
    static const QByteArray request = [] {
        locale_t locale = newlocale(LC_TIME_MASK, "", locale_t(0));
        if (!locale) return QByteArray();
        bool dayFirst = false;
        for (const char *p = nl_langinfo_l(D_FMT, locale); *p; ++p) {
            if (*p != '%') continue;
            do ++p; while (*p && std::strchr("-_0EO", *p));
            if (!*p) break;
            if (!std::strchr("deDFmbBh", *p)) continue;
            dayFirst = *p == 'd' || *p == 'e';
            break;
        }
        // The days are counted from the weekday of a reference date, a Sunday or Monday December 1, 1997.
        const int from = quint32(quintptr(nl_langinfo_l(_NL_TIME_WEEK_1STDAY, locale))) == 19971201 ? 0 : 6;
        const int week = (from + qBound(1, int(*nl_langinfo_l(_NL_TIME_FIRST_WEEKDAY, locale)), 7) - 1) % 7;
        freelocale(locale);
        if (!dayFirst && !week) return QByteArray();
        const char request[] = {char(21), char(dayFirst), char(week)};
        return QByteArray(request, sizeof request);
    }();
    return request;
#else
    return {};
#endif
}

void put(QByteArray &out, quint32 v) {
    char b[4];
    qToLittleEndian(v, b);
    out.append(b, 4);
}

void put(QByteArray &out, quint64 v) {
    char b[8];
    qToLittleEndian(v, b);
    out.append(b, 8);
}

// A cursor over a received body; every read is bounds-checked.
struct Reader {
    const QByteArray &data;
    qsizetype at = 0;

    bool take(qsizetype n, const char **p) {
        if (n < 0 || data.size() - at < n) return false;
        *p = data.constData() + at;
        at += n;
        return true;
    }
    bool u8(quint8 *v) {
        const char *p;
        if (!take(1, &p)) return false;
        *v = static_cast<quint8>(*p);
        return true;
    }
    bool u32(quint32 *v) {
        const char *p;
        if (!take(4, &p)) return false;
        *v = qFromLittleEndian<quint32>(p);
        return true;
    }
    bool i32(qint32 *v) {
        quint32 raw = 0;
        if (!u32(&raw)) return false;
        *v = static_cast<qint32>(raw);
        return true;
    }
    bool u64(quint64 *v) {
        const char *p;
        if (!take(8, &p)) return false;
        *v = qFromLittleEndian<quint64>(p);
        return true;
    }
    bool atEnd() const { return at == data.size(); }
};

// The fields of one Props block, as the engine writes them (Props::encode).
static bool readProps(const QByteArray &block, Props *p) {
    Reader r{block};
    quint64 size = 0, mtime = 0;
    if (!r.u64(&size) || !r.u64(&mtime)) return false;
    QString *texts[] = {&p->title, &p->artist, &p->album, &p->albumArtist, &p->genre,
                        &p->comment, &p->cameraMaker, &p->cameraModel, &p->audioFormat, &p->lensModel, &p->videoFormat, &p->authors, &p->lastAuthor, &p->company, &p->orientation, &p->subject, &p->keywords, &p->category};
    for (QString *t : texts) {
        quint32 len = 0;
        const char *bytes = nullptr;
        if (!r.u32(&len)) return false;
        if (len == 0xFFFFFFFFu) continue;
        if (!r.take(len, &bytes)) return false;
        *t = QString::fromUtf8(bytes, static_cast<qsizetype>(len));
    }
    quint64 date = 0;
    if (!r.u32(&p->track) || !r.u32(&p->year) || !r.u32(&p->audioBitrate) || !r.u32(&p->sampleRate) ||
        !r.u32(&p->width) || !r.u32(&p->height) || !r.u64(&p->lengthMs) || !r.u64(&date) || !r.u8(&p->channels) ||
        !r.u8(&p->bitsPerSample) || !r.u8(&p->bitDepth) || !r.u32(&p->isoSpeed) || !r.u32(&p->fStop) ||
        !r.u32(&p->focalLength) || !r.u32(&p->exposureUs) || !r.u32(&p->frameRate) || !r.u32(&p->frameCount) ||
        !r.u8(&p->videoTracks) || !r.u8(&p->audioTracks) || !r.u32(&p->pageCount) || !r.u32(&p->slideCount) ||
        !r.u32(&p->wordCount) || !r.u32(&p->lineCount) || !r.i32(&p->latitude) || !r.i32(&p->longitude) || !r.i32(&p->altitude) ||
        !r.u32(&p->videoBitrate))
        return false;
    p->dateTaken = static_cast<qint64>(date);
    // Appended after the numbers, in the order Props::encode writes them.
    QString *more[] = {&p->composer, &p->conductor, &p->copyright, &p->description, &p->encodedBy, &p->publisher};
    for (QString *t : more) {
        quint32 len = 0;
        const char *bytes = nullptr;
        if (!r.u32(&len)) return false;
        if (len == 0xFFFFFFFFu) continue;
        if (!r.take(len, &bytes)) return false;
        *t = QString::fromUtf8(bytes, static_cast<qsizetype>(len));
    }
    // Appended after the text fields: the image's density.
    if (!r.u32(&p->horizontalResolution) || !r.u32(&p->verticalResolution)) return false;
    // Appended after the resolutions: the extra names, then the numbers.
    QString *tagNames[] = {
        &p->contrast, &p->saturation, &p->exposureProgram, &p->flashMode, &p->lightSource, &p->meteringMode,
        &p->whiteBalance, &p->exifVersion, &p->initialKey, &p->mood, &p->period, &p->parentalRating,
        &p->partOfSet, &p->director, &p->writer, &p->producer, &p->contentStatus, &p->documentContentType,
        &p->software};
    for (QString *t : tagNames) {
        quint32 len = 0;
        const char *bytes = nullptr;
        if (!r.u32(&len)) return false;
        if (len != 0xFFFFFFFFu) {
            if (!r.take(len, &bytes)) return false;
            *t = QString::fromUtf8(bytes, static_cast<qsizetype>(len));
        }
    }
    if (!r.u32(&p->focalLength35mm) || !r.u32(&p->maxAperture) || !r.u32(&p->subjectDistance) ||
        !r.u32(&p->beatsPerMinute) || !r.i32(&p->brightness) || !r.i32(&p->exposureBias))
        return false;
    quint64 encoded = 0, released = 0;
    if (!r.u64(&encoded) || !r.u64(&released) || !r.u64(&p->totalEditingTimeMs)) return false;
    p->dateEncoded = static_cast<qint64>(encoded);
    p->dateReleased = static_cast<qint64>(released);
    // Appended after the editing time: the version resource and the signer, then the signature's time.
    QString *program[] = {&p->productName, &p->productVersion, &p->fileVersion, &p->trademarks, &p->signatureName};
    for (QString *t : program) {
        quint32 len = 0;
        const char *bytes = nullptr;
        if (!r.u32(&len)) return false;
        if (len == 0xFFFFFFFFu) continue;
        if (!r.take(len, &bytes)) return false;
        *t = QString::fromUtf8(bytes, static_cast<qsizetype>(len));
    }
    quint64 signed_ = 0;
    if (!r.u64(&signed_)) return false;
    p->signatureTime = static_cast<qint64>(signed_);
    // Appended after the signature time: the document's own dates.
    quint64 created = 0, printed = 0, saved = 0;
    if (!r.u64(&created) || !r.u64(&printed) || !r.u64(&saved)) return false;
    p->dateContentCreated = static_cast<qint64>(created);
    p->datePrinted = static_cast<qint64>(printed);
    p->dateSaved = static_cast<qint64>(saved);
    // Appended after them: an email's From and To, and its sent and received dates.
    QString *mail[] = {&p->from, &p->to};
    for (QString *t : mail) {
        quint32 len = 0;
        const char *bytes = nullptr;
        if (!r.u32(&len)) return false;
        if (len == 0xFFFFFFFFu) continue;
        if (!r.take(len, &bytes)) return false;
        *t = QString::fromUtf8(bytes, static_cast<qsizetype>(len));
    }
    quint64 sent = 0, received = 0;
    if (!r.u64(&sent) || !r.u64(&received)) return false;
    p->dateSent = static_cast<qint64>(sent);
    p->dateReceived = static_cast<qint64>(received);
    if (!r.u8(&p->subtitleTracks) || !r.u8(&p->rating)) return false;
    return r.atEnd();
}

}  // namespace

bool decodeProps(const QByteArray &block, Props *p) { return readProps(block, p); }

bool Client::connectEtp(const EtpConnection &settings, std::shared_ptr<std::atomic_bool> cancelled, QString *error) {
    if (cancelled) cancelled->store(false);
    auto candidate = std::make_unique<EtpClient>(settings, std::move(cancelled));
    if (!candidate->open(error)) return false;
    m_etp = std::move(candidate);
    return true;
}

static QMutex g_heldLock;
static QWaitCondition g_heldOver;
static bool g_held = false;

void Client::setHeld(bool held) {
    QMutexLocker lock(&g_heldLock);
    g_held = held;
    if (!held) g_heldOver.wakeAll();
}

bool Client::held() {
    QMutexLocker lock(&g_heldLock);
    return g_held;
}

bool Client::connectNow(QString *error) {
    if (m_socket.state() == QLocalSocket::ConnectedState) return true;
    {
        QMutexLocker lock(&g_heldLock);
        while (g_held) {
            const bool unwanted = (m_unwanted && m_unwanted()) || (m_waiting && !m_waiting());
            if (!m_patient || unwanted || QThread::currentThread()->isInterruptionRequested()) {
                *error = unwanted ? QString::fromLatin1(CancelledError) : QStringLiteral("cannot reach the Everywhere service");
                return false;
            }
            g_heldOver.wait(&g_heldLock, 50);
        }
    }
    m_socket.abort();
    m_socket.connectToServer(m_path);
    if (!m_socket.waitForConnected(500)) {
        *error = QStringLiteral("cannot reach the Everywhere service at %1").arg(m_path);
        return false;
    }
    // The service keeps the limits per connection.
    m_limitsSent = 0;
    m_sortSent = 0;
    m_sortTold = 0;
    m_sortPropertyTold.clear();
    ++m_connections;
    if (m_progress) {
        // Ask for progress frames; a service that does not know the request answers with an error, which is fine.
        QByteArray ignored;
        QString ignoredError;
        QByteArray request(1, char(8));
        if (m_name) put(request, m_name);
        exchange(request, &ignored, &ignoredError);
    }
    if (const QByteArray dates = dateOrder(); !dates.isEmpty()) {
        QByteArray ignored;
        QString ignoredError;
        exchange(dates, &ignored, &ignoredError);
    }
    return true;
}

bool Client::flushState(const QString &socketPath, QString *error) {
    Client client(socketPath); QByteArray response;
    return client.call(QByteArray(1, char(17)), &response, error) && response == QByteArray(1, char(4));
}

bool Client::setRunRetention(const QString &socketPath, quint32 days, QString *error) {
    if (days > 36500) { *error = QStringLiteral("Run history retention exceeds 36500 days."); return false; }
    Client client(socketPath); QByteArray body(1, char(16)), response; put(body, days);
    return client.call(body, &response, error) && response == QByteArray(1, char(4));
}

void Client::rename(quint64 name) {
    m_name = name;
    if (m_socket.state() != QLocalSocket::ConnectedState) return;  // told when it connects
    QByteArray body(1, char(8)), response;
    put(body, name);
    QString error;
    call(body, &response, &error);
}

bool Client::cancelSearches(const QString &socketPath, QString *error, quint64 name) {
    QLocalSocket socket;
    if (!held()) socket.connectToServer(socketPath);
    if (!socket.waitForConnected(500)) {
        *error = QStringLiteral("cannot reach the Everywhere service");
        return false;
    }
    QByteArray frame;
    put(frame, quint32(name ? 9 : 1));
    frame.append(char(9));
    if (name) put(frame, name);
    if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(1000)) return false;
    // The answer says nothing we need; wait for it so the request has been handled when this returns.
    while (socket.bytesAvailable() < 5)
        if (!socket.waitForReadyRead(1000)) break;
    return true;
}

static bool askRescan(const QString &socketPath, const QByteArray &request, QString *error) {
    QLocalSocket socket;
    if (!Client::held()) socket.connectToServer(socketPath);
    if (!socket.waitForConnected(500)) {
        *error = QStringLiteral("cannot reach the Everywhere service");
        return false;
    }
    QByteArray frame;
    put(frame, static_cast<quint32>(request.size()));
    frame.append(request);
    if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(1000)) {
        *error = QStringLiteral("could not ask for a rescan");
        return false;
    }
    while (socket.bytesAvailable() < 5)
        if (!socket.waitForReadyRead(3000)) {
            *error = QStringLiteral("the Everywhere service did not answer");
            return false;
        }
    const QByteArray answer = socket.readAll();
    if (answer.size() >= 5 && answer[4] == char(4)) return true;
    // An error answer: a length, the tag, then the text.
    *error = QString::fromUtf8(answer.mid(5)).trimmed();
    if (error->isEmpty()) *error = QStringLiteral("the Everywhere service refused (it may be older than this program)");
    return false;
}

bool Client::rescan(const QString &socketPath, QString *error) { return askRescan(socketPath, QByteArray(1, char(12)), error); }

bool Client::rescanMount(const QString &socketPath, const QByteArray &mountPoint, QString *error) {
    QByteArray request;
    request.append(char(15));
    put(request, static_cast<quint32>(mountPoint.size()));
    request.append(mountPoint);
    return askRescan(socketPath, request, error);
}

bool Client::setRunCount(const QString &socketPath, const QByteArray &path, quint32 count, QString *error) {
    QLocalSocket socket;
    if (!held()) socket.connectToServer(socketPath);
    if (!socket.waitForConnected(500)) {
        *error = QStringLiteral("cannot reach the Everywhere service");
        return false;
    }
    QByteArray body;
    body.append(char(11));
    put(body, static_cast<quint32>(path.size()));
    body += path;
    put(body, count);
    QByteArray frame;
    put(frame, static_cast<quint32>(body.size()));
    frame += body;
    if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(2000)) {
        *error = QStringLiteral("could not send the run count");
        return false;
    }
    while (socket.bytesAvailable() < 5)
        if (!socket.waitForReadyRead(3000)) {
            *error = QStringLiteral("the Everywhere service did not answer");
            return false;
        }
    const QByteArray answer = socket.readAll();
    if (answer.size() >= 5 && answer[4] != char(4)) {
        *error = QStringLiteral("the Everywhere service refused the run count (it may be older than this program)");
        return false;
    }
    return true;
}

int Client::importRuns(const QString &socketPath, const QList<RunItem> &items, QString *error) {
    QLocalSocket socket;
    if (!held()) socket.connectToServer(socketPath);
    if (!socket.waitForConnected(500)) {
        *error = QStringLiteral("cannot reach the Everywhere service");
        return 0;
    }
    int sent = 0;
    qsizetype at = 0;
    while (at < items.size()) {
        // A frame holds at most 64 KiB and 500 items.
        QByteArray body;
        body.append(char(10));
        qsizetype end = at;
        QByteArray list;
        quint32 count = 0;
        while (end < items.size() && count < 500 && list.size() + items[end].path.size() + 16 < 60000) {
            put(list, static_cast<quint32>(items[end].path.size()));
            list += items[end].path;
            put(list, items[end].count);
            put(list, static_cast<quint64>(items[end].filetime));
            ++end;
            ++count;
        }
        if (count == 0) {
            ++at;  // one path too long for a frame: skipped
            continue;
        }
        put(body, count);
        body += list;
        QByteArray frame;
        put(frame, static_cast<quint32>(body.size()));
        frame += body;
        if (socket.write(frame) != frame.size() || !socket.waitForBytesWritten(2000)) {
            *error = QStringLiteral("could not send the history");
            return sent;
        }
        // The answer is five bytes: a length and the tag of Done (4) or Error (3).
        while (socket.bytesAvailable() < 5)
            if (!socket.waitForReadyRead(3000)) {
                *error = QStringLiteral("the Everywhere service did not answer");
                return sent;
            }
        const QByteArray answer = socket.readAll();
        if (answer.size() >= 5 && answer[4] != char(4)) {
            *error = QStringLiteral("the Everywhere service refused the history (it may be older than this program)");
            return sent;
        }
        sent += static_cast<int>(count);
        at = end;
    }
    return sent;
}

void Client::setMatchOptions(quint8 options) { g_matchOptions = options; }

quint64 Client::packSortOptions(bool mix, const QList<QPair<quint8, bool>> &then) {
    quint64 packed = mix ? 1 : 0;
    const int n = static_cast<int>(qMin<qsizetype>(then.size(), 2));
    packed |= quint64(n) << 8;
    for (int i = 0; i < n; ++i) packed |= (quint64(then[i].first) | (then[i].second ? 0x100u : 0u)) << (16 + 16 * i);
    return packed;
}

void Client::setSortOptions(bool mix, const QList<QPair<quint8, bool>> &then) {
    const quint64 packed = packSortOptions(mix, then);
    if (g_sortOptions.exchange(packed) != packed) ++g_sortVersion;
}

void Client::setSortProperty(const QString &name) {
    {
        QMutexLocker lock(&g_sortPropertyLock);
        if (g_sortProperty == name) return;
        g_sortProperty = name;
    }
    ++g_sortVersion;
}

void Client::setLimits(quint32 budgetMb, quint32 seconds, quint32 fileMb, quint32 patternMb) {
    const quint32 limits[] = {budgetMb, seconds, fileMb, patternMb};
    bool other = g_limitsVersion == 0;
    for (int i = 0; i < 4; ++i) other = g_limits[i].exchange(limits[i]) != limits[i] || other;
    if (other) ++g_limitsVersion;
}

bool Client::exchange(const QByteArray &body, QByteArray *response, QString *error) {
    QByteArray frame;
    put(frame, static_cast<quint32>(body.size()));
    frame += body;
    if (m_socket.write(frame) != frame.size() || !m_socket.waitForBytesWritten(2000)) {
        m_socket.abort();
        return false;
    }
    return exchangeRead(response, error);
}

// The next frame that is not a progress frame: those come before the answer to a slow search, and are passed on.
bool Client::exchangeRead(QByteArray *response, QString *error) {
    for (;;) {
        QByteArray length;
        if (!readExact(&length, 4, error, m_slow)) {
            m_socket.abort();
            return false;
        }
        const quint32 size = qFromLittleEndian<quint32>(length.constData());
        if (size > MaxResponse) {
            m_socket.abort();
            *error = QStringLiteral("the Everywhere service sent a reply that is too large");
            m_tooLarge = true;
            return false;
        }
        if (!readExact(response, size, error)) {
            m_socket.abort();
            return false;
        }
        if (response->isEmpty() || (*response)[0] != char(6)) return true;
        if (response->size() == 18 && m_progress) {
            Reader r{*response};
            quint8 tag = 0, phase = 0;
            quint64 done = 0, total = 0;
            if (r.u8(&tag) && r.u8(&phase) && r.u64(&done) && r.u64(&total)) m_progress(done, total, phase);
        }
    }
}

bool Client::readExact(QByteArray *out, qint64 count, QString *error, bool slow) {
    bool hurried = false;
    QDeadlineTimer until(slow ? slowAnswer : quickAnswer);
    QElapsedTimer told;
    while (m_socket.bytesAvailable() < count) {
        if (m_unwanted && (!told.isValid() || told.hasExpired(100)) && m_unwanted()) {
            QString ignored;
            cancelSearches(m_path, &ignored, m_name);
            told.start();
        }
        // A request that is cancelled meanwhile is not waited for as long.
        if (slow && !hurried && m_hurry) {
            hurried = true;
            until.setRemainingTime(quickAnswer);
        }
        if (m_waiting && !m_waiting()) {
            m_gaveUp = true;
            *error = QString::fromLatin1(CancelledError);
            return false;
        }
        if (m_socket.waitForReadyRead(static_cast<int>(qBound(qint64(0), until.remainingTime(), qint64(m_waiting || m_unwanted ? 50 : 200))))) {
            until.setRemainingTime(slow && !hurried ? slowAnswer : quickAnswer);
            continue;
        }
        if (m_socket.bytesAvailable() >= count) break;
        const bool late = until.hasExpired();
        if (late || m_socket.state() != QLocalSocket::ConnectedState) {
            m_gaveUp = late;
            *error = QStringLiteral("the Everywhere service did not answer");
            return false;
        }
    }
    *out = m_socket.read(count);
    return out->size() == count;
}

bool Client::call(const QByteArray &body, QByteArray *response, QString *error) {
    if (m_etp) { *error = QStringLiteral("This operation is unavailable for a read-only ETP index."); return false; }
    m_tooLarge = m_gaveUp = false;
    // Hashes and other values of files, and what changed in a list.
    const bool slow = body.startsWith(char(4)) || body.startsWith(char(19)) || body.startsWith(char(18)) || (body.startsWith(char(1)) && !m_progress);
    if (slow) m_hurry = false;
    // A service that was restarted leaves a dead connection behind: try once more on a new one.
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!connectNow(error)) return false;
        const quint32 version = g_limitsVersion.load();
        if (version != 0 && version != m_limitsSent) {
            QByteArray limits, ignored;
            limits.append(char(5));
            for (const auto &v : g_limits) put(limits, v.load());
            if (!exchange(limits, &ignored, error)) {
                if (m_tooLarge || m_gaveUp) return false;
                continue;
            }
            m_limitsSent = version;
        }
        const quint32 sortVersion = g_sortVersion.load();
        const quint64 packed = m_sortOverride != NoSortOverride ? m_sortOverride : g_sortOptions.load();
        const QString sortProperty = m_ownSortProperty.isNull() ? [] { QMutexLocker lock(&g_sortPropertyLock); return g_sortProperty; }() : m_ownSortProperty;
        if ((sortVersion != 0 && sortVersion != m_sortSent) || packed != m_sortTold || sortProperty != m_sortPropertyTold) {
            const int n = static_cast<int>((packed >> 8) & 0xff);
            QByteArray options, ignored;
            options.append(char(13));
            options.append(char(packed & 1));
            options.append(char(n));
            for (int i = 0; i < n; ++i) {
                const quint64 k = packed >> (16 + 16 * i);
                options.append(char(k & 0xff));
                options.append(char((k >> 8) & 1));
            }
            if (!exchange(options, &ignored, error)) {
                if (m_tooLarge || m_gaveUp) return false;
                continue;
            }
            const QByteArray property = QByteArray(1, char(20)) + sortProperty.toUtf8();
            if (!exchange(property, &ignored, error)) {
                if (m_tooLarge || m_gaveUp) return false;
                continue;
            }
            m_sortSent = sortVersion;
            m_sortTold = packed;
            m_sortPropertyTold = sortProperty;
        }
        m_slow = slow;
        const bool answered = exchange(body, response, error);
        m_slow = false;
        if (answered) return true;
        if (m_tooLarge || m_gaveUp) return false;
    }
    if (error->isEmpty()) *error = QStringLiteral("lost the connection to the Everywhere service");
    return false;
}

// A count, then that many inclusive ranges of positions.
static bool readRanges(Reader &r, Ranges *out) {
    quint32 count = 0;
    if (!r.u32(&count)) return false;
    out->clear();
    // Each range takes eight bytes, so the size of the reply bounds how many there can be.
    out->reserve(qMin<qsizetype>(count, (r.data.size() - r.at) / 8));
    for (quint32 i = 0; i < count; ++i) {
        quint32 first = 0, last = 0;
        if (!r.u32(&first) || !r.u32(&last)) return false;
        out->append({first, last});
    }
    return true;
}

// A count, then that many rows (proto.rs `put_rows`).
static bool readRows(Reader &r, QVector<Row> *out) {
    quint32 count = 0;
    if (!r.u32(&count)) return false;
    out->clear();
    // Each row takes at least 61 bytes, so the size of the reply bounds how many there can be.
    out->reserve(qMin<qsizetype>(count, (r.data.size() - r.at) / 61));
    for (quint32 i = 0; i < count; ++i) {
        Row row;
        quint32 length = 0;
        const char *bytes = nullptr;
        quint64 mtime = 0, created = 0, accessed = 0, changed = 0, recent = 0;
        quint32 propsLength = 0;
        if (!r.u8(&row.flags) || !r.u64(&row.size) || !r.u64(&mtime) || !r.u64(&created) || !r.u64(&accessed) ||
            !r.u64(&changed) || !r.u64(&recent) || !r.u32(&row.attrs) || !r.u32(&propsLength))
            return false;
        if (propsLength != 0xFFFFFFFFu) {
            const char *block = nullptr;
            if (!r.take(propsLength, &block) || !readProps(QByteArray::fromRawData(block, propsLength), &row.props)) return false;
            row.hasProps = true;
        }
        if (!r.u32(&length) || !r.take(length, &bytes)) return false;
        row.mtime = static_cast<qint64>(mtime);
        row.created = static_cast<qint64>(created);
        row.accessed = static_cast<qint64>(accessed);
        row.changed = static_cast<qint64>(changed);
        row.recent = static_cast<qint64>(recent);
        row.path = QByteArray(bytes, static_cast<qsizetype>(length));
        out->append(std::move(row));
    }
    return true;
}

bool Client::search(const QString &query, quint8 flags, quint8 sort, qint32 utcOffset, quint32 offset,
                    quint32 limit, Results *out, QString *error) {
    QString expanded;
    if (!SearchLists::expand(query, &expanded, error)) return false;
    if (m_etp) {
        if ((m_sortOverride != NoSortOverride ? m_sortOverride : g_sortOptions.load()) != 0) { *error = QStringLiteral("Advanced or mixed sorting is unavailable over ETP."); return false; }
        const quint8 options = m_matchOverride.load() >= 0 ? static_cast<quint8>(m_matchOverride.load()) : g_matchOptions.load();
        QString modifiers;
        const char *names[] = {"diacritics:", "prefix:", "suffix:", "nopunc:", "nows:"};
        for (int bit = 0; bit < 5; ++bit) if (options & (1 << bit)) modifiers += QString::fromLatin1(names[bit]);
        if (!modifiers.isEmpty()) expanded = QLatin1Char('<') + modifiers + expanded + QLatin1Char('>');
        return m_etp->search(expanded, flags, sort, offset, limit, out, error);
    }
    QByteArray body;
    body.append(char(1));
    body.append(char(flags));
    body.append(char(sort));
    body.append(char(m_matchOverride.load() >= 0 ? static_cast<quint8>(m_matchOverride.load()) : g_matchOptions.load()));
    put(body, static_cast<quint32>(utcOffset));
    put(body, offset);
    put(body, limit);
    body += expanded.toUtf8();

    QByteArray response;
    if (!call(body, &response, error)) return false;
    Reader r{response};
    quint8 tag = 0;
    if (!r.u8(&tag)) {
        *error = QStringLiteral("empty reply");
        return false;
    }
    if (tag == 3) {
        *error = QString::fromUtf8(response.mid(1));
        return false;
    }
    if (tag != 1 || !r.u64(&out->total) || !r.u64(&out->version)) {
        *error = QStringLiteral("unexpected reply");
        return false;
    }
    if (out->total > MaxTotal || !readRanges(r, &out->selection) || !wellFormed(out->selection, out->total) || !readRows(r, &out->rows) || !r.atEnd()) {
        *error = QStringLiteral("damaged reply");
        return false;
    }
    return true;
}

bool Client::update(Update *out, QString *error) {
    if (m_etp) {
        *error = QStringLiteral("not available over ETP");
        return false;
    }
    QByteArray response;
    if (!call(QByteArray(1, char(18)), &response, error)) return false;
    Reader r{response};
    quint8 tag = 0;
    if (!r.u8(&tag) || tag == 3) {
        *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("empty reply");
        return false;
    }
    if (tag != 8 || !r.u64(&out->total) || out->total > MaxTotal || !r.u64(&out->version) || !readRanges(r, &out->removed) ||
        !readRanges(r, &out->inserted) || !readRanges(r, &out->updated) || !readRows(r, &out->rows) || !r.atEnd()) {
        *error = QStringLiteral("damaged reply");
        return false;
    }
    return true;
}

bool Client::setSelection(const Ranges &ranges, QString *error) {
    QByteArray body;
    body.append(char(3));
    put(body, static_cast<quint32>(ranges.size()));
    for (const auto &range : ranges) {
        put(body, range.first);
        put(body, range.second);
    }
    QByteArray response;
    if (!call(body, &response, error)) return false;
    if (response.size() != 1 || response[0] != char(4)) {
        *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("unexpected reply");
        return false;
    }
    return true;
}

bool Client::ran(const Ranges &ranges, QString *error) {
    QByteArray body;
    body.append(char(6));
    put(body, static_cast<quint32>(ranges.size()));
    for (const auto &range : ranges) {
        put(body, range.first);
        put(body, range.second);
    }
    QByteArray response;
    if (!call(body, &response, error)) return false;
    if (response.size() != 1 || response[0] != char(4)) {
        *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("unexpected reply");
        return false;
    }
    return true;
}

bool Client::fileList(quint8 step, const QByteArray &data, QString *error) {
    QByteArray body;
    body.append(char(7));
    body.append(char(step));
    body.append(data);
    QByteArray response;
    if (!call(body, &response, error)) return false;
    if (response.size() != 1 || response[0] != char(4)) {
        *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("unexpected reply");
        return false;
    }
    return true;
}

bool Client::runs(QList<RunEntry> *out, QString *error) {
    out->clear();
    quint32 total = 0;
    int answers = 0;
    do {
        if (++answers > 1000) {  // five million files: more than a history can have, so it does not end
            *error = QStringLiteral("unexpected reply");
            return false;
        }
        QByteArray body(1, char(22)), response;
        put(body, static_cast<quint32>(out->size()));
        put(body, quint32(5000));
        if (!call(body, &response, error)) return false;
        Reader r{response};
        quint8 tag = 0;
        quint32 count = 0;
        if (!r.u8(&tag) || tag == 3) {
            *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("empty reply");
            return false;
        }
        if (tag != 9 || !r.u32(&total) || !r.u32(&count)) {
            *error = QStringLiteral("unexpected reply");
            return false;
        }
        if (!count) break;  // some were forgotten meanwhile
        for (quint32 i = 0; i < count; ++i) {
            RunEntry e;
            quint64 date = 0;
            quint8 found = 0;
            quint32 len = 0;
            const char *bytes = nullptr;
            if (!r.u32(&e.count) || !r.u64(&date) || !r.u8(&found) || !r.u32(&len) || !r.take(len, &bytes)) {
                *error = QStringLiteral("unexpected reply");
                return false;
            }
            e.filetime = static_cast<qint64>(date);
            e.found = found;
            e.path = QByteArray(bytes, static_cast<qsizetype>(len));
            out->append(e);
        }
    } while (static_cast<quint32>(out->size()) < total);
    return true;
}

bool Client::journal(quint8 action, const QString &query, quint64 before, quint32 limit, QList<JournalEntry> *out, QString *error) {
    QByteArray body;
    body.append(char(14));
    body.append(char(action));
    put(body, before);
    put(body, limit);
    body.append(query.toUtf8());
    QByteArray response;
    if (!call(body, &response, error)) return false;
    Reader r{response};
    quint8 tag = 0;
    quint32 count = 0;
    if (!r.u8(&tag) || tag == 3) {
        *error = response.startsWith(char(3)) ? QString::fromUtf8(response.mid(1)) : QStringLiteral("empty reply");
        return false;
    }
    if (tag != 7 || !r.u32(&count)) {
        *error = QStringLiteral("unexpected reply");
        return false;
    }
    out->clear();
    for (quint32 i = 0; i < count; ++i) {
        JournalEntry e;
        quint64 time = 0;
        quint32 len = 0;
        const char *bytes = nullptr;
        quint32 oldLen = 0;
        const char *oldBytes = nullptr;
        if (!r.u64(&e.id) || !r.u64(&time) || !r.u8(&e.action) || !r.u32(&len) || !r.take(len, &bytes) || !r.u32(&oldLen) || !r.take(oldLen, &oldBytes)) {
            *error = QStringLiteral("unexpected reply");
            return false;
        }
        e.filetime = static_cast<qint64>(time);
        e.path = QByteArray(bytes, static_cast<qsizetype>(len));
        e.old = QByteArray(oldBytes, static_cast<qsizetype>(oldLen));
        out->append(e);
    }
    return true;
}

bool Client::propertyValues(const QString &name, quint32 offset, quint32 limit, QVector<QByteArray> *out, QString *error) {
    QByteArray body(1, char(19));
    put(body, offset);
    put(body, limit);
    body.append(name.toUtf8());
    return valuesCall(body, out, error);
}

bool Client::columnValues(quint8 algo, const QString &property, quint32 offset, quint32 count, QVector<QByteArray> *out, QString *error) {
    constexpr quint32 Most = 256;  // MAX_HASH_ROWS
    out->clear();
    while (static_cast<quint32>(out->size()) < count) {
        const quint32 have = static_cast<quint32>(out->size()), limit = qMin(Most, count - have);
        QVector<QByteArray> values;
        const bool ok = property.isEmpty() ? hashes(algo, offset + have, limit, &values, error) : propertyValues(property, offset + have, limit, &values, error);
        if (!ok && *error == QLatin1String(NotAllReadError)) continue;
        if (!ok) return false;
        *out += values;
        if (static_cast<quint32>(values.size()) < limit) break;
    }
    return true;
}

bool Client::hint(const QString &query, QVector<QByteArray> *out, QString *error) {
    if (m_etp) return false;
    return valuesCall(QByteArray(1, char(23)) + query.toUtf8(), out, error);
}

bool Client::hashes(quint8 algo, quint32 offset, quint32 limit, QVector<QByteArray> *out, QString *error) {
    QByteArray body;
    body.append(char(4));
    body.append(char(algo));
    put(body, offset);
    put(body, limit);
    return valuesCall(body, out, error);
}

bool Client::valuesCall(const QByteArray &body, QVector<QByteArray> *out, QString *error) {
    QByteArray response;
    if (!call(body, &response, error)) return false;
    Reader r{response};
    quint8 tag = 0;
    if (!r.u8(&tag)) {
        *error = QStringLiteral("empty reply");
        return false;
    }
    if (tag == 3) {
        *error = QString::fromUtf8(response.mid(1));
        return false;
    }
    quint32 count = 0;
    if (tag != 5 || !r.u32(&count)) {
        *error = QStringLiteral("unexpected reply");
        return false;
    }
    out->clear();
    out->reserve(qMin<qsizetype>(count, response.size()));
    for (quint32 i = 0; i < count; ++i) {
        quint8 length = 0;
        const char *bytes = nullptr;
        if (!r.u8(&length) || !r.take(length, &bytes)) {
            *error = QStringLiteral("damaged reply");
            return false;
        }
        out->append(QByteArray(bytes, length));
    }
    if (!r.atEnd()) {
        *error = QStringLiteral("damaged reply");
        return false;
    }
    return true;
}

bool Client::status(quint64 *entries, quint64 *version, QString *error) {
    if (m_etp) { *entries = m_etp->total(); *version = m_etp->version(); return true; }
    QByteArray response;
    if (!call(QByteArray(1, char(2)), &response, error)) return false;
    Reader r{response};
    quint8 tag = 0;
    if (!r.u8(&tag) || tag != 2 || !r.u64(entries) || !r.u64(version) || !r.atEnd()) {
        *error = QStringLiteral("unexpected reply");
        return false;
    }
    return true;
}

}  // namespace ev
