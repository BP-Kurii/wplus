#include "PatchPanel.h"

#include "core/Document.h"
#include "core/Encoding.h"
#include "editor/EditorView.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>
#include <functional>

namespace wplus {

namespace {

constexpr int kShownRows = 10000; // more patches are counted but not listed
constexpr int kShownBytes = 16;   // per cell

QString hexOffset(quint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

QString hexBytes(const QByteArray &bytes)
{
    QString text = QString::fromLatin1(bytes.left(kShownBytes).toHex(' ').toUpper());
    if (bytes.size() > kShownBytes)
        text += QStringLiteral(" …");
    return text;
}

} // namespace

PatchPanel::PatchPanel(QWidget *parent)
    : QWidget(parent)
    , m_summary(new QLabel(this))
    , m_tree(new QTreeWidget(this))
    , m_import(new QToolButton(this))
    , m_export(new QToolButton(this))
    , m_revert(new QToolButton(this))
    , m_delay(new QTimer(this))
{
    m_summary->setObjectName(QStringLiteral("patchesSummary"));
    m_summary->setWordWrap(true);
    m_tree->setObjectName(QStringLiteral("patchesList"));
    m_import->setObjectName(QStringLiteral("patchesImport"));
    m_export->setObjectName(QStringLiteral("patchesExport"));
    m_revert->setObjectName(QStringLiteral("patchesRevert"));

    m_tree->setHeaderLabels({tr("Offset"), tr("Address"), tr("Bytes"), tr("Original"), tr("Patched")});
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setAllColumnsShowFocus(true);
    QFont fixed(QStringLiteral("monospace"));
    fixed.setStyleHint(QFont::TypeWriter);
    m_tree->setFont(fixed);
    m_tree->header()->setStretchLastSection(true);

    m_import->setText(tr("Import..."));
    m_import->setToolTip(tr("Applies an IDA .dif or IPS patch file to the document"));
    m_export->setText(tr("Export"));
    m_export->setToolTip(tr("Saves the changed bytes as a patch file"));
    m_export->setPopupMode(QToolButton::InstantPopup);
    auto *exportMenu = new QMenu(m_export);
    exportMenu->addAction(tr("As IDA .dif..."), this, [this] { chooseExport(false); });
    exportMenu->addAction(tr("As IPS..."), this, [this] { chooseExport(true); });
    m_export->setMenu(exportMenu);
    m_revert->setText(tr("Revert"));
    m_revert->setToolTip(tr("Puts the original bytes of the chosen patches back"));
    auto *refresh = new QToolButton(this);
    refresh->setObjectName(QStringLiteral("patchesRefresh"));
    refresh->setText(tr("Refresh"));
    refresh->setToolTip(tr("Compare with the file on disk again"));

    auto *buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->addWidget(m_import);
    buttons->addWidget(m_export);
    buttons->addWidget(m_revert);
    buttons->addStretch();
    buttons->addWidget(refresh);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(buttons);
    layout->addWidget(m_summary);
    layout->addWidget(m_tree, 1);

    m_delay->setSingleShot(true);
    m_delay->setInterval(500);
    connect(m_delay, &QTimer::timeout, this, &PatchPanel::refresh);
    connect(refresh, &QToolButton::clicked, this, &PatchPanel::refresh);
    connect(m_import, &QToolButton::clicked, this, &PatchPanel::chooseImport);
    connect(m_revert, &QToolButton::clicked, this, [this] {
        QList<int> indexes;
        for (QTreeWidgetItem *item : m_tree->selectedItems())
            indexes << item->data(0, Qt::UserRole).toInt();
        revert(indexes);
    });
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this,
            [this] { m_revert->setEnabled(!m_tree->selectedItems().isEmpty() && m_view && !m_view->document()->isReadOnly()); });
    const auto activate = [this](QTreeWidgetItem *item) {
        if (!item)
            return;
        const BytePatch &patch = m_list.patches[size_t(item->data(0, Qt::UserRole).toInt())];
        emit jumpRequested(patch.offset, patch.patched.size());
    };
    connect(m_tree, &QTreeWidget::itemActivated, this, activate);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, activate);
    showList();
}

PatchPanel::~PatchPanel()
{
    cancel();
}

void PatchPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    disconnect(m_changed);
    m_view = view;
    if (m_view)
        m_changed = connect(m_view->document(), &Document::contentsChanged, m_delay, qOverload<>(&QTimer::start));
    refresh();
}

QString PatchPanel::unsupportedReason(const Document *document)
{
    if (document->filePath().isEmpty())
        return tr("Save the document first: patches are the differences to the file on disk.");
    if (document->textEncoding() != document->encoding().encoding || document->lineEnding() == Document::LineEnding::CR)
        return tr("Patches need the bytes as they are on disk; this document is converted (UTF-16/32 or CR line ends).");
    return {};
}

QString PatchPanel::unsupportedReason() const
{
    return m_view ? unsupportedReason(m_view->document()) : QString();
}

