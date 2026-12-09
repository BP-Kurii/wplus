#include "CommandPalette.h"

#include <QAction>
#include <QApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenuBar>
#include <QMainWindow>
#include <QRegularExpression>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kEntryRole = Qt::UserRole;

// "sortLinesAscending" / "toggle-comment:0" -> "sort lines ascending" / "toggle comment 0"
QString idWords(const QString &id)
{
    QString words;
    for (qsizetype i = 0; i < id.size(); ++i) {
        const QChar c = id[i];
        if (c.isUpper() && i > 0 && id[i - 1].isLower())
            words += QLatin1Char(' ');
        words += c.isLetterOrNumber() ? c.toLower() : QChar(QLatin1Char(' '));
    }
    return words;
}

// The first letters of the words of `text`.
QString initialsOf(const QString &text)
{
    QString initials;
    bool atStart = true;
    for (const QChar c : text) {
        if (c.isLetterOrNumber()) {
            if (atStart)
                initials += c;
            atStart = false;
        } else {
            atStart = true;
        }
    }
    return initials;
}

// 4: at the start of a word, 1: inside a word, 2: as initials, -1: not found.
int matchWord(const QString &haystack, const QString &word)
{
    for (qsizetype at = haystack.indexOf(word); at >= 0; at = haystack.indexOf(word, at + 1)) {
        if (at == 0 || !haystack[at - 1].isLetterOrNumber())
            return 4;
    }
    if (haystack.contains(word))
        return 1;
    // Initials in order: "sla" for "sort lines ascending".
    const QString initials = initialsOf(haystack);
    qsizetype from = 0;
    for (const QChar c : word) {
        from = initials.indexOf(c, from);
        if (from < 0)
            return -1;
        ++from;
    }
    return word.size() > 1 ? 2 : -1;
}

} // namespace

int CommandPalette::score(const QString &path, const QString &id, const QString &query)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    const QStringList words = query.toLower().split(spaces, Qt::SkipEmptyParts);
    if (words.isEmpty())
        return 0;
    const QString shown = path.toLower();
    // The last part (the command itself) counts more than the menus before it.
    const QString command = shown.section(QStringLiteral(" › "), -1);
    const QString english = idWords(id);
    int total = 0;
    for (const QString &word : words) {
        int best = matchWord(command, word);
        if (best >= 0)
            best += 2;
        best = std::max(best, matchWord(shown, word));
        best = std::max(best, matchWord(english, word) - 1);
        if (best < 0)
            return -1;
        total += best;
    }
    return std::max(1, total * 10 - int(command.size()) / 8); // shorter names first
}

CommandPalette::CommandPalette(QWidget *window)
    : QFrame(window, Qt::Popup)
    , m_filter(new QLineEdit(this))
    , m_list(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("commandPalette"));
    setFrameStyle(QFrame::StyledPanel | QFrame::Raised);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(m_filter);
    layout->addWidget(m_list);
    m_filter->setPlaceholderText(tr("Type the name of a command"));
    m_filter->installEventFilter(this);
    m_list->setColumnCount(2);
    m_list->setHeaderHidden(true);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    connect(m_filter, &QLineEdit::textChanged, this, &CommandPalette::refill);
    connect(m_list, &QTreeWidget::itemActivated, this, [this] { runCurrent(); });
    connect(m_list, &QTreeWidget::itemClicked, this, [this] { runCurrent(); });
}

void CommandPalette::setEntries(std::vector<Entry> entries, const QStringList &recent)
{
    m_entries = std::move(entries);
    m_recent = recent;
    m_filter->clear();
    refill();
}

void CommandPalette::refill()
{
    const QString query = m_filter->text();
    struct Ranked
    {
        int score;
        int recent; // position in the recently used list, or a large number
        int order;  // menu order
    };
    std::vector<std::pair<Ranked, int>> ranked;
    for (int i = 0; i < int(m_entries.size()); ++i) {
        const Entry &entry = m_entries[size_t(i)];
        if (!entry.action)
            continue;
        const int score = CommandPalette::score(entry.path, entry.id, query);
        if (score < 0)
            continue;
        const qsizetype recent = m_recent.indexOf(entry.id);
        ranked.push_back({{score, recent < 0 ? INT_MAX : int(recent), i}, i});
    }
    // Without a query every score is 0: the recently used ones first, then the menu order.
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
        if (a.first.score != b.first.score)
            return a.first.score > b.first.score;
        if (a.first.recent != b.first.recent)
            return a.first.recent < b.first.recent;
        return a.first.order < b.first.order;
    });

    m_list->clear();
    QTreeWidgetItem *first = nullptr;
    for (const auto &[rank, index] : ranked) {
        const Entry &entry = m_entries[size_t(index)];
        QString text = entry.path;
        if (entry.action->isCheckable() && entry.action->isChecked())
            text = QStringLiteral("✓ ") + text;
        auto *item = new QTreeWidgetItem(m_list, {text, entry.shortcut});
        item->setData(0, kEntryRole, index);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        if (!entry.action->icon().isNull())
            item->setIcon(0, entry.action->icon());
        if (!entry.action->isEnabled())
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        else if (!first)
            first = item;
    }
    m_list->setCurrentItem(first);
}

void CommandPalette::popup()
{
    QWidget *window = parentWidget();
    const int width = std::min(640, std::max(320, window->width() - 40));
    int top = 0;
    if (auto *main = qobject_cast<QMainWindow *>(window); main && main->menuWidget())
        top = main->menuWidget()->geometry().bottom();
    resize(width, std::min(420, std::max(200, window->height() / 2)));
    move(window->mapToGlobal(QPoint((window->width() - width) / 2, top + 4)));
    show();
    m_filter->setFocus();
}

void CommandPalette::runCurrent()
{
    QTreeWidgetItem *item = m_list->currentItem();
    if (!item || !(item->flags() & Qt::ItemIsEnabled))
        return;
    const Entry &entry = m_entries[size_t(item->data(0, kEntryRole).toInt())];
    QPointer<QAction> action = entry.action;
    const QString id = entry.id;
    hide();
    // After the popup has closed, so the command sees the editor focused again.
    QTimer::singleShot(0, this, [this, action, id] {
        if (action && action->isEnabled()) {
            emit commandRun(id);
            action->trigger();
        }
    });
}

bool CommandPalette::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        switch (key->key()) {
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            QCoreApplication::sendEvent(m_list, event); // the list moves past disabled rows
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            runCurrent();
            return true;
        case Qt::Key_Escape:
            hide();
            return true;
        default:
            break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

} // namespace wplus
