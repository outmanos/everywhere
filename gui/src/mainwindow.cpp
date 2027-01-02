#include "slowreads.h"
#include "resultsaccessible.h"
#include "settingsfile.h"
#include "files.h"
#include "i18n.h"
#include "listselection.h"
#include "longaction.h"
#include "mainwindow.h"
#include "windowsstandalone.h"
#include "menustatus.h"
#include "splitview.h"
#include "titlebar.h"
#include "shellmenu.h"
#include <QPainter>
#include <QStatusTipEvent>
#include "tooltips.h"
#include "menuhints.h"

#include <QMimeDatabase>
#include <QtEndian>
#include <QFrame>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <climits>
#include <utility>

#include <QAction>
#include <QPaintEvent>
#include <QApplication>
#include <algorithm>
#include <QClipboard>
#include <QComboBox>
#include <QAbstractItemView>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionComboBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDockWidget>
#include <QFileSystemModel>
#include <QInputDialog>
#include <QTreeView>
#include <QSystemTrayIcon>
#include <QStandardPaths>
#include <QListWidget>
#include <QTreeWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QDropEvent>
#include <QMessageBox>
#include <QMimeData>
#include <QActionGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QTextBrowser>
#include <QFormLayout>
#include <QSpinBox>
#include <QProcess>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QProgressBar>
#include <QProgressDialog>
#include <QSaveFile>
#include <QTextStream>
#include <QHeaderView>
#include <QItemSelection>
#include <QRubberBand>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QScrollBar>
#include <QSplitter>
#include <QCompleter>
#include <QInputDialog>
#include <QStringListModel>
#include <QStyleHints>
#include <QTabBar>
#include <QToolButton>
#include <QStyleFactory>
#include "winstyle.h"
#include <QSet>
#include <QSettings>
#include <QStatusBar>
#include <QTableView>
#include <QListView>
#include <QStyledItemDelegate>
#include <QUrl>

#include "behavior.h"
#include "bookmarkeditor.h"
#include "choices.h"
#include "filtereditor.h"
#include "bookmarksdialog.h"
#include "look.h"
#include "advancedsearch.h"
#include "filtersdialog.h"
#include "toolsdialogs.h"
#include "indexpages.h"
#include "editdialogs.h"
#include "historydialog.h"
#include "importdialog.h"
#include "omissionsdialog.h"
#include "optionsdialog.h"
#include "previewpane.h"
#include "thumbnails.h"
#include "windowsclipboard.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QIconEngine>
#ifdef Q_OS_WIN
#include "glyphs.h"
#endif

#include "gridview.h"
#include "mainwindow_p.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <QWindow>
#include <QtMath>
#endif

namespace mainwindow_detail {


#ifdef Q_OS_WIN

// The glyphs above are used as they are, not the theme's: on Windows Qt answers `edit-find` and `edit-clear` with glyphs from a
// system icon font, drawn at whatever size the box gives them (they came out stretched), and the other names have none.
QIcon controlIcon(const QString &, ControlGlyph glyph, const QColor &color) {
    return Glyphs::icon(glyph, color);
}
#else
// Use the theme when it has the named action. Some platforms have no matching icon theme.
QIcon controlIcon(const QString &themeName, ControlGlyph glyph, const QColor &color) {
    if (const QIcon themed = QIcon::fromTheme(themeName); !themed.isNull()) return themed;
    QIcon icon;
    for (const int size : {16, 24, 32, 48}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (glyph) {
        case ControlGlyph::Search:
            painter.drawEllipse(QRectF(2.5, 2.5, 8, 8));
            painter.drawLine(QPointF(9.5, 9.5), QPointF(13.5, 13.5));
            break;
        case ControlGlyph::Clear:
            painter.drawLine(QPointF(4.5, 4.5), QPointF(11.5, 11.5));
            painter.drawLine(QPointF(4.5, 11.5), QPointF(11.5, 4.5));
            break;
        case ControlGlyph::History:
            painter.drawPolyline(QPolygonF({QPointF(4, 6), QPointF(8, 10), QPointF(12, 6)}));
            break;
        case ControlGlyph::Details:
            for (int y : {4, 8, 12}) {
                painter.drawPoint(QPointF(2.5, y));
                painter.drawLine(QPointF(5.5, y), QPointF(13.5, y));
            }
            break;
        case ControlGlyph::Thumbnails:
            for (int x : {2, 9})
                for (int y : {2, 9})
                    painter.drawRect(QRectF(x, y, 5, 5));
            break;
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}
#endif


// On Windows, with the menu bar showing, the search box sits as far below it as the menu text sits below the window's top edge; without it, the box keeps a margin of its own.
void fitTopMargin([[maybe_unused]] QMainWindow *window) {
#ifdef Q_OS_WIN
    // The menu bar's height follows its font (TitleMenuBar::fixedHeightFor). The integrated title bar keeps its own height.
    QMenuBar *bar = window->menuBar();
    const auto *title = dynamic_cast<TitleMenuBar *>(bar);
    if (!title || !title->integrated()) {
        bar->setFixedHeight(TitleMenuBar::fixedHeightFor(bar->fontMetrics()));
    } else {
        bar->setMinimumHeight(0);
        bar->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    if (QLayout *layout = window->findChild<QLayout *>(QStringLiteral("paneLayout"))) layout->setContentsMargins(4, window->menuBar()->isHidden() ? 4 : 0, 4, 0);
#endif
}

QString droppedPathSearch(const QMimeData *mime, int maximum) {
    const QList<QUrl> urls = mime->urls();
    if (urls.isEmpty()) return {};
    const bool parents = mime->data(QString::fromLatin1(ResultModel::SearchParentMime)) == "1";
    QStringList paths;
    int length = 0;
    for (const QUrl &url : urls) {
        if (!url.isLocalFile()) return {};
        QString path = Files::searched(Files::fromUrl(url));
        if (!QDir::isAbsolutePath(path)) return {};
        if (parents) path = QFileInfo(path).absolutePath();
        // A path from a drop has the slashes Qt gives it (forward ones, also on Windows): it is written as every other path is.
        path = (parents || (urls.size() == 1 && SlowReads::silent({path}).isEmpty() && QFileInfo(path).isDir())) ? ResultModel::displayFolder(path) : ResultModel::displayPath(path);
        path.replace(QLatin1Char('"'), QStringLiteral("&quot:"));
        const QString quoted = QLatin1Char('"') + path + QLatin1Char('"');
        if (parents && paths.contains(quoted)) continue;
        paths << quoted;
        length += paths.last().size() + 1;
        if (length + 9 > maximum) return {};
    }
    if (paths.size() == 1) return paths.first();
    return parents ? QLatin1Char('<') + paths.join(QStringLiteral(" | ")) + QLatin1Char('>') : QStringLiteral("filelist:") + paths.join(QLatin1Char(';'));
}

QString columnSearchProperty(int column) {
    if (column == ResultModel::Type) return {};
    if (column == ResultModel::Path) return QStringLiteral("location");
    if (column == ResultModel::BitRate) return QStringLiteral("audio-bit-rate");
    if (column == ResultModel::FileListFilename) return QStringLiteral("file-list-name");
    return ResultModel::columnTitle(column).toLower().replace(QLatin1Char(' '), QLatin1Char('-'));
}
QString duplicateProperty(int column) {
    switch (column) {
    case ResultModel::Name: return QStringLiteral("name");
    case ResultModel::Path: return QStringLiteral("path");
    case ResultModel::Size: return QStringLiteral("size");
    case ResultModel::Attributes: return QStringLiteral("attributes");
    case ResultModel::Extension: return QStringLiteral("extension");
    case ResultModel::Modified: return QStringLiteral("dm");
    case ResultModel::Created: return QStringLiteral("dc");
    case ResultModel::Accessed: return QStringLiteral("da");
    case ResultModel::Changed: return QStringLiteral("date-changed");
    case ResultModel::RecentlyChanged: return QStringLiteral("rc");
    case ResultModel::Md5: return QStringLiteral("md5");
    case ResultModel::Sha1: return QStringLiteral("sha1");
    case ResultModel::Sha256: return QStringLiteral("sha256");
    case ResultModel::Crc32: return QStringLiteral("crc32");
    default: return {};
    }
}
int duplicateColumn(const QString &property) {
    if (property.isEmpty()) return -1;
    for (int column = 0; column < ResultModel::ColumnCount; ++column) if (duplicateProperty(column) == property) return column;
    return -1;
}
// The property a dupe: typed in the search groups by, spelled as duplicateProperty spells it: the last dupe: that is not
// negated, with one property (dupe: alone is the name). Empty when there is none or it groups by several (#101).
QString typedDuplicateProperty(const QString &search) {
    QString found;
    QString token;
    bool quoted = false;
    const auto take = [&found](QString word) {
        if (word.startsWith(QLatin1Char('!'))) return;
        word.remove(QLatin1Char('"'));
        if (!word.startsWith(QStringLiteral("dupe:"), Qt::CaseInsensitive)) return;
        const QString value = word.mid(5).toLower().remove(QLatin1Char('-')).trimmed();
        if (value.contains(QLatin1Char(';'))) { found = QStringLiteral(";"); return; }
        static const QList<QPair<QStringList, QString>> names = {
            {{QString(), QStringLiteral("name")}, QStringLiteral("name")},
            {{QStringLiteral("size")}, QStringLiteral("size")},
            {{QStringLiteral("path")}, QStringLiteral("path")},
            {{QStringLiteral("ext"), QStringLiteral("extension")}, QStringLiteral("extension")},
            {{QStringLiteral("attrib"), QStringLiteral("attributes")}, QStringLiteral("attributes")},
            {{QStringLiteral("dm"), QStringLiteral("datemodified")}, QStringLiteral("dm")},
            {{QStringLiteral("dc"), QStringLiteral("datecreated")}, QStringLiteral("dc")},
            {{QStringLiteral("da"), QStringLiteral("dateaccessed")}, QStringLiteral("da")},
            {{QStringLiteral("datechanged")}, QStringLiteral("date-changed")},
            {{QStringLiteral("rc"), QStringLiteral("daterecentlychanged")}, QStringLiteral("rc")},
            {{QStringLiteral("md5")}, QStringLiteral("md5")},
            {{QStringLiteral("sha1")}, QStringLiteral("sha1")},
            {{QStringLiteral("sha256")}, QStringLiteral("sha256")},
            {{QStringLiteral("crc32"), QStringLiteral("crc")}, QStringLiteral("crc32")},
        };
        found = QStringLiteral(";");
        for (const auto &[spellings, property] : names) if (spellings.contains(value)) found = property;
    };
    for (const QChar c : search + QLatin1Char(' ')) {
        if (c == QLatin1Char('"')) quoted = !quoted;
        if (!quoted && (c.isSpace() || c == QLatin1Char('(') || c == QLatin1Char(')') || c == QLatin1Char('|'))) {
            if (!token.isEmpty()) take(token);
            token.clear();
        } else {
            token += c;
        }
    }
    return found == QStringLiteral(";") ? QString() : found;
}
bool validDuplicateProperty(const QString &property) {
    if (property.isEmpty()) return true;
    for (int column = 0; column < ResultModel::ColumnCount; ++column) if (duplicateProperty(column) == property) return true;
    return false;
}
class MenuBarAccess final : public QObject {
public:
    MenuBarAccess(QWidget *owner, QMenuBar *bar, QAction *visible) : QObject(owner), m_owner(owner), m_bar(bar), m_visible(visible) {
        qApp->installEventFilter(this);
        for (QAction *top : bar->actions()) if (QMenu *menu = top->menu())
            connect(menu, &QMenu::aboutToHide, this, [this] { deferHide(); });
    }
protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (!m_owner || !m_bar || !m_visible) return false;
        if (watched == m_bar && event->type() == QEvent::Hide) {
            m_temporary = m_alt = false;
            return false;
        }
        const auto type = event->type();
        if (type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ShortcutOverride &&
            type != QEvent::MouseButtonPress && type != QEvent::FocusOut && type != QEvent::WindowDeactivate) return false;
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget || widget->window() != m_owner) return false;
        if (m_visible->isChecked()) {
            m_temporary = m_alt = false;
            return false;
        }
        if (type == QEvent::FocusOut && watched == m_bar) deferHide();
        if (type == QEvent::WindowDeactivate && watched == m_owner) { m_alt = false; deferHide(); }
        if (type == QEvent::MouseButtonPress && m_temporary && widget != m_bar && !m_bar->isAncestorOf(widget) && !QApplication::activePopupWidget()) hide(false);
        if (type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ShortcutOverride) return false;
        auto *key = static_cast<QKeyEvent *>(event);
        if (type == QEvent::ShortcutOverride) {
            if (key->key() != Qt::Key_Alt) m_alt = false;
            if (key->modifiers() == Qt::AltModifier) for (QAction *top : m_bar->actions())
                if (top->isVisible() && top->isEnabled() && QKeySequence::mnemonic(top->text()) == QKeySequence(key->keyCombination())) {
                    m_alt = false;
                    reveal(false);
                    break;
                }
            return false;
        }
        if (type == QEvent::KeyPress) {
            if (key->key() == Qt::Key_Alt && !(key->modifiers() & ~Qt::AltModifier)) {
                if (!key->isAutoRepeat()) m_alt = true;
                return false;
            }
            m_alt = false;
            if (key->key() == Qt::Key_F10 && key->modifiers() == Qt::NoModifier) {
                if (m_temporary) hide(true); else reveal(true);
                return true;
            }
            if (key->key() == Qt::Key_Escape && m_temporary && !QApplication::activePopupWidget()) {
                hide(true);
                return true;
            }
        } else if (key->key() == Qt::Key_Alt && m_alt && !key->isAutoRepeat()) {
            m_alt = false;
            if (m_temporary) hide(true); else reveal(true);
            return true;
        }
        return false;
    }
private:
    void reveal(bool focus) {
        if (!m_temporary) m_previousFocus = QApplication::focusWidget();
        m_temporary = true;
        m_bar->show();
        if (focus) m_bar->setFocus(Qt::MenuBarFocusReason);
    }
    void hide(bool restore) {
        m_temporary = false;
        m_bar->hide();
        if (restore && m_previousFocus) m_previousFocus->setFocus(Qt::MenuBarFocusReason);
    }
    void deferHide() {
        QTimer::singleShot(0, this, [this] {
            if (m_bar && m_temporary && !m_bar->hasFocus() && !QApplication::activePopupWidget()) hide(false);
        });
    }
    QPointer<QWidget> m_owner, m_previousFocus;
    QPointer<QMenuBar> m_bar;
    QPointer<QAction> m_visible;
    bool m_temporary = false, m_alt = false;
};

#ifdef Q_OS_WIN
// The color of the status bar's dividers: the bar's own color a shade lighter in a dark theme and a shade darker in a light one (seen, but not
// loud). The style's own separator color was too close to the bar's to be made out.
QColor statusLineColor(const QPalette &palette) {
    const QColor bar = palette.color(QPalette::Window);
    const QColor toward = bar.lightness() < 128 ? QColor(Qt::white) : QColor(Qt::black);
    const qreal part = 0.2;
    return QColor::fromRgbF(bar.redF() * (1 - part) + toward.redF() * part, bar.greenF() * (1 - part) + toward.greenF() * part,
                            bar.blueF() * (1 - part) + toward.blueF() * part);
}

// A vertical line exactly one device pixel wide, whatever the screen's scale: at 125 percent one pixel of the program is 1.25 device pixels, so
// a line one pixel wide came out one or two pixels wide depending on where it stood.
void drawStatusLine(QPainter *painter, int x, int top, int height, const QColor &color) {
    const qreal ratio = painter->device()->devicePixelRatioF();
    painter->save();
    painter->setWorldTransform(QTransform::fromScale(1.0 / ratio, 1.0 / ratio), true);
    painter->fillRect(QRect(qRound(x * ratio), qRound(top * ratio), 1, qRound(height * ratio)), color);
    painter->restore();
}

// The divider between two cells of the status bar on Windows: a thin vertical line, the same length in every place (not as tall as
// the cell beside it), in a quiet color.
class StatusSeparator final : public QFrame {
public:
    StatusSeparator() {
        setObjectName(QStringLiteral("statusPaneSeparator"));
        setFixedSize(9, 18);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        drawStatusLine(&painter, width() / 2, 0, height(), statusLineColor(palette()));
    }
};

// The text at the left of the status bar. Its format has " | " between the parts ("$o items | Size: $s"), and those are drawn as the same divider the
// cells at the right have instead of a pipe character. The text itself (and so what the tests and the clipboard see) is unchanged.
class StatusText final : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *event) override {
        const QString whole = text();
        const QString bar = QStringLiteral(" | ");
        if (!whole.contains(bar)) {
            QLabel::paintEvent(event);
            return;
        }
        const QStringList parts = whole.split(bar);
        QPainter painter(this);
        painter.setFont(font());
        painter.setPen(palette().color(foregroundRole()));
        const QFontMetrics metrics(font());
        const QRect area = contentsRect();
        int x = area.left();
        const int gap = 9;
        for (int i = 0; i < parts.size(); ++i) {
            if (i > 0) {
                x += gap;
                drawStatusLine(&painter, x, area.top() + (area.height() - 18) / 2, 18, statusLineColor(palette()));
                x += 1 + gap;
            }
            painter.drawText(QRect(x, area.top(), area.right() - x + 1, area.height()), Qt::AlignLeft | Qt::AlignVCenter, parts[i]);
            x += metrics.horizontalAdvance(parts[i]);
            if (x > area.right()) break;
        }
    }
};
#endif

