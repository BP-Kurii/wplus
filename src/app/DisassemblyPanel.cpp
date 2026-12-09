#include "DisassemblyPanel.h"

#include "core/Document.h"
#include "core/ProgramSymbols.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

namespace wplus {

namespace {

constexpr qint64 kMaxRange = 8 * 1024 * 1024; // bytes decoded at once
constexpr int kMaxBytesShown = 8;
constexpr int kMaxSpannedLabels = 20000; // label rows drawn over the whole width

QString hex(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16);
}

struct Range
{
    qint64 start = 0, end = 0;
    quint64 address = 0;
    QString region;
    bool code = true;
};

// The part of the file with `offset`: its section (the smallest that has it), else the whole
// file; at most kMaxRange bytes of it, in steps of 64 KB from its start.
Range rangeFor(qint64 offset, qint64 size, const std::optional<ExecutableMap> &map)
{
    Range range{0, size, 0, {}, true};
    if (map) {
        const ExecutableRegion *best = nullptr;
        for (const ExecutableRegion &region : map->regions) {
            if (region.fileSize <= 0 || offset < region.fileOffset || offset - region.fileOffset >= region.fileSize)
                continue;
            if (!best || region.fileSize < best->fileSize || (region.fileSize == best->fileSize && region.code && !best->code))
                best = &region;
        }
        if (best) {
            range.start = best->fileOffset;
            range.end = std::min(size, best->fileOffset + best->fileSize);
            range.address = best->address;
            range.region = best->name;
            range.code = best->code;
        } else {
            range.code = false; // headers or appended data: file offsets as addresses
        }
    }
    if (range.end - range.start > kMaxRange) {
        qint64 start = std::clamp(offset - kMaxRange / 2, range.start, range.end - kMaxRange);
        start = range.start + (start - range.start) / 65536 * 65536;
        range.address += quint64(start - range.start);
        range.start = start;
        range.end = std::min(range.end, start + kMaxRange);
    }
    return range;
}

bool isCodeAddress(const ExecutableMap &map, quint64 address)
{
    for (const ExecutableRegion &region : map.regions)
        if (region.code && address >= region.address && address - region.address < quint64(region.fileSize))
            return true;
    return false;
}

} // namespace

// ---------------------------------------------------------------------------------------

void DisassemblyModel::setListing(Listing &&listing)
{
    beginResetModel();
    m_listing = std::move(listing);
    m_instructions = int(std::count_if(m_listing.rows.begin(), m_listing.rows.end(),
                                       [](const Row &r) { return r.kind == Kind::Instruction; }));
    const quint64 last = m_listing.address + quint64(std::max<qint64>(0, m_listing.end - m_listing.start));
    m_addressDigits = last > 0xFFFFFFFFull ? 16 : 8;
    endResetModel();
}

int DisassemblyModel::rowOf(qint64 offset) const
{
    const auto &rows = m_listing.rows;
    if (rows.empty() || offset < m_listing.start || offset >= m_listing.end + 15)
        return -1;
    const quint64 relative = quint64(offset - m_listing.start);
    // The last instruction row that starts at or before `offset`.
    auto it = std::upper_bound(rows.begin(), rows.end(), relative, [](quint64 value, const Row &row) {
        return value < row.offset;
    });
    while (it != rows.begin()) {
        --it;
        if (it->kind == Kind::Instruction)
            return relative < quint64(it->offset) + it->length ? int(it - rows.begin()) : -1;
    }
    return -1;
}

X86::Instruction DisassemblyModel::instructionAt(int row) const
{
    const Row &r = m_listing.rows[size_t(row)];
    const QByteArray bytes = m_listing.text.read(m_listing.start + qint64(r.offset), r.length);
    return X86::decode(reinterpret_cast<const uchar *>(bytes.constData()), bytes.size(), m_listing.address + r.offset,
                       m_listing.mode);
}

