#pragma once
#include <QString>
#include <QPoint>
#include <functional>
class QWidget;
namespace Tooltips {
struct Profile { int initial = 500, reshow = 100, duration = 32767; };
struct Preferences {
    bool options = true, results = true;
    int initial = 0, reshow = 0, duration = 0, resultInitial = 0, detailedInitial = 0;
    bool detailed = true;
    QString fontFamily = {};
    int fontPixels = 0, maxResultWidth = 0;
    QString borderColor = {};
    QString borderDarkColor = {};
    QString backgroundColor = {};
    QString backgroundDarkColor = {};
    QString foregroundColor = {};
    QString foregroundDarkColor = {};
    int theme = 0;
};
void configure(Preferences preferences);
bool detailedAt(int mode, bool thumbnails, bool icon, bool text, bool nameColumn);
// Plain text; timing follows the observed native tooltip registrations.
void set(QWidget *widget, const QString &text, const QString &key = {}, int nativeControlId = 0, Profile profile = {});
// The position is local to widget. An empty result suppresses the popup.
void dynamic(QWidget *widget, std::function<QString(const QPoint &)> text, const QString &key, Profile profile = {});
// What a tooltip Qt shows by itself is given: Qt would read a text that looks like HTML as HTML.
QString plain(const QString &text);
void dismiss(QWidget *widget);
// What the widget shows may have changed: its tooltip says the new, and one that is waited for still comes in time.
void refresh(QWidget *widget);
// Where a long path may go on in the next line: after a separator, and not between a drive and its folders.
QString breakable(const QString &text);
void option(QWidget *widget, const QString &key);
}
