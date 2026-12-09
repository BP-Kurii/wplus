#include "ComparePage.h"

#include "ByteCompare.h"

#include "core/Document.h"
#include "core/Reformat.h"
#include "core/LineDecoder.h"
#include "editor/DiffDecorations.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"
#include "imageview/ImageService.h"

#include <QApplication>
#include <QCheckBox>
#include <QFileSystemWatcher>
#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTabBar>
#include <QThreadPool>
#include <QVBoxLayout>

namespace wplus {

namespace {

// Bytes of a line without its line ending.
QByteArray lineBytes(const Document *document, qint64 line)
{
    if (!document || line < 0 || line >= document->lineCount())
        return {};
    const qint64 start = document->lineStart(line);
    const qint64 end = line + 1 < document->lineCount() ? document->lineStart(line + 1) : document->size();
    QByteArray bytes = document->read(start, std::min<qint64>(end - start, TextDiff::kMaxLineCompare + 2));
    if (bytes.endsWith('\n'))
        bytes.chop(1);
    if (bytes.endsWith('\r'))
        bytes.chop(1);
    return bytes;
}

} // namespace

ComparePage::ComparePage(Side left, Side right, std::function<void(EditorView *)> prepare, QWidget *parent)
    : QWidget(parent)
    , m_summary(new QLabel(this))
    , m_splitter(new QSplitter(Qt::Horizontal, this))
    , m_follow(new QCheckBox(tr("&Follow changes of the file"), this))
{
    setObjectName(QStringLiteral("comparePage"));
    m_sides[0] = left;
    m_sides[1] = right;
    m_base[0] = left;
    m_base[1] = right;
    m_prepare = std::move(prepare);
    m_summary->setObjectName(QStringLiteral("compareSummary"));
    m_summary->setAlignment(Qt::AlignCenter);
    for (int i = 0; i < 2; ++i) {
        auto *side = new QWidget(m_splitter);
        m_sideLayouts[i] = new QVBoxLayout(side);
        m_sideLayouts[i]->setContentsMargins(0, 0, 0, 0);
        m_sideLayouts[i]->setSpacing(0);
        m_titles[i] = new QLabel(side);
        m_titles[i]->setContentsMargins(6, 3, 6, 3);
        m_titles[i]->setTextFormat(Qt::PlainText);
        m_sideLayouts[i]->addWidget(m_titles[i]);
        createView(i);
        m_formatPlugins[i] = m_views[i]->format();
        watchDocument(i, m_sides[i].document, m_sides[i].owned);
    }
    m_formattedBox = new QCheckBox(tr("Compare &formatted"), this);
    m_formattedBox->setObjectName(QStringLiteral("compareFormatted"));
    m_formattedBox->setToolTip(tr("Shows both sides indented (JSON, XML), so changed values stand out regardless of the "
                                  "formatting; the sides are read-only then"));
    m_sortKeysBox = new QCheckBox(tr("Ignore the &order of keys"), this);
    m_sortKeysBox->setObjectName(QStringLiteral("compareSortKeys"));
    connect(m_formattedBox, &QCheckBox::toggled, this, [this](bool on) { setFormatted(on, m_sortKeys); });
    connect(m_sortKeysBox, &QCheckBox::toggled, this, [this](bool on) { setFormatted(m_formatted, on); });
    m_bytesBox = new QCheckBox(tr("Compare &bytes"), this);
    m_bytesBox->setObjectName(QStringLiteral("compareBytes"));
    m_bytesBox->setToolTip(tr("Compares byte by byte in hex views (binary files)"));
    connect(m_bytesBox, &QCheckBox::toggled, this, &ComparePage::setByteMode);
    m_alignBox = new QCheckBox(tr("Find &inserted bytes"), this);
    m_alignBox->setObjectName(QStringLiteral("alignBytes"));
    m_alignBox->setToolTip(tr("Finds bytes inserted or removed on one side, so the rest of the file is not a difference; "
                              "off: compares at the same offsets"));
    m_alignBox->setChecked(m_alignBytes);
    m_alignBox->setVisible(false);
    connect(m_alignBox, &QCheckBox::toggled, this, &ComparePage::setAlignBytes);
    m_reformatTimer.setSingleShot(true);
    m_reformatTimer.setInterval(kRecompareDelayMs);
    connect(&m_reformatTimer, &QTimer::timeout, this, &ComparePage::showCurrent);
    m_follow->setObjectName(QStringLiteral("followChanges"));
    m_follow->setToolTip(tr("Loads the file again and compares whenever another program changes it"));
    m_follow->setVisible(followSide() >= 0);
    connect(m_follow, &QCheckBox::toggled, this, &ComparePage::setFollowChanges);
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(300);
    connect(&m_reloadTimer, &QTimer::timeout, this, &ComparePage::reloadFollowed);
    // Comparing with the file on disk: decide in one click.
    m_decision = new QWidget(this);
    auto *decisionLayout = new QHBoxLayout(m_decision);
    decisionLayout->setContentsMargins(0, 0, 0, 0);
    auto *takeAll = new QPushButton(tr("&Take All"), m_decision);
    m_takeAll = takeAll;
    takeAll->setObjectName(QStringLiteral("takeAllButton"));
    takeAll->setToolTip(tr("Takes the version on disk over into your document (can be undone)"));
    auto *discard = new QPushButton(tr("&Discard"), m_decision);
    m_discard = discard;
    discard->setObjectName(QStringLiteral("discardButton"));
    discard->setToolTip(tr("Discards the changes on disk and keeps your version"));
    auto *close = new QPushButton(tr("&Close Comparison"), m_decision);
    close->setObjectName(QStringLiteral("closeComparisonButton"));
    decisionLayout->addWidget(takeAll);
    decisionLayout->addWidget(discard);
    decisionLayout->addWidget(close);
    m_decision->setVisible(followSide() >= 0);
    connect(takeAll, &QPushButton::clicked, this, [this] {
        if (m_proposalSide >= 0) {
            if (copyToOtherSide(m_proposalSide == 0, true))
                emit proposalDecided(true);
            return;
        }
        const int disk = followSide();
        if (disk >= 0 && copyToOtherSide(disk == 0, true))
            emit decided(true);
    });
    connect(discard, &QPushButton::clicked, this, [this] {
        if (m_proposalSide >= 0)
            emit proposalDecided(false);
        else
            emit decided(false);
    });
    connect(close, &QPushButton::clicked, this, &ComparePage::closeWanted);
    auto *top = new QHBoxLayout;
    top->setContentsMargins(6, 2, 6, 2);
    top->addWidget(m_follow);
    top->addWidget(m_formattedBox);
    top->addWidget(m_sortKeysBox);
    top->addWidget(m_bytesBox);
    top->addWidget(m_alignBox);
    top->addWidget(m_summary, 1); // takes the free room, centered: never cut off
    top->addWidget(m_decision);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(top);
    layout->addWidget(m_splitter, 1);

    m_recompareTimer.setSingleShot(true);
    m_recompareTimer.setInterval(kRecompareDelayMs);
    connect(&m_recompareTimer, &QTimer::timeout, this, &ComparePage::recompare);
    m_formattedBox->setVisible(canFormat());
    m_sortKeysBox->setVisible(false);
    updateHeader();
    recompare();
}

ComparePage::~ComparePage()
{
    if (m_stop)
        m_stop->request_stop();
    delete m_bytes; // its views refer to the documents
    // The editors refer to the documents: delete them first, then the documents of this page.
    delete m_views[0];
    delete m_views[1];
    qDeleteAll(m_formattedDocs);
    if (m_parts.empty()) {
        for (const Side &side : m_base) {
            if (side.owned)
                delete side.document;
        }
        return;
    }
    for (const PartPair &part : m_parts) {
        if (part.leftOwned)
            delete part.left;
        if (part.rightOwned)
            delete part.right;
    }
}

void ComparePage::createView(int i)
{
    m_views[i] = new EditorView(m_sides[i].document, m_sideLayouts[i]->parentWidget());
    if (m_prepare)
        m_prepare(m_views[i]);
    // Both sides line by line: no wrapping, no rendered (taller) rows.
    EditorSettings settings = m_views[i]->settings();
    settings.wrapMode = WrapMode::Off;
    settings.autoFormat = false;
    m_views[i]->setSettings(settings);
    m_views[i]->installEventFilter(this);
    m_sideLayouts[i]->addWidget(m_views[i], 1);
    connect(m_views[i], &EditorView::viewportChanged, this, [this, i] { syncScroll(i); });
    connect(m_views[i]->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this, i](int value) {
        if (!m_syncing && m_views[1 - i])
            m_views[1 - i]->horizontalScrollBar()->setValue(value);
    });
    connect(m_views[i], &EditorView::caretPositionChanged, this, [this, i] { mirrorCaret(i); });
}

