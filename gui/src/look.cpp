#include "look.h"

namespace Look {

const QList<Part> &parts() {
    static const QList<Part> list = {
        {"all", "(Default)", {{"normal", "Normal"}}},
        {"bookmarks", "Bookmarks Sidebar", {{"normal", "Normal"}}},
        {"filterbar", "Filter Bar", {{"normal", "Normal"}}},
        {"filters", "Filters Sidebar", {{"normal", "Normal"}}},
        {"findbar", "Find Bar", {{"normal", "Normal"}}},
        {"folders", "Folders Sidebar", {{"normal", "Normal"}}},
        {"header", "Header", {{"normal", "Normal"}}},
        {"menu", "Menu", {{"normal", "Normal"}}},
        {"preview", "Preview", {{"normal", "Normal"}}},
        {"list",
         "Result List",
         {{"normal", "Normal"},
          {"alternate", "Alternate row"},
          {"selected", "Selected"},
          {"inactive", "Selected, window not active"},
          {"mouseover", "Mouseover"},
          {"terms", "Highlighted search terms"},
          {"sort", "Current sort column"}}},
        {"search", "Search Edit", {{"normal", "Normal"}}},
        {"status", "Status Bar", {{"normal", "Normal"}}},
        {"tabs", "Tabs", {{"normal", "Normal"}}},
    };
    return list;
}

QString key(const QString &theme, const QString &part, const QString &state, const QString &prop) {
    return theme + QLatin1Char('/') + part + QLatin1Char('/') + state + QLatin1Char('/') + prop;
}

QString colorText(const QColor &c) { return c.isValid() ? c.name(QColor::HexRgb) : QString(); }
QString hexColorText(const QString &text) {
    const QString value = text.trimmed();
    return value.size() == 7 && value.startsWith(QLatin1Char('#')) && QColor(value).isValid() ? value.toLower() : QString();
}

static QColor lookup(const Map &look, const QString &theme, const QString &part, const QString &state, const QString &prop) {
    const QColor c(look.value(key(theme, part, state, prop)));
    return c.isValid() ? c : QColor();
}

QColor color(const Map &look, const QString &theme, const QString &part, const QString &state, const QString &prop) {
    QColor c = lookup(look, theme, part, state, prop);
    if (!c.isValid() && state == QLatin1String("normal") && part != QLatin1String("all")) c = lookup(look, theme, QStringLiteral("all"), state, prop);
    return c;
}

int bold(const Map &look, const QString &theme, const QString &part, const QString &state) {
    auto one = [&](const QString &p) {
        const QString v = look.value(key(theme, p, state, QStringLiteral("bold")));
        return v == QLatin1String("1") ? 1 : (v == QLatin1String("0") ? 0 : -1);
    };
    int b = one(part);
    if (b < 0 && state == QLatin1String("normal") && part != QLatin1String("all")) b = one(QStringLiteral("all"));
    return b;
}

QFont font(const Map &look, const QString &theme, const QString &part, const QFont &base) {
    QFont f = base;
    QString v = look.value(key(theme, part, QStringLiteral("font"), QStringLiteral("face")));
    if (v.isEmpty() && part != QLatin1String("all")) v = look.value(key(theme, QStringLiteral("all"), QStringLiteral("font"), QStringLiteral("face")));
    // "Family|size"; either may be empty.
    const QString family = v.section(QLatin1Char('|'), 0, 0);
    const int size = v.section(QLatin1Char('|'), 1, 1).toInt();
    if (!family.isEmpty()) f.setFamily(family);
    if (size > 0) f.setPointSize(size);
    const int b = bold(look, theme, part, QStringLiteral("normal"));
    if (b >= 0) f.setBold(b == 1);
    return f;
}

QColor accent(const Map &look, const QString &theme) { return lookup(look, theme, QStringLiteral("all"), QStringLiteral("accent"), QStringLiteral("bg")); }

namespace {
QString rule(const QString &selector, const QColor &fg, const QColor &bg, int bold = -1) {
    QString body;
    if (fg.isValid()) body += QStringLiteral("color: %1; ").arg(colorText(fg));
    if (bg.isValid()) body += QStringLiteral("background-color: %1; ").arg(colorText(bg));
    if (bold >= 0) body += QStringLiteral("font-weight: %1; ").arg(bold ? QStringLiteral("bold") : QStringLiteral("normal"));
    return body.isEmpty() ? QString() : QStringLiteral("%1 { %2}\n").arg(selector, body);
}
}  // namespace

QString listStyleSheet(const Map &look, const QString &theme, bool mouseover) {
    const QString list = QStringLiteral("list");
    auto c = [&](const char *state, const char *prop) { return color(look, theme, list, QString::fromLatin1(state), QString::fromLatin1(prop)); };
    QString css;
    const QColor fg = c("normal", "fg"), bg = c("normal", "bg");
    QColor alt = c("alternate", "bg");
    if (!alt.isValid() && bg.isValid()) alt = bg.lightness() < 128 ? bg.lighter(112) : bg.darker(104);
    QString view;
    if (fg.isValid()) view += QStringLiteral("color: %1; ").arg(colorText(fg));
    if (bg.isValid()) view += QStringLiteral("background-color: %1; ").arg(colorText(bg));
    if (alt.isValid()) view += QStringLiteral("alternate-background-color: %1; ").arg(colorText(alt));
    // The accent is the selection's color unless the Selected state has one.
    QColor selBg = c("selected", "bg");
    if (!selBg.isValid()) selBg = accent(look, theme);
    const QColor selFg = c("selected", "fg");
    if (selBg.isValid()) view += QStringLiteral("selection-background-color: %1; ").arg(colorText(selBg));
    if (selFg.isValid()) view += QStringLiteral("selection-color: %1; ").arg(colorText(selFg));
    if (!view.isEmpty()) css += QStringLiteral("QTableView, QListView { %1}\n").arg(view);
    css += rule(QStringLiteral("QTableView::item:selected:!active, QListView::item:selected:!active"), c("inactive", "fg"), c("inactive", "bg"));
    const int selBold = bold(look, theme, list, QStringLiteral("selected"));
    if (selBold >= 0) css += rule(QStringLiteral("QTableView::item:selected, QListView::item:selected"), QColor(), QColor(), selBold);
    if (mouseover) {
        QColor hoverBg = c("mouseover", "bg");
        QString body = QStringLiteral("background: %1; ").arg(hoverBg.isValid() ? colorText(hoverBg) : QStringLiteral("palette(midlight)"));
        if (c("mouseover", "fg").isValid()) body += QStringLiteral("color: %1; ").arg(colorText(c("mouseover", "fg")));
        const int b = bold(look, theme, list, QStringLiteral("mouseover"));
        if (b >= 0) body += QStringLiteral("font-weight: %1; ").arg(b ? QStringLiteral("bold") : QStringLiteral("normal"));
        css += QStringLiteral("QTableView::item:hover, QListView::item:hover { %1}\n").arg(body);
    }
    return css;
}

QString searchStyleSheet(const Map &look, const QString &theme) {
    return rule(QStringLiteral("QLineEdit"), color(look, theme, QStringLiteral("search"), QStringLiteral("normal"), QStringLiteral("fg")),
                color(look, theme, QStringLiteral("search"), QStringLiteral("normal"), QStringLiteral("bg")));
}

QString partStyleSheet(const Map &look, const QString &theme, const QString &part, const QString &selector) {
    const QString normal = QStringLiteral("normal");
    return rule(selector, color(look, theme, part, normal, QStringLiteral("fg")), color(look, theme, part, normal, QStringLiteral("bg")), bold(look, theme, part, normal));
}

QString statusStyleSheet(const Map &look, const QString &theme) {
    return QStringLiteral("QStatusBar::item { border: 0; }\n"
                          "QStatusBar QLabel, QStatusBar QToolButton { padding-left: 3px; padding-right: 3px; }\n"
                          "QStatusBar QLabel[statusFirst=\"true\"] { padding-left: 0; }\n") +
           rule(QStringLiteral("QStatusBar, QStatusBar QLabel"), color(look, theme, QStringLiteral("status"), QStringLiteral("normal"), QStringLiteral("fg")),
                color(look, theme, QStringLiteral("status"), QStringLiteral("normal"), QStringLiteral("bg")));
}

}  // namespace Look
