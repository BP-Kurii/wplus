#include "RemoteControl.h"
#include "RemoteControlCall.h"

#include "AppSettings.h"
#include "ComparePage.h"
#include "DocumentPage.h"
#include "DocumentTabs.h"
#include "GraphicActions.h"
#include "MainWindow.h"
#include "SettingsProfiles.h"

#include "cli/CliSpec.h"
#include "core/Document.h"
#include "core/Encoding.h"
#include "core/LineDecoder.h"
#include "core/TextPosition.h"
#include "editor/DisplayFilterSet.h"
#include "editor/EditorView.h"
#include "editor/FormatRegistry.h"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QStatusBar>

namespace wplus {

namespace {

constexpr qint64 kWholeDocumentLimit = 4 * 1024 * 1024; // doc read without a range
constexpr qint64 kRangeLimit = 16 * 1024 * 1024;        // any text that leaves w+ at once
constexpr qint64 kSelectionTextLimit = 64 * 1024;       // context: the selection's text

QJsonObject failure(const QString &error, bool refused = false)
{
    QJsonObject answer{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
    if (refused)
        answer.insert(QStringLiteral("refused"), true);
    return answer;
}

QString lineEndingName(Document::LineEnding ending)
{
    switch (ending) {
    case Document::LineEnding::LF:
        return QStringLiteral("LF");
    case Document::LineEnding::CRLF:
        return QStringLiteral("CRLF");
    case Document::LineEnding::CR:
        return QStringLiteral("CR");
    }
    return {};
}

// "12:5" -> {12, 5}; "12" -> {12, 1}.
std::optional<std::pair<qint64, qint64>> lineColumn(const QString &text)
{
    const QStringList parts = text.split(QLatin1Char(':'));
    bool okLine = false, okColumn = true;
    const qint64 line = parts.value(0).toLongLong(&okLine);
    const qint64 column = parts.size() > 1 ? parts[1].toLongLong(&okColumn) : 1;
    if (!okLine || !okColumn || parts.size() > 2 || line < 1 || column < 1)
        return std::nullopt;
    return std::pair{line, column};
}

} // namespace


RemoteControl::RemoteControl(MainWindow *window, AppSettings *settings)
    : QObject(window)
    , m_window(window)
    , m_settings(settings)
{
}

const std::vector<std::pair<QString, RemoteControl::Handler>> &RemoteControl::handlers()
{
    static const std::vector<std::pair<QString, Handler>> list{
        {QStringLiteral("context"), &RemoteControl::context},
        {QStringLiteral("doc.list"), &RemoteControl::docList},
        {QStringLiteral("doc.info"), &RemoteControl::docInfo},
        {QStringLiteral("doc.read"), &RemoteControl::docRead},
        {QStringLiteral("doc.open"), &RemoteControl::docOpen},
        {QStringLiteral("doc.new"), &RemoteControl::docNew},
        {QStringLiteral("doc.activate"), &RemoteControl::docActivate},
        {QStringLiteral("doc.save"), &RemoteControl::docSave},
        {QStringLiteral("doc.close"), &RemoteControl::docClose},
        {QStringLiteral("edit.caret"), &RemoteControl::editCaret},
        {QStringLiteral("edit.select"), &RemoteControl::editSelect},
        {QStringLiteral("edit.selection"), &RemoteControl::editSelection},
        {QStringLiteral("edit.insert"), &RemoteControl::editInsert},
        {QStringLiteral("edit.replace"), &RemoteControl::editReplace},
        {QStringLiteral("edit.copy"), &RemoteControl::editClipboard},
        {QStringLiteral("edit.cut"), &RemoteControl::editClipboard},
        {QStringLiteral("edit.paste"), &RemoteControl::editClipboard},
        {QStringLiteral("edit.undo"), &RemoteControl::editClipboard},
        {QStringLiteral("edit.redo"), &RemoteControl::editClipboard},
        {QStringLiteral("edit.scroll"), &RemoteControl::editScroll},
        {QStringLiteral("view.mode"), &RemoteControl::viewMode},
        {QStringLiteral("view.language"), &RemoteControl::viewLanguage},
        {QStringLiteral("view.languages"), &RemoteControl::viewLanguages},
        {QStringLiteral("view.zoom"), &RemoteControl::viewZoom},
        {QStringLiteral("run"), &RemoteControl::run},
        {QStringLiteral("settings.get"), &RemoteControl::settingsGet},
        {QStringLiteral("settings.set"), &RemoteControl::settingsSet},
        {QStringLiteral("settings.reset"), &RemoteControl::settingsSet},
        {QStringLiteral("settings.revert"), &RemoteControl::settingsTemporary},
        {QStringLiteral("settings.keep"), &RemoteControl::settingsTemporary},
        {QStringLiteral("profile.list"), &RemoteControl::profileList},
        {QStringLiteral("profile.show"), &RemoteControl::profileShow},
        {QStringLiteral("profile.save"), &RemoteControl::profileSave},
        {QStringLiteral("profile.load"), &RemoteControl::profileLoad},
        {QStringLiteral("profile.delete"), &RemoteControl::profileDelete},
        {QStringLiteral("restore.list"), &RemoteControl::restoreList},
        {QStringLiteral("restore.create"), &RemoteControl::restoreCreate},
        {QStringLiteral("restore.apply"), &RemoteControl::restoreApply},
        {QStringLiteral("restore.delete"), &RemoteControl::restoreDelete},
        {QStringLiteral("issues.syntax"), &RemoteControl::issuesSyntax},
        {QStringLiteral("issues.spelling"), &RemoteControl::issuesSpelling},
        {QStringLiteral("spell.check"), &RemoteControl::spellCheck},
        {QStringLiteral("search.find"), &RemoteControl::searchFind},
        {QStringLiteral("search.files"), &RemoteControl::searchFind},
        {QStringLiteral("search.replace"), &RemoteControl::searchReplace},
        {QStringLiteral("compare.open"), &RemoteControl::compareOpen},
        {QStringLiteral("compare.diff"), &RemoteControl::compareDiff},
        {QStringLiteral("compare.next"), &RemoteControl::compareGo},
        {QStringLiteral("compare.prev"), &RemoteControl::compareGo},
        {QStringLiteral("compare.copy"), &RemoteControl::compareCopy},
        {QStringLiteral("bytes.read"), &RemoteControl::bytesRead},
        {QStringLiteral("bytes.write"), &RemoteControl::bytesWrite},
        {QStringLiteral("re.map"), &RemoteControl::reMap},
        {QStringLiteral("re.strings"), &RemoteControl::reStrings},
        {QStringLiteral("re.entropy"), &RemoteControl::reEntropy},
        {QStringLiteral("re.disasm"), &RemoteControl::reDisasm},
        {QStringLiteral("re.yara"), &RemoteControl::reYara},
        {QStringLiteral("re.patches"), &RemoteControl::rePatches},
        {QStringLiteral("re.structure"), &RemoteControl::reStructure},
        {QStringLiteral("re.template"), &RemoteControl::reTemplate},
        {QStringLiteral("plugin.list"), &RemoteControl::pluginList},
        {QStringLiteral("plugin.run"), &RemoteControl::pluginRun},
        {QStringLiteral("doc.outline"), &RemoteControl::docStructure},
        {QStringLiteral("doc.query"), &RemoteControl::docStructure},
        {QStringLiteral("propose"), &RemoteControl::propose},
        {QStringLiteral("point"), &RemoteControl::point},
        {QStringLiteral("screenshot"), &RemoteControl::screenshot},
        {QStringLiteral("wait"), &RemoteControl::wait},
        {QStringLiteral("watch"), &RemoteControl::watch},
        {QStringLiteral("quit"), &RemoteControl::quit},
    };
    return list;
}

QStringList RemoteControl::commandIds()
{
    QStringList ids;
    for (const auto &[id, handler] : handlers())
        ids << id;
    return ids;
}

void RemoteControl::handle(const QJsonObject &request, const Reply &reply, std::function<bool()> alive)
{
    const QString id = request.value(QStringLiteral("command")).toString();
    if (!m_settings->values().remoteControl) {
        // The command line speaks English (scripts compare its messages); the window the user's language.
        reply(failure(QStringLiteral("Remote control is switched off in w+ (Preferences > General > Command line)."), true));
        return;
    }
    const cli::Command *command = cli::find(id);
    Handler handler = nullptr;
    for (const auto &[name, function] : handlers())
        if (name == id)
            handler = function;
    if (!command || !handler) {
        reply(failure(QStringLiteral("Unknown command \"%1\"; this w+ may be older than the command line.").arg(id)));
        return;
    }
    // A screenshot shows the window as the user left it, without the note about itself.
    if (id != QLatin1String("screenshot"))
        m_window->statusBar()->showMessage(tr("Command line: %1").arg(command->words()), 3000);
    Call call{id, request.value(QStringLiteral("args")).toObject(), request.value(QStringLiteral("cwd")).toString(), {}, false};
    call.reply = reply;
    call.alive = alive ? std::move(alive) : std::function<bool()>([] { return true; });
    const QJsonObject result = (this->*handler)(call);
    if (call.deferred && call.error.isEmpty())
        return; // answered by the handler's finish
    if (!call.error.isEmpty())
        reply(failure(call.error, call.refused));
    else
        reply({{QStringLiteral("ok"), true}, {QStringLiteral("result"), result}});
}

QJsonObject RemoteControl::call(const QString &command, const QJsonObject &args, const QString &cwd)
{
    return call(command, args, cwd, {});
}

QJsonObject RemoteControl::call(const QString &command, const QJsonObject &args, const QString &cwd,
                                const std::function<void(const QJsonObject &event)> &events)
{
    QJsonObject answer;
    bool done = false;
    QEventLoop loop;
    handle({{QStringLiteral("command"), command}, {QStringLiteral("args"), args}, {QStringLiteral("cwd"), cwd}},
           [&](const QJsonObject &result) {
               if (result.contains(QStringLiteral("event"))) {
                   if (events)
                       events(result);
                   return;
               }
               answer = result;
               done = true;
               loop.quit();
           });
    if (!done)
        loop.exec();
    return answer;
}

QString RemoteControl::maskText(const QString &text)
{
    if (!m_settings->values().remoteMask)
        return text;
    QString masked = text;
    if (const DisplayFilterSet *filters = m_window->displayFilters(); filters && !filters->isEmpty()) {
        QStringList lines = masked.split(QLatin1Char('\n'));
        for (QString &line : lines)
            line = filters->mask(line);
        masked = lines.join(QLatin1Char('\n'));
    }
    // Placeholders of its own ("«WPLUS_SECRET_1»"): the assistant's «SECRET_n» (another
    // table) may reach the same model; those stay as they are and are never resolved here.
    masked.replace(QStringLiteral("\u00abSECRET_"), QStringLiteral("\u00abSECRET_\ue000"));
    masked = m_secrets.mask(masked);
    static const QRegularExpression own(QStringLiteral("\u00abSECRET_(\\d+)\u00bb"));
    masked.replace(own, QStringLiteral("\u00abWPLUS_SECRET_\\1\u00bb"));
    return masked.replace(QStringLiteral("\u00abSECRET_\ue000"), QStringLiteral("\u00abSECRET_"));
}

void RemoteControl::maskPieces(const Document &document, QStringList &pieces)
{
    if (!m_settings->values().remoteMask)
        return;
    maskText(decoded(document, 0, std::min<qint64>(document.size(), 16 * 1024 * 1024))); // learns the values
    std::vector<std::pair<QString, int>> known; // value, number; longest first
    for (int number = 1; number <= m_secrets.count(); ++number) {
        const QString value = m_secrets.unmask(SecretMask::placeholder(number));
        if (value.size() >= 3)
            known.emplace_back(value, number);
    }
    std::sort(known.begin(), known.end(), [](const auto &a, const auto &b) { return a.first.size() > b.first.size(); });
    for (QString &piece : pieces) {
        piece = maskText(piece);
        for (const auto &[value, number] : known)
            if (piece.contains(value))
                piece.replace(value, QStringLiteral("\u00abWPLUS_SECRET_%1\u00bb").arg(number));
    }
}

QString RemoteControl::unmaskText(const QString &text) const
{
    if (!text.contains(QStringLiteral("\u00abWPLUS_SECRET_")))
        return text;
    QString unmasked = text;
    unmasked.replace(QStringLiteral("\u00abSECRET_"), QStringLiteral("\u00abSECRET_\ue000"));
    unmasked.replace(QStringLiteral("\u00abWPLUS_SECRET_"), QStringLiteral("\u00abSECRET_"));
    unmasked = m_secrets.unmask(unmasked);
    return unmasked.replace(QStringLiteral("\u00abSECRET_\ue000"), QStringLiteral("\u00abSECRET_"));
}

bool RemoteControl::confirm(const QString &question)
{
    if (m_confirm)
        return m_confirm(question);
    if (m_window->isHeadless())
        return false; // nobody could answer
    m_window->raise();
    m_window->activateWindow();
    return QMessageBox::question(m_window, tr("Command Line"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
           == QMessageBox::Yes;
}

// ---------------------------------------------------------------- helpers

EditorView *RemoteControl::target(Call &call, int *tabIndex)
{
    int index = -1;
    if (call.has("doc")) {
        const QString wanted = call.string("doc");
        bool isNumber = false;
        const int number = wanted.toInt(&isNumber);
        if (isNumber && number >= 0 && number < m_window->m_tabs->count()) {
            index = number;
        } else {
            index = m_window->documentTab(wanted);
            if (index < 0 && QFileInfo(wanted).isRelative())
                index = m_window->documentTab(call.path("doc"));
        }
        if (index < 0) {
            call.error = QStringLiteral("No open document \"%1\" (see \"wplus doc list\").").arg(wanted);
            return nullptr;
        }
    } else {
        index = m_window->m_tabs->currentIndex();
    }
    EditorView *view = index >= 0 ? m_window->tabEditor(index) : nullptr;
    if (!view) {
        call.error = index < 0 ? QStringLiteral("No document is open.") : QStringLiteral("Tab %1 is not a document (a comparison?).").arg(index);
        return nullptr;
    }
    if (tabIndex)
        *tabIndex = index;
    return view;
}

EditorView *RemoteControl::editableTarget(Call &call)
{
    EditorView *view = target(call);
    if (view && view->document()->isReadOnly()) {
        call.error = view->document()->isIndexing() ? QStringLiteral("The document is still being indexed; try again shortly.")
                                                    : QStringLiteral("The document is read-only.");
        return nullptr;
    }
    return view;
}

std::optional<std::pair<qint64, qint64>> RemoteControl::range(Call &call, const Document &document)
{
    const qint64 size = document.size();
    if (call.flag("all"))
        return std::pair<qint64, qint64>{0, size};
    if (call.has("lines")) {
        const QStringList parts = call.string("lines").split(QLatin1Char('-'));
        bool okFrom = false, okTo = true;
        const qint64 from = parts.value(0).toLongLong(&okFrom);
        const qint64 to = parts.size() > 1 ? parts[1].toLongLong(&okTo) : from;
        if (!okFrom || !okTo || parts.size() > 2 || from < 1 || to < from) {
            call.error = QStringLiteral("--lines needs \"from-to\" or one line, counted from 1.");
            return std::nullopt;
        }
        if (document.isIndexing() && to > document.lineCount()) {
            call.error = QStringLiteral("The document is still being indexed; those lines are not known yet.");
            return std::nullopt;
        }
        if (from > document.lineCount()) {
            call.error = QStringLiteral("The document has %1 lines.").arg(document.lineCount());
            return std::nullopt;
        }
        // Whole lines with their line breaks (the last line to the end).
        const qint64 end = to >= document.lineCount() ? size : document.lineStart(to);
        return std::pair<qint64, qint64>{document.lineStart(from - 1), end};
    }
    if (call.has("from") || call.has("to")) {
        const auto from = lineColumn(call.string("from"));
        const auto to = lineColumn(call.string("to"));
        if (!from || !to) {
            call.error = QStringLiteral("--from and --to need \"line:column\" (from 1).");
            return std::nullopt;
        }
        const qint64 start = offsetOfLineColumn(document, from->first, from->second);
        const qint64 end = offsetOfLineColumn(document, to->first, to->second);
        if (start < 0 || end < 0) {
            call.error = QStringLiteral("The document is still being indexed; that position is not known yet.");
            return std::nullopt;
        }
        return std::pair<qint64, qint64>{std::min(start, end), std::max(start, end)};
    }
    if (call.has("offset") || call.has("length")) {
        const qint64 offset = call.integer("offset");
        const qint64 length = call.has("length") ? call.integer("length") : size - offset;
        if (offset < 0 || length < 0 || offset > size) {
            call.error = QStringLiteral("--offset/--length lie outside the document (%1 bytes).").arg(size);
            return std::nullopt;
        }
        return std::pair<qint64, qint64>{offset, std::min(size, offset + length)};
    }
    return std::nullopt;
}

QJsonObject RemoteControl::position(const Document &document, qint64 offset) const
{
    const auto [line, column] = lineColumnOf(document, offset);
    QJsonObject at{{QStringLiteral("offset"), offset}};
    if (line > 0) {
        at.insert(QStringLiteral("line"), line);
        at.insert(QStringLiteral("column"), column);
    }
    return at;
}

QString RemoteControl::decoded(const Document &document, qint64 start, qint64 end) const
{
    return decodeToString(document.read(start, end - start), document.textEncoding());
}

QJsonObject RemoteControl::documentSummary(EditorView *view) const
{
    const Document &document = *view->document();
    QJsonObject summary{{QStringLiteral("name"), document.displayName()},
                        {QStringLiteral("path"), QDir::toNativeSeparators(document.filePath())},
                        {QStringLiteral("language"), view->format() ? view->format()->formatId() : QStringLiteral("text")},
                        {QStringLiteral("size"), document.size()},
                        {QStringLiteral("modified"), document.isModified()},
                        {QStringLiteral("readOnly"), document.isReadOnly()}};
    summary.insert(QStringLiteral("lines"), document.isIndexing() ? QJsonValue() : QJsonValue(document.lineCount()));
    return summary;
}

// ---------------------------------------------------------------- context and documents

QJsonObject RemoteControl::context(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    QJsonObject result = documentSummary(view);
    result.insert(QStringLiteral("caret"), position(document, view->caretPosition()));
    if (view->hasSelection()) {
        const qint64 start = view->selectionStart(), end = view->selectionEnd();
        QJsonObject selection{{QStringLiteral("from"), position(document, start)},
                              {QStringLiteral("to"), position(document, end)},
                              {QStringLiteral("length"), end - start}};
        if (end - start <= kSelectionTextLimit)
            selection.insert(QStringLiteral("text"), maskText(decoded(document, start, end)));
        result.insert(QStringLiteral("selection"), selection);
    }
    const qint64 first = view->firstVisibleLine();
    if (first >= 0) {
        // The view counts its lines when it paints; before that, from its height.
        const qint64 shown = std::max<qint64>(view->visibleLineCount(), view->viewport()->height() / std::max(1, view->lineHeight()));
        const qint64 last = std::min<qint64>(document.lineCount(), first + std::max<qint64>(1, shown));
        const qint64 start = document.lineStart(first);
        const qint64 end = lineEndOffset(document, last);
        result.insert(QStringLiteral("visible"), QJsonObject{{QStringLiteral("firstLine"), first + 1},
                                                             {QStringLiteral("lastLine"), last},
                                                             {QStringLiteral("lines"), maskText(decoded(document, start, end))}});
    }
    return result;
}

QJsonObject RemoteControl::docList(Call &)
{
    QJsonArray tabs;
    const int current = m_window->m_tabs->currentIndex();
    for (int i = 0; i < m_window->m_tabs->count(); ++i) {
        QJsonObject tab{{QStringLiteral("index"), i}, {QStringLiteral("active"), i == current}};
        if (qobject_cast<ComparePage *>(m_window->m_tabs->widget(i))) {
            tab.insert(QStringLiteral("kind"), QStringLiteral("comparison"));
            tab.insert(QStringLiteral("name"), m_window->m_tabs->tabText(i));
        } else if (EditorView *view = m_window->viewAt(i)) {
            tab.insert(QStringLiteral("kind"), QStringLiteral("document"));
            const QJsonObject summary = documentSummary(view);
            for (auto it = summary.begin(); it != summary.end(); ++it)
                tab.insert(it.key(), it.value());
        } else {
            // A restored tab that loads when it is selected (or used through --doc).
            const QString path = m_window->tabFilePath(i);
            tab.insert(QStringLiteral("kind"), QStringLiteral("document"));
            tab.insert(QStringLiteral("name"), path.isEmpty() ? m_window->m_tabs->tabText(i) : QFileInfo(path).fileName());
            tab.insert(QStringLiteral("path"), QDir::toNativeSeparators(path));
            tab.insert(QStringLiteral("loaded"), false);
        }
        tabs.append(tab);
    }
    return {{QStringLiteral("tabs"), tabs}};
}

QJsonObject RemoteControl::docInfo(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    QJsonObject result = documentSummary(view);
    result.insert(QStringLiteral("encoding"), encodingName(document.encoding()));
    result.insert(QStringLiteral("lineEnding"), lineEndingName(document.lineEnding()));
    result.insert(QStringLiteral("mixedLineEndings"), document.hasMixedLineEndings());
    result.insert(QStringLiteral("indexing"), document.isIndexing());
    return result;
}

QJsonObject RemoteControl::docRead(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    auto span = range(call, document);
    if (!call.error.isEmpty())
        return {};
    if (!span) {
        if (document.size() > kWholeDocumentLimit)
            return call.fail(QStringLiteral("The document has %1 bytes; read it in parts (--lines, --offset/--length).").arg(document.size()));
        span = std::pair<qint64, qint64>{0, document.size()};
    }
    if (span->second - span->first > kRangeLimit)
        return call.fail(QStringLiteral("At most %1 bytes at once.").arg(kRangeLimit));
    return {{QStringLiteral("text"), maskText(decoded(document, span->first, span->second))},
            {QStringLiteral("from"), position(document, span->first)},
            {QStringLiteral("to"), position(document, span->second)}};
}

QJsonObject RemoteControl::docOpen(Call &call)
{
    const QString path = call.path("path");
    if (!QFileInfo(path).isFile())
        return call.fail(QStringLiteral("No such file: %1").arg(QDir::toNativeSeparators(path)));
    m_window->openFiles({path});
    const int index = m_window->documentTab(path);
    EditorView *view = index >= 0 ? m_window->tabEditor(index) : nullptr;
    if (!view)
        return call.fail(QStringLiteral("%1 could not be opened.").arg(QDir::toNativeSeparators(path)));
    m_window->m_tabs->setCurrentIndex(index);
    if (call.flag("readonly"))
        view->document()->setWriteProtected(true);
    if (call.has("language"))
        m_window->setDocumentFormat(view, call.string("language"));
    if (call.has("line")) {
        const qint64 offset = offsetOfLineColumn(*view->document(), call.integer("line"), call.has("column") ? call.integer("column") : 1);
        if (offset >= 0)
            view->setSelection(offset, offset);
    }
    QJsonObject result = documentSummary(view);
    result.insert(QStringLiteral("index"), index);
    return result;
}

QJsonObject RemoteControl::docNew(Call &call)
{
    m_window->newDocument();
    EditorView *view = m_window->currentEditor();
    if (!view)
        return call.fail(QStringLiteral("No new document could be made."));
    if (call.has("language"))
        m_window->setDocumentFormat(view, call.string("language"));
    if (call.has("text"))
        view->pasteText(unmaskText(call.string("text")));
    QJsonObject result = documentSummary(view);
    result.insert(QStringLiteral("index"), m_window->m_tabs->currentIndex());
    return result;
}

QJsonObject RemoteControl::docActivate(Call &call)
{
    int index = -1;
    EditorView *view = target(call, &index);
    if (!view)
        return {};
    m_window->m_tabs->setCurrentIndex(index);
    return documentSummary(view);
}

QJsonObject RemoteControl::docSave(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    Document *document = view->document();
    QString path = call.has("as") ? call.path("as") : document->filePath();
    if (path.isEmpty())
        return call.fail(QStringLiteral("The document has no file yet; give one with --as."));
    if (call.has("as") && QFileInfo::exists(path) && QFileInfo(path) != QFileInfo(document->filePath())
        && !confirm(tr("A program wants to save \"%1\" over the existing file\n%2.\n\nReplace that file?")
                        .arg(document->displayName(), QDir::toNativeSeparators(path)))) {
        call.refused = true;
        return call.fail(QStringLiteral("The user did not allow replacing %1.").arg(QDir::toNativeSeparators(path)));
    }
    QString error;
    if (!m_window->saveTo(view, path, &error))
        return call.fail(QStringLiteral("Cannot save %1: %2").arg(QDir::toNativeSeparators(path), error));
    return documentSummary(view);
}

QJsonObject RemoteControl::docClose(Call &call)
{
    int index = -1;
    if (!target(call, &index))
        return {};
    // Unsaved changes: the usual question (Save / Discard / Cancel) decides.
    if (!m_window->closeTab(index)) {
        call.refused = true;
        return call.fail(QStringLiteral("The tab stayed open (the user cancelled)."));
    }
    return {{QStringLiteral("closed"), true}};
}

// ---------------------------------------------------------------- editing

QJsonObject RemoteControl::editCaret(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    if (call.has("offset") || call.has("line")) {
        const qint64 offset = call.has("offset") ? std::clamp<qint64>(call.integer("offset"), 0, document.size())
                                                 : offsetOfLineColumn(document, call.integer("line"),
                                                                      call.has("column") ? call.integer("column") : 1);
        if (offset < 0)
            return call.fail(QStringLiteral("The document is still being indexed; that line is not known yet."));
        view->setSelection(offset, offset);
    }
    return position(document, view->caretPosition());
}

QJsonObject RemoteControl::editSelect(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const auto span = range(call, *view->document());
    if (!call.error.isEmpty())
        return {};
    if (!span)
        return call.fail(QStringLiteral("Say what to select: --lines, --from/--to, --offset/--length or --all."));
    view->setSelection(span->first, span->second);
    return editSelection(call);
}

QJsonObject RemoteControl::editSelection(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const Document &document = *view->document();
    const qint64 start = view->selectionStart(), end = view->selectionEnd();
    QJsonObject result{{QStringLiteral("from"), position(document, start)},
                       {QStringLiteral("to"), position(document, end)},
                       {QStringLiteral("length"), end - start}};
    if (end - start > kRangeLimit)
        return call.fail(QStringLiteral("The selection has more than %1 bytes.").arg(kRangeLimit));
    result.insert(QStringLiteral("text"), maskText(decoded(document, start, end)));
    return result;
}

QJsonObject RemoteControl::editInsert(Call &call)
{
    EditorView *view = editableTarget(call);
    if (!view)
        return {};
    view->pasteText(unmaskText(call.string("text")));
    return position(*view->document(), view->caretPosition());
}

QJsonObject RemoteControl::editReplace(Call &call)
{
    EditorView *view = editableTarget(call);
    if (!view)
        return {};
    Document &document = *view->document();
    const auto span = range(call, document);
    if (!call.error.isEmpty())
        return {};
    if (span)
        view->setSelection(span->first, span->second);
    const QString text = unmaskText(call.string("text"));
    const qint64 start = view->selectionStart();
    if (text.isEmpty())
        view->replaceSelectionAndSelect({});
    else
        view->pasteText(text);
    return {{QStringLiteral("from"), position(document, start)}, {QStringLiteral("to"), position(document, view->caretPosition())}};
}

QJsonObject RemoteControl::editClipboard(Call &call)
{
    const bool changes = call.command != QLatin1String("edit.copy");
    EditorView *view = changes ? editableTarget(call) : target(call);
    if (!view)
        return {};
    if (call.command == QLatin1String("edit.copy"))
        view->copy();
    else if (call.command == QLatin1String("edit.cut"))
        view->cut();
    else if (call.command == QLatin1String("edit.paste"))
        view->paste();
    else if (call.command == QLatin1String("edit.undo"))
        view->undo();
    else
        view->redo();
    return {{QStringLiteral("caret"), position(*view->document(), view->caretPosition())},
            {QStringLiteral("modified"), view->document()->isModified()}};
}

QJsonObject RemoteControl::editScroll(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    if (call.flag("caret"))
        view->setSelection(view->anchorPosition(), view->caretPosition()); // scrolls the caret into view
    else if (call.has("line"))
        view->scrollToLine(std::max<qint64>(0, call.integer("line") - 1));
    else if (call.has("by"))
        view->scrollToLine(std::max<qint64>(0, std::max<qint64>(0, view->firstVisibleLine()) + call.integer("by")));
    else
        return call.fail(QStringLiteral("Say where to: --line, --by or --caret."));
    return {{QStringLiteral("firstLine"), view->firstVisibleLine() + 1}, {QStringLiteral("visibleLines"), view->visibleLineCount()}};
}

// ---------------------------------------------------------------- views

QJsonObject RemoteControl::viewMode(Call &call)
{
    int index = -1;
    if (!target(call, &index))
        return {};
    DocumentPage *page = m_window->pageAt(index);
    if (!page)
        return call.fail(QStringLiteral("Tab %1 has no views to switch.").arg(index));
    const QString mode = call.string("mode");
    // One view mode of six, as in the View menu: a text, reading or hex mode switches the graphic off.
    if (mode == QLatin1String("text") || mode == QLatin1String("hex") || mode == QLatin1String("split")
        || mode == QLatin1String("reading"))
        page->setGraphicMode(DocumentPage::Graphic::Off);
    if (mode == QLatin1String("text"))
        page->setMode(DocumentPage::Mode::Text);
    else if (mode == QLatin1String("reading"))
        page->setMode(DocumentPage::Mode::Reading);
    else if (mode == QLatin1String("hex"))
        page->setMode(DocumentPage::Mode::Hex);
    else if (mode == QLatin1String("split"))
        page->setMode(DocumentPage::Mode::Split);
    else if (mode == QLatin1String("graphic") || mode == QLatin1String("beside")) {
        if (!m_window->graphicActions()->ensureView(page))
            return call.fail(QStringLiteral("The graphic view is not available: %1").arg(GraphicActions::loadError()));
        page->setGraphicMode(mode == QLatin1String("graphic") ? DocumentPage::Graphic::Only : DocumentPage::Graphic::Beside);
    } else if (mode == QLatin1String("nographic"))
        page->setGraphicMode(DocumentPage::Graphic::Off);
    else
        return call.fail(QStringLiteral("Unknown view \"%1\": text, reading, hex, split, graphic, beside or nographic.").arg(mode));
    m_window->updateViewMode();
    return {{QStringLiteral("mode"), DocumentPage::modeKey(page->mode())},
            {QStringLiteral("graphic"), page->graphicShown() ? DocumentPage::graphicKey(page->graphicMode()) : QStringLiteral("off")}};
}

QJsonObject RemoteControl::viewLanguage(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    if (call.has("language")) {
        const QString wanted = call.string("language");
        if (wanted == QLatin1String("auto")) {
            m_window->setDocumentFormat(view, {});
        } else if (wanted == QLatin1String(MainWindow::kPlainTextFormat)) {
            m_window->setDocumentFormat(view, wanted);
        } else {
            const FormatPlugin *found = nullptr;
            for (const FormatPlugin *format : m_window->formats()->formats())
                if (format->formatId().compare(wanted, Qt::CaseInsensitive) == 0 || format->formatName().compare(wanted, Qt::CaseInsensitive) == 0)
                    found = format;
            if (!found)
                return call.fail(QStringLiteral("Unknown language \"%1\" (see \"wplus view languages\").").arg(wanted));
            m_window->setDocumentFormat(view, found->formatId());
        }
    }
    return {{QStringLiteral("language"), view->format() ? view->format()->formatId() : QStringLiteral("text")},
            {QStringLiteral("name"), view->format() ? view->format()->formatName() : QStringLiteral("Normal Text")}};
}

QJsonObject RemoteControl::viewLanguages(Call &)
{
    QJsonArray list;
    list.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("text")}, {QStringLiteral("name"), QStringLiteral("Normal Text")}});
    for (const FormatPlugin *format : m_window->formats()->formats())
        list.append(QJsonObject{{QStringLiteral("id"), format->formatId()}, {QStringLiteral("name"), format->formatName()}});
    return {{QStringLiteral("languages"), list}};
}

QJsonObject RemoteControl::viewZoom(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    if (call.has("percent"))
        view->setZoomPercent(int(call.integer("percent")));
    return {{QStringLiteral("percent"), view->zoomPercent()}};
}

QJsonObject RemoteControl::run(Call &call)
{
    if (call.flag("list") || !call.has("command")) {
        QJsonArray list;
        for (const HostCommand &command : m_window->hostCommands()) {
            QJsonObject entry{{QStringLiteral("id"), command.id}, {QStringLiteral("menu"), command.path}};
            if (!command.shortcut.isEmpty())
                entry.insert(QStringLiteral("shortcut"), command.shortcut);
            if (!command.enabled)
                entry.insert(QStringLiteral("enabled"), false);
            if (command.checkable)
                entry.insert(QStringLiteral("checked"), command.checked);
            list.append(entry);
        }
        return {{QStringLiteral("commands"), list}};
    }
    const QString id = call.string("command");
    if (!m_window->runCommand(id))
        return call.fail(QStringLiteral("No menu command \"%1\", or it is disabled now (see \"wplus run --list\").").arg(id));
    return {{QStringLiteral("ran"), id}};
}

// ---------------------------------------------------------------- settings

namespace {

QJsonValue settingJson(const QVariant &value)
{
    if (value.typeId() == QMetaType::QStringList)
        return QJsonArray::fromStringList(value.toStringList());
    return QJsonValue::fromVariant(value);
}

QString settingText(const QVariant &value)
{
    const QJsonValue json = settingJson(value);
    if (json.isArray())
        return QString::fromUtf8(QJsonDocument(json.toArray()).toJson(QJsonDocument::Compact));
    if (json.isBool())
        return json.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    return value.toString();
}

// {"settings": [{key, value}], "text": "key = value" lines} for a map of settings.
QJsonObject settingsList(const QVariantMap &values, const QVariantMap *defaults = nullptr)
{
    QJsonArray list;
    QString text;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        QJsonObject entry{{QStringLiteral("key"), it.key()}, {QStringLiteral("value"), settingJson(it.value())}};
        text += it.key() + QStringLiteral(" = ") + settingText(it.value());
        if (defaults) {
            const QString access = SettingsProfiles::accessName(SettingsProfiles::access(it.key()));
            entry.insert(QStringLiteral("default"), settingJson(defaults->value(it.key())));
            entry.insert(QStringLiteral("access"), access);
            text += QStringLiteral("   (default %1%2)")
                        .arg(settingText(defaults->value(it.key())),
                             access == QLatin1String("full") ? QString() : QStringLiteral(", ") + access);
        }
        text += QLatin1Char('\n');
        list.append(entry);
    }
    return {{QStringLiteral("settings"), list}, {QStringLiteral("text"), text}};
}

// The keys `key` means: itself, or (ending in '/' or naming a group) every key below it.
QStringList keysUnder(const QVariantMap &values, const QString &key)
{
    QStringList keys;
    const QString prefix = key.endsWith(QLatin1Char('/')) ? key : key + QLatin1Char('/');
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (it.key() == key || it.key().startsWith(prefix))
            keys << it.key();
    return keys;
}

} // namespace