void ComparePage::watchDocument(int i, Document *document, bool owned)
{
    Q_UNUSED(i);
    // Formatted: the copy follows an edit of the document.
    connect(document, &Document::contentsChanged, this, [this, document] {
        if (m_formatted && (document == m_base[0].document || document == m_base[1].document))
            m_reformatTimer.start();
    });
    // Only the pair shown is compared again after an edit.
    connect(document, &Document::contentsChanged, this, [this, document] {
        if (document == m_sides[0].document || document == m_sides[1].document)
            m_recompareTimer.start();
    });
    connect(document, &Document::reset, this, [this, document] {
        if (document == m_sides[0].document || document == m_sides[1].document)
            m_recompareTimer.start();
    });
    connect(document, &Document::modificationChanged, this, &ComparePage::updateHeader);
    connect(document, &Document::indexingFinished, this, [this, document] {
        if (document == m_sides[0].document || document == m_sides[1].document)
            recompare();
    });
    if (!owned)
        connect(document, &QObject::destroyed, this, &ComparePage::closeRequested);
}

void ComparePage::setParts(std::vector<PartPair> parts, std::function<void(EditorView *, const QString &)> formatView)
{
    if (m_partBar || parts.empty())
        return;
    // The first pair is the one shown since the start.
    parts[0].left = m_sides[0].document;
    parts[0].right = m_sides[1].document;
    parts[0].leftOwned = m_sides[0].owned;
    parts[0].rightOwned = m_sides[1].owned;
    m_parts = std::move(parts);
    m_formatView = std::move(formatView);
    for (size_t k = 1; k < m_parts.size(); ++k) {
        watchDocument(0, m_parts[k].left, m_parts[k].leftOwned);
        watchDocument(1, m_parts[k].right, m_parts[k].rightOwned);
    }
    m_partBar = new QTabBar(this);
    m_partBar->setObjectName(QStringLiteral("compareParts"));
    m_partBar->setDocumentMode(true);
    m_partBar->setExpanding(false);
    m_partBar->setDrawBase(false);
    for (const PartPair &part : m_parts)
        m_partBar->addTab(part.title);
    static_cast<QVBoxLayout *>(layout())->insertWidget(1, m_partBar);
    connect(m_partBar, &QTabBar::currentChanged, this, &ComparePage::showPart);
}

