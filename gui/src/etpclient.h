#pragma once
#include <QTcpSocket>
#include <atomic>
#include <memory>
namespace ev { struct Results; }
struct EtpConnection {
    QString host, user, password;
    quint16 port = 21;
    // How results link to their files, as Everything's link types: 0 ftp://host/C:, 1 C: (the server's own paths),
    // 2 \\host\C (Windows shares named after the drive), 3 \\host\C$ (the administrative drive shares).
    int linkType = 0;
};
class EtpClient {
public:
    explicit EtpClient(EtpConnection settings, std::shared_ptr<std::atomic_bool> cancelled);
    bool open(QString *error);
    bool search(const QString &query, quint8 flags, quint8 sort, quint32 offset, quint32 limit, ev::Results *out, QString *error);
    quint64 total() const { return m_total; }
    quint64 version() const { return m_version; }
private:
    bool reply(QStringList *lines, QString *error);
    bool command(const QString &text, QStringList *lines, QString *error);
    EtpConnection m_settings;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    QTcpSocket m_socket;
    quint64 m_total = 0, m_version = 1;
};

Q_DECLARE_METATYPE(EtpConnection)
