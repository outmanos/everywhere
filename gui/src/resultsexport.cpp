#include "i18n.h"
#include "resultsexport.h"
#include "files.h"
#include "protocol.h"
#include "resultmodel.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUrl>

#ifdef Q_OS_WIN
#include <QGuiApplication>

#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

namespace ResultsExport {
namespace {
QByteArray jsonString(const QString &text) {
    const QByteArray encoded = QJsonDocument(QJsonArray{Files::shown(text)}).toJson(QJsonDocument::Compact);
    return encoded.mid(1, encoded.size() - 2);
}
QString quoted(QString text) {
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}
bool dateColumn(const QString &name) { return name.startsWith(QLatin1String("Date ")); }
QByteArray jsonValue(const QVariant &value) {
    switch (value.metaType().id()) {
    case QMetaType::Bool: return value.toBool() ? "true" : "false";
    case QMetaType::Int: case QMetaType::LongLong: return QByteArray::number(value.toLongLong());
    case QMetaType::UInt: case QMetaType::ULongLong: return QByteArray::number(value.toULongLong());
    case QMetaType::Float: case QMetaType::Double: return QByteArray::number(value.toDouble(), 'g', 17);
    default: return jsonString(value.toString());
    }
}
}

QStringList filters() {
    return {QStringLiteral("CSV Comma Separated Values (*.csv)"), QStringLiteral("EFU Everything File List (*.efu)"),
            QStringLiteral("HTML Web Page (*.html)"), QStringLiteral("JSON JavaScript Object Notation (*.json)"),
            QStringLiteral("M3U Winamp Playlist (*.m3u)"), QStringLiteral("M3U8 Winamp Playlist (UTF-8) (*.m3u8)"),
            QStringLiteral("TXT Tab Separated Values (*.txt)"), QStringLiteral("TXT Text Files (*.txt)"), QStringLiteral("All Files (*)")};
}
Format formatForPath(const QString &path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    const QStringList known = {QStringLiteral("csv"), QStringLiteral("efu"), QStringLiteral("html"), QStringLiteral("json"), QStringLiteral("m3u"), QStringLiteral("m3u8"), QStringLiteral("tsv"), QStringLiteral("txt")};
    const int at = known.indexOf(ext);
    return at < 0 ? Format::Text : static_cast<Format>(at);
}
Dialog::Dialog(QWidget *parent, const QString &title, bool hasSelection, Format initial) : QFileDialog(parent, title) {
    setAcceptMode(QFileDialog::AcceptSave);
    setFileMode(QFileDialog::AnyFile);
    setOption(QFileDialog::DontUseNativeDialog);  // the selection switch must remain inside the save form
    setNameFilters(filters());
    selectNameFilter(filters().value(static_cast<int>(initial), filters()[1]));
    auto suffix = [this] {
        const int at = filters().indexOf(selectedNameFilter());
        const QStringList extensions = {QStringLiteral("csv"), QStringLiteral("efu"), QStringLiteral("html"), QStringLiteral("json"), QStringLiteral("m3u"), QStringLiteral("m3u8"), QStringLiteral("txt"), QStringLiteral("txt")};
        setDefaultSuffix(extensions.value(at));
    };
    connect(this, &QFileDialog::filterSelected, this, suffix);
    suffix();
    m_selection = new QCheckBox(I18n::text("Export selection only"), this);
    m_selection->setEnabled(hasSelection);
    if (auto *grid = qobject_cast<QGridLayout *>(layout())) grid->addWidget(m_selection, grid->rowCount(), 0, 1, grid->columnCount());
}
Format Dialog::format() const {
#ifdef Q_OS_WIN
    if (m_native) return m_nativeFilter >= 8 ? Format::Auto : static_cast<Format>(m_nativeFilter);
#endif
    const int at = filters().indexOf(selectedNameFilter());
    return at < 0 || at >= 8 ? Format::Auto : static_cast<Format>(at);
}
bool Dialog::selectionOnly() const {
#ifdef Q_OS_WIN
    if (m_native) return m_nativeSelection;
#endif
    return m_selection->isEnabled() && m_selection->isChecked();
}

QString Dialog::ask() {
#ifdef Q_OS_WIN
    // Windows' dialog can hold one more check box, which Qt's way to it does not offer.
    IFileSaveDialog *dialog = nullptr;
    if (QGuiApplication::platformName() == QLatin1String("windows") &&
        SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        constexpr DWORD OnlySelection = 1;
        const QStringList names = filters();
        std::vector<std::pair<std::wstring, std::wstring>> texts;
        for (const QString &name : names)
            // Windows adds the pattern by itself to the name of "All Files".
            texts.emplace_back((name.endsWith(QLatin1String("(*)")) ? name.chopped(4) : name).toStdWString(), name.section(QLatin1Char('('), -1).chopped(1).toStdWString());
        std::vector<COMDLG_FILTERSPEC> kinds;
        for (const auto &[name, pattern] : texts) kinds.push_back({name.c_str(), pattern.c_str()});
        dialog->SetTitle(windowTitle().toStdWString().c_str());
        dialog->SetFileTypes(static_cast<UINT>(kinds.size()), kinds.data());
        dialog->SetFileTypeIndex(static_cast<UINT>(qMax(0, static_cast<int>(names.indexOf(selectedNameFilter())))) + 1);
        dialog->SetDefaultExtension(defaultSuffix().toStdWString().c_str());
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
        IFileDialogCustomize *more = nullptr;
        if (SUCCEEDED(dialog->QueryInterface(IID_PPV_ARGS(&more)))) {
            more->AddCheckButton(OnlySelection, m_selection->text().toStdWString().c_str(), FALSE);
            if (!m_selection->isEnabled()) more->SetControlState(OnlySelection, CDCS_VISIBLE);
        }
        QString path;
        const HWND owner = parentWidget() ? reinterpret_cast<HWND>(parentWidget()->window()->winId()) : nullptr;
        IShellItem *chosen = nullptr;
        if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResult(&chosen))) {
            PWSTR name = nullptr;
            if (SUCCEEDED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
                path = QDir::fromNativeSeparators(QString::fromWCharArray(name));
                CoTaskMemFree(name);
            }
            chosen->Release();
            UINT kind = 1;
            dialog->GetFileTypeIndex(&kind);
            BOOL only = FALSE;
            if (more) more->GetCheckButtonState(OnlySelection, &only);
            m_native = true;
            m_nativeFilter = static_cast<int>(kind) - 1;
            m_nativeSelection = m_selection->isEnabled() && only;
        }
        if (more) more->Release();
        dialog->Release();
        return path;
    }
