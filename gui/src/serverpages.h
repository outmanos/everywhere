// Options > HTTP Server and Options > ETP/FTP Server: the servers built into Everywhere's backend, as Everything's plug-in
// pages show them. Their settings are lines of the backend's everywhered.conf (http-port, http-enabled, ...); on Windows
// the pages change them, elsewhere the service's file is shown and changed by its administrator.
#pragma once

#include <QString>

class QWidget;

namespace ServerPages {

QWidget *http();
QWidget *etp();
// Whether either page under root differs from the file, and saving them there (the file's other lines are kept). False
// with a reason when a setting cannot be used (an ETP server without a user and password, a path that is not full).
bool changed(QWidget *root);
bool apply(QWidget *root, QString *error);

}  // namespace ServerPages
