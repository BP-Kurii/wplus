#include "BinaryAnalysis.h"

#include "core/Document.h"
#include "core/PieceTable.h"

#include <QFileInfo>
#include <QPointer>

#include <algorithm>
#include <functional>
#include <numeric>

namespace wplus {

BinaryAnalysis::BinaryAnalysis(Document *document, QObject *parent)
    : QObject(parent)
    , m_document(document)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(400); // after typing pauses
    connect(&m_timer, &QTimer::timeout, this, &BinaryAnalysis::start);
    m_lookTimer.setSingleShot(true);
    m_lookTimer.setInterval(250); // after scrolling pauses
    connect(&m_lookTimer, &QTimer::timeout, this, &BinaryAnalysis::start);
    connect(m_document, &Document::contentsChanged, this, [this] {
        ++m_contents;
        if (active())
            m_timer.start();
    });
    connect(m_document, &Document::reset, this, [this] {
        ++m_contents;
        if (active())
            m_timer.start();
    });
}

BinaryAnalysis::~BinaryAnalysis()
{
    stop();
    if (m_editCancel)
        *m_editCancel = true;
    if (m_editThread.joinable())
        m_editThread.join();
}

void BinaryAnalysis::shutdown()
{
    m_timer.stop();
    m_lookTimer.stop();
    stop();
    if (m_editCancel)
        *m_editCancel = true;
    if (m_editThread.joinable())
        m_editThread.join();
    m_format = nullptr;
    m_running = false;
}

void BinaryAnalysis::stop()
{
    if (m_cancel)
        *m_cancel = true;
    if (m_thread.joinable())
        m_thread.join();
}

// The overlays' parts: every overlay's regions under its own top section, parents
// within the overlay, each overlay already in order.
struct BinaryAnalysis::OverlayResult
{
    std::vector<BinaryRegion> regions;
    std::vector<quint8> layers;
    std::vector<OverlayStatus> status;
    bool bigEndian = false;
};

struct BinaryAnalysis::Result
{
    std::shared_ptr<const BinaryStructure> structure;
    std::vector<quint8> layers;
    std::shared_ptr<const OverlayResult> overlays;
    qint64 from = 0;
    qint64 to = 0;
    qint64 size = 0;
    quint64 contents = 0;
    quint64 overlayVersion = 0;
};

void BinaryAnalysis::setFormat(BinaryFormat *format)
{
    if (format == m_format)
        return;
    stop();
    m_format = format;
    m_from = 0;
    m_structure.reset();
    m_segments.clear();
    m_fields.clear();
    m_sections.clear();
    m_overlayFields.clear();
    m_overlaySections.clear();
    m_layers.clear();
    ++m_generation;
    if (active())
        start();
    else
        emit changed();
}

void BinaryAnalysis::setOverlays(std::vector<Overlay> overlays)
{
    stop();
    m_overlays = std::move(overlays);
    ++m_overlayVersion;
    m_overlayCache.reset();
    m_overlayStatus.clear();
    ++m_generation;
    if (active()) {
        start();
    } else {
        m_structure.reset();
        m_segments.clear();
        m_fields.clear();
        m_sections.clear();
        m_overlayFields.clear();
        m_overlaySections.clear();
        m_layers.clear();
        emit changed();
    }
}

bool BinaryAnalysis::isOverlayRegion(int region) const
{
    return region >= 0 && size_t(region) < m_layers.size() && m_layers[size_t(region)] > 0;
}

