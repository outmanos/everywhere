// Client for the Everywhere service. Mirrors crates/everywhere-core/src/proto.rs:
// a frame is a 4-byte little-endian length and a body; a client sends one request frame
// and reads one response frame. Everything read from the socket is checked before use.
#pragma once

#include <functional>
#include <atomic>
#include <memory>
#include "etpclient.h"

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QLocalSocket>
#include <QString>
#include <QVector>

namespace ev {
// A path from the service as text and back: UTF-8 on Windows, any bytes elsewhere (files.h acts on those).
QString decodePath(const QByteArray &path);
// A row's properties as Props::encode in props/store.rs writes them; false when the bytes are not exactly one record.
struct Props;
bool decodeProps(const QByteArray &block, Props *p);
QByteArray encodePath(const QString &path);


constexpr quint8 MatchCase = 1;
constexpr quint8 MatchPath = 2;
constexpr quint8 Descending = 4;
constexpr quint8 Fresh = 8;
constexpr quint8 WholeWord = 16;
constexpr quint8 Regex = 32;
constexpr quint8 KeepSelection = 64;
constexpr quint8 WantProps = 128;  // send tags, length and dimensions with each row
constexpr quint8 SortNone = 255;
// Sort by the Windows property named with Client::setSortProperty.
constexpr quint8 SortProperty = 254;
// The kinds of value Client::propertyValues answers with, in the first byte (then 8 bytes, 1 byte or UTF-8 text).
constexpr char PropertyNumber = 'n', PropertyTime = 't', PropertyFlag = 'b', PropertyText = 's';

// Sort keys, as numbered by SortKey in the engine.
enum SortKey : quint8 {
    SortName = 0,
    SortPath = 1,
    SortSize = 2,
    SortModified = 3,
    SortExtension = 4,
    SortCreated = 5,
    SortAccessed = 6,
    SortChanged = 7,
    SortAttributes = 8,
    SortTitle = 9,
    SortArtist = 10,
    SortAlbum = 11,
    SortGenre = 12,
    SortTrack = 13,
    SortYear = 14,
    SortLength = 15,
    SortAudioBitrate = 16,
    SortWidth = 17,
    SortHeight = 18,
    SortRecentlyChanged = 19,
    SortSizeOnDisk = 20,
    SortFileId = 21,
    SortHardLinkCount = 22,
    SortRunCount = 23,
    SortDateRun = 24,
    SortRandom = 25,
    SortAlbumArtist = 26,
    SortComment = 27,
    SortCameraMaker = 28,
    SortCameraModel = 29,
    SortAudioFormat = 30,
    SortSampleRate = 31,
    SortChannels = 32,
    SortBitsPerSample = 33,
    SortBitDepth = 34,
    SortDateTaken = 35,
    SortIsoSpeed = 36,
    SortFStop = 37,
    SortFocalLength = 38,
    SortExposureTime = 39,
    SortLensModel = 40,
    SortLatitude = 41,
    SortLongitude = 42,
    SortAltitude = 43,
    SortVideoFormat = 44,
    SortFrameRate = 45,
    SortFrameCount = 46,
    SortVideoTrackCount = 47,
    SortAudioTrackCount = 48,
    SortAuthors = 49,
    SortLastAuthor = 50,
    SortCompany = 51,
    SortPageCount = 52,
    SortSlideCount = 53,
    SortWordCount = 54,
    SortLineCount = 55,
    SortOrientation = 56,
    SortSubject = 57,
    SortKeywords = 58,
    SortCategory = 59,
    SortVideoBitrate = 60,
    SortParentFileId = 61,
    // More text tags, appended so the codes above keep their meaning.
    SortComposer = 62,
    SortConductor = 63,
    SortCopyright = 64,
    SortDescription = 65,
    SortEncodedBy = 66,
    SortPublisher = 67,
    // The reader's other properties, appended likewise (SortKey::extra in sort.rs says what each sorts by).
    SortTotalBitrate = 68,
    SortAspectRatio = 69,
    SortHorizontalResolution = 70,
    SortVerticalResolution = 71,
    SortFocalLength35mm = 72,
    SortBrightness = 73,
    SortExposureBias = 74,
    SortMaxAperture = 75,
    SortSubjectDistance = 76,
    SortBeatsPerMinute = 77,
    SortTotalEditingTime = 78,
    SortContrast = 79,
    SortSaturation = 80,
    SortExposureProgram = 81,
    SortFlashMode = 82,
    SortLightSource = 83,
    SortMeteringMode = 84,
    SortWhiteBalance = 85,
    SortExifVersion = 86,
    SortSoftware = 87,
    SortInitialKey = 88,
    SortMood = 89,
    SortPeriod = 90,
    SortParentalRating = 91,
    SortPartOfSet = 92,
    SortDirector = 93,
    SortWriter = 94,
    SortProducer = 95,
    SortContentStatus = 96,
    SortDocumentContentType = 97,
    SortProductName = 98,
    SortProductVersion = 99,
    SortFileVersion = 100,
    SortTrademarks = 101,
    SortSignatureName = 102,
    SortFrom = 103,
    SortTo = 104,
    SortSubtitleTrackCount = 105,
    SortRating = 106
};

constexpr quint8 ParentFileIdValue = 10;

constexpr quint8 FlagDir = 1;

// What was read from a media file's contents. Text is empty and numbers are 0 when absent.
struct Props {
    QString title, artist, album, albumArtist, genre, comment, cameraMaker, cameraModel, audioFormat, lensModel, videoFormat, authors, lastAuthor, company, orientation, subject, keywords, category;
    quint32 track = 0, year = 0, audioBitrate = 0, sampleRate = 0, width = 0, height = 0;
    quint64 lengthMs = 0;
    qint64 dateTaken = 0;
    quint8 channels = 0, bitsPerSample = 0, bitDepth = 0, videoTracks = 0, audioTracks = 0;
    qint32 latitude = 0, longitude = 0, altitude = 0;  // millionths of a degree; centimeters
    quint32 videoBitrate = 0;  // kilobits per second
    quint32 pageCount = 0, slideCount = 0, wordCount = 0, lineCount = 0;
    quint32 isoSpeed = 0, fStop = 0, focalLength = 0, exposureUs = 0, frameRate = 0, frameCount = 0;  // frame rate in thousandths  // f-number and focal length in hundredths
    // Read from tags like the media fields above; appended to the record after the numbers, in this order.
    QString composer, conductor, copyright, description, encodedBy, publisher;
    // Appended last: the image's own density, in dots per inch.
    quint32 horizontalResolution = 0, verticalResolution = 0;
    // Appended after the resolutions, in this order: the manual's names, then the numbers.
    QString contrast, saturation, exposureProgram, flashMode, lightSource, meteringMode, whiteBalance, exifVersion;
    QString initialKey, mood, period, parentalRating, partOfSet, director, writer, producer;
    QString contentStatus, documentContentType, software;
    quint32 focalLength35mm = 0, maxAperture = 0, subjectDistance = 0, beatsPerMinute = 0;
    qint32 brightness = 0, exposureBias = 0;
    qint64 dateEncoded = 0, dateReleased = 0;
    quint64 totalEditingTimeMs = 0;
    // Appended last: a program's version resource and its Authenticode signer, the signature time as FILETIME.
    QString productName, productVersion, fileVersion, trademarks, signatureName;
    qint64 signatureTime = 0;
    // Appended last: a document's own created, printed and saved dates, as FILETIME.
    qint64 dateContentCreated = 0, datePrinted = 0, dateSaved = 0;
    // Appended last: an email's From and To, and when it was sent and received.
    QString from, to;
    qint64 dateSent = 0, dateReceived = 0;
    quint8 subtitleTracks = 0;
    quint8 rating = 0;  // 1 to 99, 0 for none
};

struct Row {
    QByteArray remoteUrl;  // ETP-only URL; never a local filesystem input.
    QByteArray path;  // the full path, as bytes: names are not always valid UTF-8
    quint64 size = 0;
    qint64 mtime = 0;  // Windows FILETIME
    qint64 created = 0, accessed = 0, changed = 0;  // likewise; 0 when unknown
    qint64 recent = 0;  // when the service's index last added or changed the entry; 0 if it has not
    quint32 attrs = 0;  // Windows file attribute bits
    bool hasProps = false;
    Props props;
    quint8 flags = 0;
    bool isDir() const { return flags & FlagDir; }
    // The name: everything after the last separator.
    QByteArray name() const;
    // The folder the entry is in.
    QByteArray parent() const;
};

// Inclusive ranges of positions in the result list.
using Ranges = QVector<QPair<quint32, quint32>>;
// Whether they are in ascending order and do not touch, all below `end`.
bool wellFormed(const Ranges &ranges, quint64 end);

struct Results {
    quint64 total = 0;
    quint64 version = 0;
    // Where the entries selected before are now, when the search was made with KeepSelection.
    Ranges selection;
    QVector<Row> rows;
};

// What moved in the list of the connection's last search (Client::update). Applied in order it turns the old list into
// the new one: the `removed` positions of the old list go, then rows come at the `inserted` positions of the new list;
// the `updated` positions of the new list hold the same entries with other details. `rows` are the entries at the
// inserted and updated positions, in ascending order of position.
struct Update {
    quint64 total = 0;
    quint64 version = 0;
    Ranges removed, inserted, updated;
    QVector<Row> rows;
};

// One change the service saw (Request::Journal): the actions are 1 created, 2 modified, 3 deleted, 4 renamed, 5 moved.
// One file of the user's run history.
struct RunEntry {
    QByteArray path;
    quint32 count = 0;
    qint64 filetime = 0;
    bool found = true;  // in the index, where the user may see it
};

struct JournalEntry {
    quint64 id = 0;
    qint64 filetime = 0;
    quint8 action = 0;
    QByteArray path;
    QByteArray old;  // where a renamed or moved item was
};

class Client {
public:
    explicit Client(QString socketPath) : m_path(std::move(socketPath)) {}