int ComparePage::currentPart() const
{
    return m_partBar ? m_partBar->currentIndex() : 0;
}

void ComparePage::setCurrentPart(int index)
{
    if (m_partBar)
        m_partBar->setCurrentIndex(index);
}

void ComparePage::showPart(int index)
{
    if (index < 0 || index >= int(m_parts.size()))
        return;
    const PartPair &part = m_parts[size_t(index)];
    m_base[0].document = part.left;
    m_base[1].document = part.right;
    m_base[0].owned = part.leftOwned;
    m_base[1].owned = part.rightOwned;
    m_partFormat = part.format;
    showCurrent();
    m_formattedBox->setVisible(canFormat());
}

QString ComparePage::formatIdOf(int side) const
{
    if (m_partBar)
        return m_partFormat.isEmpty() && currentPart() == 0 && m_formatPlugins[side] ? m_formatPlugins[side]->formatId() : m_partFormat;
    return m_formatPlugins[side] ? m_formatPlugins[side]->formatId() : QString();
}

void ComparePage::takeFormats()
{
    if (!m_formatted)
        for (int i = 0; i < 2; ++i)
            m_formatPlugins[i] = m_views[i]->format();
    m_formattedBox->setVisible(canFormat());
}

bool ComparePage::canFormat() const
{
    return Reformat::supports(formatIdOf(0)) || Reformat::supports(formatIdOf(1));
}

void ComparePage::setFormatted(bool on, bool sortKeys)
{
    if (on == m_formatted && sortKeys == m_sortKeys)
        return;
    m_formatted = on;
    m_sortKeys = sortKeys;
    {
        const QSignalBlocker blockFormatted(m_formattedBox);
        const QSignalBlocker blockSort(m_sortKeysBox);
        m_formattedBox->setChecked(on);
        m_sortKeysBox->setChecked(sortKeys);
    }
    m_sortKeysBox->setVisible(on && (formatIdOf(0) == QLatin1String("json") || formatIdOf(1) == QLatin1String("json")));
    showCurrent();
}