void BinaryAnalysis::start()
{
    stop();
    if (!active())
        return;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_running = true;
    const quint64 generation = ++m_generation;
    QPointer<BinaryAnalysis> self(this);
    m_lookTimer.stop();
    // A format that splits large files piece by piece starts where the user looks.
    auto *windows = m_format ? static_cast<BinaryWindows *>(m_format->extension(kBinaryWindowsExtension)) : nullptr;
    const qint64 from = windows ? m_from : 0;
    // The overlays run again only after the document changed (not for another window).
    std::shared_ptr<const OverlayResult> cached =
        m_overlayCache && m_overlayCacheContents == m_contents ? m_overlayCache : nullptr;
    m_thread = std::thread([self, generation, format = m_format, windows, from, text = m_document->snapshot(), cancel = m_cancel,
                            overlays = m_overlays, cached, contents = m_contents, version = m_overlayVersion,
                            fileName = m_document->filePath()] {
        const auto read = [&text](qint64 offset, qint64 length) { return text.read(offset, length); };
        BinaryWindow window;
        window.to = text.size();
        if (windows) {
            window = windows->analyzeFrom(text.size(), read, *cancel, std::min(from, text.size()));
        } else if (format) {
            window.structure = format->analyze(text.size(), read, *cancel);
            window.to = text.size();
        }
        if (*cancel)
            return;
        std::shared_ptr<const OverlayResult> overlayResult = cached;
        if (!overlayResult && !overlays.empty()) {
            auto made = std::make_shared<OverlayResult>();
            for (size_t k = 0; k < overlays.size(); ++k) {
                TemplateRunOptions options = overlays[k].options;
                if (options.fileName.isEmpty())
                    options.fileName = fileName;
                const TemplateResult result = overlays[k].program->run(text.size(), read, *cancel, options);
                if (*cancel)
                    return;
                if (k == 0)
                    made->bigEndian = result.bigEndian;
                addOverlayRegions(result, overlays[k].label, overlays[k].program->fileName(), options.start, quint8(k + 1), made.get());
            }
            overlayResult = made;
        }
        auto result = std::make_shared<Result>();
        result->from = window.from;
        result->to = window.to;
        result->size = text.size();
        result->contents = contents;
        result->overlayVersion = version;
        result->overlays = overlayResult;
        if (!overlayResult || overlayResult->regions.empty()) {
            result->layers.assign(window.structure.regions.size(), 0);
            result->structure = std::make_shared<BinaryStructure>(std::move(window.structure));
        } else {
            // The format's parts and the overlays' in one list, in order of their start.
            auto merged = std::make_shared<BinaryStructure>();
            merged->byteOrder = window.structure.byteOrder;
            if (!format)
                merged->byteOrder = overlayResult->bigEndian ? BinaryStructure::ByteOrder::Big : BinaryStructure::ByteOrder::Little;
            std::vector<BinaryRegion> all = std::move(window.structure.regions);
            std::vector<quint8> layers(all.size(), 0);
            const int base = int(all.size());
            for (size_t k = 0; k < overlayResult->regions.size(); ++k) {
                BinaryRegion region = overlayResult->regions[k];
                if (region.parent >= 0)
                    region.parent += base;
                all.push_back(std::move(region));
                layers.push_back(overlayResult->layers[k]);
            }
            std::vector<int> depth(all.size(), 0);
            for (size_t k = 0; k < all.size(); ++k)
                depth[k] = all[k].parent >= 0 ? depth[size_t(all[k].parent)] + 1 : 0;
            std::vector<int> order(all.size());
            std::iota(order.begin(), order.end(), 0);
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                if (all[size_t(a)].start != all[size_t(b)].start)
                    return all[size_t(a)].start < all[size_t(b)].start;
                if (layers[size_t(a)] != layers[size_t(b)])
                    return layers[size_t(a)] < layers[size_t(b)];
                return depth[size_t(a)] < depth[size_t(b)];
            });
            std::vector<int> position(all.size());
            for (size_t k = 0; k < order.size(); ++k)
                position[size_t(order[k])] = int(k);
            merged->regions.reserve(all.size());
            result->layers.reserve(all.size());
            for (const int index : order) {
                BinaryRegion region = std::move(all[size_t(index)]);
                if (region.parent >= 0)
                    region.parent = position[size_t(region.parent)];
                merged->regions.push_back(std::move(region));
                result->layers.push_back(layers[size_t(index)]);
            }
            result->structure = merged;
        }
        // The destructor joins this thread first, so `self` cannot vanish while it runs.
        QMetaObject::invokeMethod(self, [self, result, generation] {
            if (self)
                self->accept(result, generation);
        }, Qt::QueuedConnection);
    });
}

bool BinaryAnalysis::canEditText(const QString &fieldType) const
{
    auto *editing = m_format ? static_cast<BinaryTextEditing *>(m_format->extension(kBinaryTextEditingExtension)) : nullptr;
    return editing && editing->canEditText(fieldType);
}