qint64 PatchPanel::bomSize() const
{
    return m_view ? bomBytes(m_view->document()->encoding()).size() : 0;
}

void PatchPanel::cancel()
{
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    m_comparing = false;
}

void PatchPanel::refresh()
{
    cancel();
    ++m_generation;
    m_delay->stop();
    m_list = {};
    m_map.reset();
    if (!m_view || !unsupportedReason().isEmpty()) {
        showList();
        return;
    }
    const Document *document = m_view->document();
    m_map = readExecutableMap(
        [document](qint64 offset, qint64 length) {
            return offset < 0 || offset >= document->size() || length <= 0
                ? QByteArray() : document->read(offset, std::min(length, document->size() - offset));
        },
        document->size());
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    m_comparing = true;
    showList();
    QPointer<PatchPanel> receiver(this);
    const quint64 generation = m_generation;
    compareWithDisk(document, m_cancelled, [receiver, generation](std::optional<PatchList> list, bool readable) {
        if (!receiver || receiver->m_generation != generation)
            return;
        receiver->m_comparing = false;
        if (list)
            receiver->m_list = std::move(*list);
        receiver->showList();
        if (!readable)
            receiver->m_summary->setText(tr("The file on disk cannot be read."));
    });
}

void PatchPanel::compareWithDisk(const Document *document, std::shared_ptr<std::atomic_bool> cancelled,
                                 std::function<void(std::optional<PatchList> list, bool readable)> done)
{
    const qint64 bom = bomBytes(document->encoding()).size();
    const QString path = document->filePath();
    const PieceTable text = document->snapshot();
    // Only what may differ: added bytes and original bytes that moved.
    std::vector<std::pair<qint64, qint64>> ranges;
    qint64 at = 0;
    for (const Piece &piece : text.pieces()) {
        if (piece.source == Piece::Source::Added || piece.start != at + bom)
            ranges.emplace_back(at, at + piece.length);
        at += piece.length;
    }
    QThreadPool::globalInstance()->start([text, path, bom, ranges = std::move(ranges), cancelled, done = std::move(done)] {
        QFile file(path);
        std::optional<PatchList> list;
        if (file.open(QIODevice::ReadOnly)) {
            const qint64 originalSize = std::max<qint64>(0, file.size() - bom);
            list = comparePatches(
                [&file, bom](qint64 offset, qint64 length) {
                    return file.seek(offset + bom) ? file.read(length) : QByteArray();
                },
                originalSize, [&text](qint64 offset, qint64 length) { return text.read(offset, length); }, text.size(),
                *cancelled, &ranges);
        }
        const bool opened = file.isOpen();
        QMetaObject::invokeMethod(qApp, [done, list = std::move(list), opened]() mutable { done(std::move(list), opened); });
    });
}

void PatchPanel::showList()
{
    m_tree->clear();
    const QLocale locale;
    const bool usable = m_view && unsupportedReason().isEmpty();
    m_import->setEnabled(usable && !m_view->document()->isReadOnly());
    m_export->setEnabled(usable && !m_list.patches.empty());
    m_revert->setEnabled(false);
    if (!m_view) {
        m_summary->setText(tr("No document"));
        return;
    }
    if (!usable) {
        m_summary->setText(unsupportedReason());
        return;
    }
    if (m_comparing) {
        m_summary->setText(tr("Comparing with the file on disk…"));
        return;
    }
    qint64 bytes = 0;
    for (const BytePatch &patch : m_list.patches)
        bytes += patch.patched.size();
    QString text = m_list.patches.empty() ? tr("No changed bytes.")
                                          : tr("%n changed byte(s)", nullptr, int(std::min<qint64>(bytes, INT_MAX))) + QStringLiteral(", ")
                                                + tr("%n patch(es)", nullptr, int(m_list.patches.size()));
    if (m_list.patchedSize != m_list.originalSize)
        text += QLatin1Char(' ') + tr("(size %1 → %2 bytes)").arg(locale.toString(m_list.originalSize), locale.toString(m_list.patchedSize));
    if (!m_list.complete)
        text += QLatin1Char(' ') + tr("(stopped: too many changes)");
    m_summary->setText(text);
    const qint64 bom = bomSize();
    const int shown = int(std::min<size_t>(m_list.patches.size(), kShownRows));
    QList<QTreeWidgetItem *> items;
    items.reserve(shown);
    for (int i = 0; i < shown; ++i) {
        const BytePatch &patch = m_list.patches[size_t(i)];
        QString address;
        if (m_map) {
            const ExecutableMap::Address a = m_map->addressOf(patch.offset);
            if (a.address)
                address = QStringLiteral("%1 %2").arg(hexOffset(*a.address), a.region);
        }
        auto *item = new QTreeWidgetItem({hexOffset(quint64(patch.offset + bom)), address, locale.toString(patch.patched.size()),
                                          patch.original.isEmpty() ? tr("(added)") : hexBytes(patch.original), hexBytes(patch.patched)});
        item->setData(0, Qt::UserRole, i);
        item->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        items << item;
    }
    m_tree->addTopLevelItems(items);
    for (int column = 0; column < 3; ++column)
        m_tree->resizeColumnToContents(column);
}