    bool connectEtp(const EtpConnection &settings, std::shared_ptr<std::atomic_bool> cancelled, QString *error);
    void disconnectEtp() { m_etp.reset(); }
    bool isRemote() const { return bool(m_etp); }
    // Rows offset..offset+limit of a search. Set Fresh in `flags` to run the search again;
    // leave it off to fetch more rows of the search just made on this connection.
    bool search(const QString &query, quint8 flags, quint8 sort, qint32 utcOffset, quint32 offset, quint32 limit,
                Results *out, QString *error);
    // The last search again, on the index as it is now, as what moved in its list. False when the service cannot
    // (no search, a file list, a rescan, too many changes, an older service): search again instead.
    bool update(Update *out, QString *error);
    // Tells the service which entries are selected, by position in the current result list. It keeps
    // them as entries, so they can be found again after a new search or a different order.
    bool setSelection(const Ranges &ranges, QString *error);
    // Tells the service these positions of the current list were opened from the program (run count, date run).
    bool ran(const Ranges &ranges, QString *error);
    // One step of sending a file list to search instead of the machine: 0 start (data is its name), 1 add text,
    // 2 end it and search it from now on, 3 go back to the machine's index.
    bool fileList(quint8 step, const QByteArray &data, QString *error);
    // The number of entries in the index and a counter that changes whenever it does.
    bool status(quint64 *entries, quint64 *version, QString *error);
    // The hash (0 MD5, 1 SHA-1, 2 SHA-256, 3 CRC-32) of the files in rows offset..offset+limit of the current
    // result list, at most 256. An entry is empty for a folder or a file that cannot be read.
    // The changes the service saw, newest first: up to `limit` (2000 at most) older than the id `before` (0 for the
    // newest), of one action (0 for any) whose path contains `query`. Only places the caller may see.
    // The whole run history of the user, the last opened first; also files that are gone.
    bool runs(QList<RunEntry> *out, QString *error);
    bool journal(quint8 action, const QString &query, quint64 before, quint32 limit, QList<JournalEntry> *out, QString *error);
    bool hashes(quint8 algo, quint32 offset, quint32 limit, QVector<QByteArray> *out, QString *error);
    // What to say about a search that found nothing: no values, or the kind, the name and what to use instead.
    bool hint(const QString &query, QVector<QByteArray> *out, QString *error);
    // The Windows property `name` (System.Author) of rows offset..offset+limit, at most 256: empty when an entry has
    // none, else a Property* kind and the value.
    bool propertyValues(const QString &name, quint32 offset, quint32 limit, QVector<QByteArray> *out, QString *error);
    // The same, or `hashes` when `property` is empty, for any number of rows: in as many requests as that takes. After an
    // error `out` has those of the first rows.
    bool columnValues(quint8 algo, const QString &property, quint32 offset, quint32 count, QVector<QByteArray> *out, QString *error);

