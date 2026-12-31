#pragma once
#include <QString>
#include <functional>
class QMainWindow;
namespace MenuStatus {
QString description(const QString &caption, const QString &context = {});
void install(QMainWindow *window, std::function<bool()> enabled);
}
