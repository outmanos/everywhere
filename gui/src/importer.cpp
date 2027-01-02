#include "importer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyCombination>
#include <QKeySequence>
#include <QRegularExpression>
#include <QUrl>

#include "resultcolors.h"
#include "look.h"
#include "resultmodel.h"

namespace Importer {

// ---- paths -----------------------------------------------------------------------------------------------------

QString PathMap::convert(const QString &path) const {
    QString p = path;
    QString root;
    if (p.size() >= 2 && p[1] == QLatin1Char(':') && p[0].isLetter()) {
        const QString letter = QString(p[0]).toLower();
        root = drives.value(letter, QStringLiteral("/mnt/") + letter);
        p = p.mid(2);
    } else if (p.startsWith(QLatin1String("\\\\"))) {
        // \\server\share\x: the server and share become folders.
        root = QStringLiteral("/mnt");
        p = p.mid(1);
    } else {
        return QString(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
    }
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (root.size() > 1 && root.endsWith(QLatin1Char('/'))) root.chop(1);
    if (!p.startsWith(QLatin1Char('/'))) p.prepend(QLatin1Char('/'));
    return root == QLatin1String("/") ? p : root + p;
}

QString PathMap::convertText(const QString &text) const {
    // A search that is only a path (Everything takes it as one, spaces and commas included) is converted whole.
    static const QRegularExpression wholePath(QStringLiteral("^(?:[A-Za-z]:\\\\|\\\\\\\\)[^\"<>|]*$"));
    static const QRegularExpression function(QStringLiteral("\\s[A-Za-z][A-Za-z0-9-]*:(?!\\\\)"));
    const QString trimmed = text.trimmed();
    if (wholePath.match(trimmed).hasMatch() && !function.match(trimmed).hasMatch()) return convert(trimmed);
    QString out;
    bool quoted = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == QLatin1Char('"')) quoted = !quoted;
        const bool start = i == 0 || !text[i - 1].isLetterOrNumber();
        const bool drive = start && i + 2 < text.size() && c.isLetter() && c.unicode() < 128 && text[i + 1] == QLatin1Char(':') && text[i + 2] == QLatin1Char('\\');
        const bool unc = (i == 0 || text[i - 1].isSpace() || text[i - 1] == QLatin1Char('"') || text[i - 1] == QLatin1Char(':')) && text.mid(i, 2) == QLatin1String("\\\\");
        if (drive || unc) {
            qsizetype end = i;
            while (end < text.size()) {
                const QChar d = text[end];
                if (d == QLatin1Char('"')) break;
                if (!quoted && (d.isSpace() || d == QLatin1Char('|') || d == QLatin1Char('<') || d == QLatin1Char('>'))) break;
                ++end;
            }
            out += convert(text.mid(i, end - i));
            i = end - 1;
            continue;
        }
        out += c;
    }
    return out;
}

PathMap PathMap::parse(const QString &text) {
    PathMap m;
    for (const QString &part : text.split(QRegularExpression(QStringLiteral("[;\n]")), Qt::SkipEmptyParts)) {
        const int eq = part.indexOf(QLatin1Char('='));
        if (eq < 1) continue;
        QString letter = part.left(eq).trimmed();
        if (letter.endsWith(QLatin1Char(':'))) letter.chop(1);
        const QString folder = part.mid(eq + 1).trimmed();
        if (letter.size() == 1 && !folder.isEmpty()) m.drives.insert(letter.toLower(), folder);
    }
    return m;
}

QString PathMap::toText() const {
    QStringList parts;
    for (auto it = drives.cbegin(); it != drives.cend(); ++it) parts << QStringLiteral("%1:=%2").arg(it.key().toUpper(), it.value());
    return parts.join(QLatin1Char(';'));
}

// ---- small readers ---------------------------------------------------------------------------------------------

QList<QStringList> parseCsv(const QByteArray &bytes, bool *complete) {
    QString text = QString::fromUtf8(bytes);
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    QList<QStringList> rows;
    QStringList row;
    QString field;
    bool quoted = false, any = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (quoted) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < text.size() && text[i + 1] == QLatin1Char('"')) {
                    field += QLatin1Char('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                field += c;
            }
        } else if (c == QLatin1Char('"')) {
            quoted = true;
            any = true;
        } else if (c == QLatin1Char(',')) {
            row << field;
            field.clear();
            any = true;
        } else if (c == QLatin1Char('\n') || c == QLatin1Char('\r')) {
            if (c == QLatin1Char('\r') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\n')) ++i;
            if (any || !field.isEmpty() || !row.isEmpty()) {
                row << field;
                rows << row;
            }
            row.clear();
            field.clear();
            any = false;
        } else {
            field += c;
            any = true;
        }
    }
    if (any || !field.isEmpty() || !row.isEmpty()) {
        row << field;
        rows << row;
    }
    if (complete) *complete = !quoted;
    return rows;
}

qint64 unixOfFiletime(qint64 filetime) { return filetime > 0 ? filetime / 10000000 - 11644473600LL : 0; }

namespace {

// A Windows virtual key as a Qt key; 0 when we do not know it.
int qtKeyOfVirtual(int vk) {
    if (vk >= 0x41 && vk <= 0x5A) return Qt::Key_A + (vk - 0x41);
    if (vk >= 0x30 && vk <= 0x39) return Qt::Key_0 + (vk - 0x30);
    if (vk >= 0x60 && vk <= 0x69) return Qt::Key_0 + (vk - 0x60);
    if (vk >= 0x70 && vk <= 0x87) return Qt::Key_F1 + (vk - 0x70);
    switch (vk) {
    case 0x08: return Qt::Key_Backspace;
    case 0x09: return Qt::Key_Tab;
    case 0x0D: return Qt::Key_Return;
    case 0x13: return Qt::Key_Pause;
    case 0x1B: return Qt::Key_Escape;
    case 0x20: return Qt::Key_Space;
    case 0x21: return Qt::Key_PageUp;
    case 0x22: return Qt::Key_PageDown;
    case 0x23: return Qt::Key_End;
    case 0x24: return Qt::Key_Home;
    case 0x25: return Qt::Key_Left;
    case 0x26: return Qt::Key_Up;
    case 0x27: return Qt::Key_Right;
    case 0x28: return Qt::Key_Down;
    case 0x2D: return Qt::Key_Insert;
    case 0x2E: return Qt::Key_Delete;
    case 0xA6: return Qt::Key_Back;
    case 0xA7: return Qt::Key_Forward;
    case 0xAC: return Qt::Key_HomePage;
    case 0xBB: return Qt::Key_Equal;
    case 0xBC: return Qt::Key_Comma;
    case 0xBD: return Qt::Key_Minus;
    case 0xBE: return Qt::Key_Period;
    case 0xBF: return Qt::Key_Slash;
    case 0xC0: return Qt::Key_QuoteLeft;
    case 0xDB: return Qt::Key_BracketLeft;
    case 0xDC: return Qt::Key_Backslash;
    case 0xDD: return Qt::Key_BracketRight;
    case 0xDE: return Qt::Key_Apostrophe;
    case 0x6B: return Qt::Key_Plus;
    case 0x6D: return Qt::Key_Minus;
    default: return 0;
    }
}

bool keypadVirtual(int vk) { return (vk >= 0x60 && vk <= 0x69) || vk == 0x6B || vk == 0x6D; }

QString capitalized(const QString &name) {
    // Everything stores its own filters' names in capitals ("AUDIO") and shows them as words.
    if (name.size() > 1 && name == name.toUpper() && name != name.toLower()) return name.left(1) + name.mid(1).toLower();
    return name;
}

QByteArray readFile(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.read(64 << 20) : QByteArray();
}

// The value of a column by its header, case-insensitive; empty when the file has no such column.
struct Table {
    QStringList header;
    QList<QStringList> rows;
    int column(const QString &name) const {
        for (int i = 0; i < header.size(); ++i)
            if (header[i].trimmed().compare(name, Qt::CaseInsensitive) == 0) return i;
        return -1;
    }
    QString at(const QStringList &row, const QString &name) const {
        const int c = column(name);
        return c >= 0 && c < row.size() ? row[c] : QString();
    }
};

Table tableOf(const QByteArray &bytes) {
    Table t;
    QList<QStringList> rows = parseCsv(bytes);
    if (rows.isEmpty()) return t;
    t.header = rows.takeFirst();
    t.rows = rows;
    return t;
}

int mode(const QString &v) { return v.trimmed() == QLatin1String("1") ? 1 : -1; }

// The sort a name says ("Name", "Date Modified"): our column, or -1.
int columnOfName(const QString &name) {
    // An empty name is no column (a Windows property slot with nothing in it has an empty title).
    if (name.trimmed().isEmpty()) return -1;
    for (int c = 0; c < ResultModel::ColumnCount; ++c)
        if (ResultModel::columnTitle(c).compare(name.trimmed(), Qt::CaseInsensitive) == 0) return c;
    return -1;
}

}  // namespace

