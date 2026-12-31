// Keys that bring Everywhere up from anywhere on Windows (Options > Keyboard: Show, New and Toggle window hotkeys),
// registered with Windows as Everything registers its own. Windows sends the press to this thread wherever the
// focus is; the filter hands it on.
#pragma once

#include <QAbstractNativeEventFilter>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class WindowsHotkeys : public QAbstractNativeEventFilter {
public:
    enum Which { Show = 1, NewWindow = 2, Toggle = 3 };
    explicit WindowsHotkeys(std::function<void(Which)> pressed);
    ~WindowsHotkeys() override;
    WindowsHotkeys(const WindowsHotkeys &) = delete;
    WindowsHotkeys &operator=(const WindowsHotkeys &) = delete;

    // Registers the three keys (portable text such as "Ctrl+Alt+E", empty for none) in place of the ones before.
    // Returns the keys Windows refused: another program has them, or Windows has no such key.
    QStringList set(const QString &show, const QString &newWindow, const QString &toggle);
    // What a key is to Windows: its modifier flags and virtual key. False when it is not one key Windows knows.
    static bool toNative(const QString &portable, unsigned *modifiers, unsigned *virtualKey);
    // Presses and lets go of the key as the keyboard does, for the whole desktop (the window test uses it).
    static bool type(const QString &portable);

    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override;

private:
    void unregisterAll();
    std::function<void(Which)> m_pressed;
    int m_base;
    QList<int> m_registered;
};
