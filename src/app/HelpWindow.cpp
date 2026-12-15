#include "app/HelpWindow.h"

#include "app/ThemedIcons.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "wplus/PluginApi.h"

#include <QAction>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QHash>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kPathRole = Qt::UserRole;
constexpr int kLineRole = Qt::UserRole + 1;
constexpr int kStartRole = Qt::UserRole + 2;
constexpr int kEndRole = Qt::UserRole + 3;
constexpr int kMaxHits = 300;

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool samePath(const QString &a, const QString &b)
{
    return QFileInfo(a).canonicalFilePath() == QFileInfo(b).canonicalFilePath();
}

} // namespace

HelpWindow::HelpWindow(const QString &folder, Hooks hooks, QWidget *parent)
    : QMainWindow(parent)
    , m_folder(folder)
    , m_hooks(std::move(hooks))
    , m_pages(readPages(folder))
{
    setObjectName(QStringLiteral("helpWindow"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    setWindowIcon(applicationIcon());
    resize(1300, 850); // the manual's lines (up to 100 characters) fit without wrapping

    QToolBar *bar = addToolBar(tr("Navigation"));
    bar->setObjectName(QStringLiteral("helpToolBar"));
    bar->setMovable(false);
    m_back = bar->addAction(themedIcon(QStringLiteral("go-previous"), QWidget::palette()), tr("Back"), this, &HelpWindow::goBack);
    m_back->setObjectName(QStringLiteral("helpBack"));
    m_back->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    m_forward = bar->addAction(themedIcon(QStringLiteral("go-next"), QWidget::palette()), tr("Forward"), this, &HelpWindow::goForward);
    m_forward->setObjectName(QStringLiteral("helpForward"));
    m_forward->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Right));
    bar->addSeparator();
    m_search = new QLineEdit(bar);
    m_search->setObjectName(QStringLiteral("helpSearch"));
    m_search->setPlaceholderText(tr("Search the manual (Ctrl+F)"));
    m_search->setClearButtonEnabled(true);
    m_search->setMaximumWidth(360);
    bar->addWidget(m_search);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_left = new QStackedWidget(splitter);
    m_contents = new QTreeWidget(m_left);
    m_contents->setObjectName(QStringLiteral("helpContents"));
    m_contents->setHeaderHidden(true);
    m_results = new QTreeWidget(m_left);
    m_results->setObjectName(QStringLiteral("helpResults"));
    m_results->setHeaderHidden(true);
    m_left->addWidget(m_contents);
    m_left->addWidget(m_results);
    m_viewHolder = new QWidget(splitter);
    auto *holderLayout = new QVBoxLayout(m_viewHolder);
    holderLayout->setContentsMargins(0, 0, 0, 0);
    splitter->addWidget(m_left);
    splitter->addWidget(m_viewHolder);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({270, 1030});
    setCentralWidget(splitter);

    buildContents();
    const auto openItem = [this](QTreeWidgetItem *item) {
        if (!item || item->data(0, kPathRole).toString().isEmpty())
            return;
        showPage(item->data(0, kPathRole).toString(), {}, item->data(0, kLineRole).toLongLong());
        if (item->data(0, kEndRole).toLongLong() > item->data(0, kStartRole).toLongLong() && m_view) // a search hit
            m_view->setSelection(item->data(0, kStartRole).toLongLong(), item->data(0, kEndRole).toLongLong());
    };
    connect(m_contents, &QTreeWidget::itemClicked, this, openItem);
    connect(m_results, &QTreeWidget::itemClicked, this, openItem);
    connect(m_contents, &QTreeWidget::itemActivated, this, openItem);
    connect(m_results, &QTreeWidget::itemActivated, this, openItem);
    auto *delay = new QTimer(this);
    delay->setSingleShot(true);
    delay->setInterval(250);
    connect(delay, &QTimer::timeout, this, &HelpWindow::runSearch);
    connect(m_search, &QLineEdit::textChanged, delay, qOverload<>(&QTimer::start));
    connect(m_search, &QLineEdit::returnPressed, this, &HelpWindow::runSearch);
    updateNavigation();
}