std::optional<qint64> DisassemblyModel::offsetOfAddress(quint64 address) const
{
    if (m_listing.map && !m_listing.region.isEmpty())
        return m_listing.map->locate(address).fileOffset;
    // A file without sections (or outside them): addresses are offsets.
    const qint64 offset = m_listing.start + qint64(address - m_listing.address);
    if (offset < 0 || offset >= m_listing.text.size())
        return std::nullopt;
    return offset;
}

QString DisassemblyModel::nameOf(quint64 address) const
{
    return m_listing.names ? m_listing.names->value(address) : QString();
}

QString DisassemblyModel::addressText(quint64 address) const
{
    return QStringLiteral("%1").arg(address, m_addressDigits, 16, QLatin1Char('0')).toUpper();
}

QString DisassemblyModel::instructionText(const X86::Instruction &ins) const
{
    if (ins.target && (ins.flow == X86::Flow::Jump || ins.flow == X86::Flow::Call || ins.flow == X86::Flow::Branch)
        && ins.operands == hex(*ins.target)) {
        const QString name = nameOf(*ins.target);
        if (!name.isEmpty())
            return ins.mnemonic + QLatin1Char(' ') + name;
    }
    return ins.text();
}

QString DisassemblyModel::stringAt(quint64 address) const
{
    const std::optional<qint64> offset = offsetOfAddress(address);
    if (!offset)
        return {};
    const QByteArray bytes = m_listing.text.read(*offset, 96);
    const auto printable = [](uchar c) { return (c >= 0x20 && c < 0x7F) || c == '\t' || c == '\n' || c == '\r'; };
    const auto quote = [](QString text, bool cut) {
        text.replace(QLatin1Char('\n'), QLatin1String("\\n")).replace(QLatin1Char('\r'), QLatin1String("\\r"))
            .replace(QLatin1Char('\t'), QLatin1String("\\t"));
        if (text.size() > 60) {
            text.truncate(60);
            cut = true;
        }
        return QLatin1Char('"') + text + QLatin1Char('"') + (cut ? QStringLiteral("…") : QString());
    };
    // ASCII
    qsizetype n = 0;
    while (n < bytes.size() && printable(uchar(bytes[n])))
        ++n;
    if (n >= 4 && (n == bytes.size() || bytes[n] == 0))
        return quote(QString::fromLatin1(bytes.first(n)), n == bytes.size());
    // UTF-16
    QString wide;
    qsizetype i = 0;
    for (; i + 1 < bytes.size() && bytes[i + 1] == 0 && printable(uchar(bytes[i])); i += 2)
        wide += QLatin1Char(bytes[i]);
    if (wide.size() >= 4 && (i + 1 >= bytes.size() || (bytes[i] == 0 && bytes[i + 1] == 0)))
        return QLatin1Char('L') + quote(wide, i + 1 >= bytes.size());
    return {};
}

std::optional<quint64> DisassemblyModel::referencedAddress(const X86::Instruction &ins) const
{
    if (ins.memoryAddress)
        return ins.memoryAddress;
    // A constant that is an address of the program (push offset string): only with sections,
    // in a raw file every small number would be one.
    if (ins.immediate && *ins.immediate >= 0x1000 && m_listing.map && !m_listing.region.isEmpty()
        && m_listing.map->locate(*ins.immediate).fileOffset)
        return ins.immediate;
    return std::nullopt;
}

QString DisassemblyModel::commentText(const X86::Instruction &ins) const
{
    const std::optional<quint64> address = referencedAddress(ins);
    if (!address)
        return {};
    const QString name = nameOf(*address);
    if (!name.isEmpty())
        return name;
    return stringAt(*address);
}

QString DisassemblyModel::lineText(int row) const
{
    const Row &r = m_listing.rows[size_t(row)];
    if (r.kind == Kind::Gap)
        return {};
    if (r.kind == Kind::Label)
        return nameOf(addressAt(row)) + QLatin1Char(':');
    const X86::Instruction ins = instructionAt(row);
    QString line = addressText(addressAt(row)) + QLatin1String("  ")
                 + data(index(row, Bytes), Qt::DisplayRole).toString().leftJustified(kMaxBytesShown * 3, QLatin1Char(' '))
                 + instructionText(ins);
    const QString comment = commentText(ins);
    if (!comment.isEmpty())
        line += QLatin1String("  ; ") + comment;
    return line;
}

int DisassemblyModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_listing.rows.size());
}

int DisassemblyModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant DisassemblyModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= int(m_listing.rows.size()))
        return {};
    const Row &r = m_listing.rows[size_t(index.row())];
    if (r.kind == Kind::Gap)
        return {};
    if (role == Qt::FontRole && r.kind == Kind::Label) {
        QFont font;
        font.setBold(true);
        return font;
    }
    if (role == Qt::ForegroundRole && r.kind == Kind::Instruction && !r.valid)
        return QApplication::palette().brush(QPalette::Disabled, QPalette::Text);
    if (role == Qt::ToolTipRole && r.kind == Kind::Label)
        return addressText(addressAt(index.row()));
    if (role == Qt::ToolTipRole && r.kind == Kind::Instruction && index.column() == Instruction) {
        const X86::Instruction ins = instructionAt(index.row());
        if (const auto to = ins.target ? ins.target : referencedAddress(ins))
            return DisassemblyPanel::tr("Enter or double-click: go to %1").arg(hex(*to));
        return {};
    }
    if (role != Qt::DisplayRole)
        return {};
    switch (index.column()) {
    case Address:
        if (r.kind == Kind::Label)
            return nameOf(addressAt(index.row())) + QLatin1Char(':');
        return addressText(addressAt(index.row()));
    case Bytes: {
        if (r.kind != Kind::Instruction)
            return {};
        const QByteArray bytes = m_listing.text.read(offsetAt(index.row()), std::min<int>(r.length, kMaxBytesShown));
        QString text = QString::fromLatin1(bytes.toHex(' ')).toUpper();
        if (r.length > kMaxBytesShown)
            text += QStringLiteral(" …");
        return text;
    }
    case Instruction:
        if (r.kind == Kind::Label)
            return {};
        return instructionText(instructionAt(index.row()));
    case Comment:
        if (r.kind != Kind::Instruction)
            return {};
        return commentText(instructionAt(index.row()));
    }
    return {};
}

QVariant DisassemblyModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Address:
        return DisassemblyPanel::tr("Address");
    case Bytes:
        return DisassemblyPanel::tr("Bytes");
    case Instruction:
        return DisassemblyPanel::tr("Instruction");
    case Comment:
        return DisassemblyPanel::tr("Comment");
    }
    return {};
}

// ---------------------------------------------------------------------------------------

