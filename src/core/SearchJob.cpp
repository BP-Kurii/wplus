#include "SearchJob.h"

#include "FileSource.h"
#include "LineDecoder.h"
#include "TextSearch.h"

#include <QDir>
#include <QFileInfoList>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QPointer>
#include <QRegularExpression>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>

namespace wplus {

namespace {

constexpr qint64 kMaxLineTextBytes = 400;

// The text of the line around a match, for the result list.
void describeLine(const PieceTable &text, Encoding encoding, SearchResult &result)
{
    const qint64 start = TextSearch::lineStart(text, result.offset);
    QByteArray bytes = text.read(start, kMaxLineTextBytes);
    const qsizetype newline = bytes.indexOf('\n');
    if (newline >= 0)
        bytes.truncate(newline);
    if (bytes.endsWith('\r'))
        bytes.chop(1);
    std::vector<qint32> offsets;
    result.lineText = decodeToString(bytes, encoding, &offsets);
    const auto toUtf16 = [&](qint64 byteOffset) {
        const auto it = std::lower_bound(offsets.begin(), offsets.end(), qint32(std::min<qint64>(byteOffset, bytes.size())));
        return qsizetype(it - offsets.begin());
    };
    const qint64 relative = result.offset - start;
    result.matchStart = toUtf16(relative);
    result.matchLength = toUtf16(relative + result.length) - result.matchStart;
}

} // namespace

// Collects results on the worker thread and hands them to the GUI thread in batches.
class SearchJob::Reporter
{
public:
    Reporter(SearchJob *job, quint64 generation)
        : m_job(job)
        , m_generation(generation)
    {
        m_sincePublish.start();
    }

    // Returns false once the result limit is reached.
    bool add(SearchResult result)
    {
        if (m_matches >= kMaxResults) {
            m_truncated = true;
            return false;
        }
        ++m_matches;
        m_batch.append(std::move(result));
        if (m_sincePublish.elapsed() >= 100 || m_batch.size() >= 1000)
            publish();
        return true;
    }
    void sourceDone(bool hadMatches) { m_sourcesWithMatches += hadMatches ? 1 : 0; }
    void progress(int searched, const QString &current)
    {
        if (m_sincePublish.elapsed() < 100)
            return;
        publish();
        post([searched, current](SearchJob *job) { emit job->progress(searched, current); });
    }
    void finish(bool cancelled)
    {
        publish();
        post([matches = m_matches, sources = m_sourcesWithMatches, cancelled, truncated = m_truncated](SearchJob *job) {
            job->m_running = false;
            emit job->finished(matches, sources, cancelled, truncated);
        });
    }

private:
    void publish()
    {
        m_sincePublish.restart();
        if (m_batch.isEmpty())
            return;
        auto batch = std::make_shared<QList<SearchResult>>(std::move(m_batch));
        m_batch.clear();
        post([batch](SearchJob *job) { emit job->resultsFound(*batch); });
    }
    template <typename F>
    void post(F &&function)
    {
        QMetaObject::invokeMethod(
            m_job,
            [job = m_job, generation = m_generation, function = std::forward<F>(function)] {
                if (generation == job->m_generation) // ignore results of a cancelled search
                    function(job);
            },
            Qt::QueuedConnection);
    }