void ComparePage::showCurrent()
{
    m_reformatTimer.stop();
    if (m_stop)
        m_stop->request_stop();
    ++m_generation; // a comparison still running belongs to the other pair
    m_running = false;
    m_result.reset();
    m_current = -1;
    const bool hadFocus = m_views[m_active] && m_views[m_active]->hasFocus();
    for (int i = 0; i < 2; ++i) {
        m_decorations[i].reset();
        delete m_views[i];
        m_views[i] = nullptr;
    }
    std::vector<Document *> oldCopies = std::move(m_formattedDocs); // deleted after the new editors
    m_formattedDocs.clear();
    QStringList problems;
    for (int i = 0; i < 2; ++i) {
        const QString title = m_sides[i].title;
        m_sides[i] = m_base[i];
        m_sides[i].title = title;
        const QString format = formatIdOf(i);
        if (!m_formatted || !Reformat::supports(format))
            continue;
        Document *base = m_base[i].document;
        Reformat::Options options;
        options.newline = base->lineEnding() == Document::LineEnding::CRLF ? QByteArray("\r\n") : QByteArray("\n");
        options.sortKeys = m_sortKeys;
        const Reformat::Result formatted = Reformat::byFormat(format, base->read(0, base->size()), options);
        if (!formatted.ok) {
            problems << QStringLiteral("%1: %2").arg(title, formatted.error);
            continue;
        }
        auto *copy = new Document;
        copy->setUntitledName(base->displayName());
        copy->insert(0, formatted.text);
        copy->breakUndoGroup();
        copy->markUnmodified();
        copy->setWriteProtected(true);
        m_formattedDocs.push_back(copy);
        m_sides[i].document = copy;
        m_sides[i].owned = false; // m_formattedDocs owns it
    }
    for (int i = 0; i < 2; ++i) {
        createView(i);
        const QString format = formatIdOf(i);
        if (m_formatView)
            m_formatView(m_views[i], format);
        else if (m_formatPlugins[i])
            m_views[i]->setFormat(m_formatPlugins[i]);
    }
    if (m_bytes)
        createByteCompare(); // the documents shown changed
    qDeleteAll(oldCopies);
    if (!problems.isEmpty())
        emit message(tr("Shown unformatted: %1").arg(problems.join(QStringLiteral("; "))));
    if (hadFocus)
        m_views[m_active]->setFocus();
    updateHeader();
    recompare();
    emit activeViewChanged(); // the window follows the new editors
}

bool ComparePage::owns(const Document *document) const
{
    return (m_base[0].owned && m_base[0].document == document) || (m_base[1].owned && m_base[1].document == document);
}

QString ComparePage::title() const
{
    return QStringLiteral("%1 ↔ %2").arg(m_sides[0].title, m_sides[1].title);
}

QString ComparePage::toolTip() const
{
    const auto where = [](const Side &side) {
        return side.document->filePath().isEmpty() ? side.title : QDir::toNativeSeparators(side.document->filePath());
    };
    return where(m_base[0]) + QLatin1Char('\n') + where(m_base[1]);
}

void ComparePage::setProposal(int side)
{
    m_proposalSide = side;
    m_decision->setVisible(side >= 0 || followSide() >= 0);
    if (side < 0)
        return;
    m_takeAll->setToolTip(tr("Takes all of the proposal over into your document (can be undone)"));
    m_discard->setToolTip(tr("Closes the comparison; what you took over so far stays"));
    m_titles[side]->setToolTip(tr("A working copy: change it here before you take it over"));
}

int ComparePage::followSide() const
{
    for (int i = 0; i < 2; ++i) {
        if (m_base[i].owned && !m_base[i].document->filePath().isEmpty())
            return i;
    }
    return -1;
}

bool ComparePage::followsChanges() const
{
    return m_watcher != nullptr;
}

void ComparePage::setFollowChanges(bool on)
{
    const int side = followSide();
    if (side < 0 || on == followsChanges())
        return;
    m_follow->setChecked(on);
    if (!on) {
        delete m_watcher;
        m_watcher = nullptr;
        return;
    }
    m_watcher = new QFileSystemWatcher({m_base[side].document->filePath()}, this);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, &m_reloadTimer, qOverload<>(&QTimer::start));
    reloadFollowed(); // it may have changed since
}