DisassemblyPanel::DisassemblyPanel(QWidget *parent)
    : QWidget(parent)
    , m_mode(new QComboBox(this))
    , m_back(new QToolButton(this))
    , m_summary(new QLabel(this))
    , m_list(new QTreeView(this))
    , m_model(new DisassemblyModel(this))
{
    m_mode->setObjectName(QStringLiteral("disassemblyMode"));
    m_back->setObjectName(QStringLiteral("disassemblyBack"));
    m_summary->setObjectName(QStringLiteral("disassemblySummary"));
    m_list->setObjectName(QStringLiteral("disassemblyList"));

    m_mode->addItem(tr("Automatic"));
    m_mode->addItem(tr("16-bit"));
    m_mode->addItem(tr("32-bit"));
    m_mode->addItem(tr("64-bit (x64)"));
    m_mode->setToolTip(tr("The processor mode: automatic from the program's header"));
    m_back->setText(tr("Back"));
    m_back->setToolTip(tr("Back to where the last followed jump came from (Backspace)"));
    m_back->setEnabled(false);
    m_summary->setWordWrap(true);

    m_list->setModel(m_model);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true); // millions of rows
    m_list->setAllColumnsShowFocus(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->header()->setStretchLastSection(true);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    QFont fixed(QStringLiteral("monospace"));
    fixed.setStyleHint(QFont::TypeWriter);
    m_list->setFont(fixed);
    const QFontMetrics metrics(fixed);
    m_list->header()->resizeSection(DisassemblyModel::Address, metrics.horizontalAdvance(QStringLiteral("00000000")) + 16);
    m_list->header()->resizeSection(DisassemblyModel::Bytes, metrics.horizontalAdvance(QString(kMaxBytesShown * 3 + 1, QLatin1Char('0'))) + 8);
    m_list->header()->resizeSection(DisassemblyModel::Instruction, metrics.horizontalAdvance(QString(40, QLatin1Char('0'))));

    auto *copy = new QAction(tr("&Copy"), m_list);
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetShortcut);
    m_list->addAction(copy);
    connect(copy, &QAction::triggered, this, &DisassemblyPanel::copySelection);
    auto *back = new QAction(tr("&Back"), m_list);
    back->setShortcuts({QKeySequence(Qt::Key_Backspace), QKeySequence(Qt::ALT | Qt::Key_Left)});
    back->setShortcutContext(Qt::WidgetShortcut);
    m_list->addAction(back);
    connect(back, &QAction::triggered, this, &DisassemblyPanel::goBack);

    auto *options = new QHBoxLayout;
    options->setContentsMargins(0, 0, 0, 0);
    options->addWidget(m_mode, 1);
    options->addWidget(m_back);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(options);
    layout->addWidget(m_summary);
    layout->addWidget(m_list, 1);

    m_editTimer.setSingleShot(true);
    m_editTimer.setInterval(400);
    connect(&m_editTimer, &QTimer::timeout, this, [this] {
        if (!m_view)
            return;
        const qint64 at = m_view->selectionStart();
        decode(at, at, false);
    });
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_view)
            return;
        const qint64 at = m_view->selectionStart();
        decode(at, at, false);
    });
    connect(m_back, &QToolButton::clicked, this, &DisassemblyPanel::goBack);
    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this, &DisassemblyPanel::currentChanged);
    connect(m_list, &QTreeView::activated, this, &DisassemblyPanel::activate);
    connect(m_list, &QTreeView::doubleClicked, this, &DisassemblyPanel::activate);
    rebuildNames();
    connect(m_list, &QWidget::customContextMenuRequested, this, [this, copy, back](const QPoint &pos) {
        const QModelIndex index = m_list->indexAt(pos);
        QMenu menu(this);
        if (index.isValid() && m_model->row(index.row()).kind == DisassemblyModel::Kind::Instruction) {
            const X86::Instruction ins = m_model->instructionAt(index.row());
            if (const auto to = ins.target ? ins.target : m_model->referencedAddress(ins)) {
                QAction *go = menu.addAction(tr("&Go to %1").arg(hex(*to)));
                go->setShortcut(QKeySequence(Qt::Key_Return));
                connect(go, &QAction::triggered, this, [this, row = index.row()] { followTarget(row); });
            }
            QAction *address = menu.addAction(tr("Copy &Address"));
            connect(address, &QAction::triggered, this, [this, row = index.row()] {
                QApplication::clipboard()->setText(hex(m_model->addressAt(row)));
            });
        }
        menu.addAction(copy);
        menu.addAction(back);
        back->setEnabled(!m_history.isEmpty());
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    updateSummary();
}

DisassemblyPanel::~DisassemblyPanel()
{
    if (m_cancelled)
        *m_cancelled = true;
}

void DisassemblyPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    disconnect(m_caretConnection);
    disconnect(m_editConnection);
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    m_working = false;
    m_view = view;
    m_anchors.clear();
    m_history.clear();
    m_back->setEnabled(false);
    m_labels.clear();
    m_message.clear();
    m_model->setListing({});
    m_map.reset();
    m_programSymbols.clear();
    if (!m_view) {
        rebuildNames();
        updateSummary();
        return;
    }
    const Document *document = m_view->document();
    const auto read = [document](qint64 at, qint64 length) {
        return at < 0 || at >= document->size() || length <= 0
            ? QByteArray() : document->read(at, std::min(length, document->size() - at));
    };
    m_map = readExecutableMap(read, document->size());
    if (m_map)
        m_programSymbols = readProgramSymbols(read, document->size(), *m_map);
    rebuildNames();
    m_caretConnection = connect(m_view, &EditorView::caretPositionChanged, this, &DisassemblyPanel::caretMoved);
    m_editConnection = connect(document, &Document::textEdited, this, &DisassemblyPanel::documentEdited);
    caretMoved();
}