const QList<QPair<const char *, const char *>> &nativeCommandKeys() {
    static const QList<QPair<const char *, const char *>> list = {
        {"file_new_window_keys", "File/New Window"}, {"file_open_file_list_keys", "File/Open File List..."}, {"file_export_keys", "File/Export..."},
        {"file_copy_full_path_keys", "File/Copy Full Path"}, {"file_delete_keys", "File/Delete"},
        {"file_delete_permanently_keys", "File/Delete Permanently"}, {"file_open_keys", "File/Open"}, {"file_open_path_keys", "File/Open Path"},
        {"file_properties_keys", "File/Properties"}, {"file_rename_keys", "File/Rename"}, {"file_exit_keys", "File/Exit"},
        {"file_new_tab_keys", "File/New Tab"}, {"file_close_tab_keys", "File/Close Tab"}, {"edit_undo_keys", "Edit/Undo"},
        {"edit_cut_keys", "Edit/Cut"}, {"edit_copy_keys", "Edit/Copy"}, {"edit_paste_keys", "Edit/Paste"},
        {"edit_select_all_keys", "Edit/Select All"}, {"edit_find_keys", "Edit/Find..."}, {"edit_invert_selection_keys", "Edit/Invert Selection"},
        {"edit_copy_to_folder_keys", "Edit/Copy to Folder..."}, {"edit_move_to_folder_keys", "Edit/Move to Folder..."},
        {"edit_advanced_advanced_copy_to_folder_keys", "Edit/Advanced Copy to Folder..."},
        {"edit_advanced_advanced_move_to_folder_keys", "Edit/Advanced Move to Folder..."}, {"view_details_keys", "View/Details"},
        {"view_medium_thumbnails_keys", "View/Medium Thumbnails"}, {"view_large_thumbnails_keys", "View/Large Thumbnails"},
        {"view_extra_large_thumbnails_keys", "View/Extra Large Thumbnails"}, {"view_increase_thumbnail_size_keys", "View/Increase Thumbnail Size"},
        {"view_decrease_thumbnail_size_keys", "View/Decrease Thumbnail Size"}, {"view_window_size_small_keys", "View/Window Size/Small"},
        {"view_window_size_medium_keys", "View/Window Size/Medium"}, {"view_window_size_large_keys", "View/Window Size/Large"},
        {"view_window_size_auto_fit_keys", "View/Window Size/Auto Fit"}, {"view_zoom_zoom_in_keys", "View/Zoom/Zoom In"},
        {"view_zoom_zoom_out_keys", "View/Zoom/Zoom Out"}, {"view_zoom_reset_keys", "View/Zoom/Reset"}, {"view_refresh_keys", "View/Refresh"},
        {"view_fullscreen_keys", "View/Fullscreen"}, {"history_back_keys", "History/Back"}, {"history_forward_keys", "History/Forward"},
        {"history_home_keys", "History/Home"}, {"search_organize_filters_keys", "Search/Organize Filters..."},
        {"bookmarks_add_to_bookmarks_keys", "Bookmarks/Add to Bookmarks..."},
        {"bookmarks_organize_bookmarks_keys", "Bookmarks/Organize Bookmarks..."}, {"tools_options_keys", "Tools/Options..."},
        {"help_everything_help_keys", "Help/Everywhere Help"}, {"help_about_everything_keys", "Help/About Everywhere"},
        {"file_new_search_window_keys", "File/New Window"}, {"file_close_file_list_keys", "File/Close File List"},
        {"file_close_keys", "File/Close Window"}, {"file_copy_full_name_to_clipboard_keys", "File/Copy Full Path"},
        {"file_copy_path_to_clipboard_keys", "File/Copy Path"}, {"file_set_run_count_keys", "File/Set Run Count..."},
        {"file_create_shortcut_keys", "File/Create Shortcut"}, {"file_edit_keys", "File/Edit"},
        {"file_open_selection_and_close_everything_keys", "File/Open Selection and Close Everywhere"}, {"file_open_new_keys", "File/Open New"},
        {"file_open_with_keys", "File/Open With"}, {"file_open_with_default_verb_keys", "File/Open With Default Verb"},
        {"file_open_last_run_keys", "File/Open Last Run"},
        {"file_open_most_run_keys", "File/Open Most Run"}, {"view_go_to_show_all_history_keys", "History/Find Search History..."}, {"file_play_keys", "File/Play"}, {"file_print_keys", "File/Print"}, {"file_print_to_keys", "File/Print To"},
        {"file_read_extended_information_keys", "File/Read Extended Information"}, {"file_run_as_keys", "File/Run As"},
        {"file_copy_name_to_clipboard_keys", "File/Copy Name"},
        {"file_open_selection_and_do_not_close_everything_keys", "File/Open Selection and do not Close Everywhere"},
        {"file_custom_verb_1_keys", "File/Custom Verb 1"}, {"file_custom_verb_2_keys", "File/Custom Verb 2"},
        {"file_custom_verb_3_keys", "File/Custom Verb 3"}, {"file_custom_verb_4_keys", "File/Custom Verb 4"},
        {"file_custom_verb_5_keys", "File/Custom Verb 5"}, {"file_custom_verb_6_keys", "File/Custom Verb 6"},
        {"file_custom_verb_7_keys", "File/Custom Verb 7"}, {"file_custom_verb_8_keys", "File/Custom Verb 8"},
        {"file_custom_verb_9_keys", "File/Custom Verb 9"}, {"file_custom_verb_10_keys", "File/Custom Verb 10"},
        {"file_custom_verb_11_keys", "File/Custom Verb 11"}, {"file_custom_verb_12_keys", "File/Custom Verb 12"},
        {"indexes_folders_rescan_all_now_keys", "Indexes/Rescan/Rescan All"}, {"indexes_force_rebuild_keys", "Index/Force Rebuild"},
        {"view_filters_keys", "View/Filters"}, {"view_preview_keys", "View/Preview"}, {"view_status_bar_keys", "View/Status Bar"},
        {"view_go_to_back_keys", "History/Back"}, {"view_go_to_forward_keys", "History/Forward"}, {"view_go_to_home_keys", "History/Home"},
        {"view_sort_by_name_keys", "View/Sort By/Name"}, {"view_sort_by_path_keys", "View/Sort By/Path"},
        {"view_sort_by_size_keys", "View/Sort By/Size"}, {"view_sort_by_extension_keys", "View/Sort By/Extension"},
        {"view_sort_by_type_keys", "View/Sort By/Type"}, {"view_sort_by_date_modified_keys", "View/Sort By/Date Modified"},
        {"view_sort_by_date_created_keys", "View/Sort By/Date Created"}, {"view_sort_by_attributes_keys", "View/Sort By/Attributes"},
        {"view_sort_by_file_list_filename_keys", "View/Sort By/File List Name"}, {"view_sort_by_run_count_keys", "View/Sort By/Run Count"},
        {"view_sort_by_date_run_keys", "View/Sort By/Date Run"}, {"view_sort_by_date_recently_changed_keys", "View/Sort By/Date Recently Changed"},
        {"view_sort_by_date_accessed_keys", "View/Sort By/Date Accessed"}, {"view_sort_by_ascending_keys", "View/Sort By/Ascending"},
        {"view_sort_by_descending_keys", "View/Sort By/Descending"}, {"view_toggle_ltrrtl_direction_keys", "View/Toggle LTR/RTL direction"},
        {"view_on_top_never_keys", "View/On Top/Never"}, {"view_on_top_always_keys", "View/On Top/Always"},
        {"view_on_top_while_searching_keys", "View/On Top/While Searching"}, {"search_match_case_keys", "Search/Match Case"},
        {"search_match_whole_word_keys", "Search/Match Whole Words"}, {"search_match_path_keys", "Search/Match Path"},
        {"search_match_diacritics_keys", "Search/Match Diacritics"}, {"search_enable_regex_keys", "Search/Regular Expressions"},
        {"search_advanced_search_keys", "Search/Advanced Search..."}, {"search_add_to_filters_keys", "Search/Add to Filters..."},
        {"tools_console_keys", "Tools/Debug/Console"}, {"tools_file_list_editor_keys", "Tools/File List Editor..."},
        {"tools_connect_to_etp_server_keys", "Tools/Connect to ETP Server..."},
        {"tools_disconnect_from_etp_server_keys", "Tools/Disconnect from ETP Server"}, {"help_search_syntax_keys", "Help/Search Syntax"},
        {"help_regex_syntax_keys", "Help/Regular Expression Syntax"}, {"help_command_line_options_keys", "Help/Command Line Options"},
        {"help_everything_website_keys", "Help/Everywhere Website"}, {"help_check_for_updates_keys", "Help/Check for Updates..."},
        {"help_donate_keys", "Help/Donate"}, {"search_edit_focus_search_edit_keys", "Search Edit/Focus Search Edit"},
        {"search_edit_delete_previous_word_keys", "Search Edit/Delete Previous Word"},
        {"search_edit_auto_complete_search_keys", "Search Edit/Auto Complete Search"},
        {"search_edit_show_search_history_keys", "Search Edit/Show Search History"},
        {"search_edit_show_all_search_history_keys", "Search Edit/Show All Search History"}, {"result_list_item_up_keys", "Result List/Item Up"},
        {"result_list_item_down_keys", "Result List/Item Down"}, {"result_list_page_up_keys", "Result List/Page Up"},
        {"result_list_page_down_keys", "Result List/Page Down"}, {"result_list_start_of_list_keys", "Result List/Start of List"},
        {"result_list_end_of_list_keys", "Result List/End of List"}, {"result_list_item_up_extend_keys", "Result List/Item Up Extend"},
        {"result_list_item_down_extend_keys", "Result List/Item Down Extend"}, {"result_list_page_up_extend_keys", "Result List/Page Up Extend"},
        {"result_list_page_down_extend_keys", "Result List/Page Down Extend"},
        {"result_list_start_of_list_extend_keys", "Result List/Start of List Extend"},
        {"result_list_end_of_list_extend_keys", "Result List/End of List Extend"}, {"result_list_focus_up_keys", "Result List/Focus Up"},
        {"result_list_focus_down_keys", "Result List/Focus Down"}, {"result_list_focus_page_up_keys", "Result List/Focus Page Up"},
        {"result_list_focus_page_down_keys", "Result List/Focus Page Down"},
        {"result_list_focus_start_of_list_keys", "Result List/Focus Start of List"},
        {"result_list_focus_end_of_list_keys", "Result List/Focus End of List"}, {"result_list_focus_up_extend_keys", "Result List/Focus Up Extend"},
        {"result_list_focus_down_extend_keys", "Result List/Focus Down Extend"},
        {"result_list_focus_page_up_extend_keys", "Result List/Focus Page Up Extend"},
        {"result_list_focus_page_down_extend_keys", "Result List/Focus Page Down Extend"},
        {"result_list_focus_start_of_list_extend_keys", "Result List/Focus Start of List Extend"},
        {"result_list_focus_end_of_list_extend_keys", "Result List/Focus End of List Extend"},
        {"result_list_focus_result_list_keys", "Result List/Focus Result List"},
        {"result_list_focus_highest_run_count_result_keys", "Result List/Focus Highest Run Count Result"},
        {"result_list_focus_last_run_result_keys", "Result List/Focus Last Run Result"},
        {"result_list_toggle_path_column_keys", "Result List/Toggle Path Column"},
        {"result_list_toggle_size_column_keys", "Result List/Toggle Size Column"},
        {"result_list_toggle_extension_column_keys", "Result List/Toggle Extension Column"},
        {"result_list_toggle_type_column_keys", "Result List/Toggle Type Column"},
        {"result_list_toggle_date_modified_column_keys", "Result List/Toggle Date Modified Column"},
        {"result_list_toggle_date_created_column_keys", "Result List/Toggle Date Created Column"},
        {"result_list_toggle_attributes_column_keys", "Result List/Toggle Attributes Column"},
        {"result_list_toggle_file_list_filename_column_keys", "Result List/Toggle File List Filename Column"},
        {"result_list_toggle_run_count_column_keys", "Result List/Toggle Run Count Column"},
        {"result_list_toggle_date_recently_changed_column_keys", "Result List/Toggle Date Recently Changed Column"},
        {"result_list_toggle_date_accessed_column_keys", "Result List/Toggle Date Accessed Column"},
        {"result_list_toggle_date_run_column_keys", "Result List/Toggle Date Run Column"},
        {"result_list_size_all_columns_to_fit_keys", "Result List/Size All Columns to Fit"},
        {"result_list_size_result_list_to_fit_keys", "Result List/Size All Columns to Fit Window"},
        {"result_list_context_menu_keys", "Result List/Context Menu"},
        {"result_list_scroll_left_or_thumbnail_left_keys", "Result List/Scroll Left or Thumbnail Left"},
        {"result_list_scroll_right_or_thumbnail_right_keys", "Result List/Scroll Right or Thumbnail Right"},
        {"result_list_scroll_page_left_or_thumbnail_focus_left_keys", "Result List/Scroll Page Left or Thumbnail Focus Left"},
        {"result_list_scroll_page_right_or_thumbnail_focus_right_keys", "Result List/Scroll Page Right or Thumbnail Focus Right"},
        {"result_list_left_extend_keys", "Result List/Left Extend"}, {"result_list_right_extend_keys", "Result List/Right Extend"},
        {"result_list_focus_left_extend_keys", "Result List/Focus Left Extend"},
        {"result_list_focus_right_extend_keys", "Result List/Focus Right Extend"}, {"result_list_select_focus_keys", "Result List/Select Focus"},
        {"result_list_toggle_focus_selection_keys", "Result List/Toggle Focus Selection"}, {"result_list_copy_as_csv_keys", "File/Copy as CSV"},
        {"preview_focus_preview_keys", "Preview/Focus Preview"},
    };
    return list;
}

