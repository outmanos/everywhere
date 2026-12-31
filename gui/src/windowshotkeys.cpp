#include "windowshotkeys.h"

#include <QCoreApplication>
#include <QKeySequence>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {
// Each set of keys has numbers of its own, so two windows of one program (the window test makes some) do not take
// each other's.
int nextBase = 0x100;
}

WindowsHotkeys::WindowsHotkeys(std::function<void(Which)> pressed) : m_pressed(std::move(pressed)), m_base(nextBase) {
    nextBase += 0x10;
    QCoreApplication::instance()->installNativeEventFilter(this);
}

bool WindowsHotkeys::type(const QString &portable) {
    unsigned modifiers = 0, virtualKey = 0;
    if (!toNative(portable, &modifiers, &virtualKey)) return false;
    QList<WORD> down;
    if (modifiers & MOD_CONTROL) down << VK_CONTROL;
    if (modifiers & MOD_ALT) down << VK_MENU;
    if (modifiers & MOD_SHIFT) down << VK_SHIFT;
    if (modifiers & MOD_WIN) down << VK_LWIN;
    down << WORD(virtualKey);
    QList<INPUT> inputs;
    for (WORD key : std::as_const(down)) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = key;
        inputs << input;
    }
    for (qsizetype i = down.size() - 1; i >= 0; --i) {
        INPUT input = {};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = down[i];
        input.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs << input;
    }
    return SendInput(UINT(inputs.size()), inputs.data(), sizeof(INPUT)) == UINT(inputs.size());
}

WindowsHotkeys::~WindowsHotkeys() {
    unregisterAll();
    if (QCoreApplication::instance()) QCoreApplication::instance()->removeNativeEventFilter(this);
}

void WindowsHotkeys::unregisterAll() {
    for (int id : std::as_const(m_registered)) UnregisterHotKey(nullptr, id);
    m_registered.clear();
}

bool WindowsHotkeys::toNative(const QString &portable, unsigned *modifiers, unsigned *virtualKey) {
    const QKeySequence sequence = QKeySequence::fromString(portable, QKeySequence::PortableText);
    if (sequence.count() != 1) return false;
    const QKeyCombination combination = sequence[0];
    const Qt::KeyboardModifiers mods = combination.keyboardModifiers();
    *modifiers = MOD_NOREPEAT;
    if (mods & Qt::ControlModifier) *modifiers |= MOD_CONTROL;
    if (mods & Qt::AltModifier) *modifiers |= MOD_ALT;
    if (mods & Qt::ShiftModifier) *modifiers |= MOD_SHIFT;
    if (mods & Qt::MetaModifier) *modifiers |= MOD_WIN;
    const int key = combination.key();
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) {
        *virtualKey = unsigned(key);
        return true;
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
        *virtualKey = VK_F1 + unsigned(key - Qt::Key_F1);
        return true;
    }
    static const struct { int qt; unsigned vk; } keys[] = {
        {Qt::Key_Space, VK_SPACE}, {Qt::Key_Tab, VK_TAB}, {Qt::Key_Return, VK_RETURN}, {Qt::Key_Enter, VK_RETURN},
        {Qt::Key_Escape, VK_ESCAPE}, {Qt::Key_Backspace, VK_BACK}, {Qt::Key_Insert, VK_INSERT}, {Qt::Key_Delete, VK_DELETE},
        {Qt::Key_Home, VK_HOME}, {Qt::Key_End, VK_END}, {Qt::Key_PageUp, VK_PRIOR}, {Qt::Key_PageDown, VK_NEXT},
        {Qt::Key_Left, VK_LEFT}, {Qt::Key_Up, VK_UP}, {Qt::Key_Right, VK_RIGHT}, {Qt::Key_Down, VK_DOWN},
        {Qt::Key_Pause, VK_PAUSE}, {Qt::Key_Print, VK_SNAPSHOT}, {Qt::Key_Plus, VK_OEM_PLUS}, {Qt::Key_Equal, VK_OEM_PLUS},
        {Qt::Key_Minus, VK_OEM_MINUS}, {Qt::Key_Comma, VK_OEM_COMMA}, {Qt::Key_Period, VK_OEM_PERIOD},
        {Qt::Key_Slash, VK_OEM_2}, {Qt::Key_QuoteLeft, VK_OEM_3}, {Qt::Key_BracketLeft, VK_OEM_4},
        {Qt::Key_Backslash, VK_OEM_5}, {Qt::Key_BracketRight, VK_OEM_6}, {Qt::Key_Apostrophe, VK_OEM_7},
        {Qt::Key_Semicolon, VK_OEM_1},
    };
    for (const auto &k : keys)
        if (k.qt == key) {
            *virtualKey = k.vk;
            return true;
        }
    return false;
}

QStringList WindowsHotkeys::set(const QString &show, const QString &newWindow, const QString &toggle) {
    unregisterAll();
    QStringList refused;
    const struct { Which which; const QString &key; } wanted[] = {{Show, show}, {NewWindow, newWindow}, {Toggle, toggle}};
    for (const auto &w : wanted) {
        if (w.key.trimmed().isEmpty()) continue;
        unsigned modifiers = 0, virtualKey = 0;
        if (!toNative(w.key, &modifiers, &virtualKey) || !RegisterHotKey(nullptr, m_base + w.which, modifiers, virtualKey)) {
            refused << w.key;
            continue;
        }
        m_registered << m_base + w.which;
    }
    return refused;
}

bool WindowsHotkeys::nativeEventFilter(const QByteArray &type, void *message, qintptr *) {
    if (type != "windows_generic_MSG") return false;
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message != WM_HOTKEY || msg->hwnd != nullptr || !m_registered.contains(int(msg->wParam))) return false;
    m_pressed(Which(int(msg->wParam) - m_base));
    return true;
}
