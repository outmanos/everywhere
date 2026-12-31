#pragma once

#include <QItemSelectionModel>

#include <algorithm>

// The selection of the list, which can be in very many pieces: everything was selected, and files came in between.
class ListSelection : public QItemSelectionModel {
public:
    using QItemSelectionModel::QItemSelectionModel;
    using QItemSelectionModel::select;

    // To say what changed, Qt cuts each piece of the selection before out of the new one, piece by piece: 20 s for 90,000
    // of them. With nothing selected before there is nothing to cut.
    void select(const QItemSelection &chosen, SelectionFlags command) override {
        if ((command & Clear) && !chosen.isEmpty() && hasSelection() && chosen.size() + selection().size() > 1000) clearSelection();
        // Nor has it to make whole rows, each compared with all others, of what is whole rows.
        const auto whole = [](const QItemSelectionRange &r) { return r.left() == 0 && r.model() && r.right() == r.model()->columnCount(r.parent()) - 1; };
        if (chosen.size() > 100 && std::all_of(chosen.cbegin(), chosen.cend(), whole)) command &= ~SelectionFlags(Rows);
        QItemSelectionModel::select(chosen, command);
    }
};