HelpWindow::~HelpWindow() = default;

std::vector<HelpWindow::Heading> HelpWindow::headingsOf(const QByteArray &text)
{
    static const QRegularExpression heading(QStringLiteral("^(#{1,6})\\s+(.*?)\\s*#*\\s*$"));
    std::vector<Heading> headings;
    bool fence = false;
    qint64 line = 0;
    for (const QByteArray &raw : text.split('\n')) {
        const QString row = QString::fromUtf8(raw).trimmed();
        if (row.startsWith(QLatin1String("```")) || row.startsWith(QLatin1String("~~~")))
            fence = !fence;
        else if (!fence && row.startsWith(QLatin1Char('#')))
            if (const QRegularExpressionMatch m = heading.match(row); m.hasMatch())
                headings.push_back({int(m.capturedLength(1)), m.captured(2), line});
        ++line;
    }
    return headings;
}

QString HelpWindow::parentOf(const QByteArray &text)
{
    // Only the first line that is not empty, and only when it comes before the title.
    for (const QByteArray &raw : text.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1Char('#')))
            return {};
        static const QRegularExpression link(QStringLiteral("\\]\\(([^)#\\s]+\\.md)\\)"));
        QString last;
        for (QRegularExpressionMatchIterator it = link.globalMatch(line); it.hasNext();)
            last = it.next().captured(1);
        return last;
    }
    return {};
}

std::vector<HelpWindow::Page> HelpWindow::readPages(const QString &folder)
{
    std::vector<Page> pages;
    const QString start = QDir(folder).filePath(QStringLiteral("README.md"));
    const auto add = [&](const QString &path) {
        for (const Page &page : pages)
            if (samePath(page.path, path))
                return;
        if (!QFileInfo(path).isFile())
            return;
        Page page;
        page.path = QFileInfo(path).absoluteFilePath();
        const QByteArray text = readFile(path);
        page.headings = headingsOf(text);
        if (const QString parent = parentOf(text); !parent.isEmpty()) {
            const QString parentPath = QFileInfo(QFileInfo(path).dir().filePath(parent)).absoluteFilePath();
            if (!samePath(parentPath, start))
                page.parent = parentPath;
        }
        page.title = !page.headings.empty() && page.headings.front().level == 1 ? page.headings.front().text
                                                                                 : QFileInfo(path).completeBaseName();
        pages.push_back(std::move(page));
    };
    add(start);
    // The chapters in the order the overview links them.
    static const QRegularExpression link(QStringLiteral("\\]\\(([^)#\\s]+\\.md)(?:#[^)]*)?\\)"));
    const QString overview = QString::fromUtf8(readFile(start));
    for (QRegularExpressionMatchIterator it = link.globalMatch(overview); it.hasNext();) {
        const QString target = it.next().captured(1);
        if (!target.contains(QLatin1String("://")))
            add(QDir(folder).filePath(target));
    }
    // Pages nobody links to come last.
    for (const QFileInfo &info : QDir(folder).entryInfoList({QStringLiteral("*.md")}, QDir::Files, QDir::Name))
        add(info.absoluteFilePath());
    return pages;
}