    // The matching rules beyond the flags (diacritics 1, prefix 2, suffix 4, ignore punctuation 8, ignore white-space 16),
    // for every search from now on.
    static void setMatchOptions(quint8 options);
    // This connection's own matching rules (the same bits), or -1 to follow setMatchOptions. A second list in the window
    // that is searched with other options than the first needs them kept with its connection.
    void setMatchOverride(int options) { m_matchOverride = options; }
    // How searches are ordered beyond the key of the search: files and folders mixed, and up to two more keys
    // (a sort key and whether it is descending), for every connection from now on.
    static void setSortOptions(bool mix, const QList<QPair<quint8, bool>> &then);
    // The same for this connection alone, as `packSortOptions` has it: another window sorts by what it likes.
    void setSortOverride(quint64 packed) { m_sortOverride = packed; }
    static quint64 packSortOptions(bool mix, const QList<QPair<quint8, bool>> &then);
    static constexpr quint64 NoSortOverride = ~quint64(0);
    // The Windows property a search with SortProperty orders by, for every connection from now on.
    static void setSortProperty(const QString &name);
    // The same for this connection alone; a null text follows the one for all.
    void setSortPropertyOverride(const QString &name) { m_ownSortProperty = name; }
    // What searches may read from files, for every connection: bytes in MiB for one search in all, seconds,
    // MiB of the start of a file for content:, and the same for regular expressions and whole words. 0 is
    // the service's default; it lowers values above its own ceilings. Sent before the next request.
    static void setLimits(quint32 budgetMb, quint32 seconds, quint32 fileMb, quint32 patternMb);

