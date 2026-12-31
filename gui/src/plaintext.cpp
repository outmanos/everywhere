#include "plaintext.h"

#include <QApplication>
#include <QEvent>
#include <QLabel>
#include <QMessageBox>

namespace {

// The marks that turn the direction of what follows show `gpj.exe` as `exe.jpg`.
QString straight(QString text) {
    for (QChar &c : text)
        if ((c >= QChar(0x202a) && c <= QChar(0x202e)) || (c >= QChar(0x2066) && c <= QChar(0x2069))) c = QChar(QChar::ReplacementCharacter);
    return text;
}

class Labels : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        // Before it is painted for the first time.
        if (event->type() != QEvent::Polish) return false;
        if (auto *box = qobject_cast<QMessageBox *>(watched)) {
            if (box->textFormat() == Qt::AutoText) box->setTextFormat(Qt::PlainText);
            if (const QString text = straight(box->text()); text != box->text()) box->setText(text);
            if (const QString text = straight(box->informativeText()); text != box->informativeText()) box->setInformativeText(text);
        } else if (auto *label = qobject_cast<QLabel *>(watched);
                   label && label->textFormat() == Qt::AutoText && label->windowType() != Qt::ToolTip) {
            label->setTextFormat(Qt::PlainText);
        }
        return false;
    }
};

}  // namespace

void PlainText::install() { qApp->installEventFilter(new Labels(qApp)); }