bool PatchPanel::exportDif(const QString &path, QString *error) const
{
    if (!m_view)
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = file.errorString();
        return false;
    }
    file.write(writeIdaDif(m_list, QFileInfo(m_view->document()->filePath()).fileName(), bomSize()));
    if (!file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

bool PatchPanel::exportIps(const QString &path, QString *error) const
{
    const auto ipsBytes = writeIps(m_list, error, bomSize());
    if (!ipsBytes)
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = file.errorString();
        return false;
    }
    file.write(*ipsBytes);
    if (!file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

bool PatchPanel::importPatches(const QString &path, QString *error, qint64 *mismatches)
{
    if (!m_view)
        return false;
    if (const QString reason = unsupportedReason(); !reason.isEmpty()) {
        *error = reason;
        return false;
    }
    Document *document = m_view->document();
    if (document->isReadOnly()) {
        *error = tr("The document is read-only.");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return false;
    }
    const QByteArray content = file.read(64 * 1024 * 1024);
    const auto patches = content.startsWith("PATCH") ? readIps(content, error) : readIdaDif(content, error);
    if (!patches)
        return false;
    const qint64 bom = bomSize();
    qint64 wrong = 0;
    for (const BytePatch &patch : patches->patches) {
        if (patch.offset < bom) {
            *error = tr("The patch changes the byte order mark at offset 0x%1.").arg(QString::number(patch.offset, 16).toUpper());
            return false;
        }
    }
    document->beginCompoundEdit();
    for (const BytePatch &patch : patches->patches) {
        const qint64 offset = patch.offset - bom;
        const qint64 size = document->size();
        if (offset > size)
            document->insert(size, QByteArray(offset - size, '\0')); // IPS may write past the end
        if (!patch.original.isEmpty()) {
            const QByteArray now = document->read(offset, patch.original.size());
            for (qsizetype i = 0; i < patch.original.size(); ++i)
                wrong += i >= now.size() || now[i] != patch.original[i] ? 1 : 0;
        }
        const qint64 length = std::min<qint64>(patch.patched.size(), document->size() - offset);
        document->replace(offset, length, patch.patched);
    }
    if (patches->truncateTo && *patches->truncateTo - bom < document->size()) {
        const qint64 end = std::max<qint64>(0, *patches->truncateTo - bom);
        document->remove(end, document->size() - end);
    }
    document->endCompoundEdit();
    if (mismatches)
        *mismatches = wrong;
    refresh();
    return true;
}

void PatchPanel::revert(const QList<int> &indexes)
{
    if (!m_view || indexes.isEmpty() || m_view->document()->isReadOnly())
        return;
    QList<int> sorted = indexes;
    std::sort(sorted.begin(), sorted.end(), std::greater<>()); // from the end: offsets stay valid
    Document *document = m_view->document();
    document->beginCompoundEdit();
    for (const int index : sorted) {
        if (index < 0 || size_t(index) >= m_list.patches.size())
            continue;
        const BytePatch &patch = m_list.patches[size_t(index)];
        // Bytes added at the end have no original: they go.
        document->replace(patch.offset, patch.patched.size(), patch.original);
    }
    document->endCompoundEdit();
    refresh();
}

void PatchPanel::chooseExport(bool ips)
{
    if (!m_view)
        return;
    const QFileInfo source(m_view->document()->filePath());
    const QString suggested = source.absolutePath() + QLatin1Char('/') + source.completeBaseName() + (ips ? QStringLiteral(".ips") : QStringLiteral(".dif"));
    const QString path = QFileDialog::getSaveFileName(this, ips ? tr("Export as IPS") : tr("Export as IDA .dif"), suggested,
                                                      ips ? tr("IPS patches (*.ips)") : tr("IDA difference files (*.dif)"));
    if (path.isEmpty())
        return;
    QString error;
    if (!(ips ? exportIps(path, &error) : exportDif(path, &error)))
        QMessageBox::warning(this, tr("Patches"), tr("The patch file was not written: %1").arg(error));
}

void PatchPanel::chooseImport()
{
    if (!m_view)
        return;
    const QString path = QFileDialog::getOpenFileName(this, tr("Import Patches"), QFileInfo(m_view->document()->filePath()).absolutePath(),
                                                      tr("Patch files (*.dif *.ips);;All files (*)"));
    if (path.isEmpty())
        return;
    QString error;
    qint64 mismatches = 0;
    if (!importPatches(path, &error, &mismatches))
        QMessageBox::warning(this, tr("Patches"), tr("The patches were not applied: %1").arg(error));
    else if (mismatches > 0)
        QMessageBox::information(this, tr("Patches"),
                                 tr("%n byte(s) did not have the old value the patch file expects; they were patched anyway "
                                    "(Edit → Undo takes the patches back).", nullptr, int(std::min<qint64>(mismatches, INT_MAX))));
}

} // namespace wplus
