#include "MacroController.h"

#include "SearchController.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kMaxRounds = 1000000;
constexpr qint64 kMaxSelectionVariable = 64 * 1024;

// Commands that only open the find dialog or are the macro commands themselves: searches
// are recorded as Search steps with their settings.
bool skippedCommand(const QString &id)
{
    static const QStringList skipped{QStringLiteral("find"), QStringLiteral("replace"), QStringLiteral("findInFiles"),
                                     QStringLiteral("findNext"), QStringLiteral("findPrevious"),
                                     QStringLiteral("commandPalette"), QStringLiteral("preferences")};
    return id.isEmpty() || id.startsWith(QLatin1String("macro")) || skipped.contains(id);
}

bool isModifierKey(int key)
{
    return key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta
        || key == Qt::Key_AltGr || key == Qt::Key_CapsLock || key == Qt::Key_NumLock || key == Qt::Key_unknown;
}

} // namespace

// ---------------------------------------------------------------------------------------

OutputPanel::OutputPanel(QWidget *parent)
    : QWidget(parent)
    , m_text(new QPlainTextEdit(this))
    , m_stop(new QToolButton(this))
    , m_clear(new QToolButton(this))
{
    m_text->setObjectName(QStringLiteral("macroOutput"));
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_text->setMaximumBlockCount(20000);
    m_text->viewport()->installEventFilter(this);
    m_text->setToolTip(tr("Double-click a line with a file and line number to open it there"));
    m_stop->setObjectName(QStringLiteral("macroOutputStop"));
    m_stop->setText(tr("Stop"));
    m_stop->setToolTip(tr("Ends the running program and the macro"));
    m_stop->setEnabled(false);
    m_clear->setText(tr("Clear"));
    connect(m_stop, &QToolButton::clicked, this, &OutputPanel::stopRequested);
    connect(m_clear, &QToolButton::clicked, m_text, &QPlainTextEdit::clear);
    auto *bar = new QHBoxLayout;
    bar->addStretch();
    bar->addWidget(m_stop);
    bar->addWidget(m_clear);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(bar);
    layout->addWidget(m_text, 1);
}

void OutputPanel::begin(const QString &commandLine, const QString &folder)
{
    m_folder = folder;
    if (!m_text->document()->isEmpty())
        m_text->appendPlainText(QString());
    m_text->appendPlainText(QStringLiteral("> ") + commandLine);
    m_text->appendPlainText(tr("  in %1").arg(QDir::toNativeSeparators(folder)));
}

void OutputPanel::append(const QString &text)
{
    if (text.isEmpty())
        return;
    const bool atEnd = m_text->verticalScrollBar()->value() == m_text->verticalScrollBar()->maximum();
    QTextCursor cursor(m_text->document());
    cursor.movePosition(QTextCursor::End);
    QString clean = text;
    clean.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    cursor.insertText(clean);
    if (atEnd)
        m_text->verticalScrollBar()->setValue(m_text->verticalScrollBar()->maximum());
}

void OutputPanel::finish(const QString &summary, bool failed)
{
    Q_UNUSED(failed)
    QTextCursor cursor(m_text->document());
    cursor.movePosition(QTextCursor::End);
    if (!cursor.block().text().isEmpty())
        cursor.insertText(QStringLiteral("\n"));
    cursor.insertText(summary);
    m_text->verticalScrollBar()->setValue(m_text->verticalScrollBar()->maximum());
}

void OutputPanel::setRunning(bool running)
{
    m_stop->setEnabled(running);
}

std::optional<OutputPanel::Location> OutputPanel::locationIn(const QString &line, const QString &folder)
{
    static const QRegularExpression patterns[] = {
        // Python: File "a.py", line 3
        QRegularExpression(QStringLiteral("File \"([^\"]+)\", line (\\d+)")),
        // MSVC, C#: a.cpp(12): error / a.cs(12,5): error
        QRegularExpression(QStringLiteral("^\\s*(?:\\d+>)?(.+?)\\((\\d+)(?:,(\\d+))?\\)\\s*:")),
        // GCC, Clang, many tools: a.cpp:12:5: error / a.cpp:12: warning
        QRegularExpression(QStringLiteral("^\\s*((?:[A-Za-z]:)?[^:]+):(\\d+)(?::(\\d+))?")),
    };
    for (const QRegularExpression &re : patterns) {
        const QRegularExpressionMatch match = re.match(line);
        if (!match.hasMatch())
            continue;
        QString file = match.captured(1).trimmed();
        if (file.isEmpty())
            continue;
        if (QFileInfo(file).isRelative() && !folder.isEmpty())
            file = QDir(folder).filePath(file);
        const QFileInfo info(file);
        if (!info.isFile())
            continue;
        Location location;
        location.file = QDir::cleanPath(info.absoluteFilePath());
        location.line = match.captured(2).toInt();
        location.column = re.captureCount() >= 3 ? match.captured(3).toInt() : 0;
        if (location.line > 0)
            return location;
    }
    return std::nullopt;
}