QString keyText(int code, bool withScope) {
    if (code < 0 || code > 0x3FFF || (code & 0x3000) == 0x3000) return {};
    const int vk = code & 0xFF, key = qtKeyOfVirtual(vk);
    if (key == 0) return {};
    Qt::KeyboardModifiers mods;
    const int flags = (code >> 8) & 0xFF;
    if (flags & 0x01) mods |= Qt::ControlModifier;
    if (flags & 0x02) mods |= Qt::AltModifier;
    if (flags & 0x04) mods |= Qt::ShiftModifier;
    if (flags & 0x08) mods |= Qt::MetaModifier;
    if (keypadVirtual(vk)) mods |= Qt::KeypadModifier;
    KeyBinding binding;
    binding.key = QKeySequence(QKeyCombination(mods, static_cast<Qt::Key>(key)));
    if (withScope) binding.scope = flags & 0x20 ? KeyScope::ResultList : flags & 0x10 ? KeyScope::SearchEdit : KeyScope::Global;
    return binding.text();
}

int keyCode(const QString &text) {
    const QKeySequence sequence = QKeySequence::fromString(text, QKeySequence::PortableText);
    if (sequence.count() != 1) return 0;
    const QKeyCombination combination = sequence[0];
    const Qt::KeyboardModifiers mods = combination.keyboardModifiers();
    if (mods & ~(Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier | Qt::KeypadModifier)) return 0;
    // Keep keypad virtual keys distinct from main-keyboard punctuation.
    int virtualKey = 0;
    if (mods & Qt::KeypadModifier) {
        if (combination.key() >= Qt::Key_0 && combination.key() <= Qt::Key_9) virtualKey = 0x60 + combination.key() - Qt::Key_0;
        else if (combination.key() == Qt::Key_Plus) virtualKey = 0x6B;
        else if (combination.key() == Qt::Key_Minus) virtualKey = 0x6D;
    } else for (int candidate = 1; candidate <= 255; ++candidate)
        if (!keypadVirtual(candidate) && qtKeyOfVirtual(candidate) != 0 && qtKeyOfVirtual(candidate) == combination.key()) { virtualKey = candidate; break; }
    if (!virtualKey) return 0;
    int flags = 0;
    if (mods & Qt::ControlModifier) flags |= 1;
    if (mods & Qt::AltModifier) flags |= 2;
    if (mods & Qt::ShiftModifier) flags |= 4;
    if (mods & Qt::MetaModifier) flags |= 8;
    return virtualKey | (flags << 8);
}

