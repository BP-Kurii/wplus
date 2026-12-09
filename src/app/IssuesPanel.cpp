#include "IssuesPanel.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/DocumentStructure.h"
#include "editor/SpellService.h"

#include <QApplication>
#include <QHeaderView>
#include <QLabel>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kOffsetRole = Qt::UserRole;
constexpr int kLengthRole = Qt::UserRole + 1;

} // namespace

IssuesPanel::IssuesPanel(Kind kind, QWidget *parent)
    : QWidget(parent)
    , m_kind(kind)
    , m_summary(new QLabel(this))
    , m_tree(new QTreeWidget(this))
{
    setObjectName(kind == Kind::Spelling ? QStringLiteral("spellingIssuesPanel") : QStringLiteral("syntaxIssuesPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addWidget(m_summary);
    layout->addWidget(m_tree);
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({tr("Line"), kind == Kind::Spelling ? tr("Word") : tr("Kind"), tr("Message")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(true);
    connect(m_tree, &QTreeWidget::itemClicked, this, &IssuesPanel::jumpTo);
    connect(m_tree, &QTreeWidget::itemActivated, this, &IssuesPanel::jumpTo);
    m_timer.setSingleShot(true);
    m_timer.setInterval(kDelayMs);
    connect(&m_timer, &QTimer::timeout, this, &IssuesPanel::refresh);
}

void IssuesPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    for (const QMetaObject::Connection &connection : std::as_const(m_connections))
        disconnect(connection);
    m_connections.clear();
    disconnect(m_spellConnection);
    m_watchedSpelling = nullptr;
    m_view = view;
    if (view) {
        if (m_kind == Kind::Syntax) {
            m_connections << connect(view->structure(), &DocumentStructure::structureChanged, this, &IssuesPanel::schedule);
        } else {
            m_connections << connect(view->document(), &Document::textEdited, this, &IssuesPanel::schedule)
                          << connect(view->document(), &Document::reset, this, &IssuesPanel::schedule);
            watchSpelling();
        }
    }
    refresh();
}

void IssuesPanel::watchSpelling()
{
    SpellService *spelling = m_view ? m_view->spellService() : nullptr;
    if (spelling == m_watchedSpelling)
        return;
    disconnect(m_spellConnection);
    m_watchedSpelling = spelling;
    if (spelling)
        m_spellConnection = connect(spelling, &SpellService::checked, this, &IssuesPanel::schedule);
}

void IssuesPanel::schedule()
{
    m_timer.start();
}

void IssuesPanel::refreshNow()
{
    m_timer.stop();
    refresh();
}

void IssuesPanel::refresh()
{
    m_tree->clear();
    if (!m_view) {
        m_summary->clear();
        return;
    }
    const Document *document = m_view->document();
    const auto lineOf = [document](qint64 offset) {
        const qint64 line = document->lineOfOffset(offset);
        return line >= 0 ? QString::number(line + 1) : QStringLiteral("…");
    };
    int count = 0;
    bool pending = false;
    QStyle *style = QApplication::style();
    if (m_kind == Kind::Syntax) {
        const std::shared_ptr<const StructureTree> tree = m_view->structure()->tree();
        const bool hints = m_view->settings().showHints;
        if (tree) {
            for (const SyntaxError &error : tree->errors) {
                if (error.severity == SyntaxError::Severity::Hint && !hints)
                    continue;
                if (count++ == kMaxItems)
                    break;
                const QString kind = error.severity == SyntaxError::Severity::Error     ? tr("Error")
                                     : error.severity == SyntaxError::Severity::Warning ? tr("Warning")
                                                                                        : tr("Hint");
                auto *item = new QTreeWidgetItem(m_tree, {lineOf(error.offset), kind, error.message});
                item->setIcon(1, style->standardIcon(error.severity == SyntaxError::Severity::Error ? QStyle::SP_MessageBoxCritical
                                                     : error.severity == SyntaxError::Severity::Warning
                                                         ? QStyle::SP_MessageBoxWarning
                                                         : QStyle::SP_MessageBoxInformation));
                item->setData(0, kOffsetRole, error.offset);
                item->setData(0, kLengthRole, error.length);
            }
        }
        if (!tree && m_view->format() && document->size() > m_view->structure()->maxAnalyzedSize())
            m_summary->setText(tr("No syntax check: the document is above the large-file limit."));
        else
            m_summary->setText(count == 0 ? tr("No syntax errors") : tr("%n problem(s)", nullptr, std::min(count, kMaxItems)));
        return;
    }

    watchSpelling();
    const SpellService *spelling = m_view->spellService();
    if (!spelling || (!spelling->isEnabled() && !spelling->isGrammarEnabled())) {
        m_summary->setText(tr("Spelling is off (F7 switches it on)."));
        return;
    }
    for (const EditorView::SpellingIssue &issue : m_view->spellingIssues(kMaxSpellingBytes, &pending)) {
        if (count++ == kMaxItems)
            break;
        auto *item = new QTreeWidgetItem(m_tree, {lineOf(issue.offset), issue.text,
                                                  issue.grammar ? issue.message : tr("Unknown word")});
        item->setData(0, kOffsetRole, issue.offset);
        item->setData(0, kLengthRole, issue.length);
    }
    QString text = count == 0 ? tr("No spelling or grammar mistakes") : tr("%n mistake(s)", nullptr, std::min(count, kMaxItems));
    if (pending)
        text += QStringLiteral(" ") + tr("(still checking …)");
    if (document->size() > kMaxSpellingBytes)
        text += QStringLiteral(" ") + tr("(first %1 MB)").arg(kMaxSpellingBytes / (1024 * 1024));
    m_summary->setText(text);
}

void IssuesPanel::jumpTo(QTreeWidgetItem *item)
{
    if (!m_view || !item)
        return;
    const qint64 offset = std::clamp<qint64>(item->data(0, kOffsetRole).toLongLong(), 0, m_view->document()->size());
    const qint64 end = std::min<qint64>(offset + item->data(0, kLengthRole).toLongLong(), m_view->document()->size());
    m_view->setSelection(offset, end);
    m_view->setFocus();
}

} // namespace wplus