QJsonObject RemoteControl::settingsGet(Call &call)
{
    SettingsProfiles profiles(m_settings);
    const QVariantMap current = profiles.current();
    const QVariantMap defaults = profiles.defaults();
    const QString key = call.string("key");
    QVariantMap shown;
    for (const QString &name : key.isEmpty() ? current.keys() : keysUnder(current, key))
        shown.insert(name, current.value(name));
    if (shown.isEmpty()) {
        if (!key.isEmpty() && profiles.isKey(key)) // a document type's override that is not set
            return {{QStringLiteral("key"), key}, {QStringLiteral("value"), QJsonValue()}, {QStringLiteral("text"), key + QStringLiteral(" is not set\n")}};
        return call.fail(QStringLiteral("There is no setting \"%1\".").arg(key));
    }
    QJsonObject result = settingsList(shown, call.flag("defaults") ? &defaults : nullptr);
    if (profiles.hasTemporaryChanges())
        result.insert(QStringLiteral("temporary"), true);
    return result;
}

QJsonObject RemoteControl::settingsSet(Call &call)
{
    SettingsProfiles profiles(m_settings);
    const QString key = call.string("key");
    QVariantMap changes;
    QStringList resets;
    if (call.command == QLatin1String("settings.reset")) {
        if (key.endsWith(QLatin1Char('/'))) {
            for (const QString &name : keysUnder(profiles.current(), key))
                if (SettingsProfiles::access(name) == SettingAccess::Full)
                    resets << name;
            if (resets.isEmpty())
                return call.fail(QStringLiteral("No changeable setting starts with \"%1\".").arg(key));
        } else {
            resets << key;
        }
    } else {
        const QVariantMap current = profiles.current();
        const QVariant now = current.contains(key) ? current.value(key) : profiles.defaults().value(key);
        const QVariant value = SettingsProfiles::parseValue(now, call.string("value"));
        if (!value.isValid())
            return call.fail(QStringLiteral("\"%1\" is no value for %2 (now: %3).").arg(call.string("value"), key, settingText(now)));
        changes.insert(key, value);
    }
    // Protected keys: refused, not failed (exit code 4).
    for (const QString &name : changes.keys() + resets) {
        if (SettingsProfiles::access(name) == SettingAccess::ReadOnly) {
            call.refused = true;
            return call.fail(QStringLiteral("\"%1\" can only be changed in w+ (Preferences), not from outside.").arg(name));
        }
    }
    QString error;
    QVariantMap applied;
    if (!profiles.change(changes, resets, call.flag("temporary"), &error, &applied))
        return call.fail(error);
    QJsonObject result = settingsList(applied);
    if (profiles.hasTemporaryChanges())
        result.insert(QStringLiteral("temporary"), true);
    return result;
}