class StatusPaneDivider final : public QObject {
public:
    StatusPaneDivider(QWidget *pane, QFrame *divider) : QObject(pane), m_pane(pane), m_divider(divider) {
        pane->installEventFilter(this);
    }
protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (m_divider && (event->type() == QEvent::ShowToParent || event->type() == QEvent::HideToParent))
            m_divider->setVisible(!m_pane->isHidden());
        return false;
    }
private:
    QWidget *m_pane;
    QPointer<QFrame> m_divider;
};



}  // namespace mainwindow_detail
using namespace mainwindow_detail;

int MainWindow::gridLayouts() const { return static_cast<GridView *>(m_grid)->layouts; }
int MainWindow::gridDrags() const { return static_cast<GridView *>(m_grid)->drags; }
void MainWindow::setGridDryDrags(bool dry) { static_cast<GridView *>(m_grid)->dryDrags = dry; }

void MainWindow::focusResultList() { activeView()->setFocus(); }

QAbstractItemView *MainWindow::activeView() const {
    return m_grid && !m_grid->isHidden() ? static_cast<QAbstractItemView *>(m_grid) : static_cast<QAbstractItemView *>(m_view);
}

MainWindow::MainWindow(const QString &socketPath, QWidget *parent, bool secondary) : QMainWindow(parent), m_secondary(secondary) {
    setWindowTitle(QStringLiteral("Everywhere"));
    m_socketPath = socketPath;
    // The font Larger text and zoom start from: the system's, read once (a later window would read it with the text size already in it).
    static const QFont systemFont = [] {
        QFont font = QApplication::font();
#ifdef Q_OS_WIN
        // Everything's text at zoom 100 measures as large as Qt's system font one and a half points larger (9 to 10.5 at 125
        // percent: menu, headers and rows alike), so the window's 100 percent is that.
        font.setPointSizeF(font.pointSizeF() * 7 / 6);
#endif
        return font;
    }();
    m_baseFont = systemFont;
    m_options = Options::load();
    // The menu bar is the title bar too, when the option asks for it; it is set up in updateTitleBar once the menu exists.
    m_titleBar = new TitleMenuBar(this);
    // Select the surface format before showing the window. Either title bar mode can be selected while Options is open.
    if (m_titleBar->supportsThemedFrame()) setAttribute(Qt::WA_TranslucentBackground);
    setMenuBar(m_titleBar);
    connect(m_titleBar, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showTabMenu(m_tabs->currentIndex(), m_titleBar->mapToGlobal(pos));
    });
    m_grips = new ResizeGrips(this);
    m_mixFiles = AppSettings().value(QStringLiteral("mixFiles")).toBool();
    for (const QString &value : AppSettings().value(QStringLiteral("recentColumns")).toStringList()) {
        bool ok = false; const int column = value.toInt(&ok);
        if (ok && column > 0 && column < ResultModel::ColumnCount && !m_recentColumns.contains(column) && m_recentColumns.size() < ResultModel::ColumnCount) m_recentColumns.append(column);
    }
    m_model = new ResultModel(socketPath, this);
    applySortOptions();

    // Everything's filters: each one narrows the search to a kind of file.
    m_filter = new QComboBox;
    m_filter->setProperty("searchBox", true);  // as tall as the box it stands beside
    // As wide as the names of the filters need, also of those made later, up to what Everything gives them.
    m_filter->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_filter->setMaximumWidth(FilterBoxWidth);
#ifdef Q_OS_WIN
    // The list of a combo box is a separate popup and uses the application style; the native Windows
    // style's one is the old square list. The whole filter dropdown uses Qt's Windows 11 style for its
    // modern rounded native look, without changing anything else in the window.
    if (QStyle *modern = QStyleFactory::create(QStringLiteral("windows11"))) {
        modern->setParent(m_filter);
        m_filter->setStyle(modern);
    }
    m_filter->setFixedHeight(32);
    m_filter->installEventFilter(this);
    if (QAbstractItemView *view = m_filter->view()) {
        if (QWidget *container = view->window(); container && container != view) {
            if (QStyle *modern = QStyleFactory::create(QStringLiteral("windows11"))) {
                modern->setParent(container);
                container->setStyle(modern);
            }
        }
        if (QStyle *modern = QStyleFactory::create(QStringLiteral("windows11"))) {
            modern->setParent(view);
            view->setStyle(modern);
        }
    }
#endif
    rebuildFilters();

    m_search = new QLineEdit;
    m_search->setProperty("searchBox", true);
#ifdef Q_OS_WIN
    // The Windows 11 style draws the filter dropdown 1 unit inside its 32 at the top and the bottom, and the search box
    // 1 unit inside at the top only: at 31, top-aligned with the dropdown, their frames have the same top and bottom.
    m_search->setFixedHeight(31);
#endif
    m_search->setValidator(new PastedLines([this] { return m_options.pasteLines == 1; }, m_search));
    m_search->setPlaceholderText(I18n::text("Search"));
    m_search->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_search, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) { showSearchMenu(m_search->mapToGlobal(at)); });
    // The magnifier at the right of the box becomes an X while there is text, and clears it; the arrow after it opens the
    // history, as in E0 (Everything).
    m_searchHistoryArrow = m_search->addAction(QIcon(), QLineEdit::TrailingPosition);

    connect(m_searchHistoryArrow, &QAction::triggered, this, [this] {
        if (!std::exchange(m_historyArrowCloses, false)) showSearchHistory(true);
    });
    m_searchIcon = m_search->addAction(QIcon(), QLineEdit::TrailingPosition);
    m_searchIcon->setToolTip(QStringLiteral("Search"));
    connect(m_search, &QLineEdit::textChanged, this, [this] { updateSearchIcon(); });
    connect(m_searchIcon, &QAction::triggered, this, [this] {
        if (m_search->text().isEmpty()) return;  // the magnifier of an empty box is only an indicator
        m_search->clear();
        m_search->setFocus();
    });

    m_search->installEventFilter(this);
    // Searches that were run come back as suggestions.
    m_history = loadHistory();
    m_searchStats = loadSearchStats();
    pruneHistory();
    m_historyModel = new QStringListModel(m_history, this);
    m_completer = new QCompleter(m_historyModel, this);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setFilterMode(Qt::MatchContains);
    m_completer->popup()->installEventFilter(this);
    m_search->setCompleter(m_options.historySuggestionsAlways || !m_options.searchAsYouType ? m_completer : nullptr);
    refreshHistoryModel();
    for (QToolButton *button : m_search->findChildren<QToolButton *>()) {
        if (button->defaultAction() == m_searchHistoryArrow) {
            m_historyArrowButton = button;
            button->installEventFilter(this);
        }
        if (button->defaultAction() == m_searchIcon)
            Tooltips::set(button, m_searchIcon->toolTip(), QStringLiteral("search/icon"), 10069);
    }


    m_view = new ResultsAccessible::Table;
    ResultsAccessible::describe(m_view);
    m_view->setModel(m_model);
    {
        QItemSelectionModel *before = m_view->selectionModel();
        m_view->setSelectionModel(new ListSelection(m_model, m_view));
        delete before;
    }
    m_view->setItemDelegate(new Behavior::ResultDelegate(m_view));
    m_nameDelegate = new Behavior::HighlightDelegate(m_view);
    m_view->setItemDelegateForColumn(ResultModel::Name, m_nameDelegate);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Qt's own shift-click only reaches an anchor that is still on screen; ours reaches any row.
    m_view->viewport()->installEventFilter(this);
    m_view->viewport()->setMouseTracking(true);  // the item under the mouse is the "hot" item
    m_view->installEventFilter(this);
    m_view->setAlternatingRowColors(true);
    m_view->setShowGrid(false);
    m_view->setWordWrap(false);
    m_view->setTextElideMode(Qt::ElideMiddle);
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->verticalHeader()->hide();
    // Fixed row height: the view then never has to look at a row to know where the others are.
    m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_view->verticalHeader()->setDefaultSectionSize(RowHeight);
    QHeaderView *header = m_view->horizontalHeader();
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    header->setSortIndicator(m_sortColumn, m_sortOrder);
    header->setStretchLastSection(false);
    header->setHighlightSections(false);
    header->setSectionsMovable(true);
    connect(header, &QHeaderView::sectionMoved, this, [this] {
        // Dragged by the user: the order is kept as one chosen in the menu is.
        if (!m_showingColumns && !(m_filterTemp.active && m_filterTemp.columns)) keepColumns(shownColumns());
    });
    header->setMinimumSectionSize(1);
    for (auto [column, width] : {std::pair{ResultModel::Name, 320}, {ResultModel::Path, 480}, {ResultModel::Size, 90},
                                 {ResultModel::Modified, 140}, {ResultModel::Extension, 80}, {ResultModel::Created, 140},
                                 {ResultModel::Accessed, 140}, {ResultModel::Changed, 140}, {ResultModel::Attributes, 80},
                                 {ResultModel::Title, 220}, {ResultModel::Artist, 160}, {ResultModel::Album, 180},
                                 {ResultModel::Genre, 110}, {ResultModel::Track, 55}, {ResultModel::Year, 55},
                                 {ResultModel::Length, 70}, {ResultModel::BitRate, 90}, {ResultModel::Width, 60},
                                 {ResultModel::Height, 60}, {ResultModel::RecentlyChanged, 150}, {ResultModel::Md5, 260},
                                 {ResultModel::Sha1, 320}, {ResultModel::Sha256, 500}, {ResultModel::Crc32, 90}, {ResultModel::SizeOnDisk, 100},
                                 {ResultModel::FileId, 110}, {ResultModel::ParentFileId, 125}, {ResultModel::HardLinkCount, 120}, {ResultModel::RunCount, 90}, {ResultModel::DateRun, 150},
                                 {ResultModel::IsoSpeed, 80}, {ResultModel::FStop, 70}, {ResultModel::FocalLength, 90}, {ResultModel::ExposureTime, 100},
                                 {ResultModel::LensModel, 160}, {ResultModel::Latitude, 110}, {ResultModel::Longitude, 110}, {ResultModel::Altitude, 80},
                                 {ResultModel::VideoFormat, 90}, {ResultModel::FrameRate, 80}, {ResultModel::FrameCount, 90}, {ResultModel::VideoTrackCount, 110},
                                 {ResultModel::AudioTrackCount, 110}, {ResultModel::Authors, 140}, {ResultModel::LastAuthor, 120}, {ResultModel::Company, 120},
                                 {ResultModel::PageCount, 90}, {ResultModel::SlideCount, 90}, {ResultModel::WordCount, 90}, {ResultModel::LineCount, 90},
                                 {ResultModel::Orientation, 150}, {ResultModel::Subject, 140}, {ResultModel::Keywords, 140}, {ResultModel::Category, 110},
                                 {ResultModel::VideoBitrate, 100}, {ResultModel::Type, 140}, {ResultModel::FileListFilename, 160}})
        m_view->setColumnWidth(column, width);
    // The columns Everything starts with; the rest are added from the header's menu.
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(header, &QHeaderView::customContextMenuRequested, this, &MainWindow::showColumnMenu);

    auto *center = new QWidget;
    auto *layout = new QVBoxLayout(center);
    layout->setObjectName(QStringLiteral("paneLayout"));
    layout->setContentsMargins(4, 4, 4, 0);
#ifdef Q_OS_WIN
    // Windows: the tabs sit one pixel above the search box; the gap below the search box is made with a spacer.
    layout->setSpacing(1);
#else
    layout->setSpacing(4);
#endif
    // Tabs: each is a search of its own. The list below shows the current one.
    m_tabs = new PaneTabBar;
    m_tabs->setMovable(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setExpanding(true);
    m_tabs->setDrawBase(true);
    m_tabs->setElideMode(Qt::ElideRight);
    m_tabs->installEventFilter(this);
    m_newTab = new QToolButton;
    m_newTab->setToolTip(I18n::text("New tab (Ctrl+T)"));
    m_newTab->setAutoRaise(true);
#ifdef Q_OS_WIN
    // Windows: a plus drawn like the search box's icons, on a square with the room to click.
    m_newTab->setProperty("iconButton", true);
    m_newTab->setIconSize(QSize(20, 20));
    m_newTab->setFixedSize(24, 24);
    // It stands where a tab's close button does: 4 units below the top of a row as tall as a tab (30), which is the middle of what is drawn.
    auto *newTabHost = new QWidget;
    newTabHost->setFixedSize(24, 30);
    m_newTab->setParent(newTabHost);
    m_newTab->move(0, 4);
#else
    m_newTab->setText(QStringLiteral("+"));
#endif
    auto *tabRow = new QHBoxLayout;
    tabRow->setSpacing(2);
    tabRow->addWidget(m_tabs);
#ifdef Q_OS_WIN
    tabRow->addWidget(m_newTab->parentWidget());
#else
    tabRow->addWidget(m_newTab);
#endif
    m_tabSpace = new QWidget;
    m_tabSpace->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_tabSpace->installEventFilter(this);
    tabRow->addWidget(m_tabSpace, 1);
    layout->addLayout(tabRow);
    auto *bar = new QHBoxLayout;
    bar->setSpacing(4);
    bar->addWidget(m_search, 1);
    m_filter->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_filter, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) { showFilterMenu(m_filter->mapToGlobal(at)); });
    bar->addWidget(m_filter);  // the options move it (placeFilterBox); right of the search box, as in Everything
    m_bar = bar;
    layout->addLayout(bar);
#ifdef Q_OS_WIN
    layout->addSpacing(3);
