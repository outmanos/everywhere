// What a launch of the GUI asks for, in Everything's option names (-s, -sort, -filter, -case ...), and
// the single running instance that such a request is handed to.
#pragma once

#include <QByteArray>
#include <QCommandLineOption>
#include <QList>
#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QStringList>

class QCommandLineParser;

// A request to put a search in a window. Each setting is only applied when it was given.
struct CommandLine {
    bool hasSearch = false;
    QString search;
    bool hasFilter = false;
    QString filter;  // a filter's name
    bool hasSort = false;
    QString sort;  // a property, optionally with -ascending or -descending
    // For each search option: 0 leave alone, 1 turn on, 2 turn off.
    int matchCase = 0, wholeWord = 0, matchPath = 0, regex = 0;
    bool newTab = false;
    // -1 leave alone, 0 details (-details), 1 thumbnails (-thumbnails). thumbnailSize is -thumbnail-size, in pixels (0 not given).
    int view = -1;
    int thumbnailSize = 0;
    // The window and view switches, in the order given: "maximize", "no-menu", "x=100", "select=name.txt" ...
    // MainWindow::applyActions knows them.
    QStringList actions;
    // What the desktop gave the launch (Wayland's XDG_ACTIVATION_TOKEN) so that the window it is for may take the focus.
    // Not something asked for: a launch with nothing else is an empty one.
    QString activation;
    bool isEmpty() const {
        return !hasSearch && !hasFilter && !hasSort && !matchCase && !wholeWord && !matchPath && !regex && !newTab && view < 0 &&
               thumbnailSize == 0 && actions.isEmpty();
    }

    // The options a launch may give, in Everything's names, for a parser that reads single-dash words as long options;
    // and the request a parser that read them holds.
    static QList<QCommandLineOption> options();
    static CommandLine fromParser(const QCommandLineParser &parser);
    // The search for what is in any of these folders ("" for none).
    static QString searchIn(QStringList folders);

    QByteArray toBytes() const;
    static bool fromBytes(const QByteArray &bytes, CommandLine *out);
    // The column a sort property names, and the order it asks for (-1: the property's usual order).
    // False when the property is not one we have.
    static bool sortFor(const QString &spec, int *column, int *order);
    // Whether a column sorts from highest or newest first when no order is given.
    static bool sortDescendingByDefault(int column);
    // The result column an Everything property name means; -1 when it names none.
    static int columnForProperty(const QString &name);
};

// The first instance listens; later launches pass their request to it and quit.
class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(QObject *parent = nullptr) : QObject(parent) {}
    // Starts listening under this name. False if another instance already does.
    bool listen(const QString &name);
    // Stops answering launches (a restart starts the next copy after this).
    void stop() { m_server.close(); }
    // Hands a request to the instance listening under this name. False if there is none.
    static bool forward(const QString &name, const CommandLine &request);
    // Where the instance with this name listens; empty when there is no place only this account can enter.
    static QString address(const QString &name);
    // The name for this user.
    static QString defaultName();

signals:
    void received(const CommandLine &request);

private:
    QLocalServer m_server;
};