QJsonObject RemoteControl::settingsTemporary(Call &call)
{
    SettingsProfiles profiles(m_settings);
    if (!profiles.hasTemporaryChanges())
        return {{QStringLiteral("text"), QStringLiteral("There are no temporary changes.\n")}};
    const bool revert = call.command == QLatin1String("settings.revert");
    QString error;
    if (!profiles.endTemporary(revert, &error))
        return call.fail(error);
    return {{QStringLiteral("text"), revert ? QStringLiteral("The temporary changes are undone.\n")
                                            : QStringLiteral("The temporary changes stay.\n")}};
}

QJsonObject RemoteControl::profileList(Call &)
{
    SettingsProfiles profiles(m_settings);
    return {{QStringLiteral("profiles"), QJsonArray::fromStringList(profiles.profiles())}};
}

QJsonObject RemoteControl::profileShow(Call &call)
{
    QString error;
    const auto values = SettingsProfiles(m_settings).profile(call.string("name"), &error);
    if (!values)
        return call.fail(error);
    return settingsList(*values);
}

QJsonObject RemoteControl::profileSave(Call &call)
{
    SettingsProfiles profiles(m_settings);
    QStringList prefixes;
    for (const QString &prefix : call.string("only").split(QLatin1Char(','), Qt::SkipEmptyParts))
        prefixes << prefix.trimmed();
    QString error;
    if (!profiles.saveProfile(call.string("name"), prefixes, call.flag("overwrite"), &error))
        return call.fail(error);
    const auto saved = profiles.profile(call.string("name"), nullptr);
    return {{QStringLiteral("saved"), call.string("name")}, {QStringLiteral("settings"), saved ? int(saved->size()) : 0}};
}

