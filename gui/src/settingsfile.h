// The program's settings file.
#pragma once

#include <QCryptographicHash>
#include <QSettings>
#include <QString>
#include <QStringList>

// QSettings as the program set it up, or the file Everything's -config named for this run (an INI file; the usual one
// is an INI file too, on Linux as on Windows).
class AppSettings : public QSettings {
public:
    AppSettings() : QSettings(file().isEmpty() ? QSettings().fileName() : file(), QSettings::IniFormat) {}
    // The list's length, but not more than the file has entries: a damaged length would have the program make them all up.
    int beginReadArray(const QString &name) {
        const int said = QSettings::beginReadArray(name);
        int last = 0;
        if (said > 0)
            for (const QString &entry : childGroups()) last = qMax(last, entry.toInt());
        return qBound(0, said, last);
    }
    // What Qt says of the columns or the panes, with a checksum behind it: Qt reads such a state without a look at what
    // is in it, and one byte changed in the file could end the program at every start.
    void setState(const QString &key, const QByteArray &state) { setValue(key, state + mark() + sum(state)); }
    // Empty when it is damaged. One from before the checksum is given as it is.
    QByteArray state(const QString &key) const {
        const QByteArray kept = value(key).toByteArray();
        const qsizetype at = kept.lastIndexOf(mark());
        if (at < 0) return kept;
        const QByteArray state = kept.left(at);
        return kept.mid(at + mark().size()) == sum(state) ? state : QByteArray();
    }
    // -config: empty for the usual file.
    static QString &file() {
        static QString given;
        return given;
    }

private:
    static QByteArray mark() { return QByteArrayLiteral("|sum:"); }
    static QByteArray sum(const QByteArray &state) { return QCryptographicHash::hash(state, QCryptographicHash::Sha256).toHex().left(16); }
};
