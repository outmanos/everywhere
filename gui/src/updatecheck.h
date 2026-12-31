// Options > General "Check for updates on startup": the latest release of Everywhere's public repository on GitHub,
// compared with this version. Nothing is sent but the request; nothing is downloaded or installed.
#pragma once

#include <QString>
#include <QUrl>
#include <functional>

class QObject;

namespace UpdateCheck {

// Whether `candidate` is a later version than `current`: numbers compared part by part ("1.2.10" is later than "1.2.9"),
// a leading "v" ignored, a missing part 0. An empty or unreadable `current` is older than any release.
bool isNewer(const QString &candidate, const QString &current);
// The GitHub API address of the latest release (EVERYWHERE_UPDATE_URL instead, for a test).
QUrl latestReleaseUrl();
// Asks once, in the background; `done` gets the newer version, or an empty string when there is none or the answer could
// not be had (no network, no release yet). It runs on `context`'s thread and not after `context` is gone.
void check(QObject *context, const QString &current, std::function<void(const QString &newer)> done);

}  // namespace UpdateCheck