#endif
    return exec() == QDialog::Accepted ? selectedFiles().value(0) : QString();
}

bool Writer::put(const QByteArray &bytes) {
    if (m_ok) m_ok = m_device.write(bytes) == bytes.size();
    return m_ok;
}
Writer::Writer(QIODevice &device, Format format, const QStringList &columns) : m_device(device), m_format(format), m_columns(columns) {
    if (format == Format::Json) put("[\r\n");
    else if (format == Format::M3u || format == Format::M3u8) put("#EXTM3U\r\n");
    else if (format == Format::Html) {
        put("<!doctype html>\r\n<meta charset=\"utf-8\">\r\n<table><thead><tr>");
        for (const QString &title : columns) put("<th>" + title.toHtmlEscaped().toUtf8() + "</th>");
        put("</tr></thead><tbody>\r\n");
    } else if (format != Format::Text) {
        QStringList headings;
        for (const QString &name : columns) headings << (format == Format::Efu && !name.contains(QLatin1Char(',')) && !name.contains(QLatin1Char('"')) && !name.contains(QLatin1Char('\n')) ? name : quoted(name));
        put((headings.join(format == Format::Tsv ? QLatin1Char('\t') : QLatin1Char(',')) + QStringLiteral("\r\n")).toUtf8());
    }
}
QString Writer::cell(const QVariant &value, int column) const {
    const QString name = m_columns.value(column);
    if (name == QLatin1String("Attributes")) return ResultModel::formatAttributes(value.toUInt());
    if (m_format == Format::Html && name == QLatin1String("Size")) return value.isValid() ? ResultModel::formatSize(value.toULongLong()) : QString();
    if (dateColumn(name)) {
        if (m_format == Format::Html) return ResultModel::formatTime(value.toLongLong());
        const qint64 date = value.toLongLong();
        return date <= 0 ? QString() : QDateTime::fromMSecsSinceEpoch(date / 10000 - 11644473600000LL).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    }
    return value.toString();
}
bool Writer::row(const QString &name, bool folder, const QList<QVariant> &columns) {
    if (m_finished) return false;
    QString filename = name;
    QList<QVariant> values = columns;
#ifdef Q_OS_WIN
    // As Windows and Everything write them. A list can also hold paths of another system: those stay as they are.
    const auto native = [](const QString &path) {
        const bool here = (path.size() > 1 && path[1] == QLatin1Char(':')) || path.startsWith(QLatin1String("//"));
        return here ? QDir::toNativeSeparators(path) : path;
    };
    filename = native(filename);
    for (const char *title : {"Filename", "Path"}) {
        const int at = static_cast<int>(m_columns.indexOf(QLatin1String(title)));
        if (at >= 0 && at < values.size()) values[at] = native(values[at].toString());
    }
#endif
    if (m_folderSlash && folder && !name.endsWith(QLatin1Char('/')) && !name.endsWith(QLatin1Char('\\'))) {
        filename += filename.contains(QLatin1Char('\\')) && !filename.contains(QLatin1Char('/')) ? QLatin1Char('\\') : QLatin1Char('/');
        const int at = static_cast<int>(m_columns.indexOf(QLatin1String("Filename")));
        if (at >= 0 && at < values.size()) values[at] = filename;
    }
    if (m_format == Format::Text || m_format == Format::M3u || m_format == Format::M3u8) return put(ev::encodePath(filename + QStringLiteral("\r\n")));
    if (m_format == Format::Json) {
        if (!m_first) put(",\r\n");
        m_first = false;
        put("\t{\r\n\t\t\"filename\":" + jsonString(filename) + ",\r\n\t\t\"is_folder\":" + (folder ? "true" : "false"));
        for (int i = 0; i < m_columns.size(); ++i) {
            QString key = m_columns[i].toLower().replace(QLatin1Char(' '), QLatin1Char('_'));
            if (key == QLatin1String("name") || key == QLatin1String("path") || key == QLatin1String("filename")) continue;
            const QVariant value = values.value(i);
            if (!value.isValid() || value.isNull() || (dateColumn(m_columns[i]) && value.toLongLong() <= 0)) continue;
            if (folder && key == QLatin1String("size") && value.toULongLong() == 0) continue;
            put(",\r\n\t\t" + jsonString(key) + ":" + jsonValue(value));
        }
        return put("\r\n\t}");
    }
    if (m_format == Format::Html) {
        put("<tr>");
        for (int i = 0; i < m_columns.size(); ++i) {
            QByteArray text = Files::shown(cell(values.value(i), i)).toHtmlEscaped().toUtf8();
            const QString title = m_columns[i];
            if (title == QLatin1String("Name") || title == QLatin1String("Filename") || title == QLatin1String("Path")) {
                const QString target = QDir::fromNativeSeparators(title == QLatin1String("Path") ? values.value(i).toString() : filename);
                text = "<a href=\"" + Files::url(target).toString(QUrl::FullyEncoded).toHtmlEscaped().toUtf8() + "\">" + text + "</a>";
            }
            put("<td>" + text + "</td>");
        }
        return put("</tr>\r\n");
    }
    QStringList fields;
    for (int i = 0; i < m_columns.size(); ++i) {
        const QVariant value = values.value(i);
        if (m_format == Format::Efu) {
            const QString text = value.toString();
            fields << (i == 0 || text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"')) || text.contains(QLatin1Char('\n')) ? quoted(text) : text);
        } else {
            const QString text = cell(value, i);
            fields << (value.metaType().id() == QMetaType::QString && !dateColumn(m_columns[i]) ? quoted(text) : text);
        }
    }
    return put(ev::encodePath(fields.join(m_format == Format::Tsv ? QLatin1Char('\t') : QLatin1Char(',')) + QStringLiteral("\r\n")));
}
bool Writer::finish() {
    if (m_finished) return m_ok;
    m_finished = true;
    if (m_format == Format::Json) put("\r\n]");
    if (m_format == Format::Html) put("</tbody></table>\r\n");
    return m_ok;
}
}
