#include "SearchController.h"

#include <QScopeGuard>

#include "core/ByteInspector.h"

#include "ProgressCenter.h"

#include "FindDialog.h"
#include "SearchResultsPanel.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "core/TextMarks.h"
#include "core/TextSearch.h"
#include "editor/DisplayFilterSet.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QLocale>

namespace wplus {

namespace {

// Is [offset, offset + length) still exactly a match? (The document may have
// changed while a background search ran.)
std::optional<SearchMatch> matchAt(const PieceTable &text, const SearchPattern &pattern, qint64 offset, qint64 length)
{
    std::optional<SearchMatch> found;
    TextSearch::forEachMatch(text, pattern, offset, offset + 1, [&](const SearchMatch &match) {
        if (match.offset == offset && (length < 0 || match.length == length))
            found = match;
        return false;
    });
    return found;
}

} // namespace

SearchController::SearchController(QSettings &storage, std::function<EditorView *()> currentView,
                                   SearchResultsPanel *panel, QWidget *window)
    : QObject(window)
    , m_currentView(std::move(currentView))
    , m_panel(panel)
    , m_dialog(new FindDialog(storage, window))
    , m_job(new SearchJob(this))
{
    connect(m_dialog, &FindDialog::findNextRequested, this, &SearchController::findNext);
    connect(m_dialog, &FindDialog::countRequested, this, &SearchController::count);
    connect(m_dialog, &FindDialog::findAllRequested, this, &SearchController::findAll);
    connect(m_dialog, &FindDialog::bookmarkAllRequested, this, &SearchController::bookmarkAll);
    connect(m_dialog, &FindDialog::replaceRequested, this, &SearchController::replace);
    connect(m_dialog, &FindDialog::replaceAllRequested, this, &SearchController::replaceAll);
    connect(m_dialog, &FindDialog::findInFilesRequested, this, &SearchController::findInFiles);
    connect(m_dialog, &FindDialog::replaceInFilesRequested, this, &SearchController::replaceInFiles);
    connect(m_dialog, &FindDialog::cancelRequested, this, &SearchController::cancel);
    connect(m_panel, &SearchResultsPanel::cancelRequested, this, &SearchController::cancel);

    connect(m_job, &SearchJob::resultsFound, this, [this](const QList<SearchResult> &results) {
        if (m_jobKind == JobKind::Bookmark) {
            for (const SearchResult &result : results)
                m_bookmarkHits.push_back(result.offset);
        } else if (m_jobKind == JobKind::ReplaceInFiles) {
            for (const SearchResult &result : results)
                if (m_replaceFiles.isEmpty() || m_replaceFiles.back() != result.source)
                    m_replaceFiles << result.source;
        } else if (m_jobKind != JobKind::Count) {
            m_panel->addResults(results);
        }
    });
    connect(m_job, &SearchJob::progress, this, [this](int searched, const QString &current) {
        if (m_jobKind == JobKind::FindInFiles || m_jobKind == JobKind::ReplaceInFiles) {
            m_panel->setProgress(tr("Searching... %1 files searched (%2)")
                                     .arg(QLocale().toString(searched), QDir::toNativeSeparators(current)));
            if (m_searchProgress)
                m_searchProgress->setValue(searched); // a count: the number of files is not known in advance
        }
    });
    connect(m_job, &SearchJob::finished, this, [this](int matches, int sources, bool cancelled, bool truncated) {
        if (m_jobKind == JobKind::ReplaceInFiles) {
            m_jobKind = JobKind::None;
            m_dialog->setSearchRunning(false);
            if (m_searchProgress)
                m_searchProgress->finish();
            if (cancelled) {
                m_replaceFiles.clear();
                m_panel->finish(tr("Replace in Files cancelled: nothing was replaced."));
                m_dialog->setStatus(tr("Replace in Files cancelled: nothing was replaced."));
                return;
            }
            replaceInFoundFiles(truncated);
            return;
        }
        const QString count = QLocale().toString(matches) + (truncated ? QStringLiteral("+") : QString());
        QString summary;
        if (cancelled)
            summary = tr("Search cancelled: %1 matches so far.").arg(count);
        else if (m_jobKind == JobKind::FindInFiles)
            summary = tr("%1 matches in %2 files.").arg(count, QLocale().toString(sources));
        else
            summary = tr("%1 matches.").arg(count);
        if (m_jobKind == JobKind::Bookmark) {
            if (m_bookmarkDocument && !cancelled) {
                TextMarks *marks = m_bookmarkDocument->marks();
                const size_t before = marks->bookmarks().size();
                marks->addBookmarks(m_bookmarkHits);
                summary = tr("%1 matches, %n lines newly bookmarked.", nullptr, int(marks->bookmarks().size() - before)).arg(count);
            }
            m_bookmarkHits.clear();
            m_bookmarkDocument.clear();
        } else if (m_jobKind != JobKind::Count) {
            m_panel->finish(summary);
        }
        m_dialog->setStatus(summary);
        m_dialog->setSearchRunning(false);
        if (m_jobKind == JobKind::Count && m_countForStatus)
            emit statusMessage(summary);
        m_countForStatus = false;
        m_jobKind = JobKind::None;
        if (m_searchProgress)
            m_searchProgress->finish();
    });
}

SearchController::~SearchController()
{
    ++m_findGeneration;
    if (m_findThread.joinable()) {
        m_findThread.request_stop();
        m_findThread.join();
    }
}

void SearchController::setSettings(const Settings &settings)
{
    m_settings = settings;
    m_dialog->setHistorySize(settings.historySize);
}

QString SearchController::selectedSearchText(std::optional<Settings::Seed> seed) const
{
    const EditorView *view = m_currentView();
    const Settings::Seed use = seed.value_or(m_settings.seed);
    if (!view || use == Settings::Seed::Nothing)
        return {};
    if (!view->hasSelection()) {
        if (use != Settings::Seed::SelectionOrWord)
            return {};
        // The word at the cursor.
        const auto [start, end] = view->wordRangeAt(view->caretPosition());
        if (end <= start || end - start > 1000)
            return {};
        const QString word = decodeToString(view->document()->read(start, end - start), view->document()->textEncoding());
        // Only a word: not a run of spaces or punctuation.
        if (!std::any_of(word.begin(), word.end(), [](QChar c) { return c.isLetterOrNumber(); }))
            return {};
        return m_filters && m_filters->hides(word) ? QString() : word;
    }
    const QByteArray bytes = view->selectedBytes(1000);
    if (bytes.isEmpty() || bytes.contains('\n') || bytes.contains('\r'))
        return {};
    const QString text = decodeToString(bytes, view->document()->textEncoding());
    if (m_filters && m_filters->hides(text))
        return {}; // would reveal hidden text (e.g. a password)
    return text;
}

void SearchController::show(FindDialog::Tab tab)
{
    if (m_hexActive && m_hexActive()) {
        const EditorView *view = m_currentView();
        const QByteArray bytes = view && view->hasSelection() ? view->selectedBytes(256) : QByteArray();
        if (!bytes.isEmpty()) {
            m_dialog->setMode(SearchQuery::Mode::Hex);
            m_dialog->showTab(tab, hexString(bytes));
            return;
        }
    }
    if (!m_settings.rememberOptions)
        m_dialog->setOptions(m_settings.mode, m_settings.matchCase, m_settings.wholeWord, m_settings.wrapAround);
    if (structureMode()) {
        // The path at the cursor, if it is a query ("$.users[3].name", "/a/b[2]/@id").
        const EditorView *view = m_currentView();
        const QString path = view ? view->structure()->pathAt(view->caretPosition()) : QString();
        m_dialog->showTab(tab, ValuePath::parse(path) ? path : QString());
        return;
    }
    m_dialog->showTab(tab, selectedSearchText());
}

void SearchController::showStructureQuery(const QString &path)
{
    m_dialog->setMode(SearchQuery::Mode::Structure);
    m_dialog->showTab(FindDialog::Tab::Find, path);
}

bool SearchController::structureMode() const
{
    return m_dialog->query().mode == SearchQuery::Mode::Structure;
}

std::optional<SearchController::StructureSetup> SearchController::structureSetup(const std::function<void()> &retry)
{
    EditorView *view = m_currentView();
    if (!view)
        return std::nullopt;
    StructureSetup setup;
    setup.view = view;
    setup.text = m_dialog->query().pattern.trimmed();
    QString error;
    const auto query = ValuePath::parse(setup.text, &error);
    if (!query) {
        m_dialog->setStatus(error, true);
        return std::nullopt;
    }
    setup.query = *query;
    m_dialog->rememberInputs();
    DocumentStructure *structure = view->structure();
    if (!structure->format()) {
        m_dialog->setStatus(tr("This document has no structure. Choose a format such as JSON, YAML, INI or XML in the "
                               "Language menu."),
                            true);
        return std::nullopt;
    }
    if (structure->isPending()) {
        // The tree does not match the text yet: analyze now and run when it is there.
        m_dialog->setStatus(tr("Analyzing the structure..."));
        delete m_structureWait;
        auto *wait = new QObject(this);
        m_structureWait = wait;
        QPointer<EditorView> target(view);
        structure->whenReady(wait, [this, wait, target, retry] {
            wait->deleteLater();
            if (target && m_currentView() == target)
                retry();
        });
        return std::nullopt;
    }
    setup.tree = structure->tree();
    if (!setup.tree) {
        m_dialog->setStatus(view->document()->size() > structure->maxAnalyzedSize()
                                ? tr("The document is too large for the structure analysis (see Preferences > Performance).")
                                : tr("The structure of the document is not known yet."),
                            true);
        return std::nullopt;
    }
    setup.encoding = internalEncoding(view->document()->textEncoding());
    setup.options.caseInsensitiveNames = structure->format()->formatId() == QLatin1String("html");
    setup.options.encode = [encoding = setup.encoding](const QString &text) { return encodeText(text, encoding); };
    setup.options.decode = [encoding = setup.encoding](QByteArrayView bytes) {
        return decodeToString(bytes.toByteArray(), encoding);
    };
    setup.snapshot = view->document()->snapshot();
    return setup;
}

SearchJob::RangeFinder SearchController::structureFinder(const StructureSetup &setup)
{
    return [tree = setup.tree, snapshot = setup.snapshot, query = setup.query, options = setup.options](std::stop_token stop) {
        const QByteArray text = snapshot.read(0, snapshot.size());
        std::vector<std::pair<qint64, qint64>> ranges;
        for (const StructureQuery::Match &match : StructureQuery::run(*tree, text, query, options, stop))
            ranges.emplace_back(match.start, match.end);
        if (!std::is_sorted(ranges.begin(), ranges.end()))
            std::sort(ranges.begin(), ranges.end());
        return ranges;
    };
}

void SearchController::findStructure(bool forward)
{
    const auto setup = structureSetup([this, forward] { findStructure(forward); });
    if (!setup)
        return;
    if (m_structureCache.tree == setup->tree && m_structureCache.text == setup->text) {
        selectStructureMatch(setup->view, forward);
        return;
    }
    // The first search with this path or tree runs on a worker; then the matches are kept.
    const quint64 generation = ++m_findGeneration;
    if (m_findThread.joinable()) {
        m_findThread.request_stop();
        m_findThread.join();
    }
    m_dialog->setStatus(tr("Searching..."));
    QPointer<EditorView> target(setup->view);
    m_findThread = std::jthread([this, generation, target, forward, tree = setup->tree, text = setup->text,
                                 find = structureFinder(*setup)](std::stop_token stop) {
        auto ranges = find(stop);
        if (stop.stop_requested())
            return;
        QMetaObject::invokeMethod(
            this,
            [this, generation, target, forward, tree, text, ranges = std::move(ranges)]() mutable {
                if (generation != m_findGeneration || !target)
                    return;
                m_structureCache = {tree, text, std::move(ranges)};
                selectStructureMatch(target, forward);
            },
            Qt::QueuedConnection);
    });
}

void SearchController::selectStructureMatch(EditorView *view, bool forward)
{
    const auto &ranges = m_structureCache.ranges;
    if (ranges.empty()) {
        m_dialog->setStatus(tr("Nothing matches \"%1\".").arg(m_structureCache.text), true);
        return;
    }
    const qint64 selectionStart = view->selectionStart();
    const qint64 selectionEnd = view->selectionEnd();
    const auto current = std::find(ranges.begin(), ranges.end(), std::pair<qint64, qint64>{selectionStart, selectionEnd});
    qsizetype index = -1;
    if (forward) {
        if (current != ranges.end()) {
            index = (current - ranges.begin()) + 1;
        } else {
            const qint64 from = view->hasSelection() ? selectionEnd : selectionStart;
            index = std::lower_bound(ranges.begin(), ranges.end(), std::pair<qint64, qint64>{from, -1}) - ranges.begin();
        }
    } else {
        if (current != ranges.end())
            index = (current - ranges.begin()) - 1;
        else
            index = (std::lower_bound(ranges.begin(), ranges.end(), std::pair<qint64, qint64>{selectionStart, -1}) - ranges.begin()) - 1;
    }
    bool wrapped = false;
    if (index < 0 || index >= qsizetype(ranges.size())) {
        if (!m_dialog->wrapAround()) {
            m_dialog->setStatus(tr("No more matches of \"%1\".").arg(m_structureCache.text), true);
            return;
        }
        index = index < 0 ? qsizetype(ranges.size()) - 1 : 0;
        wrapped = true;
    }
    const auto &[start, end] = ranges[size_t(index)];
    select(view, start, end - start, wrapped);
    if (!wrapped)
        m_dialog->setStatus(tr("Match %1 of %2").arg(QLocale().toString(index + 1), QLocale().toString(qint64(ranges.size()))));
}

void SearchController::structureJob(JobKind kind)
{
    const auto setup = structureSetup([this, kind] { structureJob(kind); });
    if (!setup)
        return;
    const Document *document = setup->view->document();
    m_jobKind = kind;
    if (kind == JobKind::FindAll) {
        m_panel->begin(tr("Searching \"%1\" in %2...").arg(setup->text, document->displayName()));
    } else if (kind == JobKind::Bookmark) {
        m_bookmarkHits.clear();
        m_bookmarkDocument = setup->view->document();
        m_dialog->setStatus(tr("Searching..."));
    } else {
        m_dialog->setStatus(tr("Counting..."));
    }
    m_dialog->setSearchRunning(true);
    m_job->searchRanges(setup->snapshot, document->displayName(), reinterpret_cast<quintptr>(document), setup->encoding,
                        structureFinder(*setup));
}

void SearchController::showFind()
{
    show(FindDialog::Tab::Find);
}

void SearchController::showReplace()
{
    show(FindDialog::Tab::Replace);
}

void SearchController::showFindInFiles()
{
    show(FindDialog::Tab::FindInFiles);
}

void SearchController::showFindInFiles(const QString &directory)
{
    show(FindDialog::Tab::FindInFiles);
    m_dialog->setDirectory(directory);
}

std::optional<SearchPattern> SearchController::pattern(Encoding encoding)
{
    QString error;
    auto compiled = SearchPattern::compile(m_dialog->query(), &error, encoding);
    if (!compiled)
        m_dialog->setStatus(error, true);
    else
        m_dialog->rememberInputs();
    return compiled;
}

void SearchController::select(EditorView *view, qint64 offset, qint64 length, bool wrapped)
{
    view->setSelection(offset, offset + length);
    m_dialog->setStatus(wrapped ? tr("Reached the end of the document, continued from the other end.") : QString());
}

void SearchController::announce(MacroStep::SearchOp op)
{
    if (m_announceBlocked > 0)
        return;
    MacroStep step;
    step.kind = MacroStep::Kind::Search;
    step.searchOp = op;
    step.query = m_dialog->query();
    step.replacement = m_dialog->replaceText();
    step.wrapAround = m_dialog->wrapAround();
    emit searchPerformed(step);
}

void SearchController::perform(const MacroStep &step)
{
    if (step.kind != MacroStep::Kind::Search || step.query.pattern.isEmpty())
        return;
    m_dialog->setOptions(step.query.mode, step.query.matchCase, step.query.wholeWord, step.wrapAround);
    m_dialog->setSearchText(step.query.pattern);
    m_dialog->setReplaceText(step.replacement);
    switch (step.searchOp) {
    case MacroStep::SearchOp::FindNext: findNext(true); break;
    case MacroStep::SearchOp::FindPrevious: findNext(false); break;
    case MacroStep::SearchOp::Replace: replace(); break;
    case MacroStep::SearchOp::ReplaceAll: replaceAll(); break;
    }
}

void SearchController::findNext(bool forward)
{
    if (m_dialog->query().pattern.isEmpty()) { // F3 before anything was searched
        showFind();
        return;
    }
    announce(forward ? MacroStep::SearchOp::FindNext : MacroStep::SearchOp::FindPrevious);
    if (structureMode()) {
        findStructure(forward);
        return;
    }
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    Document *document = view->document();
    // Forward from the end of the selection, backward from its start.
    const qint64 from = forward ? view->selectionEnd() : view->selectionStart();
    const bool wrap = m_dialog->wrapAround();

    if (document->size() <= kSynchronousLimit) {
        bool wrapped = false;
        if (const auto match = TextSearch::findNext(document->snapshot(), *compiled, from, forward, wrap, &wrapped))
            select(view, match->offset, match->length, wrapped);
        else
            m_dialog->setStatus(tr("Can't find the text \"%1\".").arg(compiled->query().pattern), true);
        return;
    }

    // Large document: search a snapshot on a worker thread.
    const quint64 generation = ++m_findGeneration;
    if (m_findThread.joinable()) {
        m_findThread.request_stop();
        m_findThread.join();
    }
    m_dialog->setStatus(tr("Searching..."));
    QPointer<EditorView> target(view);
    m_findThread = std::jthread([this, generation, target, snapshot = document->snapshot(), pattern = *compiled, from,
                                 forward, wrap](std::stop_token stop) {
        bool wrapped = false;
        const auto match = TextSearch::findNext(snapshot, pattern, from, forward, wrap, &wrapped, stop);
        if (stop.stop_requested())
            return;
        QMetaObject::invokeMethod(
            this,
            [this, generation, target, pattern, match, wrapped] {
                if (generation != m_findGeneration || !target)
                    return;
                if (!match)
                    m_dialog->setStatus(tr("Can't find the text \"%1\".").arg(pattern.query().pattern), true);
                else if (matchAt(target->document()->snapshot(), pattern, match->offset, match->length))
                    select(target, match->offset, match->length, wrapped);
                else
                    m_dialog->setStatus(tr("The document changed during the search. Please search again."), true);
            },
            Qt::QueuedConnection);
    });
}

void SearchController::findSelected(bool forward)
{
    EditorView *view = m_currentView();
    const QString text = selectedSearchText(Settings::Seed::SelectionOrWord);
    if (!view || text.isEmpty())
        return;
    if (!view->hasSelection()) { // the word: searching goes on from it
        const auto [start, end] = view->wordRangeAt(view->caretPosition());
        view->setSelection(start, end);
    }
    const SearchQuery current = m_dialog->query();
    m_dialog->setSearchText(text);
    m_dialog->setOptions(SearchQuery::Mode::Normal, current.matchCase, current.wholeWord, true);
    findNext(forward);
}

void SearchController::findText(const QString &text, bool matchCase, bool wholeWord)
{
    m_dialog->setSearchText(text);
    m_dialog->setOptions(SearchQuery::Mode::Normal, matchCase, wholeWord, true);
    findNext(true);
}

void SearchController::countText(const QString &text, bool matchCase, bool wholeWord)
{
    m_dialog->setSearchText(text);
    m_dialog->setOptions(SearchQuery::Mode::Normal, matchCase, wholeWord, true);
    m_countForStatus = true;
    count();
}

void SearchController::count()
{
    if (structureMode()) {
        structureJob(JobKind::Count);
        return;
    }
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    m_jobKind = JobKind::Count;
    m_dialog->setStatus(tr("Counting..."));
    m_dialog->setSearchRunning(true);
    m_job->searchText(view->document()->snapshot(), view->document()->displayName(),
                      reinterpret_cast<quintptr>(view->document()), *compiled);
}

void SearchController::findAll()
{
    if (structureMode()) {
        structureJob(JobKind::FindAll);
        return;
    }
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    m_jobKind = JobKind::FindAll;
    m_panel->begin(tr("Searching \"%1\" in %2...").arg(compiled->query().pattern, view->document()->displayName()));
    m_dialog->setSearchRunning(true);
    m_job->searchText(view->document()->snapshot(), view->document()->displayName(),
                      reinterpret_cast<quintptr>(view->document()), *compiled);
}

void SearchController::bookmarkAll()
{
    if (structureMode()) {
        structureJob(JobKind::Bookmark);
        return;
    }
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    m_jobKind = JobKind::Bookmark;
    m_bookmarkHits.clear();
    m_bookmarkDocument = view->document();
    m_dialog->setStatus(tr("Searching..."));
    m_dialog->setSearchRunning(true);
    m_job->searchText(view->document()->snapshot(), view->document()->displayName(),
                      reinterpret_cast<quintptr>(view->document()), *compiled);
}

void SearchController::findInFiles()
{
    if (structureMode()) {
        m_dialog->setStatus(tr("Structure paths only search the current document."), true);
        return;
    }
    const auto compiled = pattern();
    if (!compiled)
        return;
    SearchJob::FileOptions options = m_dialog->fileOptions();
    options.skipFolders = m_settings.skipFolders;
    options.maxFileSize = m_settings.maxFileSize;
    if (m_openEditors) {
        for (EditorView *view : m_openEditors()) {
            const Document *document = view->document();
            if (!document->filePath().isEmpty())
                options.openDocuments.push_back({document->filePath(), document->snapshot(), document->textEncoding(),
                                                 reinterpret_cast<quintptr>(document)});
        }
    }
    if (options.directory.isEmpty() || !QFileInfo(options.directory).isDir()) {
        m_dialog->setStatus(tr("The directory does not exist."), true);
        return;
    }
    m_jobKind = JobKind::FindInFiles;
    m_panel->begin(tr("Searching \"%1\" in %2 (%3)...")
                       .arg(compiled->query().pattern, QDir::toNativeSeparators(options.directory), options.filters));
    m_dialog->setSearchRunning(true);
    if (m_progress) {
        if (m_searchProgress)
            m_searchProgress->finish();
        m_searchProgress = m_progress->begin(tr("Searching in files"));
        m_searchProgress->setRange(0); // busy
        m_searchProgress->setFormat(ProgressReporter::Format::Count);
    }
    m_job->searchFiles(options, compiled->query());
}

QString SearchController::readOnlyMessage(const Document *document) const
{
    return document->isIndexing() ? tr("The document is read-only while it is being indexed.")
                                  : tr("The document is read-only.");
}

void SearchController::replace()
{
    if (structureMode()) {
        m_dialog->setStatus(tr("Structure paths can find, but not replace."), true);
        return;
    }
    announce(MacroStep::SearchOp::Replace);
    ++m_announceBlocked; // its findNext() is part of this step
    const auto unblock = qScopeGuard([this] { --m_announceBlocked; });
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    Document *document = view->document();
    if (document->isReadOnly()) {
        m_dialog->setStatus(readOnlyMessage(document), true);
        return;
    }
    // Replace the selection if it is a match, then go to the next one.
    if (view->hasSelection()) {
        const qint64 start = view->selectionStart();
        const qint64 length = view->selectionEnd() - start;
        if (const auto match = matchAt(document->snapshot(), *compiled, start, length)) {
            const QByteArray bytes = compiled->replacement(m_dialog->replaceText(), match->captures);
            document->breakUndoGroup();
            document->replace(start, length, bytes);
            document->breakUndoGroup();
            view->setSelection(start + bytes.size(), start + bytes.size());
        }
    }
    findNext(true);
}

void SearchController::replaceAll()
{
    if (structureMode()) {
        m_dialog->setStatus(tr("Structure paths can find, but not replace."), true);
        return;
    }
    announce(MacroStep::SearchOp::ReplaceAll);
    EditorView *view = m_currentView();
    const auto compiled = view ? pattern(view->document()->textEncoding()) : std::nullopt;
    if (!view || !compiled)
        return;
    Document *document = view->document();
    if (document->isReadOnly()) {
        m_dialog->setStatus(readOnlyMessage(document), true);
        return;
    }

    struct Replacement
    {
        qint64 offset;
        qint64 length;
        QByteArray bytes;
    };
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const qint64 replaced = replaceAllIn(document, *compiled, m_dialog->replaceText());
    QApplication::restoreOverrideCursor();
    m_dialog->setStatus(tr("%1 occurrences replaced.").arg(QLocale().toString(replaced)));
}

qint64 SearchController::replaceAllIn(Document *document, const SearchPattern &compiled, const QString &replaceWith)
{
    struct Replacement
    {
        qint64 offset;
        qint64 length;
        QByteArray bytes;
    };
    std::vector<Replacement> replacements;
    const PieceTable snapshot = document->snapshot();
    TextSearch::forEachMatch(snapshot, compiled, 0, snapshot.size(), [&](const SearchMatch &match) {
        replacements.push_back({match.offset, match.length, compiled.replacement(replaceWith, match.captures)});
        return true;
    });
    // Back to front, so earlier offsets stay valid; one undo step for all.
    document->beginCompoundEdit();
    for (auto it = replacements.rbegin(); it != replacements.rend(); ++it)
        document->replace(it->offset, it->length, it->bytes);
    document->endCompoundEdit();
    return qint64(replacements.size());
}

void SearchController::replaceInFiles()
{
    if (structureMode()) {
        m_dialog->setStatus(tr("Structure paths can find, but not replace."), true);
        return;
    }
    const SearchJob::FileOptions options = m_dialog->fileOptions();
    const QString pattern = m_dialog->query().pattern;
    if (pattern.isEmpty() || options.directory.isEmpty() || !QFileInfo(options.directory).isDir()) {
        findInFiles(); // says what is missing
        return;
    }
    const auto answer = QMessageBox::question(
        m_dialog, tr("Replace in Files"),
        tr("Replace every match of \"%1\" with \"%2\" in the files of %3 (%4)?\n\nDocuments open in w+ are changed there "
           "(undo is possible, they are not saved). All other files are changed on disk at once; this cannot be undone.")
            .arg(pattern, m_dialog->replaceText(), QDir::toNativeSeparators(options.directory), options.filters),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes)
        return;
    m_replaceFiles.clear();
    findInFiles(); // the files with matches; replaceInFoundFiles() follows when it is done
    if (m_jobKind == JobKind::FindInFiles)
        m_jobKind = JobKind::ReplaceInFiles;
}

void SearchController::replaceInFoundFiles(bool truncated)
{
    const QStringList files = std::exchange(m_replaceFiles, {});
    const QString replaceWith = m_dialog->replaceText();
    qint64 total = 0;
    int changedFiles = 0;
    QStringList failed;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (const QString &path : files) {
        const QString absolute = QFileInfo(path).absoluteFilePath();
        // An open document: changed in w+, like Replace All.
        Document *open = nullptr;
        if (m_openEditors) {
            for (EditorView *view : m_openEditors())
                if (view->document()->filePath() == absolute)
                    open = view->document();
        }
        if (open) {
            const auto compiled = pattern(open->textEncoding());
            if (open->isReadOnly() || !compiled) {
                failed << QDir::toNativeSeparators(path) + QStringLiteral(": ") + readOnlyMessage(open);
                continue;
            }
            if (const qint64 replaced = replaceAllIn(open, *compiled, replaceWith); replaced > 0) {
                total += replaced;
                ++changedFiles;
            }
            continue;
        }
        // Any other file: loaded like a document (encoding, BOM and line endings kept), saved again.
        if (QFileInfo(path).size() > Document::kInMemoryLimit) {
            failed << QDir::toNativeSeparators(path) + QStringLiteral(": ") + tr("too large; open it and use Replace All");
            continue;
        }
        Document document;
        QString error;
        if (!document.load(path, &error)) {
            failed << QDir::toNativeSeparators(path) + QStringLiteral(": ") + error;
            continue;
        }
        const auto compiled = pattern(document.textEncoding());
        if (!compiled)
            continue;
        const qint64 replaced = replaceAllIn(&document, *compiled, replaceWith);
        if (replaced == 0)
            continue;
        if (!document.save(&error)) {
            failed << QDir::toNativeSeparators(path) + QStringLiteral(": ") + error;
            continue;
        }
        total += replaced;
        ++changedFiles;
    }
    QApplication::restoreOverrideCursor();
    QString summary = tr("%1 occurrences replaced in %2 files.").arg(QLocale().toString(total), QLocale().toString(changedFiles));
    if (truncated)
        summary += QLatin1Char(' ') + tr("The search stopped at its limit: run Replace in Files again for the rest.");
    if (!failed.isEmpty())
        summary += QLatin1Char(' ') + tr("%n file(s) could not be changed.", nullptr, int(failed.size()));
    m_panel->finish(summary);
    m_dialog->setStatus(summary, !failed.isEmpty());
    if (!failed.isEmpty())
        QMessageBox::warning(m_dialog, tr("Replace in Files"), summary + QStringLiteral("\n\n") + failed.mid(0, 30).join(QLatin1Char('\n')));
}

void SearchController::cancel()
{
    m_job->cancel();
    ++m_findGeneration;
    if (m_findThread.joinable()) {
        m_findThread.request_stop();
        m_findThread.join();
    }
    if (m_jobKind != JobKind::None) {
        if (m_jobKind != JobKind::Count)
            m_panel->finish(tr("Search cancelled."));
        m_dialog->setStatus(tr("Search cancelled."));
    }
    m_jobKind = JobKind::None;
    m_dialog->setSearchRunning(false);
}

} // namespace wplus