    // Called with (done, total, phase) while a slow search runs: phase 0 is querying, 1 sorting; total is 0
    // when not known. Set before the first request; the service then sends progress frames on this connection.
    using ProgressFn = std::function<void(quint64 done, quint64 total, quint8 phase)>;
    void onProgress(ProgressFn fn) { m_progress = std::move(fn); }
    // Stops the searches this user has under way on the connection of that name (`setName`), or on all with 0, from a
    // connection of its own (that one is busy with them).
    static bool flushState(const QString &socketPath, QString *error);
    static bool setRunRetention(const QString &socketPath, quint32 days, QString *error);
    static bool cancelSearches(const QString &socketPath, QString *error, quint64 name = 0);
    // What a cancel calls this connection, so that it stops no other; before the first request, with `onProgress`.
    void setName(quint64 name) { m_name = name; }
    // How long an answer may take, in ms: one that needs no reading of files, and one for which the service reads for as long
    // as it is allowed to (120 seconds at most) or waits for its turn, without a word meanwhile (`onProgress` has it say how
    // far a search is).
    static inline std::atomic<int> quickAnswer{10000}, slowAnswer{150000};
    // From another thread, after a cancel or when the window goes: the answer under way comes soon or not at all.
    void hurry() { m_hurry = true; }
    // Called some 20 times a second while an answer is waited for, on the thread that asks: what waits in the window's own lets
    // it go on being painted. False gives up (the service stops when the connection closes), with CancelledError.
    void whileWaiting(std::function<bool()> fn) { m_waiting = std::move(fn); }
    // Asked while an answer is waited for, on the thread that asks: once it says yes, the service is told to stop this
    // connection's search, again and again until the answer comes. (One cancel is not enough: the service does not mind one
    // that comes before it has begun the search, which can be on its way.) An empty one asks nothing.
    void stopWhen(std::function<bool()> fn) { m_unwanted = std::move(fn); }
    // While the program's own index process (Windows) loads the database nothing reaches it: what is asked meanwhile fails
    // at once, or waits until it is there for a client that is patient (the worker threads').
    static void setHeld(bool held);
    static bool held();
    void setPatient(bool patient) { m_patient = patient; }
    // Another name from now on: a cancel for the one before that comes late does nothing.
    void rename(quint64 name);
    // Adds files opened elsewhere (a path, how often, when last as a FILETIME) to this user's run history, over a
    // connection of its own. Returns how many were sent.
    struct RunItem {
        QByteArray path;
        quint32 count;
        qint64 filetime;
    };
    static int importRuns(const QString &socketPath, const QList<RunItem> &items, QString *error);
    // Sets how often the user opened a file (0 forgets it) in the service's run history.
    // Asks the service to read the disks again; false (with the reason) if it will not.
    static bool rescan(const QString &socketPath, QString *error);
    // Reads one mounted file system again (the mount point as a path).
    static bool rescanMount(const QString &socketPath, const QByteArray &mountPoint, QString *error);
    static bool setRunCount(const QString &socketPath, const QByteArray &path, quint32 count, QString *error);