#endif
    layout->addWidget(m_view, 1);
    m_grid = new GridView;
    ResultsAccessible::describe(m_grid);
    m_grid->setModel(m_model);
    m_grid->setSelectionModel(m_view->selectionModel());
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setMovement(QListView::Static);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setWrapping(true);
    m_grid->setUniformItemSizes(true);
    m_grid->setWordWrap(true);
    m_grid->setTextElideMode(Qt::ElideMiddle);
    m_grid->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_grid->setContextMenuPolicy(Qt::CustomContextMenu);
    m_grid->setModelColumn(ResultModel::Name);
    m_grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_grid->viewport()->installEventFilter(this);
    m_grid->viewport()->setMouseTracking(true);
    m_grid->installEventFilter(this);
    m_cells = new CellDelegate(m_grid);
    m_grid->setItemDelegate(m_cells);
    // Files can be dragged out of the list and dropped on a folder in it (or in the list of another pane).
    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_view), static_cast<QAbstractItemView *>(m_grid)}) {
        v->setDragEnabled(true);
        v->setAcceptDrops(true);
        v->viewport()->setAcceptDrops(true);  // which a list with items that stay in their places has turned off
        v->setDropIndicatorShown(true);
        v->setDragDropMode(QAbstractItemView::DragDrop);
        v->setDefaultDropAction(dragDropAction());
        v->setDragDropOverwriteMode(true);  // on a file up to its edges: there is nothing between two
    }
    connect(m_model, &ResultModel::filesDropped, this, &MainWindow::onFilesDropped);
    connect(m_model, &ResultModel::filesTaken, this, &MainWindow::onFilesTaken);
    Tooltips::dynamic(m_view->viewport(), [this](const QPoint &point) {
        m_view->viewport()->setProperty("tooltipDetailed", false);
        const QModelIndex index = m_view->indexAt(point);
        if (!index.isValid() || !m_model->loadedRow(index.row())) return QString();
        QStyleOptionViewItem option; option.initFrom(m_view); option.widget = m_view; option.rect = m_view->visualRect(index);
        option.decorationSize = m_view->iconSize();
        if (!option.decorationSize.isValid()) {
            const int extent = m_view->style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, m_view);
            option.decorationSize = QSize(extent, extent);
        }
        auto *delegate = dynamic_cast<Behavior::ResultDelegate *>(m_view->itemDelegateForIndex(index));
        const bool name = index.column() == ResultModel::Name;
        const bool icon = name && delegate && delegate->contentRect(option, index, true).contains(point);
        const bool text = name && delegate && delegate->contentRect(option, index, false).contains(point);
        if (Tooltips::detailedAt(m_options.detailedResultTooltips, false, icon, text, name)) {
            m_view->viewport()->setProperty("tooltipDetailed", true);
            return m_model->detailedToolTip(index.row(), ResultModel::tooltipColumns(shownColumns(), m_options.detailedTooltipProperties));
        }
        const bool clipped = m_view->itemDelegateForIndex(index)->sizeHint(option, index).width() > option.rect.width();
        // Keep Everywhere's existing full-path help when the cell fits.
        return m_model->data(index, clipped ? Qt::DisplayRole : Qt::ToolTipRole).toString();
    }, QStringLiteral("results/details"));
    Tooltips::dynamic(m_grid->viewport(), [this](const QPoint &point) {
        m_grid->viewport()->setProperty("tooltipDetailed", false);
        const QModelIndex index = m_grid->indexAt(point);
        if (!index.isValid()) return QString();
        const bool detailed = Tooltips::detailedAt(m_options.detailedResultTooltips, true, false, false, true);
        m_grid->viewport()->setProperty("tooltipDetailed", detailed);
        return detailed ? m_model->detailedToolTip(index.row(), ResultModel::tooltipColumns(shownColumns(), m_options.detailedTooltipProperties)) : m_model->data(index, Qt::DisplayRole).toString();
    }, QStringLiteral("results/thumbnails"), {400});  // as soon as in Everything
    const auto dismissResultTips = [this] { Tooltips::dismiss(m_view->viewport()); Tooltips::dismiss(m_grid->viewport()); };
    connect(m_model, &QAbstractItemModel::modelReset, this, dismissResultTips);
    // (Thumbnails come in and files change all the time.)
    connect(m_model, &QAbstractItemModel::dataChanged, this, [this] { Tooltips::refresh(m_view->viewport()); Tooltips::refresh(m_grid->viewport()); });
    connect(m_view->horizontalHeader(), &QHeaderView::sectionResized, this, dismissResultTips);
    for (QAbstractItemView *resultView : {static_cast<QAbstractItemView *>(m_view), static_cast<QAbstractItemView *>(m_grid)}) {
        connect(resultView->horizontalScrollBar(), &QScrollBar::valueChanged, this, dismissResultTips);
        connect(resultView->verticalScrollBar(), &QScrollBar::valueChanged, this, dismissResultTips);
    }
    m_grid->hide();
    layout->addWidget(m_grid, 1);
    m_findBar = new FindBar;
    m_findBar->hide();
    layout->addWidget(m_findBar);
    connect(m_findBar, &FindBar::changed, this, &MainWindow::onFindChanged);
    connect(m_findBar, &FindBar::step, this, [this](bool forward) { findStep(forward, false); });
    connect(m_findBar, &FindBar::closed, this, &MainWindow::hideFindBar);
    // The preview pane sits beside the list (or below it) and shows what is current.
    m_preview = new PreviewPane;
    m_split = new QSplitter(Qt::Horizontal);
    m_split->setChildrenCollapsible(false);
    setupPanes(center);
    m_split->addWidget(m_paneRoot);
    m_split->addWidget(m_preview);
    m_split->setStretchFactor(0, 3);
    m_split->setStretchFactor(1, 2);
    m_preview->hide();
    setCentralWidget(m_split);

#ifdef Q_OS_WIN
    m_count = new StatusText;
#else
    m_count = new QLabel;
#endif
    m_count->setProperty("statusFirst", true);
    m_timing = new QLabel;
    m_sizeLabel = new QLabel;
    m_sizeTimer.setSingleShot(true);
    m_sizeTimer.setInterval(120);
    connect(&m_sizeTimer, &QTimer::timeout, this, &MainWindow::updateSizeCell);
    statusBar()->addWidget(m_count, 1);
    auto addStatusCell = [this](QWidget *pane) {
#ifdef Q_OS_WIN
        auto *divider = new StatusSeparator;
#else
        auto *divider = new QFrame;
        divider->setObjectName(QStringLiteral("statusPaneSeparator"));
        divider->setFrameShape(QFrame::VLine);
        divider->setFrameShadow(QFrame::Sunken);
        divider->setFixedWidth(2);
#endif
        new StatusPaneDivider(pane, divider);
        statusBar()->addPermanentWidget(divider);
        statusBar()->addPermanentWidget(pane);
        divider->setVisible(!pane->isHidden());
    };
    // At the right, as in E0: the size of the selection (of all the results when nothing is selected), then the time.
    addStatusCell(m_sizeLabel);
    addStatusCell(m_timing);
    m_jumpTimer.setSingleShot(true);
    m_jumpTimer.setInterval(1500);
    connect(&m_jumpTimer, &QTimer::timeout, this, [this] { m_jump.clear(); });
    m_optionsLabel = new QLabel;
    addStatusCell(m_optionsLabel);
    // OMIT and TEMP OMIT are shown while result omissions are on; a double click turns them off (with Alt: organize).
    m_omitLabel = new QLabel(I18n::text("OMIT"));
    m_tempOmitLabel = new QLabel(I18n::text("TEMP OMIT"));
    for (QLabel *l : {m_omitLabel, m_tempOmitLabel}) {
        l->setToolTip(l == m_omitLabel ? QStringLiteral("Result omissions are on. Double-click to turn them off, Alt and double-click to organize.")
                                       : QStringLiteral("Temporary result omissions are on. Double-click to clear them."));
        l->installEventFilter(this);
        l->hide();
        addStatusCell(l);
    }
    m_omit = m_options.omitResultsOnStart;
    // "Loading..." while a search is out or the rows on screen have not arrived, as Everything says while it loads.
    m_loadingLabel = new QLabel(I18n::text("Loading..."));
    m_loadingLabel->hide();
    addStatusCell(m_loadingLabel);
    auto *drives = new QLabel;
    drives->setObjectName(QStringLiteral("drivesLabel"));
    drives->hide();
    addStatusCell(drives);
    connect(m_model, &ResultModel::drivesRead, drives, [drives](quint64 done, quint64 total) {
        if (total > 0) drives->setText(I18n::text("Indexing drives: %1 of %2").arg(done).arg(total));
        drives->setVisible(total > 0);
    });
    // A slow search shows "Querying..." and a progress bar; a double click on the bar cancels it. Not one of a moment: the
    // bar would come and go with every letter typed.
    m_progress = new QProgressBar;
    m_progress->setFixedSize(150, 14);
    m_progress->setTextVisible(false);
    m_progress->setStyleSheet(QStringLiteral("QProgressBar { border: 1px solid #555; background: #333; } QProgressBar::chunk { background: #00b02c; }"));
    m_progress->setToolTip(QStringLiteral("Double-click to cancel the search"));
    m_progress->installEventFilter(this);
    m_progress->hide();
    addStatusCell(m_progress);
    m_queryTimer.setSingleShot(true);
    m_queryTimer.setInterval(SlowSearchMs);
    connect(&m_queryTimer, &QTimer::timeout, this, [this] {
        if (m_model->isSearching() && !m_progress->isVisible()) onSearchProgress(0, 0, m_phase);
    });
    connect(m_model, &ResultModel::searchProgress, this, &MainWindow::onSearchProgress);
    connect(m_model, &ResultModel::totalSizeReady, this, [this](quint64 token, bool ok, quint64 bytes) {
        if (token != m_sizeToken) return;
        m_sizeLabel->setText(ok ? ResultModel::formatSizeAuto(bytes) : QString());
        m_sizeLabel->setToolTip(ok ? ResultModel::formatBytes(bytes) : QString());
        // The service may have been busy: ask again a little later, then ever less often.
        if (ok) m_sizeTries = 0;
        else
            QTimer::singleShot(500 << qMin(m_sizeTries++, 4), this, [this, token] {
                if (token == m_sizeToken) updateSizeCell();
            });
    });
    // The same two views as the View menu, at the right of the status bar.
    m_detailsButton = new QToolButton;
    m_detailsButton->setToolTip(I18n::text("Details"));
    m_thumbsButton = new QToolButton;
    updateControlIcons();
    m_thumbsButton->setToolTip(I18n::text("Thumbnails"));
#ifdef Q_OS_WIN
    // As in Everything, the two view buttons stand together after the time with no divider anywhere between them.
    auto *views = new QWidget;
    auto *viewsLayout = new QHBoxLayout(views);
    viewsLayout->setContentsMargins(0, 0, 0, 0);
    viewsLayout->setSpacing(0);
    for (QToolButton *b : {m_detailsButton, m_thumbsButton}) {
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setProperty("iconButton", true);
        b->setFixedSize(20, 20);
        viewsLayout->addWidget(b);
    }
    statusBar()->addPermanentWidget(views);
    // Qt's status bar puts 3 units above its items and 2 below; the text then stands further from the top edge than from the bottom one.
    // The bar starts 2 units higher, so the space above the text is the space below it.
    statusBar()->setContentsMargins(0, -2, 0, 0);
#else
    for (QToolButton *b : {m_detailsButton, m_thumbsButton}) {
        b->setCheckable(true);
        b->setAutoRaise(true);
        addStatusCell(b);
    }
