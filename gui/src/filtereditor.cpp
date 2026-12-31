#include "i18n.h"
#include "filtereditor.h"
#include "tooltips.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "choices.h"
#include "spoken.h"

namespace {
// Backspace clears the shortcut; the box would otherwise record it as the key.
class ShortcutEdit final : public QKeySequenceEdit {
public:
    using QKeySequenceEdit::QKeySequenceEdit;

protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Backspace && event->modifiers() == Qt::NoModifier) {
            clear();
            return;
        }
        QKeySequenceEdit::keyPressEvent(event);
    }
};
}  // namespace

FilterEditor::FilterEditor(const Filter &start, QWidget *parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("Filter"));
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
#ifdef Q_OS_WIN
    form->setVerticalSpacing(10);
#endif
    m_name = new QLineEdit(start.name);
    form->addRow(I18n::text("&Name:"), m_name);
    auto *layout = new QVBoxLayout(this);
#ifdef Q_OS_WIN
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
#endif
    layout->addLayout(form);
    // Everything's order against ours (case, whole word, path, regex, diacritics, prefix, suffix, punctuation, white-space).
    const QString titles[9] = {I18n::text("Match &case"), I18n::text("Match &diacritics"), I18n::text("Match &whole words"), I18n::text("Match &path"), I18n::text("M&atch prefix"), I18n::text("Matc&h suffix"),
                             I18n::text("I&gnore punctuation"), I18n::text("Ign&ore white-space"), I18n::text("&Regular expressions")};
    const int shown[9] = {0, 4, 1, 2, 5, 6, 7, 8, 3};
    const int have[9] = {start.matchCase, start.wholeWord, start.matchPath, start.regex, start.options[0], start.options[1], start.options[2], start.options[3], start.options[4]};
    for (int row = 0; row < 9; ++row) {
        // A box that is checked turns the option on; one that is not leaves it as the window has it.
        auto *box = new QCheckBox(titles[row]);
        box->setChecked(have[shown[row]] == 1);
        m_options[shown[row]] = box;
        layout->addWidget(box);
    }
    auto *rest = new QFormLayout;
    rest->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
#ifdef Q_OS_WIN
    rest->setVerticalSpacing(10);
