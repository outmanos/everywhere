// A record of when the window stops answering, and where it was then: for a computer where it does and ours do not.
// Windows only, and only when asked for: -record-stalls, or EVERYWHERE_STALLS with the name of a file.
#pragma once

#include <QApplication>

// Notes which event is being handled. Without a record it does what QApplication does.
class StallApplication : public QApplication {
public:
    using QApplication::QApplication;
    // Keeps the record in `file` from now on, for as long as the program runs. Once, from the main thread.
    void record(const QString &file);

protected:
    bool notify(QObject *receiver, QEvent *event) override;
};