QJsonObject RemoteControl::profileLoad(Call &call)
{
    SettingsProfiles profiles(m_settings);
    QString error;
    QVariantMap applied;
    if (!profiles.loadProfile(call.string("name"), call.flag("temporary"), &error, &applied))
        return call.fail(error);
    return {{QStringLiteral("loaded"), call.string("name")}, {QStringLiteral("settings"), int(applied.size())},
            {QStringLiteral("temporary"), profiles.hasTemporaryChanges()}};
}

QJsonObject RemoteControl::profileDelete(Call &call)
{
    const QString name = call.string("name");
    SettingsProfiles profiles(m_settings);
    if (!profiles.profiles().contains(name))
        return call.fail(QStringLiteral("There is no profile \"%1\".").arg(name));
    if (!confirm(tr("A program wants to delete the settings profile \"%1\".\n\nDelete it?").arg(name))) {
        call.refused = true;
        return call.fail(QStringLiteral("The user did not allow it."));
    }
    QString error;
    if (!profiles.deleteProfile(name, &error))
        return call.fail(error);
    return {{QStringLiteral("deleted"), name}};
}

QJsonObject RemoteControl::restoreList(Call &)
{
    QJsonArray list;
    for (const SettingsProfiles::Point &point : SettingsProfiles(m_settings).points())
        list.append(QJsonObject{{QStringLiteral("name"), point.name},
                                {QStringLiteral("created"), point.created.toString(Qt::ISODate)},
                                {QStringLiteral("settings"), point.count}});
    return {{QStringLiteral("points"), list}};
}

