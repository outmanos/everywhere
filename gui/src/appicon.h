#pragma once

#include <QIcon>

// The program's icon: the white tile suits a light theme, the blue gradient a dark one.
bool isDarkTheme();
QIcon appIcon(bool dark);
