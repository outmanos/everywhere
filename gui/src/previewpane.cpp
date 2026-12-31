#include "i18n.h"
#include "previewpane.h"
#include "drawing.h"
#include "files.h"

#include <QCheckBox>
#include <QFile>
#include <QHBoxLayout>
#include <QTextBlock>
#include <QToolButton>
#include <QCoreApplication>
#include <QFileInfo>
#include <QFontDatabase>
#include <QImageReader>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStandardPaths>
#include <QStackedWidget>
#include <QStringDecoder>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>

#include "resultmodel.h"
#include "spoken.h"

#include <utility>

namespace {
constexpr int MaxPictureSide = 2048;
constexpr qint64 WholeFileBytes = 8 << 20;  // the most of a file the whole-file view shows
constexpr int WholeFileMatches = 20000;
constexpr qint64 MaxPicturePixels = 200'000'000;

// A line of millions of characters takes seconds to lay out, in which the window does nothing else. The lines keep their
// numbers.
QString shortened(const QString &text) {
    constexpr qsizetype Most = 50000;
    QString out;
    for (qsizetype at = 0; at <= text.size();) {
        qsizetype end = text.indexOf(QLatin1Char('\n'), at);
        if (end < 0) end = text.size();
        if (end - at > Most) out += QStringView(text).mid(at, Most) + QStringLiteral(" ... (%1 more characters)").arg(end - at - Most);
        else out += QStringView(text).mid(at, end - at);
        if (end < text.size()) out += QLatin1Char('\n');
        at = end + 1;
    }
    return out;
}

QString escaped(const QString &s) { return s.toHtmlEscaped(); }

QString lengthText(quint64 ms) { return ResultModel::formatLength(ms); }
}  // namespace

PreviewPane::PreviewPane(QWidget *parent) : QWidget(parent) {
    m_details = new QLabel;
    m_details->setTextFormat(Qt::RichText);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_details->setMargin(6);
    m_image = new QLabel;
    m_image->setAlignment(Qt::AlignCenter);
    m_image->setMinimumSize(1, 1);
    m_text = new QPlainTextEdit;
    setSpokenName(m_text, QStringLiteral("Preview"));
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_note = new QLabel;
    m_note->setAlignment(Qt::AlignCenter);
    m_note->setWordWrap(true);
    m_stack = new QStackedWidget;
    m_stack->addWidget(m_note);   // 0
    m_stack->addWidget(m_image);  // 1
    m_stack->addWidget(m_text);   // 2
    m_matchBar = new QWidget;
    auto *bar = new QHBoxLayout(m_matchBar);
    bar->setContentsMargins(6, 2, 6, 2);
    m_wholeFile = new QCheckBox(I18n::text("Whole file"));
    m_wholeFile->setToolTip(QStringLiteral("Show the whole file with each matching line marked, instead of the matching lines"));
    m_previous = new QToolButton;
    m_previous->setText(QStringLiteral("Previous"));
    m_previous->setToolTip(QStringLiteral("Previous match"));
    m_next = new QToolButton;
    m_next->setText(QStringLiteral("Next"));
    m_next->setToolTip(QStringLiteral("Next match"));
    m_matchLabel = new QLabel;
    bar->addWidget(m_wholeFile);
    bar->addWidget(m_previous);
    bar->addWidget(m_next);
    bar->addWidget(m_matchLabel, 1);
    m_matchBar->hide();
    connect(m_wholeFile, &QCheckBox::toggled, this, [this](bool) {
        if (m_contentPath.isEmpty()) return;
        ++m_generation;
        if (m_contentProcess) {
            m_contentProcess->disconnect(this);
            m_contentProcess->kill();
            m_contentProcess->deleteLater();
            m_contentProcess = nullptr;
        }
        m_text->clear();
        m_note->setText(QStringLiteral("Reading..."));
        m_stack->setCurrentIndex(0);
        previewMatches(m_contentPath, m_contentQuery, m_contentFlags, m_contentOptions);
    });
    connect(m_previous, &QToolButton::clicked, this, &PreviewPane::previousMatch);
    connect(m_next, &QToolButton::clicked, this, &PreviewPane::nextMatch);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_details);
    layout->addWidget(m_matchBar);
    layout->addWidget(m_stack, 1);
    preview(nullptr);
}

QString PreviewPane::details() const { return m_details->text(); }
QString PreviewPane::contentText() const { return m_text->toPlainText(); }

