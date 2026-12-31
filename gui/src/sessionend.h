#pragma once

// The end of the session, or of the program from outside (SIGTERM, SIGHUP, or SIGINT from a terminal): what is under way is
// cancelled as by its Cancel button, open dialogs are closed as by Escape, and the program exits as File > Exit does, so that
// files are whole and settings are saved. The same signal once more ends it at once.
class MainWindow;

namespace SessionEnd {
void follow(MainWindow *window);
}
