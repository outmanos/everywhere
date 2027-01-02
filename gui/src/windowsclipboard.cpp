#include <QtGlobal>

#ifdef Q_OS_WIN

#include "slowreads.h"
#include "windowsclipboard.h"

#include <QDir>
#include <QDropEvent>
#include <QGuiApplication>
#include <QMimeData>
#include <QScopedValueRollback>
#include <QWindowsMimeConverter>

#include <windows.h>
#include <objidl.h>
#include <ole2.h>
#include <shlobj.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

const wchar_t *PreferredDropEffectName() { return L"Preferred DropEffect"; }

UINT PreferredDropEffectFormat() {
    static const UINT format = RegisterClipboardFormatW(PreferredDropEffectName());
    return format;
}

FORMATETC hdropFormat() { return {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
FORMATETC dropEffectFormat() { return {static_cast<CLIPFORMAT>(PreferredDropEffectFormat()), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }
FORMATETC textFormat() { return {CF_UNICODETEXT, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}; }

std::vector<FORMATETC> offeredFormats() { return {hdropFormat(), dropEffectFormat(), textFormat()}; }

HGLOBAL wideText(const QString &text) {
    const std::wstring wide = text.toStdWString();
    HGLOBAL block = GlobalAlloc(GHND, (wide.size() + 1) * sizeof(wchar_t));
    if (!block) return nullptr;
    auto *target = static_cast<wchar_t *>(GlobalLock(block));
    if (!target) {
        GlobalFree(block);
        return nullptr;
    }
    memcpy(target, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(block);
    return block;
}

HGLOBAL fileDrop(const QStringList &paths) {
    size_t bytes = sizeof(DROPFILES);
    for (const QString &path : paths) bytes += (path.toStdWString().size() + 1) * sizeof(wchar_t);
    bytes += sizeof(wchar_t);  // the list ends with an extra null
    HGLOBAL block = GlobalAlloc(GHND, bytes);
    if (!block) return nullptr;
    auto *drop = static_cast<DROPFILES *>(GlobalLock(block));
    if (!drop) {
        GlobalFree(block);
        return nullptr;
    }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    auto *cursor = reinterpret_cast<wchar_t *>(reinterpret_cast<BYTE *>(drop) + sizeof(DROPFILES));
    for (const QString &path : paths) {
        const std::wstring wide = QDir::toNativeSeparators(path).toStdWString();
        memcpy(cursor, wide.c_str(), wide.size() * sizeof(wchar_t));
        cursor += wide.size();
        *cursor++ = L'\0';
    }
    *cursor = L'\0';
    GlobalUnlock(block);
    return block;
}

HGLOBAL dropEffect(bool move) {
    HGLOBAL block = GlobalAlloc(GHND, sizeof(DWORD));
    if (!block) return nullptr;
    auto *value = static_cast<DWORD *>(GlobalLock(block));
    if (!value) {
        GlobalFree(block);
        return nullptr;
    }
    *value = move ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(block);
    return block;
}

class FormatEnum final : public IEnumFORMATETC {
public:
    explicit FormatEnum(std::vector<FORMATETC> formats, size_t index = 0) : m_formats(std::move(formats)), m_index(index) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override {
        if (!object) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
            *object = static_cast<IEnumFORMATETC *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --m_refs;
        if (!refs) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC *out, ULONG *fetched) override {
        if (!out || (count > 1 && !fetched)) return E_INVALIDARG;
        ULONG done = 0;
        while (done < count && m_index < m_formats.size()) out[done++] = m_formats[m_index++];
        if (fetched) *fetched = done;
        return done == count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Skip(ULONG count) override {
        m_index = m_index + count > m_formats.size() ? m_formats.size() : m_index + count;
        return m_index < m_formats.size() ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Reset() override {
        m_index = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC **out) override {
        if (!out) return E_INVALIDARG;
        *out = new FormatEnum(m_formats, m_index);
        return S_OK;
    }

private:
    ~FormatEnum() = default;
    std::vector<FORMATETC> m_formats;
    size_t m_index = 0;
    LONG m_refs = 1;
};

class FileDataObject final : public IDataObject {
public:
    FileDataObject(QStringList paths, bool move) : m_paths(std::move(paths)), m_move(move) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override {
        if (!object) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *object = static_cast<IDataObject *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --m_refs;
        if (!refs) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC *format, STGMEDIUM *medium) override {
        if (!format || !medium) return E_INVALIDARG;
        if (format->cfFormat == CF_HDROP && (format->tymed & TYMED_HGLOBAL)) {
            const HGLOBAL block = fileDrop(m_paths);
            if (!block) return STG_E_MEDIUMFULL;
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = block;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }
        if (format->cfFormat == PreferredDropEffectFormat() && (format->tymed & TYMED_HGLOBAL)) {
            const HGLOBAL block = dropEffect(m_move);
            if (!block) return STG_E_MEDIUMFULL;
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = block;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }
        if (format->cfFormat == CF_UNICODETEXT && (format->tymed & TYMED_HGLOBAL)) {
            // Some programs ask for text first; give them the selected paths, one per line.
            const HGLOBAL block = wideText(m_paths.join(QStringLiteral("\r\n")));
            if (!block) return STG_E_MEDIUMFULL;
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = block;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC *, STGMEDIUM *) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC *format) override {
        if (!format) return E_INVALIDARG;
        if (format->cfFormat == CF_HDROP || format->cfFormat == PreferredDropEffectFormat() || format->cfFormat == CF_UNICODETEXT)
            return S_OK;
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC *, FORMATETC *out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC *, STGMEDIUM *, BOOL) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC **out) override {
        if (!out) return E_INVALIDARG;
        if (direction != DATADIR_GET) {
            *out = nullptr;
            return E_NOTIMPL;
        }
        *out = new FormatEnum(offeredFormats());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC *, DWORD, IAdviseSink *, DWORD *) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA **out) override {
        if (out) *out = nullptr;
        return OLE_E_ADVISENOTSUPPORTED;
    }

private:
    ~FileDataObject() = default;
    QStringList m_paths;
    bool m_move = false;
    LONG m_refs = 1;
};

struct OleSession {
    OleSession() : result(OleInitialize(nullptr)) {}
    ~OleSession() {
        if (SUCCEEDED(result)) OleUninitialize();
    }
    bool usable() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }
    HRESULT result;
};

QString errorText(const char *what, HRESULT code) {
    return QStringLiteral("%1 (0x%2)").arg(QString::fromLatin1(what)).arg(static_cast<quint32>(code), 8, 16, QLatin1Char('0'));
}

}  // namespace

namespace WindowsClipboard {

// A window without a screen (the tests) has a clipboard of its own, and leaves the user's alone.
static bool onScreen() { return QGuiApplication::platformName() == QLatin1String("windows"); }

bool copyFiles(const QStringList &paths, bool move, QString *error) {
    if (paths.isEmpty()) {
        if (error) *error = QStringLiteral("Nothing to copy.");
        return false;
    }
    if (!onScreen()) return false;
    OleSession ole;
    if (!ole.usable()) {
        if (error) *error = errorText("Windows did not start the clipboard service", ole.result);
        return false;
    }
    auto *object = new FileDataObject(paths, move);
    const HRESULT set = OleSetClipboard(object);
    object->Release();
    if (FAILED(set)) {
        if (error) *error = errorText("Windows did not take the file selection", set);
        return false;
    }
    // Keep the data on the Windows clipboard after this program stops owning it.
    const HRESULT flushed = OleFlushClipboard();
    if (FAILED(flushed) && error) *error = errorText("Windows did not keep the file selection", flushed);
    return true;
}

bool isCutSelection() {
    if (!onScreen()) return false;
    OleSession ole;
    if (!ole.usable()) return false;
    IDataObject *data = nullptr;
    if (FAILED(OleGetClipboard(&data)) || !data) return false;
    FORMATETC format = dropEffectFormat();
    STGMEDIUM medium{};
    bool move = false;
    if (SUCCEEDED(data->GetData(&format, &medium))) {
        if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal) {
            const auto *effect = static_cast<const DWORD *>(GlobalLock(medium.hGlobal));
            if (effect) {
                move = (*effect & DROPEFFECT_MOVE) != 0;
                GlobalUnlock(medium.hGlobal);
            }
        }
        ReleaseStgMedium(&medium);
    }
    data->Release();
    return move;
}

bool dragFiles(quintptr window, const QStringList &paths, Qt::DropActions actions) {
    // Each one is looked up before the drag begins.
    constexpr qsizetype Most = 1000;
    if (!onScreen() || paths.isEmpty() || paths.size() > Most) return false;
    OleSession ole;
    if (!ole.usable()) return false;
    std::vector<PIDLIST_ABSOLUTE> ids;
    bool ok = true;
    for (const QString &path : paths) {
        PIDLIST_ABSOLUTE id = nullptr;
        ok = SUCCEEDED(SHParseDisplayName(QDir::toNativeSeparators(path).toStdWString().c_str(), nullptr, &id, 0, nullptr)) && id;
        if (!ok) break;
        ids.push_back(id);
    }
    IShellItemArray *items = nullptr;
    IDataObject *data = nullptr;
    ok = ok && SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()), const_cast<PCIDLIST_ABSOLUTE_ARRAY>(ids.data()), &items));
    ok = ok && SUCCEEDED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)));
    // What takes files asks for them in this form, this window too.
    FORMATETC files = hdropFormat();
    ok = ok && data->QueryGetData(&files) == S_OK;
    if (ok) {
        DWORD effects = 0, done = 0;
        if (actions & Qt::CopyAction) effects |= DROPEFFECT_COPY | DROPEFFECT_LINK;
        if (actions & Qt::MoveAction) effects |= DROPEFFECT_MOVE;
        // Without a source of our own the shell brings its own, with its picture.
        const HRESULT result = SHDoDragDrop(reinterpret_cast<HWND>(window), data, nullptr, effects, &done);
        ok = result == DRAGDROP_S_DROP || result == DRAGDROP_S_CANCEL;
    }
    if (data) data->Release();
    if (items) items->Release();
    for (PIDLIST_ABSOLUTE id : ids) CoTaskMemFree(id);
    return ok;
}