static bool hasContentTerm(const QString &query) {
    static const QRegularExpression term(QStringLiteral("\\b(?:utf8|utf16be|utf16|ansi)?content:"), QRegularExpression::CaseInsensitiveOption);
    return term.match(query).hasMatch();
}

// A file can be replaced by another with the same date modified; the date changed tells.
static qint64 dateOf(const ev::Row &row) { return row.changed ? row.changed : row.mtime; }

bool PreviewPane::isOutdated(const ev::Row &row) const {
    return !m_reading && !m_contentProcess && !m_path.isEmpty() && dateOf(row) != m_changed && ev::decodePath(row.path) == m_path;
}

void PreviewPane::preview(const ev::Row *row, const QString &query, quint8 flags, quint8 matchOptions) {
    ++m_generation;
    if (m_contentProcess) {
        m_contentProcess->disconnect(this);
        m_contentProcess->kill();
        m_contentProcess->deleteLater();
        m_contentProcess = nullptr;
    }
    const QString shown = std::exchange(m_path, row && row->remoteUrl.isEmpty() ? ev::decodePath(row->path) : QString());
    // The same file again, for it changed: what is shown stays until the new is read, and the text where it was scrolled to.
    m_again = !shown.isEmpty() && shown == m_path && m_readFiles && m_contentPath.isEmpty() && !hasContentTerm(query);
    m_changed = row ? dateOf(*row) : 0;
    m_reading = false;
    if (!m_again) {
        m_original = QImage();
        m_image->clear();
        m_text->clear();
    }
    m_text->setExtraSelections({});
    m_matchBar->hide();
    m_contentPath.clear();
    m_matchLines.clear();
    m_currentMatch = -1;
    if (!row || !row->remoteUrl.isEmpty()) {
        m_details->setText(QString());
        m_note->setText(QStringLiteral("Select a file to see it here."));
        m_stack->setCurrentIndex(0);
        return;
    }
    const QString path = ev::decodePath(row->path);
    QString html = QStringLiteral("<b>%1</b><br>%2<br>").arg(escaped(QString::fromUtf8(row->name())), escaped(ResultModel::displayPath(ev::decodePath(row->parent()))));
    if (!row->isDir()) html += QStringLiteral("%1 (%2 bytes)<br>").arg(ResultModel::formatSize(row->size), QLocale().toString(qulonglong(row->size)));
    html += QStringLiteral("Modified %1").arg(ResultModel::formatTime(row->mtime));
    if (row->created > 0) html += QStringLiteral(" &middot; Created %1").arg(ResultModel::formatTime(row->created));
    html += QStringLiteral("<br>Attributes %1").arg(ResultModel::formatAttributes(row->attrs));
    if (row->hasProps) {
        const ev::Props &p = row->props;
        auto line = [&html](const QString &label, const QString &value) {
            if (!value.isEmpty()) html += QStringLiteral("<br>%1: %2").arg(label, escaped(value));
        };
        line(QStringLiteral("Title"), p.title);
        line(QStringLiteral("Artist"), p.artist);
        line(QStringLiteral("Album"), p.album);
        line(QStringLiteral("Album artist"), p.albumArtist);
        line(QStringLiteral("Genre"), p.genre);
        if (p.track || p.year)
            line(QStringLiteral("Track / year"), QStringLiteral("%1 / %2").arg(p.track ? QString::number(p.track) : QStringLiteral("-"), p.year ? QString::number(p.year) : QStringLiteral("-")));
        line(QStringLiteral("Length"), lengthText(p.lengthMs));
        if (p.width && p.height) line(QStringLiteral("Dimensions"), QStringLiteral("%1 x %2").arg(p.width).arg(p.height));
        QStringList audio;
        if (!p.audioFormat.isEmpty()) audio << p.audioFormat;
        if (p.sampleRate) audio << QStringLiteral("%1 Hz").arg(p.sampleRate);
        if (p.channels) audio << QStringLiteral("%1 ch").arg(p.channels);
        if (p.audioBitrate) audio << QStringLiteral("%1 kbps").arg(p.audioBitrate);
        line(QStringLiteral("Audio"), audio.join(QStringLiteral(", ")));
        line(QStringLiteral("Camera"), (p.cameraMaker + QLatin1Char(' ') + p.cameraModel).trimmed());
        line(QStringLiteral("Comment"), p.comment);
    }
    m_details->setText(html);
    if (!m_again) m_stack->setCurrentIndex(0);
    if (!m_readFiles) {
        m_note->setText(QStringLiteral("Previews of file list items are off (Options > Advanced)."));
        emit loaded();
        return;
    }
    if (!m_again) m_note->setText(QStringLiteral("Reading..."));

    if (!row->isDir() && hasContentTerm(query)) {
        m_contentPath = path;
        m_contentQuery = query;
        m_contentFlags = flags;
        m_contentOptions = matchOptions;
        previewMatches(path, query, flags, matchOptions);
        return;
    }

    const quint64 generation = m_generation;
    const bool isDir = row->isDir();
    const quint64 size = row->size;
    const int limit = m_textLimit;
    const auto result = std::make_shared<Result>();
    const bool begun = m_reads.start(path, [result, generation, path, isDir, size, limit] { *result = read(generation, path, isDir, size, limit); },
                                     [pane = QPointer<PreviewPane>(this), result, generation](bool done) {
                                         if (!done) {
                                             result->generation = generation;
                                             result->note = QStringLiteral("The drive does not answer");
                                         }
                                         if (pane) pane->deliver(*result);
                                     });
    m_reading = begun;
    if (begun) return;
    m_note->setText(QStringLiteral("The drive does not answer"));
    m_stack->setCurrentIndex(0);
    emit loaded();
}

