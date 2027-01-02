// The result list as a table model. It never holds the results: it knows how many there
// are and asks the service, on a worker thread, for the pages of rows that come on screen.
// A row that has not arrived yet is blank for a moment and then filled in.
#pragma once

#include <functional>
#include <limits>
#include <QAbstractTableModel>
#include <QBrush>
#include <QElapsedTimer>
#include <QColor>
#include <QHash>
#include <QIcon>
#include <QList>
#include <QSet>
#include <QThread>

#include <atomic>

#include "resultcolors.h"
#include "protocol.h"

class QDropEvent;

class FileIcons;

class ServiceWorker;

class Thumbnails;

class ResultModel : public QAbstractTableModel {
    Q_OBJECT
public:
    static constexpr int PageSize = 256;
    // The shell's icon for a path (its type's, a drive's, or a file's own); none with -safe-mode.
    static QIcon shellIcon(const QString &path);

    enum Column {
        Name, Path, Size, Modified, Extension, Created, Accessed, Changed, Attributes,
        // Read from the contents of media files.
        Title, Artist, Album, Genre, Track, Year, Length, BitRate, Width, Height,
        // After the media columns, so the numbers of the ones saved before it do not change.
        RecentlyChanged,
        // Hashes of the file's contents, which the service reads when they are shown.
        Md5, Sha1, Sha256, Crc32,
        // What the file system allocated for the file; fetched like a hash, as the fifth kind.
        SizeOnDisk,
        // The file's number on its file system, and how many names it has; fetched the same way.
        FileId, HardLinkCount,
        // How often and when last the user opened the entry from this program; kept by the service.
        RunCount, DateRun,
        // More read from file contents: photos, video and documents. Like the media columns they need the properties.
        IsoSpeed, FStop, FocalLength, ExposureTime, LensModel, Latitude, Longitude, Altitude, VideoFormat, FrameRate, FrameCount, VideoTrackCount, AudioTrackCount, Authors, LastAuthor, Company, PageCount, SlideCount, WordCount, LineCount,
        Orientation, Subject, Keywords, Category, VideoBitrate,
        // The kind of file, from its extension ("PNG image"). Sorts by extension, which groups the same kinds.
        Type,
        // The file list the results were read from (the same for every result of a window).
        FileListFilename,
        AlbumArtist, Comment, CameraMaker, CameraModel, AudioFormat, SampleRate, Channels, BitsPerSample, BitDepth, DateTaken, ParentFileId,
        // More read from tags; appended so the column numbers saved in settings keep their meaning.
        Composer, Conductor, Copyright, Description, EncodedBy, Publisher,
        // The reader's other properties, appended likewise.
        TotalBitrate, AspectRatio, HorizontalResolution, VerticalResolution, FocalLength35mm, Brightness, ExposureBias, MaxAperture, SubjectDistance, BeatsPerMinute, TotalEditingTime, Contrast, Saturation, ExposureProgram, FlashMode, LightSource, MeteringMode, WhiteBalance, ExifVersion, Software, InitialKey, Mood, Period, ParentalRating, PartOfSet, Director, Writer, Producer, ContentStatus, DocumentContentType, ProductName, ProductVersion, FileVersion, Trademarks, SignatureName,
        // An email's From and To, appended likewise.
        From, To,
        SubtitleTrackCount,
        // Windows Property System properties, one per slot; WindowsProperties keeps which slot holds which. New columns
        // go after WindowsPropertyLast.
        WindowsProperty0, WindowsPropertyLast = WindowsProperty0 + 31,
        // The rating a metadata file gives. Without a title on Windows, where Rating is a Windows property.
        Rating,
        ColumnCount
    };
    static bool isWindowsPropertyColumn(int column) { return column >= WindowsProperty0 && column <= WindowsPropertyLast; }
    // A Windows property's value as the service sends it (ev::Client::propertyValues), as shown.
    static QVariant propertyValue(const QByteArray &bytes);
    static bool isMediaColumn(int column) { return (column >= Title && column <= Height) || (column >= IsoSpeed && column <= VideoBitrate) || (column >= AlbumArtist && column <= DateTaken) || (column >= Composer && column <= SubtitleTrackCount) || column == Rating; }
    static int hashKind(int column) {
        if (column == ParentFileId) return ev::ParentFileIdValue;
        if (isWindowsPropertyColumn(column)) return ev::ParentFileIdValue + 1 + (column - WindowsProperty0);
        return column >= Md5 && column <= DateRun ? column - Md5 : -1;
    }
    // The sort the service does for a column.
    static quint8 sortKeyOf(int column);
    // "Folder", or the description of the MIME type the name's extension has ("PNG image"; "File" when it has none).
    static QString typeName(const QString &name, bool isDir);
    static QString columnTitle(int column);
    static QVariant rowValue(const ev::Row &row, int column);