void ComparePage::reloadFollowed()
{
    const int side = followSide();
    if (side < 0 || !m_watcher)
        return;
    Document *document = m_base[side].document;
    // Programs that replace the file make the watcher forget it.
    if (!m_watcher->files().contains(document->filePath()))
        m_watcher->addPath(document->filePath());
    if (document->diskChange() == Document::DiskChange::None)
        return;
    QString error;
    if (!document->reload(&error))
        emit message(tr("%1 could not be loaded again: %2").arg(m_sides[side].title, error));
}

void ComparePage::setOptions(const DiffOptions &options)
{
    if (options == m_options)
        return;
    m_options = options;
    recompare();
}

void ComparePage::updateHeader()
{
    for (int i = 0; i < 2; ++i)
        m_titles[i]->setText(m_sides[i].title + (m_sides[i].document->isModified() ? QStringLiteral(" *") : QString()));
    if (m_bytes) {
        m_summary->setText(m_bytes->summary());
        return;
    }
    if (m_image) {
        const ImageCompareView::Stats stats = m_image->stats();
        QString text;
        if (!m_imageError.isEmpty())
            text = m_imageError;
        else if (stats.different == 0)
            text = tr("The pictures are identical (%1 × %2).").arg(stats.left.width()).arg(stats.left.height());
        else
            text = tr("%L1 of %L2 pixels differ (%3 %), by up to %4")
                       .arg(stats.different)
                       .arg(stats.total)
                       .arg(QLocale().toString(100.0 * double(stats.different) / double(std::max<qint64>(1, stats.total)), 'f', 2))
                       .arg(stats.largest);
        if (m_imageError.isEmpty() && stats.left != stats.right)
            text += tr("; sizes %1 × %2 and %3 × %4")
                        .arg(stats.left.width())
                        .arg(stats.left.height())
                        .arg(stats.right.width())
                        .arg(stats.right.height());
        m_summary->setText(text);
        return;
    }
    QString summary;
    if (!m_result)
        summary = tr("Comparing...");
    else if (m_result->identical())
        summary = tr("The texts are identical.");
    else
        summary = tr("%n difference(s)", nullptr, m_result->differenceCount())
                  + (m_result->approximate ? tr(" (very different parts are shown as one block)") : QString());
    if (m_result && m_running)
        summary += QStringLiteral(" …");
    m_summary->setText(summary);
}

// ---------------------------------------------------------------- comparing

void ComparePage::recompare()
{
    m_recompareTimer.stop();
    if (m_image) {
        refreshImages();
        return;
    }
    if (m_bytes) {
        m_bytes->recompare();
        return;
    }
    if (m_running) {
        m_again = true;
        return;
    }
    const Document *left = m_sides[0].document;
    const Document *right = m_sides[1].document;
    if (left->isIndexing() || right->isIndexing()) {
        m_summary->setText(tr("Waiting until the files are indexed..."));
        return; // indexingFinished() starts it
    }
    m_running = true;
    const quint64 generation = ++m_generation;
    m_stop = std::make_shared<std::stop_source>();
    updateHeader();
    QPointer<ComparePage> self(this);
    QThreadPool::globalInstance()->start([self, generation, stop = m_stop, options = m_options, a = left->snapshot(),
                                          b = right->snapshot()] {
        auto result = std::make_shared<DiffResult>(TextDiff::compare(a, b, options, stop->get_token()));
        QMetaObject::invokeMethod(qApp, [self, generation, result] {
            if (!self || generation != self->m_generation)
                return;
            self->m_running = false;
            if (result->complete)
                self->apply(result);
            else
                emit self->message(tr("The files are too large to compare (more than %L1 lines).").arg(TextDiff::kMaxLines));
            if (self->m_again) {
                self->m_again = false;
                self->recompare();
            }
            self->updateHeader();
        });
    });
}

void ComparePage::apply(std::shared_ptr<DiffResult> result)
{
    m_result = std::move(result);
    if (m_current >= int(m_result->blocks.size()) || (m_current >= 0 && m_result->blocks[size_t(m_current)].kind == DiffBlock::Kind::Equal))
        m_current = -1;
    for (int i = 0; i < 2; ++i) {
        QPointer<Document> other = m_sides[1 - i].document;
        m_decorations[i] = std::make_shared<DiffDecorations>(m_result, i == 0, m_options,
                                                             [other](qint64 line) { return lineBytes(other, line); });
        m_decorations[i]->setCurrentBlock(m_current);
        m_views[i]->setDiff(m_decorations[i]);
    }
    updateHeader();
    syncScroll(m_active);
    emit compared();
}