void PreviewPane::previewMatches(const QString &path, const QString &query, quint8 flags, quint8 matchOptions) {
    QString helper = QStandardPaths::findExecutable(QStringLiteral("es"), {QCoreApplication::applicationDirPath()});
    if (helper.isEmpty()) helper = QStandardPaths::findExecutable(QStringLiteral("es"));
    if (helper.isEmpty()) {
        m_note->setText(QStringLiteral("Install es to show matching content lines.")); emit loaded(); return;
    }
    auto *process = m_contentProcess = new QProcess(this);
    const quint64 generation = m_generation;
    const bool whole = m_wholeFile->isChecked();
    m_matchBar->show();
    m_previous->setVisible(whole);
    m_next->setVisible(whole);
    m_matchLabel->clear();
    QStringList arguments = {QStringLiteral("-content-lines"), path, QStringLiteral("-json"), QStringLiteral("-match-options"), QString::number(matchOptions)};
    if (whole)
        arguments << QStringLiteral("-content-max-bytes") << QString::number(WholeFileBytes) << QStringLiteral("-content-max-lines") << QString::number(WholeFileMatches);
    if (flags & ev::MatchCase) arguments << QStringLiteral("-case");
    if (flags & ev::WholeWord) arguments << QStringLiteral("-whole-word");
    arguments << (flags & ev::Regex ? QStringLiteral("-r") : QStringLiteral("--")) << query;
    auto output = std::make_shared<QByteArray>();
    connect(process, &QProcess::errorOccurred, this, [this, generation](QProcess::ProcessError error) {
        if (generation == m_generation && error == QProcess::FailedToStart) { m_note->setText(QStringLiteral("Cannot start es for content excerpts.")); emit loaded(); }
    });
    const qint64 most = whole ? (64 << 20) : (1 << 20);
    connect(process, &QProcess::readyReadStandardOutput, this, [process, output, most] {
        output->append(process->readAllStandardOutput());
        if (output->size() > most) process->kill();
    });
    connect(process, &QProcess::finished, this, [this, process, output, generation, whole, path, most](int code, QProcess::ExitStatus status) {
        if (generation != m_generation) return;
        output->append(process->readAllStandardOutput());
        const auto document = QJsonDocument::fromJson(*output);
        if (whole && code == 0 && status == QProcess::NormalExit && output->size() <= most && document.isArray()) {
            QList<int> lines;
            for (const auto &value : document.array()) lines << static_cast<int>(value.toObject().value(QStringLiteral("line")).toInteger());
            showWholeFile(path, lines);
            m_contentProcess = nullptr; process->deleteLater(); emit loaded();
            return;
        }
        if (code != 0 || status != QProcess::NormalExit || output->size() > most || !document.isArray()) {
            m_note->setText(QStringLiteral("Cannot read matching lines. The file may be unavailable, unreadable, or the read timed out."));
        } else {
            QStringList lines;
            for (const auto &value : document.array()) {
                const auto line = value.toObject();
                lines << QStringLiteral("%1:%2: %3").arg(line.value(QStringLiteral("line")).toInteger()).arg(line.value(QStringLiteral("column")).toInteger()).arg(line.value(QStringLiteral("text")).toString());
            }
            m_details->setText(m_details->text() + QStringLiteral("<br>Matching content lines: first 1 MiB, up to 200 lines, 512 characters per excerpt."));
            if (lines.isEmpty()) m_note->setText(QStringLiteral("No positive content matches in the first 1 MiB of this file."));
            else { m_text->setPlainText(lines.join(QLatin1Char('\n'))); m_stack->setCurrentIndex(2); }
        }
        m_contentProcess = nullptr; process->deleteLater(); emit loaded();
    });
    QTimer::singleShot(20000, process, [process] { if (process->state() != QProcess::NotRunning) process->kill(); });
    process->start(helper, arguments);
}