namespace {

// The key the result list or the search box answers by itself for one of the list's commands, which has no shortcut here
// then. Everything has them all in its INI: as shortcuts they would take the arrow keys from whatever has the focus.
QString builtInKey(const QString &command) {
    static const QMap<QString, QString> keys = [] {
        QMap<QString, QString> out = {{QStringLiteral("Scroll Left or Thumbnail Left"), QStringLiteral("Left")},
                                      {QStringLiteral("Scroll Right or Thumbnail Right"), QStringLiteral("Right")},
                                      {QStringLiteral("Scroll Page Left or Thumbnail Focus Left"), QStringLiteral("Ctrl+Left")},
                                      {QStringLiteral("Scroll Page Right or Thumbnail Focus Right"), QStringLiteral("Ctrl+Right")},
                                      {QStringLiteral("Left Extend"), QStringLiteral("Shift+Left")},
                                      {QStringLiteral("Right Extend"), QStringLiteral("Shift+Right")},
                                      {QStringLiteral("Focus Left Extend"), QStringLiteral("Ctrl+Shift+Left")},
                                      {QStringLiteral("Focus Right Extend"), QStringLiteral("Ctrl+Shift+Right")},
                                      {QStringLiteral("Select Focus"), QStringLiteral("Space")},
                                      {QStringLiteral("Toggle Focus Selection"), QStringLiteral("Ctrl+Space")},
                                      {QStringLiteral("Context Menu"), QStringLiteral("Shift+F10")}};
        for (const auto &[name, key] : {std::pair{"Item Up", "Up"}, std::pair{"Item Down", "Down"}, std::pair{"Page Up", "PgUp"}, std::pair{"Page Down", "PgDown"},
                                        std::pair{"Start of List", "Home"}, std::pair{"End of List", "End"}}) {
            const QString move = QString::fromLatin1(name), plain = QString::fromLatin1(key);
            const QString focus = QStringLiteral("Focus ") + QString(move).remove(QStringLiteral("Item "));
            out.insert(move, plain);
            out.insert(move + QStringLiteral(" Extend"), QStringLiteral("Shift+") + plain);
            out.insert(focus, QStringLiteral("Ctrl+") + plain);
            out.insert(focus + QStringLiteral(" Extend"), QStringLiteral("Ctrl+Shift+") + plain);
        }
        return out;
    }();
    const QString group = QStringLiteral("Result List/");
    return command.startsWith(group) ? keys.value(command.mid(group.size())) : QString();
}

// The parts of a color or style name in the INI (`selected_inactive_foreground_color`), and the states here. The INI's names for
// two states at once (`mouseover_current_sort_bold`) have no counterpart.
struct NativeState {
    const char *name;
    const char *state;
};
const NativeState nativeStates[] = {{"normal", "normal"}, {"highlighted", "terms"}, {"selected", "selected"}, {"selected_inactive", "inactive"},
                                    {"mouseover", "mouseover"}, {"alternate_row", "alternate"}, {"current_sort", "sort"}};

// The INI's columns (`date_run_column_visible`; the name is always shown), and the columns here.
const QList<QPair<const char *, const char *>> &nativeColumns() {
    static const QList<QPair<const char *, const char *>> list = {
        {"path", "Path"}, {"size", "Size"}, {"extension", "Extension"}, {"type", "Type"}, {"last_write_time", "Date Modified"},
        {"creation_time", "Date Created"}, {"date_accessed", "Date Accessed"}, {"attribute", "Attributes"}, {"file_list_filename", "File List Filename"},
        {"date_run", "Date Run"}, {"run_count", "Run Count"}, {"date_recently_changed", "Date Recently Changed"},
    };
    return list;
}

QMap<QString, QString> readIni(const QByteArray &bytes) {
    QMap<QString, QString> out;
    const QString text = QString::fromUtf8(bytes);
    bool inSection = false;
    for (const QString &raw : text.split(QRegularExpression(QStringLiteral("\r?\n")))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';'))) continue;
        if (line.startsWith(QLatin1Char('['))) {
            inSection = line.compare(QLatin1String("[Everything]"), Qt::CaseInsensitive) == 0;
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (inSection && eq > 0) out.insert(line.left(eq).trimmed(), line.mid(eq + 1).trimmed());
    }
    return out;
}

