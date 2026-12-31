#include "updatecheck.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QStringList>
#include <QTimer>

namespace UpdateCheck {

namespace {
QList<int> parts(QString version) {
    version = version.trimmed();
    if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) version.remove(0, 1);
    // "1.2.3-rc1": the numbers before anything else.
    const int end = version.indexOf(QRegularExpression(QStringLiteral("[^0-9.]")));
    if (end >= 0) version.truncate(end);
    QList<int> out;
    for (const QString &part : version.split(QLatin1Char('.'), Qt::SkipEmptyParts)) out << part.toInt();
    return out;
}
}  // namespace

bool isNewer(const QString &candidate, const QString &current) {
    const QList<int> a = parts(candidate), b = parts(current);
    if (a.isEmpty()) return false;
    for (int i = 0; i < qMax(a.size(), b.size()); ++i) {
        const int x = a.value(i), y = b.value(i);
        if (x != y) return x > y;
    }
    return false;
}

QUrl latestReleaseUrl() {
    const QString test = qEnvironmentVariable("EVERYWHERE_UPDATE_URL");
    return QUrl(test.isEmpty() ? QStringLiteral("https://api.github.com/repos/outmanos/everywhere/releases/latest") : test);
}

void check(QObject *context, const QString &current, std::function<void(const QString &newer)> done) {
    auto *network = new QNetworkAccessManager(context);
    QNetworkRequest request(latestReleaseUrl());
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Everywhere"));
    request.setTransferTimeout(10000);
    QNetworkReply *reply = network->get(request);
    QObject::connect(reply, &QNetworkReply::finished, context, [reply, network, current, done] {
        QString newer;
        if (reply->error() == QNetworkReply::NoError) {
            const QJsonObject release = QJsonDocument::fromJson(reply->read(1 << 20)).object();
            const QString tag = release.value(QStringLiteral("tag_name")).toString();
            if (!release.value(QStringLiteral("draft")).toBool() && !release.value(QStringLiteral("prerelease")).toBool() && isNewer(tag, current)) {
                newer = tag.startsWith(QLatin1Char('v'), Qt::CaseInsensitive) ? tag.mid(1) : tag;
            }
        }
        reply->deleteLater();
        network->deleteLater();
        done(newer);
    });
}

}  // namespace UpdateCheck