void BinaryAnalysis::editText(qint64 start, qint64 end, const QString &text)
{
    auto *editing = m_format ? static_cast<BinaryTextEditing *>(m_format->extension(kBinaryTextEditingExtension)) : nullptr;
    if (!editing) {
        emit textEditFailed(tr("This file's format cannot change the length of its text."));
        return;
    }
    if (m_document->isReadOnly()) {
        emit textEditFailed(tr("The file is read-only."));
        return;
    }
    if (m_editCancel)
        *m_editCancel = true;
    if (m_editThread.joinable())
        m_editThread.join();
    m_editCancel = std::make_shared<std::atomic_bool>(false);
    m_editing = true;
    QPointer<BinaryAnalysis> self(this);
    m_editThread = std::thread([self, editing, start, end, text, contents = m_contents, data = m_document->snapshot(),
                                cancel = m_editCancel] {
        std::vector<BinaryChange> changes;
        QString error;
        const bool ok = editing->textChanges(
            data.size(), [&data](qint64 offset, qint64 length) { return data.read(offset, length); }, *cancel, start, end, text,
            &changes, &error);
        if (*cancel)
            return;
        // The destructor joins this thread first, so `self` cannot vanish while it runs.
        QMetaObject::invokeMethod(self, [self, ok, changes = std::move(changes), error, contents, start] {
            if (!self)
                return;
            self->m_editing = false;
            if (!ok) {
                emit self->textEditFailed(error);
                return;
            }
            if (contents != self->m_contents) {
                emit self->textEditFailed(tr("The file changed in the meantime; the text was not written."));
                return;
            }
            if (self->m_document->isReadOnly()) {
                emit self->textEditFailed(tr("The file is read-only."));
                return;
            }
            // From the end backwards, so the offsets of the others stay right; one undo step.
            qint64 fieldEnd = start;
            self->m_document->breakUndoGroup();
            self->m_document->beginCompoundEdit();
            for (const BinaryChange &change : changes) {
                self->m_document->replace(change.start, change.end - change.start, change.bytes);
                if (change.start == start)
                    fieldEnd = start + change.bytes.size();
            }
            self->m_document->endCompoundEdit();
            self->m_document->breakUndoGroup();
            // The size fields lie before the field: they do not move it.
            emit self->textEdited(start, fieldEnd);
        }, Qt::QueuedConnection);
    });
}

void BinaryAnalysis::show(qint64 start, qint64 end)
{
    if (!isWindowed() || m_running)
        return;
    if (start >= m_windowFrom && end <= m_windowTo)
        return;
    const qint64 width = std::max<qint64>(1, m_windowTo - m_windowFrom);
    // Some room on the side the user came from, so scrolling back a little stays inside.
    const qint64 from = start < m_windowFrom ? std::max<qint64>(0, end - width * 3 / 4) : std::max<qint64>(0, start - width / 8);
    if (from == m_from && m_lookTimer.isActive())
        return;
    m_from = from;
    m_lookTimer.start();
}

// One overlay's parts: a top section `label` holding the template's nodes.
void BinaryAnalysis::addOverlayRegions(const TemplateResult &result, const QString &label, const QString &file, qint64 start,
                                       quint8 layer, OverlayResult *out)
{
    OverlayStatus status;
    status.label = label;
    status.error = result.error;
    status.errorFile = result.errorFile;
    status.errorLine = result.errorLine;
    status.output = result.output;
    status.complete = result.complete;
    status.parts = result.nodes.size();
    out->status.push_back(status);

    qint64 first = start;
    qint64 last = start;
    for (const TemplateNode &node : result.nodes) {
        first = std::min(first, node.start);
        last = std::max(last, node.end);
    }
    const int root = int(out->regions.size());
    BinaryRegion top;
    top.name = label;
    top.start = first;
    top.end = std::max(last, first + 1);
    top.category = BinaryCategory::Other;
    top.details.emplace_back(tr("Template"), QFileInfo(file).fileName());
    if (!result.error.isEmpty())
        top.details.emplace_back(tr("Error"),
                                 result.errorLine > 0 ? tr("Line %1: %2").arg(result.errorLine).arg(result.error) : result.error);
    else if (!result.complete)
        top.details.emplace_back(tr("Stopped"), tr("after %1 parts").arg(result.nodes.size()));
    for (qsizetype k = 0; k < std::min<qsizetype>(result.output.size(), 20); ++k)
        top.details.emplace_back(k == 0 ? tr("Output") : QString(), result.output.at(k));
    out->regions.push_back(std::move(top));
    out->layers.push_back(layer);
    for (const TemplateNode &node : result.nodes) {
        BinaryRegion region;
        region.start = node.start;
        region.end = node.end;
        region.name = node.name;
        region.field = node.field;
        region.type = node.type;
        region.value = node.value;
        region.category = BinaryCategory::Data;
        region.parent = node.parent >= 0 ? root + 1 + node.parent : root;
        if (!node.comment.isEmpty())
            region.details.emplace_back(tr("Comment"), node.comment);
        if (!node.comment.isEmpty() && !node.typeName.isEmpty())
            region.details.emplace_back(tr("Type"), node.typeName);
        out->regions.push_back(std::move(region));
        out->layers.push_back(layer);
    }
}

