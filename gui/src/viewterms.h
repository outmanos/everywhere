#pragma once
#include <QList>
#include <QString>
#include <QStringList>
#include <optional>
namespace ViewTerms {
struct Column { QString name; int width = -1; int position = -1; };   // name as written, width in logical pixels, position = zero-based index
struct SortKey { QString name; int order = 0; };                     // order: 0 default, 1 ascending, -1 descending
struct Terms {
    QString rest;                                  // the search without the terms below
    QList<SortKey> sort;                           // sort:
    int sortOrder = 0;                             // sort-ascending: 1, sort-descending: -1, else 0
    std::optional<bool> sortMix;                   // sort-mix: true, no-sort-mix: false
    std::optional<int> foldersFirst;               // no-folders-first: 0, folders-first: 1, folders-first-ascending: 2, folders-first-descending: 3
    std::optional<QList<Column>> columns;          // columns:
    QList<Column> addColumns;                      // add-columns:
    QStringList removeColumns;                     // remove-columns:
    std::optional<int> view;                       // details: 0; thumbnails: the size, or -1 when no size is given
    std::optional<bool> preview, alternateRows, onTop, foldersSidebar, filtersSidebar, bookmarksSidebar;
    std::optional<QStringList> layout;             // layout:
    QStringList addLayout, removeLayout;           // add-layout:, remove-layout:
    bool any() const;                              // true when any field other than rest is set
};
Terms extract(const QString &search);
}