#endif
    m_detailsButton->setChecked(true);
    connect(m_detailsButton, &QToolButton::clicked, this, [this] { setThumbnailSize(0); m_detailsButton->setChecked(m_options.thumbnailSize == 0); });
    connect(m_thumbsButton, &QToolButton::clicked, this, [this] { setThumbnailSize(m_options.thumbnailSize > 0 ? m_options.thumbnailSize : m_options.lastThumbnailSize); m_thumbsButton->setChecked(m_options.thumbnailSize > 0); });
    m_loadingTimer.setSingleShot(true);
    m_loadingTimer.setInterval(250);
    connect(&m_loadingTimer, &QTimer::timeout, this, [this] { m_loadingLabel->setVisible(m_model->isLoading() && !m_model->isSearching()); });
    m_lastScroll.start();
    m_lastScroll.invalidate();
    for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(m_view), static_cast<QAbstractItemView *>(m_grid)})
        connect(v->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { m_lastScroll.start(); });
    connect(m_model, &QAbstractItemModel::modelAboutToBeReset, this, [this] { m_scrollBeforeReset = activeView()->verticalScrollBar()->value(); });
    connect(m_model, &ResultModel::loadingChanged, this, [this](bool loading) {
        // Only when it takes a moment: a quick search must not flicker.
        if (loading) m_loadingTimer.start();
        else m_loadingLabel->hide();
        if (loading && m_model->isSearching()) m_queryTimer.start();
        if (!loading) hideProgress();
    });
    if (m_model->isLoading()) m_loadingTimer.start();

    // Menus. The shortcuts are Everything's.
    QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
    // The File menu in E0's order. What E1 had besides (Next and Previous Tab, Import Everything Settings, the
    // permanent delete) stays as commands or moved to another menu.
    auto keys = [](std::initializer_list<QKeySequence> list) { return QList<QKeySequence>(list); };
    QAction *newTabAction = file->addAction(QStringLiteral("New &Tab"), QKeySequence(Qt::CTRL | Qt::Key_T), this, [this] { newTab(); });
    Q_UNUSED(newTabAction);
    file->addAction(QStringLiteral("&New Window"), QKeySequence(Qt::CTRL | Qt::Key_N), this, &MainWindow::newWindow);
    // The same panes as this window, each with a fresh tab (Ctrl+N stays a plain window; either key can be changed).
    file->addAction(QStringLiteral("New Window with This &Layout"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_N), this, &MainWindow::newWindowWithLayout);
    m_openFileListAction = file->addAction(QStringLiteral("&Open File List..."), QKeySequence(Qt::CTRL | Qt::Key_O), this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Open File List"), QString(),
                                                          QStringLiteral("File lists (*.efu *.txt);;All files (*)"));
        if (!path.isEmpty()) openFileList(path);
    });
    m_recentListsMenu = file->addMenu(QStringLiteral("Recent File Lists"));
    connect(m_recentListsMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentFileLists);
    rebuildRecentFileLists();
    m_closeFileList = file->addAction(QStringLiteral("Close File List"), this, [this] { openFileList(QString()); });
    m_closeFileList->setEnabled(false);
    file->addAction(QStringLiteral("Close Win&dow"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W), this, &QWidget::close);
    QAction *closeTabAction = file->addAction(QStringLiteral("&Close Tab"), this, [this] { closeTab(m_currentTab); });
    closeTabAction->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::Key_W), QKeySequence(Qt::CTRL | Qt::Key_F4)}));
    file->addSeparator();
    file->addAction(QStringLiteral("&Export..."), QKeySequence(Qt::CTRL | Qt::Key_S), this, &MainWindow::exportDialog);
    file->addSeparator();
    QAction *openAction = file->addAction(QStringLiteral("&Open"), this, &MainWindow::openSelected);
    openAction->setShortcuts(keys({QKeySequence(Qt::Key_Return), QKeySequence(Qt::SHIFT | Qt::Key_Return)}));
    file->addAction(QStringLiteral("Open Path"), QKeySequence(Qt::CTRL | Qt::Key_Return), this, &MainWindow::openSelectedFolders);
    // Only with a folder selected, straight after Open Path.
    m_searchInAction = file->addAction(QStringLiteral("Search in Everywhere"), this, &MainWindow::searchInSelectedFolder);
    m_searchInAction->setIcon(QApplication::windowIcon().isNull() ? QIcon(QStringLiteral(":/icons/resources/light-16.png")) : QApplication::windowIcon());
    m_searchInAction->setIconVisibleInMenu(true);
    connect(this, &QWidget::windowIconChanged, m_searchInAction, &QAction::setIcon);
    m_searchInAction->setVisible(false);
    file->addSeparator();
    m_copyPropertyMenu = file->addMenu(QStringLiteral("Copy Property"));
    connect(m_copyPropertyMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildCopyProperty);
    file->addAction(QStringLiteral("Copy Full Path"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C), this, [this] { copySelected(false); });
    file->addSeparator();
    file->addAction(QStringLiteral("Set Run Count..."), this, &MainWindow::setRunCountDialog);
    file->addSeparator();
    file->addAction(QStringLiteral("Create &Shortcut"), this, &MainWindow::createShortcuts);
    file->addAction(QStringLiteral("&Delete"), QKeySequence(Qt::Key_Delete), this, [this] { deleteSelected(false); });
    // F2 renames in the result list only: in the search box it is Advanced Search (see keyscopes.inc).
    file->addAction(QStringLiteral("Rena&me"), QKeySequence(Qt::Key_F2), this, &MainWindow::renameSelected);
    file->addAction(QStringLiteral("P&roperties"), QKeySequence(Qt::ALT | Qt::Key_Return), this, &MainWindow::showProperties);
    file->addSeparator();
    file->addAction(QStringLiteral("Read Extended &Information"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E), this, &MainWindow::readExtendedInformation);
    file->addSeparator();
    QAction *exitAction = file->addAction(QStringLiteral("E&xit"), this, &MainWindow::exitProgram);
    exitAction->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Q), QKeySequence(Qt::CTRL | Qt::Key_Q)}));
    const QList<QAction *> selectedFileActions = file->actions().mid(file->actions().indexOf(openAction), file->actions().indexOf(exitAction) - file->actions().indexOf(openAction));
    auto updateFileSelection = [this, selectedFileActions] {
        const bool selected = hasSelection();
        for (QAction *action : selectedFileActions) {
            action->setVisible(selected);
            action->setEnabled(selected);
        }
        const QList<int> rows = selectedRowNumbers(1);
        const ev::Row *first = rows.isEmpty() ? nullptr : m_model->row(rows.first());
        m_searchInAction->setVisible(first && first->isDir());
    };
    connect(file, &QMenu::aboutToShow, this, updateFileSelection);
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this, updateFileSelection] { if (!m_rowsMoving) updateFileSelection(); });
    connect(this, &MainWindow::rowsMoved, this, updateFileSelection);
    updateFileSelection();
    // Commands without a place in E0's File menu.
    {
        QAction *next = new QAction(QStringLiteral("Next Tab"), this);
        connect(next, &QAction::triggered, this, [this] { setCurrentTab((m_currentTab + 1) % tabCount()); });
        next->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageDown)}));
        QAction *previous = new QAction(QStringLiteral("Previous Tab"), this);
        connect(previous, &QAction::triggered, this, [this] { setCurrentTab((m_currentTab + tabCount() - 1) % tabCount()); });
        previous->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), QKeySequence(Qt::CTRL | Qt::Key_PageUp)}));
        QAction *permanent = new QAction(QStringLiteral("Delete Permanently"), this);
        connect(permanent, &QAction::triggered, this, [this] { deleteSelected(true); });
        permanent->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Delete));
        for (QAction *a : {next, previous, permanent}) {
            addAction(a);
            m_hiddenFile.append(a);
        }
    }

    // The Edit menu in E0's order. Commands E1 had that are not in it (Copy Name, Context Menu, focusing the search
    // box, Find Previous) stay as commands with their keys.
    QMenu *edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    m_undoAction = edit->addAction(QStringLiteral("&Undo"), this, [this] {
        if (!undo()) setStatus(I18n::text("Nothing to undo"), false);
    });
    m_undoAction->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::Key_Z), QKeySequence(Qt::ALT | Qt::Key_Backspace)}));
    m_redoAction = edit->addAction(QStringLiteral("&Redo"), this, [this] {
        if (!redo()) setStatus(I18n::text("Nothing to redo"), false);
    });
    m_redoAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Y));
    edit->addAction(QStringLiteral("Undo Hist&ory..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), this, &MainWindow::showUndoHistory);
    updateUndoActions();
    edit->addSeparator();
    edit->addAction(QStringLiteral("Cu&t"), QKeySequence(Qt::CTRL | Qt::Key_X), this, &MainWindow::cutFilesToClipboard);
    QAction *copyAction = edit->addAction(QStringLiteral("&Copy"), this, &MainWindow::copyFilesToClipboard);
    copyAction->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::Key_C), QKeySequence(Qt::CTRL | Qt::Key_Insert)}));
    QAction *paste = edit->addAction(QStringLiteral("&Paste"), this, &MainWindow::pasteFiles);
    paste->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_V), QKeySequence(Qt::SHIFT | Qt::Key_Insert)});
    edit->addSeparator();
    edit->addAction(QStringLiteral("Cop&y to Folder..."), this, [this] { transferSelected(false); });
    edit->addAction(QStringLiteral("Mo&ve to Folder..."), this, [this] { transferSelected(true); });
    edit->addSeparator();
    edit->addAction(QStringLiteral("Select &All"), QKeySequence::SelectAll, this, [this] { activeView()->selectAll(); });
    edit->addAction(QStringLiteral("&Invert Selection"), this, &MainWindow::invertSelection);
    edit->addSeparator();
    edit->addAction(QStringLiteral("&Find..."), QKeySequence(Qt::CTRL | Qt::Key_F), this, &MainWindow::showFindBar);
    edit->addAction(QStringLiteral("Find &Next"), QKeySequence(Qt::Key_F3), this, [this] { findStep(true, false); });
    edit->addAction(QStringLiteral("&Go To..."), QKeySequence(Qt::CTRL | Qt::Key_G), this, &MainWindow::goToDialog);
    edit->addSeparator();
    QMenu *advanced = m_advancedMenu = edit->addMenu(QStringLiteral("Advanc&ed"));
    advanced->addAction(QStringLiteral("Advanced Copy to &Folder..."), this, [this] { advancedTransfer(false); });
    advanced->addAction(QStringLiteral("Advanced Mo&ve to Folder..."), this, [this] { advancedTransfer(true); });
    advanced->addAction(QStringLiteral("Advanced Rena&me..."), QKeySequence(Qt::SHIFT | Qt::Key_F2), this, &MainWindow::advancedRename);
    advanced->addSeparator();
    QAction *setFileTime = advanced->addAction(QStringLiteral("Set File &Time..."), this, &MainWindow::setFileTimeDialog);
    {
        QAction *copyName = new QAction(QStringLiteral("Copy Name"), this);
        connect(copyName, &QAction::triggered, this, [this] { copySelected(true); });
        QAction *contextMenu = new QAction(QStringLiteral("Context Menu"), this);
        contextMenu->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F10));
        connect(contextMenu, &QAction::triggered, this, &MainWindow::showContextMenuAtCurrent);
        QAction *findPrevious = new QAction(QStringLiteral("Find Previous"), this);
        findPrevious->setShortcut(QKeySequence(Qt::SHIFT | Qt::Key_F3));
        connect(findPrevious, &QAction::triggered, this, [this] { findStep(false, false); });
        for (QAction *a : {findPrevious}) {
            addAction(a);
            m_hiddenEdit.append(a);
        }
        addAction(contextMenu);
        m_hiddenGroups.append({QStringLiteral("Result List"), contextMenu});
        addAction(copyName);
        m_hiddenFile.append(copyName);
        makeExtraCommands();
    }
    QAction *suggest = edit->addAction(QStringLiteral("Search &Suggestions"), this, [this] { showSearchHistory(false); });
    suggest->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Space));
    edit->addAction(QStringLiteral("Search &History"), this, [this] { showSearchHistory(true); });
    // Alt+Up navigates folders outside the search edit. The scoped history command owns these keys there.
    edit->addAction(QStringLiteral("Clear Search Hi&story"), this, &MainWindow::clearSearchHistory);

    auto updateEditSelection = [this, edit, setFileTime, paste] {
        // The advanced dialogs open with nothing selected too, as in E0: to look after their presets.
        const bool selected = hasSelection();
        const QSet<QString> needsSelection = {QStringLiteral("Cut"), QStringLiteral("Copy"), QStringLiteral("Copy to Folder..."), QStringLiteral("Move to Folder...")};
        for (QAction *action : edit->actions()) {
            QString source = action->property("everywhereSourceText").toString();
            if (source.isEmpty()) source = action->text();
            if (needsSelection.contains(source.remove(QLatin1Char('&')))) action->setEnabled(selected);
        }
        setFileTime->setEnabled(selected);
        // Asking Windows for the clipboard can take long (the program that filled it answers): not at every selection.
        if (m_clipboardChanged) {
            m_clipboardChanged = false;
            m_clipboardFiles = false;
            const QMimeData *mime = QApplication::clipboard()->mimeData();
            if (mime) for (const QUrl &url : mime->urls()) if (url.isLocalFile()) { m_clipboardFiles = true; break; }
        }
        const bool compatible = m_clipboardFiles;
        bool destination = false;
        const QList<int> rows = selectedRowNumbers(1);
        if (!rows.isEmpty()) if (const ev::Row *row = m_model->row(rows.first())) {
            // The disk is not asked at every step through the list: its drive may be slow, or not answer at all.
            destination = row->remoteUrl.isEmpty();
        }
        paste->setEnabled(selected && compatible && destination);
    };
    connect(edit, &QMenu::aboutToShow, this, updateEditSelection);
    connect(advanced, &QMenu::aboutToShow, this, updateEditSelection);
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this, updateEditSelection] { if (!m_rowsMoving) updateEditSelection(); });
    connect(this, &MainWindow::rowsMoved, this, updateEditSelection);
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this, updateEditSelection] {
        m_clipboardChanged = true;
        updateEditSelection();
    });
    QTimer::singleShot(0, this, updateEditSelection);
    QTimer::singleShot(3000, this, [this] { pruneRunHistory(); });
    connect(m_model, &QAbstractItemModel::dataChanged, this, updateEditSelection);
    connect(m_model, &QAbstractItemModel::dataChanged, this, updateFileSelection);

    // The Search menu in E0's order: what a search matches, regular expressions, Advanced Search, the filter commands
    // and then the filters themselves, one entry each with the key of the filter (made again when the filters change).
    QMenu *search = menuBar()->addMenu(QStringLiteral("&Search"));
    auto toggle = [&](const QString &text) {
        QAction *a = search->addAction(text);
        a->setCheckable(true);
        connect(a, &QAction::toggled, this, [this] { searchLive(); });
        return a;
    };
    m_matchCase = toggle(QStringLiteral("Match &Case"));
    m_matchActions[0] = toggle(QStringLiteral("Match &Diacritics"));
    m_wholeWord = toggle(QStringLiteral("Match &Whole Words"));
    m_matchPath = toggle(QStringLiteral("Match &Path"));
    search->addSeparator();
    m_matchActions[1] = toggle(QStringLiteral("&Match Prefix"));
    m_matchActions[2] = toggle(QStringLiteral("Match Suffi&x"));
    m_matchActions[3] = toggle(QStringLiteral("I&gnore Punctuation"));
    m_matchActions[4] = toggle(QStringLiteral("Ign&ore White-space"));
    search->addSeparator();
    m_regex = toggle(QStringLiteral("&Regular Expressions"));
    search->addAction(QStringLiteral("Advanced &Search..."), QKeySequence(Qt::Key_F2), this, &MainWindow::advancedSearch);
    search->addSeparator();
    search->addAction(QStringLiteral("Add to Filters..."), this, [this] { addFilter(); });
    search->addAction(QStringLiteral("Find Filter..."), QKeySequence(Qt::CTRL | Qt::Key_K), this, &MainWindow::findFilter);
    search->addAction(QStringLiteral("Organize Filters..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K), this, [this] { organizeFilters(); });
    search->addSeparator();
    m_filterMenu = search;
    {
        QAction *next = new QAction(QStringLiteral("Next Filter"), this);
        next->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketRight));
        connect(next, &QAction::triggered, this, [this] { stepFilter(1); });
        QAction *previous = new QAction(QStringLiteral("Previous Filter"), this);
        previous->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_BracketLeft));
        connect(previous, &QAction::triggered, this, [this] { stepFilter(-1); });
        for (QAction *a : {next, previous}) {
            addAction(a);
            m_hiddenSearch.append(a);
        }
    }

    // The View menu in E0's order. Full Screen, the thumbnail size steps, Auto Adjust Column Widths and the
    // Date Recently Changed sort are commands without a menu place.
    QMenu *view = menuBar()->addMenu(QStringLiteral("&View"));
    m_menuBarAction = view->addAction(QStringLiteral("Menu Bar"));
    m_menuBarAction->setCheckable(true);
    m_menuBarAction->setChecked(AppSettings().value(QStringLiteral("menuBarVisible"), true).toBool());
    connect(m_menuBarAction, &QAction::toggled, this, &MainWindow::setMenuBarShown);
    m_filterBarAction = view->addAction(QStringLiteral("Filt&er Bar"));
    m_filterBarAction->setCheckable(true);
    connect(m_filterBarAction, &QAction::triggered, this, [this](bool on) { setBarVisible(true, on); });
    m_statusBarAction = view->addAction(QStringLiteral("Status &Bar"));
    m_statusBarAction->setCheckable(true);
    connect(m_statusBarAction, &QAction::triggered, this, [this](bool on) { setBarVisible(false, on); });
    view->addSeparator();
    makeSidebars(view);
    m_previewAction = view->addAction(QStringLiteral("&Preview"));
    m_previewAction->setCheckable(true);
    m_previewAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_P));
    connect(m_previewAction, &QAction::toggled, this, [this](bool on) {
        Options o = m_options;
        o.showPreview = on;
        keepOptions(o);
    });
    {
        // Everywhere's own (Everything has no split view): the commands of the keyboard list, where they can be found.
        QMenu *split = view->addMenu(QStringLiteral("Split View"));
        QHash<QString, QAction *> own;
        for (const auto &[group, action] : std::as_const(m_hiddenGroups))
            if (group == QLatin1String("Split View")) own.insert(action->text(), action);
        QAction *right = own.value(QStringLiteral("Split Right")), *down = own.value(QStringLiteral("Split Down"));
        QAction *close = own.value(QStringLiteral("Close Pane")), *merge = own.value(QStringLiteral("Merge All Panes"));
        split->addActions({right, down});
        split->addSeparator();
        split->addActions({close, merge});
        connect(split, &QMenu::aboutToShow, this, [=, this] {
            right->setEnabled(splitPermitted(m_host, Qt::Horizontal, nullptr));
            down->setEnabled(splitPermitted(m_host, Qt::Vertical, nullptr));
            for (QAction *a : {close, merge}) a->setEnabled(paneCount() > 1);
        });
        // Their keys go on working when the menu is closed.
        connect(split, &QMenu::aboutToHide, this, [=] { for (QAction *a : {right, down, close, merge}) a->setEnabled(true); });
    }
    view->addSeparator();
    {
        const struct { const char *title; int mode; int key; } modes[] = {
            {"E&xtra Large Thumbnails", 3, Qt::Key_1}, {"&Large Thumbnails", 2, Qt::Key_2}, {"&Medium Thumbnails", 1, Qt::Key_3}, {"&Details", 0, Qt::Key_6}};
        auto *group = new QActionGroup(this);
        for (const auto &m : modes) {
            QAction *a = view->addAction(QString::fromLatin1(m.title));
            a->setCheckable(true);
            a->setActionGroup(group);
            a->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | m.key));
            const int mode = m.mode;
            connect(a, &QAction::triggered, this, [this, mode] { toggleViewMode(mode); });
            m_viewModeActions[mode] = a;
        }
        m_viewModeActions[0]->setChecked(true);
    }
    view->addSeparator();
    // Back, Forward and Home are made here and live in the History menu.
    m_backAction = new QAction(QStringLiteral("Back"), this);
    connect(m_backAction, &QAction::triggered, this, &MainWindow::searchBack);
    m_backAction->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_Left), QKeySequence(Qt::Key_Back)});
    m_forwardAction = new QAction(QStringLiteral("Forward"), this);
    connect(m_forwardAction, &QAction::triggered, this, &MainWindow::searchForward);
    m_forwardAction->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_Right), QKeySequence(Qt::Key_Forward)});
    m_homeAction = new QAction(QStringLiteral("Home"), this);
    m_homeAction->setShortcuts({QKeySequence(Qt::ALT | Qt::Key_Home), QKeySequence(Qt::Key_HomePage)});
    connect(m_homeAction, &QAction::triggered, this, &MainWindow::searchHome);
    QMenu *sizeMenu = view->addMenu(QStringLiteral("&Window Size"));
    sizeMenu->addAction(QStringLiteral("&Small"), QKeySequence(Qt::ALT | Qt::Key_1), this, [this] { resizePreset(1); });
    sizeMenu->addAction(QStringLiteral("&Medium"), QKeySequence(Qt::ALT | Qt::Key_2), this, [this] { resizePreset(2); });
    sizeMenu->addAction(QStringLiteral("&Large"), QKeySequence(Qt::ALT | Qt::Key_3), this, [this] { resizePreset(3); });
    sizeMenu->addAction(QStringLiteral("&Auto Fit"), QKeySequence(Qt::ALT | Qt::Key_4), this, [this] { resizePreset(4); });
    QMenu *zoomMenu = view->addMenu(QStringLiteral("&Zoom"));
    QAction *zoomIn = zoomMenu->addAction(QStringLiteral("Zoom &In"), this, [this] { changeTextSize(1); });
    zoomIn->setShortcuts(keys({QKeySequence(Qt::CTRL | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::Key_Plus)}));
    zoomMenu->addAction(QStringLiteral("Zoom &Out"), QKeySequence(Qt::CTRL | Qt::Key_Minus), this, [this] { changeTextSize(-1); });
    zoomMenu->addSeparator();
    QAction *resetZoom = zoomMenu->addAction(QStringLiteral("&Reset"), this, [this] { changeTextSize(0); });
    resetZoom->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_0), QKeySequence(QKeyCombination(Qt::ControlModifier | Qt::KeypadModifier, Qt::Key_0))});
    view->addSeparator();
    m_sortMenu = view->addMenu(QStringLiteral("S&ort By"));
    buildSortMenu(m_sortMenu);
    view->addAction(QStringLiteral("&Refresh"), QKeySequence(Qt::Key_F5), this, [this] { refreshKeepingSelection(); });
    view->addSeparator();
    QMenu *themeMenu = view->addMenu(QStringLiteral("T&heme"));
    {
        auto *group = new QActionGroup(this);
        const struct { const char *title; int scheme; } themes[] = {{"&User Default", Options::SchemeSystem}, {"&Standard", Options::SchemeLight}, {"&Dark", Options::SchemeDark}};
        for (const auto &t : themes) {
            QAction *a = themeMenu->addAction(QString::fromLatin1(t.title));
            a->setCheckable(true);
            a->setActionGroup(group);
            const int scheme = t.scheme;
            connect(a, &QAction::triggered, this, [this, scheme] {
                Options o = m_options;
                o.colorScheme = scheme;
                keepOptions(o);
            });
            m_themeActions[scheme] = a;
        }
        connect(themeMenu, &QMenu::aboutToShow, this, [this] {
            for (auto it = m_themeActions.begin(); it != m_themeActions.end(); ++it) it.value()->setChecked(it.key() == m_options.colorScheme);
        });
    }
    QMenu *topMenu = view->addMenu(QStringLiteral("On &Top"));
    {
        auto *group = new QActionGroup(this);
        const struct { const char *title; int mode; } modes[] = {{"&Never", 0}, {"&Always", 1}, {"While &Searching", 2}};
        for (const auto &m : modes) {
            QAction *a = topMenu->addAction(QString::fromLatin1(m.title));
            a->setCheckable(true);
            a->setActionGroup(group);
            const int mode = m.mode;
            connect(a, &QAction::triggered, this, [this, mode] { setOnTopMode(mode); });
            m_onTopActions[mode] = a;
        }
        const int onTop = qBound(0, AppSettings().value(QStringLiteral("onTopMode"), 0).toInt(), 2);
        m_onTopActions[onTop]->setChecked(true);
        setOnTopMode(onTop);
        // Queued: a page is asked for, and this told, while the list is painted, and Qt makes the window anew to change the
        // flag, which must not happen under the painting.
        connect(m_model, &ResultModel::loadingChanged, this, [this] { updateOnTop(); }, Qt::QueuedConnection);
    }
    m_commandMenus = {{sizeMenu, QStringLiteral("View/Window Size/")}, {zoomMenu, QStringLiteral("View/Zoom/")}, {m_sortMenu, QStringLiteral("View/Sort By/")},
                      {themeMenu, QStringLiteral("View/Theme/")}, {topMenu, QStringLiteral("View/On Top/")}};
    {
        QAction *full = new QAction(QStringLiteral("Fullscreen"), this);
        full->setShortcut(QKeySequence(Qt::Key_F11));
        connect(full, &QAction::triggered, this, [this] { setWindowState(windowState() ^ Qt::WindowFullScreen); });
        QAction *bigger = new QAction(QStringLiteral("Increase Thumbnail Size"), this);
        bigger->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Equal), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Plus)});
        connect(bigger, &QAction::triggered, this, [this] { stepViewMode(1); });
        QAction *smaller = new QAction(QStringLiteral("Decrease Thumbnail Size"), this);
        smaller->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Minus), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Minus)});
        connect(smaller, &QAction::triggered, this, [this] { stepViewMode(-1); });
        QAction *fit = new QAction(QStringLiteral("Auto Adjust Column Widths"), this);
        connect(fit, &QAction::triggered, this, [this] { m_view->resizeColumnsToContents(); });
        QAction *recent = new QAction(QStringLiteral("Date Recently Changed"), this);
        recent->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_9));
        connect(recent, &QAction::triggered, this, [this] { sortBy(ResultModel::RecentlyChanged); });
        addAction(recent);
        m_hiddenGroups.append({QStringLiteral("View/Sort By"), recent});
        for (QAction *a : {full, bigger, smaller, fit}) {
            addAction(a);
            m_hiddenView.append(a);
        }
    }

    // History, as in E0: the way back through the searches, the search history lists, the sessions, tabs and windows
    // that were closed, and the trail of searches made in this window.
    {
        m_historyMenu = menuBar()->addMenu(QStringLiteral("Hist&ory"));
        auto take = [&](QMenu *from, const QString &text) {
            for (QAction *a : from->actions())
                if (a->text().remove(QLatin1Char('&')) == text) {
                    from->removeAction(a);
                    return a;
                }
            return static_cast<QAction *>(nullptr);
        };
        QAction *home = m_homeAction;
        m_historyMenu->addAction(m_backAction);
        m_historyMenu->addAction(m_forwardAction);
        m_historyMenu->addAction(home);
        m_historyMenu->addSeparator();
        m_historyMenu->addAction(QStringLiteral("Find Search History..."), QKeySequence(Qt::CTRL | Qt::Key_H), this, &MainWindow::findSearchHistory);
        m_historyMenu->addAction(QStringLiteral("Organize Search History..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H), this, &MainWindow::organizeSearchHistory);
        m_historyMenu->addSeparator();
        m_restoreSessionAction = m_historyMenu->addAction(QStringLiteral("Restore Previous Session"), this, &MainWindow::restorePreviousSession);
        m_closedTabsMenu = m_historyMenu->addMenu(QStringLiteral("Recently Closed Tabs"));
        m_closedWindowsMenu = m_historyMenu->addMenu(QStringLiteral("Recently Closed Windows"));
        m_historyTail = m_historyMenu->addSeparator();
        // The list-dropping commands are still commands (and keep their keys), but they are not in E0's menu.
        for (const QString &name : {QStringLiteral("Search History"), QStringLiteral("Search Suggestions"), QStringLiteral("Clear Search History")})
            if (QAction *a = take(edit, name)) {
                addAction(a);
                m_hiddenHistory.append(a);
            }
        connect(m_historyMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildHistoryMenu);
        // The keys that reopen the last closed tab and window work with the menu closed, so the actions are kept.
        m_reopenTabAction = new QAction(this);
        m_reopenTabAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
        connect(m_reopenTabAction, &QAction::triggered, this, [this] { reopenClosedTab(0); });
        addAction(m_reopenTabAction);
        m_reopenWindowAction = new QAction(this);
        m_reopenWindowAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
        connect(m_reopenWindowAction, &QAction::triggered, this, [this] { reopenClosedWindow(0); });
        addAction(m_reopenWindowAction);
        connect(m_search, &QLineEdit::textChanged, this, &MainWindow::updateHistoryActions);
        rebuildHistoryMenu();
    }
    m_bookmarkMenu = menuBar()->addMenu(QStringLiteral("&Bookmarks"));
    m_addBookmarkAction = new QAction(QStringLiteral("Add to Bookmarks..."), this);
    m_addBookmarkAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    connect(m_addBookmarkAction, &QAction::triggered, this, &MainWindow::addBookmark);
    m_findBookmarkAction = new QAction(QStringLiteral("Find Bookmark..."), this);
    m_findBookmarkAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(m_findBookmarkAction, &QAction::triggered, this, &MainWindow::findBookmark);
    m_organizeBookmarksAction = new QAction(QStringLiteral("Organize Bookmarks..."), this);
    m_organizeBookmarksAction->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_B), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O)});
    connect(m_organizeBookmarksAction, &QAction::triggered, this, &MainWindow::organizeBookmarks);
    connect(m_bookmarkMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildBookmarkMenu);
    rebuildBookmarkMenu();

    // The Index menu in E0's order. Update, Pause and Stop Updating govern this window's results (the service keeps
    // indexing for everyone); Rescan asks the service to read the disks again.
    QMenu *index = menuBar()->addMenu(QStringLiteral("&Index"));
    if (WindowsStandalone::ownsSocket(m_socketPath)) {
        index->addAction(QStringLiteral("Choose Indexed Folder..."), this, &MainWindow::indexFolderRequested);
        index->addAction(QStringLiteral("Index Fixed NTFS Drives"), this, &MainWindow::indexFixedDrivesRequested);
        index->addAction(QStringLiteral("Install or Update Windows Service..."), this, &MainWindow::serviceInstallRequested);
        index->addSeparator();
    }
    index->addAction(QStringLiteral("Index &Journal..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), this, &MainWindow::showIndexJournal);
    index->addSeparator();
    {
        auto *group = new QActionGroup(this);
        const struct { const char *title; int mode; } modes[] = {{"&Update Indexes", 0}, {"&Pause Updates", 1}, {"&Stop Updating", 2}};
        for (const auto &m : modes) {
            QAction *a = index->addAction(QString::fromLatin1(m.title));
            a->setCheckable(true);
            a->setActionGroup(group);
            const int mode = m.mode;
            connect(a, &QAction::triggered, this, [this, mode] { setUpdateMode(mode); });
            m_updateActions[mode] = a;
        }
        m_updateActions[0]->setChecked(true);
    }
    index->addSeparator();
    QMenu *rescanMenu = index->addMenu(QStringLiteral("&Rescan"));
    QAction *rescanAllAction = rescanMenu->addAction(QStringLiteral("Rescan All"), this, &MainWindow::rescanAll);
    m_rescanMenu = rescanMenu;
    // The volumes that are mounted come first, a line, then Rescan All, as in E0 (made when the menu opens).
    connect(rescanMenu, &QMenu::aboutToShow, this, [this, rescanMenu, rescanAllAction] {
        for (QAction *a : rescanMenu->actions())
            if (a != rescanAllAction) rescanMenu->removeAction(a);
        if (WindowsStandalone::ownsSocket(m_socketPath)) return;
        const QStringList points = IndexPages::mountPoints();
        QAction *before = rescanAllAction;
        for (const QString &mp : points) {
            QAction *a = new QAction(mp, rescanMenu);
            connect(a, &QAction::triggered, this, [this, mp] { rescanMount(mp); });
            rescanMenu->insertAction(before, a);
        }
        if (!points.isEmpty()) {
            QAction *line = new QAction(rescanMenu);
            line->setSeparator(true);
            rescanMenu->insertAction(before, line);
        }
    });
    index->addSeparator();
    m_omitAction = index->addAction(QStringLiteral("Enable Result &Omissions"), this, [this](bool on) { setOmitting(on); });
    m_omitAction->setCheckable(true);
    m_omitAction->setChecked(m_omit);
    m_clearOmitAction = index->addAction(QStringLiteral("Clear Result Omissio&ns"), this, &MainWindow::clearOmissions);
    m_addOmitFilterAction = index->addAction(QStringLiteral("&Add Omit Result Filter..."), this, &MainWindow::addOmitFilter);
    m_excludeOmitAction = index->addAction(QStringLiteral("Add Result Omissions to the Index &Exclude List"), this, &MainWindow::moveOmissionsToExcludes);
    m_recentOmitMenu = index->addMenu(QStringLiteral("Recentl&y Added Result Omissions"));
    m_forgetOmitAction = m_recentOmitMenu->addAction(QStringLiteral("Remove All Recently Added Result Omissions"), this, [this] { removeOmissions(recentOmissions()); });
    connect(m_recentOmitMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentOmissions);
    connect(index, &QMenu::aboutToShow, this, &MainWindow::updateOmitLabels);  // another window may have changed the list
    m_organizeOmitAction = index->addAction(QStringLiteral("Organize Result O&missions..."), this, &MainWindow::organizeOmissions);
    m_organizeOmitAction->setObjectName(QStringLiteral("organizeOmissions"));
    index->addSeparator();
    m_tempOmitAction = index->addAction(QStringLiteral("Enable &Temporary Result Omissions"), this, [this](bool on) { setOmittingTemporarily(on); });
    m_tempOmitAction->setCheckable(true);
    m_clearTempOmitAction = index->addAction(QStringLiteral("&Clear Temporary Result Omissions"), this, &MainWindow::clearTemporaryOmissions);
    updateOmitLabels();

    // The Tools menu in E0's order. Recent Changes left it (Index Journal shows the same); the ETP entries are there
    // with connection state shared by the menus, tray and status menu.
    QMenu *tools = menuBar()->addMenu(QStringLiteral("&Tools"));
    tools->addAction(QStringLiteral("&Run History..."), QKeySequence(Qt::CTRL | Qt::Key_J), this, &MainWindow::showRunHistory);
    QAction *connectEtp = m_connectEtpAction = tools->addAction(QStringLiteral("&Connect to ETP Server..."));
    connect(connectEtp, &QAction::triggered, this, &MainWindow::connectEtpDialog);
    connectEtp->setStatusTip(QStringLiteral("Search an ETP server through a read-only FTP connection."));
    QAction *disconnectEtp = m_disconnectEtpAction = tools->addAction(QStringLiteral("&Disconnect from ETP Server"));
    disconnectEtp->setEnabled(false);
    connect(disconnectEtp, &QAction::triggered, m_model, &ResultModel::disconnectEtp);
    connect(m_model, &ResultModel::remoteChanged, this, [this](bool ok, const QString &error, const QString &) {
        m_connectEtpAction->setEnabled(true); m_disconnectEtpAction->setEnabled(m_model->isRemote());
        const auto pending = m_pendingIndexBookmark; m_pendingIndexBookmark.reset();
        if (!ok) { setStatus(error, true); return; }
        m_fileListPath.clear(); updateWindowTitle();
        if (pending) { Bookmark apply = *pending; apply.etp = false; openBookmark(apply); }
        else runSearch();
    });
    tools->addAction(QStringLiteral("File List &Editor..."), this, &MainWindow::openFileListEditor);
    tools->addSeparator();
    QMenu *debug = tools->addMenu(QStringLiteral("&Debug"));
    {
        QAction *console = debug->addAction(QStringLiteral("&Console"), this, &MainWindow::showDebugConsole);
        console->setShortcuts({QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_J), QKeySequence(Qt::CTRL | Qt::Key_QuoteLeft)});
        QAction *verbose = debug->addAction(QStringLiteral("&Verbose"), this, [](bool on) { DebugLog::setVerbose(on); });
        verbose->setCheckable(true);
        m_startLogAction = debug->addAction(QStringLiteral("Start Debug &Logging"), this, &MainWindow::startDebugLogging);
        m_stopLogAction = debug->addAction(QStringLiteral("S&top Debug Logging"), this, &MainWindow::stopDebugLogging);
        m_stopLogAction->setEnabled(false);
        debug->addSeparator();
        debug->addAction(QStringLiteral("Conf&ig"), this, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(AppSettings().fileName())); });
        debug->addAction(QStringLiteral("&Statistics"), this, &MainWindow::showStatistics);
        m_commandMenus.append({debug, QStringLiteral("Tools/Debug/")});
    }
    tools->addSeparator();
    tools->addAction(QStringLiteral("Import and Export &Settings..."), this, &MainWindow::importExportSettings);
    tools->addAction(QStringLiteral("&Options..."), QKeySequence(Qt::CTRL | Qt::Key_P), this, &MainWindow::showOptions);

    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    help->addAction(QStringLiteral("Everywhere &Help"), QKeySequence(Qt::Key_F1), this, &MainWindow::showHelpIndex);
    help->addAction(QStringLiteral("&Search Syntax"), this, &MainWindow::showSearchSyntax);
    help->addAction(QStringLiteral("&Regular Expression Syntax"), this, &MainWindow::showRegexSyntax);
    help->addAction(QStringLiteral("&Command Line Options"), this, &MainWindow::showCommandLineHelp);
    help->addSeparator();
    help->addAction(QStringLiteral("&Troubleshooting Information"), this, &MainWindow::showTroubleshooting);
    help->addAction(QStringLiteral("&Bug Report..."), this, [] { QDesktopServices::openUrl(projectUrl(QStringLiteral("issues/new"))); });
    help->addSeparator();
    help->addAction(QStringLiteral("Everywhere &Website"), this, [] { QDesktopServices::openUrl(projectUrl(QString())); });
    help->addAction(QStringLiteral("Check for &Updates..."), this, [] { QDesktopServices::openUrl(projectUrl(QStringLiteral("releases"))); });
    help->addAction(QStringLiteral("&Donate"), this, [] { QDesktopServices::openUrl(projectUrl(QString())); });
    help->addSeparator();
    help->addAction(QStringLiteral("&About Everywhere"), QKeySequence(Qt::CTRL | Qt::Key_F1), this, &MainWindow::showAbout);

    // The menus in E0's order (Everything): File, Edit, View, Search, Index, History, Bookmarks, Tools, Help.
    {
        QList<QAction *> all = menuBar()->actions();
        const QStringList order = {QStringLiteral("File"), QStringLiteral("Edit"), QStringLiteral("View"), QStringLiteral("Search"), QStringLiteral("Index"),
                                   QStringLiteral("History"), QStringLiteral("Bookmarks"), QStringLiteral("Tools"), QStringLiteral("Help")};
        auto rank = [&](QAction *a) {
            const int at = order.indexOf(QString(a->text()).remove(QLatin1Char('&')));
            return at < 0 ? 99 : at;
        };
        std::stable_sort(all.begin(), all.end(), [&](QAction *x, QAction *y) { return rank(x) < rank(y); });
        for (QAction *a : all) menuBar()->removeAction(a);
        for (QAction *a : all) menuBar()->addAction(a);
    }
    registerCommands();
    installMenuHints(menuBar());
    const QSet<QMenu *> dynamicMenus = {m_recentListsMenu, m_closedTabsMenu, m_closedWindowsMenu, m_copyPropertyMenu};
    const auto remember = [&](auto &&self, QAction *action) -> void {
        if (action->isSeparator() || m_filterActions.contains(action) || m_historyTrail.contains(action)) return;
        action->setProperty("everywhereSourceText", action->text());
        action->setProperty("everywhereSourceTip", action->statusTip());
        m_translatedActions.append(action);
        if (QMenu *submenu = action->menu(); submenu && !dynamicMenus.contains(submenu))
            for (QAction *child : submenu->actions()) {
                if (submenu == m_bookmarkMenu && child != m_addBookmarkAction &&
                    child != m_findBookmarkAction && child != m_organizeBookmarksAction) continue;
                self(self, child);
            }
    };
    for (QAction *top : menuBar()->actions()) remember(remember, top);
    retranslate();

    // The first key is searched for at once. While someone types, a search follows the one before after a moment, so that a
    // fast typist does not make one per key. Who chose a longer delay than that wants typing to pause first.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(60);
    connect(&m_debounce, &QTimer::timeout, this, [this] { runSearch(); });
    connect(m_search, &QLineEdit::textChanged, this, [this] {
        // A search that reads files waits for the typist to pause: each keystroke would make the service read them again.
        static const QRegularExpression readsFiles(
            QStringLiteral("(content|md5|sha1|sha256|crc32?):|(dupe|distinct|unique):[^ ]*(md5|sha1|sha256|crc)"),
            QRegularExpression::CaseInsensitiveOption);
        m_typed = m_typedByHand = true;
        if (m_options.searchAsYouType) {
            const int delay = m_options.searchDelayMs;
            if (m_search->text().contains(readsFiles)) m_debounce.start(qMax(delay, 700));
            else if (delay > Options().searchDelayMs) m_debounce.start(delay);
            else if (!m_debounce.isActive() || m_debounce.interval() > delay)
                m_debounce.start(m_lastStarted.isValid() ? int(qBound(qint64(0), delay - m_lastStarted.elapsed(), qint64(delay))) : 0);
        }
        updateTabTitle(m_currentTab);
    });
    connect(m_filter, &QComboBox::currentIndexChanged, this, [this](int now) {
        for (int i = 0; i < m_filterActions.size(); ++i) m_filterActions[i]->setChecked(i == now);
        syncFilterViews();
        updateTabTitle(m_currentTab);
        applyFilterSettings(now);
        searchLive();
    });
    statusBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(statusBar(), &QWidget::customContextMenuRequested, this, [this](const QPoint &at) { statusMenu(statusBar()->mapTo(this, at)); });
    m_tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tabs, &QTabBar::customContextMenuRequested, this, &MainWindow::tabMenu);
    connect(m_tabs, &QTabBar::currentChanged, this, &MainWindow::onTabChanged);
    connect(m_tabs, &QTabBar::tabCloseRequested, this, [this](int i) { closeTab(i); });
    connect(m_tabs, &QTabBar::tabMoved, this, [this](int from, int to) {
        m_states.move(from, to);
        m_currentTab = m_tabs->currentIndex();
    });
    connect(static_cast<PaneTabBar *>(m_tabs), &PaneTabBar::tabDraggedOut, this, [this](int tab, const QPoint &mouse, const QPoint &grip) { moveTabToNewWindow(m_host->id, tab, &mouse, grip); });
    connect(m_newTab, &QToolButton::clicked, this, [this] { newTab(); });
    connect(m_model, &ResultModel::searchFinished, this, &MainWindow::onSearchFinished);
    connect(m_model, &ResultModel::hintReady, this, [this](int kind, const QString &name, const QString &instead) {
        // The names are the search language's, the same in every language.
        const QString typed = name + QLatin1Char(':');
        m_hint = (kind == 1 ? I18n::text("%1 looks for the second word as text.")
                  : kind == 2 ? I18n::text("%1 does not read text files.")
                              : I18n::text("There is no function %1, so it was searched for as text.")).arg(typed);
        if (!instead.isEmpty()) m_hint += QLatin1Char(' ') + I18n::text("Did you mean %1?").arg(instead + QLatin1Char(':'));
        updateSelectionStatus();
    });
    connect(m_model, &ResultModel::updateFinished, this, [this](bool ok, qint64 milliseconds) {
        noteFollowed(milliseconds);
        onUpdateFinished(ok);
    });
    connect(m_model, &ResultModel::rowsMoving, this, &MainWindow::onRowsMoving);
    connect(m_model, &ResultModel::fileListChanged, this, &MainWindow::fileListChanged);
    connect(m_model, &ResultModel::statusPolled, this, &MainWindow::onStatusPolled);
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        rememberSearch();
        // Without search as you type, Enter is what runs a search that changed; the list gets focus on the next one.
        if (!m_options.searchAsYouType && viewKey() != m_runningKey) {
#ifdef Q_OS_WIN
            m_selectFirstPending = true;
#endif
            runSearch();
            return;
        }
        if (m_options.searchEnter != 1) {
            enterInSearch();
            return;
        }
        // Enter moves to the list, as in Everything.
        activeView()->setFocus();
