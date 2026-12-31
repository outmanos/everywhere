#pragma once

#include "i18n.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QLocale>
#include <QProgressDialog>
#include <climits>
#include <memory>

// A loop over many files: after half a second it shows how far it is, and it can be cancelled. Without a window it only counts.
class LongAction {
public:
    LongAction(QWidget *parent, const QString &text, qsizetype total) {
        ++s_running;
        if (!parent) return;
        m_dialog = std::make_unique<QProgressDialog>(text, I18n::text("Cancel"), 0, static_cast<int>(qMin<qsizetype>(total, INT_MAX)), parent);
        m_dialog->setWindowModality(Qt::WindowModal);
        m_dialog->setMinimumDuration(500);
        m_dialog->setAutoReset(false);
        m_dialog->setAutoClose(false);
        m_look.start();
        m_since.start();
        m_text = text;
    }
    ~LongAction() { --s_running; }
    LongAction(const LongAction &) = delete;
    LongAction &operator=(const LongAction &) = delete;
    // The program is about to end: every action counts as cancelled from now on.
    static void endAll(bool end = true) { s_ending = end; }
    static bool running() { return s_running > 0; }
    // Called before each file, or with how many are done. False when it was cancelled.
    bool next() { return at(m_done + 1); }
    bool at(qsizetype done) {
        m_done = done;
        if (!m_dialog || m_look.elapsed() < 50) return !cancelled();
        m_look.restart();
        // (This lets the dialog be painted and clicked once it is there; before that no events run.)
        m_dialog->setValue(static_cast<int>(qMin<qsizetype>(done, INT_MAX)));
        return !cancelled();
    }
    // Called again and again within one file: what is copied and how far it is. False when it was cancelled.
    bool within(const QString &name, qint64 done, qint64 size) {
        if (!m_dialog || m_look.elapsed() < 50) return !cancelled();
        m_look.restart();
        if (!m_dialog->isVisible()) {
            if (m_since.elapsed() < 500) return true;
            m_dialog->show();
        }
        const QLocale locale;
        m_dialog->setLabelText(m_text + QLatin1Char('\n') + name + QLatin1Char('\n') +
                               QStringLiteral("%1 / %2").arg(locale.formattedDataSize(done), locale.formattedDataSize(qMax(done, size))));
        QCoreApplication::processEvents();
        return !cancelled();
    }
    // Called again and again while one thing is waited for that says nothing.
    bool waiting() {
        if (!m_dialog || m_look.elapsed() < 50) return !cancelled();
        m_look.restart();
        if (!m_dialog->isVisible() && m_since.elapsed() >= 500) m_dialog->show();
        if (m_dialog->isVisible()) QCoreApplication::processEvents();
        return !cancelled();
    }
    bool cancelled() const { return s_ending || (m_dialog && m_dialog->wasCanceled()); }

private:
    static inline int s_running = 0;
    static inline bool s_ending = false;
    std::unique_ptr<QProgressDialog> m_dialog;
    QElapsedTimer m_look, m_since;
    QString m_text;
    qsizetype m_done = 0;
};