void PreviewPane::showWholeFile(const QString &path, const QList<int> &lines) {
    const Files::Readable readable(path);
    QFile file(readable.path());
    if (!file.open(QIODevice::ReadOnly)) {
        m_note->setText(QStringLiteral("Cannot open the file: %1").arg(file.errorString()));
        m_stack->setCurrentIndex(0);
        return;
    }
    const QByteArray data = file.read(WholeFileBytes);
    const bool cut = file.size() > data.size();
    // A byte order mark says UTF-16 (as content: reads it); else UTF-8 when it decodes so, else Latin-1, as above.
    QString text;
    if (const auto bom = QStringConverter::encodingForData(data); bom && *bom != QStringConverter::Utf8) {
        QStringDecoder decoder(*bom);
        text = decoder.decode(data);
    } else {
        QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
        text = utf8.decode(data);
        if (utf8.hasError()) text = QString::fromLatin1(data);
    }
    text.replace(QChar(0), QChar(0x2400));
    if (cut) text += QStringLiteral("\n\n... (%1 more bytes)").arg(file.size() - data.size());
    m_text->setPlainText(shortened(text));
    QList<QTextEdit::ExtraSelection> marks;
    QColor mark = palette().color(QPalette::Highlight);
    mark.setAlpha(70);
    for (const int line : lines) {
        const QTextBlock block = m_text->document()->findBlockByNumber(line - 1);
        if (!block.isValid()) continue;
        QTextEdit::ExtraSelection selection;
        selection.format.setBackground(mark);
        selection.format.setProperty(QTextFormat::FullWidthSelection, true);
        selection.cursor = QTextCursor(block);
        marks << selection;
    }
    m_text->setExtraSelections(marks);
    m_matchLines = lines;
    m_stack->setCurrentIndex(2);
    if (lines.isEmpty()) m_matchLabel->setText(QStringLiteral("No matches in the first %1").arg(ResultModel::formatSize(WholeFileBytes)));
    goToMatch(lines.isEmpty() ? -1 : 0);
}

void PreviewPane::goToMatch(int index) {
    m_previous->setEnabled(index > 0);
    m_next->setEnabled(index >= 0 && index + 1 < m_matchLines.size());
    if (index < 0 || index >= m_matchLines.size()) return;
    m_currentMatch = index;
    const QTextBlock block = m_text->document()->findBlockByNumber(m_matchLines.at(index) - 1);
    if (block.isValid()) {
        m_text->setTextCursor(QTextCursor(block));
        m_text->centerCursor();
    }
    QString label = QStringLiteral("Line %1: match %2 of %3").arg(m_matchLines.at(index)).arg(index + 1).arg(m_matchLines.size());
    if (m_matchLines.size() >= WholeFileMatches) label += QStringLiteral(" (the first %1)").arg(WholeFileMatches);
    m_matchLabel->setText(label);
}

void PreviewPane::setWholeFile(bool whole) { m_wholeFile->setChecked(whole); }
bool PreviewPane::wholeFile() const { return m_wholeFile->isChecked(); }
void PreviewPane::nextMatch() { if (m_currentMatch + 1 < m_matchLines.size()) goToMatch(m_currentMatch + 1); }
void PreviewPane::previousMatch() { if (m_currentMatch > 0) goToMatch(m_currentMatch - 1); }
int PreviewPane::currentLine() const { return m_text->textCursor().blockNumber() + 1; }
QString PreviewPane::matchText() const { return m_matchLabel->text(); }