    explicit ResultModel(const QString &socketPath, QObject *parent = nullptr);
    ~ResultModel() override;

    // Starts a search. The results replace the current ones when it finishes, and
    // searchFinished says how it went. A search that is not the newest by then is dropped.
    // `inPlace`: the search is a refresh of the one on screen (the index changed); when it finds as many results the
    // rows stay on screen and are replaced as the new ones arrive, instead of the list being emptied and drawn again.
    void search(const QString &query, quint8 flags, quint8 sort, bool inPlace = false);
    // This list's own matching rules, or -1 to follow the window's (ev::Client::setMatchOptions).
    void setMatchOverride(int options);
    void setSortOverride(quint64 packed);
    void setSortProperty(const QString &name);
    // Tells the service which rows are selected, so a later search made with ev::KeepSelection can
    // say where those entries went.
    void setSelection(const ev::Ranges &ranges);
    // The run columns are fetched again: the run history changed.
    void refreshRuns();
    // Asks the service for the size of the files in these ranges; the answer comes as totalSizeReady with the same token.
    // Rows of the list as it is now, whether they are loaded or not, in order; no events run while it waits. `next` is
    // called now and then and ends it by returning false. False when they could not all be had.
    bool rowsNow(const ev::Ranges &ranges, QList<ev::Row> *rows, const std::function<bool(qsizetype)> &next) const;
    // Another number once the rows can have other places than before.
    quint64 list() const { return m_generation; }
    void fetchTotalSize(quint64 token, const ev::Ranges &ranges) { emit requestTotalSize(m_generation, token, ranges); }
    // Tells the service these rows were opened, for the run count and date run.
    void recordRuns(const ev::Ranges &ranges);
    // Asks how the service's index is doing; answers with statusPolled.
    void pollStatus();
    // Searches the file at `path` as a list instead of the machine; an empty path goes back. fileListChanged says how it went.
    void useFileList(const QString &path);
    void connectEtp(const EtpConnection &settings) { m_remoteWanted = settings; emit requestRemote(settings); }
    void disconnectEtp() { emit requestLocal(); }
    bool isRemote() const { return !m_remoteSettings.host.isEmpty(); }
    const EtpConnection &remoteSettings() const { return m_remoteSettings; }
    void setFileListName(const QString &path) { m_fileListName = path; }
    bool isFileList() const { return !m_fileListName.isEmpty(); }
    // Whether rows may be read for their own icons (or thumbnails): always, except an opened file list's when off.
    bool readsRowFiles(bool thumbnails) const { return m_fileListName.isEmpty() || (thumbnails ? m_fileListThumbnails : m_fileListIcons); }
    // For an opened file list's rows: whether icons are read from the files themselves, and thumbnails made.
    void setFileListLook(bool icons, bool thumbnails) { m_fileListIcons = icons; m_fileListThumbnails = thumbnails; }

    // Like `search`, but waits for the answer. For tests and tools that have no event loop to speak of.
    bool searchAndWait(const QString &query, quint8 flags, quint8 sort, QString *error);
    // Waits until the row has arrived (or the wait fails). Returns it, or null.
    const ev::Row *waitForRow(int index, bool *ending = nullptr);
    // For the tests: the worker does nothing for so long, as when the service does not answer.
    void holdWorker(int ms);
    // For the tests: pages are asked for in the background only, as when the service is slow.
    void behaveAsIfSlow(bool on = true) { m_syncOffUntil = on ? std::numeric_limits<qint64>::max() : 0; }

