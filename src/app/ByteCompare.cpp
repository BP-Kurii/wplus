#include "ByteCompare.h"

#include "core/Document.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"

#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QSplitter>
#include <QThreadPool>

namespace wplus {

using Kind = ByteDiffBlock::Kind;

// All differences of both files at a glance (two columns, left and right file), the part shown
// framed; a click scrolls there.
class ByteCompare::Overview : public QWidget
{
public:
    explicit Overview(ByteCompare *owner)
        : QWidget(owner)
        , m_owner(owner)
    {
        setFixedWidth(18);
        setCursor(Qt::PointingHandCursor);
        setToolTip(ByteCompare::tr("All differences; click to go there"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const EditorTheme &theme = m_owner->m_views[0]->theme();
        painter.fillRect(rect(), theme.gutterBackground);
        const ByteDiffResult *result = m_owner->result();
        const int h = height();
        const int half = width() / 2;
        for (int side = 0; side < 2; ++side) {
            const qint64 size = std::max<qint64>(1, side == 0 ? (result ? result->leftSize : 1) : (result ? result->rightSize : 1));
            if (result) {
                for (const ByteDiffBlock &b : result->blocks) {
                    if (b.kind == Kind::Equal)
                        continue;
                    const qint64 start = side == 0 ? b.leftStart : b.rightStart;
                    const qint64 length = side == 0 ? b.leftLength : b.rightLength;
                    const int y0 = int(double(start) / double(size) * h);
                    const int y1 = std::max(y0 + 2, int(double(start + length) / double(size) * h));
                    const QColor color = b.kind == Kind::Changed ? theme.diffBar(true, side == 0)
                                         : b.movedTo >= 0       ? theme.diffCurrent
                                                                : theme.diffBar(false, b.kind == Kind::Deleted);
                    painter.fillRect(QRect(side * half + 2, y0, half - 3, y1 - y0), color);
                }
            }
            // The part shown.
            const HexView *view = m_owner->m_views[side];
            const qint64 top = view->topOffset();
            const qint64 shown = qint64(view->visibleRows()) * view->bytesPerRow();
            const int y0 = int(double(top) / double(size) * h);
            const int y1 = std::max(y0 + 3, int(double(top + shown) / double(size) * h));
            painter.setPen(QPen(theme.lineNumber, 1));
            painter.drawRect(QRect(side * half + 1, y0, half - 2, std::min(h - 1, y1) - y0));
        }
    }

    void mousePressEvent(QMouseEvent *event) override { jump(event->position().y()); }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() & Qt::LeftButton)
            jump(event->position().y());
    }

private:
    void jump(qreal y)
    {
        HexView *view = m_owner->m_views[0];
        const qint64 size = view->document()->size();
        const qint64 offset = qint64(std::clamp(y / std::max(1, height()), 0.0, 1.0) * double(size));
        view->setTopOffset(offset - qint64(view->visibleRows() / 2) * view->bytesPerRow());
    }

    ByteCompare *m_owner;
};

ByteCompare::ByteCompare(Document *left, Document *right, const EditorView *looks[2], bool aligned, QWidget *parent)
    : QWidget(parent)
    , m_documents{left, right}
    , m_aligned(aligned)
{
    setObjectName(QStringLiteral("byteCompare"));
    m_splitter = new QSplitter(Qt::Horizontal, this);
    for (int i = 0; i < 2; ++i) {
        auto *view = new HexView(m_documents[i], m_splitter);
        view->setObjectName(i == 0 ? QStringLiteral("byteCompareLeft") : QStringLiteral("byteCompareRight"));
        if (looks && looks[i]) {
            view->setTheme(looks[i]->theme());
            view->setSettings(looks[i]->settings());
            view->setZoomPercent(looks[i]->zoomPercent());
        }
        view->installEventFilter(this);
        m_views[i] = view;
        connect(view, &HexView::topRowChanged, this, [this, i] { syncScroll(i); });
        connect(view, &HexView::caretPositionChanged, this, [this, i] { mirrorCaret(i); });
    }
    m_overview = new Overview(this);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_splitter, 1);
    layout->addWidget(m_overview);
    recompare();
}

ByteCompare::~ByteCompare()
{
    if (m_stop)
        m_stop->request_stop();
}

