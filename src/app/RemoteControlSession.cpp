// The command line's phase 4: working with the user and with scripts that wait.
// propose (a change as a comparison), point (a place with a note), screenshot, wait (idle),
// watch (events) and quit.
#include "RemoteControl.h"
#include "RemoteControlCall.h"

#include "AppSettings.h"
#include "ComparePage.h"
#include "DocumentPage.h"
#include "DocumentTabs.h"
#include "MainWindow.h"
#include "PluginStructure.h"
#include "ProgressCenter.h"

#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "editor/SpellService.h"
#include "core/Document.h"

#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <memory>

namespace wplus {

namespace {

QString timeNow()
{
    return QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz"));
}

} // namespace

// ---------------------------------------------------------------- outline and query

QJsonObject RemoteControl::docStructure(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    const bool query = call.command == QLatin1String("doc.query");
    const QString path = query ? call.string("path").trimmed() : QString();
    if (query && path.isEmpty())
        return call.fail(QStringLiteral("doc query needs a JSONPath or XPath."));
    const int max = int(std::clamp<qint64>(call.has("max") ? call.integer("max") : (query ? 1000 : 2000), 1, 100000));
    Call::Finish finish = call.defer();
    QPointer<EditorView> guard(view);
    answerStructure(this, view, path, max, [this, guard, query, finish](const StructureAnswer &answer) {
        if (!answer.ok)
            return finish({}, answer.error);
        if (!guard)
            return finish({}, QStringLiteral("The document was closed."));
        QJsonArray entries;
        QString text;
        QStringList pieces;
        for (const StructureEntry &entry : answer.entries)
            pieces << entry.label << entry.detail;
        maskPieces(*guard->document(), pieces);
        for (size_t i = 0; i < answer.entries.size(); ++i) {
            const StructureEntry &entry = answer.entries[i];
            const QString &label = pieces[qsizetype(2 * i)];
            const QString &detail = pieces[qsizetype(2 * i + 1)];
            QJsonObject object{{QStringLiteral("label"), label}, {QStringLiteral("detail"), detail}};
            if (!query)
                object.insert(QStringLiteral("depth"), entry.depth);
            if (entry.start >= 0) {
                object.insert(QStringLiteral("from"), position(*guard->document(), entry.start));
                object.insert(QStringLiteral("to"), position(*guard->document(), entry.end));
            }
            entries.append(object);
            const QString line = entry.line >= 0 ? QString::number(entry.line + 1) : QStringLiteral("?");
            text += query ? QStringLiteral("%1: %2 = %3\n").arg(line, label, detail)
                          : QStringLiteral("%1: %2%3%4\n").arg(line, QString(entry.depth * 2, QLatin1Char(' ')), label,
                                                               detail.isEmpty() ? QString() : QLatin1Char(' ') + detail);
        }
        finish({{QStringLiteral("format"), answer.formatId},
                {query ? QStringLiteral("matches") : QStringLiteral("entries"), entries},
                {QStringLiteral("count"), int(answer.entries.size())},
                {QStringLiteral("truncated"), answer.truncated},
                {QStringLiteral("text"), text}},
               {});
    });
    return {};
}

// ---------------------------------------------------------------- propose and point

QJsonObject RemoteControl::propose(Call &call)
{
    EditorView *view = editableTarget(call);
    if (!view)
        return {};
    Document &document = *view->document();
    const auto span = range(call, document);
    if (!call.error.isEmpty())
        return {};
    qint64 start = -1;
    qint64 end = -1;
    if (span) {
        start = span->first;
        end = span->second;
    } else if (view->hasSelection()) {
        start = view->selectionStart();
        end = view->selectionEnd();
    }
    const QString title = call.has("title") ? call.string("title") : tr("Proposal");
    ComparePage *page = m_window->proposeFor(view, title, unmaskText(call.string("text")), start, end);
    if (!page)
        return call.fail(QStringLiteral("The document is too large for a proposal (64 MiB at most)."));
    QJsonObject result{{QStringLiteral("from"), position(document, std::max<qint64>(0, start))},
                       {QStringLiteral("to"), position(document, end < 0 ? document.size() : end)}};
    if (!call.flag("wait"))
        return result;
    // The answer when the user decided (or closed the comparison).
    Call::Finish finish = call.defer();
    auto answered = std::make_shared<bool>(false);
    connect(page, &ComparePage::proposalDecided, this, [finish, result, answered](bool taken) mutable {
        *answered = true;
        result.insert(QStringLiteral("decision"), taken ? QStringLiteral("taken") : QStringLiteral("discarded"));
        finish(result, {});
    });
    connect(page, &QObject::destroyed, this, [finish, result, answered]() mutable {
        if (*answered)
            return;
        result.insert(QStringLiteral("decision"), QStringLiteral("closed"));
        finish(result, {});
    });
    return {};
}

QJsonObject RemoteControl::point(Call &call)
{
    EditorView *view = target(call);
    if (!view)
        return {};
    if (call.flag("clear")) {
        view->setPointer(std::nullopt);
        return {{QStringLiteral("cleared"), true}};
    }
    const Document &document = *view->document();
    const auto span = range(call, document);
    if (!call.error.isEmpty())
        return {};
    const qint64 start = span ? span->first : view->caretPosition();
    const qint64 end = span ? span->second : view->caretPosition();
    // Only one pointer at a time, in any document.
    for (int i = 0; i < m_window->m_tabs->count(); ++i)
        if (EditorView *other = m_window->viewAt(i); other && other != view)
            other->setPointer(std::nullopt);
    int tab = -1;
    target(call, &tab);
    if (tab >= 0)
        m_window->m_tabs->setCurrentIndex(tab);
    view->setPointer(EditorView::Pointer{start, end, unmaskText(call.string("note"))});
    if (!m_window->isHeadless()) {
        m_window->raise();
        m_window->activateWindow();
    }
    return {{QStringLiteral("from"), position(document, start)}, {QStringLiteral("to"), position(document, end)}};
}

// ---------------------------------------------------------------- screenshot

QJsonObject RemoteControl::screenshot(Call &call)
{
    // Without --doc the tab on screen, whatever it is (also a comparison); the secret check
    // below covers every editor that is visible.
    if (call.has("doc")) {
        int tab = -1;
        if (!target(call, &tab))
            return {};
        if (tab >= 0)
            m_window->m_tabs->setCurrentIndex(tab);
    }
    QWidget *widget = call.flag("view") ? m_window->m_tabs->currentWidget() : static_cast<QWidget *>(m_window);
    if (!widget)
        return call.fail(QStringLiteral("There is nothing to take a picture of."));
    // As for text: no picture while a password or secret is on screen (when masking is on).
    if (m_settings->values().remoteMask) {
        for (EditorView *shown : widget->findChildren<EditorView *>()) {
            if (!shown->isVisible())
                continue;
            const Document &document = *shown->document();
            const qint64 top = shown->topOffset();
            const qint64 end = std::min(document.size(), top + std::max<qint64>(16 * 1024, (shown->visibleLineCount() + 2) * 1024));
            if (!m_secrets.find(decoded(document, top, end)).empty()) {
                call.refused = true;
                return call.fail(QStringLiteral("A password or secret is on screen; no picture is taken (the command line masks them)."));
            }
        }
    }
    const QPixmap picture = widget->grab();
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    picture.save(&buffer, "PNG");
    QJsonObject result{{QStringLiteral("width"), picture.width()}, {QStringLiteral("height"), picture.height()}};
    if (call.has("file")) {
        const QString path = call.path("file");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size())
            return call.fail(QStringLiteral("Cannot write %1.").arg(QDir::toNativeSeparators(path)));
        result.insert(QStringLiteral("file"), QDir::toNativeSeparators(path));
    } else {
        result.insert(QStringLiteral("png"), QString::fromLatin1(png.toBase64()));
    }
    return result;
}

