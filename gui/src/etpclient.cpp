#include "etpclient.h"
#include "protocol.h"
#include <QElapsedTimer>
#include <QUrl>
#include <limits>

EtpClient::EtpClient(EtpConnection settings, std::shared_ptr<std::atomic_bool> cancelled)
    : m_settings(std::move(settings)), m_cancelled(std::move(cancelled)) {}

bool EtpClient::reply(QStringList *lines, QString *error) {
    QElapsedTimer timer; timer.start();
    lines->clear(); QByteArray first; qsizetype bytes = 0;
    for (;;) {
        if (m_cancelled && m_cancelled->load()) { m_socket.abort(); *error = QStringLiteral("cancelled"); return false; }
        if (!m_socket.canReadLine()) {
            if (m_socket.bytesAvailable() > (1 << 20) || timer.elapsed() > 15000 || m_socket.state() != QAbstractSocket::ConnectedState) {
                m_socket.abort(); *error = QStringLiteral("ETP response was incomplete, oversized or timed out."); return false;
            }
            m_socket.waitForReadyRead(100); continue;
        }
        QByteArray line = m_socket.readLine((1 << 20) + 1); bytes += line.size();
        if (!line.endsWith('\n') || bytes > (16 << 20) || lines->size() > 100000) { m_socket.abort(); *error = QStringLiteral("ETP response exceeds its bounds."); return false; }
        if (line.endsWith('\n')) line.chop(1);
        if (line.endsWith('\r')) line.chop(1);
        if (first.isEmpty()) {
            if (line.size() < 4 || line[0] < '1' || line[0] > '5' || line[1] < '0' || line[1] > '9' || line[2] < '0' || line[2] > '9' || (line[3] != '-' && line[3] != ' ')) { m_socket.abort(); *error = QStringLiteral("Invalid ETP response."); return false; }
            first = line.first(3);
            if (line[3] == ' ') { if (first[0] >= '4') { *error = QStringLiteral("ETP server rejected the request (%1).").arg(QString::fromLatin1(first)); return false; } lines->append(QString::fromUtf8(line)); return true; }
        } else if (line.startsWith(first + ' ')) {
            if (first[0] >= '4') { *error = QStringLiteral("ETP server rejected the request (%1).").arg(QString::fromLatin1(first)); return false; }
            return true;
        }
        lines->append(QString::fromUtf8(line));
    }
}
bool EtpClient::command(const QString &text, QStringList *lines, QString *error) {
    if (text.contains(QLatin1Char('\r')) || text.contains(QLatin1Char('\n')) || text.contains(QChar::Null) || text.toUtf8().size() > (1 << 20)) { *error = QStringLiteral("Invalid or oversized ETP command."); return false; }
    const QByteArray bytes = text.toUtf8() + "\r\n";
    if (m_socket.write(bytes) != bytes.size() || (m_socket.bytesToWrite() > 0 && !m_socket.waitForBytesWritten(5000))) { *error = QStringLiteral("Could not send the ETP request."); m_socket.abort(); return false; }
    return reply(lines, error);
}
bool EtpClient::open(QString *error) {
    if (m_socket.state() == QAbstractSocket::ConnectedState) return true;
    m_socket.abort(); m_socket.setReadBufferSize(2 << 20);
    m_socket.connectToHost(m_settings.host, m_settings.port);
    if (!m_socket.waitForConnected(5000)) { *error = QStringLiteral("Cannot connect to the ETP server."); return false; }
    QStringList lines;
    if (!reply(&lines, error)) return false;
    const QString user = m_settings.user.isEmpty() ? QStringLiteral("anonymous") : m_settings.user;
    if (!command(QStringLiteral("USER ") + user, &lines, error)) return false;
    if (!lines.isEmpty() && lines.first().startsWith(QLatin1String("331")) && !command(QStringLiteral("PASS ") + m_settings.password, &lines, error)) return false;
    if (lines.isEmpty() || !lines.first().startsWith(QLatin1String("230"))) { m_socket.abort(); *error = QStringLiteral("ETP login did not complete."); return false; }
    if (!command(QStringLiteral("SITE EVERYTHING PATH_COLUMN 1"), &lines, error)) return false;
    return true;
}
bool EtpClient::search(const QString &query, quint8 flags, quint8 sort, quint32 offset, quint32 limit, ev::Results *out, QString *error) {
    if (m_cancelled) m_cancelled->store(false);
    if (!open(error)) return false;
    static const QMap<quint8, QString> sorts = {{ev::SortName, QStringLiteral("NAME")}, {ev::SortPath, QStringLiteral("PATH")}, {ev::SortSize, QStringLiteral("SIZE")}, {ev::SortModified, QStringLiteral("DATE_MODIFIED")}, {ev::SortExtension, QStringLiteral("EXTENSION")}, {ev::SortCreated, QStringLiteral("DATE_CREATED")}, {ev::SortAttributes, QStringLiteral("ATTRIBUTES")}};
    if (!sorts.contains(sort)) { *error = QStringLiteral("This sort property is unavailable over ETP."); return false; }
    QStringList lines;
    const QList<QPair<QString, QString>> settings = {
        {QStringLiteral("SEARCH"), query}, {QStringLiteral("CASE"), QString::number(bool(flags & ev::MatchCase))},
        {QStringLiteral("WHOLE_WORD"), QString::number(bool(flags & ev::WholeWord))}, {QStringLiteral("PATH"), QString::number(bool(flags & ev::MatchPath))}, {QStringLiteral("REGEX"), QString::number(bool(flags & ev::Regex))},
        {QStringLiteral("SORT"), sorts.value(sort) + (flags & ev::Descending ? QStringLiteral("_DESCENDING") : QStringLiteral("_ASCENDING"))},
        {QStringLiteral("OFFSET"), QString::number(offset)}, {QStringLiteral("COUNT"), QString::number(limit)},
        {QStringLiteral("PATH_COLUMN"), QStringLiteral("1")}, {QStringLiteral("SIZE_COLUMN"), QStringLiteral("1")}, {QStringLiteral("ATTRIBUTES_COLUMN"), QStringLiteral("1")},
        {QStringLiteral("DATE_CREATED_COLUMN"), QStringLiteral("1")}, {QStringLiteral("DATE_MODIFIED_COLUMN"), QStringLiteral("1")}};
    for (const auto &setting : settings) if (!command(QStringLiteral("SITE EVERYTHING ") + setting.first + QLatin1Char(' ') + setting.second, &lines, error)) return false;
    if (!command(QStringLiteral("SITE EVERYTHING QUERY"), &lines, error)) return false;
    ev::Results result; ev::Row row; QByteArray parent; bool total = false;
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1String("200-"))) continue;
        const qsizetype space = line.indexOf(QLatin1Char(' '), 1);
        if (!line.startsWith(QLatin1Char(' ')) || space < 0) { *error = QStringLiteral("Invalid ETP result record."); return false; }
        const QString key = line.mid(1, space - 1), value = line.mid(space + 1); bool number = false;
        if (key == QLatin1String("RESULT_COUNT")) { result.total = value.toULongLong(&number); if (!number) { *error = QStringLiteral("Invalid numeric ETP result."); return false; } total = true; }
        else if (key == QLatin1String("PATH")) parent = value.toUtf8();
        else if (key == QLatin1String("SIZE")) { row.size = value.toULongLong(&number); if (!number) { *error = QStringLiteral("Invalid numeric ETP result."); return false; } if (row.size == std::numeric_limits<quint64>::max()) row.size = 0; }
        else if (key == QLatin1String("ATTRIBUTES")) { row.attrs = value.toUInt(&number); if (!number) { *error = QStringLiteral("Invalid numeric ETP result."); return false; } }
        else if (key == QLatin1String("DATE_CREATED") || key == QLatin1String("DATE_MODIFIED")) { const quint64 stamp = value.toULongLong(&number); if (!number || stamp > quint64(std::numeric_limits<qint64>::max())) { *error = QStringLiteral("Invalid ETP timestamp."); return false; } (key == QLatin1String("DATE_CREATED") ? row.created : row.mtime) = qint64(stamp); }
        else if (key == QLatin1String("FILE") || key == QLatin1String("FOLDER")) {
            QString path = QString::fromUtf8(parent); path.replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (!path.endsWith(QLatin1Char('/'))) path += QLatin1Char('/');
            path += value;
            QUrl url;
            const QString local = path.startsWith(QLatin1Char('/')) ? path.mid(1) : path;
            const bool drive = local.size() >= 2 && local[0].isLetter() && local[1] == QLatin1Char(':');
            if (m_settings.linkType == 1) {
                // Drive links: the path as the server has it, for a drive that is the same here (a mapped or shared one).
                url = QUrl::fromLocalFile(local);
            } else if ((m_settings.linkType == 2 || m_settings.linkType == 3) && drive) {
                // Share links: C:/a/b on the server is \\host\C\a\b, or \\host\C$\a\b for the administrative share.
                const QString share = local.left(1).toUpper() + (m_settings.linkType == 3 ? QStringLiteral("$") : QString());
                url = QUrl::fromLocalFile(QStringLiteral("//%1/%2%3").arg(m_settings.host, share, local.mid(2)));
            } else {
                url.setScheme(QStringLiteral("ftp")); url.setHost(m_settings.host); url.setPort(m_settings.port); url.setPath(path.startsWith(QLatin1Char('/')) ? path : QLatin1Char('/') + path);
            }
            row.path = url.toEncoded(); row.remoteUrl = row.path; row.flags = key == QLatin1String("FOLDER") ? ev::FlagDir : 0;
            result.rows << row; row = {}; parent.clear();
            if (result.rows.size() > limit) { *error = QStringLiteral("ETP server exceeded the requested row count."); return false; }
        } else { *error = QStringLiteral("Unsupported ETP result field: %1").arg(key); return false; }
    }
    if (!total || result.total > ev::MaxTotal || (!result.rows.isEmpty() && result.total < quint64(offset) + quint64(result.rows.size()))) { *error = QStringLiteral("ETP response has no valid result count."); return false; }
    // The server makes the search anew for each page. Another number of results is another list: its rows are at other places.
    if ((flags & ev::Fresh) || result.total != m_total) ++m_version;
    m_total = result.total; result.version = m_version; *out = std::move(result); return true;
}