#ifdef Q_OS_WIN
        // Windows: and selects the first result (the search is in the history by then: touching the results is what keeps it).
        if (m_model->rowCount() > 0) selectOnly(0);
        else m_selectFirstPending = m_searching;
#else
        if (!m_view->currentIndex().isValid() && m_model->rowCount() > 0) selectOnly(0);
#endif
    });
#ifdef Q_OS_WIN
    // Windows: clicking a result is another way of touching the results, so the search goes into the history (it is not run again, nor counted
    // again, and nothing is written when it is already the newest).
    auto touched = [this] {
        const QString text = m_search->text().trimmed();
        if (!text.isEmpty() && m_options.historyEnabled && m_history.value(0) != text) rememberSearch(false);
    };
    connect(m_view, &QTableView::clicked, this, touched);
    connect(m_grid, &QListView::clicked, this, touched);
#endif

    connect(header, &QHeaderView::sectionHandleDoubleClicked, m_view, &QTableView::resizeColumnToContents);
    connect(header, &QHeaderView::sectionClicked, this, [this](int column) { headerClicked(column, QGuiApplication::keyboardModifiers() & Qt::ShiftModifier); });
    // The second of two quick clicks is a click too; Qt tells of it with any button, and beside the headings.
    connect(header, &QHeaderView::sectionDoubleClicked, this, [this](int column) {
        if (column >= 0 && !(QGuiApplication::mouseButtons() & (Qt::RightButton | Qt::MiddleButton))) headerClicked(column, QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
    });
    // Opening from the Path column can open the folder instead of the file.
    auto activate = [this](const QModelIndex &at) {
        if (m_options.openPathOnPathClick && at.column() == ResultModel::Path) openSelectedFolders();
        else openSelected();
    };
    connect(m_view, &QTableView::activated, this, activate);
    connect(m_view, &QTableView::customContextMenuRequested, this, &MainWindow::showContextMenu);
    connect(m_grid, &QListView::activated, this, activate);
    connect(m_grid, &QListView::customContextMenuRequested, this, &MainWindow::showContextMenu);
    connect(m_view->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &now) {
        if (now.isValid()) {
            const ev::Row *file = m_model->loadedRow(now.row());
            if (file) m_currentPath = file->path;
            else if (!m_rowsMoving && !m_placing) m_currentPath.clear();
        }
        // Moving with the keyboard sets a new anchor, unless Shift is held to extend from the old one. (An update that
        // takes the current row out makes the next one current; nobody moved.)
        if (now.isValid() && !m_rowsMoving && !m_placing && !m_focusOnly && !(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)) m_anchor = now;
        if (m_placing) return;
        if (!m_searching) m_soughtCurrent = {};
        else if (m_quietSearch && m_model->isSearching()) noteCurrent();
    });
    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        // (Also what is selected while a refresh is out; that the list goes empty then is not the user's doing.)
        if (!m_placing && !m_rowsMoving && (!m_searching || hasSelection())) m_notSelected = 0;
        // An update says so for each piece of the list that comes or goes: it is seen to once, at its end (`rowsMoved`).
        if (!m_rowsMoving) updateSelectionStatus();
        // Tell the service what is selected, a moment after the user stops: it keeps the selection
        // by entry, so it can be found again when the list changes. Not while a search is under way,
        // since the list is being replaced and the selection with it.
        if (!m_searching) m_selectionTimer.start();
        if (m_placing) return;
        m_selectionComing = false;
        if (!m_searching || m_model->isUpdating()) m_hasPicked = false;
        else if (m_quietSearch && m_model->isSearching()) notePicked();
    });
    setupRenaming();
    m_hoverSelect.setSingleShot(true);
    m_hoverSelect.setInterval(QApplication::doubleClickInterval());
    connect(&m_hoverSelect, &QTimer::timeout, this, [this] {
        QAbstractItemView *view = activeView();
        if (!view->viewport()->underMouse() || !Behavior::singleClickEnabled(view) || QApplication::mouseButtons() != Qt::NoButton || QApplication::keyboardModifiers() != Qt::NoModifier) return;
        const QModelIndex at = view->indexAt(m_hotPosition);
        if (at.isValid() && at.row() == m_hotRow && (view != m_view || m_options.fullRowSelect || at.column() == ResultModel::Name)) selectOnly(at.row());
    });
    m_selectionTimer.setSingleShot(true);
    m_selectionTimer.setInterval(150);
    connect(&m_selectionTimer, &QTimer::timeout, this, [this] {
        if (!m_searching) m_model->setSelection(selectedRanges());
    });
    connect(m_model, &ResultModel::selectionRestored, this, &MainWindow::onSelectionRestored);
    connect(m_model, &ResultModel::listReplaced, this, [this] {
        // Also while updates are paused: rows that come later would be of another list. What is selected is what the
        // service has, unless that changed just now.
        if (m_selectionTimer.isActive()) refreshKeepingSelection();
        else refreshAsSelected();
    });
    connect(m_model, &ResultModel::selectionTaken, this, [this](bool ok) {
        m_selectionRefused = !ok;
        // The search under way comes back with what the service took before, which can be everything: the window looks for
        // the files itself, or nothing is selected (`onSelectionRestored`).
        if (!ok && (m_quietSearch || m_keepSelection) && m_model->isSearching() && !m_hasPicked) notePicked();
    });
    connect(m_model, &ResultModel::dataChanged, this, [this] {
        if (!m_searching) findSought();  // a page came
    });

    // The preview follows the current row, a moment after it stops moving.
    m_previewTimer.setSingleShot(true);
    m_previewTimer.setInterval(120);
    connect(&m_previewTimer, &QTimer::timeout, this, &MainWindow::updatePreview);
    m_previewAgain.setSingleShot(true);
    m_previewAgain.setInterval(1000);
    connect(&m_previewAgain, &QTimer::timeout, this, [this] {
        const ev::Row *row = m_model->loadedRow(m_view->currentIndex().row());
        if (m_preview->isVisible() && row && m_preview->isOutdated(*row)) updatePreview();
    });
    connect(m_preview, &PreviewPane::loaded, this, &MainWindow::previewIfChanged);
    connect(m_view->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] {
        m_previewTries = 0;
        if (m_preview->isVisible()) m_previewTimer.start();
    });
    // A row that had not arrived when the preview asked for it may have now.
    connect(m_model, &QAbstractItemModel::dataChanged, this, [this] {
        if (m_preview->isVisible() && m_previewTries > 0) m_previewTimer.start();
        else previewIfChanged();
    });

    // The service reports a counter that changes when its index does; look at it now and then.
    m_refresh.setInterval(250);
    connect(&m_refresh, &QTimer::timeout, this, &MainWindow::refreshIfChanged);
    m_refresh.start();
    // Following the system's theme, the window turns dark or light when Windows does (its style differs between the two).
    // (On the next turn: applying options sets the scheme too, and the style must not be swapped in the middle of that.)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        QTimer::singleShot(0, this, [this] {
            if (m_options.colorScheme != Options::SchemeSystem) return;
            WinStyle::install(WinStyle::systemDark());
            applyLook(m_options);
        });
    });

    AppSettings settings;
    resize(settings.value(QStringLiteral("size"), QSize(1080, 680)).toSize());
    if (settings.value(QStringLiteral("maximized")).toBool()) setWindowState(windowState() | Qt::WindowMaximized);
    // Column widths and order come back as they were left; which columns show is the options' say.
    m_showingColumns = true;
    m_view->horizontalHeader()->restoreState(settings.state(QStringLiteral("headerState")));
    m_showingColumns = false;
    // The state has this too, and one kept by 1.0.0 says no.
    m_view->horizontalHeader()->setSectionsMovable(true);
    restoreState(settings.state(QStringLiteral("dockState")));
    // Up to 1.0.1 a sidebar could be a window of its own.
    for (QDockWidget *dock : {m_foldersDock, m_bookmarksDock, m_filtersDock}) if (dock->isFloating()) dock->setFloating(false);
    applyOptions(m_options);
    m_sortColumn = m_options.sortColumn;
    m_sortOrder = static_cast<Qt::SortOrder>(m_options.sortOrder);
    header->setSortIndicator(m_sortColumn, m_sortOrder);
    restoreTabs();
    restorePanes();
    // First launch: the window is as wide as its columns, with a little room after the last one to start a
    // selection rectangle with the mouse.
    if (!settings.contains(QStringLiteral("size"))) resize(columnsFitWidth() + 24, height());
    menuBar()->setVisible(m_menuBarAction->isChecked());
    fitTopMargin(this);
    updateTitleBar();
    new MenuBarAccess(this, menuBar(), m_menuBarAction);
    MenuStatus::install(this, [this] { return m_options.menuHelpInStatusBar; });
    // Files dragged onto the menu bar, the tabs and the new-tab button search for them (eventFilter, as in Everything).
    for (QWidget *target : {static_cast<QWidget *>(menuBar()), static_cast<QWidget *>(m_tabs), static_cast<QWidget *>(m_newTab), m_tabs->parentWidget()}) {
        target->setAcceptDrops(true);
        target->installEventFilter(this);
    }
    m_search->setFocus();
}