void DisassemblyPanel::setLabels(std::vector<HexView::Label> labels)
{
    if (std::equal(labels.begin(), labels.end(), m_labels.begin(), m_labels.end(),
                   [](const HexView::Label &a, const HexView::Label &b) { return a.offset == b.offset && a.name == b.name; }))
        return;
    m_labels = std::move(labels);
    rebuildNames();
    if (m_view && !m_model->isEmpty()) {
        const qint64 at = m_view->selectionStart();
        decode(at, at, false);
    }
}

void DisassemblyPanel::rebuildNames()
{
    auto names = std::make_shared<QHash<quint64, QString>>();
    for (const ProgramSymbol &symbol : m_programSymbols)
        names->insert(symbol.address, symbol.name);
    for (const HexView::Label &label : m_labels) { // the user's names win
        if (m_map) {
            if (const auto address = m_map->addressOf(label.offset).address)
                names->insert(*address, label.name);
        } else {
            names->insert(quint64(label.offset), label.name);
        }
    }
    m_names = names;
}

std::vector<qint64> DisassemblyPanel::anchorsIn(qint64 start, qint64 end) const
{
    std::vector<qint64> anchors;
    for (qint64 a : m_anchors)
        if (a > start && a < end)
            anchors.push_back(a);
    for (auto it = m_names->cbegin(); it != m_names->cend(); ++it) {
        std::optional<qint64> offset;
        if (!m_map)
            offset = qint64(it.key());
        else if (isCodeAddress(*m_map, it.key()))
            offset = m_map->locate(it.key()).fileOffset;
        if (offset && *offset > start && *offset < end)
            anchors.push_back(*offset);
    }
    std::sort(anchors.begin(), anchors.end());
    anchors.erase(std::unique(anchors.begin(), anchors.end()), anchors.end());
    return anchors;
}

std::optional<X86::Mode> DisassemblyPanel::mode(QString *reason) const
{
    switch (m_mode->currentIndex()) {
    case 1: return X86::Mode::Bits16;
    case 2: return X86::Mode::Bits32;
    case 3: return X86::Mode::Bits64;
    }
    if (!m_map)
        return X86::Mode::Bits64;
    if (m_map->machine == QLatin1String("x86"))
        return X86::Mode::Bits32;
    if (m_map->machine == QLatin1String("x64"))
        return X86::Mode::Bits64;
    if (reason)
        *reason = tr("This program is for %1; the disassembly knows x86 and x64 only. Choose a mode above to "
                     "decode it anyway.").arg(m_map->machine);
    return std::nullopt;
}

void DisassemblyPanel::caretMoved()
{
    if (!m_view || m_programmatic)
        return;
    const qint64 offset = m_view->selectionStart();
    if (m_working) {
        if (m_pendingSelect < 0 || !m_pendingEmit)
            m_pendingSelect = offset;
        return;
    }
    const int row = m_model->rowOf(offset);
    if (row >= 0) {
        if (m_list->currentIndex().row() != row)
            selectRow(row, false);
        return;
    }
    decode(offset, offset, false);
}

void DisassemblyPanel::documentEdited()
{
    m_editTimer.start();
}

void DisassemblyPanel::show(qint64 offset, bool emitSelection)
{
    const int row = m_model->rowOf(offset);
    if (row >= 0 && m_model->offsetAt(row) == offset && !m_working)
        selectRow(row, emitSelection);
    else
        decode(offset, offset, emitSelection);
}