void HelpWindow::buildContents()
{
    m_contents->clear();
    QHash<QString, QTreeWidgetItem *> items; // page path: its item
    for (const Page &page : m_pages) {
        // A page with a chapter above it goes below that chapter's headings.
        QTreeWidgetItem *above = page.parent.isEmpty() ? nullptr : items.value(QFileInfo(page.parent).canonicalFilePath());
        auto *chapter = above ? new QTreeWidgetItem(above, {page.title}) : new QTreeWidgetItem(m_contents, {page.title});
        items.insert(QFileInfo(page.path).canonicalFilePath(), chapter);
        chapter->setData(0, kPathRole, page.path);
        chapter->setData(0, kLineRole, qint64(0));
        QTreeWidgetItem *section = nullptr;
        for (const Heading &heading : page.headings) {
            if (heading.level <= 1 || heading.level > 3)
                continue;
            QTreeWidgetItem *parent = heading.level == 3 && section ? section : chapter;
            auto *item = new QTreeWidgetItem(parent, {heading.text});
            item->setData(0, kPathRole, page.path);
            item->setData(0, kLineRole, heading.line);
            if (heading.level == 2)
                section = item;
        }
    }
}

std::vector<HelpWindow::Hit> HelpWindow::search(const QString &text) const
{
    std::vector<Hit> hits;
    const QString wanted = text.trimmed();
    if (wanted.isEmpty())
        return hits;
    for (int p = 0; p < int(m_pages.size()) && int(hits.size()) < kMaxHits; ++p) {
        const QByteArray content = readFile(m_pages[size_t(p)].path);
        qint64 offset = 0;
        qint64 line = 0;
        for (const QByteArray &raw : content.split('\n')) {
            const QString row = QString::fromUtf8(raw);
            if (const qsizetype at = row.indexOf(wanted, 0, Qt::CaseInsensitive); at >= 0) {
                const qint64 start = offset + row.first(at).toUtf8().size();
                const qint64 end = start + row.sliced(at, wanted.size()).toUtf8().size();
                hits.push_back({p, line, start, end, row.trimmed()});
                if (int(hits.size()) >= kMaxHits)
                    break;
            }
            offset += raw.size() + 1;
            ++line;
        }
    }
    return hits;
}

void HelpWindow::runSearch()
{
    const QString text = m_search->text().trimmed();
    if (text.isEmpty()) {
        m_left->setCurrentWidget(m_contents);
        return;
    }
    m_results->clear();
    QTreeWidgetItem *chapter = nullptr;
    int chapterPage = -1;
    const std::vector<Hit> hits = search(text);
    for (const Hit &hit : hits) {
        const Page &page = m_pages[size_t(hit.page)];
        if (hit.page != chapterPage) {
            chapter = new QTreeWidgetItem(m_results, {page.title});
            chapter->setData(0, kPathRole, page.path);
            chapter->setData(0, kLineRole, qint64(0));
            chapterPage = hit.page;
        }
        QString shown = hit.text;
        if (shown.size() > 90)
            shown = shown.first(87) + QStringLiteral("...");
        auto *item = new QTreeWidgetItem(chapter, {shown});
        item->setToolTip(0, hit.text);
        item->setData(0, kPathRole, page.path);
        item->setData(0, kLineRole, hit.line);
        item->setData(0, kStartRole, hit.start);
        item->setData(0, kEndRole, hit.end);
    }
    if (hits.empty())
        new QTreeWidgetItem(m_results, {tr("Nothing found")});
    m_results->expandAll();
    m_left->setCurrentWidget(m_results);
}

HelpWindow::Place HelpWindow::here() const
{
    return {m_path, m_view ? std::max<qint64>(0, m_view->firstVisibleLine()) : 0};
}

