// The command line, phase 3: error lists, spelling, search, comparisons, bytes and the
// reverse engineering tools, plugins' commands. Long work runs on worker threads over snapshots;
// those commands answer later (Call::defer).
#include "AppliedStructure.h"
#include "ComparePage.h"
#include "DocumentPage.h"
#include "DocumentTabs.h"
#include "MainWindow.h"
#include "PatchPanel.h"
#include "PluginManager.h"
#include "RemoteControl.h"
#include "RemoteControlCall.h"
#include "StructureDialog.h"
#include "AppSettings.h"
#include "core/BinaryTemplate.h"
#include "core/BytePatches.h"
#include "core/Document.h"
#include "core/Encoding.h"
#include "core/Entropy.h"
#include "core/ExecutableMap.h"
#include "core/LineDecoder.h"
#include "core/SearchJob.h"
#include "core/SearchPattern.h"
#include "core/StringScan.h"
#include "core/TextDiff.h"
#include "core/TextSearch.h"
#include "core/X86Disassembler.h"
#include "core/Yara.h"
#include "editor/BinaryAnalysis.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/SpellService.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QThreadPool>
#include <QTimer>

namespace wplus {

namespace {

constexpr int kDefaultMax = 1000;
constexpr int kWaitMs = 30000; // answers that wait for a worker (analysis, spell checker)

QString hex(qint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

QString hexBytes(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toHex(' ').toUpper());
}

int maxOf(const RemoteControl::Call &call, int fallback = kDefaultMax)
{
    return call.has("max") ? int(std::clamp<qint64>(call.integer("max"), 1, 100000)) : fallback;
}

// Calls `step` now and again every 200 ms (and when `signal` fires) until it returns true or
// `timeoutMs` passed; then `timedOut`. For answers that wait for results on other threads.
template<typename Sender, typename Signal>
void retry(QObject *context, Sender *sender, Signal signal, std::function<bool()> step, std::function<void()> timedOut,
           int timeoutMs = kWaitMs)
{
    if (step())
        return;
    auto timer = new QTimer(context);
    auto elapsed = std::make_shared<QElapsedTimer>();
    elapsed->start();
    auto connection = std::make_shared<QMetaObject::Connection>();
    auto finish = [timer, connection] {
        QObject::disconnect(*connection);
        timer->stop();
        timer->deleteLater();
    };
    auto tick = [step, timedOut, elapsed, timeoutMs, finish, timer] {
        if (!timer->isActive())
            return; // finished already
        if (step()) {
            finish();
        } else if (elapsed->elapsed() > timeoutMs) {
            finish();
            timedOut();
        }
    };
    QObject::connect(timer, &QTimer::timeout, context, tick);
    if (sender)
        *connection = QObject::connect(sender, signal, context, tick, Qt::QueuedConnection);
    timer->start(200);
}

SearchQuery queryOf(const RemoteControl::Call &call, const QString &pattern, QString *error)
{
    SearchQuery query;
    query.pattern = pattern;
    const QString mode = call.string("mode").toLower();
    if (mode.isEmpty() || mode == QLatin1String("normal"))
        query.mode = SearchQuery::Mode::Normal;
    else if (mode == QLatin1String("extended"))
        query.mode = SearchQuery::Mode::Extended;
    else if (mode == QLatin1String("regex"))
        query.mode = SearchQuery::Mode::Regex;
    else
        *error = QStringLiteral("--mode is normal, extended or regex.");
    query.matchCase = call.flag("case");
    query.wholeWord = call.flag("word");
    return query;
}

// A reader of a snapshot for the worker threads.
std::function<QByteArray(qint64, qint64)> readerOf(const PieceTable &text)
{
    return [text](qint64 offset, qint64 length) {
        return offset < 0 || offset >= text.size() || length <= 0 ? QByteArray() : text.read(offset, std::min(length, text.size() - offset));
    };
}

QString kindName(DiffBlock::Kind kind)
{
    switch (kind) {
    case DiffBlock::Kind::Equal:
        return QStringLiteral("equal");
    case DiffBlock::Kind::Changed:
        return QStringLiteral("changed");
    case DiffBlock::Kind::Deleted:
        return QStringLiteral("deleted");
    case DiffBlock::Kind::Inserted:
        return QStringLiteral("inserted");
    }
    return {};
}

QString lineSpan(qint64 first, qint64 count)
{
    if (count <= 0)
        return QStringLiteral("(none, before %1)").arg(first + 1);
    return count == 1 ? QString::number(first + 1) : QStringLiteral("%1-%2").arg(first + 1).arg(first + count);
}

} // namespace

// ---------------------------------------------------------------- errors and spelling

QJsonObject RemoteControl::issuesSyntax(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    if (!view->format())
        return {{QStringLiteral("issues"), QJsonArray()}, {QStringLiteral("count"), 0}, {QStringLiteral("text"), QString()}};
    if (view->document()->size() > view->structure()->maxAnalyzedSize())
        return call.fail(QStringLiteral("The document is too large for the structure analysis (%1 bytes at most).")
                             .arg(view->structure()->maxAnalyzedSize()));
    const bool hints = call.flag("hints");
    const int max = maxOf(call);
    Call::Finish finish = call.defer();
    QPointer<EditorView> guard(view);
    view->structure()->whenReady(this, [this, guard, hints, max, finish] {
        if (!guard)
            return finish({}, QStringLiteral("The document was closed."));
        const std::shared_ptr<const StructureTree> tree = guard->structure()->tree();
        const Document &document = *guard->document();
        QJsonArray issues;
        QString text;
        int count = 0;
        for (const SyntaxError &error : tree ? tree->errors : std::vector<SyntaxError>()) {
            if (error.severity == SyntaxError::Severity::Hint && !hints)
                continue;
            if (++count > max)
                continue;
            const QString severity = error.severity == SyntaxError::Severity::Error     ? QStringLiteral("error")
                                     : error.severity == SyntaxError::Severity::Warning ? QStringLiteral("warning")
                                                                                         : QStringLiteral("hint");
            QJsonObject at = position(document, error.offset);
            at.insert(QStringLiteral("length"), error.length);
            at.insert(QStringLiteral("severity"), severity);
            at.insert(QStringLiteral("message"), maskText(error.message));
            issues.append(at);
            text += QStringLiteral("%1:%2: %3: %4\n")
                        .arg(at.value(QStringLiteral("line")).toInteger())
                        .arg(at.value(QStringLiteral("column")).toInteger())
                        .arg(severity, maskText(error.message));
        }
        finish({{QStringLiteral("issues"), issues}, {QStringLiteral("count"), count}, {QStringLiteral("text"), text}}, {});
    });
    return {};
}

QJsonObject RemoteControl::issuesSpelling(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    SpellService *spell = m_window->spellChecker();
    if (!spell)
        return call.fail(QStringLiteral("Spell checking is not available yet (it loads after the start); try again shortly."));
    if (!spell->isEnabled() || spell->languages().isEmpty())
        return call.fail(QStringLiteral("Spell checking is switched off, or no dictionary is installed (Preferences > Spelling)."));
    const qint64 maxBytes = call.has("max-bytes") ? std::max<qint64>(1, call.integer("max-bytes")) : 16 * 1024 * 1024;
    const int max = maxOf(call);
    Call::Finish finish = call.defer();
    QPointer<EditorView> guard(view);
    QPointer<SpellService> service(spell);
    retry(
        this, spell, &SpellService::checked,
        [this, guard, service, maxBytes, max, finish] {
            if (!guard || !service) {
                finish({}, QStringLiteral("The document was closed."));
                return true;
            }
            bool pending = false;
            const std::vector<EditorView::SpellingIssue> found = guard->spellingIssues(maxBytes, &pending);
            if (pending)
                return false;
            const Document &document = *guard->document();
            QJsonArray issues;
            QString text;
            int index = 0;
            for (const EditorView::SpellingIssue &issue : found) {
                if (index++ >= max)
                    break;
                QJsonObject at = position(document, issue.offset);
                at.insert(QStringLiteral("length"), issue.length);
                at.insert(QStringLiteral("kind"), issue.grammar ? QStringLiteral("grammar") : QStringLiteral("spelling"));
                at.insert(QStringLiteral("text"), maskText(issue.text));
                QString detail;
                if (issue.grammar) {
                    at.insert(QStringLiteral("message"), issue.message);
                    detail = issue.message;
                } else if (index <= 100) { // suggestions are quick, but not free
                    const QStringList suggestions = service->suggest(issue.text, 5);
                    at.insert(QStringLiteral("suggestions"), QJsonArray::fromStringList(suggestions));
                    detail = suggestions.join(QStringLiteral(", "));
                }
                issues.append(at);
                text += QStringLiteral("%1:%2: %3%4\n")
                            .arg(at.value(QStringLiteral("line")).toInteger())
                            .arg(at.value(QStringLiteral("column")).toInteger())
                            .arg(maskText(issue.text), detail.isEmpty() ? QString() : QStringLiteral(" -> ") + detail);
            }
            finish({{QStringLiteral("issues"), issues}, {QStringLiteral("count"), qint64(found.size())}, {QStringLiteral("text"), text}}, {});
            return true;
        },
        [finish] { finish({}, QStringLiteral("The spell checker did not finish in time; try again.")); });
    return {};
}

QJsonObject RemoteControl::spellCheck(Call &call)
{
    SpellService *spell = m_window->spellChecker();
    if (!spell)
        return call.fail(QStringLiteral("Spell checking is not available yet (it loads after the start); try again shortly."));
    const QString language = call.string("language");
    if (language.isEmpty() && (!spell->isEnabled() || spell->languages().isEmpty()))
        return call.fail(QStringLiteral("Spell checking is switched off, or no dictionary is installed (Preferences > Spelling)."));
    static const QRegularExpression wordPattern(QStringLiteral("\\p{L}[\\p{L}\\p{M}'’-]*\\p{L}|\\p{L}"));
    QStringList words;
    for (auto it = wordPattern.globalMatch(unmaskText(call.string("text"))); it.hasNext();) {
        const QString word = it.next().captured();
        if (!words.contains(word))
            words << word;
    }
    if (words.size() > 10000)
        return call.fail(QStringLiteral("At most 10000 different words at once."));
    Call::Finish finish = call.defer();
    QPointer<SpellService> service(spell);
    retry(
        this, spell, &SpellService::checked,
        [this, service, words, language, finish] {
            if (!service) {
                finish({}, QStringLiteral("Spell checking was switched off."));
                return true;
            }
            QStringList wrong;
            for (const QString &word : words) {
                const SpellService::State state = language.isEmpty() ? service->state(word) : service->stateIn(word, language);
                if (state == SpellService::State::Unknown)
                    return false;
                if (state == SpellService::State::Wrong)
                    wrong << word;
            }
            QJsonArray list;
            QString text;
            for (const QString &word : wrong) {
                const QStringList suggestions = language.isEmpty() ? service->suggest(word, 5) : service->suggestIn(word, language, 5);
                list.append(QJsonObject{{QStringLiteral("word"), maskText(word)}, {QStringLiteral("suggestions"), QJsonArray::fromStringList(suggestions)}});
                text += maskText(word) + (suggestions.isEmpty() ? QString() : QStringLiteral(" -> ") + suggestions.join(QStringLiteral(", "))) + QLatin1Char('\n');
            }
            finish({{QStringLiteral("wrong"), list}, {QStringLiteral("words"), qint64(words.size())}, {QStringLiteral("text"), text}}, {});
            return true;
        },
        [finish] { finish({}, QStringLiteral("The spell checker did not finish in time (is the language installed?).")); });
    return {};
}

// ---------------------------------------------------------------- search

QJsonObject RemoteControl::searchFind(Call &call)
{
    const bool files = call.command == QLatin1String("search.files");
    EditorView *view = files ? nullptr : target(call);
    if (!files && !view)
        return {};
    QString error;
    const SearchQuery query = queryOf(call, unmaskText(call.string("pattern")), &error);
    if (!error.isEmpty())
        return call.fail(error);
    if (query.pattern.isEmpty())
        return call.fail(QStringLiteral("Nothing to find."));
    const int max = maxOf(call);
    auto *job = new SearchJob(this);
    if (files) {
        SearchJob::FileOptions options;
        options.directory = call.has("folder") ? call.path("folder") : (call.cwd.isEmpty() ? QDir::currentPath() : call.cwd);
        if (!QFileInfo(options.directory).isDir()) {
            delete job;
            return call.fail(QStringLiteral("%1 is no folder.").arg(QDir::toNativeSeparators(options.directory)));
        }
        if (call.has("filter"))
            options.filters = call.string("filter");
        options.recursive = !call.flag("no-subfolders");
        for (int i = 0; i < m_window->m_tabs->count(); ++i) {
            if (EditorView *open = m_window->viewAt(i); open && !open->document()->filePath().isEmpty())
                options.openDocuments.push_back({open->document()->filePath(), open->document()->snapshot(), open->document()->textEncoding(),
                                                 quintptr(open->document())});
        }
        if (!SearchPattern::compile(query, &error)) {
            delete job;
            return call.fail(error);
        }
        job->searchFiles(options, query);
    } else {
        const Document *document = view->document();
        const auto pattern = SearchPattern::compile(query, &error, document->textEncoding());
        if (!pattern) {
            delete job;
            return call.fail(error);
        }
        job->searchText(document->snapshot(), document->displayName(), quintptr(document), *pattern);
    }
    Call::Finish finish = call.defer();
    auto results = std::make_shared<QJsonArray>();
    auto text = std::make_shared<QString>();
    auto truncated = std::make_shared<bool>(false);
    QPointer<EditorView> guard(view);
    auto sources = std::make_shared<QSet<QString>>();
    // The answer once: at the end, or when `max` is reached (a cancelled job sends no finished()).
    const auto answer = [results, text, sources, finish](bool cut) {
        finish({{QStringLiteral("matches"), *results},
                {QStringLiteral("count"), results->size()},
                {QStringLiteral("files"), sources->size()},
                {QStringLiteral("truncated"), cut},
                {QStringLiteral("text"), *text}},
               {});
    };
    connect(job, &SearchJob::resultsFound, this, [this, job, results, text, truncated, sources, answer, max, files, guard](const QList<SearchResult> &found) {
        if (*truncated)
            return;
        for (const SearchResult &result : found) {
            if (results->size() >= max) {
                *truncated = true;
                answer(true);
                QTimer::singleShot(0, job, [job] {
                    job->cancel();
                    job->deleteLater();
                });
                return;
            }
            sources->insert(result.source);
            QJsonObject entry;
            qint64 line = result.line + 1;
            qint64 column = result.matchStart + 1;
            if (!files && guard) {
                entry = position(*guard->document(), result.offset);
                line = entry.value(QStringLiteral("line")).toInteger(line);
                column = entry.value(QStringLiteral("column")).toInteger(column);
            } else {
                entry.insert(QStringLiteral("file"), QDir::toNativeSeparators(result.source));
                entry.insert(QStringLiteral("offset"), result.offset);
                entry.insert(QStringLiteral("line"), line);
                entry.insert(QStringLiteral("column"), column);
            }
            entry.insert(QStringLiteral("length"), result.length);
            const QString lineText = maskText(result.lineText);
            entry.insert(QStringLiteral("lineText"), lineText);
            results->append(entry);
            *text += (files ? QDir::toNativeSeparators(result.source) + QLatin1Char(':') : QString())
                + QStringLiteral("%1:%2: %3\n").arg(line).arg(column).arg(lineText);
        }
    });
    connect(job, &SearchJob::finished, this, [job, truncated, answer](int, int, bool, bool jobTruncated) {
        job->deleteLater();
        if (!*truncated)
            answer(jobTruncated);
    });
    return {};
}

QJsonObject RemoteControl::searchReplace(Call &call)
{
    EditorView *view = editableTarget(call);
    if (!view)
        return {};
    Document *document = view->document();
    QString error;
    const SearchQuery query = queryOf(call, unmaskText(call.string("pattern")), &error);
    if (!error.isEmpty())
        return call.fail(error);
    const auto compiled = SearchPattern::compile(query, &error, document->textEncoding());
    if (!compiled)
        return call.fail(error);
    const QString replaceWith = unmaskText(call.string("with"));
    struct Replacement
    {
        qint64 offset;
        qint64 length;
        QByteArray bytes;
    };
    std::vector<Replacement> replacements;
    const PieceTable snapshot = document->snapshot();
    TextSearch::forEachMatch(snapshot, *compiled, 0, snapshot.size(), [&](const SearchMatch &match) {
        replacements.push_back({match.offset, match.length, compiled->replacement(replaceWith, match.captures)});
        return true;
    });
    // Back to front, so earlier offsets stay valid; one undo step (as Replace All).
    document->beginCompoundEdit();
    for (auto it = replacements.rbegin(); it != replacements.rend(); ++it)
        document->replace(it->offset, it->length, it->bytes);
    document->endCompoundEdit();
    return {{QStringLiteral("replaced"), qint64(replacements.size())}};
}

// ---------------------------------------------------------------- comparisons

ComparePage *RemoteControl::compareTarget(Call &call)
{
    const auto pageAt = [this](int index) { return qobject_cast<ComparePage *>(m_window->m_tabs->widget(index)); };
    if (call.has("compare")) {
        ComparePage *page = pageAt(int(call.integer("compare")));
        if (!page)
            call.error = QStringLiteral("Tab %1 is no comparison (see \"wplus doc list\").").arg(call.integer("compare"));
        return page;
    }
    if (ComparePage *page = pageAt(m_window->m_tabs->currentIndex()))
        return page;
    ComparePage *only = nullptr;
    for (int i = 0; i < m_window->m_tabs->count(); ++i) {
        if (ComparePage *page = pageAt(i)) {
            if (only) {
                call.error = QStringLiteral("Several comparisons are open; choose one with --compare <tab>.");
                return nullptr;
            }
            only = page;
        }
    }
    if (!only)
        call.error = QStringLiteral("No comparison is open (\"wplus compare open <left> <right>\").");
    return only;
}

QJsonObject RemoteControl::compareOpen(Call &call)
{
    const QString left = call.path("left"), right = call.path("right");
    for (const QString &path : {left, right})
        if (!QFileInfo(path).isFile())
            return call.fail(QStringLiteral("%1 is no file.").arg(QDir::toNativeSeparators(path)));
    const int before = m_window->m_tabs->count();
    m_window->compareFiles(left, right);
    if (m_window->m_tabs->count() == before && !qobject_cast<ComparePage *>(m_window->m_tabs->currentWidget()))
        return call.fail(QStringLiteral("The files could not be compared."));
    return {{QStringLiteral("compare"), m_window->m_tabs->currentIndex()}, {QStringLiteral("title"), m_window->m_tabs->tabText(m_window->m_tabs->currentIndex())}};
}

QJsonObject RemoteControl::compareDiff(Call &call)
{
    ComparePage *page = compareTarget(call);
    if (!page)
        return {};
    if (page->isByteMode() || page->isImageMode())
        return call.fail(QStringLiteral("This comparison shows bytes or pictures; it has no line blocks."));
    const bool withText = call.flag("text");
    Call::Finish finish = call.defer();
    QPointer<ComparePage> guard(page);
    retry(
        this, page, &ComparePage::compared,
        [this, guard, withText, finish] {
            if (!guard) {
                finish({}, QStringLiteral("The comparison was closed."));
                return true;
            }
            if (guard->isComparing() || !guard->result())
                return false;
            const DiffResult &result = *guard->result();
            QJsonArray blocks;
            QString text;
            const auto lines = [this](const Document *document, qint64 first, qint64 count) {
                QJsonArray list;
                if (!document)
                    return list;
                for (qint64 line = first; line < first + std::min<qint64>(count, 200) && line < document->lineCount(); ++line) {
                    const qint64 start = document->lineStart(line);
                    const qint64 end = line + 1 < document->lineCount() ? document->lineStart(line + 1) : document->size();
                    QString value = maskText(decodeToString(document->read(start, end - start), document->textEncoding()));
                    while (value.endsWith(QLatin1Char('\n')) || value.endsWith(QLatin1Char('\r')))
                        value.chop(1);
                    list.append(value);
                }
                return list;
            };
            int index = 0;
            for (const DiffBlock &block : result.blocks) {
                if (block.kind == DiffBlock::Kind::Equal)
                    continue;
                QJsonObject entry{{QStringLiteral("index"), index++},
                                  {QStringLiteral("kind"), kindName(block.kind)},
                                  {QStringLiteral("left"), lineSpan(block.leftLine, block.leftCount)},
                                  {QStringLiteral("right"), lineSpan(block.rightLine, block.rightCount)}};
                text += QStringLiteral("%1 left %2, right %3\n").arg(kindName(block.kind), lineSpan(block.leftLine, block.leftCount),
                                                                      lineSpan(block.rightLine, block.rightCount));
                if (withText) {
                    const QJsonArray leftLines = lines(guard->document(true), block.leftLine, block.leftCount);
                    const QJsonArray rightLines = lines(guard->document(false), block.rightLine, block.rightCount);
                    entry.insert(QStringLiteral("leftText"), leftLines);
                    entry.insert(QStringLiteral("rightText"), rightLines);
                    for (const QJsonValue &line : leftLines)
                        text += QStringLiteral("  - ") + line.toString() + QLatin1Char('\n');
                    for (const QJsonValue &line : rightLines)
                        text += QStringLiteral("  + ") + line.toString() + QLatin1Char('\n');
                }
                blocks.append(entry);
            }
            if (blocks.isEmpty())
                text = result.complete ? QStringLiteral("identical\n") : QStringLiteral("not compared completely\n");
            finish({{QStringLiteral("differences"), blocks},
                    {QStringLiteral("count"), blocks.size()},
                    {QStringLiteral("identical"), result.identical()},
                    {QStringLiteral("complete"), result.complete},
                    {QStringLiteral("approximate"), result.approximate},
                    {QStringLiteral("text"), text}},
                   {});
            return true;
        },
        [finish] { finish({}, QStringLiteral("The comparison did not finish in time.")); });
    return {};
}

QJsonObject RemoteControl::compareGo(Call &call)
{
    ComparePage *page = compareTarget(call);
    if (!page)
        return {};
    if (!page->gotoDifference(call.command == QLatin1String("compare.next") ? 1 : -1))
        return call.fail(QStringLiteral("There is no further difference."));
    QJsonObject result{{QStringLiteral("current"), page->currentDifference()}};
    if (const DiffResult *diff = page->result(); diff && page->currentDifference() >= 0 && page->currentDifference() < int(diff->blocks.size())) {
        const DiffBlock &block = diff->blocks[size_t(page->currentDifference())];
        result.insert(QStringLiteral("kind"), kindName(block.kind));
        result.insert(QStringLiteral("left"), lineSpan(block.leftLine, block.leftCount));
        result.insert(QStringLiteral("right"), lineSpan(block.rightLine, block.rightCount));
    }
    return result;
}

QJsonObject RemoteControl::compareCopy(Call &call)
{
    ComparePage *page = compareTarget(call);
    if (!page)
        return {};
    const QString to = call.string("to").toLower();
    if (to != QLatin1String("right") && to != QLatin1String("left"))
        return call.fail(QStringLiteral("--to is \"right\" or \"left\"."));
    if (!page->copyToOtherSide(to == QLatin1String("right"), call.flag("all")))
        return call.fail(QStringLiteral("Nothing was copied (no difference here, or that side is read-only)."));
    return {{QStringLiteral("copied"), to}};
}

// ---------------------------------------------------------------- bytes

QJsonObject RemoteControl::bytesRead(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    const qint64 offset = call.integer("offset");
    const qint64 length = call.has("length") ? call.integer("length") : 256;
    if (offset < 0 || offset > document.size() || length < 0)
        return call.fail(QStringLiteral("--offset/--length lie outside the document (%1 bytes).").arg(document.size()));
    if (length > 1024 * 1024)
        return call.fail(QStringLiteral("At most 1 MiB at once."));
    const QByteArray bytes = document.read(offset, std::min(length, document.size() - offset));
    QJsonObject result{{QStringLiteral("offset"), offset}, {QStringLiteral("length"), bytes.size()}, {QStringLiteral("hex"), hexBytes(bytes)}};
    if (call.flag("dump")) {
        // Bytes are not text here: no masking needed for hex, but the text column is masked.
        QString text;
        for (qsizetype row = 0; row < bytes.size(); row += 16) {
            const QByteArray part = bytes.mid(row, 16);
            QString printable;
            for (const char c : part)
                printable += c >= 0x20 && c < 0x7F ? QLatin1Char(c) : QLatin1Char('.');
            text += QStringLiteral("%1  %2  %3\n")
                        .arg(QString::number(offset + row, 16).toUpper().rightJustified(8, QLatin1Char('0')),
                             hexBytes(part).leftJustified(47, QLatin1Char(' ')), maskText(printable));
        }
        result.insert(QStringLiteral("text"), text);
    }
    return result;
}

QJsonObject RemoteControl::bytesWrite(Call &call)
{
    EditorView *view = editableTarget(call);
    if (!view)
        return {};
    if (!call.has("offset"))
        return call.fail(QStringLiteral("--offset is needed."));
    QString digits = call.string("hex");
    digits.remove(QRegularExpression(QStringLiteral("[\\s,:]|0x")));
    static const QRegularExpression hexOnly(QStringLiteral("^([0-9A-Fa-f]{2})+$"));
    if (!hexOnly.match(digits).hasMatch())
        return call.fail(QStringLiteral("The bytes must be hex digits in pairs, e.g. \"90 90 C3\"."));
    Document *document = view->document();
    if (document->textEncoding() != document->encoding().encoding)
        return call.fail(QStringLiteral("This document is converted (UTF-16/32): its bytes in memory are not the file's."));
    const QByteArray bytes = QByteArray::fromHex(digits.toLatin1());
    const qint64 offset = call.integer("offset");
    if (offset < 0 || offset > document->size())
        return call.fail(QStringLiteral("--offset lies outside the document (%1 bytes).").arg(document->size()));
    document->beginCompoundEdit();
    document->replace(offset, std::min<qint64>(bytes.size(), document->size() - offset), bytes);
    document->endCompoundEdit();
    return {{QStringLiteral("written"), bytes.size()}, {QStringLiteral("offset"), offset}};
}

// ---------------------------------------------------------------- reverse engineering

QJsonObject RemoteControl::reMap(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const PieceTable text = view->document()->snapshot();
    const std::optional<ExecutableMap> map = readExecutableMap(readerOf(text), text.size());
    if (!map)
        return call.fail(QStringLiteral("This is no program file (PE, ELF, Mach-O)."));
    QJsonArray regions;
    for (const ExecutableRegion &region : map->regions)
        regions.append(QJsonObject{{QStringLiteral("name"), region.name},
                                   {QStringLiteral("address"), hex(qint64(region.address))},
                                   {QStringLiteral("size"), hex(qint64(region.size))},
                                   {QStringLiteral("fileOffset"), hex(region.fileOffset)},
                                   {QStringLiteral("fileSize"), hex(region.fileSize)},
                                   {QStringLiteral("code"), region.code}});
    QJsonObject result{{QStringLiteral("format"), map->format},
                       {QStringLiteral("machine"), map->machine},
                       {QStringLiteral("imageBase"), hex(qint64(map->imageBase))},
                       {QStringLiteral("regions"), regions}};
    if (map->entryPoint) {
        result.insert(QStringLiteral("entryPoint"), hex(qint64(*map->entryPoint)));
        if (const auto at = map->locate(*map->entryPoint).fileOffset)
            result.insert(QStringLiteral("entryOffset"), hex(*at));
    }
    return result;
}

QJsonObject RemoteControl::reStrings(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    StringScanOptions options;
    options.minLength = call.has("min") ? int(std::clamp<qint64>(call.integer("min"), 1, 1000)) : 4;
    options.utf16 = !call.flag("no-utf16");
    options.maxTextLength = 500;
    const int max = maxOf(call);
    const QString contains = call.string("contains");
    const PieceTable text = view->document()->snapshot();
    Call::Finish finish = call.defer();
    QPointer<RemoteControl> self(this);
    QThreadPool::globalInstance()->start([self, text, options, max, contains, finish] {
        std::atomic_bool enough{false};
        QList<FoundString> strings;
        qint64 total = 0;
        scanStrings(text, options, &enough, [&](QList<FoundString> &&batch) {
            for (FoundString &found : batch) {
                if (!contains.isEmpty() && !found.text.contains(contains, Qt::CaseInsensitive))
                    continue;
                ++total;
                if (strings.size() < max)
                    strings.push_back(std::move(found));
                else
                    enough = true;
            }
        });
        QMetaObject::invokeMethod(qApp, [self, strings, enough = bool(enough), finish] {
            if (!self)
                return;
            QJsonArray list;
            QString out;
            for (const FoundString &found : strings) {
                const QString value = self->maskText(found.text);
                list.append(QJsonObject{{QStringLiteral("offset"), hex(found.offset)},
                                        {QStringLiteral("utf16"), found.utf16},
                                        {QStringLiteral("text"), value}});
                out += QStringLiteral("%1 %2 %3\n").arg(hex(found.offset), found.utf16 ? QStringLiteral("U") : QStringLiteral("A"), value);
            }
            finish({{QStringLiteral("strings"), list}, {QStringLiteral("truncated"), enough}, {QStringLiteral("text"), out}}, {});
        });
    });
    return {};
}

QJsonObject RemoteControl::reEntropy(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const int blocks = call.has("blocks") ? int(std::clamp<qint64>(call.integer("blocks"), 1, 4096)) : 64;
    const PieceTable text = view->document()->snapshot();
    Call::Finish finish = call.defer();
    QThreadPool::globalInstance()->start([text, blocks, finish] {
        const EntropyProfile profile = entropyProfile(text, blocks);
        QMetaObject::invokeMethod(qApp, [profile, size = text.size(), finish] {
            QJsonArray values;
            QString out;
            for (size_t i = 0; i < profile.values.size(); ++i) {
                const double value = std::round(double(profile.values[i]) * 100) / 100;
                values.append(value);
                const qint64 start = qint64(i) * profile.blockSize;
                out += QStringLiteral("%1  %2  %3\n")
                           .arg(hex(start).leftJustified(12, QLatin1Char(' ')), QString::number(value, 'f', 2),
                                QString(int(value * 4 + 0.5), QLatin1Char('#')));
            }
            finish({{QStringLiteral("blockSize"), profile.blockSize},
                    {QStringLiteral("size"), size},
                    {QStringLiteral("values"), values},
                    {QStringLiteral("text"), out}},
                   {});
        });
    });
    return {};
}

QJsonObject RemoteControl::reDisasm(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const PieceTable text = view->document()->snapshot();
    const auto read = readerOf(text);
    const std::optional<ExecutableMap> map = readExecutableMap(read, text.size());
    X86::Mode mode = X86::Mode::Bits64;
    if (map && (map->machine == QLatin1String("x86")))
        mode = X86::Mode::Bits32;
    else if (map && map->machine != QLatin1String("x64"))
        return call.fail(QStringLiteral("The program is for %1; only x86 and x64 are disassembled.").arg(map->machine));
    if (call.has("bits")) {
        const qint64 bits = call.integer("bits");
        if (bits != 16 && bits != 32 && bits != 64)
            return call.fail(QStringLiteral("--bits is 16, 32 or 64."));
        mode = X86::Mode(bits);
    }
    qint64 offset = 0;
    if (call.has("address")) {
        const std::optional<quint64> address = parseAddress(call.string("address"));
        if (!address)
            return call.fail(QStringLiteral("\"%1\" is no address.").arg(call.string("address")));
        if (!map)
            offset = qint64(*address);
        else if (const auto at = map->locate(*address).fileOffset)
            offset = *at;
        else
            return call.fail(QStringLiteral("Address %1 is not in the file.").arg(hex(qint64(*address))));
    } else if (call.has("offset")) {
        offset = call.integer("offset");
    } else if (map && map->entryPoint) {
        offset = map->locate(*map->entryPoint).fileOffset.value_or(0);
    }
    if (offset < 0 || offset >= text.size())
        return call.fail(QStringLiteral("The offset lies outside the document (%1 bytes).").arg(text.size()));
    const int count = call.has("count") ? int(std::clamp<qint64>(call.integer("count"), 1, 5000)) : 32;
    const QByteArray bytes = read(offset, qint64(count) * 15);
    const auto addressOf = [&map](qint64 at) -> std::optional<quint64> {
        return map ? map->addressOf(at).address : std::optional<quint64>(quint64(at));
    };
    QJsonArray list;
    QString out;
    qint64 position = 0;
    for (int i = 0; i < count && position < bytes.size(); ++i) {
        const std::optional<quint64> address = addressOf(offset + position);
        const X86::Instruction instruction =
            X86::decode(reinterpret_cast<const uchar *>(bytes.constData()) + position, bytes.size() - position, address.value_or(0), mode);
        const QByteArray raw = bytes.mid(position, instruction.length);
        const QString where = address ? hex(qint64(*address)) : QStringLiteral("-");
        list.append(QJsonObject{{QStringLiteral("offset"), hex(offset + position)},
                                {QStringLiteral("address"), where},
                                {QStringLiteral("bytes"), hexBytes(raw)},
                                {QStringLiteral("text"), instruction.text()}});
        out += QStringLiteral("%1  %2  %3\n").arg(where.leftJustified(18, QLatin1Char(' ')), hexBytes(raw).leftJustified(30, QLatin1Char(' ')), instruction.text());
        position += std::max(1, instruction.length);
    }
    return {{QStringLiteral("bits"), int(mode)}, {QStringLiteral("instructions"), list}, {QStringLiteral("text"), out}};
}

QJsonObject RemoteControl::reYara(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const QString path = call.path("rules");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return call.fail(QStringLiteral("%1 cannot be read.").arg(QDir::toNativeSeparators(path)));
    const Yara::CompileResult compiled = Yara::compile(file.readAll(), Yara::includeFromDirectory(QFileInfo(path).absolutePath()));
    QStringList problems;
    for (const Yara::Problem &problem : compiled.problems)
        problems << QStringLiteral("line %1: %2%3").arg(problem.line).arg(problem.warning ? QStringLiteral("warning: ") : QString(), problem.message);
    if (compiled.runnable == 0)
        return call.fail(QStringLiteral("No rule can run.\n") + problems.join(QLatin1Char('\n')));
    const PieceTable text = view->document()->snapshot();
    Call::Finish finish = call.defer();
    QThreadPool::globalInstance()->start([text, rules = compiled.rules, problems, finish] {
        const Yara::ScanResult scan = Yara::scan(*rules, readerOf(text), text.size());
        QMetaObject::invokeMethod(qApp, [scan, problems, finish] {
            QJsonArray matched;
            QString out;
            for (const Yara::RuleResult &rule : scan.rules) {
                if (!rule.matched)
                    continue;
                QJsonArray strings;
                out += rule.name + (rule.tags.isEmpty() ? QString() : QStringLiteral(" [") + rule.tags.join(QLatin1Char(' ')) + QLatin1Char(']')) + QLatin1Char('\n');
                for (const Yara::StringResult &string : rule.strings) {
                    QJsonArray offsets;
                    for (const Yara::Match &match : string.matches.mid(0, 20))
                        offsets.append(hex(match.offset));
                    strings.append(QJsonObject{{QStringLiteral("id"), string.id}, {QStringLiteral("count"), string.matches.size()}, {QStringLiteral("offsets"), offsets}});
                    if (!string.matches.isEmpty())
                        out += QStringLiteral("  %1: %2 match(es), first at %3\n").arg(string.id).arg(string.matches.size()).arg(hex(string.matches.first().offset));
                }
                matched.append(QJsonObject{{QStringLiteral("rule"), rule.name}, {QStringLiteral("tags"), QJsonArray::fromStringList(rule.tags)}, {QStringLiteral("strings"), strings}});
            }
            QStringList notes = problems;
            for (const Yara::Problem &problem : scan.problems)
                notes << problem.message;
            if (matched.isEmpty())
                out += QStringLiteral("no rule matched\n");
            for (const QString &note : notes)
                out += QStringLiteral("note: ") + note + QLatin1Char('\n');
            finish({{QStringLiteral("matched"), matched}, {QStringLiteral("problems"), QJsonArray::fromStringList(notes)}, {QStringLiteral("text"), out}}, {});
        });
    });
    return {};
}

QJsonObject RemoteControl::rePatches(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document *document = view->document();
    if (const QString reason = PatchPanel::unsupportedReason(document); !reason.isEmpty())
        return call.fail(reason);
    const bool dif = call.flag("dif");
    const QString fileName = QFileInfo(document->filePath()).fileName();
    const qint64 bom = bomBytes(document->encoding()).size();
    Call::Finish finish = call.defer();
    PatchPanel::compareWithDisk(document, std::make_shared<std::atomic_bool>(false),
                                [dif, fileName, bom, finish](std::optional<PatchList> list, bool readable) {
                                    if (!readable || !list)
                                        return finish({}, QStringLiteral("The file on disk cannot be read."));
                                    if (dif)
                                        return finish({{QStringLiteral("text"), QString::fromLatin1(writeIdaDif(*list, fileName, bom))}}, {});
                                    QJsonArray patches;
                                    QString out;
                                    for (const BytePatch &patch : list->patches) {
                                        if (patches.size() >= 1000)
                                            break;
                                        patches.append(QJsonObject{{QStringLiteral("offset"), hex(patch.offset)},
                                                                   {QStringLiteral("original"), hexBytes(patch.original.left(256))},
                                                                   {QStringLiteral("patched"), hexBytes(patch.patched.left(256))}});
                                        out += QStringLiteral("%1: %2 -> %3\n").arg(hex(patch.offset), hexBytes(patch.original.left(32)), hexBytes(patch.patched.left(32)));
                                    }
                                    if (patches.isEmpty())
                                        out = QStringLiteral("no changed bytes\n");
                                    finish({{QStringLiteral("patches"), patches},
                                            {QStringLiteral("count"), qint64(list->patches.size())},
                                            {QStringLiteral("complete"), list->complete},
                                            {QStringLiteral("text"), out}},
                                           {});
                                });
    return {};
}

QJsonObject RemoteControl::reStructure(Call &call)
{
    int tab = -1;
    EditorView *view = target(call, &tab);
    if (!view)
        return {};
    DocumentPage *page = m_window->pageAt(tab);
    BinaryAnalysis *analysis = page ? page->binary() : nullptr;
    if (!analysis)
        return call.fail(QStringLiteral("No binary format was recognized in this document (\"wplus re template\" runs a structure)."));
    const int max = maxOf(call, 2000);
    const bool around = call.has("offset");
    const qint64 at = call.integer("offset");
    Call::Finish finish = call.defer();
    QPointer<BinaryAnalysis> guard(analysis);
    retry(
        this, analysis, &BinaryAnalysis::changed,
        [this, guard, max, around, at, finish] {
            if (!guard) {
                finish({}, QStringLiteral("The document was closed."));
                return true;
            }
            if (guard->isPending() || !guard->structure())
                return false;
            const std::vector<BinaryRegion> &regions = guard->structure()->regions;
            QJsonArray list;
            QString out;
            std::vector<int> depth(regions.size(), 0);
            for (size_t i = 0; i < regions.size() && list.size() < max; ++i) {
                const BinaryRegion &region = regions[i];
                if (region.parent >= 0 && size_t(region.parent) < i)
                    depth[i] = depth[size_t(region.parent)] + 1;
                if (around && (at < region.start || at >= region.end))
                    continue;
                const QString value = maskText(region.value);
                QJsonObject entry{{QStringLiteral("start"), hex(region.start)},
                                  {QStringLiteral("end"), hex(region.end)},
                                  {QStringLiteral("name"), region.name},
                                  {QStringLiteral("depth"), depth[i]}};
                if (region.field) {
                    entry.insert(QStringLiteral("type"), region.type);
                    entry.insert(QStringLiteral("value"), value);
                }
                list.append(entry);
                out += QString(depth[i] * 2, QLatin1Char(' ')) + QStringLiteral("%1 %2").arg(hex(region.start), region.name)
                    + (region.field ? QStringLiteral(" (%1) = %2").arg(region.type, value) : QString()) + QLatin1Char('\n');
            }
            finish({{QStringLiteral("parts"), list}, {QStringLiteral("count"), qint64(regions.size())}, {QStringLiteral("text"), out}}, {});
            return true;
        },
        [finish] { finish({}, QStringLiteral("The analysis did not finish in time.")); });
    return {};
}

QJsonObject RemoteControl::reTemplate(Call &call)
{
    int tab = -1;
    EditorView *view = target(call, &tab);
    if (!view)
        return {};
    AppliedStructure structure;
    structure.file = call.path("file");
    structure.type = call.string("type");
    structure.offset = call.integer("offset");
    structure.bigEndian = call.flag("big-endian");
    QString error;
    const std::optional<BinaryAnalysis::Overlay> overlay =
        StructureDialog::overlayFor(structure, StructureDialog::folder(m_settings->dataDirectory()), &error);
    if (!overlay)
        return call.fail(error);
    if (call.flag("apply")) {
        DocumentPage *page = m_window->pageAt(tab);
        if (!page || !m_window->applyStructure(page, structure, &error))
            return call.fail(error.isEmpty() ? QStringLiteral("The structure could not be applied.") : error);
    }
    const int max = maxOf(call, 2000);
    const PieceTable text = view->document()->snapshot();
    TemplateRunOptions options = overlay->options;
    options.fileName = view->document()->filePath();
    Call::Finish finish = call.defer();
    QPointer<RemoteControl> self(this);
    QThreadPool::globalInstance()->start([self, text, program = overlay->program, options, max, finish] {
        const std::atomic_bool cancelled{false};
        const TemplateResult result = program->run(text.size(), readerOf(text), cancelled, options);
        QMetaObject::invokeMethod(qApp, [self, result, max, finish] {
            if (!self)
                return;
            QJsonArray nodes;
            QString out;
            std::vector<int> depth(result.nodes.size(), 0);
            for (size_t i = 0; i < result.nodes.size() && nodes.size() < max; ++i) {
                const TemplateNode &node = result.nodes[i];
                if (node.parent >= 0 && size_t(node.parent) < i)
                    depth[i] = depth[size_t(node.parent)] + 1;
                const QString value = self->maskText(node.value);
                QJsonObject entry{{QStringLiteral("start"), hex(node.start)},
                                  {QStringLiteral("end"), hex(node.end)},
                                  {QStringLiteral("name"), node.name},
                                  {QStringLiteral("type"), node.typeName.isEmpty() ? node.type : node.typeName},
                                  {QStringLiteral("depth"), depth[i]}};
                if (node.field)
                    entry.insert(QStringLiteral("value"), value);
                nodes.append(entry);
                out += QString(depth[i] * 2, QLatin1Char(' ')) + QStringLiteral("%1 %2 %3").arg(hex(node.start), node.typeName.isEmpty() ? node.type : node.typeName, node.name)
                    + (node.field ? QStringLiteral(" = ") + value : QString()) + QLatin1Char('\n');
            }
            for (const QString &line : result.output)
                out += QStringLiteral("output: ") + self->maskText(line) + QLatin1Char('\n');
            if (!result.error.isEmpty())
                out += QStringLiteral("error (line %1): %2\n").arg(result.errorLine).arg(result.error);
            QJsonObject answer{{QStringLiteral("parts"), nodes},
                               {QStringLiteral("count"), qint64(result.nodes.size())},
                               {QStringLiteral("output"), QJsonArray::fromStringList(result.output)},
                               {QStringLiteral("complete"), result.complete},
                               {QStringLiteral("text"), out}};
            if (!result.error.isEmpty()) {
                answer.insert(QStringLiteral("error"), result.error);
                answer.insert(QStringLiteral("errorLine"), result.errorLine);
            }
            finish(answer, {});
        });
    });
    return {};
}

// ---------------------------------------------------------------- plugins

QJsonObject RemoteControl::pluginList(Call &)
{
    QJsonArray list;
    QString out;
    if (PluginManager *plugins = m_window->plugins()) {
        for (const PluginManager::PluginCliCommand &entry : plugins->cliCommands()) {
            list.append(QJsonObject{{QStringLiteral("name"), entry.command.name},
                                    {QStringLiteral("plugin"), entry.pluginName},
                                    {QStringLiteral("summary"), entry.command.summary},
                                    {QStringLiteral("usage"), entry.command.usage},
                                    {QStringLiteral("changes"), entry.command.changes}});
            out += QStringLiteral("%1  (%2)\n    %3\n").arg(entry.command.name, entry.pluginName, entry.command.summary);
            if (!entry.command.usage.isEmpty())
                out += QStringLiteral("    input: ") + entry.command.usage + QLatin1Char('\n');
        }
    }
    if (list.isEmpty())
        out = QStringLiteral("No active plugin has commands.\n");
    return {{QStringLiteral("commands"), list}, {QStringLiteral("text"), out}};
}

QJsonObject RemoteControl::pluginRun(Call &call)
{
    const QString name = call.string("name");
    PluginManager *plugins = m_window->plugins();
    if (plugins) {
        for (const PluginManager::PluginCliCommand &entry : plugins->cliCommands()) {
            if (entry.command.name != name)
                continue;
            Call::Finish finish = call.defer();
            QPointer<RemoteControl> self(this);
            entry.command.run(unmaskText(call.string("input")), [self, finish](const QString &output, const QString &error) {
                if (!self)
                    return;
                if (!error.isEmpty())
                    finish({}, error);
                else
                    finish({{QStringLiteral("text"), self->maskText(output)}}, {});
            });
            return {};
        }
    }
    return call.fail(QStringLiteral("No plugin command \"%1\" (see \"wplus plugin list\").").arg(name));
}

} // namespace wplus