void applyIni(const QMap<QString, QString> &ini, Plan *p, const PathMap &, const QList<CommandInfo> &commands) {
    Options &o = p->options;
    auto flag = [&](const char *key, bool Options::*member, bool invert = false) {
        const QString v = ini.value(QString::fromLatin1(key));
        if (v.isEmpty()) return;
        const bool on = (v.trimmed() == QLatin1String("1")) != invert;
        if (o.*member != on) {
            o.*member = on;
            ++p->settingsChanged;
        }
    };
    flag("run_in_background", &Options::runInBackground);
    flag("show_tray_icon", &Options::showTrayIcon);
    flag("check_for_updates_on_startup", &Options::checkUpdates);
    flag("allow_multiple_windows", &Options::newWindowOnRun);
    flag("allow_multiple_windows_from_tray", &Options::newWindowFromTray);
    flag("search_history_enabled", &Options::historyEnabled);
    flag("run_history_enabled", &Options::keepRunHistory);
    flag("search_history_always_suggest", &Options::historySuggestionsAlways);
    flag("search_history_keep_forever", &Options::historyDaysOn, true);
    flag("run_history_keep_forever", &Options::runHistoryDaysOn, true);
    flag("focus_search_on_activate", &Options::focusSearchOnActivate);
    flag("full_row_select", &Options::fullRowSelect);
    flag("date_descending_first", &Options::dateNewestFirst);
    flag("size_descending_first", &Options::sizeLargestFirst);
    flag("double_click_path", &Options::openPathOnPathClick);
    flag("auto_scroll_view", &Options::autoScrollDrag);
    flag("show_size_in_statusbar", &Options::totalSizeInStatusBar);
    flag("search_as_you_type", &Options::searchAsYouType);
    flag("convert_forward_slash_to_backslash", &Options::replaceSlashes);
    flag("match_whole_filename_when_using_wildcards", &Options::wholeFilenameWildcards);
    flag("allow_literal_operators", &Options::operatorWords);
    flag("status_bar_visible", &Options::showStatusBar);
    flag("filters_visible", &Options::showFilterBar);
    flag("filters_right_align", &Options::filterBoxLeft, true);
    flag("preview_visible", &Options::showPreview);
    flag("alternate_row_color", &Options::alternateRows);
    flag("dupe_lines", &Options::dupeLines);
    flag("dupe_keep_sort", &Options::dupeKeepSort);
    flag("show_mouseover", &Options::rowMouseover);
    flag("show_highlighted_search_terms", &Options::highlightTerms);
    flag("open_searches_in_tabs", &Options::openSearchesInTabs);
    flag("single_click_tray", &Options::singleClickTray);
    flag("clear_selection_on_search", &Options::clearSelectionOnSearch);
    flag("show_selected_item_in_statusbar", &Options::itemInStatusBar);
    flag("statusbar_menu_help", &Options::menuHelpInStatusBar);
    flag("show_total_size_in_statusbar", &Options::totalSizeInStatusBar);
    flag("double_quote_copy_as_path", &Options::quoteCopiedPaths);
    flag("rename_select_filepart_only", &Options::selectExtensionWhenRenaming, true);
    flag("select_search_on_mouse_click", &Options::selectSearchOnClick);
    flag("hide_empty_search_results", &Options::hideResultsWhenEmpty);
    flag("close_on_execute", &Options::closeWindowOnOpen);
    flag("toggle_window_from_tray_icon", &Options::toggleFromTray);
    flag("copy_path_folder_append_backslash", &Options::copyFolderSlash);
    flag("reset_vscroll_on_search", &Options::resetScrollOnSearch);
    flag("close_on_deactivate", &Options::closeOnDeactivate);
    flag("dupe_group_colors", &Options::dupeGroupColors);
    flag("tabs_insert_after_current", &Options::tabsInsertAfterCurrent);
    flag("tabs_close_window_with_last_tab", &Options::tabsCloseWindowWithLast);
    flag("tabs_double_click_action", &Options::tabsDoubleClickClose);
    flag("size_ceil", &Options::sizeCeil);
    flag("efu_folder_append_path_separator", &Options::efuFolderSlash);
    flag("tsv_folder_append_path_separator", &Options::tsvFolderSlash);
    flag("txt_folder_append_path_separator", &Options::txtFolderSlash);
    // Its other actions (scrolling as on Windows, a command's number) have nothing here.
    if (ini.value(QStringLiteral("mbutton_action")).trimmed() == QLatin1String("3") && !o.middleClickOpensPath) {
        o.middleClickOpensPath = true;
        ++p->settingsChanged;
    }
    // 2 goes to the result run last, which is not offered here.
    if (const QString enter = ini.value(QStringLiteral("search_edit_enter_action")).trimmed();
        enter.size() == 1 && QStringLiteral("0134567").contains(enter) && o.searchEnter != enter.toInt()) {
        o.searchEnter = enter.toInt();
        ++p->settingsChanged;
    }
    flag("tooltips", &Options::optionsTooltips);
    flag("listview_tooltips", &Options::resultTooltips);
    if (ini.contains(QStringLiteral("show_detailed_listview_tooltips"))) {
        bool valid = false;
        const int mode = ini.value(QStringLiteral("show_detailed_listview_tooltips")).toInt(&valid);
        if (valid && mode >= 0 && mode <= 4 && o.detailedResultTooltips != mode) { o.detailedResultTooltips = mode; ++p->settingsChanged; }
    }
    const struct { const char *key; int Options::*member; int maximum; } tooltipNumbers[] = {
        {"tooltip_delay_time_initial", &Options::tooltipInitialMs, 32767}, {"tooltip_delay_time_reshow", &Options::tooltipReshowMs, 32767},
        {"tooltip_delay_time_autopop", &Options::tooltipDurationMs, 32767}, {"listview_tooltip_delay_time_initial", &Options::resultTooltipInitialMs, 32767},
        {"listview_detailed_tooltip_delay_time_initial", &Options::detailedTooltipInitialMs, 32767},
        {"tooltip_theme", &Options::tooltipTheme, 2}, {"tooltip_font_size", &Options::tooltipFontPixels, 512}, {"listview_tooltip_max_width", &Options::resultTooltipMaxWidth, 32767}
    };
    for (const auto &setting : tooltipNumbers) {
        bool valid = false;
        const int value = ini.value(QString::fromLatin1(setting.key)).toInt(&valid);
        if (valid && value >= 0 && value <= setting.maximum && o.*setting.member != value) { o.*setting.member = value; ++p->settingsChanged; }
    }
    const struct { const char *key; int Options::*member; int minimum, maximum; } numbers[] = {
        {"open_many_files_warning_threshold", &Options::openManyWarning, 0, 1000000}, {"size_align", &Options::sizeAlign, 0, 3},
        {"date_time_align", &Options::dateAlign, 0, 3}, {"wrap_focus", &Options::wrapFocus, 0, 2}, {"paste_new_line_op", &Options::pasteLines, 0, 1},
        {"single_click_open", &Options::singleClickOpen, 0, 2}, {"underline_icon_titles", &Options::underlineTitles, 0, 3},
        {"operator_precedence", &Options::operatorPrecedence, 0, 1}, {"search_history_days_to_keep", &Options::historyDays, 1, 36500},
        {"run_history_days_to_keep", &Options::runHistoryDays, 1, 36500},
    };
    for (const auto &setting : numbers) {
        bool valid = false;
        const int value = ini.value(QString::fromLatin1(setting.key)).toInt(&valid);
        if (valid && value >= setting.minimum && value <= setting.maximum && o.*setting.member != value) { o.*setting.member = value; ++p->settingsChanged; }
    }
    // 0 details, 1 thumbnails of `thumbnail_size`.
    if (ini.contains(QStringLiteral("view"))) {
        const int native = ini.value(QStringLiteral("thumbnail_size"), QStringLiteral("128")).toInt();
        const int size = ini.value(QStringLiteral("view")).toInt() == 1 ? qBound(Options::MinThumbnail + 0, native, Options::MaxThumbnail + 0) : 0;
        if (o.thumbnailSize != size) { o.thumbnailSize = size; ++p->settingsChanged; }
        if (size > 0) o.lastThumbnailSize = size;
    }
    // The context menu's items: 0 hidden, 1 shown, 2 the default, 3 with Shift.
    const struct { const char *key; const char *item; } menuItems[] = {
        {"show_copy_name", "Copy Name"}, {"show_copy_path", "Copy Path"}, {"show_copy_full_name", "Copy Full Path"}, {"show_open_path", "Open Path"},
    };
    for (const auto &setting : menuItems) {
        bool valid = false;
        const int value = ini.value(QString::fromLatin1(setting.key)).toInt(&valid);
        const QString item = QString::fromLatin1(setting.item);
        if (!valid || value < 0 || value > 3) continue;
        QMap<QString, int> shown = o.contextShow;
        shown.remove(item);
        if (value != 2) shown.insert(item, value == 0 ? 3 : value == 3 ? 2 : 1);
        for (const Options::ContextItem &known : Options::contextItems())
            if (item == QLatin1String(known.name) && shown.value(item) == known.defaultShow) shown.remove(item);
        if (o.contextShow != shown) { o.contextShow = shown; ++p->settingsChanged; }
    }
    // The columns shown (their order is the list's own, and not in the options).
    QList<int> columns = o.columns;
    for (const auto &[name, title] : nativeColumns()) {
        const QString shown = ini.value(QString::fromLatin1(name) + QStringLiteral("_column_visible"));
        const int column = columnOfName(QString::fromLatin1(title));
        if (shown.isEmpty() || column < 0) continue;
        if (shown.toInt() == 0) columns.removeAll(column);
        else if (!columns.contains(column)) columns.append(column);
    }
    if (columns != o.columns) { o.columns = columns; ++p->settingsChanged; }
    // Fonts and colors: the INI has one set, which is for the light theme.
    auto look = [&](const QString &part, const QString &state, const char *prop, const QString &value) {
        const QString key = Look::key(QStringLiteral("light"), part, state, QString::fromLatin1(prop));
        if (o.look.value(key) == value) return;
        if (value.isEmpty()) o.look.remove(key);
        else o.look.insert(key, value);
        ++p->settingsChanged;
    };
    for (const NativeState &state : nativeStates) {
        const QString name = QString::fromLatin1(state.name), id = QString::fromLatin1(state.state);
        for (const auto &[suffix, prop] : {std::pair{"_foreground_color", "fg"}, std::pair{"_background_color", "bg"}}) {
            const QString raw = ini.value(name + QString::fromLatin1(suffix)).trimmed(), color = Look::hexColorText(raw);
            if (!color.isEmpty()) look(QStringLiteral("list"), id, prop, color);
        }
        const QString bold = ini.value(name + QStringLiteral("_bold")).trimmed();
        if (bold == QLatin1String("0") || bold == QLatin1String("2")) look(QStringLiteral("list"), id, "bold", bold == QLatin1String("2") ? QStringLiteral("1") : QStringLiteral("0"));
    }
    const struct { const char *key; const char *part; } fonts[] = {{"result_list", "list"}, {"search_edit", "search"}, {"status_bar", "status"}, {"header", "header"}};
    for (const auto &font : fonts) {
        const QString name = QString::fromLatin1(font.key) + QStringLiteral("_font"), family = ini.value(name).trimmed();
        // Pixels there, points here.
        const int points = qBound(0, qRound(ini.value(name + QStringLiteral("_size")).toInt() * 0.75), 96);
        if ((!family.isEmpty() || points > 0) && family.size() <= 256 && !family.contains(QLatin1Char('|')))
            look(QString::fromLatin1(font.part), QStringLiteral("font"), "face", QStringLiteral("%1|%2").arg(family).arg(points));
    }
    const struct { const char *key; QString Options::*member; } tooltipColors[] = {
        {"tooltip_border_color", &Options::tooltipBorderColor},
        {"tooltip_border_dark_color", &Options::tooltipBorderDarkColor},
        {"tooltip_background_color", &Options::tooltipBackgroundColor},
        {"tooltip_background_dark_color", &Options::tooltipBackgroundDarkColor},
        {"tooltip_foreground_color", &Options::tooltipForegroundColor},
        {"tooltip_foreground_dark_color", &Options::tooltipForegroundDarkColor},
    };
    for (const auto &setting : tooltipColors) {
        const QString key = QString::fromLatin1(setting.key);
        if (!ini.contains(key)) continue;
        const QString raw = ini.value(key).trimmed(), color = Look::hexColorText(raw);
        if ((!raw.isEmpty() && color.isEmpty()) || o.*setting.member == color) continue;
        o.*setting.member = color; ++p->settingsChanged;
    }
    // Colors by column and by name. The four older lists are read when the newer one is not a JSON list.
    auto colors = [&](QString Options::*member, const QString &json) {
        if (json.isEmpty() || o.*member == json) return;
        o.*member = json;
        ++p->settingsChanged;
    };
    colors(&Options::columnColors, ResultColors::toJson(ResultColors::columnsFrom(ini.value(QStringLiteral("column_colors")))));
    const QString filters = ini.value(QStringLiteral("color_filters")).trimmed();
    colors(&Options::colorFilters,
           ResultColors::toJson(filters.startsWith(QLatin1Char('['))
                                    ? ResultColors::filtersFrom(filters)
                                    : ResultColors::filtersFromLists(filters, ini.value(QStringLiteral("color_filters_foreground_color")),
                                                                     ini.value(QStringLiteral("color_filters_dark_foreground_color")),
                                                                     ini.value(QStringLiteral("color_filters_type")))));
    if (ini.contains(QStringLiteral("tooltip_font"))) {
        const QString font = ini.value(QStringLiteral("tooltip_font")).trimmed();
        if (font.size() <= 256 && o.tooltipFontFamily != font) { o.tooltipFontFamily = font; ++p->settingsChanged; }
    }
    if (ini.contains(QStringLiteral("listview_detailed_tooltip_add_properties"))) {
        QStringList properties;
        for (const QString &property : ini.value(QStringLiteral("listview_detailed_tooltip_add_properties")).split(QLatin1Char(';'), Qt::SkipEmptyParts).mid(0, 256))
            if (!property.trimmed().isEmpty() && property.trimmed().size() <= 128) properties << property.trimmed();
        if (o.detailedTooltipProperties != properties) { o.detailedTooltipProperties = properties; ++p->settingsChanged; }
    }
    auto text = [&](const char *key, QString Options::*member) {
        const QString v = ini.value(QString::fromLatin1(key));
        if (!v.isEmpty() && o.*member != v) {
            o.*member = v;
            ++p->settingsChanged;
        }
    };
    text("window_title_format", &Options::titleFormat);
    text("duration_format", &Options::durationFormat);
    text("preview_exclude_files", &Options::previewExcludeFiles);
    text("preview_exclude_folders", &Options::previewExcludeFolders);
    text("thumbnail_exclude_files", &Options::thumbnailExcludeFiles);
    text("thumbnail_exclude_folders", &Options::thumbnailExcludeFolders);
    text("statusbar_format", &Options::statusFormat);
    text("statusbar_selection_format", &Options::statusSelectionFormat);
    text("statusbar_selected_item_format", &Options::statusItemFormat);
    const Options statusDefaults;
    auto nativeDefault = [&](const char *name, QString Options::*member) {
        const QString key = QString::fromLatin1(name);
        if (ini.contains(key) && ini.value(key).isEmpty() && o.*member != statusDefaults.*member) { o.*member = statusDefaults.*member; ++p->settingsChanged; }
    };
    nativeDefault("statusbar_format", &Options::statusFormat);
    nativeDefault("statusbar_selection_format", &Options::statusSelectionFormat);
    nativeDefault("statusbar_selected_item_format", &Options::statusItemFormat);
    const QString date = ini.value(QStringLiteral("date_format")), time = ini.value(QStringLiteral("time_format"));
    if (!date.isEmpty() || !time.isEmpty()) {
        const QString both = (date + QLatin1Char(' ') + time).trimmed();
        if (o.customDateFormat != both) {
            o.customDateFormat = both;
            ++p->settingsChanged;
        }
    }
    if (ini.contains(QStringLiteral("search_history_suggestion_sort"))) {
        // 0 the search, 1 the count, 2 the date there; the date, the count and the search here.
        bool valid = false;
        const int v = ini.value(QStringLiteral("search_history_suggestion_sort")).toInt(&valid);
        if (valid && v >= 0 && v <= 2 && o.historySort != 2 - v) {
            o.historySort = 2 - v;
            ++p->settingsChanged;
        }
    }
    // The keys for the whole desktop; 0 is none.
    const struct { const char *key; QString Options::*member; } hotkeys[] = {
        {"new_window_key", &Options::hotkeyNewWindow}, {"show_window_key", &Options::globalHotkey}, {"toggle_window_key", &Options::hotkeyToggle}};
    for (const auto &hotkey : hotkeys) {
        const QString text = keyText(ini.value(QString::fromLatin1(hotkey.key)).toInt(), false);
        if (text.isEmpty() || o.*hotkey.member == text) continue;
        o.*hotkey.member = text;
        ++p->settingsChanged;
    }
    if (ini.contains(QStringLiteral("size_format"))) {
        // Native IDs differ from the saved Everywhere enum: 0 best fit, 1 bytes, 2 KB, 3 MB.
        static const int map[] = {Options::SizeAuto, Options::SizeBytes, Options::SizeKilobytes, Options::SizeMegabytes};
        const int v = qBound(0, ini.value(QStringLiteral("size_format")).toInt(), 3);
        if (o.sizeFormat != map[v]) {
            o.sizeFormat = map[v];
            ++p->settingsChanged;
        }
    }
    const int zoom = ini.value(QStringLiteral("zoom")).toInt();
    if (zoom >= 75 && zoom <= 200 && zoom != 100 && o.uiScalePercent != zoom) {
        o.uiScalePercent = zoom;
        ++p->settingsChanged;
    }
    const int wide = ini.value(QStringLiteral("window_wide")).toInt(), high = ini.value(QStringLiteral("window_high")).toInt();
    if (wide >= 400 && high >= 300) p->windowSize = QSize(wide, high);
    // Keys: only a command we have, and only when the keys differ from what it has now.
    for (const auto &[iniKey, id] : nativeCommandKeys()) {
        const QString v = ini.value(QString::fromLatin1(iniKey));
        if (v.isEmpty()) continue;
        QStringList keys;
        for (const QString &code : v.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int n = code.trimmed().toInt(&ok, 0);
            const QString k = ok ? keyText(n, true) : QString();
            if (!k.isEmpty() && !keys.contains(k)) keys << k;
        }
        const QString command = QString::fromLatin1(id);
        const QString builtIn = builtInKey(command);
        if (!builtIn.isEmpty())
            keys.removeIf([&](const QString &k) { return KeyBinding::parse(k).key.toString(QKeySequence::PortableText) == builtIn; });
        if (keys.isEmpty()) continue;
        QStringList have;
        for (const CommandInfo &c : commands)
            if (c.id == command) have = o.shortcuts.contains(command) ? o.shortcuts.value(command).split(QLatin1Char(';'), Qt::SkipEmptyParts) : c.defaults;
        // Native scope flags participate in equality and override the scope of E1's defaults.
        QStringList sortedKeys = keys, sortedHave;
        for (const QString &h : have) sortedHave << KeyBinding::parse(h).text();
        sortedKeys.sort(); sortedHave.sort();
        if (sortedKeys == sortedHave) continue;
        // A command we do not have (when none were given, accept it) or whose keys are the same is left alone.
        if (!commands.isEmpty() && have.isEmpty() && std::none_of(commands.begin(), commands.end(), [&](const CommandInfo &c) { return c.id == command; })) continue;
        o.shortcuts.insert(command, keys.join(QLatin1Char(';')));
        ++p->keysChanged;
    }
}

