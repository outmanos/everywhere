#pragma once

#include <QDockWidget>

class QAbstractItemView;
class QLabel;
class QToolButton;

// A sidebar of the window (Folders, Bookmarks, Filters): a flat title with a close button. Dragged by its title it jumps to
// the other side of the window, or above or below another sidebar, while the button is held, as in Everything; it never
// becomes a window of its own.
class Sidebar : public QDockWidget {
public:
    explicit Sidebar(const QString &name, QWidget *parent);
    // The rows of a sidebar's list are as far apart as those of the results.
    static void spaceRows(QAbstractItemView *list);
    void setTitle(const QString &title, const QString &close);  // in the language of the window

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void moveTo(const QPoint &global);
    QLabel *m_title;
    QToolButton *m_close;
    QPoint m_pressed;
    bool m_held = false, m_moving = false;
};