    const QString &socketPath() const { return m_path; }
    // How many connections there were so far: what the service keeps for one (the list, a file list) is gone with it.
    quint64 connections() const { return m_connections; }

private:
    // A request answered with a list of short values (Response::Hashes).
    bool valuesCall(const QByteArray &body, QVector<QByteArray> *out, QString *error);
    bool call(const QByteArray &body, QByteArray *response, QString *error);
    bool connectNow(QString *error);
    // One request and its reply on the current connection, with no retry.
    bool exchange(const QByteArray &body, QByteArray *response, QString *error);
    bool readExact(QByteArray *out, qint64 count, QString *error, bool slow = false);
    bool exchangeRead(QByteArray *response, QString *error);

    std::unique_ptr<EtpClient> m_etp;
    QString m_path;
    std::atomic<int> m_matchOverride{-1};
    quint64 m_sortOverride = NoSortOverride;
    quint64 m_sortTold = 0;  // what this connection has been told; the service begins with none
    QString m_ownSortProperty, m_sortPropertyTold;
    QLocalSocket m_socket;
    ProgressFn m_progress;
    quint64 m_name = 0;
    quint32 m_limitsSent = 0;  // the version of the limits this connection has been told
    quint32 m_sortSent = 0;    // the same for the sort options
    quint64 m_connections = 0;
    bool m_tooLarge = false;
    bool m_slow = false;  // the request under way reads files
    std::atomic<bool> m_hurry{false};
    std::function<bool()> m_waiting, m_unwanted;
    bool m_patient = false;
    bool m_gaveUp = false;  // the last request was not answered in time or not wanted any more: it is not sent again
};

// The error of a search that was cancelled.
inline const char *const CancelledError = "cancelled";
// A request for hashes ran out of time after it got further; the same again goes on (NOT_ALL_READ in proto.rs).
inline const char *const NotAllReadError = "not all files were read yet; ask again";

// The longest list believed: the table keeps eight bytes for each row, whether or not it was ever shown.
constexpr quint64 MaxTotal = 200'000'000;

// Largest response accepted.
constexpr quint32 MaxResponse = 64u << 20;

}  // namespace ev
