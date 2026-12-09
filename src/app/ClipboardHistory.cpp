#include "ClipboardHistory.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QVBoxLayout>

namespace wplus {

// ---------------------------------------------------------------- history

ClipboardHistory::ClipboardHistory(QObject *parent)
    : QObject(parent)
{
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &ClipboardHistory::clipboardChanged);
}

void ClipboardHistory::setLimit(int limit)
{
    m_limit = std::max(1, limit);
    if (m_entries.size() > m_limit) {
        m_entries = m_entries.mid(0, m_limit);
        emit changed();
    }
}

bool ClipboardHistory::excluded(const QMimeData *data)
{
    if (!data)
        return true;
    // Windows: "ExcludeClipboardContentFromMonitorProcessing" and "Clipboard Viewer Ignore"
    // (KeePass, 1Password, ...), and "CanIncludeInClipboardHistory" set to 0. Linux: the
    // "x-kde-passwordManagerHint" of KDE / KeePassXC.
    for (const QString &format : data->formats()) {
        if (format.contains(QLatin1String("ExcludeClipboardContentFromMonitorProcessing"))
            || format.contains(QLatin1String("Clipboard Viewer Ignore"))
            || format.contains(QLatin1String("x-kde-passwordManagerHint")))
            return true;
        if (format.contains(QLatin1String("CanIncludeInClipboardHistory"))) {
            const QByteArray value = data->data(format);
            if (!value.isEmpty() && value.count('\0') == value.size())
                return true; // a DWORD 0
        }
    }
    return false;
}

namespace {
std::function<bool()> &ownershipCheck()
{
    static std::function<bool()> check = [] { return QGuiApplication::clipboard()->ownsClipboard(); };
    return check;
}
} // namespace

void ClipboardHistory::setOwnershipCheck(std::function<bool()> check)
{
    ownershipCheck() = std::move(check);
}

bool ClipboardHistory::shouldRecord(bool ownedByW, const QMimeData *data)
{
    return ownedByW && !excluded(data);
}

void ClipboardHistory::clipboardChanged()
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (shouldRecord(ownershipCheck()(), clipboard->mimeData()))
        add(clipboard->text());
}

void ClipboardHistory::add(const QString &text)
{
    if (text.isEmpty() || text.size() > kMaxEntryLength)
        return;
    if (!m_entries.isEmpty() && m_entries.front() == text)
        return;
    m_entries.removeAll(text);
    m_entries.prepend(text);
    while (m_entries.size() > m_limit)
        m_entries.removeLast();
    emit changed();
}

void ClipboardHistory::remove(int index)
{
    if (index < 0 || index >= m_entries.size())
        return;
    m_entries.removeAt(index);
    emit changed();
}

void ClipboardHistory::clear()
{
    if (m_entries.isEmpty())
        return;
    m_entries.clear();
    emit changed();
}

// ---------------------------------------------------------------- panel

ClipboardPanel::ClipboardPanel(ClipboardHistory *history, QWidget *parent)
    : QWidget(parent)
    , m_history(history)
    , m_list(new QListWidget(this))
    , m_insert(new QPushButton(tr("&Insert"), this))
    , m_remove(new QPushButton(tr("&Remove"), this))
    , m_clear(new QPushButton(tr("&Clear"), this))
{
    m_list->setObjectName(QStringLiteral("clipboardList"));
    m_list->setToolTip(tr("Double-click inserts the text at the cursor. Only what was copied in w+ is kept, in "
                          "memory, never saved."));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_insert);
    buttons->addWidget(m_remove);
    buttons->addWidget(m_clear);
    buttons->addStretch();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_list, 1);
    layout->addLayout(buttons);

    connect(m_history, &ClipboardHistory::changed, this, &ClipboardPanel::refill);
    connect(m_list, &QListWidget::itemActivated, this, &ClipboardPanel::insertCurrent);
    connect(m_insert, &QPushButton::clicked, this, &ClipboardPanel::insertCurrent);
    connect(m_remove, &QPushButton::clicked, this, [this] { m_history->remove(m_list->currentRow()); });
    connect(m_clear, &QPushButton::clicked, m_history, &ClipboardHistory::clear);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        m_insert->setEnabled(row >= 0);
        m_remove->setEnabled(row >= 0);
    });
    refill();
}

QString ClipboardPanel::shortened(const QString &text, int length)
{
    QString line = text.left(length + 1);
    line.replace(QStringLiteral("\r\n"), QStringLiteral("⏎")).replace(QLatin1Char('\n'), QChar(0x23CE));
    line.replace(QLatin1Char('\r'), QChar(0x23CE)).replace(QLatin1Char('\t'), QChar(0x2192));
    if (line.size() > length || text.size() > length + 1)
        line = line.left(length) + QChar(0x2026);
    return line;
}

void ClipboardPanel::refill()
{
    const int row = m_list->currentRow();
    m_list->clear();
    for (const QString &text : m_history->entries()) {
        auto *item = new QListWidgetItem(shortened(text), m_list);
        item->setToolTip(text.left(2000));
    }
    m_list->setCurrentRow(std::min(std::max(row, 0), m_list->count() - 1));
    m_clear->setEnabled(m_list->count() > 0);
    m_insert->setEnabled(m_list->currentRow() >= 0);
    m_remove->setEnabled(m_list->currentRow() >= 0);
}

void ClipboardPanel::insertCurrent()
{
    const int row = m_list->currentRow();
    if (row >= 0 && row < m_history->entries().size())
        emit insertRequested(m_history->entries().at(row));
}

} // namespace wplus