void DisassemblyPanel::decode(qint64 around, qint64 select, bool emitSelection)
{
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    m_working = false;
    m_message.clear();
    ++m_generation;
    if (!m_view)
        return;
    const std::optional<X86::Mode> decodeMode = mode(&m_message);
    if (!decodeMode) {
        m_model->setListing({});
        updateSummary();
        return;
    }
    const Document *document = m_view->document();
    const Range range = rangeFor(std::clamp<qint64>(around, 0, std::max<qint64>(0, document->size() - 1)), document->size(), m_map);
    DisassemblyModel::Listing listing;
    listing.text = document->snapshot();
    listing.start = range.start;
    listing.end = range.end;
    listing.address = range.address;
    if (range.region.isEmpty() && (!m_map || range.address == 0))
        listing.address = quint64(range.start); // addresses are file offsets
    listing.mode = *decodeMode;
    listing.region = range.region;
    listing.code = range.code;
    listing.map = m_map;
    listing.names = m_names;
    const std::vector<qint64> anchors = anchorsIn(range.start, range.end);

    m_pendingSelect = select;
    m_pendingEmit = emitSelection;
    m_working = true;
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    updateSummary();
    QPointer<DisassemblyPanel> receiver(this);
    const quint64 generation = m_generation;
    QThreadPool::globalInstance()->start([listing = std::move(listing), anchors, cancelled = m_cancelled, receiver, generation]() mutable {
        const PieceTable &text = listing.text;
        const auto read = [&text](qint64 at, qint64 length) {
            return at < 0 || at >= text.size() ? QByteArray() : text.read(at, std::min(length, text.size() - at));
        };
        const std::vector<X86::Swept> swept = X86::sweep(read, listing.start, listing.end, listing.address, listing.mode,
                                                         anchors, cancelled.get());
        if (cancelled->load())
            return;
        using Row = DisassemblyModel::Row;
        using Kind = DisassemblyModel::Kind;
        listing.rows.reserve(swept.size() + swept.size() / 8);
        const QHash<quint64, QString> &names = *listing.names;
        for (size_t i = 0; i < swept.size(); ++i) {
            const X86::Swept &s = swept[i];
            if (!names.isEmpty() && names.contains(listing.address + s.offset)) {
                if (!listing.rows.empty() && listing.rows.back().kind != Kind::Gap)
                    listing.rows.push_back(Row{s.offset, 0, Kind::Gap});
                listing.rows.push_back(Row{s.offset, 0, Kind::Label});
            }
            listing.rows.push_back(Row{s.offset, s.length, Kind::Instruction, s.flow, s.valid});
            const bool more = i + 1 < swept.size() && swept[i + 1].flow == X86::Flow::Stop; // int3 padding
            if (s.flow == X86::Flow::Jump || s.flow == X86::Flow::Return || (s.flow == X86::Flow::Stop && !more))
                listing.rows.push_back(Row{s.offset + s.length, 0, Kind::Gap});
        }
        QMetaObject::invokeMethod(qApp, [receiver, generation, listing = std::move(listing)]() mutable {
            if (!receiver || receiver->m_generation != generation)
                return;
            receiver->m_model->setListing(std::move(listing));
            receiver->finished();
        });
    });
}

void DisassemblyPanel::finished()
{
    m_working = false;
    m_cancelled.reset();
    updateSummary();
    const QFontMetrics metrics(m_list->font());
    const auto &listing = m_model->listing();
    const bool wide = listing.address + quint64(listing.end - listing.start) > 0xFFFFFFFFull;
    m_list->header()->resizeSection(DisassemblyModel::Address, metrics.horizontalAdvance(QString(wide ? 16 : 8, QLatin1Char('0'))) + 16);
    int labels = 0;
    for (int row = 0; row < m_model->rowCount() && labels < kMaxSpannedLabels; ++row)
        if (m_model->row(row).kind == DisassemblyModel::Kind::Label) {
            m_list->setFirstColumnSpanned(row, {}, true);
            ++labels;
        }
    if (m_pendingSelect >= 0) {
        const int row = m_model->rowOf(m_pendingSelect);
        if (row >= 0)
            selectRow(row, m_pendingEmit);
    }
    m_pendingSelect = -1;
    m_pendingEmit = false;
}

void DisassemblyPanel::selectRow(int row, bool emitSelection)
{
    m_programmatic = true;
    const QModelIndex index = m_model->index(row, 0);
    m_list->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_list->scrollTo(index, QAbstractItemView::PositionAtCenter);
    m_programmatic = false;
    if (emitSelection)
        emit selectRequested(m_model->offsetAt(row), m_model->row(row).length, false);
}