QString MainWindow::tabText(int index) const { return m_tabs->tabText(index); }

// A tab as it is kept between runs: one element of a settings array.
void writeTab(QSettings &settings, const TabState &t) {
    settings.setValue(QStringLiteral("query"), t.query);
    settings.setValue(QStringLiteral("findDuplicates"), t.findDuplicates);
    settings.setValue(QStringLiteral("foldersSubfolders"), t.foldersSubfolders);
    settings.setValue(QStringLiteral("filter"), t.filter);
    settings.setValue(QStringLiteral("matchOptions"), t.matchOptions);
    settings.setValue(QStringLiteral("matchCase"), t.matchCase);
    settings.setValue(QStringLiteral("wholeWord"), t.wholeWord);
    settings.setValue(QStringLiteral("matchPath"), t.matchPath);
    settings.setValue(QStringLiteral("regex"), t.regex);
    settings.setValue(QStringLiteral("sortColumn"), t.sortColumn);
    settings.setValue(QStringLiteral("sortOrder"), t.sortOrder);
}

QVector<TabState> readTabs(AppSettings &settings, const QString &array, int filterCount) {
    QVector<TabState> states;
    const int n = settings.beginReadArray(array);
    for (int i = 0; i < n; ++i) {
        settings.setArrayIndex(i);
        TabState t;
        t.query = settings.value(QStringLiteral("query")).toString();
        t.findDuplicates = settings.value(QStringLiteral("findDuplicates")).toString();
        if (!validDuplicateProperty(t.findDuplicates)) t.findDuplicates.clear();
        t.foldersSubfolders = settings.value(QStringLiteral("foldersSubfolders"), true).toBool();
        t.filter = qBound(0, settings.value(QStringLiteral("filter")).toInt(), filterCount - 1);
        t.matchOptions = qBound(0, settings.value(QStringLiteral("matchOptions")).toInt(), 31);
        t.matchCase = settings.value(QStringLiteral("matchCase")).toBool();
        t.wholeWord = settings.value(QStringLiteral("wholeWord")).toBool();
        t.matchPath = settings.value(QStringLiteral("matchPath")).toBool();
        t.regex = settings.value(QStringLiteral("regex")).toBool();
        t.sortColumn = qBound(0, settings.value(QStringLiteral("sortColumn")).toInt(), ResultModel::ColumnCount - 1);
        t.sortOrder = qBound(0, settings.value(QStringLiteral("sortOrder")).toInt(), 1);
        states.append(t);
    }
    settings.endArray();
    return states;
}

