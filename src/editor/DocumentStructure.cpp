#include "DocumentStructure.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "core/Yara.h"
#include "editor/JsonSchema.h"
#include "editor/XmlSchema.h"

#include <QFileInfo>
#include <QTimer>

#include <algorithm>

namespace wplus {

namespace {

bool isContainer(StructureNode::Kind kind)
{
    return kind != StructureNode::Kind::Scalar;
}

} // namespace

DocumentStructure::DocumentStructure(Document *document, QObject *parent)
    : QObject(parent)
    , m_document(document)
    , m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    m_timer->setInterval(kDelayMs);
    connect(m_timer, &QTimer::timeout, this, &DocumentStructure::start);
    connect(m_document, &Document::contentsChanged, this, &DocumentStructure::schedule);
}

DocumentStructure::~DocumentStructure()
{
    stop();
}

void DocumentStructure::setFormat(FormatPlugin *format)
{
    if (format == m_format)
        return;
    stop();
    m_format = format;
    m_tree.reset();
    m_brackets.clear();
    m_foldRegions.clear();
    m_embedded.clear();
    m_pending = false;
    if (m_format)
        start();
    emit structureChanged();
}

void DocumentStructure::analyzeNow()
{
    m_timer->stop();
    start();
}

void DocumentStructure::setSchema(std::shared_ptr<const JsonSchema::Bundle> schema)
{
    if (schema == m_schema)
        return;
    m_schema = std::move(schema);
    if (m_format) {
        m_pending = true;
        m_timer->start();
    }
}

void DocumentStructure::setXmlSchema(std::shared_ptr<const XmlSchema::Bundle> schema)
{
    if (schema == m_xmlSchema)
        return;
    m_xmlSchema = std::move(schema);
    if (m_format) {
        m_pending = true;
        m_timer->start();
    }
}

void DocumentStructure::whenReady(QObject *context, std::function<void()> ready)
{
    if (!m_pending) {
        ready();
        return;
    }
    auto connection = std::make_shared<QMetaObject::Connection>();
    *connection = connect(this, &DocumentStructure::structureChanged, context, [this, connection, ready] {
        if (m_pending)
            return; // the text changed again: wait for the next tree
        QObject::disconnect(*connection);
        ready();
    });
    analyzeNow();
    if (!m_pending) { // nothing to analyze (no format, large-file mode)
        QObject::disconnect(*connection);
        ready();
    }
}

void DocumentStructure::schedule()
{
    if (!m_format)
        return;
    m_pending = true;
    m_timer->start();
}

void DocumentStructure::stop()
{
    if (m_cancel)
        *m_cancel = true;
    if (m_thread.joinable())
        m_thread.join(); // the analyzer checks the flag often, so this is short
    m_cancel.reset();
}

void DocumentStructure::setMaxAnalyzedSize(qint64 bytes)
{
    bytes = std::clamp<qint64>(bytes, 0, kAnalyzedSizeCeiling);
    if (bytes == m_maxAnalyzedSize)
        return;
    const bool before = m_document->size() > m_maxAnalyzedSize;
    m_maxAnalyzedSize = bytes;
    if (before != (m_document->size() > m_maxAnalyzedSize))
        start(); // now analyzed, or no longer
}