void BinaryAnalysis::accept(std::shared_ptr<const Result> result, quint64 generation)
{
    if (generation != m_generation)
        return;
    m_running = false;
    m_windowFrom = result->from;
    m_windowTo = result->to;
    m_analyzedSize = result->size;
    m_structure = result->structure;
    m_layers = result->layers;
    if (result->overlays && result->overlayVersion == m_overlayVersion) {
        m_overlayCache = result->overlays;
        m_overlayCacheContents = result->contents;
        m_overlayStatus = result->overlays->status;
    }
    const auto &regions = m_structure->regions;
    auto layer = [&](int i) { return size_t(i) < m_layers.size() ? m_layers[size_t(i)] : quint8(0); };

    // Fields and sections, by start (regions are in that order); the overlays' apart.
    m_fields.clear();
    m_sections.clear();
    m_overlayFields.clear();
    m_overlaySections.clear();
    for (int i = 0; i < int(regions.size()); ++i) {
        const BinaryRegion &region = regions[size_t(i)];
        if (region.end <= region.start)
            continue;
        const bool overlay = layer(i) > 0;
        if (region.field)
            (overlay ? m_overlayFields : m_fields).push_back(i);
        else
            (overlay ? m_overlaySections : m_sections).push_back(i);
    }

    // Segments: each section paints its bytes, its child sections paint over it.
    std::vector<std::vector<int>> children(regions.size());
    std::vector<int> roots;
    std::vector<int> overlayRoots;
    for (int i = 0; i < int(regions.size()); ++i) {
        const BinaryRegion &region = regions[size_t(i)];
        if (region.field || region.end <= region.start)
            continue;
        int parent = region.parent;
        while (parent >= 0 && regions[size_t(parent)].field)
            parent = regions[size_t(parent)].parent;
        (parent >= 0 ? children[size_t(parent)] : layer(i) > 0 ? overlayRoots : roots).push_back(i);
    }
    std::vector<Segment> painted;
    std::function<void(const std::vector<int> &)> paint = [&](const std::vector<int> &sections) {
        for (size_t k = 0; k < sections.size(); ++k) {
            const BinaryRegion &section = regions[size_t(sections[k])];
            qint64 at = section.start;
            for (const int child : children[size_t(sections[k])]) {
                const BinaryRegion &inner = regions[size_t(child)];
                if (inner.start > at)
                    painted.push_back({at, std::min(inner.start, section.end), section.category, k % 2 == 1});
                at = std::max(at, inner.end);
            }
            paint(children[size_t(sections[k])]);
            if (at < section.end)
                painted.push_back({at, section.end, section.category, k % 2 == 1});
        }
    };
    paint(roots);
    m_segments = std::move(painted);
    painted.clear();
    if (!overlayRoots.empty()) {
        // The overlays paint over the format's parts.
        paint(overlayRoots);
        std::sort(painted.begin(), painted.end(), [](const Segment &a, const Segment &b) { return a.start < b.start; });
        std::vector<std::pair<qint64, qint64>> covered;
        for (const Segment &segment : painted) {
            if (!covered.empty() && segment.start <= covered.back().second)
                covered.back().second = std::max(covered.back().second, segment.end);
            else
                covered.emplace_back(segment.start, segment.end);
        }
        std::vector<Segment> kept;
        for (const Segment &segment : m_segments) {
            qint64 at = segment.start;
            auto it = std::upper_bound(covered.begin(), covered.end(), at,
                                       [](qint64 value, const std::pair<qint64, qint64> &range) { return value < range.first; });
            if (it != covered.begin())
                --it;
            for (; it != covered.end() && it->first < segment.end && at < segment.end; ++it) {
                if (it->second <= at)
                    continue;
                if (it->first > at)
                    kept.push_back({at, it->first, segment.category, segment.alternate});
                at = std::max(at, it->second);
            }
            if (at < segment.end)
                kept.push_back({at, segment.end, segment.category, segment.alternate});
        }
        m_segments = std::move(kept);
        // Overlays that overlap each other: the later one wins where they meet.
        std::vector<Segment> overlay;
        for (const Segment &segment : painted) {
            if (!overlay.empty() && segment.start < overlay.back().end)
                overlay.back().end = segment.start;
            overlay.push_back(segment);
        }
        for (const Segment &segment : overlay)
            if (segment.end > segment.start)
                m_segments.push_back(segment);
    }
    std::sort(m_segments.begin(), m_segments.end(), [](const Segment &a, const Segment &b) { return a.start < b.start; });
    emit changed();
}