    // The row at `index` if it has arrived. Otherwise null, and it is asked for.
    const ev::Row *row(int index) const;
    // Files can be dragged out of the list and dropped on its rows (a folder, or the folder a file is in): the window
    // does the copying or moving (filesDropped), so the same code serves the list and the lists of the other panes.
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    static constexpr const char *SearchParentMime = "application/x-everywhere-search-parent";
    QString dropFolder(const QModelIndex &at) const;
    void setDragColumn(int column) { m_dragColumn = column == Path ? Path : Name; }
    // Options > Results: a drag that starts in the Path column carries the folder paths as text instead of the files.
    static void setDragPathAsText(bool on);
    // What a drop does when no key is held: 0 moves, 1 copies, 2 moves on the same drive.
    static void setDropDefault(int action);
    // What the mouse says a drop on that row would do, as the window then does it (`MainWindow::dropMoves`).
    void sayDropAction(QDropEvent *event, const QModelIndex &at, const QWidget *view) const;
    // What takes files, as in Everything (measured 2027-01-02). A folder does, in every cell of its row. With Ctrl, Shift or the
    // right button a Path cell does for the folder it names, a file's too.
    enum class DropIn { Thumbnails, List, ListByKey };
    void dropIn(DropIn where) { m_dropIn = where; }
    bool dropsInto(const QModelIndex &at) const;  // into the folder of that row, not the one its path names
    // Windows' own folder takes them, as in Explorer. False when it has to be done here.
    bool dropNatively(QDropEvent *event, const QModelIndex &at, const QWidget *view);
    static void leaveDrop();
    // After a drop: the files are moved here, so the program they came from must not remove them as if it had copied them.
    static void answerDrop(QDropEvent *event);
    // How sizes and dates are aligned: 0 with the language's direction, 1 left, 2 right, 3 against the direction.
    static void setAlignment(int size, int date);
    bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) const override;
    bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column, const QModelIndex &parent) override;
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction | Qt::MoveAction; }
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction | Qt::MoveAction; }
    // The row if its page is already here; unlike `row` it asks for nothing.
    const ev::Row *loadedRow(int index) const;

    quint64 version() const { return m_version; }
    quint8 sortOf() const { return m_sort; }
    qint64 lastSearchMs() const { return m_lastMs; }

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    // Thumbnail hover details use displayed columns in order, with exact byte sizes.
    QString detailedToolTip(int row, const QList<int> &columns) const;
    static QList<int> tooltipColumns(const QList<int> &visible, const QStringList &extra);
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    static QString formatSize(quint64 bytes);
    // The most fitting unit whatever the size format is ("378 bytes", "2.4 TB"), as the status bar shows a total; and the exact count.
    // Windows: whether paths are shown and copied with backslashes (the Options setting); the paths the program works with keep forward slashes.
    static void setBackslashPaths(bool on);
    // The one place that decides how a path is written for the person: with the slashes of the "Show paths with backslashes" option (Windows).
    // Everything that shows, copies or puts a path into the search box goes through these two.
    static QString displayPath(QString path);
    static QChar pathSeparator();
    // `path` as a folder: displayPath and a separator at the end.
    static QString displayFolder(QString path);
    static QString formatSizeAuto(quint64 bytes);
    static QString formatBytes(quint64 bytes);
    // How sizes and dates are written: Options::SizeFormat, an index into Options::dateFormats, and
    // whether big numbers have their digits grouped. The views must be repainted afterwards.
    static void setDisplay(int sizeFormat, int dateFormat, bool thousands);
    // The unit standard (0 JEDEC, 1 IEC, 2 metric) and a date format of the user's own (Everything's letters; empty: the list's).
    static void setStandards(int sizeStandard, const QString &dateFormat);
    static void setRounding(bool sizesUp, const QString &durationFormat);
    void setDupeLook(bool lines, bool colors);
    void setThumbnailsWithout(const QString &files, const QString &folders);
    static QString formatTime(qint64 fileTime);
    // Attribute bits as letters, like `RHD`.
    static QString formatAttributes(quint32 attrs);
    // 3:27 or 1:02:03; empty for 0.
    static QString formatLength(quint64 ms);
    // Shows pictures of image files, at most this many pixels wide, in place of the icon of the Name column; 0 is icons.
    // How the column the list is sorted by looks (the "Current sort column" colors); invalid colors leave it alone.
    void setSortStyle(int column, const QColor &fg, const QColor &bg);
    // Colors by column and by name, for the theme in use.
    void setTextColors(const QString &columnColors, const QString &colorFilters, bool dark);
    // Find Duplicates with lines: the column the list is grouped by (sorted by it), or -1. DupeStartRole is then true
    // for a row whose value there differs from the row above, where a line is drawn.
    static constexpr int DupeStartRole = Qt::UserRole + 70;
    void setDupeColumn(int column) { m_dupeColumn = column; }
    int dupeColumn() const { return m_dupeColumn; }
    void setThumbnailSize(int px);
    int thumbnailSize() const { return m_thumbSize; }
    Thumbnails *thumbnails() const { return m_thumbs; }
    // Ask the service for the media columns' data with the rows. Takes effect with the next search.
    void setWantProps(bool on) { m_wantProps = on; }
    bool wantProps() const { return m_wantProps; }

    // True while a search is out or rows that are wanted have not come yet.
    // The search that is out has run for this many milliseconds; 0 when none is.
    qint64 searchingFor() const { return m_searching ? m_searchTimer.elapsed() : 0; }
    bool isSearching() const { return m_searching; }
    // An update (`update`) is out: positions of the list as shown mean other entries to the service until it comes.
    bool isUpdating() const { return m_updating; }
    // The last search that finished was a refresh put in place (see `search`), with no reset.
    bool lastSearchWasInPlace() const { return m_lastInPlace; }
    // Display an already loaded local pane immediately; the next search verifies it in place.
    bool seedSnapshot(const ResultModel &source);
    // No rows, until the search that is running has its own.
    void clearList();
    // The thumbnail of the file in row `at`, for a drag of `count` files; null when it has none. One that is not there yet
    // is waited for, `wait` milliseconds at most.
    QPixmap dragPicture(int at, int count, int wait = 250);
    // `picture` with the number of files in its corner, when there are several.
    static QPixmap withCount(QPixmap picture, int count);
    // Asks the service to stop the searches it has under way for this user (the answer is an error "cancelled").
    void cancelSearch();
    // How many times a search was asked to stop (for tests).
    int cancelRequests() const { return m_cancelRequests; }
    // Follows a change of the index in place, as Everything does: the service says which rows of the list went, came or
    // changed, and only those move; the rest, the selection with them, stay. False when this list cannot (a remote
    // list, a search under way, none made yet). Ends with `updateFinished`; when that says it failed, search again.
    bool update();
    bool isLoading() const { return m_searching || !m_pending.isEmpty() || m_inflight >= 0; }

