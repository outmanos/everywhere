// Everything's command line switches that change the index lists (-add-folder, -folders, -add-filelist, -filelists,
// -add-network-index, -network-indexes, -add-exclude-folder, -exclude-folders, -enable-auto-index-fat-volumes,
// -disable-auto-index-fat-volumes, -add-volume, -volumes, -no-auto-index, -choose-volumes) and the USN journal ones.
// The volume switches make the indexed volumes an explicit list of `volume` lines and turn automatic inclusion off. On Windows they change the backend's everywhered.conf
// as the Options pages do; the window then restarts the backend, which reads it when it starts.
#pragma once

#include <QString>
#include <QStringList>

namespace IndexSwitches {

// Whether `name` is a switch that changes a list in everywhered.conf.
bool changesConfig(const QString &name);
// Changes the config for that switch and its value. False with a reason when the value is wrong or the file cannot be
// written; `changed` says whether the file had to change.
bool apply(const QString &name, const QString &value, bool *changed, QString *error);
// -create-usn-journal "X: MAX DELTA" (bytes) and -delete-usn-journal "X:": the elevated backend command
// (`--usn-journal X: enable MAXKB DELTAKB` or `disable`) and the `usn` line kept for the NTFS page. Empty with a reason
// when the value is wrong.
QStringList usnCommand(const QString &name, const QString &value, QString *error);
bool rememberUsn(const QString &name, const QString &value, QString *error);

}  // namespace IndexSwitches
