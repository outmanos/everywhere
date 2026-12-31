#pragma once

// The host functions of the plug-in host beyond the basic set in pluginhost.cpp (#99): strings and buffers, files,
// Winsock, dialog controls, INI text and the `db_*` index functions, which go to the window's backend over its pipe.
// They follow `everything_plugin.h` in voidtools' MIT plug-in sources; names are those a plug-in asks for.

#include <QString>

#include <functional>
#include <map>
#include <string>

#include <windows.h>

namespace Plugins::Api {
// `settingsFolder` is where Everywhere's settings are (the plug-ins' "app data"); `socket` is the backend's pipe name.
void start(const QString &settingsFolder, const QString &socket, DWORD mainThread);
void add(std::map<std::string, void *> &table);
// The window a plug-in's page takes for the Options window: enabling its item 1001 (Apply) calls `applyEnabled`.
void setOptionsWindow(HWND options, std::function<void()> applyEnabled);
void stop();
}  // namespace Plugins::Api