void readFilters(const Table &t, Plan *p, const PathMap &) {
    for (const QStringList &row : t.rows) {
        const QString name = t.at(row, QStringLiteral("Name")).trimmed();
        if (name.isEmpty()) continue;
        Filter f;
        f.name = capitalized(name);
        f.query = t.at(row, QStringLiteral("Search")).trimmed();
        f.macro = t.at(row, QStringLiteral("Macro")).trimmed();
        f.matchCase = mode(t.at(row, QStringLiteral("Case")));
        f.wholeWord = mode(t.at(row, QStringLiteral("Whole Word")));
        f.matchPath = mode(t.at(row, QStringLiteral("Path")));
        f.regex = mode(t.at(row, QStringLiteral("Regex")));
        f.options = {mode(!t.at(row, QStringLiteral("Diacritic")).isEmpty() ? t.at(row, QStringLiteral("Diacritic")) : t.at(row, QStringLiteral("Diacritics"))), mode(t.at(row, QStringLiteral("Prefix"))), mode(t.at(row, QStringLiteral("Suffix"))),
                     mode(t.at(row, QStringLiteral("Ignore Punctuation"))), mode(t.at(row, QStringLiteral("Ignore Whitespace")))};
        for (const QString &name : t.at(row, QStringLiteral("Columns")).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            const int c = columnOfName(name);
            if (c >= 0) f.columns.append(c);
        }
        const int sort = columnOfName(t.at(row, QStringLiteral("Sort")));
        if (sort >= 0) {
            f.sortColumn = sort;
            f.sortOrder = t.at(row, QStringLiteral("Descending")).trimmed() == QLatin1String("1") ? Qt::DescendingOrder : Qt::AscendingOrder;
        }
        // The view is a thumbnail size in pixels (0, or blank, when there is none to set).
        const QString view = t.at(row, QStringLiteral("View")).trimmed();
        if (!view.isEmpty()) f.view = qBound(0, view.toInt(), 1024);
        bool ok = false;
        const int key = t.at(row, QStringLiteral("Key")).trimmed().toInt(&ok);
        if (ok && key != 0) f.key = keyText(key);
        p->filters.append(f);
    }
    p->filtersRead = true;
}

