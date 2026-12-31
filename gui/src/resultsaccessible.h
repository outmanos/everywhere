#pragma once

class QAbstractItemView;

// What screen readers and voice control are told about the list of results. Qt's own description offers every cell of
// every column, shown or not, and calls the ones outside the window invisible: a program that asks for the last one, or for
// the one after the last on the screen, then waits until Qt has made an object of each cell on the way (#449).
namespace ResultsAccessible {
// Once, before the first window.
void install();
// This view shows results: it is to be described by ours. Before anything asks for its description.
void describe(QAbstractItemView *view);
}  // namespace ResultsAccessible
