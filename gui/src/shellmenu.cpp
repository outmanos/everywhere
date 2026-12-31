#include "shellmenu.h"

#ifdef Q_OS_WIN

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMenu>
#include <QScreen>
#include <QWidget>
#include <QWindow>

#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

namespace ShellMenu {
namespace {

constexpr UINT FirstShellId = 1, LastShellId = 0x7FFF, FirstOwnId = 0x8000;

// The shell menu that is open, for the messages its submenus need.
IContextMenu2 *g_menu2 = nullptr;
IContextMenu3 *g_menu3 = nullptr;

// The most items of different folders Windows is asked about: each is looked up on the drive before the menu opens.
constexpr int MostApart = 1000;

bool apart(const QStringList &paths) {
    const QString folder = QFileInfo(paths.value(0)).absolutePath();
    for (const QString &path : paths)
        if (QFileInfo(path).absolutePath().compare(folder, Qt::CaseInsensitive) != 0) return true;
    return false;
}

// Which kinds of items there are.
void kindsOf(const QStringList &paths, bool *folders, bool *files) {
    for (const QString &path : paths) (QFileInfo(path).isDir() ? *folders : *files) = true;
}

// The menu for items of different folders, or null. They are given to the desktop, which knows any item by its whole
// path; the keys say which programs may add entries, since the desktop does not look at the kinds by itself.
IContextMenu *contextMenuApart(HWND owner, const QStringList &paths) {
    if (paths.size() > MostApart) return nullptr;
    std::vector<PIDLIST_ABSOLUTE> absolute;
    for (const QString &path : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        if (FAILED(SHParseDisplayName(native.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) break;
        absolute.push_back(pidl);
    }
    IContextMenu *menu = nullptr;
    IShellFolder *desktop = nullptr;
    if (absolute.size() == static_cast<size_t>(paths.size()) && SUCCEEDED(SHGetDesktopFolder(&desktop))) {
        bool folders = false, files = false, same = true;
        kindsOf(paths, &folders, &files);
        const QString suffix = QFileInfo(paths.first()).suffix();
        for (const QString &path : paths) same = same && QFileInfo(path).suffix().compare(suffix, Qt::CaseInsensitive) == 0;
        std::vector<HKEY> keys;
        HKEY key = nullptr;
        if (files && !folders && same && !suffix.isEmpty() &&
            SUCCEEDED(AssocQueryKeyW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCKEY_CLASS, (QLatin1Char('.') + suffix).toStdWString().c_str(), nullptr, &key)))
            keys.push_back(key);
        const auto add = [&](const wchar_t *name) {
            if (RegOpenKeyExW(HKEY_CLASSES_ROOT, name, 0, KEY_READ, &key) == ERROR_SUCCESS) keys.push_back(key);
        };
        if (files && !folders) add(L"*");
        if (folders && !files) {
            add(L"Directory");
            add(L"Folder");
        }
        add(L"AllFilesystemObjects");
        const ITEMIDLIST none{};
        DEFCONTEXTMENU wanted{};
        wanted.hwnd = owner;
        wanted.pidlFolder = reinterpret_cast<PCIDLIST_ABSOLUTE>(&none);
        wanted.psf = desktop;
        wanted.cidl = static_cast<UINT>(absolute.size());
        wanted.apidl = reinterpret_cast<PCUITEMID_CHILD_ARRAY>(const_cast<PCIDLIST_ABSOLUTE *>(absolute.data()));
        wanted.cKeys = static_cast<UINT>(keys.size());
        wanted.aKeys = keys.data();
        if (FAILED(SHCreateDefaultContextMenu(&wanted, IID_PPV_ARGS(&menu)))) menu = nullptr;
        for (HKEY k : keys) RegCloseKey(k);
        desktop->Release();
    }
    for (PIDLIST_ABSOLUTE pidl : absolute) CoTaskMemFree(pidl);
    return menu;
}

// The context menu Windows has for the items, or null.
IContextMenu *contextMenuOf(HWND owner, const QStringList &paths) {
    if (paths.isEmpty()) return nullptr;
    if (apart(paths)) return contextMenuApart(owner, paths);
    std::vector<PIDLIST_ABSOLUTE> absolute;
    std::vector<PCUITEMID_CHILD> children;
    IShellFolder *parent = nullptr;
    IContextMenu *menu = nullptr;
    bool ok = true;
    for (const QString &path : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        if (FAILED(SHParseDisplayName(native.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) { ok = false; break; }
        absolute.push_back(pidl);
        IShellFolder *itsParent = nullptr;
        PCUITEMID_CHILD child = nullptr;
        if (FAILED(SHBindToParent(pidl, IID_PPV_ARGS(&itsParent), &child))) { ok = false; break; }
        if (!parent) parent = itsParent; else itsParent->Release();
        children.push_back(child);
    }
    if (ok && parent)
        parent->GetUIObjectOf(owner, static_cast<UINT>(children.size()), children.data(), IID_IContextMenu, nullptr, reinterpret_cast<void **>(&menu));
    if (parent) parent->Release();
    for (PIDLIST_ABSOLUTE pidl : absolute) CoTaskMemFree(pidl);
    return menu;
}

// The window's actions as menu items at `position` (submenus as submenus); `ids` gets the action of each id.
int insertActions(HMENU menu, int position, const QList<QAction *> &actions, std::vector<QAction *> &ids) {
    int added = 0;
    for (QAction *action : actions) {
        if (!action->isVisible()) continue;
        if (action->isSeparator()) {
            InsertMenuW(menu, position + added, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
        } else if (QMenu *sub = action->menu()) {
            HMENU popup = CreatePopupMenu();
            insertActions(popup, 0, sub->actions(), ids);
            const std::wstring text = action->text().toStdWString();
            InsertMenuW(menu, position + added, MF_BYPOSITION | MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(popup), text.c_str());
        } else {
            const UINT id = FirstOwnId + static_cast<UINT>(ids.size());
            ids.push_back(action);
            const std::wstring text = action->text().toStdWString();
            UINT flags = MF_BYPOSITION | MF_STRING;
            if (!action->isEnabled()) flags |= MF_GRAYED;
            if (action->isCheckable() && action->isChecked()) flags |= MF_CHECKED;
            InsertMenuW(menu, position + added, flags, id, text.c_str());
        }
        ++added;
    }
    return added;
}

// The shell's menu with the window's items under its Open. Null when Windows has none.
HMENU build(IContextMenu *shell, const QStringList &paths, const QList<QAction *> &ours, bool extended, std::vector<QAction *> &ids) {
    HMENU menu = CreatePopupMenu();
    UINT flags = CMF_NORMAL | CMF_CANRENAME;
    if (extended) flags |= CMF_EXTENDEDVERBS;
    if (FAILED(shell->QueryContextMenu(menu, 0, FirstShellId, LastShellId, flags))) {
        DestroyMenu(menu);
        return nullptr;
    }
    if (!ours.isEmpty()) {
        // Under what a double click does, which is the first entry, and in one group with it.
        const int at = GetMenuItemCount(menu) > 0 && opens(paths) ? 1 : 0;
        const int added = insertActions(menu, at, ours, ids);
        InsertMenuW(menu, at + added, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
    }
    return menu;
}

// Whether this command of the shell's menu is Rename.
bool isRename(IContextMenu *shell, UINT command) {
    wchar_t verb[64] = {};
    if (FAILED(shell->GetCommandString(command, GCS_VERBW, nullptr, reinterpret_cast<LPSTR>(verb), static_cast<UINT>(std::size(verb))))) return false;
    return CompareStringOrdinal(verb, -1, L"rename", -1, TRUE) == CSTR_EQUAL;
}

POINT physical(QWidget *owner, const QPoint &global) {
    QScreen *screen = owner->screen();
    const qreal dpr = screen ? screen->devicePixelRatio() : 1.0;
    const QPoint origin = screen ? screen->geometry().topLeft() : QPoint();
    const QPoint p = origin + (global - origin) * dpr;
    return {p.x(), p.y()};
}

}  // namespace

bool opens(const QStringList &paths) {
    if (!apart(paths)) return true;
    bool folders = false, files = false;
    kindsOf(paths, &folders, &files);
    return !(folders && files);
}

bool properties(const QStringList &paths) {
    if (paths.isEmpty()) return false;
    if (off) {
        asked = paths;
        return true;
    }
    std::vector<PIDLIST_ABSOLUTE> absolute;
    bool ok = true;
    for (const QString &path : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        if (FAILED(SHParseDisplayName(native.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) { ok = false; break; }
        absolute.push_back(pidl);
    }
    IShellItemArray *items = nullptr;
    IDataObject *data = nullptr;
    if (ok) ok = SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(absolute.size()), const_cast<PCIDLIST_ABSOLUTE_ARRAY>(absolute.data()), &items));
    if (ok) ok = SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)));
    // The sheet runs on its own thread; this returns at once.
    if (ok) ok = SUCCEEDED(SHMultiFileProperties(data, 0));
    if (data) data->Release();
    if (items) items->Release();
    for (PIDLIST_ABSOLUTE pidl : absolute) CoTaskMemFree(pidl);
    return ok;
}

bool exec(QWidget *owner, const QStringList &paths, const QList<QAction *> &ours, const QPoint &global, bool extended, const std::function<void()> &rename) {
    const HWND hwnd = reinterpret_cast<HWND>(owner->window()->winId());
    IContextMenu *shell = contextMenuOf(hwnd, paths);
    if (!shell) return false;
    std::vector<QAction *> ids;
    HMENU menu = build(shell, paths, ours, extended, ids);
    if (!menu) {
        shell->Release();
        return false;
    }
    shell->QueryInterface(IID_PPV_ARGS(&g_menu2));
    shell->QueryInterface(IID_PPV_ARGS(&g_menu3));
    const POINT at = physical(owner, global);
    SetForegroundWindow(hwnd);
    const UINT chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, hwnd, nullptr);
    if (g_menu3) { g_menu3->Release(); g_menu3 = nullptr; }
    if (g_menu2) { g_menu2->Release(); g_menu2 = nullptr; }
    if (chosen >= FirstOwnId && chosen - FirstOwnId < ids.size()) {
        ids[chosen - FirstOwnId]->trigger();
    } else if (chosen >= FirstShellId && chosen <= LastShellId && isRename(shell, chosen - FirstShellId)) {
        rename();
    } else if (chosen >= FirstShellId && chosen <= LastShellId) {
        CMINVOKECOMMANDINFOEX info{};
        info.cbSize = sizeof info;
        info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        const Qt::KeyboardModifiers keys = QGuiApplication::queryKeyboardModifiers();
        if (keys & Qt::ControlModifier) info.fMask |= CMIC_MASK_CONTROL_DOWN;
        if (keys & Qt::ShiftModifier) info.fMask |= CMIC_MASK_SHIFT_DOWN;
        info.hwnd = hwnd;
        info.lpVerb = MAKEINTRESOURCEA(chosen - FirstShellId);
        info.lpVerbW = MAKEINTRESOURCEW(chosen - FirstShellId);
        info.nShow = SW_SHOWNORMAL;
        info.ptInvoke = at;
        shell->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO *>(&info));
    }
    DestroyMenu(menu);
    shell->Release();
    return true;
}

QStringList texts(QWidget *owner, const QStringList &paths, const QList<QAction *> &ours, bool extended) {
    OleInitialize(nullptr);  // a window on a screen has done this; one of the tests may have none
    QStringList out;
    IContextMenu *shell = contextMenuOf(reinterpret_cast<HWND>(owner->window()->winId()), paths);
    if (!shell) return out;
    std::vector<QAction *> ids;
    if (HMENU menu = build(shell, paths, ours, extended, ids)) {
        for (int i = 0, n = GetMenuItemCount(menu); i < n; ++i) {
            wchar_t text[512] = {};
            MENUITEMINFOW info{};
            info.cbSize = sizeof info;
            info.fMask = MIIM_FTYPE | MIIM_STRING;
            info.dwTypeData = text;
            info.cch = static_cast<UINT>(std::size(text) - 1);
            GetMenuItemInfoW(menu, i, TRUE, &info);
            out << ((info.fType & MFT_SEPARATOR) ? QString() : QString::fromWCharArray(text));
        }
        DestroyMenu(menu);
    }
    shell->Release();
    return out;
}

bool handleMessage(void *message, qintptr *result) {
    if (!g_menu2 && !g_menu3) return false;
    const MSG *msg = static_cast<const MSG *>(message);
    switch (msg->message) {
    case WM_INITMENUPOPUP:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
    case WM_MENUCHAR: {
        LRESULT answer = 0;
        if (g_menu3 && SUCCEEDED(g_menu3->HandleMenuMsg2(msg->message, msg->wParam, msg->lParam, &answer))) {
            if (result) *result = answer;
            return true;
        }
        if (g_menu2 && msg->message != WM_MENUCHAR && SUCCEEDED(g_menu2->HandleMenuMsg(msg->message, msg->wParam, msg->lParam))) {
            if (result) *result = msg->message == WM_INITMENUPOPUP ? 0 : TRUE;
            return true;
        }
        return false;
    }
    default:
        return false;
    }
}

}  // namespace ShellMenu

#endif
