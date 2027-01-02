#pragma once
#include <QPoint>
#include <QPointer>
#include <QSplitter>
#include <QStringList>
#include <QTabBar>
#include <QWidget>
#include <functional>

class QMimeData;
class QLineEdit;
class QTableView;
class ResultModel;

// Where on a pane a dragged tab would land.
enum class DropZone { None, Center, Left, Right, Top, Bottom };

// The mime type of a tab being dragged between panes: "pane id,tab index,tabs in that pane".
extern const char *const kTabMime;

// A tab bar whose tabs can be dragged out of it, onto another pane (or an edge of one, to split it).
class PaneTabBar : public QTabBar {
    Q_OBJECT
public:
    explicit PaneTabBar(QWidget *parent = nullptr);
    void setPaneId(int id) { m_paneId = id; }
    int paneId() const { return m_paneId; }
    // The end of a drag that no pane and no tab row took: let go outside this window, the tab leaves it.
    void dragEnded(int tab, const QPoint &global, bool takenBack);
signals:
    // Activate an inactive pane only after the tab's input sequence has finished.
    void tabReleased(int index);
    // Let go at `global`; `grip` is where in the tab it was held.
    void tabDraggedOut(int index, const QPoint &global, const QPoint &grip);
protected:
    void tabInserted(int index) override;
    QSize tabSizeHint(int index) const override;
    QSize minimumTabSizeHint(int index) const override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    virtual void startPaneDrag(int index);
private:
    int m_paneId = 0;
    QPoint m_press;
    QPoint m_pressOffset;
    int m_pressTab = -1;
};

// The window of this program a dragged tab comes from, with its pane and its place there.
QWidget *draggedTabWindow(const QMimeData *mime, int *pane, int *tab);

// What fills a pane's area. It takes dropped tabs and shows where they would go.
class PaneSlot : public QWidget {
    Q_OBJECT
    friend class PaneSplitter;
public:
    explicit PaneSlot(int paneId, QWidget *parent = nullptr);
    int paneId() const { return m_paneId; }
    // Whether a zone takes the tab being dragged (from this pane, with this many tabs): the window decides, since it
    // knows the layout. A zone that is not taken falls back to the middle.
    using ZonePolicy = std::function<bool(DropZone zone, int sourcePane, int sourceTabs)>;
    void setZonePolicy(ZonePolicy policy) { m_policy = std::move(policy); }
    // The zone of a point of this pane, for a drag.
    DropZone zoneAt(const QPoint &at, int sourcePane = 0, int sourceTabs = 0) const;
signals:
    void tabDropped(int sourcePane, int sourceTab, DropZone zone);
protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
private:
    void showZone(DropZone zone);
    int m_paneId;
    ZonePolicy m_policy;
    QWidget *m_overlay = nullptr;
};

// Divider handles forward tab drops to the nearest pane instead of becoming dead strips.
class PaneSplitter : public QSplitter {
public:
    explicit PaneSplitter(Qt::Orientation orientation, QWidget *parent = nullptr);
protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
private:
    PaneSlot *targetAt(const QPoint &point) const;
    void clearTarget();
    QPointer<PaneSlot> m_dropTarget;
};

// A pane that is not the one being worked in: its tabs, the search of its current tab and the results of it, kept up to
// date by a list of its own. Clicking it makes it the working pane.
class MirrorPane : public QWidget {
    Q_OBJECT
public:
    MirrorPane(const QString &socketPath, int paneId, QWidget *parent = nullptr);
    PaneTabBar *tabs() const { return m_tabs; }
    QLineEdit *query() const { return m_query; }
    QTableView *view() const { return m_view; }
    ResultModel *model() const { return m_model; }
    // The tabs as they are now.
    void setTabs(const QStringList &titles, const QStringList &tips, int current);
    // The words of the pane, also those only a screen reader says, in the language of now.
    void retranslate();
signals:
    // A click on the pane (tab -1) or on one of its tabs.
    void activateRequested(int tab);
    void resultsActivateRequested();
    void tabCloseRequested(int tab);
    void tabMoved(int from, int to);
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
private:
    PaneTabBar *m_tabs;
    QLineEdit *m_query;
    QTableView *m_view;
    ResultModel *m_model;
    bool m_settingTabs = false;
    QPoint m_pressAt;
};