bool OutputPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_text->viewport() && event->type() == QEvent::MouseButtonDblClick) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const QString line = m_text->cursorForPosition(mouse->position().toPoint()).block().text();
        if (const auto location = locationIn(line, m_folder)) {
            emit openRequested(location->file, location->line, location->column);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------------------------------

MacroController::MacroController(Host host, QObject *parent)
    : QObject(parent)
    , m_host(std::move(host))
{
}

MacroController::~MacroController()
{
    if (m_recording)
        qApp->removeEventFilter(this);
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
}

void MacroController::startRecording()
{
    if (m_recording || m_playing)
        return;
    m_recording = true;
    m_steps.clear();
    qApp->installEventFilter(this);
    if (m_host.commands) {
        for (QAction *action : m_host.commands()) {
            const QString id = action->objectName();
            if (skippedCommand(id))
                continue;
            m_recordConnections.push_back(connect(action, &QAction::triggered, this, [this, id] {
                MacroStep step;
                step.kind = MacroStep::Kind::Command;
                step.name = id;
                record(std::move(step));
            }));
        }
    }
    if (m_host.search)
        m_recordConnections.push_back(connect(m_host.search, &SearchController::searchPerformed, this,
                                              [this](const MacroStep &step) { record(step); }));
    emit recordingChanged(true);
}

void MacroController::stopRecording()
{
    if (!m_recording)
        return;
    m_recording = false;
    qApp->removeEventFilter(this);
    for (const QMetaObject::Connection &c : m_recordConnections)
        disconnect(c);
    m_recordConnections.clear();
    if (!m_steps.empty())
        m_recorded = std::move(m_steps);
    m_steps.clear();
    emit recordingChanged(false);
}

void MacroController::record(MacroStep step)
{
    if (step.kind == MacroStep::Kind::Text && !m_steps.empty() && m_steps.back().kind == MacroStep::Kind::Text) {
        m_steps.back().text += step.text;
        return;
    }
    m_steps.push_back(std::move(step));
}

bool MacroController::eventFilter(QObject *watched, QEvent *event)
{
    if (m_recording && (event->type() == QEvent::KeyPress || event->type() == QEvent::InputMethod)) {
        EditorView *view = m_host.currentView ? m_host.currentView() : nullptr;
        if (view && watched == view) {
            if (event->type() == QEvent::InputMethod) {
                const QString text = static_cast<QInputMethodEvent *>(event)->commitString();
                if (!text.isEmpty()) {
                    MacroStep step;
                    step.kind = MacroStep::Kind::Text;
                    step.text = text;
                    record(std::move(step));
                }
            } else {
                const auto *key = static_cast<QKeyEvent *>(event);
                const Qt::KeyboardModifiers mods = key->modifiers() & ~Qt::KeypadModifier;
                const bool control = mods & Qt::ControlModifier;
                const bool altGr = control && (mods & Qt::AltModifier);
                const QString text = key->text();
                MacroStep step;
                if (!text.isEmpty() && text.at(0).isPrint() && (!control || altGr) && !(mods & Qt::MetaModifier)) {
                    step.kind = MacroStep::Kind::Text;
                    step.text = text;
                    record(std::move(step));
                } else if (!isModifierKey(key->key())) {
                    step.kind = MacroStep::Kind::Key;
                    step.name = QKeySequence(QKeyCombination(mods, Qt::Key(key->key()))).toString(QKeySequence::PortableText);
                    record(std::move(step));
                }
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

QHash<QString, QString> MacroController::variables() const
{
    QHash<QString, QString> vars;
    const QString file = m_host.currentFile ? m_host.currentFile() : QString();
    const QFileInfo info(file);
    const QString fileDir = file.isEmpty() ? QString() : QDir::toNativeSeparators(info.absolutePath());
    vars.insert(QStringLiteral("FILE"), file.isEmpty() ? QString() : QDir::toNativeSeparators(info.absoluteFilePath()));
    vars.insert(QStringLiteral("FILE_DIR"), fileDir);
    vars.insert(QStringLiteral("FILE_NAME"), file.isEmpty() ? QString() : info.fileName());
    vars.insert(QStringLiteral("FILE_BASE"), file.isEmpty() ? QString() : info.completeBaseName());
    const QString project = !file.isEmpty() && m_host.projectFolder ? m_host.projectFolder(file) : QString();
    vars.insert(QStringLiteral("PROJECT_DIR"), project.isEmpty() ? fileDir : QDir::toNativeSeparators(project));
    QString selection;
    QString line;
    if (EditorView *view = m_host.currentView ? m_host.currentView() : nullptr) {
        const qint64 start = view->selectionStart();
        const qint64 length = std::min(view->selectionEnd() - start, kMaxSelectionVariable);
        if (length > 0)
            selection = decodeToString(view->document()->read(start, length), view->document()->textEncoding());
        const qint64 number = view->document()->lineOfOffset(view->caretPosition());
        if (number >= 0)
            line = QString::number(number + 1);
    }
    vars.insert(QStringLiteral("SELECTION"), selection);
    vars.insert(QStringLiteral("LINE"), line);
    return vars;
}

// No line break after the caret (looked for in the next megabyte at most).
bool MacroController::onLastLine(const EditorView *view)
{
    constexpr qint64 kLook = 1024 * 1024;
    const qint64 caret = view->caretPosition();
    const qint64 rest = view->document()->size() - caret;
    if (rest <= 0)
        return true;
    return rest <= kLook && !view->document()->read(caret, rest).contains('\n');
}

bool MacroController::play(const Macro &macro, int times, bool untilEnd)
{
    if (m_playing || m_recording || macro.steps.empty())
        return false;
    m_macro = macro;
    m_index = 0;
    m_round = 0;
    m_rounds = std::clamp(times, 1, kMaxRounds);
    m_untilEnd = untilEnd;
    m_playing = true;
    EditorView *view = m_host.currentView ? m_host.currentView() : nullptr;
    m_roundStart = view ? view->caretPosition() : -1;
    m_roundSize = view ? view->document()->size() : 0;
    m_lastRound = view && onLastLine(view);
    // One undo step, unless programs run in between (the user may edit meanwhile).
    if (view && !macro.hasRun()) {
        m_compound = view->document();
        m_compound->beginCompoundEdit();
    }
    emit playingChanged(true);
    runSteps();
    return true;
}

void MacroController::stop()
{
    if (!m_playing)
        return;
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
        m_process->deleteLater();
        if (OutputPanel *panel = m_host.showOutput ? m_host.showOutput() : nullptr) {
            panel->finish(tr("Stopped."), true);
            panel->setRunning(false);
        }
    }
    finish(tr("The macro was stopped."));
}

void MacroController::finish(const QString &error)
{
    if (!m_playing)
        return;
    m_playing = false;
    if (m_compound)
        m_compound->endCompoundEdit();
    m_compound.clear();
    if (!error.isEmpty())
        emit message(error, true);
    emit playingChanged(false);
}

void MacroController::runSteps()
{
    while (m_playing) {
        if (m_index >= m_macro.steps.size()) {
            // The end of a round.
            ++m_round;
            EditorView *view = m_host.currentView ? m_host.currentView() : nullptr;
            if (m_untilEnd) {
                // Like Notepad++: the round that started on the last line is the last one; a
                // round that moved nothing ends it too.
                const qint64 caret = view ? view->caretPosition() : -1;
                const qint64 size = view ? view->document()->size() : 0;
                if (!view || m_lastRound || (caret == m_roundStart && size == m_roundSize)) {
                    finish();
                    return;
                }
                m_roundStart = caret;
                m_roundSize = size;
                m_lastRound = onLastLine(view);
            }
            if (m_round >= m_rounds) {
                finish();
                return;
            }
            m_index = 0;
            if (m_round % 200 == 0) { // let the window breathe in long runs
                QTimer::singleShot(0, this, &MacroController::runSteps);
                return;
            }
            continue;
        }
        const MacroStep &step = m_macro.steps[m_index];
        if (!runStep(step))
            return;
        ++m_index;
    }
}

bool MacroController::runStep(const MacroStep &step)
{
    EditorView *view = m_host.currentView ? m_host.currentView() : nullptr;
    switch (step.kind) {
    case MacroStep::Kind::Command: {
        QAction *action = m_host.action ? m_host.action(step.name) : nullptr;
        if (!action) {
            finish(tr("The macro stopped: the command \"%1\" does not exist.").arg(step.name));
            return false;
        }
        if (!action->isEnabled()) {
            finish(tr("The macro stopped: \"%1\" is not available here.").arg(action->text().remove(QLatin1Char('&'))));
            return false;
        }
        action->trigger();
        return true;
    }
    case MacroStep::Kind::Key: {
        if (!view)
            return true;
        const QKeySequence sequence = QKeySequence::fromString(step.name, QKeySequence::PortableText);
        if (sequence.isEmpty())
            return true;
        const QKeyCombination combination = sequence[0];
        QKeyEvent press(QEvent::KeyPress, combination.key(), combination.keyboardModifiers());
        QKeyEvent release(QEvent::KeyRelease, combination.key(), combination.keyboardModifiers());
        QApplication::sendEvent(view, &press);
        QApplication::sendEvent(view, &release);
        return true;
    }
    case MacroStep::Kind::Text: {
        if (!view)
            return true;
        // Character by character, as typed: closing brackets, Auto-Sign and the like act alike.
        for (qsizetype i = 0; i < step.text.size(); ++i) {
            const QChar c = step.text.at(i);
            if (c == QLatin1Char('\n') || c == QLatin1Char('\t')) { // typed with their keys
                const int code = c == QLatin1Char('\n') ? Qt::Key_Return : Qt::Key_Tab;
                QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, QString(c));
                QApplication::sendEvent(view, &press);
                continue;
            }
            if (c == QLatin1Char('\r'))
                continue;
            qsizetype length = 1;
            if (c.isHighSurrogate() && i + 1 < step.text.size())
                length = 2;
            QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, step.text.mid(i, length));
            QApplication::sendEvent(view, &press);
            i += length - 1;
        }
        return true;
    }
    case MacroStep::Kind::Search:
        if (m_host.search)
            m_host.search->perform(step);
        return true;
    case MacroStep::Kind::Run:
        startProgram(step);
        return false;
    }
    return true;
}

void MacroController::startProgram(const MacroStep &step)
{
    if (step.saveAll && m_host.saveAll && !m_host.saveAll()) {
        finish(tr("The macro stopped: not all documents could be saved."));
        return;
    }
    const QHash<QString, QString> vars = variables();
    QString folder = expandMacroVariables(step.workingDirectory.isEmpty() ? QStringLiteral("$(PROJECT_DIR)")
                                                                          : step.workingDirectory,
                                          vars).trimmed();
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
        folder = vars.value(QStringLiteral("FILE_DIR"));
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
        folder = QDir::homePath();
#ifdef Q_OS_WIN
    const MacroQuoting shellQuoting = MacroQuoting::WindowsShell;
#else
    const MacroQuoting shellQuoting = MacroQuoting::PosixShell;
#endif
    const QString commandLine = expandMacroVariables(step.text, vars, step.shell ? shellQuoting : MacroQuoting::Arguments).trimmed();

    auto *process = new QProcess(this);
    process->setWorkingDirectory(folder);
    process->setProcessChannelMode(QProcess::MergedChannels);
    if (step.shell) {
#ifdef Q_OS_WIN
        process->setProgram(QStringLiteral("cmd.exe"));
        process->setNativeArguments(QStringLiteral("/d /s /c \"") + commandLine + QLatin1Char('"'));
#else
        process->setProgram(QStringLiteral("/bin/sh"));
        process->setArguments({QStringLiteral("-c"), commandLine});
#endif
    } else {
        QStringList parts = QProcess::splitCommand(commandLine);
        if (parts.isEmpty()) {
            delete process;
            finish(tr("The macro stopped: the program step has no command."));
            return;
        }
        process->setProgram(parts.takeFirst());
        process->setArguments(parts);
    }
    OutputPanel *panel = m_host.showOutput ? m_host.showOutput() : nullptr;
    if (panel) {
        panel->begin(commandLine, folder);
        panel->setRunning(true);
    }
    connect(process, &QProcess::readyRead, this, [process, panel] {
        if (panel)
            panel->append(QString::fromLocal8Bit(process->readAll()));
    });
    connect(process, &QProcess::finished, this, &MacroController::programFinished);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        if (OutputPanel *panel = m_host.showOutput ? m_host.showOutput() : nullptr) {
            panel->finish(tr("The program could not be started: %1").arg(process->errorString()), true);
            panel->setRunning(false);
        }
        process->deleteLater();
        finish(tr("The macro stopped: the program could not be started."));
    });
    m_process = process;
    m_clock.start();
    process->start();
}

void MacroController::programFinished(int exitCode, QProcess::ExitStatus status)
{
    QProcess *process = m_process;
    if (!process)
        return;
    OutputPanel *panel = m_host.showOutput ? m_host.showOutput() : nullptr;
    if (panel)
        panel->append(QString::fromLocal8Bit(process->readAll()));
    const bool failed = status != QProcess::NormalExit || exitCode != 0;
    const QString seconds = QString::number(m_clock.elapsed() / 1000.0, 'f', 1);
    if (panel) {
        panel->finish(status != QProcess::NormalExit ? tr("The program crashed (%1 s).").arg(seconds)
                                                     : tr("Exit code %1 (%2 s).").arg(exitCode).arg(seconds),
                      failed);
        panel->setRunning(false);
    }
    process->deleteLater();
    m_process.clear();
    if (!m_playing)
        return;
    const MacroStep &step = m_macro.steps[m_index];
    if (failed && step.stopOnError) {
        finish(tr("The macro stopped: the program ended with exit code %1.").arg(exitCode));
        return;
    }
    ++m_index;
    runSteps();
}

} // namespace wplus
