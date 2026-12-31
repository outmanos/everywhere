#include "choices.h"
#include "commandline.h"
#include "editdialogs.h"
#include "mainwindow.h"
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QLineEdit>
#include <QTableWidget>
#include <QTreeWidget>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QDir>
#include <cstdio>
int main(int argc, char **argv) {
    QApplication app(argc, argv); app.setProperty("isolatedGuiTest", true);
    QTemporaryDir state; app.setOrganizationName("PropertyCatalogSmoke"); app.setApplicationName("Disposable");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    int failures = 0;
    auto check = [&](bool ok, const char *message) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", message); failures += !ok; };
    SelectPropertyDialog picker(Choices::propertyRows(), ResultModel::Name, nullptr, true, true);
    auto *table = picker.table(); auto *advanced = picker.findChild<QCheckBox *>();
    auto visible = [&] { int n = 0; for (int i = 0; i < table->rowCount(); ++i) n += !table->isRowHidden(i); return n; };
    check(table->rowCount() == 388 && visible() == 165, "full native catalog has 165 basic and 388 advanced properties");
    int enabled = 0; QSet<int> ids; bool explained = true;
    for (int row = 0; row < table->rowCount(); ++row) {
        auto *item = table->item(row, 0);
        if (item->flags().testFlag(Qt::ItemIsEnabled)) { ++enabled; ids.insert(item->data(Qt::UserRole).toInt()); }
        else explained &= item->data(Qt::UserRole).toInt() == -1 && !item->toolTip().isEmpty();
    }
    check(explained, "unavailable properties have explanations and cannot become column IDs");
    check(enabled == ResultModel::ColumnCount && ids.size() == ResultModel::ColumnCount, "every existing column retains its saved ID with no duplicate native aliases");
    ev::Row media; media.hasProps = true;
    media.props.albumArtist = QStringLiteral("Various"); media.props.comment = QStringLiteral("A comment");
    media.props.cameraMaker = QStringLiteral("Camera maker"); media.props.cameraModel = QStringLiteral("Camera model");
    media.props.audioFormat = QStringLiteral("PCM"); media.props.sampleRate = 48000; media.props.channels = 2;
    media.props.bitsPerSample = 24; media.props.bitDepth = 32; media.props.dateTaken = 132537600000000000LL;
    for (int column = ResultModel::AlbumArtist; column <= ResultModel::DateTaken; ++column) {
        check(!ResultModel::rowValue(media, column).toString().isEmpty(), "newly exposed media properties have actual values");
        check(ResultModel::sortKeyOf(column) == 26 + column - ResultModel::AlbumArtist, "media columns map to their service sort keys");
    }
    media.hasProps = false;
    check(!ResultModel::rowValue(media, ResultModel::CameraMaker).isValid(), "unreadable or absent media data stays unavailable");
    advanced->setChecked(true); check(visible() == 388, "Show advanced properties reveals every native entry");
    picker.searchBox()->setText(QStringLiteral("Alternate Data Stream Count"));
    check(visible() == 1 && picker.selectedRow() == -1 && !picker.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->isEnabled(), "unsupported stream properties remain visible but cannot be added");
    picker.searchBox()->setText(QStringLiteral("Parent File ID"));
    check(picker.selectedRow() == ResultModel::ParentFileId, "Parent File ID is available in Add Property");
    int column = -1, order = -1;
    check(CommandLine::sortFor(QStringLiteral("page-count-descending"), &column, &order) &&
          column == ResultModel::PageCount && order == 1 && ResultModel::sortKeyOf(column) == ev::SortPageCount,
          "GUI CLI sorts document page count by its service property");
    picker.searchBox()->setText(QStringLiteral("Tags")); check(picker.selectedRow() == ResultModel::Keywords, "native Tags maps to existing keyword metadata");
    picker.searchBox()->setText(QStringLiteral("File List Name")); check(picker.selectedRow() == ResultModel::FileListFilename, "native File List Name maps to the current file-list basename");
    picker.searchBox()->clear();
    auto *tree = picker.findChild<QTreeWidget *>();
    for (int row = 0; row < tree->topLevelItem(0)->childCount(); ++row) if (tree->topLevelItem(0)->child(row)->text(0) == QLatin1String("Volume")) tree->setCurrentItem(tree->topLevelItem(0)->child(row));
    check(visible() > 0 && visible() < 388 && picker.selectedRow() < 0, "advanced categories include their unavailable native properties");
    tree->setCurrentItem(tree->topLevelItem(0)); advanced->setChecked(false);
    picker.searchBox()->setText(QStringLiteral("no-such-property")); check(!visible() && picker.selectedRows().isEmpty(), "searching an absent property cannot return a hidden selection");
    picker.searchBox()->clear();
    const QString captures = qEnvironmentVariable("EVERYWHERE_GUI_CAPTURE_DIR");
    if (!captures.isEmpty()) { QDir().mkpath(captures); picker.show(); QCoreApplication::processEvents(); picker.grab().save(captures + QStringLiteral("/basic.png")); advanced->setChecked(true); picker.grab().save(captures + QStringLiteral("/advanced.png")); picker.hide(); }
    MainWindow window(QStringLiteral("/run/everywhere/everywhere.sock")); bool routed = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<SelectPropertyDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        routed = dialog->table()->rowCount() == 388; dialog->searchBox()->setText(QStringLiteral("Tags")); dialog->accept();
    });
    window.runCommand(QStringLiteral("Result List/Add Columns..."));
    check(routed && window.shownColumns().contains(ResultModel::Keywords), "actual Add Columns uses the full catalog and adds a supported native property");
    return failures;
}