void ByteCompare::setAligned(bool aligned)
{
    if (aligned == m_aligned)
        return;
    m_aligned = aligned;
    recompare();
}

QString ByteCompare::summary() const
{
    if (!m_result)
        return tr("Comparing...");
    QString text;
    if (m_result->identical())
        text = tr("The files are identical.");
    else
        text = tr("%n difference(s)", nullptr, m_result->differenceCount()) + QStringLiteral(", ")
               + tr("%L1 bytes differ").arg(m_result->differentBytes());
    if (!m_result->aligned)
        text += tr(" (at the same offsets)");
    if (m_result->approximate)
        text += tr(" (very different parts are shown as one block)");
    if (m_running)
        text += QStringLiteral(" …");
    return text;
}

// ---------------------------------------------------------------- comparing

void ByteCompare::recompare()
{
    if (m_running) {
        m_again = true;
        return;
    }
    m_running = true;
    const quint64 generation = ++m_generation;
    m_stop = std::make_shared<std::stop_source>();
    QPointer<ByteCompare> self(this);
    ByteDiffOptions options;
    options.align = m_aligned;
    QThreadPool::globalInstance()->start([self, generation, stop = m_stop, options, a = m_documents[0]->snapshot(),
                                          b = m_documents[1]->snapshot()] {
        const ByteDiff::Reader readLeft = [&a](qint64 offset, qint64 length) { return a.read(offset, length); };
        const ByteDiff::Reader readRight = [&b](qint64 offset, qint64 length) { return b.read(offset, length); };
        auto result = std::make_shared<ByteDiffResult>(ByteDiff::compare(readLeft, a.size(), readRight, b.size(), options,
                                                                         stop->get_token()));
        QMetaObject::invokeMethod(qApp, [self, generation, result] {
            if (!self || generation != self->m_generation)
                return;
            self->m_running = false;
            if (result->complete)
                self->apply(result);
            if (self->m_again) {
                self->m_again = false;
                self->recompare();
            }
            emit self->compared();
        });
    });
    emit compared(); // the summary shows that it is comparing
}

void ByteCompare::apply(std::shared_ptr<ByteDiffResult> result)
{
    m_result = std::move(result);
    if (m_current >= int(m_result->blocks.size()) || (m_current >= 0 && m_result->blocks[size_t(m_current)].kind == Kind::Equal))
        m_current = -1;
    updateMarks();
    syncScroll(m_active);
}

void ByteCompare::updateMarks()
{
    std::vector<HexView::DiffMark> marks[2];
    if (m_result) {
        for (int k = 0; k < int(m_result->blocks.size()); ++k) {
            const ByteDiffBlock &b = m_result->blocks[size_t(k)];
            if (b.kind == Kind::Equal)
                continue;
            const bool current = k == m_current;
            using MarkKind = HexView::DiffMark::Kind;
            const MarkKind own = b.kind == Kind::Changed ? MarkKind::Changed
                                 : b.movedTo >= 0         ? MarkKind::Moved
                                 : b.kind == Kind::Deleted ? MarkKind::Deleted
                                                           : MarkKind::Inserted;
            marks[0].push_back({b.leftStart, b.leftStart + b.leftLength, own, current});
            marks[1].push_back({b.rightStart, b.rightStart + b.rightLength, own, current});
        }
    }
    for (int i = 0; i < 2; ++i)
        m_views[i]->setDiffMarks(std::move(marks[i]));
    m_overview->update();
}

// ---------------------------------------------------------------- scrolling and caret

void ByteCompare::syncScroll(int from)
{
    if (m_syncing)
        return;
    const qint64 top = m_views[from]->topOffset();
    const qint64 target = m_result ? m_result->mapOffset(top, from == 0) : top;
    m_syncing = true;
    // Rows start at multiples of the row width: the byte that matches the top row's first one
    // is in the target's top row.
    m_views[1 - from]->setTopOffset(target);
    m_syncing = false;
    m_overview->update();
}

void ByteCompare::mirrorCaret(int from)
{
    if (m_syncing || !m_views[from]->hasFocus())
        return;
    const qint64 caret = m_views[from]->caretPosition();
    if (m_result) {
        const int block = m_result->blockAt(caret, from == 0);
        if (block >= 0 && m_result->blocks[size_t(block)].kind != Kind::Equal)
            return; // in a difference the other caret stays where it is
    }
    const qint64 target = m_result ? m_result->mapOffset(caret, from == 0) : caret;
    m_syncing = true;
    m_views[1 - from]->setSelection(target, target);
    m_syncing = false;
    syncScroll(from);
}