signals:
    // Files were dropped on a row: copy (or move) these into this folder.
    // `explicitChoice`: a key (Shift or Ctrl) was held, so move or copy is what the user asked for.
    void filesDropped(const QStringList &sources, const QString &folder, bool move, bool explicitChoice);
    // The system took them itself: where each one came from and is now, empty when that is not known.
    void filesTaken(const QList<QPair<QString, QString>> &pairs, bool move);
    void remoteChanged(bool ok, const QString &error, const QString &host);
    void requestRemote(const EtpConnection &settings);
    void requestLocal();
    void totalSizeReady(quint64 token, bool ok, quint64 bytes);
    // After searchFinished, when the search found nothing and a part of it is not what it looks like: 0, `name` is no
    // function; 1, its words are the wrong way round; 2, it does not read text files. `instead` may be empty for 0.
    void hintReady(int kind, const QString &name, const QString &instead);
    // How far the search is: files looked at of the total (0: not known), and the step (0 querying, 1 sorting).
    void searchProgress(quint64 done, quint64 total, int phase);
    // isLoading() changed.
    void loadingChanged(bool loading);
    void searchFinished(bool ok, const QString &error, qint64 milliseconds);
    void updateFinished(bool ok, qint64 milliseconds);
    // An update is about to take rows out and put others in, which may be the same files at another place; `places`
    // is where each of its rows is then. updateFinished follows.
    void rowsMoving(const ev::Update &update, const QVector<quint32> &places);
    void drivesRead(quint64 done, quint64 total);
    void statusPolled(bool ok, const QString &error, quint64 version);
    void fileListChanged(bool ok, const QString &error, const QString &path);
    // The service's answer to a status poll: how many entries it holds.
    void statusEntries(quint64 entries);
    // A search made with ev::KeepSelection finished: these are the positions the selected entries now have.
    // Sent before searchFinished.
    void selectionRestored(const ev::Ranges &ranges);
    void selectionTaken(bool ok);
    void listReplaced();  // the rest of the list cannot be had any more: it has to be searched again

    // Internal: calls into the worker thread.
    void requestSearch(quint64 generation, const QString &query, quint8 flags, quint8 sort, qint32 utcOffset);
    void requestUpdate(quint64 generation, quint64 next);
    void requestPage(quint64 generation, int page);
    void requestSelection(quint64 generation, const ev::Ranges &ranges);
    void requestRan(quint64 generation, const ev::Ranges &ranges);
    void requestFileList(const QString &path);
    void requestPoll();
    void requestHashes(quint64 generation, int page, int algo, const QString &property);
    void requestTotalSize(quint64 generation, quint64 token, const ev::Ranges &ranges);

private slots:
    void onSearched(quint64 generation, bool ok, const QString &error, quint64 total, quint64 version,
                    const ev::Ranges &selection, const QVector<ev::Row> &rows, qint64 milliseconds);
    void onUpdated(quint64 generation, bool ok, const QString &error, const ev::Update &update, qint64 milliseconds);
    void onPage(quint64 generation, int page, bool ok, const QVector<ev::Row> &rows);
    void onHashes(quint64 generation, int page, int algo, bool ok, const QVector<QByteArray> &list, bool further);
    void onTotalSize(quint64 generation, quint64 token, bool ok, quint64 bytes);

