#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

class QTimer;

namespace wplus {

class Document;

namespace JsonSchema {
class Bundle;
}
namespace XmlSchema {
class Bundle;
}

// Lines of an object/array (or section, element) that can be folded: the
// header line stays visible, lines up to endLine (the closing line) are hidden.
struct FoldRegion
{
    qint64 startLine = 0;
    qint64 endLine = 0;
    bool operator==(const FoldRegion &) const = default;
};

// The structure tree of one document. It is rebuilt by the format
// plugin on a worker thread shortly after the text changed; until then the
// previous tree is kept. Documents larger than kMaxAnalyzedSize get no tree
// (large-file mode); highlighting works without one.
class WPLUS_EDITOR_EXPORT DocumentStructure : public QObject
{
    Q_OBJECT

public:
    static constexpr qint64 kMaxAnalyzedSize = 8 * 1024 * 1024;
    static constexpr int kDelayMs = 200;

    explicit DocumentStructure(Document *document, QObject *parent = nullptr);
    ~DocumentStructure() override; // stops a running analysis

    void setFormat(FormatPlugin *format); // nullptr: plain text
    // Documents above this size get no tree (large-file mode); default kMaxAnalyzedSize.
    void setMaxAnalyzedSize(qint64 bytes);
    qint64 maxAnalyzedSize() const { return m_maxAnalyzedSize; }
    // The largest size the user can allow (the analysis reads the whole text into memory).
    static constexpr qint64 kAnalyzedSizeCeiling = 256 * 1024 * 1024;
    FormatPlugin *format() const { return m_format; }

    // The latest tree, or nullptr. It may be slightly outdated while typing.
    std::shared_ptr<const StructureTree> tree() const { return m_tree; }
    // True while the tree does not match the text yet.
    bool isPending() const { return m_pending; }
    // Starts the analysis without waiting for the delay (e.g. in tests).
    void analyzeNow();
    // JSON Schema: JSON and YAML trees are checked against it on the worker; its
    // issues join the tree's errors (warnings). nullptr: none. Analyzes again.
    void setSchema(std::shared_ptr<const JsonSchema::Bundle> schema);
    std::shared_ptr<const JsonSchema::Bundle> schema() const { return m_schema; }
    // XML Schema: XML trees are checked against it the same way.
    void setXmlSchema(std::shared_ptr<const XmlSchema::Bundle> schema);
    std::shared_ptr<const XmlSchema::Bundle> xmlSchema() const { return m_xmlSchema; }
    // Calls `ready` once the tree matches the text: at once, or after an analysis it starts
    // now (tools that need the current tree: structure queries, sorting keys). Nothing is
    // called once `context` is destroyed; destroy it to drop a wait.
    void whenReady(QObject *context, std::function<void()> ready);

    // The innermost object/array/section/element containing `offset`
    // (start <= offset < end), or -1.
    int containerAt(qint64 offset) const;
    // The object/array whose opening bracket is at `offset`, or -1.
    int containerStartingAt(qint64 offset) const;
    // The innermost node at `offset`, including its key, and a value's end. -1 if none.
    int nodeAt(qint64 offset) const;
    // Nesting depth of a bracket that opens or closes at `offset`, or -1.
    int bracketDepth(qint64 offset) const;
    // Multi-line ranges (e.g. code blocks) that overlap [start, end).
    std::vector<const StyledRange *> rangesIn(qint64 start, qint64 end) const;
    // Errors that touch [start, end] (missing-character errors at a position inside it count).
    std::vector<const SyntaxError *> errorsIn(qint64 start, qint64 end) const;
    // Status bar path of the node at `offset`, e.g. "$.users[3].name", or empty.
    QString pathAt(qint64 offset) const;

    // Embedded languages: how a language name is found as a format (the window's
    // lookup, also used for Markdown code fences). Without it nothing is embedded.
    void setLanguageFormats(std::function<FormatPlugin *(const QString &language)> resolve);
    // The parts of the text in another language (sorted, not overlapping) with a format of
    // their own; the analysis of each part has joined the tree.
    const std::vector<EmbeddedRange> &embedded() const { return m_embedded; }
    // The format of an embedded language, or nullptr.
    FormatPlugin *embeddedFormat(const QString &language) const { return m_embeddedFormats.value(language); }
    // Merges and flattens the embedded parts of `text` into `tree` (on the worker; also for tests).
    static std::vector<EmbeddedRange> embedLanguages(FormatPlugin *host, QByteArrayView text, const QString &filePath,
                                                     const QHash<QString, FormatPlugin *> &formats, StructureTree &tree,
                                                     const std::atomic_bool &cancelled);
    // The languages `format` may embed, and those of their formats, looked up with `resolve`.
    static QHash<QString, FormatPlugin *> embeddedFormatsOf(FormatPlugin *format,
                                                           const std::function<FormatPlugin *(const QString &)> &resolve);

    // Foldable regions, sorted by start line; at most one per start line (the outermost).
    const std::vector<FoldRegion> &foldRegions() const { return m_foldRegions; }
    // The region whose header is `line`, or nullptr.
    const FoldRegion *foldRegionAt(qint64 line) const;
    // The innermost region containing `line` (header or body), or nullptr.
    const FoldRegion *foldRegionContaining(qint64 line) const;

    // Computes the regions of `tree` for `text` (also used by tests).
    static std::vector<FoldRegion> computeFoldRegions(const StructureTree &tree, QByteArrayView text);

signals:
    void structureChanged();
    // The schema refers to documents that are not loaded yet (their URIs).
    void schemaDocumentsMissing(const QStringList &uris);

private:
    qint64 m_maxAnalyzedSize = kMaxAnalyzedSize;
    void schedule();
    void start();
    void stop();
    void accept(std::shared_ptr<const StructureTree> tree, std::vector<FoldRegion> regions, quint64 generation,
                std::vector<EmbeddedRange> embedded, QHash<QString, FormatPlugin *> formats);
    int lastNodeStartingAtOrBefore(qint64 offset, bool includeName) const;

    Document *m_document;
    FormatPlugin *m_format = nullptr;
    std::shared_ptr<const JsonSchema::Bundle> m_schema;
    std::shared_ptr<const XmlSchema::Bundle> m_xmlSchema;
    QTimer *m_timer;
    std::shared_ptr<const StructureTree> m_tree;
    std::vector<std::pair<qint64, int>> m_brackets; // offset of each bracket and its depth, sorted
    std::vector<FoldRegion> m_foldRegions;
    std::function<FormatPlugin *(const QString &)> m_languageFormats;
    std::vector<EmbeddedRange> m_embedded;
    QHash<QString, FormatPlugin *> m_embeddedFormats;
    bool m_pending = false;
    quint64 m_generation = 0;
    std::shared_ptr<std::atomic_bool> m_cancel;
    std::thread m_thread;
};

} // namespace wplus