PreviewPane::Result PreviewPane::read(quint64 generation, const QString &path, bool isDir, quint64 size, int textLimit) {
    Result r;
    r.generation = generation;
    if (isDir) {
        r.note = QStringLiteral("Folder");
        return r;
    }
    const Files::Readable readable(path);
    const QFileInfo info(readable.path());
    // A named pipe or device would wait for a writer: only ordinary files are read.
    if (!info.exists() || !info.isFile()) {
        r.note = info.exists() ? QStringLiteral("Not a regular file") : QStringLiteral("The file is gone, or cannot be reached");
        return r;
    }
    if (!info.isReadable()) {
        r.note = QStringLiteral("You cannot read this file");
        return r;
    }
    QImageReader reader(readable.path());
    reader.setAutoTransform(true);
    if (reader.canRead() && Drawing::is(reader)) {
        r.image = Drawing::read(readable.path(), {MaxPictureSide, MaxPictureSide}, &r.fullSize);
        if (r.image.isNull()) r.note = QStringLiteral("Cannot read the picture: %1").arg(QStringLiteral("it cannot be drawn, or takes too long"));
        return r;
    }
    if (reader.canRead()) {
        const QSize full = reader.size();
        if (full.isValid() && qint64(full.width()) * full.height() > MaxPicturePixels) {
            r.note = QStringLiteral("Picture too large to preview (%1 x %2)").arg(full.width()).arg(full.height());
            return r;
        }
        if (full.isValid() && (full.width() > MaxPictureSide || full.height() > MaxPictureSide))
            reader.setScaledSize(full.scaled(MaxPictureSide, MaxPictureSide, Qt::KeepAspectRatio));
        r.image = reader.read();
        r.fullSize = full;
        if (!r.image.isNull()) return r;
        r.note = QStringLiteral("Cannot read the picture: %1").arg(reader.errorString());
        return r;
    }
    QFile file(readable.path());
    if (!file.open(QIODevice::ReadOnly)) {
        r.note = QStringLiteral("Cannot open the file: %1").arg(file.errorString());
        return r;
    }
    QByteArray head = file.read(qMin<qint64>(textLimit, 1 << 20));
    if (head.isEmpty()) {
        r.note = size == 0 ? QStringLiteral("Empty file") : QStringLiteral("Cannot read the file");
        return r;
    }
    // Text has no NUL bytes; anything with them is shown as what it is, not as garbage.
    if (head.left(8192).contains('\0')) {
        r.note = QStringLiteral("Binary file");
        return r;
    }
    // The text is UTF-8 if it decodes as such; a character cut by the end of what was read is not a
    // mistake. Anything else is taken as Latin-1.
    const bool cut = qint64(size) > head.size();
    QString text;
    bool decoded = false;
    for (int trim = 0; trim <= (cut ? 3 : 0) && !decoded; ++trim) {
        QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
        const QString attempt = utf8.decode(head.left(head.size() - trim));
        if (!utf8.hasError()) {
            text = attempt;
            decoded = true;
        }
    }
    if (!decoded) text = QString::fromLatin1(head);
    if (qint64(size) > head.size()) text += QStringLiteral("\n\n... (%1 more bytes)").arg(qint64(size) - head.size());
    r.text = text;
    return r;
}

void PreviewPane::deliver(const Result &r) {
    if (r.generation != m_generation) return;  // the selection moved on
    m_reading = false;
    m_original = r.image;
    if (!r.image.isNull()) {
        fitImage();
        m_stack->setCurrentIndex(1);
        if (r.fullSize.isValid())
            m_details->setText(m_details->text() + QStringLiteral("<br>Picture: %1 x %2").arg(r.fullSize.width()).arg(r.fullSize.height()));
    } else if (!r.text.isEmpty()) {
        const int at = m_again ? m_text->verticalScrollBar()->value() : 0;
        m_text->setPlainText(r.text);
        m_text->verticalScrollBar()->setValue(at);
        m_stack->setCurrentIndex(2);
    } else {
        m_text->clear();
        m_note->setText(r.note);
        m_stack->setCurrentIndex(0);
    }
    emit loaded();
}

void PreviewPane::fitImage() {
    if (m_original.isNull()) return;
    const QSize room = m_stack->size() - QSize(8, 8);
    if (room.width() < 8 || room.height() < 8) return;
    // Never enlarged past its own size: a small icon stays small.
    const QSize target = m_original.size().boundedTo(room);
    QPixmap pixmap = QPixmap::fromImage(m_original.scaled(target * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    pixmap.setDevicePixelRatio(devicePixelRatioF());
    m_image->setPixmap(pixmap);
}

void PreviewPane::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    fitImage();
}

QString PreviewPane::note() const { return m_note->text(); }