// Qt gives the program behind a drag only to who reads a format of it: this one is its address.
class DataObjectFormat final : public QWindowsMimeConverter {
public:
    static constexpr const char *Name = "application/x-everywhere-data-object";
    bool canConvertFromMime(const FORMATETC &, const QMimeData *) const override { return false; }
    bool convertFromMime(const FORMATETC &, const QMimeData *, STGMEDIUM *) const override { return false; }
    QList<FORMATETC> formatsForMime(const QString &, const QMimeData *) const override { return {}; }
    bool canConvertToMime(const QString &type, IDataObject *) const override { return type == QLatin1String(Name); }
    QVariant convertToMime(const QString &type, IDataObject *data, QMetaType) const override {
        if (type != QLatin1String(Name) || !data) return {};
        return QByteArray(reinterpret_cast<const char *>(&data), sizeof data);
    }
    QString mimeForFormat(const FORMATETC &) const override { return {}; }
};

// The folder files are dragged over now.
struct {
    QString path;
    IDataObject *data = nullptr;
    IDropTarget *target = nullptr;
    Qt::DropAction meant = Qt::IgnoreAction;
} g_over;
// While a folder takes files it can ask something, and the drag goes on meanwhile when they are dragged from here: it must not
// drop them once more.
static bool g_dropping = false;

