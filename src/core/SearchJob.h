#pragma once

#include "core/wplus_core_export.h"

#include "PieceTable.h"
#include "SearchPattern.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace wplus {

struct SearchResult
{
    QString source;          // file path, or the name of an open document
    quintptr tag = 0;        // identifies an open document (0 for files)
    qint64 offset = 0;       // byte offset of the match
    qint64 length = 0;
    qint64 line = 0;         // 0-based line number
    QString lineText;        // the line (shortened if very long)
    qsizetype matchStart = 0;  // position of the match in lineText (UTF-16 units)
    qsizetype matchLength = 0; // may be cut at the end of lineText
};

// Runs a search on a worker thread and reports results while it runs.
// Starting a new search cancels the previous one. Signals arrive on the
// thread that owns the job.
class WPLUS_CORE_EXPORT SearchJob : public QObject
{
    Q_OBJECT

public:
    struct FileOptions
    {
        QString directory;
        QString filters = QStringLiteral("*.*"); // e.g. "*.txt;*.json" (separated by ';', ',' or spaces)
        bool recursive = true;
        bool skipBinaryFiles = true; // files with a NUL byte in the first 8 KiB
        // Folders whose names match one of these (wildcards, e.g. ".git", "node_modules",
        // "build*") are not entered.
        QStringList skipFolders;
        qint64 maxFileSize = 0; // files on disk above it are not searched; 0: no limit
        // Files that are open in the editor are searched in their current text
        // (with unsaved changes) instead of on disk; their results carry the tag.
        struct OpenText
        {
            QString path;
            PieceTable text;
            Encoding encoding = Encoding::Utf8; // byte encoding of `text`
            quintptr tag = 0;
        };
        std::vector<OpenText> openDocuments;
    };

    static constexpr int kMaxResults = 100000;
    static constexpr qint64 kMaxConvertedFileSize = 256 * 1024 * 1024;

    explicit SearchJob(QObject *parent = nullptr);
    ~SearchJob() override;

    // Each file is searched in its own (detected) encoding. UTF-16/32 files up to
    // kMaxConvertedFileSize are converted to UTF-8 first; offsets refer to that, like in an open document.
    void searchFiles(const FileOptions &options, const SearchQuery &query);
    // Searches a whole document snapshot (see Document::snapshot()).
    void searchText(const PieceTable &snapshot, const QString &name, quintptr tag, const SearchPattern &pattern);
    // Reports ranges that `find` computes on the worker (start, end; sorted by start), e.g. the
    // matches of a structure query, like the matches of a text search.
    using RangeFinder = std::function<std::vector<std::pair<qint64, qint64>>(std::stop_token)>;
    void searchRanges(const PieceTable &snapshot, const QString &name, quintptr tag, Encoding encoding, RangeFinder find);
    void cancel();
    bool isRunning() const { return m_running; }

    static QStringList splitFilters(const QString &filters);
    // "a; b,c" -> {"a", "b", "c"} (for skipFolders; empty: none).
    static QStringList splitList(const QString &list);

signals:
    void resultsFound(const QList<wplus::SearchResult> &results);
    void progress(int filesSearched, const QString &currentSource);
    void finished(int matches, int sourcesWithMatches, bool cancelled, bool truncated);

private:
    class Reporter;
    void start(std::function<void(std::stop_token, Reporter &)> work);

    std::jthread m_thread;
    quint64 m_generation = 0;
    bool m_running = false;
};

} // namespace wplus