std::vector<BinaryAnalysis::Segment> BinaryAnalysis::segmentsIn(qint64 start, qint64 end) const
{
    std::vector<Segment> result;
    auto it = std::upper_bound(m_segments.begin(), m_segments.end(), start,
                               [](qint64 value, const Segment &segment) { return value < segment.start; });
    if (it != m_segments.begin())
        --it;
    for (; it != m_segments.end() && it->start < end; ++it) {
        if (it->end > start)
            result.push_back(*it);
    }
    return result;
}

int BinaryAnalysis::fieldIn(const std::vector<BinaryRegion> &regions, const std::vector<int> &fields, qint64 offset)
{
    auto it = std::upper_bound(fields.begin(), fields.end(), offset,
                               [&](qint64 value, int field) { return value < regions[size_t(field)].start; });
    // Look back a little: fields may nest (an entry and its value).
    int best = -1;
    for (int steps = 0; it != fields.begin() && steps < 64; ++steps) {
        --it;
        const BinaryRegion &field = regions[size_t(*it)];
        if (offset >= field.start && offset < field.end
            && (best < 0 || field.end - field.start < regions[size_t(best)].end - regions[size_t(best)].start))
            best = *it;
    }
    return best;
}

int BinaryAnalysis::fieldAt(qint64 offset) const
{
    if (!m_structure)
        return -1;
    // An applied structure wins over the format.
    const int overlay = fieldIn(m_structure->regions, m_overlayFields, offset);
    return overlay >= 0 ? overlay : fieldIn(m_structure->regions, m_fields, offset);
}

int BinaryAnalysis::sectionIn(const std::vector<BinaryRegion> &regions, const std::vector<int> &sections, qint64 offset)
{
    // The last section starting at or before the offset that contains it, or one of its
    // ancestors; else one of the sections a little before (siblings that end later).
    const auto it = std::upper_bound(sections.begin(), sections.end(), offset,
                                     [&](qint64 value, int section) { return value < regions[size_t(section)].start; });
    if (it == sections.begin())
        return -1;
    for (int i = *(it - 1); i >= 0; i = regions[size_t(i)].parent) {
        const BinaryRegion &region = regions[size_t(i)];
        if (!region.field && offset >= region.start && offset < region.end)
            return i;
    }
    int steps = 0;
    for (auto k = it; k != sections.begin() && steps < 64; ++steps) {
        --k;
        const BinaryRegion &region = regions[size_t(*k)];
        if (offset >= region.start && offset < region.end)
            return *k;
    }
    return -1;
}

int BinaryAnalysis::sectionAt(qint64 offset) const
{
    if (!m_structure)
        return -1;
    const int overlay = sectionIn(m_structure->regions, m_overlaySections, offset);
    return overlay >= 0 ? overlay : sectionIn(m_structure->regions, m_sections, offset);
}

BinaryCategory BinaryAnalysis::categoryOf(int region) const
{
    if (!m_structure || region < 0)
        return BinaryCategory::Other;
    const auto &regions = m_structure->regions;
    for (int i = region; i >= 0; i = regions[size_t(i)].parent) {
        if (!regions[size_t(i)].field)
            return regions[size_t(i)].category;
    }
    return regions[size_t(region)].category;
}

QString BinaryAnalysis::describe(qint64 offset) const
{
    if (!m_structure)
        return {};
    const auto &regions = m_structure->regions;
    const int field = fieldAt(offset);
    int region = field >= 0 ? field : sectionAt(offset);
    if (region < 0)
        return {};
    QStringList names;
    for (int i = region; i >= 0; i = regions[size_t(i)].parent)
        names.prepend(regions[size_t(i)].name);
    QString text = names.join(QStringLiteral(" › "));
    if (field >= 0) {
        const BinaryRegion &value = regions[size_t(field)];
        if (!value.value.isEmpty())
            text += QStringLiteral(" = ") + value.value;
        if (!value.type.isEmpty())
            text += QStringLiteral(" (") + value.type + QLatin1Char(')');
    }
    return text;
}

} // namespace wplus