bool ByteCompare::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn) {
        for (int i = 0; i < 2; ++i) {
            if (watched == m_views[i] && m_active != i) {
                m_active = i;
                emit activeSideChanged();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------- differences

int ByteCompare::blockAtCaret() const
{
    if (!m_result)
        return -1;
    return m_result->blockAt(m_views[m_active]->caretPosition(), m_active == 0);
}

void ByteCompare::showDifference(int block)
{
    m_current = block;
    const ByteDiffBlock &b = m_result->blocks[size_t(block)];
    m_syncing = true;
    for (int i = 0; i < 2; ++i) {
        const qint64 start = i == 0 ? b.leftStart : b.rightStart;
        const qint64 length = i == 0 ? b.leftLength : b.rightLength;
        // The bytes of the difference selected (ready to copy), the caret at their start.
        m_views[i]->setSelection(start + length, start);
        m_shownCaret[i] = start;
        HexView *view = m_views[i];
        view->setTopOffset(start - qint64(std::max(2, view->visibleRows() / 4)) * view->bytesPerRow());
    }
    m_syncing = false;
    updateMarks();
    syncScroll(m_active);
}

bool ByteCompare::gotoDifference(int direction)
{
    if (!m_result)
        return false;
    const int count = int(m_result->blocks.size());
    int from = m_current;
    if (from < 0 || m_views[m_active]->caretPosition() != m_shownCaret[m_active]) {
        from = blockAtCaret();
        if (from < 0)
            from = direction > 0 ? -1 : count;
        else if (m_result->blocks[size_t(from)].kind != Kind::Equal && from != m_current) {
            showDifference(from);
            return true;
        }
    }
    for (int i = from + direction; i >= 0 && i < count; i += direction) {
        if (m_result->blocks[size_t(i)].kind != Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    emit message(direction > 0 ? tr("No more differences below.") : tr("No more differences above."));
    return false;
}

bool ByteCompare::gotoFirstDifference()
{
    m_current = -1;
    if (!m_result)
        return false;
    for (int i = 0; i < int(m_result->blocks.size()); ++i) {
        if (m_result->blocks[size_t(i)].kind != Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    return false;
}

bool ByteCompare::gotoLastDifference()
{
    if (!m_result)
        return false;
    for (int i = int(m_result->blocks.size()) - 1; i >= 0; --i) {
        if (m_result->blocks[size_t(i)].kind != Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    return false;
}

bool ByteCompare::copyToOtherSide(bool toRight, bool all)
{
    if (!m_result)
        return false;
    const int from = toRight ? 0 : 1;
    const Document *source = m_documents[from];
    Document *target = m_documents[1 - from];
    if (target->isReadOnly()) {
        emit message(tr("The other side is read-only."));
        return false;
    }
    qint64 sourceStart = 0;
    qint64 sourceLength = source->size();
    qint64 targetStart = 0;
    qint64 targetLength = target->size();
    if (!all) {
        int block = blockAtCaret();
        if (block < 0 || m_result->blocks[size_t(block)].kind == Kind::Equal)
            block = m_current;
        if (block < 0 || block >= int(m_result->blocks.size()) || m_result->blocks[size_t(block)].kind == Kind::Equal) {
            emit message(tr("The caret is not in a difference."));
            return false;
        }
        const ByteDiffBlock &b = m_result->blocks[size_t(block)];
        sourceStart = toRight ? b.leftStart : b.rightStart;
        sourceLength = toRight ? b.leftLength : b.rightLength;
        targetStart = toRight ? b.rightStart : b.leftStart;
        targetLength = toRight ? b.rightLength : b.leftLength;
    }
    if (sourceLength > kMaxCopy) {
        emit message(tr("More than %L1 MB cannot be copied at once.").arg(kMaxCopy >> 20));
        return false;
    }
    const QByteArray bytes = source->read(sourceStart, sourceLength);
    target->breakUndoGroup();
    target->replace(targetStart, targetLength, bytes);
    target->breakUndoGroup();
    recompare();
    return true;
}

} // namespace wplus
