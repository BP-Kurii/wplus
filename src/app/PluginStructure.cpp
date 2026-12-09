#include "PluginStructure.h"

#include "OutlinePanel.h"

#include "core/Document.h"
#include "core/Encoding.h"
#include "core/LineDecoder.h"
#include "core/ValuePath.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/StructureQuery.h"

#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <thread>

namespace wplus {

namespace {

constexpr int kWaitMs = 20000;
constexpr int kMatchTextLength = 200;

// The 0-based line of `offset`, from the offsets where lines start.
qint64 lineOf(const std::vector<qint64> &starts, qint64 offset)
{
    return qint64(std::upper_bound(starts.begin(), starts.end(), offset) - starts.begin()) - 1;
}

std::vector<qint64> lineStarts(const QByteArray &text)
{
    std::vector<qint64> starts{0};
    for (qsizetype at = text.indexOf('\n'); at >= 0; at = text.indexOf('\n', at + 1))
        starts.push_back(at + 1);
    return starts;
}

class StructureRequest : public QObject
{
public:
    StructureRequest(QObject *owner, EditorView *view, const QString &query, int maxEntries,
                     std::function<void(const StructureAnswer &)> done)
        : QObject(owner)
        , m_view(view)
        , m_text(query.trimmed())
        , m_max(std::max(1, maxEntries))
        , m_done(std::move(done))
    {
    }
    ~StructureRequest() override
    {
        if (m_thread.joinable()) {
            m_thread.request_stop();
            m_thread.join();
        }
    }

    void start()
    {
        if (!m_view)
            return fail(QStringLiteral("The document is not open in w+."));
        DocumentStructure *structure = m_view->structure();
        if (!structure->format())
            return fail(QStringLiteral("The document has no structure (plain text)."));
        if (!m_text.isEmpty()) {
            QString error;
            m_query = ValuePath::parse(m_text, &error);
            if (!m_query)
                return fail(QStringLiteral("Not a valid JSONPath/XPath: %1").arg(error));
        }
        QTimer::singleShot(kWaitMs, this, [this] { fail(QStringLiteral("The structure analysis did not finish in time.")); });
        if (structure->isPending())
            structure->whenReady(this, [this] { run(); });
        else
            run();
    }

private:
    void fail(const QString &error)
    {
        StructureAnswer answer;
        answer.error = error;
        finish(answer);
    }
    void finish(const StructureAnswer &answer)
    {
        if (!m_done)
            return;
        const auto done = std::move(m_done);
        m_done = nullptr;
        deleteLater();
        done(answer);
    }

    // The tree matches the text: the rest on a worker.
    void run()
    {
        if (!m_view || !m_done || m_thread.joinable())
            return;
        DocumentStructure *structure = m_view->structure();
        const std::shared_ptr<const StructureTree> tree = structure->tree();
        const Document *document = m_view->document();
        if (!tree || !structure->format()) {
            return fail(document->size() > structure->maxAnalyzedSize()
                            ? QStringLiteral("The document is too large for the structure analysis.")
                            : QStringLiteral("The structure of the document is not known."));
        }
        m_format = structure->format();
        const QString formatId = m_format->formatId();
        const Encoding encoding = internalEncoding(document->textEncoding());
        StructureQuery::Options options;
        options.caseInsensitiveNames = formatId == QLatin1String("html");
        options.encode = [encoding](const QString &text) { return encodeText(text, encoding); };
        options.decode = [encoding](QByteArrayView bytes) { return decodeToString(bytes.toByteArray(), encoding); };
        m_thread = std::jthread([this, tree, snapshot = document->snapshot(), query = m_query, options, formatId, encoding,
                                 max = m_max](std::stop_token stop) {
            const QByteArray text = snapshot.read(0, snapshot.size());
            const std::vector<qint64> starts = lineStarts(text);
            StructureAnswer answer;
            answer.ok = true;
            answer.formatId = formatId;
            std::vector<int> nodes; // of the matches, for their paths
            if (!query) {
                bool fromSymbols = false;
                const std::vector<OutlineRow> rows = outlineRows(
                    *tree, [&text, encoding](qint64 start, int length) { return decodeToString(text.mid(start, length), encoding); }, max,
                    &fromSymbols, &answer.truncated);
                for (const OutlineRow &row : rows) {
                    StructureEntry entry;
                    entry.label = row.label;
                    entry.detail = row.kind == OutlineRow::Kind::Class    ? QStringLiteral("class")
                                   : row.kind == OutlineRow::Kind::Method ? QStringLiteral("method")
                                   : row.kind == OutlineRow::Kind::Function ? QStringLiteral("function")
                                                                            : row.detail;
                    entry.depth = row.parent >= 0 ? answer.entries[size_t(row.parent)].depth + 1 : 0;
                    entry.start = row.offset;
                    entry.end = row.end;
                    entry.line = lineOf(starts, row.offset);
                    answer.entries.push_back(entry);
                }
            } else {
                const std::vector<StructureQuery::Match> matches = StructureQuery::run(*tree, text, *query, options, stop);
                answer.truncated = int(matches.size()) > max;
                for (const StructureQuery::Match &match : matches) {
                    if (int(answer.entries.size()) == max)
                        break;
                    StructureEntry entry;
                    entry.start = match.start;
                    entry.end = match.end;
                    entry.line = lineOf(starts, match.start);
                    QString value = decodeToString(text.mid(match.start, std::min<qint64>(match.end - match.start, kMatchTextLength * 4)), encoding)
                                        .simplified();
                    if (value.size() > kMatchTextLength)
                        value = value.left(kMatchTextLength) + QStringLiteral("…");
                    entry.detail = value;
                    answer.entries.push_back(entry);
                    nodes.push_back(match.node);
                }
            }
            if (stop.stop_requested())
                return;
            QMetaObject::invokeMethod(
                this,
                [this, answer = std::move(answer), nodes = std::move(nodes), tree, text]() mutable {
                    // The paths of the matches, by the format (on the GUI thread, while it is still the view's).
                    if (m_view && m_view->structure()->format() == m_format) {
                        const auto read = [&text](qint64 start, qint64 length) { return text.mid(start, length); };
                        for (size_t i = 0; i < nodes.size(); ++i) {
                            if (nodes[i] >= 0)
                                answer.entries[i].label = m_format->path(*tree, nodes[i], read);
                        }
                    }
                    finish(answer);
                },
                Qt::QueuedConnection);
        });
    }

    QPointer<EditorView> m_view;
    QString m_text;
    int m_max;
    std::function<void(const StructureAnswer &)> m_done;
    std::optional<ValuePath::Query> m_query;
    FormatPlugin *m_format = nullptr;
    std::jthread m_thread;
};

} // namespace

void answerStructure(QObject *owner, EditorView *view, const QString &query, int maxEntries, std::function<void(const StructureAnswer &)> done)
{
    auto *request = new StructureRequest(owner, view, query, maxEntries, std::move(done));
    request->start();
}

} // namespace wplus
