#pragma once
#include <QString>
namespace SearchLists {
// Expand user-readable external lists before sending a query to the service.
bool expand(const QString &query, QString *expanded, QString *error);
}