// ---------------------------------------------------------------- wait

QStringList RemoteControl::busyWith() const
{
    QStringList busy;
    for (int i = 0; i < m_window->m_tabs->count(); ++i) {
        const DocumentPage *page = m_window->pageAt(i);
        if (!page)
            continue;
        for (EditorView *view : {page->editor(), page->secondEditor()}) {
            if (!view)
                continue;
            const QString name = view->document()->displayName();
            if (view->document()->isIndexing())
                busy << QStringLiteral("indexing %1").arg(name);
            else if (view->structure()->isPending())
                busy << QStringLiteral("analysing %1").arg(name);
        }
    }
    if (const int tasks = m_window->progress()->running(); tasks > 0)
        busy << QStringLiteral("%1 task(s) in the status bar").arg(tasks);
    if (const SpellService *spell = m_window->spellChecker(); spell && spell->isEnabled() && !spell->isIdle())
        busy << QStringLiteral("spell checking");
    busy.removeDuplicates();
    return busy;
}

QJsonObject RemoteControl::wait(Call &call)
{
    const qint64 limitMs = (call.has("seconds") ? std::max<qint64>(1, call.integer("seconds")) : 60) * 1000;
    Call::Finish finish = call.defer();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    auto quiet = std::make_shared<int>(0);
    auto *timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, [this, timer, clock, quiet, limitMs, finish, alive = call.alive] {
        const QStringList busy = busyWith();
        // Idle twice in a row: work that starts with a short delay (typing pauses) is seen.
        *quiet = busy.isEmpty() ? *quiet + 1 : 0;
        if (*quiet >= 2) {
            timer->deleteLater();
            return finish({{QStringLiteral("idle"), true}, {QStringLiteral("waitedMs"), clock->elapsed()}}, {});
        }
        if (clock->elapsed() >= limitMs || !alive()) {
            timer->deleteLater();
            return finish({}, QStringLiteral("Still busy after %1 s: %2.").arg(limitMs / 1000).arg(busy.join(QStringLiteral(", "))));
        }
    });
    timer->start();
    return {};
}