    SearchJob *m_job;
    quint64 m_generation;
    QList<SearchResult> m_batch;
    QElapsedTimer m_sincePublish;
    int m_matches = 0;
    int m_sourcesWithMatches = 0;
    bool m_truncated = false;
};

SearchJob::SearchJob(QObject *parent)
    : QObject(parent)
{
}

SearchJob::~SearchJob()
{
    cancel();
}

void SearchJob::cancel()
{
    if (m_thread.joinable()) {
        m_thread.request_stop();
        m_thread.join();
    }
    ++m_generation;
    m_running = false;
}

void SearchJob::start(std::function<void(std::stop_token, Reporter &)> work)
{
    cancel();
    m_running = true;
    const quint64 generation = m_generation;
    m_thread = std::jthread([this, generation, work = std::move(work)](std::stop_token stop) {
        Reporter reporter(this, generation);
        work(stop, reporter);
        reporter.finish(stop.stop_requested());
    });
}

QStringList SearchJob::splitList(const QString &list)
{
    QStringList result;
    for (const QString &part : list.split(QRegularExpression(QStringLiteral("[;,]")), Qt::SkipEmptyParts))
        if (const QString trimmed = part.trimmed(); !trimmed.isEmpty())
            result << trimmed;
    return result;
}

namespace {

// The files of a folder (and of its sub-folders) whose names match the filters, folder by
// folder in name order. Folders whose names match a skip pattern are not entered at all, so
// e.g. node_modules costs no time.
class FileWalker
{
public:
    FileWalker(const QString &root, QStringList filters, bool recursive, QStringList skip)
        : m_filters(std::move(filters))
        , m_skip(std::move(skip))
        , m_recursive(recursive)
    {
        m_folders.push_back(root);
    }

    bool next(QString &path)
    {
        while (m_files.empty()) {
            if (m_folders.empty())
                return false;
            const QDir folder(m_folders.back());
            m_folders.pop_back();
            for (const QFileInfo &file : folder.entryInfoList(m_filters, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDir::Name))
                m_files.push_back(file.filePath());
            if (!m_recursive)
                continue;
            const QFileInfoList subfolders =
                folder.entryInfoList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name);
            // Reversed onto the stack: the first sub-folder is searched first.
            for (auto it = subfolders.rbegin(); it != subfolders.rend(); ++it) {
                const QString name = it->fileName();
                if (!std::any_of(m_skip.begin(), m_skip.end(), [&](const QString &pattern) { return QDir::match(pattern, name); }))
                    m_folders.push_back(it->filePath());
            }
        }
        path = m_files.front();
        m_files.pop_front();
        return true;
    }

private:
    QStringList m_filters;
    QStringList m_skip;
    bool m_recursive;
    std::vector<QString> m_folders; // still to read (a stack)
    std::deque<QString> m_files;    // of the folder being searched
};

} // namespace

QStringList SearchJob::splitFilters(const QString &filters)
{
    QStringList result = filters.split(QRegularExpression(QStringLiteral("[;,\\s]+")), Qt::SkipEmptyParts);
    if (result.isEmpty() || result.contains(QStringLiteral("*.*")))
        return {QStringLiteral("*")};
    return result;
}