void readSearchHistory(const Table &t, Plan *p, const PathMap &map) {
    QList<QPair<qint64, QString>> items;
    for (const QStringList &row : t.rows) {
        const QString search = map.convertText(t.at(row, QStringLiteral("Search")).trimmed());
        if (search.isEmpty()) continue;
        const qint64 filetime = t.at(row, QStringLiteral("Last Search Date")).toLongLong();
        items.append({filetime, search});
        SearchStat &stat = p->historyStats[search];
        stat.count = qMax(stat.count, qMax(1, t.at(row, QStringLiteral("Search Count")).toInt()));
        stat.last = qMax(stat.last, unixOfFiletime(filetime));
    }
    std::stable_sort(items.begin(), items.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    for (const auto &[when, search] : items)
        if (!p->history.contains(search)) p->history << search;
}

void readRunHistory(const Table &t, Plan *p, const PathMap &map) {
    for (const QStringList &row : t.rows) {
        const QString path = map.convert(t.at(row, QStringLiteral("Filename")).trimmed());
        if (path.isEmpty()) continue;
        p->runs.append({path, t.at(row, QStringLiteral("Run Count")).toUInt(), t.at(row, QStringLiteral("Last Run Date")).toLongLong()});
    }
}

// Bookmarks.csv: Name, Type, Folder, Case, Whole Word, Path, Diacritic, Prefix, Suffix, Ignore Punctuation,
// Ignore Whitespace, Regex, Search, Filter, Columns, Sort, Descending, View, Index, File List, Host, Link Type, Macro,
// Key, Icon. Blank matching options mean no change. Search, folder and separator records (Types 0..2) are represented.
// Native index and link context is retained; applying share/drive links requires platform mapping.
void readBookmarks(const Table &t, Plan *p, const PathMap &map) {
    int skipped = 0, unsupportedContext = 0, unusedFileLists = 0, unsupportedFolders = 0;
    for (const QStringList &row : t.rows) {
        Bookmark b;
        b.name = map.convertText(t.at(row, QStringLiteral("Name")).trimmed());
        const QString type = t.at(row, QStringLiteral("Type")).trimmed();
        if (b.name.isEmpty() || (!type.isEmpty() && type != QLatin1String("0") && type != QLatin1String("1") && type != QLatin1String("2"))) {
            ++skipped;
            continue;
        }
        b.kind = type.toInt();
        const QString index = t.at(row, QStringLiteral("Index")).trimmed();
        if ((!index.isEmpty() && index != QLatin1String("0") && index != QLatin1String("1") && index != QLatin1String("2")) ||
            (index != QLatin1String("2") && !t.at(row, QStringLiteral("Host")).trimmed().isEmpty())) ++unsupportedContext;
        b.fileListLocal = index == QLatin1String("0");
        b.etp = index == QLatin1String("2");
        b.etpHost = t.at(row, QStringLiteral("Host")).trimmed();
        bool validLink = false;
        const QString link = t.at(row, QStringLiteral("Link Type")).trimmed();
        b.linkType = link.toInt(&validLink);
        if (!link.isEmpty() && (!validLink || b.linkType < 0 || b.linkType > 3)) { ++unsupportedContext; b.linkType = 0; }
        // A blank option is one the bookmark does not set: "(No change)".
        auto mode = [&](const QString &name, const QString &alias = QString()) {
            QString v = t.at(row, name).trimmed();
            if (v.isEmpty() && !alias.isEmpty()) v = t.at(row, alias).trimmed();
            return v == QLatin1String("1") ? 1 : (v == QLatin1String("0") ? 0 : -1);
        };
        b.state.query = map.convertText(t.at(row, QStringLiteral("Search")).trimmed());
        const int modes[] = {mode(QStringLiteral("Case")), mode(QStringLiteral("Whole Word")), mode(QStringLiteral("Path")), mode(QStringLiteral("Regex")),
                             mode(QStringLiteral("Diacritic"), QStringLiteral("Diacritics")), mode(QStringLiteral("Prefix")), mode(QStringLiteral("Suffix")),
                             mode(QStringLiteral("Ignore Punctuation")), mode(QStringLiteral("Ignore Whitespace"))};
        for (int i = 0; i < 9; ++i) b.modes[i] = modes[i];
        b.filterName = capitalized(t.at(row, QStringLiteral("Filter")).trimmed());
        for (const QString &name : t.at(row, QStringLiteral("Columns")).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            const int c = columnOfName(name);
            if (c >= 0) b.columns.append(c);
        }
        const int sort = columnOfName(t.at(row, QStringLiteral("Sort")));
        if (sort >= 0) {
            b.sortColumn = sort;
            b.sortOrder = t.at(row, QStringLiteral("Descending")).trimmed() == QLatin1String("1") ? Qt::DescendingOrder : Qt::AscendingOrder;
        }
        const QString view = t.at(row, QStringLiteral("View")).trimmed();
        if (!view.isEmpty()) b.view = qBound(0, view.toInt(), 1024);
        const QString list = t.at(row, QStringLiteral("File List")).trimmed();
        // Older CSVs without an Index column used the file-list path itself as the selection.
        if (!list.isEmpty() && (index == QLatin1String("1") || t.column(QStringLiteral("Index")) < 0)) b.fileList = map.convert(list);
        else if (!list.isEmpty() && index.isEmpty()) ++unusedFileLists;
        b.macro = t.at(row, QStringLiteral("Macro")).trimmed();
        bool ok = false;
        const int key = t.at(row, QStringLiteral("Key")).trimmed().toInt(&ok);
        if (ok && key != 0) b.key = keyText(key);
        // An icon is kept when it names one from a theme; a Windows resource ("shell32.dll,4") means nothing here.
        const QString icon = t.at(row, QStringLiteral("Icon")).trimmed();
        if (!icon.isEmpty() && !icon.contains(QLatin1Char('%')) && !icon.contains(QLatin1Char('\\')) && !icon.contains(QLatin1Char(','))) b.icon = icon;
        QStringList folders;
        bool unsupportedFolder = false;
        for (const QString &part : t.at(row, QStringLiteral("Folder")).split(QLatin1Char('/'))) {
            const QString decoded = QUrl::fromPercentEncoding(part.toUtf8());
            unsupportedFolder |= decoded.contains(QLatin1Char('/'));
            folders << decoded;
        }
        if (unsupportedFolder) { ++unsupportedFolders; continue; }
        b.folder = folders.join(QLatin1Char('/'));
        p->bookmarks.append(b);
        p->bookmarkFilters.append(b.filterName);
    }
    if (unsupportedContext > 0) p->notes << QStringLiteral("%1 bookmarks contain inactive or unsupported index/server/link settings; supported fields were retained.").arg(unsupportedContext);
    if (unusedFileLists > 0) p->notes << QStringLiteral("%1 bookmarks have a file-list path without selecting the File List index; those paths were not applied.").arg(unusedFileLists);
    if (unsupportedFolders > 0) p->notes << QStringLiteral("%1 bookmarks with a literal slash inside a folder name were not imported.").arg(unsupportedFolders);
    if (skipped > 0) p->notes << QStringLiteral("Bookmarks.csv: %L1 entries with unknown types or empty names were left out").arg(skipped);
}

void readSession(const QByteArray &bytes, Plan *p, const PathMap &map) {
    const QJsonDocument doc = QJsonDocument::fromJson(bytes);
    QJsonObject window;
    if (doc.isArray() && !doc.array().isEmpty()) window = doc.array().first().toObject();
    else if (doc.isObject()) window = doc.object();
    const QJsonArray tabs = window.value(QStringLiteral("tabs")).toArray();
    for (const QJsonValue &v : tabs) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("is_closed")).toInt() != 0) continue;
        TabState t;
        t.query = map.convertText(o.value(QStringLiteral("search")).toString());
        t.matchCase = o.value(QStringLiteral("match_case")).toInt() != 0;
        t.wholeWord = o.value(QStringLiteral("match_whole_word")).toInt() != 0;
        t.matchPath = o.value(QStringLiteral("match_path")).toInt() != 0;
        t.regex = o.value(QStringLiteral("match_regex")).toInt() != 0;
        const char *names[] = {"match_diacritics", "match_prefix", "match_suffix", "ignore_punctuation", "ignore_whitespace"};
        for (int i = 0; i < 5; ++i)
            if (o.value(QString::fromLatin1(names[i])).toInt() != 0) t.matchOptions |= 1 << i;
        const int sort = columnOfName(o.value(QStringLiteral("sort")).toString());
        if (sort >= 0) t.sortColumn = sort;
        t.sortOrder = o.value(QStringLiteral("sort_ascending")).toInt(1) == 0 ? Qt::DescendingOrder : Qt::AscendingOrder;
        p->tabs.append(t);
        p->tabFilters.append(o.value(QStringLiteral("filter")).toString());
    }
    p->currentTab = qBound(0, window.value(QStringLiteral("tab_cursel")).toInt(), qMax(0, static_cast<int>(p->tabs.size()) - 1));
    const int wide = window.value(QStringLiteral("window_wide")).toInt(), high = window.value(QStringLiteral("window_high")).toInt();
    if (wide >= 400 && high >= 300 && !p->windowSize.isValid()) p->windowSize = QSize(wide, high);
}

}  // namespace