void MainWindow::restoreTabs() {
    AppSettings settings;
    loadClosedTabs();
    QVector<TabState> states;
    // What the last run ended with, whether or not this run opens it again.
    m_previousSession = readTabs(settings, QStringLiteral("tabs"), m_filter->count());
    // A window opened from a running program starts with one tab of the Home settings, not with the last session's tabs.
    if (m_options.restoreTabs && !m_secondary) {
        states = m_previousSession;
        m_sessionRestored = !states.isEmpty();
    }
    if (states.isEmpty()) {
        TabState t;
        // What the last run ended with is the "last value" of the settings Options > Home leaves open.
        if (!m_previousSession.isEmpty()) {
            const TabState &last = m_previousSession.last();
            t.sortColumn = last.sortColumn;
            t.sortOrder = last.sortOrder;
            t.filter = last.filter;
            if (m_options.homeSearchLast) t.query = last.query;
        } else {
            t.sortColumn = m_options.sortColumn;
            t.sortOrder = m_options.sortOrder;
        }
        if (!m_options.homeSearchLast) t.query = m_options.homeSearch;
        applyHome(t);
        states.append(t);
        QTimer::singleShot(0, this, [this] { if (!m_tabArrived) applyHomeView(); });
    }
    m_switching = true;
    m_states = states;
    for (const TabState &t : m_states) m_tabs->addTab(tabTitleFor(t));
    m_currentTab = m_options.restoreTabs && !m_secondary ? qBound(0, settings.value(QStringLiteral("currentTab")).toInt(), m_states.size() - 1) : 0;
    m_tabs->setCurrentIndex(m_currentTab);
    m_switching = false;
    loadTabState(m_currentTab);
    updateTabBarVisible();
}

void MainWindow::saveTabState() {
    if (m_currentTab < 0 || m_currentTab >= m_states.size()) return;
    TabState &t = m_states[m_currentTab];
    t.query = m_search->text();
    t.findDuplicates = m_findDuplicates;
    t.folders = m_folders;
    t.foldersSubfolders = m_foldersSubfolders;
    t.filter = m_filter->currentIndex();
    t.matchOptions = matchOptionBits(false);
    t.matchCase = m_matchCase->isChecked();
    t.wholeWord = m_wholeWord->isChecked();
    t.matchPath = m_matchPath->isChecked();
    t.regex = m_regex->isChecked();
    t.sortColumn = m_sortColumn;
    t.sortOrder = m_sortOrder;
    // Where the list is, if it shows the results of what the tab now holds.
    // (Not when the same search is being made anew: nothing is selected in what it brings, #368.)
    const bool anew = m_model->isSearching() && !m_keepSelection && !m_hasPendingView;
    t.resultsKey = !anew && m_resultsKey == viewKey() ? m_resultsKey : QString();
    t.scroll = activeView()->verticalScrollBar()->value();
    noteView(m_view, m_model, &t);
    // Files still looked for in the list are not selected in it yet.
    if (m_hasPicked) {
        t.files = m_picked;
        t.filesKnown = m_pickedLost == 0;
    }
    if (!m_soughtCurrent.path.isEmpty()) t.currentFile = m_soughtCurrent;
}

QString MainWindow::viewKey() const {
    return QStringLiteral("%1\x1f%2\x1f%3\x1f%4")
        .arg(searchQuery())
        .arg((searchFlags() & ~(ev::KeepSelection | ev::Descending)) | (matchOptionBits() << 8) | (searchRuleBits() << 16))
        .arg(sortKey())
        .arg(static_cast<int>(m_sortOrder));
}

void MainWindow::loadTabState(int index) {
    applyTabState(m_states[index]);
    showChosenFolders();
    updateTabTitle(index);
}

// A tab's search, options and order into the window's own controls.
void MainWindow::applyTabState(const TabState &state) {
    TabState t = state;
    m_findDuplicates = t.findDuplicates;
    m_folders = t.folders;
    m_foldersSubfolders = t.foldersSubfolders;
    t.filter = qBound(0, t.filter, qMax(0, m_filter->count() - 1));
    {
        const QSignalBlocker a(m_search), b(m_filter), c(m_matchCase), d(m_wholeWord), e(m_matchPath), f(m_regex);
        m_search->setText(t.query);
        m_filter->setCurrentIndex(t.filter);
        for (int i = 0; i < 5; ++i) {
            const QSignalBlocker blocker(m_matchActions[i]);
            m_matchActions[i]->setChecked(t.matchOptions & (1 << i));
        }
        m_matchCase->setChecked(t.matchCase);
        m_wholeWord->setChecked(t.wholeWord);
        m_matchPath->setChecked(t.matchPath);
        m_regex->setChecked(t.regex);
    }
    // The text was set with its signals blocked, so the clear/search icon did not hear about it.
    updateSearchIcon();
    updateHistoryActions();
    syncFilterViews();
    m_sortColumn = t.sortColumn;
    m_sortOrder = static_cast<Qt::SortOrder>(t.sortOrder);
    m_view->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    m_debounce.stop();
    m_typed = false;
}

void MainWindow::updateTabTitle(int index) {
    if (index < 0 || index >= m_tabs->count() || m_switching) return;
    TabState now;
    now.query = m_search->text();
    now.folders = m_folders;
    m_tabs->setTabToolTip(index, fullQuery());
    m_tabs->setTabText(index, tabTitleFor(now));
}

void MainWindow::updateTabBarVisible() {
    const bool show = m_options.alwaysShowTabs || m_tabs->count() > 1 || m_panes.size() > 1;
    m_tabs->setVisible(show);
    m_tabSpace->setVisible(show);
#ifdef Q_OS_WIN
    m_newTab->parentWidget()->setVisible(show);
#else
    m_newTab->setVisible(show);
#endif
}

void MainWindow::onTabChanged(int index) {
    if (m_switching || index < 0 || index >= m_states.size()) return;
    rememberSearch();
    saveTabState();
    m_currentTab = index;
    loadTabState(index);
    m_pendingView = m_states[index];
    m_hasPendingView = !m_pendingView.resultsKey.isEmpty();
    runSearch();
}

void MainWindow::setCurrentTab(int index) {
    if (index >= 0 && index < m_states.size()) m_tabs->setCurrentIndex(index);
}

int MainWindow::filterCount() const { return m_filter->count(); }

void MainWindow::setFilter(int index) { m_filter->setCurrentIndex(index); }

void MainWindow::duplicateTab(int index) {
    if (index < 0 || index >= m_states.size()) return;
    saveTabState();
    const TabState t = m_states[index];
    m_switching = true;
    m_states.insert(index + 1, t);
    m_tabs->insertTab(index + 1, QString());
    m_tabs->setCurrentIndex(index + 1);
    m_currentTab = index + 1;
    m_switching = false;
    loadTabState(m_currentTab);
    updateTabBarVisible();
    runSearch();
}

void MainWindow::tabMenu(const QPoint &where) {
    showTabMenu(m_tabs->tabAt(where), m_tabs->mapToGlobal(where));
}

void MainWindow::showTabMenu(int at, const QPoint &global) {
    loadClosedTabs();
    // The menu bar and tab headers share commands for the target tab, bars and side panes.
    const int current = at >= 0 ? at : m_tabs->currentIndex();
    QMenu menu(this);
    menu.addAction(QStringLiteral("New &Tab"), this, [this] { newTab(); });
    menu.addSeparator();
    menu.addAction(QStringLiteral("&Duplicate Tab"), this, [this, current] { duplicateTab(current); });
    menu.addAction(I18n::text("Move Tab to New Window"), this, [this, current] { moveTabToNewWindow(m_host->id, current); })->setEnabled(tabCount() > 1 || paneCount() > 1);
    menu.addSeparator();
    QAction *reopen = menu.addAction(QStringLiteral("Re&open Closed Tab"), this, [this] { reopenClosedTab(0); });
    reopen->setEnabled(!m_closedTabs.isEmpty());
    menu.addSeparator();
    menu.addAction(m_menuBarAction);
    menu.addAction(m_filterBarAction);
    menu.addAction(m_statusBarAction);
    menu.addSeparator();
    menu.addAction(m_foldersDock->toggleViewAction());
    menu.addAction(m_bookmarksDock->toggleViewAction());
    menu.addAction(m_filtersDock->toggleViewAction());
    menu.addAction(m_previewAction);
    if (at >= 0) {
        menu.addSeparator();
        menu.addAction(I18n::text("Close Tab"), this, [this, at] { closeTab(at); });
        QAction *others = menu.addAction(I18n::text("Close Other Tabs"), this, [this, at] {
            while (tabCount() > at + 1) closeTab(tabCount() - 1);
            for (int i = at - 1; i >= 0; --i) closeTab(i);
        });
        others->setEnabled(tabCount() > 1);
        QAction *right = menu.addAction(I18n::text("Close Tabs to the Right"), this, [this, at] {
            while (tabCount() > at + 1) closeTab(tabCount() - 1);
        });
        right->setEnabled(at < tabCount() - 1);
    }
    // The split view: more than one pane, each with tabs of its own.
    menu.addSeparator();
    QMenu *split = menu.addMenu(I18n::text("Split View"));
    split->addAction(I18n::text("Split Right"), this, [this] { splitView(Qt::Horizontal); })->setEnabled(splitPermitted(m_host, Qt::Horizontal, nullptr));
    split->addAction(I18n::text("Split Down"), this, [this] { splitView(Qt::Vertical); })->setEnabled(splitPermitted(m_host, Qt::Vertical, nullptr));
    split->addSeparator();
    split->addAction(I18n::text("Close Pane"), this, [this] { closePane(); })->setEnabled(paneCount() > 1);
    split->addAction(I18n::text("Merge All Panes"), this, [this] { unsplit(); })->setEnabled(paneCount() > 1);
    menu.exec(global);
}

// A right click on the status bar: the file list and ETP commands, the index updates and omissions, the match
// options and the filters, as E0's shows them. They are the same actions as in the menus.
void MainWindow::statusMenu(const QPoint &where) {
    QMenu menu(this);
    menu.addAction(m_openFileListAction);
    menu.addAction(m_closeFileList);
    menu.addSeparator();
    menu.addAction(m_connectEtpAction);
    menu.addAction(m_disconnectEtpAction);
    menu.addSeparator();
    for (int mode : {0, 1, 2}) menu.addAction(m_updateActions[mode]);
    menu.addSeparator();
    menu.addAction(m_omitAction);
    menu.addAction(m_tempOmitAction);
    menu.addSeparator();
    for (QAction *a : {m_matchCase, m_matchActions[0], m_wholeWord, m_matchPath}) menu.addAction(a);
    menu.addSeparator();
    for (int i = 1; i <= 4; ++i) menu.addAction(m_matchActions[i]);
    menu.addSeparator();
    menu.addAction(m_regex);
    menu.addSeparator();
    for (QAction *a : m_filterActions) menu.addAction(a);
    menu.exec(mapToGlobal(where));
}

void MainWindow::pushUndo(const QString &text, bool move, const QList<QPair<QString, QString>> &pairs, bool trash, const QDateTime &began) {
    m_undo.append({text, move, pairs, QDateTime::currentDateTime(), trash, began});
    m_redo.clear();  // a new action ends what could be redone
    // The newest is always kept; of the others what is worth its memory (about 50 MB).
    qsizetype items = pairs.size();
    int kept = 1;
    while (kept < 50 && kept < m_undo.size() && (items += m_undo[m_undo.size() - 1 - kept].pairs.size()) <= 200000) ++kept;
    m_undo.remove(0, m_undo.size() - kept);
    updateUndoActions();
}

void MainWindow::onFilesTaken(const QList<QPair<QString, QString>> &pairs, bool move) {
    pushUndo(move ? QStringLiteral("move") : QStringLiteral("copy"), move, pairs, false);
    m_undo.last().bySystem = true;
    activeView()->setFocus();  // so that Undo is not the search box's
}

QStringList MainWindow::pathsOf(const UndoStep &step) {
    QStringList paths;
    for (const auto &[from, to] : step.pairs) {
        paths << from;
        if (!to.isEmpty()) paths << to;
    }
    return paths;
}

bool MainWindow::undo() { return undoAt(static_cast<int>(m_undo.size()) - 1); }