void SearchJob::searchFiles(const FileOptions &options, const SearchQuery &query)
{
    start([options, query](std::stop_token stop, Reporter &reporter) {
        std::map<Encoding, std::optional<SearchPattern>> patterns; // compiled once per encoding
        const auto key = [](const QString &path) {
            const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
            return clean.toLower(); // file names are case-insensitive
#else
            return clean;
#endif
        };
        std::map<QString, const FileOptions::OpenText *> open;
        for (const FileOptions::OpenText &document : options.openDocuments)
            open.emplace(key(document.path), &document);
        FileWalker files(options.directory, splitFilters(options.filters), options.recursive, options.skipFolders);
        int searched = 0;
        bool full = false;
        QString path;
        while (!full && !stop.stop_requested() && files.next(path)) {
            if (const auto it = open.find(key(path)); it != open.end()) {
                // Open in the editor: its current text, unsaved changes included.
                const FileOptions::OpenText &document = *it->second;
                ++searched;
                reporter.progress(searched, path);
                auto &pattern = patterns.try_emplace(document.encoding, SearchPattern::compile(query, nullptr, document.encoding))
                                    .first->second;
                if (!pattern)
                    continue;
                bool hadMatches = false;
                TextSearch::forEachMatch(
                    document.text, *pattern, 0, document.text.size(),
                    [&](const SearchMatch &match) {
                        hadMatches = true;
                        SearchResult result{path, document.tag, match.offset, match.length, match.line, {}, 0, 0};
                        describeLine(document.text, document.encoding, result);
                        full = !reporter.add(std::move(result));
                        return !full;
                    },
                    0, stop);
                reporter.sourceDone(hadMatches);
                continue;
            }
            const auto source = FileSource::open(path);
            if (!source || (options.maxFileSize > 0 && source->size() > options.maxFileSize))
                continue;
            ++searched;
            reporter.progress(searched, path);
            const QByteArray head = source->read(0, 64 * 1024);
            const TextEncoding encoding = detectEncoding(head, head.size() == source->size(), path);
            if (options.skipBinaryFiles && isByteCompatible(encoding.encoding) && head.left(8192).contains('\0'))
                continue;
            PieceTable text;
            const qint64 bom = bomBytes(encoding).size();
            if (isByteCompatible(encoding.encoding)) {
                text = PieceTable(source, bom);
            } else if (source->size() <= kMaxConvertedFileSize) {
                QByteArray lossy;
                const auto utf8 = convertToUtf8(source->read(bom, source->size() - bom), encoding.encoding, &lossy);
                text = PieceTable::fromBytes(utf8.value_or(lossy));
            } else {
                continue;
            }
            const Encoding internal = internalEncoding(encoding.encoding);
            auto &pattern = patterns.try_emplace(internal, SearchPattern::compile(query, nullptr, internal)).first->second;
            if (!pattern) // e.g. characters this encoding cannot represent
                continue;
            bool hadMatches = false;
            TextSearch::forEachMatch(
                text, *pattern, 0, text.size(),
                [&](const SearchMatch &match) {
                    hadMatches = true;
                    SearchResult result{path, 0, match.offset, match.length, match.line, {}, 0, 0};
                    describeLine(text, internal, result);
                    full = !reporter.add(std::move(result));
                    return !full;
                },
                0, stop);
            reporter.sourceDone(hadMatches);
        }
    });
}

void SearchJob::searchRanges(const PieceTable &snapshot, const QString &name, quintptr tag, Encoding encoding, RangeFinder find)
{
    start([snapshot, name, tag, encoding, find = std::move(find)](std::stop_token stop, Reporter &reporter) {
        const std::vector<std::pair<qint64, qint64>> ranges = find(stop);
        bool hadMatches = false;
        qint64 line = 0;
        qint64 counted = 0; // newlines before this offset are in `line`
        for (const auto &[start, end] : ranges) {
            if (stop.stop_requested())
                break;
            for (qint64 at = counted; at < start;) { // in blocks: no copy of the whole text
                const qint64 length = std::min<qint64>(start - at, 1 << 20);
                line += snapshot.read(at, length).count('\n');
                at += length;
            }
            counted = std::max(counted, start);
            hadMatches = true;
            SearchResult result{name, tag, start, end - start, line, {}, 0, 0};
            describeLine(snapshot, internalEncoding(encoding), result);
            if (!reporter.add(std::move(result)))
                break;
        }
        reporter.sourceDone(hadMatches);
    });
}

void SearchJob::searchText(const PieceTable &snapshot, const QString &name, quintptr tag, const SearchPattern &pattern)
{
    start([snapshot, name, tag, pattern](std::stop_token stop, Reporter &reporter) {
        bool hadMatches = false;
        TextSearch::forEachMatch(
            snapshot, pattern, 0, snapshot.size(),
            [&](const SearchMatch &match) {
                hadMatches = true;
                SearchResult result{name, tag, match.offset, match.length, match.line, {}, 0, 0};
                describeLine(snapshot, pattern.encoding(), result);
                return reporter.add(std::move(result));
            },
            0, stop, [&](qint64) { reporter.progress(1, name); });
        reporter.sourceDone(hadMatches);
    });
}

} // namespace wplus
