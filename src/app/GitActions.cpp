#include "GitActions.h"

#include "app/MainWindow.h"
#include "app/ProgressCenter.h"
#include "app/ThemedIcons.h"
#include "core/Document.h"
#include "core/Encoding.h"
#include "core/TextDiff.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QThreadPool>

namespace wplus {

namespace {

constexpr int kDiffDelayMs = 300;             // after typing, the change bar follows
constexpr qint64 kMaxChangeBarBytes = 8 * 1024 * 1024; // larger documents: no change bar against Git

// A status letter for people: "M" -> "changed", ...
QString describe(const Git::StatusEntry &entry)
{
    if (entry.untracked())
        return GitActions::tr("new, not in Git");
    if (entry.conflicted())
        return GitActions::tr("conflict");
    const char state = entry.worktree != ' ' ? entry.worktree : entry.index;
    QString text;
    switch (state) {
    case 'M': text = GitActions::tr("changed"); break;
    case 'A': text = GitActions::tr("added"); break;
    case 'D': text = GitActions::tr("deleted"); break;
    case 'R': text = GitActions::tr("renamed"); break;
    case 'C': text = GitActions::tr("copied"); break;
    case 'T': text = GitActions::tr("type changed"); break;
    default: text = QString(QLatin1Char(state));
    }
    if (entry.staged())
        text += GitActions::tr(" (staged)");
    return text;
}

// The bytes of a file in Git as the document holds them in memory: without BOM, UTF-16/32 as
// UTF-8.
std::optional<QByteArray> toMemory(QByteArray bytes, TextEncoding encoding)
{
    const QByteArray bom = bomBytes(TextEncoding{encoding.encoding, true});
    if (!bom.isEmpty() && bytes.startsWith(bom))
        bytes.remove(0, bom.size());
    if (isByteCompatible(encoding.encoding))
        return bytes;
    QByteArray lossy;
    if (auto utf8 = convertToUtf8(bytes, encoding.encoding, &lossy))
        return utf8;
    return lossy;
}

} // namespace

struct GitActions::Tracked
{
    QString root;
    QString path;                       // relative, '/' separated
    std::optional<QByteArray> head;     // the last commit's version in memory form; nullopt: not in HEAD
    bool headLoaded = false;
    QTimer *timer = nullptr;
    quint64 generation = 0;             // newer edits make older results void
    QMetaObject::Connection edits;
    std::shared_ptr<const DiffResult> diff; // the last commit against the text (maps lines)
    std::vector<Git::BlameLine> blame;      // of the last commit's version
    enum class Blame { None, Loading, Loaded } blameState = Blame::None;
    bool annotate = false; // the blame column is shown
};

GitActions::GitActions(MainWindow *window, QMenuBar *menuBar, QAction *before)
    : QObject(window)
    , m_window(window)
    , m_menu(new QMenu(tr("&Git"), window))
    , m_runner(new Git::Runner(this))
{
    m_menu->setObjectName(QStringLiteral("gitMenu"));
    menuBar->insertMenu(before, m_menu);
    m_menu->menuAction()->setVisible(false); // until a document in a repository is active
    connect(m_runner, &Git::Runner::blocked, this, [this](const QString &root, const QStringList &keys) {
        m_window->statusBar()->showMessage(tr("Git is not used in %1: its configuration would start programs (%2).")
                                               .arg(QDir::toNativeSeparators(root), keys.join(QStringLiteral(", "))),
                                           15000);
    });
    const auto make = [this](const char *name, const QString &text, const char *icon, auto slot) {
        QAction *action = m_menu->addAction(text);
        action->setObjectName(QString::fromLatin1(name));
        if (icon)
            action->setIcon(themedIcon(QString::fromLatin1(icon), m_window->palette()));
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    m_status = make("gitStatus", tr("&Status..."), nullptr, [this] { showStatus(); });
    m_commit = make("gitCommit", tr("&Commit..."), "document-save", [this] { showCommit(); });
    m_menu->addSeparator();
    m_pull = make("gitPull", tr("&Pull"), "go-down", [this] { remote(QStringLiteral("pull")); });
    m_fetch = make("gitFetch", tr("&Fetch"), "view-refresh", [this] { remote(QStringLiteral("fetch")); });
    m_push = make("gitPush", tr("P&ush"), "go-up", [this] { remote(QStringLiteral("push")); });
    m_menu->addSeparator();
    m_branch = make("gitBranch", tr("Switch &Branch..."), nullptr, [this] { showBranches(); });
    m_menu->addSeparator();
    m_compare = make("gitCompare", tr("Compare with &Last Commit"), nullptr, [this] {
        if (m_current)
            compareWithRevision(m_current, QStringLiteral("HEAD"));
    });
    m_history = make("gitHistory", tr("File &History..."), nullptr, [this] { showHistory(); });
    m_blame = make("gitBlame", tr("Bl&ame (Who Changed Which Line)"), nullptr, [this] { showBlame(); });
    m_annotate = make("gitAnnotate", tr("Show &Annotations (Blame Column)"), nullptr, [this](bool on) {
        const auto tracked = m_current ? m_tracked.value(m_current->document()) : nullptr;
        if (!tracked) {
            m_annotate->setChecked(false);
            return;
        }
        tracked->annotate = on;
        updateAnnotations(m_current->document());
    });
    m_annotate->setCheckable(true);
    m_menu->addSeparator();
    m_stage = make("gitStage", tr("S&tage File"), "list-add", [this] {
        if (m_current)
            stage(m_current->document()->filePath(), true);
    });
    m_unstage = make("gitUnstage", tr("U&nstage File"), "list-remove", [this] {
        if (m_current)
            stage(m_current->document()->filePath(), false);
    });
    m_discard = make("gitDiscard", tr("&Discard Changes to File..."), "edit-undo", [this] {
        if (!m_current)
            return;
        const QString path = m_current->document()->filePath();
        if (QMessageBox::question(m_window, tr("Discard Changes"),
                                  tr("Set %1 back to the last commit? All changes since then are lost, also unsaved ones.")
                                      .arg(QFileInfo(path).fileName()))
            != QMessageBox::Yes)
            return;
        discard(path);
    });
}

GitActions::~GitActions()
{
    *m_alive = false;
}

void GitActions::setOptions(const Options &options)
{
    const bool changeBarChanged = options.changeBar != m_options.changeBar || options.blame != m_options.blame
                                  || (m_options.protect && !options.protect);
    m_options = options;
    m_runner->setProtected(options.protect);
    updateMenu();
    if (changeBarChanged) {
        for (const QPointer<EditorView> &view : m_views)
            if (view && !m_options.changeBar)
                view->setVersionChanges({});
        if (m_options.changeBar || m_options.blame) {
            for (const QPointer<EditorView> &view : m_views)
                if (view)
                    lookUp(view);
        }
    }
}

QString GitActions::relative(const QString &root, const QString &filePath) const
{
    return QDir(root).relativeFilePath(QFileInfo(filePath).absoluteFilePath());
}

QString GitActions::rootOf(const QString &filePath)
{
    // Known from the lookup; otherwise ask the file system (a command on a file, rarely).
    const QString folder = QFileInfo(filePath).absolutePath();
    if (auto it = m_rootOfFolder.constFind(folder); it != m_rootOfFolder.constEnd())
        return *it;
    const QString root = Git::repositoryRoot(filePath);
    m_rootOfFolder.insert(folder, root);
    return root;
}

void GitActions::setCurrent(EditorView *view)
{
    m_current = view;
    if (view) // a tab without a document keeps the last repository for its commands
        m_root.clear();
    updateMenu();
    if (view)
        lookUp(view);
}

void GitActions::addView(EditorView *view)
{
    if (!view || m_views.contains(view))
        return;
    // Old versions (history preview, compare tabs) are no files of the repository.
    if (m_versions && view->document()->filePath().startsWith(m_versions->path() + QLatin1Char('/')))
        return;
    m_views.append(view);
    connect(view, &QObject::destroyed, this, [this] { m_views.removeAll(nullptr); });
    view->setGutterToolTip([this, guard = QPointer<EditorView>(view)](qint64 line) {
        return guard ? blameToolTip(guard, line) : QString();
    });
    connect(view, &EditorView::annotationClicked, this, [this, view](qint64 line) {
        // The commit of the line in the history window.
        const auto &annotations = view->lineAnnotations();
        if (line < 0 || line >= qint64(annotations.size()) || annotations[size_t(line)].key.isEmpty())
            return;
        if (m_current != view)
            setCurrent(view);
        showHistory(annotations[size_t(line)].key);
    });
    connect(view->document(), &Document::filePathChanged, this, [this, view = QPointer<EditorView>(view)] {
        if (view)
            lookUp(view);
    });
    lookUp(view);
}

void GitActions::lookUp(EditorView *view)
{
    if (!view || (!m_options.enabled && !m_options.changeBar && !m_options.blame))
        return;
    const QString path = view->document()->filePath();
    if (path.isEmpty())
        return;
    const QString folder = QFileInfo(path).absolutePath();
    const auto apply = [this, view = QPointer<EditorView>(view)](const QString &root) {
        if (!view)
            return;
        if (view == m_current) {
            m_root = root;
            updateMenu();
        }
        Document *document = view->document();
        if (root.isEmpty() || (!m_options.changeBar && !m_options.blame) || document->size() > kMaxChangeBarBytes) {
            view->setVersionChanges({});
            return;
        }
        auto &tracked = m_tracked[document];
        if (!tracked || tracked->root != root || tracked->path != relative(root, document->filePath())) {
            if (tracked && tracked->timer)
                tracked->timer->deleteLater();
            if (tracked)
                disconnect(tracked->edits);
            tracked = std::make_shared<Tracked>();
            tracked->root = root;
            tracked->path = relative(root, document->filePath());
            tracked->timer = new QTimer(this);
            tracked->timer->setSingleShot(true);
            tracked->timer->setInterval(kDiffDelayMs);
            connect(tracked->timer, &QTimer::timeout, this, [this, document] { computeDiff(document); });
            tracked->edits = connect(document, &Document::contentsChanged, this, [this, document] { scheduleDiff(document); });
            connect(document, &QObject::destroyed, this, [this, document] {
                if (auto it = m_tracked.find(document); it != m_tracked.end()) {
                    if (it.value()->timer)
                        it.value()->timer->deleteLater();
                    m_tracked.erase(it);
                }
            });
            loadHead(document);
        } else {
            computeDiff(document);
        }
        if (view == m_current)
            updateMenu();
    };
    if (auto it = m_rootOfFolder.constFind(folder); it != m_rootOfFolder.constEnd()) {
        if (!it->isEmpty() && !Git::executable().isEmpty())
            apply(*it);
        else
            apply({});
        return;
    }
    // Off the GUI thread: finding git walks PATH, the folders may be on a network drive.
    const QPointer<GitActions> self(this);
    QThreadPool::globalInstance()->start([self, path, folder, apply] {
        QString root = Git::repositoryRoot(path);
        if (!root.isEmpty() && Git::executable().isEmpty())
            root.clear();
        QMetaObject::invokeMethod(qApp, [self, folder, apply, root] {
            if (!self)
                return;
            self->m_rootOfFolder.insert(folder, root);
            apply(root);
        }, Qt::QueuedConnection);
    });
}

void GitActions::updateMenu()
{
    const bool there = m_options.enabled && !m_root.isEmpty() && m_current;
    m_menu->menuAction()->setVisible(there);
    for (QAction *action : m_menu->actions())
        action->setEnabled(there);
    if (there && m_current->document()->filePath().isEmpty())
        for (QAction *action : {m_compare, m_history, m_blame, m_stage, m_unstage, m_discard})
            action->setEnabled(false);
    const auto tracked = there ? m_tracked.value(m_current->document()) : nullptr;
    m_annotate->setEnabled(tracked != nullptr);
    m_annotate->setChecked(tracked && tracked->annotate);
}

void GitActions::runIn(const QString &root, const QStringList &arguments, Done done, const QByteArray &input, const QString &progress)
{
    QPointer<ProgressTask> task;
    if (!progress.isEmpty() && m_window->progress()) {
        task = m_window->progress()->begin(progress);
        task->setRange(0);
    }
    m_runner->run(root, arguments, [done, task](const Git::Result &result) {
        if (task) {
            if (result.ok())
                task->finish();
            else
                task->fail(result.message().section(QLatin1Char('\n'), 0, 0));
        }
        if (done)
            done(result);
    }, input);
}

void GitActions::showError(const QString &title, const Git::Result &result)
{
    QMessageBox box(QMessageBox::Warning, title, tr("Git reported a problem:"), QMessageBox::Ok, m_window);
    box.setInformativeText(result.message());
    box.setObjectName(QStringLiteral("gitError"));
    box.exec();
}

bool GitActions::saveDocumentsIn(const QString &root, const QString &title)
{
    // Git works on the files: changed documents in the repository are saved first (on request).
    std::vector<EditorView *> unsaved;
    for (const QPointer<EditorView> &view : m_views) {
        if (!view || !view->document()->isModified() || view->document()->filePath().isEmpty())
            continue;
        if (!QFileInfo(view->document()->filePath()).absoluteFilePath().startsWith(root + QLatin1Char('/')))
            continue;
        if (std::none_of(unsaved.begin(), unsaved.end(), [&](EditorView *v) { return v->document() == view->document(); }))
            unsaved.push_back(view);
    }
    if (unsaved.empty())
        return true;
    const auto answer = QMessageBox::question(m_window, title,
                                              tr("%n document(s) in the repository have unsaved changes. Save them first?", nullptr, int(unsaved.size())),
                                              QMessageBox::Save | QMessageBox::Ignore | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save)
        for (EditorView *view : unsaved)
            if (!m_window->save(view))
                return false;
    return true;
}

void GitActions::afterChange(const QString &root, bool filesChanged)
{
    // The last commit may be another one now: every document of the repository loads it again.
    for (auto it = m_tracked.begin(); it != m_tracked.end(); ++it)
        if (it.value()->root == root)
            loadHead(it.key());
    if (!filesChanged)
        return;
    // The user asked for it in w+: unchanged documents of the repository take the new files at
    // once; changed ones get the notice bar as for other programs.
    for (const QPointer<EditorView> &view : m_views) {
        if (!view || view->diff())
            continue;
        Document *document = view->document();
        const QString path = QFileInfo(document->filePath()).absoluteFilePath();
        if (document->filePath().isEmpty() || !path.startsWith(root + QLatin1Char('/')) || document->isModified())
            continue;
        if (document->diskChange() != Document::DiskChange::None && document->diskChange() != Document::DiskChange::Removed)
            m_window->reloadFromDisk(view);
    }
    m_window->checkExternalChanges();
}

// ---------------------------------------------------------------- change bar

void GitActions::loadHead(Document *document)
{
    auto it = m_tracked.find(document);
    if (it == m_tracked.end())
        return;
    std::shared_ptr<Tracked> tracked = it.value();
    const TextEncoding encoding = document->encoding();
    runIn(tracked->root, {QStringLiteral("show"), QStringLiteral("HEAD:") + tracked->path},
          [this, document, tracked, encoding, alive = m_alive](const Git::Result &result) {
              if (!*alive || m_tracked.value(document) != tracked)
                  return;
              tracked->headLoaded = true;
              tracked->head = result.ok() ? toMemory(result.output, encoding) : std::nullopt;
              tracked->blameState = Tracked::Blame::None; // another commit: blamed again when asked
              tracked->blame.clear();
              computeDiff(document);
          });
}

void GitActions::scheduleDiff(Document *document)
{
    if (const auto tracked = m_tracked.value(document)) {
        ++tracked->generation;
        tracked->timer->start();
    }
}

void GitActions::computeDiff(Document *document)
{
    const auto tracked = m_tracked.value(document);
    if (!tracked || !tracked->headLoaded)
        return;
    const auto viewsOf = [this, document] {
        std::vector<EditorView *> out;
        for (const QPointer<EditorView> &view : m_views)
            if (view && view->document() == document && !view->diff())
                out.push_back(view);
        return out;
    };
    if (!tracked->head || document->size() > kMaxChangeBarBytes) { // not committed yet: no marks
        for (EditorView *view : viewsOf())
            view->setVersionChanges({});
        updateAnnotations(document);
        return;
    }
    const quint64 generation = ++tracked->generation;
    const QByteArray head = *tracked->head;
    const QByteArray now = document->read(0, document->size());
    const QPointer<GitActions> self(this);
    QThreadPool::globalInstance()->start([self, head, now, tracked, generation, viewsOf, document] {
        std::vector<EditorView::VersionChange> changes;
        auto shared = std::make_shared<DiffResult>(TextDiff::compare(head, now));
        const DiffResult &diff = *shared;
        using Kind = EditorView::VersionChange::Kind;
        for (const DiffBlock &block : diff.blocks) {
            switch (block.kind) {
            case DiffBlock::Kind::Equal: break;
            case DiffBlock::Kind::Inserted: changes.push_back({Kind::Added, block.rightLine, block.rightCount}); break;
            case DiffBlock::Kind::Changed: changes.push_back({Kind::Modified, block.rightLine, block.rightCount}); break;
            case DiffBlock::Kind::Deleted: changes.push_back({Kind::Deleted, block.rightLine, 0}); break;
            }
        }
        if (!diff.complete)
            changes.clear();
        QMetaObject::invokeMethod(qApp, [self, changes = std::move(changes), tracked, generation, viewsOf, shared, document] {
            if (!self || tracked->generation != generation)
                return; // typed again meanwhile
            tracked->diff = shared->complete ? shared : nullptr;
            for (EditorView *view : viewsOf())
                view->setVersionChanges(self->m_options.changeBar ? changes : std::vector<EditorView::VersionChange>{});
            if (self->m_tracked.value(document) == tracked)
                self->updateAnnotations(document);
        }, Qt::QueuedConnection);
    });
}

void GitActions::refreshChangeBars()
{
    for (auto it = m_tracked.begin(); it != m_tracked.end(); ++it)
        loadHead(it.key());
}

// ---------------------------------------------------------------- blame over the line numbers

QString GitActions::blameToolTip(EditorView *view, qint64 line)
{
    if (!m_options.blame || !view)
        return {};
    Document *document = view->document();
    const std::shared_ptr<Tracked> tracked = m_tracked.value(document);
    if (!tracked || !tracked->headLoaded)
        return {};
    if (!tracked->head)
        return tr("<b>Not committed yet</b><br>The file is not in the last commit.");
    // The line in the last commit's version: changed lines are not committed yet.
    qint64 headLine = line;
    if (tracked->diff) {
        const int block = tracked->diff->blockAt(line, false);
        if (block >= 0 && tracked->diff->blocks[size_t(block)].kind != DiffBlock::Kind::Equal)
            return tr("<b>Not committed yet</b><br>The line changed since the last commit.");
        headLine = tracked->diff->mapLine(line, false);
    } else if (document->isModified()) {
        return {};
    }
    loadBlame(tracked, document);
    if (tracked->blameState != Tracked::Blame::Loaded)
        return tr("<i>Git blame is loading…</i>");
    if (headLine < 0 || headLine >= qint64(tracked->blame.size()))
        return {};
    const Git::BlameLine &blame = tracked->blame[size_t(headLine)];
    const Git::Commit &commit = blame.commit;
    // The whole message, fetched once per commit.
    QString message = m_messages.value(commit.hash);
    if (!m_messages.contains(commit.hash)) {
        m_messages.insert(commit.hash, QString());
        const QPointer<EditorView> guard(view);
        const QString hash = commit.hash;
        runIn(tracked->root, {QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--format=%B"), hash},
              [this, hash, guard](const Git::Result &result) {
                  m_messages.insert(hash, result.ok() ? QString::fromUtf8(result.output).trimmed() : QString());
                  if (guard)
                      guard->refreshGutterToolTip();
              });
    }
    if (message.isEmpty())
        message = commit.subject;
    const QLocale locale;
    const QDateTime when = commit.date.toLocalTime();
    const qint64 days = when.date().daysTo(QDate::currentDate());
    const QString ago = days <= 0 ? tr("today") : days == 1 ? tr("yesterday") : tr("%n day(s) ago", nullptr, int(days));
    QString html = QStringLiteral("<b>%1</b>").arg(commit.author.toHtmlEscaped());
    if (!commit.email.isEmpty())
        html += QStringLiteral(" &lt;%1&gt;").arg(commit.email.toHtmlEscaped());
    html += QStringLiteral("<br>%1 (%2)<br>").arg(locale.toString(when, QLocale::ShortFormat), ago);
    html += tr("Commit %1").arg(QStringLiteral("<code>%1</code>").arg(commit.hash.left(10)));
    QStringList lines = message.split(QLatin1Char('\n'));
    const bool cut = lines.size() > 12;
    lines = lines.mid(0, 12);
    html += QStringLiteral("<p>%1%2</p>").arg(lines.join(QLatin1Char('\n')).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")),
                                              cut ? QStringLiteral("<br>…") : QString());
    const auto issues = Git::issueReferences(message, m_webOf.value(tracked->root), m_options.issueUrl);
    if (!issues.empty()) {
        QStringList parts;
        for (const Git::IssueReference &issue : issues)
            parts << (issue.url.isEmpty() ? issue.text.toHtmlEscaped() : QStringLiteral("%1 – %2").arg(issue.text.toHtmlEscaped(), issue.url.toHtmlEscaped()));
        html += tr("Issues: %1").arg(parts.join(QStringLiteral("<br>")));
    }
    return html;
}

void GitActions::loadBlame(const std::shared_ptr<Tracked> &tracked, Document *document)
{
    if (tracked->blameState != Tracked::Blame::None)
        return;
    tracked->blameState = Tracked::Blame::Loading;
    runIn(tracked->root, {QStringLiteral("blame"), QStringLiteral("--porcelain"), QStringLiteral("HEAD"), QStringLiteral("--"), tracked->path},
          [this, tracked, document, alive = m_alive](const Git::Result &result) {
              tracked->blameState = Tracked::Blame::Loaded;
              if (result.ok())
                  tracked->blame = Git::parseBlame(result.output);
              if (!*alive || m_tracked.value(document) != tracked)
                  return;
              for (const QPointer<EditorView> &view : std::as_const(m_views))
                  if (view && view->document() == document)
                      view->refreshGutterToolTip();
              updateAnnotations(document);
          });
    if (!m_webOf.contains(tracked->root)) {
        m_webOf.insert(tracked->root, QString());
        const QString root = tracked->root;
        runIn(root, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin")}, [this, root](const Git::Result &result) {
            if (result.ok())
                m_webOf.insert(root, Git::webAddress(QString::fromUtf8(result.output)));
        });
    }
}

// ---------------------------------------------------------------- the blame column

void GitActions::updateAnnotations(Document *document)
{
    const std::shared_ptr<Tracked> tracked = m_tracked.value(document);
    std::vector<EditorView::LineAnnotation> lines;
    const auto apply = [this, document](const std::vector<EditorView::LineAnnotation> &annotations) {
        for (const QPointer<EditorView> &view : std::as_const(m_views))
            if (view && view->document() == document && !view->diff())
                view->setLineAnnotations(annotations);
    };
    if (!tracked || !tracked->annotate) {
        apply({});
        return;
    }
    if (!tracked->headLoaded || tracked->timer->isActive())
        return; // comes again with the last commit's version or the new diff
    const qint64 count = std::max<qint64>(1, document->lineCount());
    const QString notCommitted = tr("not committed");
    if (!tracked->head) { // a new file
        apply(std::vector<EditorView::LineAnnotation>(size_t(count), EditorView::LineAnnotation{notCommitted, {}, 0}));
        return;
    }
    loadBlame(tracked, document);
    if (tracked->blameState != Tracked::Blame::Loaded)
        return; // comes again when blame is there
    // The last commit's lines: date and author, tinted by age (the newest commit brightest).
    std::vector<QDateTime> dates;
    for (const Git::BlameLine &blame : tracked->blame)
        if (!blame.uncommitted())
            dates.push_back(blame.commit.date);
    std::sort(dates.begin(), dates.end());
    dates.erase(std::unique(dates.begin(), dates.end()), dates.end());
    const QLocale locale;
    std::vector<EditorView::LineAnnotation> head;
    head.reserve(tracked->blame.size());
    for (const Git::BlameLine &blame : tracked->blame) {
        if (blame.uncommitted()) {
            head.push_back({notCommitted, {}, 0});
            continue;
        }
        const Git::Commit &commit = blame.commit;
        const qsizetype rank = std::lower_bound(dates.begin(), dates.end(), commit.date) - dates.begin();
        const float age = dates.size() > 1 ? float(rank) / float(dates.size() - 1) : 1.f;
        head.push_back({locale.toString(commit.date.toLocalTime().date(), QLocale::ShortFormat) + QLatin1Char(' ') + commit.author,
                        commit.hash, age});
    }
    // Onto the current text: lines changed since the commit have none.
    lines.resize(size_t(count));
    if (tracked->diff) {
        for (const DiffBlock &block : tracked->diff->blocks) {
            if (block.kind != DiffBlock::Kind::Equal)
                continue;
            for (qint64 i = 0; i < block.rightCount; ++i) {
                const qint64 to = block.rightLine + i, from = block.leftLine + i;
                if (to < count && from < qint64(head.size()))
                    lines[size_t(to)] = head[size_t(from)];
            }
        }
    } else {
        for (qint64 i = 0; i < count && i < qint64(head.size()); ++i)
            lines[size_t(i)] = head[size_t(i)];
    }
    apply(lines);
}

// ---------------------------------------------------------------- commands

void GitActions::status(std::function<void(const std::vector<Git::StatusEntry> &)> done)
{
    runIn(m_root, {QStringLiteral("status"), QStringLiteral("--porcelain=v1"), QStringLiteral("-z"), QStringLiteral("-uall")},
          [this, done](const Git::Result &result) {
              if (!result.ok()) {
                  showError(tr("Git Status"), result);
                  return;
              }
              done(Git::parseStatus(result.output));
          });
}

void GitActions::commit(const QStringList &paths, const QString &text, bool amend, Done done)
{
    const QString root = m_root;
    // New files first into the index, then exactly these files into the commit (message on stdin).
    QStringList add{QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--")};
    add += paths;
    runIn(root, add, [this, root, paths, text, amend, done](const Git::Result &added) {
        if (!added.ok()) {
            if (done)
                done(added);
            else
                showError(tr("Commit"), added);
            return;
        }
        QStringList arguments{QStringLiteral("commit"), QStringLiteral("-F"), QStringLiteral("-")};
        if (amend)
            arguments << QStringLiteral("--amend");
        arguments << QStringLiteral("--");
        arguments += paths;
        runIn(root, arguments, [this, root, done](const Git::Result &result) {
            if (result.ok()) {
                emit message(tr("Committed: %1").arg(QString::fromUtf8(result.output).section(QLatin1Char('\n'), 0, 0).trimmed()));
                afterChange(root, false);
            } else if (!done) {
                showError(tr("Commit"), result);
            }
            if (done)
                done(result);
        }, text.toUtf8(), tr("Git: committing"));
    });
}

void GitActions::remote(const QString &command, Done done)
{
    const QString root = m_root;
    QStringList arguments{command};
    if (command == QLatin1String("pull"))
        arguments << QStringLiteral("--ff-only"); // never a merge commit or conflicts behind the user's back
    const QString progress = command == QLatin1String("pull")   ? tr("Git: pulling")
                             : command == QLatin1String("push") ? tr("Git: pushing")
                                                                : tr("Git: fetching");
    runIn(root, arguments, [this, root, command, done](const Git::Result &result) {
        if (result.ok()) {
            const QString text = QString::fromUtf8(result.errors + result.output).trimmed().section(QLatin1Char('\n'), -1);
            emit message(text.isEmpty() ? tr("Git %1: done").arg(command) : QStringLiteral("Git %1: %2").arg(command, text));
            afterChange(root, command == QLatin1String("pull"));
        } else if (!done) {
            // A new branch has no upstream yet: offer to push it to origin.
            if (command == QLatin1String("push") && result.errors.contains("--set-upstream")) {
                if (QMessageBox::question(m_window, tr("Push"), tr("The branch is not on the server yet. Push it to \"origin\" and track it there?"))
                    == QMessageBox::Yes)
                    runIn(root, {QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("HEAD")},
                          [this](const Git::Result &r) {
                              if (!r.ok())
                                  showError(tr("Push"), r);
                              else
                                  emit message(tr("Git push: done"));
                          }, {}, tr("Git: pushing"));
            } else {
                showError(tr("Git %1").arg(command), result);
            }
        }
        if (done)
            done(result);
    }, {}, progress);
}

void GitActions::branches(std::function<void(const std::vector<Git::Branch> &)> done)
{
    runIn(m_root, {QStringLiteral("for-each-ref"), QStringLiteral("--format=") + QString::fromLatin1(Git::kBranchFormat),
                   QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")},
          [this, done](const Git::Result &result) {
              if (!result.ok()) {
                  showError(tr("Branches"), result);
                  return;
              }
              done(Git::parseBranches(result.output));
          });
}

void GitActions::switchBranch(const QString &name, bool create, Done done)
{
    const QString root = m_root;
    QStringList arguments{QStringLiteral("switch")};
    if (create)
        arguments << QStringLiteral("-c");
    arguments << name;
    runIn(root, arguments, [this, root, name, done](const Git::Result &result) {
        if (result.ok()) {
            emit message(tr("Switched to branch %1").arg(name));
            afterChange(root, true);
        } else if (!done) {
            showError(tr("Switch Branch"), result);
        }
        if (done)
            done(result);
    });
}

void GitActions::stage(const QString &filePath, bool on, Done done)
{
    const QString root = rootOf(filePath);
    const QStringList arguments = on ? QStringList{QStringLiteral("add"), QStringLiteral("--"), relative(root, filePath)}
                                     : QStringList{QStringLiteral("restore"), QStringLiteral("--staged"), QStringLiteral("--"), relative(root, filePath)};
    runIn(root, arguments, [this, on, filePath, done](const Git::Result &result) {
        if (result.ok())
            emit message((on ? tr("Staged %1") : tr("Unstaged %1")).arg(QFileInfo(filePath).fileName()));
        else if (!done)
            showError(on ? tr("Stage File") : tr("Unstage File"), result);
        if (done)
            done(result);
    });
}

void GitActions::discard(const QString &filePath, Done done)
{
    const QString root = rootOf(filePath);
    runIn(root, {QStringLiteral("restore"), QStringLiteral("--source=HEAD"), QStringLiteral("--staged"), QStringLiteral("--worktree"),
                 QStringLiteral("--"), relative(root, filePath)},
          [this, root, filePath, done](const Git::Result &result) {
              if (result.ok()) {
                  // The open document takes the file as it is now, also over unsaved changes.
                  for (const QPointer<EditorView> &view : m_views) {
                      if (view && QFileInfo(view->document()->filePath()) == QFileInfo(filePath)) {
                          view->document()->reload();
                          break;
                      }
                  }
                  emit message(tr("Discarded the changes to %1").arg(QFileInfo(filePath).fileName()));
                  afterChange(root, true);
              } else if (!done) {
                  showError(tr("Discard Changes"), result);
              }
              if (done)
                  done(result);
          });
}

void GitActions::history(const QString &filePath, std::function<void(const std::vector<Git::Commit> &)> done)
{
    const QString root = rootOf(filePath);
    runIn(root, {QStringLiteral("log"), QStringLiteral("--follow"), QStringLiteral("-z"),
                   QStringLiteral("--format=") + QString::fromLatin1(Git::kLogFormat), QStringLiteral("-n"), QStringLiteral("1000"),
                   QStringLiteral("--"), relative(root, filePath)},
          [this, done](const Git::Result &result) {
              if (!result.ok()) {
                  showError(tr("File History"), result);
                  return;
              }
              done(Git::parseLog(result.output));
          });
}

void GitActions::blame(const QString &filePath, std::function<void(const std::vector<Git::BlameLine> &)> done)
{
    const QString root = rootOf(filePath);
    runIn(root, {QStringLiteral("blame"), QStringLiteral("--porcelain"), QStringLiteral("--"), relative(root, filePath)},
          [this, done](const Git::Result &result) {
              if (!result.ok()) {
                  showError(tr("Blame"), result);
                  return;
              }
              done(Git::parseBlame(result.output));
          }, {}, tr("Git: blame"));
}

void GitActions::readRevision(const QString &filePath, const QString &revision, std::function<void(std::optional<QByteArray>)> done)
{
    // `git show <rev>:./path` reads the path relative to the working folder.
    const QString root = rootOf(filePath);
    runIn(root, {QStringLiteral("show"), revision + QLatin1Char(':') + relative(root, filePath)},
          [done](const Git::Result &result) { done(result.ok() ? std::optional<QByteArray>(result.output) : std::nullopt); });
}

void GitActions::compareWithRevision(EditorView *view, const QString &revision)
{
    if (!view)
        return;
    const QPointer<EditorView> target(view);
    const QString path = view->document()->filePath();
    readRevision(path, revision, [this, target, path, revision](std::optional<QByteArray> bytes) {
        if (!target)
            return;
        if (!bytes) {
            QMessageBox::information(m_window, tr("Compare"), tr("%1 is not in %2 yet.").arg(QFileInfo(path).fileName(), revision));
            return;
        }
        Document *old = versionDocument(path, revision, *bytes, target->document()->encoding());
        if (!old)
            return;
        const QString shortName = revision.size() > 12 ? revision.left(8) : revision;
        m_window->openCompare(old, true, tr("%1 (%2)").arg(QFileInfo(path).fileName(), shortName), target->document(), false,
                              target->document()->displayName());
    });
}

Document *GitActions::versionDocument(const QString &filePath, const QString &revision, const QByteArray &bytes, TextEncoding encoding)
{
    // In a file of the same name (its format comes from the name), loaded in the encoding of the
    // open document; each version in a folder of its own.
    if (!m_versions)
        m_versions = std::make_unique<QTemporaryDir>();
    static int counter = 0;
    const QString folder = m_versions->filePath(QString(revision).replace(QLatin1Char('^'), QLatin1Char('p')).left(16) + QLatin1Char('-')
                                                + QString::number(++counter));
    QDir().mkpath(folder);
    const QString file = folder + QLatin1Char('/') + QFileInfo(filePath).fileName();
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size())
        return nullptr;
    out.close();
    auto *document = new Document;
    Document::LoadOptions options;
    options.encoding = encoding;
    if (!document->load(file, nullptr, options)) {
        delete document;
        return nullptr;
    }
    document->setWriteProtected(true);
    return document;
}

void GitActions::compareRevisions(const QString &filePath, const QString &left, const QString &right)
{
    readRevision(filePath, left, [this, filePath, left, right](std::optional<QByteArray> before) {
        readRevision(filePath, right, [this, filePath, left, right, before](std::optional<QByteArray> after) {
            if (!after)
                return;
            TextEncoding encoding;
            for (const QPointer<EditorView> &view : m_views)
                if (view && QFileInfo(view->document()->filePath()) == QFileInfo(filePath))
                    encoding = view->document()->encoding();
            // The first commit of the file has no version before: an empty left side.
            Document *a = versionDocument(filePath, left, before.value_or(QByteArray()), encoding);
            Document *b = versionDocument(filePath, right, *after, encoding);
            if (!a || !b) {
                delete a;
                delete b;
                return;
            }
            const auto name = [](const QString &revision) { return revision.size() > 12 ? revision.left(8) + revision.mid(40) : revision; };
            const QString file = QFileInfo(filePath).fileName();
            m_window->openCompare(a, true, tr("%1 (%2)").arg(file, before ? name(left) : tr("not there yet")), b, true,
                                  tr("%1 (%2)").arg(file, name(right)));
        });
    });
}

void GitActions::openRevision(const QString &filePath, const QString &revision)
{
    readRevision(filePath, revision, [this, filePath, revision](std::optional<QByteArray> bytes) {
        if (!bytes)
            return;
        if (!m_versions)
            m_versions = std::make_unique<QTemporaryDir>();
        const QString folder = m_versions->filePath(revision.left(12));
        QDir().mkpath(folder);
        const QString file = folder + QLatin1Char('/') + QFileInfo(filePath).fileName();
        QFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write(*bytes) != bytes->size())
            return;
        out.close();
        m_window->openFiles({file});
        if (EditorView *view = m_window->currentEditor())
            if (view->document()->filePath() == file)
                view->document()->setWriteProtected(true); // an old version is for reading
    });
}

// ---------------------------------------------------------------- dialogs

void GitActions::showStatus()
{
    const QString root = m_root;
    status([this, root](const std::vector<Git::StatusEntry> &entries) {
        // The branch and how it stands against its upstream.
        runIn(root, {QStringLiteral("status"), QStringLiteral("-sb"), QStringLiteral("--porcelain=v1")},
              [this, root, entries](const Git::Result &branch) {
                  auto *dialog = new QDialog(m_window);
                  dialog->setAttribute(Qt::WA_DeleteOnClose);
                  dialog->setObjectName(QStringLiteral("gitStatusDialog"));
                  dialog->setWindowTitle(tr("Git Status – %1").arg(QDir::toNativeSeparators(root)));
                  auto *layout = new QVBoxLayout(dialog);
                  const QString head = QString::fromUtf8(branch.output).section(QLatin1Char('\n'), 0, 0).mid(3);
                  layout->addWidget(new QLabel(tr("Branch: %1").arg(head), dialog));
                  auto *list = new QTreeWidget(dialog);
                  list->setRootIsDecorated(false);
                  list->setHeaderLabels({tr("File"), tr("State")});
                  for (const Git::StatusEntry &entry : entries) {
                      auto *item = new QTreeWidgetItem(list, {entry.path, describe(entry)});
                      item->setData(0, Qt::UserRole, QDir(root).filePath(entry.path));
                  }
                  if (entries.empty())
                      layout->addWidget(new QLabel(tr("No changes: the working folder matches the last commit."), dialog));
                  list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
                  layout->addWidget(list);
                  layout->addWidget(new QLabel(tr("Double-click a file to open it."), dialog));
                  connect(list, &QTreeWidget::itemDoubleClicked, dialog, [this, dialog](QTreeWidgetItem *item) {
                      const QString path = item->data(0, Qt::UserRole).toString();
                      if (QFileInfo::exists(path)) {
                          m_window->openFiles({path});
                          dialog->close();
                      }
                  });
                  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
                  QPushButton *commit = buttons->addButton(tr("Commit..."), QDialogButtonBox::ActionRole);
                  commit->setEnabled(!entries.empty());
                  connect(commit, &QPushButton::clicked, dialog, [this, dialog] {
                      dialog->close();
                      showCommit();
                  });
                  connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
                  layout->addWidget(buttons);
                  dialog->resize(620, 420);
                  dialog->show();
              });
    });
}

void GitActions::showCommit()
{
    const QString root = m_root;
    if (!saveDocumentsIn(root, tr("Commit")))
        return;
    status([this, root](const std::vector<Git::StatusEntry> &entries) {
        if (entries.empty()) {
            QMessageBox::information(m_window, tr("Commit"), tr("There is nothing to commit: no file differs from the last commit."));
            return;
        }
        QDialog dialog(m_window);
        dialog.setObjectName(QStringLiteral("gitCommitDialog"));
        dialog.setWindowTitle(tr("Commit"));
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(tr("&Message:"), &dialog));
        auto *message = new QPlainTextEdit(&dialog);
        message->setObjectName(QStringLiteral("gitCommitMessage"));
        message->setPlaceholderText(tr("What changed and why (the first line is the summary)"));
        message->setTabChangesFocus(true);
        qobject_cast<QLabel *>(layout->itemAt(0)->widget())->setBuddy(message);
        layout->addWidget(message, 1);
        layout->addWidget(new QLabel(tr("&Files:"), &dialog));
        auto *files = new QListWidget(&dialog);
        files->setObjectName(QStringLiteral("gitCommitFiles"));
        // Changed and staged files are in; new files only when ticked.
        for (const Git::StatusEntry &entry : entries) {
            auto *item = new QListWidgetItem(QStringLiteral("%1   – %2").arg(entry.path, describe(entry)), files);
            item->setData(Qt::UserRole, entry.path);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(entry.untracked() ? Qt::Unchecked : Qt::Checked);
        }
        layout->addWidget(files, 2);
        auto *amend = new QCheckBox(tr("&Amend the last commit"), &dialog);
        amend->setObjectName(QStringLiteral("gitAmend"));
        auto *push = new QCheckBox(tr("&Push afterwards"), &dialog);
        push->setObjectName(QStringLiteral("gitPushAfter"));
        layout->addWidget(amend);
        layout->addWidget(push);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Commit"));
        const auto update = [&] {
            bool any = false;
            for (int i = 0; i < files->count(); ++i)
                any = any || files->item(i)->checkState() == Qt::Checked;
            buttons->button(QDialogButtonBox::Ok)->setEnabled(any && !message->toPlainText().trimmed().isEmpty());
        };
        connect(message, &QPlainTextEdit::textChanged, &dialog, update);
        connect(files, &QListWidget::itemChanged, &dialog, update);
        update();
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog.resize(560, 480);
        message->setFocus();
        if (dialog.exec() != QDialog::Accepted)
            return;
        QStringList paths;
        for (int i = 0; i < files->count(); ++i)
            if (files->item(i)->checkState() == Qt::Checked)
                paths << files->item(i)->data(Qt::UserRole).toString();
        const bool pushAfter = push->isChecked();
        commit(paths, message->toPlainText(), amend->isChecked(), [this, pushAfter](const Git::Result &result) {
            if (!result.ok())
                showError(tr("Commit"), result);
            else if (pushAfter)
                remote(QStringLiteral("push"));
        });
    });
}

void GitActions::showBranches()
{
    if (!saveDocumentsIn(m_root, tr("Switch Branch")))
        return;
    branches([this](const std::vector<Git::Branch> &all) {
        QDialog dialog(m_window);
        dialog.setObjectName(QStringLiteral("gitBranchDialog"));
        dialog.setWindowTitle(tr("Switch Branch"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *list = new QListWidget(&dialog);
        for (const Git::Branch &branch : all) {
            QString text = branch.name;
            if (!branch.track.isEmpty())
                text += QStringLiteral("   (%1)").arg(branch.track);
            auto *item = new QListWidgetItem(text, list);
            item->setData(Qt::UserRole, branch.name);
            item->setData(Qt::UserRole + 1, branch.remote);
            if (branch.current) {
                QFont font = item->font();
                font.setBold(true);
                item->setFont(font);
                list->setCurrentItem(item);
            }
            if (branch.remote)
                item->setForeground(dialog.palette().brush(QPalette::PlaceholderText));
        }
        layout->addWidget(list);
        auto *create = new QLineEdit(&dialog);
        create->setPlaceholderText(tr("Name of a new branch (from the current one)"));
        layout->addWidget(create);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Switch"));
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
        layout->addWidget(buttons);
        dialog.resize(420, 420);
        if (dialog.exec() != QDialog::Accepted)
            return;
        if (!create->text().trimmed().isEmpty()) {
            switchBranch(create->text().trimmed(), true);
        } else if (QListWidgetItem *item = list->currentItem()) {
            QString name = item->data(Qt::UserRole).toString();
            if (item->data(Qt::UserRole + 1).toBool())
                name = name.section(QLatin1Char('/'), 1); // origin/x: git switch x tracks it
            switchBranch(name, false);
        }
    });
}

void GitActions::showHistory(const QString &select)
{
    if (!m_current)
        return;
    const QString path = m_current->document()->filePath();
    const QPointer<EditorView> view(m_current);
    const TextEncoding encoding = m_current->document()->encoding();
    const QString root = rootOf(path);
    history(path, [this, path, view, encoding, root, select](const std::vector<Git::Commit> &commits) {
        auto *dialog = new QDialog(m_window);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName(QStringLiteral("gitHistoryDialog"));
        dialog->setWindowTitle(tr("History of %1").arg(QFileInfo(path).fileName()));
        auto *layout = new QVBoxLayout(dialog);
        auto *splitter = new QSplitter(Qt::Horizontal, dialog);
        // Left: the commits.
        auto *list = new QTreeWidget(splitter);
        list->setObjectName(QStringLiteral("gitHistoryList"));
        list->setRootIsDecorated(false);
        list->setHeaderLabels({tr("Date"), tr("Author"), tr("Message")});
        const QLocale locale;
        for (const Git::Commit &commit : commits) {
            auto *item = new QTreeWidgetItem(list, {locale.toString(commit.date.toLocalTime(), QLocale::ShortFormat), commit.author, commit.subject});
            item->setData(0, Qt::UserRole, commit.hash);
            item->setToolTip(2, commit.subject);
        }
        list->header()->setSectionResizeMode(2, QHeaderView::Stretch);
        // Right: the commit's details over a preview of that version.
        auto *right = new QSplitter(Qt::Vertical, splitter);
        auto *detailsLabel = new QLabel(right);
        detailsLabel->setObjectName(QStringLiteral("gitHistoryDetails"));
        detailsLabel->setTextFormat(Qt::RichText);
        detailsLabel->setWordWrap(true);
        detailsLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        detailsLabel->setTextInteractionFlags(Qt::TextBrowserInteraction);
        detailsLabel->setOpenExternalLinks(true);
        detailsLabel->setMargin(6);
        auto *previewHolder = new QWidget(right);
        auto *previewLayout = new QVBoxLayout(previewHolder);
        previewLayout->setContentsMargins(0, 0, 0, 0);
        auto *previewNote = new QLabel(tr("The version of this commit; the change bar shows what the commit changed."), previewHolder);
        previewNote->setForegroundRole(QPalette::PlaceholderText);
        previewLayout->addWidget(previewNote);
        right->setStretchFactor(1, 1);
        splitter->setStretchFactor(1, 1);
        layout->addWidget(splitter, 1);
        // The preview: a read-only editor of that version, made again for each commit.
        auto preview = std::make_shared<QPointer<EditorView>>();
        auto shown = std::make_shared<QString>();
        // git answers after the window may have been closed: its widgets only through QPointer
        // (bug 2026-11-19, a crash in tst_git on Windows).
        const QPointer<QLabel> details(detailsLabel);
        const QPointer<QWidget> holder(previewHolder);
        const auto showCommit = [this, path, encoding, root, details, holder, previewLayout, preview, shown](const QString &hash) {
            *shown = hash;
            // Details: the whole message with links to its issues.
            const auto fillDetails = [this, details, root, hash, shown](const Git::Commit &commit, const QString &message) {
                if (*shown != hash || !details)
                    return;
                const QLocale locale;
                QString html = QStringLiteral("<b>%1</b>").arg(commit.author.toHtmlEscaped());
                if (!commit.email.isEmpty())
                    html += QStringLiteral(" &lt;%1&gt;").arg(commit.email.toHtmlEscaped());
                html += QStringLiteral("<br>%1 · %2 <code>%3</code>")
                            .arg(locale.toString(commit.date.toLocalTime(), QLocale::LongFormat), tr("Commit"), hash.toHtmlEscaped());
                html += QStringLiteral("<p>%1</p>").arg(message.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
                const auto issues = Git::issueReferences(message, m_webOf.value(root), m_options.issueUrl);
                if (!issues.empty()) {
                    QStringList parts;
                    for (const Git::IssueReference &issue : issues)
                        parts << (issue.url.isEmpty() ? issue.text.toHtmlEscaped()
                                                      : QStringLiteral("<a href=\"%1\">%2</a>").arg(issue.url.toHtmlEscaped(), issue.text.toHtmlEscaped()));
                    html += tr("Issues: %1").arg(parts.join(QStringLiteral(", ")));
                }
                details->setText(html);
            };
            runIn(root, {QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--format=%H%x1f%h%x1f%an%x1f%aI%x1f%s%x1f%ae%x1f%B"), hash},
                  [fillDetails](const Git::Result &result) {
                      const QList<QByteArray> f = result.output.split('\x1f');
                      if (!result.ok() || f.size() < 7)
                          return;
                      Git::Commit commit;
                      commit.hash = QString::fromLatin1(f[0]);
                      commit.author = QString::fromUtf8(f[2]);
                      commit.date = QDateTime::fromString(QString::fromLatin1(f[3]), Qt::ISODate);
                      commit.email = QString::fromUtf8(f[5]);
                      fillDetails(commit, QString::fromUtf8(f.mid(6).join('\x1f')).trimmed());
                  });
            if (!m_webOf.contains(root)) {
                m_webOf.insert(root, QString());
                runIn(root, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("origin")}, [this, root](const Git::Result &result) {
                    if (result.ok())
                        m_webOf.insert(root, Git::webAddress(QString::fromUtf8(result.output)));
                });
            }
            // Preview: that version, marked against the version before it.
            readRevision(path, hash, [this, path, encoding, hash, holder, previewLayout, preview, shown](std::optional<QByteArray> bytes) {
                if (*shown != hash || !bytes || !holder)
                    return;
                readRevision(path, hash + QLatin1Char('^'), [this, path, encoding, hash, bytes, holder, previewLayout, preview,
                                                             shown](std::optional<QByteArray> before) {
                    if (*shown != hash || !holder)
                        return; // another commit, or the window is gone
                    QWidget *previewHolder = holder;
                    Document *document = versionDocument(path, hash, *bytes, encoding);
                    if (!document)
                        return;
                    if (*preview)
                        (*preview)->deleteLater(); // its document goes with it
                    auto *editor = new EditorView(document, previewHolder);
                    editor->setObjectName(QStringLiteral("gitHistoryPreview"));
                    document->setParent(editor);
                    m_window->prepareView(editor);
                    m_window->applyFormat(editor);
                    previewLayout->addWidget(editor, 1);
                    *preview = editor;
                    // What the commit changed: against the version before (none: all added).
                    const QByteArray now = document->read(0, document->size());
                    const DiffResult diff = TextDiff::compare(before ? *toMemory(*before, encoding) : QByteArray(), now);
                    std::vector<EditorView::VersionChange> changes;
                    using Kind = EditorView::VersionChange::Kind;
                    for (const DiffBlock &block : diff.blocks) {
                        if (block.kind == DiffBlock::Kind::Inserted)
                            changes.push_back({Kind::Added, block.rightLine, block.rightCount});
                        else if (block.kind == DiffBlock::Kind::Changed)
                            changes.push_back({Kind::Modified, block.rightLine, block.rightCount});
                        else if (block.kind == DiffBlock::Kind::Deleted)
                            changes.push_back({Kind::Deleted, block.rightLine, 0});
                    }
                    if (diff.complete)
                        editor->setVersionChanges(changes);
                    // To the first change once the editor has its size (it scrolls only as far as needed).
                    if (!changes.empty() && changes.front().line < document->lineCount()) {
                        const qint64 at = document->lineStart(changes.front().line);
                        QTimer::singleShot(0, editor, [editor, at] { editor->setSelection(at, at); });
                    }
                });
            });
        };
        connect(list, &QTreeWidget::currentItemChanged, dialog, [showCommit](QTreeWidgetItem *item) {
            if (item)
                showCommit(item->data(0, Qt::UserRole).toString());
        });
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        QPushButton *compare = buttons->addButton(tr("&Compare with Current"), QDialogButtonBox::ActionRole);
        compare->setObjectName(QStringLiteral("gitCompareCurrent"));
        QPushButton *previous = buttons->addButton(tr("Compare with &Previous Version"), QDialogButtonBox::ActionRole);
        previous->setObjectName(QStringLiteral("gitComparePrevious"));
        previous->setToolTip(tr("What this commit changed in the file, side by side"));
        QPushButton *open = buttons->addButton(tr("&Open This Version"), QDialogButtonBox::ActionRole);
        const auto hash = [list] { return list->currentItem() ? list->currentItem()->data(0, Qt::UserRole).toString() : QString(); };
        connect(compare, &QPushButton::clicked, dialog, [this, view, hash] {
            if (view && !hash().isEmpty())
                compareWithRevision(view, hash());
        });
        connect(previous, &QPushButton::clicked, dialog, [this, path, hash] {
            if (!hash().isEmpty())
                compareRevisions(path, hash() + QLatin1Char('^'), hash());
        });
        connect(list, &QTreeWidget::itemDoubleClicked, dialog, [previous] { previous->click(); });
        connect(open, &QPushButton::clicked, dialog, [this, path, hash] {
            if (!hash().isEmpty())
                openRevision(path, hash());
        });
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        layout->addWidget(buttons);
        layout->addWidget(new QLabel(tr("Double-click a commit to see what it changed, side by side."), dialog));
        dialog->resize(1100, 680);
        splitter->setSizes({420, 680});
        right->setSizes({170, 510});
        dialog->show();
        if (list->topLevelItemCount() > 0) {
            QTreeWidgetItem *first = list->topLevelItem(0);
            for (int i = 0; i < list->topLevelItemCount() && !select.isEmpty(); ++i)
                if (list->topLevelItem(i)->data(0, Qt::UserRole).toString() == select)
                    first = list->topLevelItem(i);
            list->setCurrentItem(first);
            list->scrollToItem(first);
        }
    });
}

void GitActions::showBlame()
{
    if (!m_current)
        return;
    const QString path = m_current->document()->filePath();
    const QPointer<EditorView> view(m_current);
    blame(path, [this, path, view](const std::vector<Git::BlameLine> &lines) {
        auto *dialog = new QDialog(m_window);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName(QStringLiteral("gitBlameDialog"));
        dialog->setWindowTitle(tr("Blame of %1 (saved version)").arg(QFileInfo(path).fileName()));
        auto *layout = new QVBoxLayout(dialog);
        auto *list = new QTreeWidget(dialog);
        list->setRootIsDecorated(false);
        list->setUniformRowHeights(true);
        list->setHeaderLabels({tr("Line"), tr("Commit"), tr("Author"), tr("Date"), tr("Message"), tr("Text")});
        const QLocale locale;
        QList<QTreeWidgetItem *> items;
        items.reserve(qsizetype(lines.size()));
        for (const Git::BlameLine &line : lines) {
            const bool mine = line.uncommitted();
            auto *item = new QTreeWidgetItem({QString::number(line.line + 1), mine ? tr("not committed") : line.commit.shortHash,
                                              mine ? QString() : line.commit.author,
                                              mine ? QString() : locale.toString(line.commit.date.toLocalTime().date(), QLocale::ShortFormat),
                                              mine ? QString() : line.commit.subject, QString::fromUtf8(line.text)});
            item->setData(0, Qt::UserRole, line.line);
            items << item;
        }
        list->addTopLevelItems(items);
        for (int c = 0; c < 5; ++c)
            list->resizeColumnToContents(c);
        layout->addWidget(list);
        layout->addWidget(new QLabel(tr("Double-click a line to go there."), dialog));
        connect(list, &QTreeWidget::itemDoubleClicked, dialog, [view](QTreeWidgetItem *item) {
            if (!view)
                return;
            const qint64 line = item->data(0, Qt::UserRole).toLongLong();
            if (line < view->document()->lineCount()) {
                const qint64 at = view->document()->lineStart(line);
                view->setSelection(at, at);
                view->setFocus();
            }
        });
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        layout->addWidget(buttons);
        dialog->resize(980, 560);
        dialog->show();
    });
}

} // namespace wplus