bool MainWindow::undoAt(int index) {
    if (index < 0 || index >= m_undo.size() || !reachable(pathsOf(m_undo[index]))) return false;
    const UndoStep step = m_undo.takeAt(index);
    // Where its files went is not known (a name was there already, and Windows asked): nothing is done, and nothing said.
    if (std::all_of(step.pairs.begin(), step.pairs.end(), [](const auto &pair) { return pair.second.isEmpty(); })) {
        updateUndoActions();
        return true;
    }
    QList<QPair<QString, QString>> back;
    QStringList failed;
    int trashed = 0;
    LongAction progress(this, I18n::text("Undoing..."), step.pairs.size());
    const auto within = [&progress](const QString &name, qint64 done, qint64 size) { return progress.within(name, done, size); };
    Files::Originals originals;
    int i = static_cast<int>(step.pairs.size()) - 1;
    for (; i >= 0 && progress.next(); --i) {
        const QString &from = step.pairs[i].first, &to = step.pairs[i].second;
        Files::Transfer how;
        how.step = within;
        how.originals = &originals;
        bool ok = false;
        if (to.isEmpty()) continue;
        if (step.move) {
            // The place it came from must be free, and is not taken from what came there since.
            ok = Files::taken(to) && Files::move(to, from, &how);
        } else if (Files::taken(to)) {
            // A copy somebody has worked on since is not thrown away.
            const bool changed = !step.bySystem && Files::changedSince(to, step.when, step.began);
            ok = changed || step.bySystem ? Files::trash(to, nullptr) : Files::remove(to);
            if (ok && changed) ++trashed;
        }
        if (how.cancelled) break;
        if (ok) back.append(step.pairs[i]);
        else failed << QFileInfo(to).fileName();
    }
    Files::Transfer ending;
    ending.step = within;
    failed << originals.remove(ending);
    if (step.trash)
        for (const auto &pair : std::as_const(back))
            if (!Files::taken(pair.second)) Files::forgetTrashed(pair.second);
    QString text = I18n::text("Undone: %1").arg(back.size());
    if (trashed > 0) text += QStringLiteral("; ") + I18n::text("In the trash, since it was changed: %1").arg(trashed);
    if (!failed.isEmpty()) text += QStringLiteral("; ") + I18n::text("Could not undo: %1").arg(Behavior::few(failed));
    sayDone(text, !failed.isEmpty());
    if (!back.isEmpty()) {
        std::reverse(back.begin(), back.end());
        m_redo.append({step.text, step.move, back, step.when, step.trash, step.began});
    }
    // Cancelled: the rest can still be undone.
    if (i >= 0) m_undo.insert(qMin<qsizetype>(index, m_undo.size()), {step.text, step.move, step.pairs.mid(0, i + 1), step.when, step.trash, step.began, step.bySystem});
    updateUndoActions();
    QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
    return true;
}

// The last undone action, done again: moves are made again, copies copied again.
bool MainWindow::redo() {
    if (m_redo.isEmpty() || !reachable(pathsOf(m_redo.last()))) return false;
    const UndoStep step = m_redo.takeLast();
    QStringList failed;
    QList<QPair<QString, QString>> made;
    const QDateTime began = QDateTime::currentDateTime();
    LongAction progress(this, I18n::text("Redoing..."), step.pairs.size());
    const auto within = [&progress](const QString &name, qint64 done, qint64 size) { return progress.within(name, done, size); };
    Files::Originals originals;
    qsizetype i = 0;
    for (; i < step.pairs.size() && progress.next(); ++i) {
        const auto &[from, to] = step.pairs[i];
        QString where = to;
        Files::Transfer how;
        how.step = within;
        how.originals = &originals;
        bool ok = false;
        if (step.trash) ok = Files::taken(from) && Files::trash(from, &where);
        else if (step.move) ok = Files::taken(from) && Files::move(from, to, &how);
        else ok = Files::taken(from) && Files::copy(from, to, &how);
        if (how.cancelled) break;
        if (ok) made.append({from, where});
        else failed << QFileInfo(from).fileName();
    }
    Files::Transfer ending;
    ending.step = within;
    failed << originals.remove(ending);
    QString text = I18n::text("Redone: %1").arg(made.size());
    if (!failed.isEmpty()) text += QStringLiteral("; ") + I18n::text("Could not redo: %1").arg(Behavior::few(failed));
    sayDone(text, !failed.isEmpty());
    if (!made.isEmpty()) m_undo.append({step.text, step.move, made, QDateTime::currentDateTime(), step.trash, step.move ? QDateTime() : began});
    // Cancelled: the rest can still be done.
    if (i < step.pairs.size()) m_redo.append({step.text, step.move, step.pairs.mid(i), step.when, step.trash, step.began});
    updateUndoActions();
    QTimer::singleShot(500, this, [this] { refreshKeepingSelection(); });
    return true;
}

void MainWindow::updateUndoActions() {
    if (m_undoAction) m_undoAction->setEnabled(!m_undo.isEmpty());
    if (m_redoAction) m_redoAction->setEnabled(!m_redo.isEmpty());
}

void MainWindow::showUndoHistory() {
    QList<UndoHistoryDialog::Entry> entries;
    for (int i = 0; i < m_undo.size(); ++i) {
        const UndoStep &step = m_undo[i];
        QString action = step.text;
        if (!action.isEmpty()) action[0] = action[0].toUpper();
        for (const auto &[from, to] : step.pairs)
            if (!to.isEmpty()) entries.append({i, step.when, action, QFileInfo(from).fileName(), QFileInfo(from).absolutePath(), QFileInfo(to).fileName(), QFileInfo(to).absolutePath()});
    }
    UndoHistoryDialog dialog(entries, this);
    if (dialog.exec() != QDialog::Accepted) return;
    QList<int> steps = dialog.chosenSteps();
    std::sort(steps.begin(), steps.end(), std::greater<int>());  // from the newest, so the numbers of the others hold
    for (int step : steps) undoAt(step);
}

void MainWindow::openFolder(const QString &folder) {
    if (!reachable({folder})) return;
    const QString command = m_options.externalFileManager.trimmed();
    if (!command.isEmpty()) {
        QStringList parts = QProcess::splitCommand(command);
        bool placed = false;
        for (QString &p : parts)
            if (p.contains(QLatin1String("$path"))) {
                p.replace(QLatin1String("$path"), folder);
                placed = true;
            }
        if (!placed) parts << folder;
        if (!parts.isEmpty()) {
            const QString program = parts.takeFirst();
            if (Files::start(program, parts)) return;
            setStatus(I18n::text("Could not start %1").arg(program), true);
        }
    }
    QDesktopServices::openUrl(Files::url(folder));
}

QString MainWindow::optionsText() const {
    QStringList on;
    const quint8 flags = searchFlags();
    if (flags & ev::MatchCase) on << QStringLiteral("Case");
    if (flags & ev::WholeWord) on << QStringLiteral("Whole word");
    if (flags & ev::MatchPath) on << QStringLiteral("Path");
    if (flags & ev::Regex) on << QStringLiteral("Regex");
    const int bits = matchOptionBits();
    if (bits & 1) on << QStringLiteral("Diacritics");
    if (bits & 2) on << QStringLiteral("Prefix");
    if (bits & 4) on << QStringLiteral("Suffix");
    if (bits & 8) on << QStringLiteral("Ignore punctuation");
    if (bits & 16) on << QStringLiteral("Ignore white-space");
    return on.join(QStringLiteral(", "));
}

void MainWindow::setFrameWindowFlag(Qt::WindowType flag, bool on) {
    if (windowFlags().testFlag(flag) == on || updateWaylandWindowFlag(this, flag, on)) return;
    const bool wasVisible = isVisible();
    QPointer<OptionsDialog> options;
    if (wasVisible && QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        for (auto *dialog : findChildren<OptionsDialog *>(Qt::FindDirectChildrenOnly)) {
            if (dialog->isVisible()) { options = dialog; break; }
        }
    }
    // Wayland discards a dialog's transient link when its owner's surface is unmapped.
    // Show the same dialog after remapping the owner so Qt can send the new parent surface.
    QPointer<QWidget> focus = options ? options->focusWidget() : nullptr;
    if (options) options->hide();
    setWindowFlag(flag, on);
    if (wasVisible) show();
    if (options) {
        options->show();
        if (focus) focus->setFocus();
    }
}

void MainWindow::setAlwaysOnTop(bool on) {
    setFrameWindowFlag(Qt::WindowStaysOnTopHint, on);
}

int MainWindow::jumpTo(const QString &text) {
    const int total = m_model->rowCount();
    if (text.isEmpty() || total == 0) return -1;
    const bool finding = std::exchange(m_finding, true);
    const auto settled = qScopeGuard([&] { m_finding = finding; });
    auto name = [&](int i) -> QString {
        const ev::Row *r = m_model->waitForRow(i);
        return r ? QString::fromUtf8(r->name()) : QString();
    };
    auto starts = [&](int i) { return name(i).startsWith(text, Qt::CaseInsensitive); };
    int found = -1;
    if (m_sortColumn == ResultModel::Name) {
        // Sorted by name: the first row not before the text, by halving; the service's order ignores accents,
        // so the few rows after it are looked at too.
        const bool descending = m_sortOrder == Qt::DescendingOrder;
        int lo = 0, hi = total;
        while (lo < hi) {
            const int mid = lo + (hi - lo) / 2;
            const int c = QString::compare(name(mid).left(text.size()), text, Qt::CaseInsensitive);
            if (descending ? c > 0 : c < 0) lo = mid + 1;
            else hi = mid;
        }
        for (int i = qMax(0, lo - 2); i < qMin(total, lo + 8); ++i)
            if (starts(i)) {
                found = i;
                break;
            }
    }
    if (found < 0) {
        // Any other order: the rows that are here.
        for (int i = 0; i < total && found < 0; ++i) {
            const ev::Row *r = m_model->loadedRow(i);
            if (r && QString::fromUtf8(r->name()).startsWith(text, Qt::CaseInsensitive)) found = i;
        }
    }
    if (found >= 0) {
        selectOnly(found);
        activeView()->scrollTo(m_model->index(found, ResultModel::Name), QAbstractItemView::PositionAtCenter);
    }
    return found;
}

void MainWindow::typeToJump(const QString &typed, bool backspace) {
    if (backspace) m_jump.chop(1);
    else m_jump += typed;
    m_jumpTimer.start();
    if (m_jump.isEmpty()) return;
    const int at = jumpTo(m_jump);
    setStatus(at >= 0 ? I18n::text("Jump to: %1").arg(m_jump) : I18n::text("Not found: %1").arg(m_jump), false);
}

// Details (0), or thumbnails of this many pixels (32 to 256; anything between is allowed, as in Everything).
void MainWindow::setThumbnailSize(int pixels) {
    if (pixels > 0) pixels = qBound(static_cast<int>(Options::MinThumbnail), pixels, static_cast<int>(Options::MaxThumbnail));
    else pixels = 0;
    if (pixels == m_options.thumbnailSize) return;
    // Keep the current row in view through the change of row height.
    const QModelIndex keep = m_view->currentIndex();
    const bool inView = keep.isValid() && activeView()->viewport()->rect().intersects(activeView()->visualRect(activeView() == m_view ? keep : keep.siblingAtColumn(ResultModel::Name)));
    Options o = m_options;
    o.thumbnailSize = pixels;
    if (pixels > 0) o.lastThumbnailSize = pixels;
    if (pixels > 0 && m_options.thumbnailSize > 0) {
        // From one size to another, a step of the wheel after the other: the rest of the options is as it was.
        const Options before = m_options;
        m_options = o;
        m_model->setThumbnailSize(pixels);
        showThumbnailSize();
        o.save();
        tellOptions(before, o);
        // (The files at the top stay there by themselves.)
        if (inView) activeView()->scrollTo(keep.siblingAtColumn(ResultModel::Name));
        return;
    }
    keepOptions(o);
    if (keep.isValid()) activeView()->scrollTo(keep.siblingAtColumn(ResultModel::Name), QAbstractItemView::PositionAtCenter);
}

#ifdef Q_OS_WIN
bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result) {
    auto *msg = static_cast<MSG *>(message);
    // An open Windows context menu fills its own submenus (Open with, Send to) from these messages.
    if (msg && ShellMenu::handleMessage(message, result)) return true;
    // The frameless window keeps the caption styles (applySnapFrame) and draws no frame for them: the whole window is
    // client area. A maximized window still hangs its invisible frame off the screen, so that much is taken off.
    if (msg && msg->message == WM_NCCALCSIZE && msg->wParam && windowFlags().testFlag(Qt::FramelessWindowHint)) {
        auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
        if (IsZoomed(msg->hwnd)) {
            const UINT dpi = GetDpiForWindow(msg->hwnd);
            const int padded = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            const int x = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + padded;
            const int y = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + padded;
            params->rgrc[0].left += x;
            params->rgrc[0].right -= x;
            params->rgrc[0].top += y;
            params->rgrc[0].bottom -= y;
        }
        if (result) *result = 0;
        return true;
    }
    if (msg && eventType == QByteArrayLiteral("windows_generic_MSG") && m_titleBar && m_titleBar->integrated()) {
        QAbstractButton *maximize = m_titleBar->maximizeButton();
        if (maximize && maximize->isVisible()) {
            if (auto *button = qobject_cast<TitleButton *>(maximize)) {
                switch (msg->message) {
                case WM_NCHITTEST: {
                    // The point is in physical screen pixels; make it window-relative before scaling, so a window on
                    // a second screen with another scale maps right too.
                    POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
                    if (!ScreenToClient(msg->hwnd, &point)) break;
                    const qreal dpr = devicePixelRatioF();
                    const QPoint local(qFloor(point.x / dpr), qFloor(point.y / dpr));
                    if (button->rect().contains(button->mapFrom(this, local))) {
                        if (result) *result = HTMAXBUTTON;
                        return true;
                    }
                    break;
                }
                case WM_NCMOUSEMOVE: {
                    // Ask for WM_NCMOUSELEAVE, so the hover look goes when the pointer leaves the window from here.
                    TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT, msg->hwnd, 0};
                    TrackMouseEvent(&track);
                    button->setNonClientState(msg->wParam == HTMAXBUTTON, false);
                    return false;
                }
                case WM_NCMOUSELEAVE:
                    button->setNonClientState(false, false);
                    return false;
                case WM_NCLBUTTONDOWN:
                    if (msg->wParam == HTMAXBUTTON) {
                        button->setNonClientState(true, true);
                        if (result) *result = 0;
                        return true;
                    }
                    break;
                case WM_NCLBUTTONUP:
                    if (msg->wParam == HTMAXBUTTON) {
                        button->setNonClientState(true, false);
                        m_titleBar->toggleMaximized();
                        if (result) *result = 0;
                        return true;
                    }
                    break;
                default:
                    break;
                }
            }
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::applySnapFrame() {
    // Qt makes a frameless window a bare popup. Windows offers Snap Layouts, the snap and maximize animations and the
    // taskbar's window menu only to a window with a caption and a maximize box, so those styles are put back;
    // WM_NCCALCSIZE (nativeEvent) keeps Windows from drawing anything for them.
    if (!windowFlags().testFlag(Qt::FramelessWindowHint) || !windowHandle() || !windowHandle()->handle()) return;
    const auto hwnd = reinterpret_cast<HWND>(winId());
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR want = style | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    if (want == style) return;
    SetWindowLongPtrW(hwnd, GWL_STYLE, want);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
#endif

int MainWindow::columnsFitWidth() const {
    int columns = 0;
    for (int column = 0; column < m_view->model()->columnCount(); ++column)
        if (!m_view->isColumnHidden(column)) columns += m_view->columnWidth(column);
    const QMargins margins = centralWidget()->layout() ? centralWidget()->layout()->contentsMargins() : QMargins();
    return columns + 2 * m_view->frameWidth() + style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, m_view) + margins.left() + margins.right();
}