// ---------------------------------------------------------------- watch

namespace {

// What watch compares between two looks (every 150 ms).
struct WatchState
{
    struct Tab
    {
        QPointer<Document> document;
        QString name;
        QString path;
        bool modified = false;
        QDateTime written; // the file's time on disk
    };
    QHash<const Document *, Tab> tabs;
    const Document *active = nullptr;
    qint64 caret = -1;
    std::pair<qint64, qint64> selection{-1, -1};
    QHash<const Document *, int> edits; // since the last look
    QSet<const Document *> connected;
    int sent = 0;
};

} // namespace

QJsonObject RemoteControl::watch(Call &call)
{
    static const QStringList all{QStringLiteral("opened"),   QStringLiteral("closed"), QStringLiteral("activated"),
                                 QStringLiteral("edited"),   QStringLiteral("saved"),  QStringLiteral("modified"),
                                 QStringLiteral("caret"),    QStringLiteral("selection"), QStringLiteral("settings")};
    QSet<QString> wanted;
    if (call.has("events")) {
        for (const QString &name : call.string("events").split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            if (!all.contains(name.trimmed()))
                return call.fail(QStringLiteral("Unknown event \"%1\"; known: %2.").arg(name.trimmed(), all.join(QStringLiteral(", "))));
            wanted.insert(name.trimmed());
        }
    } else {
        wanted = QSet<QString>(all.begin(), all.end());
        wanted.remove(QStringLiteral("caret"));
        wanted.remove(QStringLiteral("selection"));
    }
    const int count = call.has("count") ? int(std::max<qint64>(1, call.integer("count"))) : 0;
    const qint64 limitMs = call.has("seconds") ? std::max<qint64>(1, call.integer("seconds")) * 1000 : 0;

    Call::Finish finish = call.defer();
    auto state = std::make_shared<WatchState>();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    auto *timer = new QTimer(this);
    timer->setInterval(150);
    auto finished = std::make_shared<bool>(false);
    const std::function<void(const QJsonObject &)> reply = call.reply;
    const std::function<bool()> alive = call.alive;

    const auto stop = [timer, finished, finish, state] {
        if (*finished)
            return;
        *finished = true;
        timer->deleteLater();
        finish({{QStringLiteral("events"), state->sent}}, {});
    };
    const auto send = [=](const QString &name, QJsonObject data) {
        if (*finished || !wanted.contains(name))
            return;
        data.insert(QStringLiteral("event"), name);
        data.insert(QStringLiteral("time"), timeNow());
        // Paths and names are no secrets; text never goes out here.
        reply(data);
        ++state->sent;
        if (count > 0 && state->sent >= count)
            stop();
    };
    const auto describe = [](const WatchState::Tab &tab) {
        return QJsonObject{{QStringLiteral("doc"), tab.name}, {QStringLiteral("path"), QDir::toNativeSeparators(tab.path)}};
    };
    const auto fileTime = [](const QString &path) { return path.isEmpty() ? QDateTime() : QFileInfo(path).lastModified(); };

    // The tabs as they are now, without events.
    const auto look = [this, state, fileTime, timer](bool first, const std::function<void(const QString &, QJsonObject)> &event,
                                             const std::function<QJsonObject(const WatchState::Tab &)> &describeTab) {
        QHash<const Document *, WatchState::Tab> now;
        for (int i = 0; i < m_window->m_tabs->count(); ++i) {
            EditorView *view = m_window->viewAt(i);
            if (!view)
                continue;
            Document *document = view->document();
            WatchState::Tab tab{document, document->displayName(), document->filePath(), document->isModified(), {}};
            tab.written = fileTime(tab.path);
            now.insert(document, tab);
            if (!state->connected.contains(document)) {
                state->connected.insert(document);
                connect(document, &Document::textEdited, timer, [state, document] { ++state->edits[document]; });
            }
        }
        if (!first) {
            for (auto it = now.cbegin(); it != now.cend(); ++it) {
                const auto before = state->tabs.constFind(it.key());
                if (before == state->tabs.cend()) {
                    event(QStringLiteral("opened"), describeTab(it.value()));
                    continue;
                }
                if (const int edits = state->edits.value(it.key()); edits > 0) {
                    QJsonObject data = describeTab(it.value());
                    data.insert(QStringLiteral("edits"), edits);
                    event(QStringLiteral("edited"), data);
                }
                if (before->modified != it->modified) {
                    QJsonObject data = describeTab(it.value());
                    data.insert(QStringLiteral("modified"), it->modified);
                    event(QStringLiteral("modified"), data);
                }
                if (!it->modified && it->written.isValid() && before->written != it->written)
                    event(QStringLiteral("saved"), describeTab(it.value()));
            }
            for (auto it = state->tabs.cbegin(); it != state->tabs.cend(); ++it)
                if (!now.contains(it.key()))
                    event(QStringLiteral("closed"), describeTab(it.value()));
        }
        state->edits.clear();
        state->tabs = now;
        EditorView *current = m_window->currentEditor();
        const Document *active = current ? current->document() : nullptr;
        const bool sameDocument = active == state->active;
        if (!first && !sameDocument && active)
            event(QStringLiteral("activated"), describeTab(now.value(active)));
        state->active = active;
        if (current) {
            const qint64 caret = current->caretPosition();
            const std::pair<qint64, qint64> selection{current->selectionStart(), current->selectionEnd()};
            if (!first && caret != state->caret && sameDocument) {
                QJsonObject data = describeTab(now.value(active));
                data.insert(QStringLiteral("at"), position(*current->document(), caret));
                event(QStringLiteral("caret"), data);
            }
            if (!first && selection != state->selection && selection.first != selection.second) {
                QJsonObject data = describeTab(now.value(active));
                data.insert(QStringLiteral("from"), position(*current->document(), selection.first));
                data.insert(QStringLiteral("to"), position(*current->document(), selection.second));
                event(QStringLiteral("selection"), data);
            }
            state->caret = caret;
            state->selection = selection;
        }
    };
    look(true, send, describe);
    connect(m_settings, &AppSettings::changed, timer, [send] { send(QStringLiteral("settings"), {}); });
    connect(timer, &QTimer::timeout, this, [=] {
        if (*finished)
            return;
        if (!alive() || (limitMs > 0 && clock->elapsed() >= limitMs))
            return stop();
        look(false, send, describe);
    });
    timer->start();
    return {};
}

// ---------------------------------------------------------------- quit

QJsonObject RemoteControl::quit(Call &call)
{
    if (!m_window->isHeadless()) {
        if (!confirm(tr("A program on the command line wants to end w+. Allow it?"))) {
            call.refused = true;
            return call.fail(QStringLiteral("The user did not allow it."));
        }
        // After the answer went out; the window asks about unsaved changes as usual.
        QTimer::singleShot(200, m_window, [window = QPointer<MainWindow>(m_window)] {
            if (window)
                window->close();
        });
        return {{QStringLiteral("ending"), true}};
    }
    QTimer::singleShot(200, qApp, &QCoreApplication::quit); // headless: unsaved changes are dropped
    return {{QStringLiteral("ending"), true}};
}

} // namespace wplus