bool HelpWindow::showPage(const QString &path, const QString &heading, qint64 line)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (!QFileInfo(absolute).isFile())
        return false;
    if (!m_navigating && m_view) {
        m_backStack.push_back(here());
        m_forwardStack.clear();
    }
    if (!m_view || !samePath(absolute, m_path)) {
        auto *document = new Document;
        if (!document->load(absolute)) {
            delete document;
            return false;
        }
        document->setWriteProtected(true); // the program's own files
        auto *view = new EditorView(document);
        document->setParent(view);
        if (m_hooks.prepare)
            m_hooks.prepare(view);
        view->setTheme(m_theme);
        if (m_hooks.formatFor)
            view->setFormat(m_hooks.formatFor(absolute, document->read(0, 64 * 1024)));
        view->setReadingView(true);
        view->setReadingGutter(false);
        connect(view, &EditorView::linkActivated, this, &HelpWindow::openLink);
        connect(view, &EditorView::linkSourceRequested, this, [this](const QUrl &url) {
            if (m_hooks.openElsewhere)
                m_hooks.openElsewhere(url);
        });
        if (m_view) {
            m_viewHolder->layout()->removeWidget(m_view);
            m_view->hide();
            m_view->deleteLater();
        }
        m_viewHolder->layout()->addWidget(view);
        m_view = view;
        m_path = absolute;
    }
    EditorView *view = m_view;
    if (!heading.isEmpty()) {
        view->structure()->whenReady(view, [view, heading] { view->openLink(QLatin1Char('#') + heading); });
    } else if (line >= 0) {
        view->setSelection(0, 0);
        view->scrollToLine(std::max<qint64>(0, line - 1));
    }
    const auto page = std::find_if(m_pages.begin(), m_pages.end(), [&](const Page &p) { return samePath(p.path, absolute); });
    const QString title = page != m_pages.end() ? page->title : QFileInfo(absolute).completeBaseName();
    setWindowTitle(tr("%1 - w+ User Manual").arg(title));
    selectInContents();
    updateNavigation();
    view->setFocus();
    return true;
}

void HelpWindow::selectInContents()
{
    // The page's own item: the one at line 0 (headings have their line).
    for (QTreeWidgetItemIterator it(m_contents); *it; ++it) {
        QTreeWidgetItem *chapter = *it;
        if (chapter->data(0, kLineRole).toLongLong() == 0 && samePath(chapter->data(0, kPathRole).toString(), m_path)) {
            const QSignalBlocker block(m_contents);
            m_contents->setCurrentItem(chapter);
            for (QTreeWidgetItem *open = chapter; open; open = open->parent())
                open->setExpanded(true);
            return;
        }
    }
}

void HelpWindow::openLink(const QUrl &url)
{
    if (url.isLocalFile()) {
        const QString path = url.toLocalFile();
        const QString folder = QFileInfo(m_folder).canonicalFilePath();
        const QString file = QFileInfo(path).canonicalFilePath();
        const bool inManual = !folder.isEmpty() && file.startsWith(folder + QLatin1Char('/'));
        if (QFileInfo(path).isDir())
            return;
        if (inManual && path.endsWith(QLatin1String(".md"), Qt::CaseInsensitive)) {
            showPage(path, url.fragment());
            return;
        }
    }
    if (m_hooks.openElsewhere)
        m_hooks.openElsewhere(url);
}

void HelpWindow::goBack()
{
    if (m_backStack.empty())
        return;
    const Place place = m_backStack.back();
    m_backStack.pop_back();
    m_forwardStack.push_back(here());
    m_navigating = true;
    showPage(place.path, {}, place.line + 1);
    m_navigating = false;
}

void HelpWindow::goForward()
{
    if (m_forwardStack.empty())
        return;
    const Place place = m_forwardStack.back();
    m_forwardStack.pop_back();
    m_backStack.push_back(here());
    m_navigating = true;
    showPage(place.path, {}, place.line + 1);
    m_navigating = false;
}

void HelpWindow::updateNavigation()
{
    m_back->setEnabled(!m_backStack.empty());
    m_forward->setEnabled(!m_forwardStack.empty());
}

void HelpWindow::setTheme(const EditorTheme &theme)
{
    m_theme = theme;
    if (m_view)
        m_view->setTheme(theme);
}

void HelpWindow::reapply()
{
    if (m_view && m_hooks.prepare) {
        m_hooks.prepare(m_view);
        m_view->setTheme(m_theme);
    }
}

void HelpWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Find)) {
        m_search->setFocus();
        m_search->selectAll();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_search->hasFocus()) {
        m_search->clear();
        if (m_view)
            m_view->setFocus();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

} // namespace wplus
