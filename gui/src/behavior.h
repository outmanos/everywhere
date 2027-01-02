// Small pieces of window behavior that are worth testing on their own: which part of a name matched the search,
// the window title from its format, the launcher that starts the program at login, and dates in Everything's format.
#pragma once
#include "marks.h"

#include <functional>
#include <QColor>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QStyledItemDelegate>

class QAbstractItemView;

namespace Behavior {

// Whether a search names a modifier as a word of its own (outside quotes): "menu-separator:" in a filter's search.
// Dashes and case do not count, as in the search syntax ("menuseparator", "Menu-Separator").
bool hasModifier(const QString &query, const QString &name);
// The window title for `format`: $s search, $t the name, $o results, $x selected, $z their size, $x?{text} text when $x
// is not empty, $$ a dollar. Unknown $ letters are left as written.
QString formatTitle(const QString &format, const QMap<QChar, QString> &values);
// Whether a launch with -startup (at sign-in) keeps the window hidden: only when the tray icon is there to bring it back.
bool startsHidden(bool startup, bool trayIcon, bool runInBackground, bool trayAvailable);
// Adds (on) or removes (off) the launcher `everywhere.desktop` in `autostartDir` that runs `command`. False if it could not be written.
bool setAutostart(const QString &autostartDir, const QString &command, bool on);
#ifdef Q_OS_WIN
// Adds (on) or removes (off) the value `name` that runs `command` at sign-in, under the registry key `key` (the user's
// Run key in use). False if the registry refused.
bool setRunEntry(const QString &key, const QString &name, const QString &command, bool on);
// The command line that starts this program quietly at sign-in.
QString signInCommand(const QString &executable);
#endif
// Adds (on) or removes (off) a launcher `everywhere.desktop` in `dir`, for the applications menu or the desktop.
bool setLauncher(const QString &dir, const QString &command, bool on);
// A FILETIME in local time, in Everything's date format letters: d dd ddd dddd, M MM MMM MMMM, y yy yyyy, gg (era),
// h hh (12 hours), H HH (24 hours), m mm, s ss, t tt (A, AM), SSS to SSSSSSS (fractions of a second, to the 100 ns
// tick); 'text' as it is. Empty for 0.
QString formatDate(qint64 fileTime, const QString &format);
// How the system writes a short date, and with the time; years have four digits. For QLocale().toString.
QString systemDateFormat();
QString systemDateTimeFormat(bool seconds = false);
// A length as Everything's duration_format writes it: d h m s are what the larger unit leaves, padded to their number; [h] is all of it; SSS thousandths.
QString formatDuration(quint64 ms, const QString &format);

using Step = std::function<bool(const QString &, qint64, qint64)>;
// The result of pasting files into a folder.
struct PasteResult {
    int done = 0;
    QStringList skipped;  // what was left alone and why, one line each
    QList<QPair<QString, QString>> made;  // (from, to) for each item that was copied or moved, for undo
};
// Copies (or, with `move`, moves) the files and folders in `sources` into `folder`. Nothing is overwritten:
// an item whose name is taken there, or that is the folder itself or holds it, is skipped.
// `next` is called before each and ends it by returning false; `step` as in `Files::Transfer`.
PasteResult pasteInto(const QString &folder, const QStringList &sources, bool move, const std::function<bool()> &next = {}, const Step &step = {});
// The clipboard Paste: on Windows the shell does the copy, so a name taken in the same folder becomes
// Windows' own " - Copy", then " - Copy (2)", exactly as Explorer names it (translated by Windows).
PasteResult pasteClipboardInto(const QString &folder, const QStringList &sources, bool move, const std::function<bool()> &next = {}, const Step &step = {});

// The first ten of a list, and how many more there are: a message about thousands of files fits no screen.
QString few(const QStringList &list, const QString &between = QStringLiteral(", "));

// Click policy and selection/name presentation shared by detailed and thumbnail views.
// `selection`, made lighter as far as needed to stand out from a dark `background`.
QColor visibleSelection(QColor selection, const QColor &background);
void configureResultView(QAbstractItemView *view, int clickMode, int underlineMode, bool fullRow, bool rowMouseover = false);
bool singleClickEnabled(const QAbstractItemView *view);
void prepareResultOption(QStyleOptionViewItem *option);
class ResultDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QRect contentRect(QStyleOptionViewItem option, const QModelIndex &index, bool icon) const;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;
};

// Find Duplicates: the line above a row that starts a new group (ResultModel::DupeStartRole).
void drawDupeLine(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index);

// Draws a name with the parts that matched the search in bold.
class HighlightDelegate : public ResultDelegate {
public:
    using ResultDelegate::ResultDelegate;
    void setMarks(const QList<Marks::Mark> &marks) { m_marks = marks; }
    void setEnabled(bool on) { m_enabled = on; }
    bool enabled() const { return m_enabled; }
    // The text of the Find bar, drawn on a background wherever it is in a name (empty: none).
    void setFind(const QString &text, bool matchCase, bool matchDiacritics, bool wholeWords = false) {
        m_find = text;
        m_findWords = wholeWords;
        m_findCase = matchCase;
        m_findDiacritics = matchDiacritics;
    }
    // How the matched words look: text color, background, and bold (-1: bold, as before; 0 normal; 1 bold).
    void setTermStyle(const QColor &fg, const QColor &bg, int bold) {
        m_termFg = fg;
        m_termBg = bg;
        m_termBold = bold;
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    // For tests: whether the last name painted with highlighted words had to end in an ellipsis.
    bool lastHighlightCut() const { return m_lastCut; }

private:
    void paintText(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const;
    mutable bool m_lastCut = false;
    QList<Marks::Mark> m_marks;
    QString m_find;
    bool m_findCase = false, m_findDiacritics = false, m_findWords = false;
    bool m_enabled = true;
    QColor m_termFg, m_termBg;
    int m_termBold = -1;
};

}  // namespace Behavior
