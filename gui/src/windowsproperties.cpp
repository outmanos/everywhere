#include "windowsproperties.h"
#include "resultmodel.h"
#include "settingsfile.h"

#include <QCollator>
#include <QStringList>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <propsys.h>
#endif

namespace WindowsProperties {
namespace {

constexpr int Slots = ResultModel::WindowsPropertyLast - ResultModel::WindowsProperty0 + 1;
const QString SlotsKey = QStringLiteral("windowsPropertyColumns");

#ifdef Q_OS_WIN
QString takeText(LPWSTR text) {
    if (!text) return {};
    const QString out = QString::fromWCharArray(text);
    CoTaskMemFree(text);
    return out;
}

QString typeOf(IPropertyDescription *description) {
    VARTYPE type = VT_EMPTY;
    if (FAILED(description->GetPropertyType(&type))) return QStringLiteral("Text");
    switch (type & VT_TYPEMASK) {
    case VT_FILETIME: case VT_DATE: return QStringLiteral("Date");
    case VT_BOOL: return QStringLiteral("Yes/No");
    case VT_I1: case VT_I2: case VT_I4: case VT_I8: case VT_INT: case VT_UI1: case VT_UI2: case VT_UI4: case VT_UI8: case VT_UINT: case VT_R4: case VT_R8:
        return QStringLiteral("Number");
    default: return QStringLiteral("Text");
    }
}
#endif

QStringList &slotNames() {
    static QStringList names = [] {
        QStringList kept = AppSettings().value(SlotsKey).toStringList();
        while (kept.size() < Slots) kept << QString();
        return kept.mid(0, Slots);
    }();
    return names;
}

} // namespace

const QList<Property> &all() {
    static const QList<Property> list = [] {
        QList<Property> out;
#ifdef Q_OS_WIN
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IPropertyDescriptionList *descriptions = nullptr;
        // The properties Windows means to be shown as columns, as Explorer's Choose Details lists them.
        if (SUCCEEDED(PSEnumeratePropertyDescriptions(PDEF_COLUMN, IID_PPV_ARGS(&descriptions)))) {
            UINT count = 0;
            descriptions->GetCount(&count);
            for (UINT at = 0; at < count; ++at) {
                IPropertyDescription *description = nullptr;
                if (FAILED(descriptions->GetAt(at, IID_PPV_ARGS(&description)))) continue;
                LPWSTR canonical = nullptr, display = nullptr;
                description->GetCanonicalName(&canonical);
                description->GetDisplayName(&display);
                Property p{takeText(canonical), takeText(display), typeOf(description)};
                description->Release();
                if (p.canonical.isEmpty()) continue;
                if (p.display.isEmpty()) p.display = p.canonical;
                out << p;
            }
            descriptions->Release();
        }
        if (SUCCEEDED(com)) CoUninitialize();
        QCollator collator;
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(out.begin(), out.end(), [&collator](const Property &a, const Property &b) { return collator.compare(a.display, b.display) < 0; });
#endif
        return out;
    }();
    return list;
}

QString displayName(const QString &canonical) {
    for (const Property &p : all())
        if (p.canonical == canonical) return p.display;
    return canonical;
}

QString nameOf(int column) {
    if (!ResultModel::isWindowsPropertyColumn(column)) return {};
    return slotNames().value(column - ResultModel::WindowsProperty0);
}

int column(const QString &canonical) {
    if (canonical.isEmpty()) return -1;
    QStringList &names = slotNames();
    int slot = static_cast<int>(names.indexOf(canonical));
    if (slot < 0) slot = static_cast<int>(names.indexOf(QString()));
    if (slot < 0) {
        // Every slot holds a property: the one given longest ago that is not shown is given again.
        AppSettings settings;
        const QStringList shown = settings.value(QStringLiteral("columns")).toStringList();
        int next = settings.value(SlotsKey + QStringLiteral("Next")).toInt();
        for (int tried = 0; tried < Slots && slot < 0; ++tried, next = (next + 1) % Slots)
            if (!shown.contains(QString::number(ResultModel::WindowsProperty0 + next))) slot = next;
        if (slot < 0) return -1;
        settings.setValue(SlotsKey + QStringLiteral("Next"), (slot + 1) % Slots);
    }
    if (names[slot] != canonical) {
        names[slot] = canonical;
        AppSettings().setValue(SlotsKey, names);
    }
    return ResultModel::WindowsProperty0 + slot;
}

int choiceColumn(int id) {
    if (id < ChoiceBase) return id;
    const int at = id - ChoiceBase;
    return at < all().size() ? column(all()[at].canonical) : -1;
}

} // namespace WindowsProperties