#endif
    m_search = new QLineEdit(start.query);
    m_search->setCursorPosition(0);
    rest->addRow(I18n::text("&Search:"), m_search);
    m_columnList = start.columns;
    m_columns = new QComboBox;
    m_columns->addItem(I18n::text("(No change)"));
    m_columns->addItem(I18n::text("Add columns..."));
    m_columns->setToolTip(I18n::text("Temporarily add these columns while this filter is active."));
    m_columns->setCurrentIndex(start.columns.isEmpty() ? 0 : 1);
    if (!start.columns.isEmpty()) m_columns->setItemText(1, Choices::columnsText(start.columns));
    m_select = new QPushButton(I18n::text("Select..."));
    m_select->setEnabled(!start.columns.isEmpty());
    auto *columnsRow = new QHBoxLayout;
    columnsRow->addWidget(m_columns, 1);
    columnsRow->addWidget(m_select);
    auto *columnsLabel = new QLabel(I18n::text("Col&umns:"));
    columnsLabel->setBuddy(m_columns);
    rest->addRow(columnsLabel, columnsRow);
    connect(m_columns, &QComboBox::currentIndexChanged, this, [this](int i) { m_select->setEnabled(i == 1); });
    connect(m_select, &QPushButton::clicked, this, [this] {
        const QList<int> chosen = Choices::pickColumns(this, m_columnList);
        if (chosen.isEmpty()) return;
        m_columnList = chosen;
        m_columns->setItemText(1, Choices::columnsText(chosen));
    });
    m_sort = new QComboBox;
    m_sort->setToolTip(I18n::text("Temporarily set the sort order while this filter is active."));
    Choices::fillSort(m_sort);
    Choices::selectSort(m_sort, start.sortColumn);
    m_order = new QComboBox;
    m_order->addItems({QStringLiteral("Ascending"), QStringLiteral("Descending")});
    setSpokenName(m_order, QStringLiteral("Sort order"));
    m_order->setCurrentIndex(start.sortOrder == Qt::DescendingOrder ? 1 : 0);
    m_order->setEnabled(start.sortColumn >= 0);
    connect(m_sort, &QComboBox::activated, this, [this](int) {
        if (m_sort->currentData().toInt() == -2) {
            const int column = Choices::sortColumnOf(this, m_sort);
            if (column >= 0) Choices::selectSort(m_sort, column);
            else m_sort->setCurrentIndex(0);
        }
        m_order->setEnabled(m_sort->currentData().toInt() >= 0);
    });
    auto *sortRow = new QHBoxLayout;
    sortRow->addWidget(m_sort, 1);
    sortRow->addWidget(m_order);
    auto *sortLabel = new QLabel(I18n::text("Sor&t:"));
    sortLabel->setBuddy(m_sort);
    rest->addRow(sortLabel, sortRow);
    m_view = new QComboBox;
    m_view->setToolTip(I18n::text("Temporarily set the view while this filter is active."));
    Choices::fillView(m_view);
    m_view->setCurrentIndex(qMax(0, m_view->findData(start.view)));
    rest->addRow(I18n::text("&View:"), m_view);
    m_macro = new QLineEdit(start.macro);
    m_macro->setToolTip(I18n::text("A word: typing word: in the search box stands for this filter's search"));
    rest->addRow(I18n::text("&Macro:"), m_macro);
    m_key = new ShortcutEdit(QKeySequence::fromString(start.key, QKeySequence::PortableText));
    m_key->setMaximumSequenceLength(1);
    setSpokenName(m_key, QStringLiteral("&Keyboard shortcut:"));
    rest->addRow(I18n::text("&Keyboard shortcut:"), m_key);
    layout->addLayout(rest);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    connect(m_name, &QLineEdit::textChanged, this, [this] { m_ok->setEnabled(okEnabled()); });
    m_ok->setEnabled(okEnabled());
    auto tip = [](QWidget *widget, const QString &key, int id, const QString &text) { Tooltips::set(widget, text, QStringLiteral("filter/") + key, id); };
    tip(m_name, QStringLiteral("name"), 1000, QStringLiteral("Name of this filter"));
    const int modeIds[] = {1001,1002,1003,1005,1004,1029,1030,1031,1032};
    const char *ruleNames[] = {"case", "whole-word", "path", "regular-expression", "diacritics", "prefix", "suffix", "punctuation", "whitespace"};
    for (int at = 0; at < 9; ++at) tip(m_options[at], QStringLiteral("mode%1").arg(at), modeIds[at], QStringLiteral("Enable %1 matching while this filter is active. Unchecked keeps the window's setting.").arg(QString::fromLatin1(ruleNames[at])));
    tip(m_search, QStringLiteral("search"), 1006, QStringLiteral("Add this query to the search while the filter is active."));
    tip(m_columns, QStringLiteral("columns"), 1034, QStringLiteral("Temporarily add this column set while the filter is active."));
    tip(m_select, QStringLiteral("selectColumns"), 1035, QStringLiteral("Choose the columns to add while this filter is active."));
    tip(m_sort, QStringLiteral("sort"), 1037, QStringLiteral("Temporarily sort by this property while the filter is active."));
    tip(m_order, QStringLiteral("sortOrder"), 1038, QStringLiteral("Choose ascending or descending order for this filter's sort."));
    tip(m_view, QStringLiteral("view"), 1040, QStringLiteral("Temporarily use details or this thumbnail size while the filter is active."));
    tip(m_macro, QStringLiteral("macro"), 1007, QStringLiteral("Type this word followed by a colon to expand the filter's search. Leave empty for no macro."));
    tip(m_key, QStringLiteral("shortcut"), 1008, QStringLiteral("Press a new keyboard shortcut for this filter.\nPress Backspace to clear."));
    m_name->selectAll();
#ifdef Q_OS_WIN
    setMinimumWidth(520);
#endif
}

bool FilterEditor::okEnabled() const { return !m_name->text().trimmed().isEmpty(); }

void FilterEditor::setNameText(const QString &text) { m_name->setText(text); }

Filter FilterEditor::filter() const {
    Filter f;
    f.name = m_name->text().trimmed();
    f.query = m_search->text().trimmed();
    f.macro = m_macro->text().trimmed();
    f.key = m_key->keySequence().toString(QKeySequence::PortableText);
    auto mode = [this](int i) { return m_options[i]->isChecked() ? 1 : -1; };
    f.matchCase = mode(0);
    f.wholeWord = mode(1);
    f.matchPath = mode(2);
    f.regex = mode(3);
    for (int i = 0; i < 5; ++i) f.options[i] = mode(4 + i);
    f.columns = m_columns->currentIndex() == 1 ? m_columnList : QList<int>();
    f.sortColumn = m_sort->currentData().toInt() >= 0 ? m_sort->currentData().toInt() : -1;
    f.sortOrder = m_order->currentIndex() == 1 ? Qt::DescendingOrder : Qt::AscendingOrder;
    f.view = m_view->currentData().toInt();
    return f;
}
