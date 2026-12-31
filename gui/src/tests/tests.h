#pragma once

#include <QString>

// The checks behind --selftest and --windowtest; each returns the process exit status (0: all passed). Built only by the rc profile.
// selfTest checks the GUI's pieces against a running service, without a window. windowTest drives the window as a user has it.
int selfTest(const QString &socket);
int windowTest(const QString &socket);
// randomTest uses the window by chance for `how` ("SECONDS,SEED"), in the container of tools/window-random.sh only. With a
// folder after them (",FOLDER", an empty one the service indexes) it changes files there and compares the list with a new search.
int randomTest(const QString &socket, const QString &how);
// rubbishTest gives the window damaged and made up answers and files for `how` ("SECONDS,SEED[,ask|import|window]"), in the container of
// tools/window-rubbish.sh only.
int rubbishTest(const QString &how);
int transferTest(const QString &how, const QStringList &paths);