// ---------------------------------------------------------------- scrolling and caret

void ComparePage::syncScroll(int from)
{
    if (m_syncing || !m_decorations[0] || !m_decorations[1])
        return;
    EditorView *source = m_views[from];
    EditorView *target = m_views[1 - from];
    const qint64 line = source->firstVisibleLine();
    if (line < 0)
        return;
    // Both sides have the same display rows (lines plus filler): find the target's line at
    // the source's row, and how far into it.
    const int height = std::max(1, source->lineHeight());
    const qint64 pixels = m_decorations[from]->rowsBefore(line) * height + source->topPixelOffset();
    const auto [targetLine, rowsInto] = m_decorations[1 - from]->lineAtRow(pixels / height);
    m_syncing = true;
    target->scrollToLinePixel(targetLine, int(rowsInto * target->lineHeight() + pixels % height));
    m_syncing = false;
}

void ComparePage::mirrorCaret(int from)
{
    if (m_syncing || !m_result || !m_decorations[from] || !m_views[from]->hasFocus())
        return;
    // In equal lines the caret stands at the same place on the other side.
    EditorView *source = m_views[from];
    const qint64 line = source->caretLine();
    if (line < 0 || m_decorations[from]->stateOf(line) != DiffDecorations::LineState::Equal)
        return;
    const Document *sourceDocument = m_sides[from].document;
    const Document *targetDocument = m_sides[1 - from].document;
    const qint64 targetLine = m_result->mapLine(line, from == 0);
    if (targetLine < 0 || targetLine >= targetDocument->lineCount())
        return;
    const qint64 column = source->caretPosition() - sourceDocument->lineStart(line);
    const qint64 targetStart = targetDocument->lineStart(targetLine);
    const qint64 position = targetStart + std::min<qint64>(column, lineBytes(targetDocument, targetLine).size());
    m_syncing = true;
    m_views[1 - from]->setSelection(position, position);
    m_syncing = false;
    syncScroll(from); // setSelection may have scrolled the other side on its own
}