void DocumentStructure::start()
{
    stop();
    if (!m_format)
        return;
    if (m_document->size() > m_maxAnalyzedSize || m_document->isIndexing()) {
        // Large-file mode: no structure. Highlighting still works line by line.
        const bool hadTree = m_tree != nullptr;
        m_tree.reset();
        m_brackets.clear();
        m_foldRegions.clear();
        m_embedded.clear();
        m_pending = false;
        if (hadTree)
            emit structureChanged();
        return;
    }
    m_pending = true;
    const quint64 generation = ++m_generation;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    m_cancel = cancel;
    const PieceTable text = m_document->snapshot();
    FormatPlugin *format = m_format;
    const QString filePath = m_document->filePath();
    // JSON and YAML: the schema's checks on the same worker, after the tree.
    const QString formatId = format->formatId();
    const auto schema = formatId == QLatin1String("json") || formatId == QLatin1String("yaml") ? m_schema : nullptr;
    const auto xmlSchema = formatId == QLatin1String("xml") ? m_xmlSchema : nullptr;
    const Encoding encoding = internalEncoding(m_document->textEncoding());
    // Embedded languages: their formats looked up here, on the GUI thread.
    QHash<QString, FormatPlugin *> embeddedFormats = embeddedFormatsOf(format, m_languageFormats);
    m_thread = std::thread([this, text, format, cancel, generation, filePath, schema, xmlSchema, encoding, formatId, embeddedFormats] {
        const QByteArray bytes = text.read(0, text.size());
        StructureTree analyzed = format->analyzeFile(bytes, filePath, *cancel);
        if (*cancel)
            return;
        std::vector<EmbeddedRange> embedded;
        if (!embeddedFormats.isEmpty())
            embedded = embedLanguages(format, bytes, filePath, embeddedFormats, analyzed, *cancel);
        if (*cancel)
            return;
        QStringList missing;
        if (xmlSchema) {
            XmlSchema::Result checked = XmlSchema::validate(*xmlSchema, analyzed, bytes,
                                                            [encoding](QByteArrayView b) { return decodeToString(b.toByteArray(), encoding); });
            analyzed.errors.insert(analyzed.errors.end(), checked.issues.begin(), checked.issues.end());
            std::stable_sort(analyzed.errors.begin(), analyzed.errors.end(),
                             [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        }
        if (formatId == QLatin1String("yara")) {
            // YARA rules: the problems of our own compiler, includes from the file's folder.
            const Yara::CompileResult compiled = Yara::compile(
                bytes, filePath.isEmpty() ? Yara::IncludeReader() : Yara::includeFromDirectory(QFileInfo(filePath).absolutePath()));
            for (const Yara::Problem &p : compiled.problems)
                analyzed.errors.push_back({p.offset, p.length, p.message,
                                           p.warning ? SyntaxError::Severity::Warning : SyntaxError::Severity::Error});
            std::stable_sort(analyzed.errors.begin(), analyzed.errors.end(),
                             [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        }
        if (schema) {
            JsonSchema::Result checked = JsonSchema::validate(*schema, analyzed, bytes, formatId == QLatin1String("yaml"),
                                                              [encoding](QByteArrayView b) { return decodeToString(b.toByteArray(), encoding); });
            missing = checked.missing;
            analyzed.errors.insert(analyzed.errors.end(), checked.issues.begin(), checked.issues.end());
            std::stable_sort(analyzed.errors.begin(), analyzed.errors.end(),
                             [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        }
        if (*cancel)
            return;
        auto tree = std::make_shared<const StructureTree>(std::move(analyzed));
        auto regions = computeFoldRegions(*tree, bytes);
        // Queued to the GUI thread; the destructor joins this thread first, so `this` is alive here.
        QMetaObject::invokeMethod(
            this, [this, tree, regions = std::move(regions), generation, missing, embedded = std::move(embedded), embeddedFormats]() mutable {
                accept(tree, std::move(regions), generation, std::move(embedded), embeddedFormats);
                if (!missing.isEmpty() && generation == m_generation)
                    emit schemaDocumentsMissing(missing);
            },
            Qt::QueuedConnection);
    });
}

void DocumentStructure::accept(std::shared_ptr<const StructureTree> tree, std::vector<FoldRegion> regions,
                               quint64 generation, std::vector<EmbeddedRange> embedded, QHash<QString, FormatPlugin *> formats)
{
    if (generation != m_generation)
        return;
    m_tree = std::move(tree);
    m_embedded = std::move(embedded);
    m_embeddedFormats = std::move(formats);
    m_foldRegions = std::move(regions);
    m_brackets.clear();
    for (const StructureNode &node : m_tree->nodes) {
        if (node.kind != StructureNode::Kind::Object && node.kind != StructureNode::Kind::Array)
            continue;
        m_brackets.emplace_back(node.start, node.depth);
        if (node.closed)
            m_brackets.emplace_back(node.end - 1, node.depth);
    }
    std::sort(m_brackets.begin(), m_brackets.end());
    m_pending = m_timer->isActive();
    emit structureChanged();
}

int DocumentStructure::lastNodeStartingAtOrBefore(qint64 offset, bool includeName) const
{
    const auto &nodes = m_tree->nodes;
    const auto effectiveStart = [includeName](const StructureNode &node) {
        return includeName && node.nameStart >= 0 ? node.nameStart : node.start;
    };
    const auto it = std::upper_bound(nodes.begin(), nodes.end(), offset,
                                     [&](qint64 value, const StructureNode &node) { return value < effectiveStart(node); });
    return int(it - nodes.begin()) - 1;
}

int DocumentStructure::containerAt(qint64 offset) const
{
    if (!m_tree)
        return -1;
    const auto &nodes = m_tree->nodes;
    for (int i = lastNodeStartingAtOrBefore(offset, false); i >= 0; i = nodes[size_t(i)].parent) {
        const StructureNode &node = nodes[size_t(i)];
        if (isContainer(node.kind) && node.start <= offset && offset < node.end)
            return i;
    }
    return -1;
}

int DocumentStructure::containerStartingAt(qint64 offset) const
{
    if (!m_tree)
        return -1;
    const auto &nodes = m_tree->nodes;
    auto it = std::lower_bound(nodes.begin(), nodes.end(), offset,
                               [](const StructureNode &node, qint64 value) { return node.start < value; });
    for (; it != nodes.end() && it->start == offset; ++it) {
        if (it->kind == StructureNode::Kind::Object || it->kind == StructureNode::Kind::Array)
            return int(it - nodes.begin());
    }
    return -1;
}

int DocumentStructure::nodeAt(qint64 offset) const
{
    if (!m_tree)
        return -1;
    const auto &nodes = m_tree->nodes;
    for (int i = lastNodeStartingAtOrBefore(offset, true); i >= 0; i = nodes[size_t(i)].parent) {
        const StructureNode &node = nodes[size_t(i)];
        const qint64 begin = node.nameStart >= 0 ? node.nameStart : node.start;
        // The caret right after a value still belongs to it (while typing it).
        const qint64 end = isContainer(node.kind) ? node.end : node.end + 1;
        if (begin <= offset && offset < end)
            return i;
    }
    return -1;
}

int DocumentStructure::bracketDepth(qint64 offset) const
{
    const auto it = std::lower_bound(m_brackets.begin(), m_brackets.end(), std::pair<qint64, int>(offset, -1));
    return it != m_brackets.end() && it->first == offset ? it->second : -1;
}

std::vector<const StyledRange *> DocumentStructure::rangesIn(qint64 start, qint64 end) const
{
    std::vector<const StyledRange *> result;
    if (!m_tree)
        return result;
    const auto &ranges = m_tree->ranges;
    // Ranges do not overlap: the first one that ends after `start`.
    auto it = std::lower_bound(ranges.begin(), ranges.end(), start,
                               [](const StyledRange &range, qint64 value) { return range.end <= value; });
    for (; it != ranges.end() && it->start < end; ++it)
        result.push_back(&*it);
    return result;
}

std::vector<const SyntaxError *> DocumentStructure::errorsIn(qint64 start, qint64 end) const
{
    std::vector<const SyntaxError *> result;
    if (!m_tree)
        return result;
    for (const SyntaxError &error : m_tree->errors) {
        if (error.offset > end)
            break;
        if (error.offset + error.length >= start)
            result.push_back(&error);
    }
    return result;
}

std::vector<FoldRegion> DocumentStructure::computeFoldRegions(const StructureTree &tree, QByteArrayView text)
{
    std::vector<qint64> newlines; // offsets of all line breaks
    for (qsizetype i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1))
        newlines.push_back(i);
    const auto lineOf = [&newlines](qint64 offset) {
        return qint64(std::lower_bound(newlines.begin(), newlines.end(), offset) - newlines.begin());
    };
    std::vector<FoldRegion> regions;
    bool lastIsRoot = false;
    for (const StructureNode &node : tree.nodes) { // document order: outer nodes come first
        if (!isContainer(node.kind) || node.end <= node.start)
            continue;
        const qint64 startLine = lineOf(node.start);
        const qint64 endLine = lineOf(node.end - 1);
        if (endLine <= startLine)
            continue;
        if (!regions.empty() && regions.back().startLine == startLine) {
            // A root without a bracket (YAML: it starts with the first key) gives way to the
            // block on its first line; folding it would hide the whole document.
            if (lastIsRoot && node.parent >= 0) {
                regions.back() = {startLine, endLine};
                lastIsRoot = false;
            }
            continue;
        }
        regions.push_back({startLine, endLine});
        lastIsRoot = node.parent < 0 && node.start < text.size() && text[node.start] != '{' && text[node.start] != '[';
    }
    // Starts are ascending, except where a node starts on the line a region started on (skipped above).
    std::stable_sort(regions.begin(), regions.end(),
                     [](const FoldRegion &a, const FoldRegion &b) { return a.startLine < b.startLine; });
    return regions;
}

const FoldRegion *DocumentStructure::foldRegionAt(qint64 line) const
{
    const auto it = std::lower_bound(m_foldRegions.begin(), m_foldRegions.end(), line,
                                     [](const FoldRegion &region, qint64 value) { return region.startLine < value; });
    return it != m_foldRegions.end() && it->startLine == line ? &*it : nullptr;
}

const FoldRegion *DocumentStructure::foldRegionContaining(qint64 line) const
{
    // Regions nest, so the innermost one is the last that starts at or before `line` and reaches it.
    auto it = std::upper_bound(m_foldRegions.begin(), m_foldRegions.end(), line,
                               [](qint64 value, const FoldRegion &region) { return value < region.startLine; });
    while (it != m_foldRegions.begin()) {
        --it;
        if (it->endLine >= line)
            return &*it;
    }
    return nullptr;
}

// ---------------------------------------------------------------- embedded languages

void DocumentStructure::setLanguageFormats(std::function<FormatPlugin *(const QString &language)> resolve)
{
    m_languageFormats = std::move(resolve);
    if (m_format && (embeddedFormatsOf(m_format, m_languageFormats).size() > 0 || !m_embedded.empty()))
        start();
}

namespace {

const EmbeddedLanguages *embeddingOf(FormatPlugin *format)
{
    return format ? static_cast<const EmbeddedLanguages *>(format->extension(kEmbeddedLanguagesExtension)) : nullptr;
}

// The text with only `parts` kept; everything else blank (line breaks stay, so offsets and lines match).
QByteArray keepOnly(QByteArrayView text, const std::vector<EmbeddedRange> &parts)
{
    QByteArray out(text.size(), ' ');
    for (qsizetype i = text.indexOf('\n'); i >= 0; i = text.indexOf('\n', i + 1))
        out[i] = '\n';
    for (qsizetype i = text.indexOf('\r'); i >= 0; i = text.indexOf('\r', i + 1))
        out[i] = '\r';
    for (const EmbeddedRange &part : parts) {
        const qint64 start = std::clamp<qint64>(part.start, 0, text.size());
        const qint64 end = std::clamp<qint64>(part.end, start, text.size());
        std::copy(text.begin() + start, text.begin() + end, out.begin() + start);
    }
    return out;
}

bool inside(const std::vector<EmbeddedRange> &parts, qint64 offset, qint64 end)
{
    const auto it = std::upper_bound(parts.begin(), parts.end(), offset, [](qint64 value, const EmbeddedRange &part) { return value < part.end; });
    return it != parts.end() && it->start <= offset && end <= it->end;
}

bool overlaps(const std::vector<EmbeddedRange> &parts, qint64 start, qint64 end)
{
    const auto it = std::upper_bound(parts.begin(), parts.end(), start, [](qint64 value, const EmbeddedRange &part) { return value < part.end; });
    return it != parts.end() && it->start < end;
}

// The nodes of both trees in document order (parents still before their children).
// The new index of every node of `nodes` and of `more` in `mapA`/`mapB`.
void mergeNodes(std::vector<StructureNode> &nodes, const std::vector<StructureNode> &more, std::vector<int> &mapA, std::vector<int> &mapB)
{
    mapA.resize(nodes.size());
    mapB.resize(more.size());
    std::vector<StructureNode> merged;
    merged.reserve(nodes.size() + more.size());
    size_t a = 0, b = 0;
    while (a < nodes.size() || b < more.size()) {
        const bool takeA = b >= more.size() || (a < nodes.size() && nodes[a].start <= more[b].start);
        if (takeA) {
            mapA[a] = int(merged.size());
            merged.push_back(nodes[a++]);
        } else {
            mapB[b] = int(merged.size());
            merged.push_back(more[b]);
            merged.back().parent = -2 - merged.back().parent; // marks a node of `more` (fixed below)
            ++b;
        }
    }
    for (StructureNode &node : merged) {
        if (node.parent <= -2) {
            const int old = -2 - node.parent;
            node.parent = old >= 0 ? mapB[size_t(old)] : -1;
        } else if (node.parent >= 0) {
            node.parent = mapA[size_t(node.parent)];
        }
    }
    nodes = std::move(merged);
}

// Joins the analysis of the parts kept in `sub` to `tree`.
void mergeTree(StructureTree &tree, StructureTree sub, const std::vector<EmbeddedRange> &parts)
{
    // The host's own multi-line ranges over these parts give way (HTML marked <script> plain).
    std::erase_if(tree.ranges, [&](const StyledRange &range) { return overlaps(parts, range.start, range.end); });
    for (const StyledRange &range : sub.ranges)
        if (overlaps(parts, range.start, range.end))
            tree.ranges.push_back(range);
    std::sort(tree.ranges.begin(), tree.ranges.end(), [](const StyledRange &x, const StyledRange &y) { return x.start < y.start; });
    // Errors inside the parts only: the blanked rest may look broken to the other language.
    for (const SyntaxError &error : sub.errors)
        if (inside(parts, error.offset, error.offset + error.length) || inside(parts, std::max<qint64>(0, error.offset - 1), error.offset))
            tree.errors.push_back(error);
    std::stable_sort(tree.errors.begin(), tree.errors.end(), [](const SyntaxError &x, const SyntaxError &y) { return x.offset < y.offset; });
    std::vector<int> mapA, mapB;
    mergeNodes(tree.nodes, sub.nodes, mapA, mapB);
    for (Symbol &symbol : tree.symbols)
        if (symbol.scope >= 0 && size_t(symbol.scope) < mapA.size())
            symbol.scope = mapA[size_t(symbol.scope)];
    for (Symbol &symbol : sub.symbols) {
        if (symbol.kind == Symbol::Kind::Word && !inside(parts, symbol.offset, symbol.offset))
            continue;
        symbol.scope = symbol.scope >= 0 && size_t(symbol.scope) < mapB.size() ? mapB[size_t(symbol.scope)] : -1;
        tree.symbols.push_back(std::move(symbol));
    }
}

} // namespace

QHash<QString, FormatPlugin *> DocumentStructure::embeddedFormatsOf(FormatPlugin *format,
                                                                   const std::function<FormatPlugin *(const QString &)> &resolve)
{
    QHash<QString, FormatPlugin *> formats;
    const EmbeddedLanguages *embedding = embeddingOf(format);
    if (!embedding || !resolve)
        return formats;
    QStringList queue = embedding->embeddedLanguages();
    while (!queue.isEmpty() && formats.size() < 32) {
        const QString language = queue.takeFirst();
        if (formats.contains(language))
            continue;
        FormatPlugin *found = resolve(language);
        if (found == format)
            found = nullptr; // never itself
        formats.insert(language, found);
        if (const EmbeddedLanguages *inner = embeddingOf(found))
            queue += inner->embeddedLanguages();
    }
    return formats;
}

std::vector<EmbeddedRange> DocumentStructure::embedLanguages(FormatPlugin *host, QByteArrayView text, const QString &filePath,
                                                             const QHash<QString, FormatPlugin *> &formats, StructureTree &tree,
                                                             const std::atomic_bool &cancelled)
{
    struct Part
    {
        qint64 start;
        qint64 end;
        QString language;
        int level;
    };
    std::vector<Part> parts;
    struct Job
    {
        std::vector<EmbeddedRange> ranges;
        int level;
    };
    const EmbeddedLanguages *hostEmbedding = embeddingOf(host);
    if (!hostEmbedding)
        return {};
    std::vector<Job> jobs{{hostEmbedding->embeddedRanges(text, cancelled), 1}};
    for (size_t j = 0; j < jobs.size() && j < 16 && !cancelled; ++j) {
        const int level = jobs[j].level;
        // The parts of each language together: one analysis per language.
        QStringList order;
        QHash<QString, std::vector<EmbeddedRange>> byLanguage;
        for (const EmbeddedRange &range : jobs[j].ranges) {
            FormatPlugin *format = formats.value(range.language);
            if (!format || range.end <= range.start)
                continue;
            parts.push_back({range.start, range.end, range.language, level});
            if (!byLanguage.contains(range.language))
                order << range.language;
            byLanguage[range.language].push_back(range);
        }
        for (const QString &language : order) {
            std::vector<EmbeddedRange> &ranges = byLanguage[language];
            std::sort(ranges.begin(), ranges.end(), [](const EmbeddedRange &a, const EmbeddedRange &b) { return a.start < b.start; });
            FormatPlugin *format = formats.value(language);
            const QByteArray kept = keepOnly(text, ranges);
            mergeTree(tree, format->analyzeFile(kept, filePath, cancelled), ranges);
            if (cancelled)
                return {};
            if (level < 3) {
                if (const EmbeddedLanguages *inner = embeddingOf(format)) {
                    std::vector<EmbeddedRange> deeper = inner->embeddedRanges(kept, cancelled);
                    std::erase_if(deeper, [&](const EmbeddedRange &r) { return !inside(ranges, r.start, r.end); });
                    if (!deeper.empty())
                        jobs.push_back({std::move(deeper), level + 1});
                }
            }
        }
    }
    // Flat: where parts nest (a script in the HTML around PHP), the inner one wins.
    std::vector<qint64> cuts;
    for (const Part &part : parts) {
        cuts.push_back(part.start);
        cuts.push_back(part.end);
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::vector<EmbeddedRange> flat;
    // Parts sorted by start; an active list swept along the cuts.
    std::vector<size_t> byStart(parts.size());
    for (size_t i = 0; i < parts.size(); ++i)
        byStart[i] = i;
    std::sort(byStart.begin(), byStart.end(), [&](size_t a, size_t b) { return parts[a].start < parts[b].start; });
    std::vector<size_t> active;
    size_t next = 0;
    for (size_t c = 0; c + 1 < cuts.size(); ++c) {
        const qint64 a = cuts[c];
        const qint64 b = cuts[c + 1];
        while (next < byStart.size() && parts[byStart[next]].start <= a)
            active.push_back(byStart[next++]);
        std::erase_if(active, [&](size_t i) { return parts[i].end <= a; });
        const Part *best = nullptr;
        for (const size_t i : active)
            if (!best || parts[i].level >= best->level)
                best = &parts[i];
        if (!best)
            continue;
        if (!flat.empty() && flat.back().end == a && flat.back().language == best->language)
            flat.back().end = b;
        else
            flat.push_back({a, b, best->language});
    }
    return flat;
}

QString DocumentStructure::pathAt(qint64 offset) const
{
    const int node = nodeAt(offset);
    if (node < 0 || !m_format)
        return {};
    return m_format->path(*m_tree, node, [this](qint64 position, qint64 length) {
        return m_document->read(position, length);
    });
}

} // namespace wplus