private:
    static constexpr int MaxPages = 64;

    QIcon iconFor(const ev::Row &row) const;

    QThread m_thread;
    ServiceWorker *m_worker = nullptr;
    std::atomic<quint64> m_requested{0};
    std::atomic<quint64> m_unwanted{0};  // what was asked up to this one is to end (cancelled, or another text was typed)
    quint64 m_generation = 0;  // of the results shown

    QString m_query;
    quint8 m_flags = 0;
    bool m_wantProps = false;
    quint8 m_sort = 0;
    int m_dragColumn = Name;
    DropIn m_dropIn = DropIn::ListByKey;
    quint64 m_total = 0;
    quint64 m_version = 0;
    qint64 m_lastMs = 0;
    QIcon m_folderIcon, m_fileIcon;
    Thumbnails *m_thumbs = nullptr;
    int m_sortStyleColumn = -1;
    int m_dupeColumn = -1;
    QVariant dupeKey(int row) const;
    QColor m_sortFg, m_sortBg;
    struct ColumnStyle {
        QColor color;
        int bold = -1;
    };
    QHash<int, ColumnStyle> m_columnStyles;
    ResultColors::Matcher m_colorFilters;
    ResultColors::Matcher m_noThumbnail;
    bool m_dupeLines = true, m_dupeColors = false;
    QString m_textColorsKey;
    int m_thumbSize = 0;
    mutable QHash<QString, QIcon> m_icons;
    std::shared_ptr<FileIcons> m_fileIcons;
    // Pages that have arrived, oldest first in `m_order`, and pages asked for but not here yet.
    mutable QHash<int, QVector<ev::Row>> m_pages;
    mutable QList<int> m_order;
    mutable QSet<int> m_pending;
    // Pages wanted, the most recently needed last, and the one being fetched now. Only one fetch is in flight, and
    // the next is the page needed last: on a fast scroll the page on screen beats those scrolled past.
    mutable QList<int> m_wanted;
    mutable int m_inflight = -1;
    mutable QSet<int> m_dirty;  // pages kept from the list before a refresh, until the new ones arrive
    quint64 m_inPlaceGeneration = 0;
    bool m_lastInPlace = false;
    void wantPage(int page) const;
    // Fetches a page now, from the worker, so that a row about to be painted is there and not drawn empty first.
    // Only when the worker has nothing else to do, and not for a while after one was slow.
    bool fetchNow(int page) const;
    void trimPages();
    mutable bool m_trimQueued = false;
    QElapsedTimer m_clock;
    mutable qint64 m_syncOffUntil = 0;
    bool m_searching = false;
    bool m_updating = false;
    int m_cancelRequests = 0;
    // The search under way, to make it again when another window's cancel stopped it.
    struct Asked { QString query; quint8 flags = 0, sort = 0; } m_asked;
    bool m_cancelAsked = false;
    int m_again = 0;
    QElapsedTimer m_searchTimer;
    EtpConnection m_remoteSettings, m_remoteWanted;
    std::shared_ptr<std::atomic_bool> m_remoteCancelled = std::make_shared<std::atomic_bool>(false);
    QString m_socketPath;
    QString m_fileListName;
    bool m_fileListIcons = false, m_fileListThumbnails = false;
    mutable bool m_wasLoading = false;
    mutable QHash<int, int> m_retries;  // failed tries of each page since the last search
    void noteLoading() const;
    // What is wanted now does not wait for hashes: the request for those is stopped, and made again later.
    void makeWay() const;
    void pump() const;
    // Hashes and filesystem values, keyed by page and wire kind.
    static constexpr int HashKindCount = ev::ParentFileIdValue + 1 + (WindowsPropertyLast - WindowsProperty0 + 1);
    mutable QHash<int, QVector<QByteArray>> m_hashes;
    // What the cells showed before a refresh put in place: shown until the new values come, rather than "...".
    QHash<int, QVector<QByteArray>> m_staleHashes;
    QSet<int> m_refusedHashes;  // not to be had now: asked for again a little later
    mutable QList<int> m_hashWanted;
    mutable int m_hashInflight = -1;
    void pumpHashes() const;
    QVariant hashCell(int row, int column) const;
    // Puts what was loaded at the places an update gives it (`m_pages`, the hashes); false if the update does not fit the
    // list as it is here.
    bool applyUpdate(const ev::Update &update);
};