bool ComparePage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn) {
        for (int i = 0; i < 2; ++i) {
            if (watched == m_views[i] && m_active != i) {
                m_active = i;
                emit activeViewChanged();
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------- differences

int ComparePage::blockAtCaret() const
{
    if (!m_result)
        return -1;
    const qint64 line = m_views[m_active]->caretLine();
    return line < 0 ? -1 : m_result->blockAt(line, m_active == 0);
}

void ComparePage::showDifference(int block)
{
    m_current = block;
    const DiffBlock &b = m_result->blocks[size_t(block)];
    m_syncing = true;
    for (int i = 0; i < 2; ++i) {
        m_decorations[i]->setCurrentBlock(block);
        const Document *document = m_sides[i].document;
        const qint64 line = std::clamp<qint64>(i == 0 ? b.leftLine : b.rightLine, 0, document->lineCount() - 1);
        const qint64 position = document->lineStart(line);
        m_views[i]->setSelection(position, position);
        m_shownCaret[i] = position;
        m_views[i]->viewport()->update();
    }
    m_syncing = false;
    // A few lines above the difference stay visible.
    EditorView *view = m_views[m_active];
    const qint64 line = m_active == 0 ? b.leftLine : b.rightLine;
    view->scrollToLine(std::max<qint64>(0, line - std::max<qint64>(2, view->visibleLineCount() / 4)));
    syncScroll(m_active);
}

bool ComparePage::gotoDifference(int direction)
{
    if (m_bytes)
        return m_bytes->gotoDifference(direction);
    if (!m_result)
        return false;
    const int count = int(m_result->blocks.size());
    // From the current difference while the caret stays where it was put (a block that
    // only the other side has leaves the caret in the next block), else from the caret.
    int from = m_current;
    if (from < 0 || m_views[m_active]->caretPosition() != m_shownCaret[m_active]) {
        from = blockAtCaret();
        if (from < 0)
            from = direction > 0 ? -1 : count;
        else if (m_result->blocks[size_t(from)].kind != DiffBlock::Kind::Equal && from != m_current) {
            // The caret is inside a difference that is not the current one: that one first.
            showDifference(from);
            return true;
        }
    }
    for (int i = from + direction; i >= 0 && i < count; i += direction) {
        if (m_result->blocks[size_t(i)].kind != DiffBlock::Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    emit message(direction > 0 ? tr("No more differences below.") : tr("No more differences above."));
    return false;
}

bool ComparePage::gotoFirstDifference()
{
    if (m_bytes)
        return m_bytes->gotoFirstDifference();
    m_current = -1;
    if (!m_result)
        return false;
    for (int i = 0; i < int(m_result->blocks.size()); ++i) {
        if (m_result->blocks[size_t(i)].kind != DiffBlock::Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    return false;
}

bool ComparePage::gotoLastDifference()
{
    if (m_bytes)
        return m_bytes->gotoLastDifference();
    if (!m_result)
        return false;
    for (int i = int(m_result->blocks.size()) - 1; i >= 0; --i) {
        if (m_result->blocks[size_t(i)].kind != DiffBlock::Kind::Equal) {
            showDifference(i);
            return true;
        }
    }
    return false;
}

std::pair<qint64, qint64> ComparePage::lineRange(const Document *document, qint64 line, qint64 count)
{
    const qint64 lines = document->lineCount();
    const qint64 start = line < lines ? document->lineStart(line) : document->size();
    const qint64 end = line + count < lines ? document->lineStart(line + count) : document->size();
    return {start, std::max(start, end)};
}

bool ComparePage::copyToOtherSide(bool toRight, bool all)
{
    if (m_bytes)
        return m_bytes->copyToOtherSide(toRight, all);
    if (!m_result)
        return false;
    const int from = toRight ? 0 : 1;
    const Document *source = m_sides[from].document;
    Document *target = m_sides[1 - from].document;
    if (target->isReadOnly()) {
        emit message(tr("The other side is read-only."));
        return false;
    }
    // The bytes as text, so documents in different encodings get the right characters.
    const auto convert = [source, target](const QByteArray &bytes) {
        if (source->textEncoding() == target->textEncoding())
            return bytes;
        return target->encodeText(decodeToString(bytes, source->textEncoding()));
    };
    std::pair<qint64, qint64> from_;
    std::pair<qint64, qint64> to;
    if (all) {
        from_ = {0, source->size()};
        to = {0, target->size()};
    } else {
        int block = blockAtCaret();
        if (block < 0 || m_result->blocks[size_t(block)].kind == DiffBlock::Kind::Equal)
            block = m_current;
        if (block < 0 || block >= int(m_result->blocks.size()) || m_result->blocks[size_t(block)].kind == DiffBlock::Kind::Equal) {
            emit message(tr("The caret is not in a difference."));
            return false;
        }
        const DiffBlock &b = m_result->blocks[size_t(block)];
        from_ = lineRange(source, toRight ? b.leftLine : b.rightLine, toRight ? b.leftCount : b.rightCount);
        to = lineRange(target, toRight ? b.rightLine : b.leftLine, toRight ? b.rightCount : b.leftCount);
    }
    QByteArray bytes = convert(source->read(from_.first, from_.second - from_.first));
    // Lines copied before more text keep a line break between them and that text.
    if (!all && !bytes.isEmpty() && !bytes.endsWith('\n') && to.second < target->size())
        bytes += target->lineEndingBytes();
    target->breakUndoGroup();
    target->replace(to.first, to.second - to.first, bytes);
    target->breakUndoGroup();
    recompare();
    return true;
}

void ComparePage::swapSides()
{
    std::swap(m_sides[0], m_sides[1]);
    std::swap(m_base[0], m_base[1]);
    std::swap(m_formatPlugins[0], m_formatPlugins[1]);
    for (PartPair &part : m_parts) {
        std::swap(part.left, part.right);
        std::swap(part.leftOwned, part.rightOwned);
    }
    std::swap(m_views[0], m_views[1]);
    std::swap(m_titles[0], m_titles[1]);
    m_splitter->insertWidget(0, m_splitter->widget(1)); // the right side moves to the left
    m_active = 1 - m_active;
    // The connections refer to the side numbers: connect again.
    for (int i = 0; i < 2; ++i) {
        disconnect(m_views[i], &EditorView::viewportChanged, this, nullptr);
        disconnect(m_views[i], &EditorView::caretPositionChanged, this, nullptr);
        disconnect(m_views[i]->horizontalScrollBar(), &QScrollBar::valueChanged, this, nullptr);
        connect(m_views[i], &EditorView::viewportChanged, this, [this, i] { syncScroll(i); });
        connect(m_views[i]->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this, i](int value) {
            if (!m_syncing)
                m_views[1 - i]->horizontalScrollBar()->setValue(value);
        });
        connect(m_views[i], &EditorView::caretPositionChanged, this, [this, i] { mirrorCaret(i); });
    }
    m_result.reset();
    m_decorations[0].reset();
    m_decorations[1].reset();
    m_views[0]->setDiff(nullptr);
    m_views[1]->setDiff(nullptr);
    m_current = -1;
    if (m_bytes)
        createByteCompare();
    updateHeader();
    recompare();
}

// ---------------------------------------------------------------- bytes

void ComparePage::createByteCompare()
{
    const bool hadFocus = m_bytes && m_bytes->activeView()->hasFocus();
    delete m_bytes;
    const EditorView *looks[2] = {m_views[0], m_views[1]};
    m_bytes = new ByteCompare(m_sides[0].document, m_sides[1].document, looks, m_alignBytes, this);
    static_cast<QVBoxLayout *>(layout())->addWidget(m_bytes, 1);
    connect(m_bytes, &ByteCompare::compared, this, [this] {
        updateHeader();
        emit compared();
    });
    connect(m_bytes, &ByteCompare::message, this, &ComparePage::message);
    for (int i = 0; i < 2; ++i)
        connect(m_bytes->view(i), &HexView::caretPositionChanged, this, &ComparePage::hexCaretMoved);
    connect(m_bytes, &ByteCompare::activeSideChanged, this, [this] {
        m_active = m_bytes->activeSide();
        emit activeViewChanged();
    });
    m_bytes->view(m_active)->setFocus(Qt::OtherFocusReason);
    if (hadFocus)
        m_bytes->activeView()->setFocus();
}

void ComparePage::setImageView(ImageCompareView *view)
{
    if (view == m_image)
        return;
    if (view && m_bytes)
        setByteMode(false);
    delete m_image;
    m_image = view;
    if (view) {
        if (m_formatted)
            setFormatted(false, m_sortKeys); // the files' bytes
        if (m_stop)
            m_stop->request_stop();
        ++m_generation;
        m_running = false;
        m_splitter->hide();
        static_cast<QVBoxLayout *>(layout())->addWidget(view, 1);
        view->show();
        refreshImages();
        view->setFocus();
    } else {
        m_splitter->show();
        m_views[m_active]->setFocus();
        recompare();
    }
    m_bytesBox->setVisible(!view);
    m_alignBox->setVisible(m_bytes != nullptr);
    m_formattedBox->setVisible(!view && !m_bytes && canFormat());
    updateHeader();
    emit activeViewChanged();
    emit compared();
}

void ComparePage::refreshImages()
{
    if (!m_image)
        return;
    m_recompareTimer.stop();
    constexpr qint64 kLimit = 256LL * 1024 * 1024;
    Document *a = m_sides[0].document;
    Document *b = m_sides[1].document;
    QString error;
    if (!m_image->setPictures(a->read(0, std::min(a->size(), kLimit)), a->filePath(), b->read(0, std::min(b->size(), kLimit)),
                              b->filePath(), &error) && error.isEmpty())
        error = tr("A picture could not be decoded.");
    m_imageError = error;
    updateHeader();
    emit compared();
}

void ComparePage::setByteMode(bool on)
{
    if (on == isByteMode())
        return;
    if (on && m_image) {
        delete m_image;
        m_image = nullptr;
        m_bytesBox->setVisible(true);
    }
    {
        const QSignalBlocker block(m_bytesBox);
        m_bytesBox->setChecked(on);
    }
    if (on) {
        if (m_formatted)
            setFormatted(false, m_sortKeys); // the bytes of the files, not of indented copies
        if (m_stop)
            m_stop->request_stop();
        ++m_generation;
        m_running = false;
        m_splitter->hide();
        createByteCompare();
    } else {
        delete m_bytes;
        m_bytes = nullptr;
        m_splitter->show();
        m_views[m_active]->setFocus();
        recompare();
    }
    m_alignBox->setVisible(on);
    m_formattedBox->setVisible(!on && canFormat());
    m_sortKeysBox->setVisible(false);
    updateHeader();
    emit activeViewChanged();
    emit compared();
}

void ComparePage::setAlignBytes(bool on)
{
    m_alignBytes = on;
    {
        const QSignalBlocker block(m_alignBox);
        m_alignBox->setChecked(on);
    }
    if (m_bytes)
        m_bytes->setAligned(on);
}

HexView *ComparePage::activeHex() const
{
    return m_bytes ? m_bytes->activeView() : nullptr;
}

} // namespace wplus