static IDropTarget *dropTargetOf(HWND window, const QString &folder) {
    if (!SlowReads::silent({folder}).isEmpty()) return nullptr;
    IShellItem *item = nullptr;
    IShellFolder *shell = nullptr;
    IDropTarget *target = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(QDir::toNativeSeparators(folder).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        if (SUCCEEDED(item->BindToHandler(nullptr, BHID_SFObject, IID_PPV_ARGS(&shell)))) {
            if (FAILED(shell->CreateViewObject(window, IID_PPV_ARGS(&target)))) target = nullptr;
            shell->Release();
        }
        item->Release();
    }
    return target;
}

// Which button drags. When it is let go Qt tells of a last movement without one, and a folder that was told so takes the drag
// for one with the right button and shows its menu.
static bool g_rightButton = false;

static DWORD keysOf(const QDropEvent &event) {
    if (event.buttons() != Qt::NoButton) g_rightButton = event.buttons() & Qt::RightButton;
    DWORD keys = g_rightButton ? MK_RBUTTON : MK_LBUTTON;
    if (event.modifiers() & Qt::ControlModifier) keys |= MK_CONTROL;
    if (event.modifiers() & Qt::ShiftModifier) keys |= MK_SHIFT;
    if (event.modifiers() & Qt::AltModifier) keys |= MK_ALT;
    return keys;
}