QJsonObject RemoteControl::restoreCreate(Call &call)
{
    const QString name = call.has("name") ? call.string("name")
                                          : QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH.mm.ss"));
    if (name == SettingsProfiles::temporaryPoint())
        return call.fail(QStringLiteral("\"temporary\" is made by --temporary; choose another name."));
    QString error;
    if (!SettingsProfiles(m_settings).createPoint(name, call.flag("overwrite"), &error))
        return call.fail(error);
    return {{QStringLiteral("created"), name}};
}

QJsonObject RemoteControl::restoreApply(Call &call)
{
    QString error;
    if (!SettingsProfiles(m_settings).applyPoint(call.string("name"), &error))
        return call.fail(error);
    return {{QStringLiteral("applied"), call.string("name")}};
}

QJsonObject RemoteControl::restoreDelete(Call &call)
{
    const QString name = call.string("name");
    SettingsProfiles profiles(m_settings);
    const QList<SettingsProfiles::Point> points = profiles.points();
    if (std::none_of(points.begin(), points.end(), [&name](const SettingsProfiles::Point &point) { return point.name == name; }))
        return call.fail(QStringLiteral("There is no restore point \"%1\".").arg(name));
    if (!confirm(tr("A program wants to delete the settings restore point \"%1\".\n\nDelete it?").arg(name))) {
        call.refused = true;
        return call.fail(QStringLiteral("The user did not allow it."));
    }
    QString error;
    if (!profiles.deletePoint(name, &error))
        return call.fail(error);
    return {{QStringLiteral("deleted"), name}};
}

} // namespace wplus
