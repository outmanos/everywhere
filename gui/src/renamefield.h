#pragma once

#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <functional>

// The name of a file as it is changed in the list, over its cell. Enter, a click elsewhere or another window keep what was typed,
// Escape does not. Tab keeps it and goes on with the next file.
class RenameField : public QLineEdit {
public:
    enum class End { Enter, Next, Previous, Left, Escape };  // Next and Previous: and then the file below or above
    explicit RenameField(QWidget *parent) : QLineEdit(parent) {
        setFrame(false);
        setTextMargins(3, 0, 3, 0);
        setAutoFillBackground(true);
        qApp->installEventFilter(this);
    }
    std::function<void(End)> ended;
    // The new name stays to be seen until the list has it.
    void keepShown() {
        ended = nullptr;
        setReadOnly(true);
        setFocusPolicy(Qt::NoFocus);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        deselect();
    }

protected:
    bool event(QEvent *event) override {
        // No key is for the window's commands meanwhile: Delete is for the text, not for the file.
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        return QLineEdit::event(event);
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::MouseButtonPress && watched->isWidgetType() && watched != this && !qobject_cast<QMenu *>(watched)) end(End::Left);
        return false;
    }
    void keyPressEvent(QKeyEvent *event) override {
        switch (event->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter: end(End::Enter); break;
        case Qt::Key_Tab: end(event->modifiers() & Qt::ShiftModifier ? End::Previous : End::Next); break;
        case Qt::Key_Backtab: end(End::Previous); break;
        case Qt::Key_F2: {
            // The name without its extension, the extension, all of it.
            const int all = static_cast<int>(text().size()), dot = static_cast<int>(text().lastIndexOf(QLatin1Char('.')));
            if (dot <= 0) selectAll();
            else if (selectionStart() == 0 && selectedText().size() == dot) setSelection(dot + 1, all - dot - 1);
            else if (selectionStart() == 0 && selectedText().size() == all) setSelection(0, dot);
            else selectAll();
            break;
        }
        case Qt::Key_Escape: end(End::Escape); break;
        default: QLineEdit::keyPressEvent(event);
        }
        event->accept();  // the list below does not get it
    }
    bool focusNextPrevChild(bool) override { return false; }
    void focusOutEvent(QFocusEvent *event) override {
        QLineEdit::focusOutEvent(event);
        if (event->reason() != Qt::PopupFocusReason) end(End::Left);
    }
    void paintEvent(QPaintEvent *event) override {
        QLineEdit::paintEvent(event);
        QPainter painter(this);
        painter.setPen(palette().color(QPalette::Active, QPalette::Highlight));
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }

private:
    void end(End how) {
        if (const auto done = std::exchange(ended, nullptr)) done(how);
    }
};