static DWORD effectsOf(const QDropEvent &event, int preferred) {
    DWORD effects = 0;
    if (event.possibleActions() & Qt::CopyAction) effects |= DROPEFFECT_COPY;
    if (event.possibleActions() & Qt::MoveAction) effects |= DROPEFFECT_MOVE;
    if (event.possibleActions() & Qt::LinkAction) effects |= DROPEFFECT_LINK;
    const DWORD one = preferred == 0 ? DROPEFFECT_MOVE : preferred == 1 ? DROPEFFECT_COPY : 0;
    const bool chosen = event.modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier) || g_rightButton;
    return !chosen && effects & one ? one : effects;
}

static Qt::DropAction actionOf(DWORD effect) {
    return effect & DROPEFFECT_MOVE ? Qt::MoveAction : effect & DROPEFFECT_COPY ? Qt::CopyAction : effect & DROPEFFECT_LINK ? Qt::LinkAction : Qt::IgnoreAction;
}

static POINTL pointer() {
    POINT at{};
    GetCursorPos(&at);
    return {at.x, at.y};
}

void folderLeave() {
    const auto over = std::exchange(g_over, {});
    if (over.target) {
        over.target->DragLeave();
        over.target->Release();
    }
    if (over.data) over.data->Release();
}

std::optional<Qt::DropAction> folderOver(quintptr window, const QDropEvent &event, const QString &folder, int preferred) {
    if (!onScreen()) return {};
    if (g_dropping) return Qt::IgnoreAction;
    [[maybe_unused]] static const auto *format = new DataObjectFormat;
    const QByteArray address = event.mimeData()->data(QLatin1String(DataObjectFormat::Name));
    IDataObject *data = nullptr;
    if (address.size() != sizeof data) return {};
    memcpy(&data, address.constData(), sizeof data);
    const DWORD keys = keysOf(event);
    DWORD effect = effectsOf(event, preferred);
    HRESULT result = S_OK;
    if (g_over.path != folder || g_over.data != data) {
        folderLeave();
        data->AddRef();
        g_over = {folder, data, dropTargetOf(reinterpret_cast<HWND>(window), folder)};
        if (g_over.target) result = g_over.target->DragEnter(data, keys, pointer(), &effect);
    } else if (g_over.target) {
        result = g_over.target->DragOver(keys, pointer(), &effect);
    }
    if (!g_over.target) return {};
    const Qt::DropAction does = SUCCEEDED(result) ? actionOf(effect) : Qt::IgnoreAction;
    g_over.meant = g_rightButton ? Qt::IgnoreAction : does;
    return does;
}

std::optional<Dropped> folderDrop(quintptr window, const QDropEvent &event, const QString &folder, int preferred) {
    if (g_dropping) return Dropped{Qt::IgnoreAction, Qt::IgnoreAction};
    // As the last movement left it, or the folder was not asked yet.
    if ((!g_over.target || g_over.path != folder) && !folderOver(window, event, folder, preferred)) return {};
    // Out of the way first: a menu or a question of the folder lets other events in.
    const auto over = std::exchange(g_over, {});
    DWORD effect = effectsOf(event, preferred);
    const QScopedValueRollback dropping(g_dropping, true);
    const HRESULT result = over.target->Drop(over.data, keysOf(event) & ~DWORD(MK_LBUTTON | MK_RBUTTON), pointer(), &effect);
    over.target->Release();
    over.data->Release();
    return Dropped{SUCCEEDED(result) ? actionOf(effect) : Qt::IgnoreAction, SUCCEEDED(result) ? over.meant : Qt::IgnoreAction};
}

}  // namespace WindowsClipboard

#endif