void DisassemblyPanel::currentChanged(const QModelIndex &current)
{
    if (m_programmatic || !current.isValid())
        return;
    int row = current.row();
    if (m_model->row(row).kind == DisassemblyModel::Kind::Label && row + 1 < m_model->rowCount())
        ++row;
    if (m_model->row(row).kind != DisassemblyModel::Kind::Instruction)
        return;
    emit selectRequested(m_model->offsetAt(row), m_model->row(row).length, false);
}

void DisassemblyPanel::activate(const QModelIndex &index)
{
    if (!index.isValid())
        return;
    const int row = index.row();
    if (m_model->row(row).kind != DisassemblyModel::Kind::Instruction)
        return;
    if (!followTarget(row))
        emit selectRequested(m_model->offsetAt(row), m_model->row(row).length, true);
}

bool DisassemblyPanel::followTarget(int row)
{
    if (row < 0 || row >= m_model->rowCount() || m_model->row(row).kind != DisassemblyModel::Kind::Instruction)
        return false;
    const X86::Instruction ins = m_model->instructionAt(row);
    const bool code = ins.target && ins.flow != X86::Flow::Next;
    const std::optional<quint64> target = code ? ins.target : m_model->referencedAddress(ins);
    if (!target)
        return false;
    const std::optional<qint64> offset = m_model->offsetOfAddress(*target);
    if (!offset) {
        m_message = tr("%1 is not in the file.").arg(hex(*target));
        updateSummary();
        return true;
    }
    m_history.append(m_model->offsetAt(row));
    if (m_history.size() > 100)
        m_history.removeFirst();
    m_back->setEnabled(true);
    if (code) {
        if (std::find(m_anchors.begin(), m_anchors.end(), *offset) == m_anchors.end())
            m_anchors.push_back(*offset);
        show(*offset, true);
    } else { // data: show it in the hex view (the listing follows the caret)
        emit selectRequested(*offset, 1, false);
    }
    return true;
}

void DisassemblyPanel::goBack()
{
    if (m_history.isEmpty())
        return;
    const qint64 offset = m_history.takeLast();
    m_back->setEnabled(!m_history.isEmpty());
    show(offset, true);
}

void DisassemblyPanel::disassembleAt(qint64 offset)
{
    if (!m_view)
        return;
    if (std::find(m_anchors.begin(), m_anchors.end(), offset) == m_anchors.end())
        m_anchors.push_back(offset);
    decode(offset, offset, true);
}

void DisassemblyPanel::copySelection()
{
    QList<int> rows;
    for (const QModelIndex &index : m_list->selectionModel()->selectedRows())
        rows.append(index.row());
    std::sort(rows.begin(), rows.end());
    QStringList lines;
    for (int row : rows)
        lines.append(m_model->lineText(row));
    if (!lines.isEmpty())
        QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')) + QLatin1Char('\n'));
}

void DisassemblyPanel::updateSummary()
{
    QString text;
    if (!m_view) {
        text = tr("No document");
    } else if (!m_message.isEmpty() && !m_working && m_model->isEmpty()) {
        text = m_message;
    } else if (m_working) {
        text = tr("Disassembling…");
    } else if (!m_model->isEmpty()) {
        const auto &listing = m_model->listing();
        const int bits = int(listing.mode);
        const QString where = listing.region.isEmpty()
            ? tr("offset %1-%2").arg(hex(quint64(listing.start)), hex(quint64(listing.end)))
            : tr("%1 (%2-%3)").arg(listing.region, hex(listing.address),
                                   hex(listing.address + quint64(listing.end - listing.start)));
        text = tr("%n instruction(s) in %1, %2-bit", nullptr, m_model->instructionCount()).arg(where).arg(bits);
        if (!listing.code)
            text += QLatin1String(" ") + tr("(not marked as code)");
        if (!m_message.isEmpty())
            text += QLatin1String(" ") + m_message;
    }
    m_summary->setText(text);
}

} // namespace wplus