Plan sessionPlan(const QByteArray &bytes) {
    Plan p;
    readSession(bytes, &p, PathMap());
    return p;
}

QList<Bookmark> bookmarksFromCsv(const QByteArray &bytes, const PathMap &map, QString *error, QStringList *notes) {
    if (error) error->clear();
    if (notes) notes->clear();
    if (bytes.size() > BookmarkCsvMaxBytes) {
        if (error) *error = QStringLiteral("The bookmark CSV exceeds the 4 MiB import limit.");
        return {};
    }
    bool complete = false;
    QList<QStringList> rows = parseCsv(bytes, &complete);
    if (!complete || rows.isEmpty()) {
        if (error) *error = QStringLiteral("The bookmark CSV is empty or has an unfinished quoted field.");
        return {};
    }
    Table table; table.header = rows.takeFirst(); table.rows = std::move(rows);
    if (table.column(QStringLiteral("Name")) < 0 || table.column(QStringLiteral("Search")) < 0) {
        if (error) *error = QStringLiteral("The bookmark CSV must contain Name and Search columns.");
        return {};
    }
    Plan imported;
    readBookmarks(table, &imported, map);
    if (notes) *notes = imported.notes;
    return imported.bookmarks;
}

Plan plan(const QStringList &paths, const PathMap &map, const Options &current, const QList<CommandInfo> &commands) {
    Plan p;
    p.options = current;
    QStringList files;
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (info.isDir()) {
            for (const QFileInfo &f : QDir(path).entryInfoList(QDir::Files | QDir::Readable))
                files << f.absoluteFilePath();
        } else if (info.isFile()) {
            files << info.absoluteFilePath();
        }
    }
    for (const QString &path : files) {
        const QString name = QFileInfo(path).fileName().toLower();
        const QByteArray bytes = readFile(path);
        if (bytes.isEmpty()) continue;
        const int before = p.notes.size();
        if (name.endsWith(QLatin1String(".ini"))) {
            const auto ini = readIni(bytes);
            if (ini.contains(QStringLiteral("allow_open")) || (!ini.contains(QStringLiteral("window_wide")) && ini.size() < 20)) {
                // The small INI beside the program says what it allows, not what the user chose.
                p.notes << QStringLiteral("%1: nothing to import (it holds what Everything is allowed to do)").arg(QFileInfo(path).fileName());
                continue;
            }
            applyIni(ini, &p, map, commands);
            p.notes << QStringLiteral("%1: %2 settings and %3 keys differ from the ones here").arg(QFileInfo(path).fileName()).arg(p.settingsChanged).arg(p.keysChanged);
        } else if (name == QLatin1String("filters.csv")) {
            readFilters(tableOf(bytes), &p, map);
            p.notes << QStringLiteral("Filters.csv: %1 filters (with their columns, sort and view)").arg(p.filters.size());
        } else if (name == QLatin1String("bookmarks.csv")) {
            readBookmarks(tableOf(bytes), &p, map);
            p.notes << QStringLiteral("Bookmarks.csv: %1 bookmarks").arg(p.bookmarks.size());
        } else if (name == QLatin1String("search history.csv")) {
            readSearchHistory(tableOf(bytes), &p, map);
            p.notes << QStringLiteral("Search History.csv: %1 searches").arg(p.history.size());
        } else if (name == QLatin1String("run history.csv")) {
            readRunHistory(tableOf(bytes), &p, map);
            p.notes << QStringLiteral("Run History.csv: %L1 files").arg(p.runs.size());
        } else if (name == QLatin1String("session.json")) {
            readSession(bytes, &p, map);
            p.notes << QStringLiteral("Session.json: %1 tabs").arg(p.tabs.size());
        } else if (name.endsWith(QLatin1String(".db"))) {
            p.notes << QStringLiteral("%1: a database is not imported; open it with File > Open File List after turning it into a file list").arg(QFileInfo(path).fileName());
        } else {
            continue;
        }
        if (p.notes.size() > before) p.readFiles << path;
    }
    return p;
}

}  // namespace Importer
