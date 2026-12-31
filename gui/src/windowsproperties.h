#pragma once

#include <QList>
#include <QString>

// Windows Property System properties as result columns. ResultModel has a fixed number of column slots for them
// (WindowsProperty0 on); which property a slot holds is kept in settings, so saved column numbers keep their meaning.
namespace WindowsProperties {

struct Property {
    QString canonical; // System.Author
    QString display;   // Authors
    QString type;      // Text, Number, Date or Yes/No
};

// The properties Windows offers as columns; empty outside Windows.
const QList<Property> &all();
// What Windows calls a property ("Authors" for System.Author); the canonical name when it has no name of its own.
QString displayName(const QString &canonical);
// The property a slot column holds; empty when the slot is free or `column` is not a slot.
QString nameOf(int column);
// The slot column holding `canonical`, given one if none does yet: a free slot, else the longest unused one that is not
// among the columns shown. -1 when every slot is shown.
int column(const QString &canonical);
// SelectPropertyDialog lists the properties of `all()` with these ids; `choiceColumn` turns a chosen id into a column.
constexpr int ChoiceBase = 100000;
int choiceColumn(int id);

} // namespace WindowsProperties
