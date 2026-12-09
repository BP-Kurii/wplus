#include "SpeechPlugin.h"

#include "Dictation.h"
#include "Icons.h"
#include "LevelMeter.h"
#include "Models.h"
#include "SpeechSettingsPage.h"
#include "VoiceCommands.h"
#include "WhisperRecognizer.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextCursor>
#include <QTabBar>
#include <QTextEdit>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalBlocker>
#include <QTimer>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

namespace speech {

namespace {

void anchor() {}

} // namespace

QString SpeechPlugin::pluginFolder() const
{
    // The folder of this library: whisper's backends (ggml-*.dll/.so) are next to it.
#ifdef Q_OS_WIN
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&anchor), &module)) {
        wchar_t path[MAX_PATH * 4] = {};
        const DWORD length = GetModuleFileNameW(module, path, DWORD(std::size(path)));
        return QFileInfo(QString::fromWCharArray(path, int(length))).absolutePath();
    }
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&anchor), &info) && info.dli_fname)
        return QFileInfo(QString::fromLocal8Bit(info.dli_fname)).absolutePath();
#endif
    return {};
}

void SpeechPlugin::initialize(wplus::PluginHost &host)
{
    m_host = &host;
    m_commandsAction = host.addToolBarAction(tr("Voice Commands"), microphoneIcon(), QStringLiteral("commands"));
    m_commandsAction->setCheckable(true);
    m_commandsAction->setToolTip(tr("Voice commands: say what w+ should do (\"Start dictation\" switches to dictation)"));
    m_dictationAction = host.addToolBarAction(tr("Dictation"), dictationIcon(), QStringLiteral("dictation"));
    m_dictationAction->setCheckable(true);
    m_dictationAction->setToolTip(tr("Dictation: writes what you say at the cursor until you say \"End transcript\""));
    connect(m_commandsAction, &QAction::triggered, this, [this](bool on) { setMode(on ? Mode::Commands : Mode::Off); });
    connect(m_dictationAction, &QAction::triggered, this, [this](bool on) { setMode(on ? Mode::Dictation : Mode::Off); });
    m_session = new SpeechSession(this);
    m_meter = new LevelMeter;
    m_meter->hide();
    host.addStatusBarWidget(m_meter);
    m_meterTimer = new QTimer(this);
    m_meterTimer->setInterval(50);
    connect(m_meterTimer, &QTimer::timeout, this, [this] {
        if (!m_meter)
            return;
        m_meter->setLevel(m_session->takeLevel(), m_session->isHearingSpeech());
        const bool recognizing = m_session->state() == SpeechSession::State::Recognizing;
        m_meter->setText(recognizing ? tr("Recognizing...") : m_mode == Mode::Dictation ? tr("Dictation") : tr("Commands"));
    });
    // The model stays loaded between uses (loading a large one takes long), not for ever.
    m_releaseTimer = new QTimer(this);
    m_releaseTimer->setSingleShot(true);
    m_releaseTimer->setInterval(10 * 60 * 1000);
    connect(m_releaseTimer, &QTimer::timeout, this, [this] {
        if (m_session && !m_session->isRunning() && m_session->hasRecognizer()) {
            m_session->releaseRecognizer();
            log(QStringLiteral("model released after 10 minutes unused"));
        }
    });
    connect(m_session, &SpeechSession::note, this, &SpeechPlugin::log);
    connect(m_session, &SpeechSession::ready, this, [this](const QString &device, const QString &microphone) {
        log(QStringLiteral("listening: microphone \"%1\", %2").arg(microphone, device));
        m_host->showStatusMessage(tr("Listening: %1, %2").arg(microphone, device), 4000);
        if (m_meter) {
            m_meter->reset();
            m_meter->show();
        }
        m_meterTimer->start();
    });
    connect(m_session, &SpeechSession::recognized, this, &SpeechPlugin::onRecognized);
    connect(m_session, &SpeechSession::failed, this, [this](const QString &error) {
        log(QStringLiteral("failed: ") + error);
        m_host->showStatusMessage(tr("Speech: %1").arg(error), 10000);
        setMode(Mode::Off);
    });
    connect(m_session, &SpeechSession::finished, this, [this] {
        log(QStringLiteral("stopped"));
        m_meterTimer->stop();
        m_releaseTimer->start();
        if (m_meter)
            m_meter->hide();
        if (m_mode != Mode::Off) {
            m_mode = Mode::Off;
            updateButtons();
        }
    });
}

void SpeechPlugin::shutdown()
{
    setMode(Mode::Off);
    delete m_session; // waits for the worker
    m_session = nullptr;
    delete m_meterTimer;
    m_meterTimer = nullptr;
    delete m_releaseTimer;
    m_releaseTimer = nullptr;
    m_meter = nullptr; // the host deletes it
}

void SpeechPlugin::log(const QString &text)
{
    const QString folder = m_host->dataDirectory() + QStringLiteral("/speech");
    QDir().mkpath(folder);
    QFile file(folder + QStringLiteral("/speech.log"));
    if (!file.open(m_logStarted ? QIODevice::Append | QIODevice::Text : QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
        return;
    m_logStarted = true;
    file.write((QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")) + text + QLatin1Char('\n')).toUtf8());
}

wplus::PluginSettingsPage *SpeechPlugin::createSettingsPage(QWidget *parent)
{
    return new SpeechSettingsPage(*m_host, pluginFolder(),
                                  [this](const QString &id, std::function<void(bool)> done) { download(id, std::move(done)); },
                                  parent);
}

void SpeechPlugin::updateButtons()
{
    const QSignalBlocker a(m_commandsAction);
    const QSignalBlocker b(m_dictationAction);
    m_commandsAction->setChecked(m_mode == Mode::Commands);
    m_dictationAction->setChecked(m_mode == Mode::Dictation);
}

void SpeechPlugin::setMode(Mode mode)
{
    if (!m_session)
        return;
    const Mode before = m_mode;
    m_mode = mode;
    updateButtons();
    if (mode == before)
        return;
    if (mode == Mode::Off) {
        m_session->stop();
        m_host->showStatusMessage(before == Mode::Dictation ? tr("Dictation ended") : tr("Voice commands ended"), 3000);
        return;
    }
    if (mode == Mode::Commands)
        m_session->setPrompt(commandPrompt());
    if (mode == Mode::Dictation) {
        m_writer.reset();
        m_session->setPrompt(dictationPrompt());
        if (before == Mode::Commands)
            m_host->showStatusMessage(tr("Dictation: say \"End transcript\" to stop"), 4000);
    }
    if (before == Mode::Off)
        loadOwnCommands();
    if (!m_session->isRunning())
        startListening();
}

QStringList SpeechPlugin::loadOwnCommands()
{
    QStringList problems;
    m_ownCommands = CustomCommands::load(CustomCommands::folder(m_host->dataDirectory()), &problems);
    m_dictationCommands.clear();
    for (const CustomCommand &command : m_ownCommands)
        if (command.dictation)
            m_dictationCommands.push_back(command);
    log(QStringLiteral("own commands: %1, problems: %2").arg(m_ownCommands.size()).arg(problems.join(QStringLiteral("; "))));
    if (!problems.isEmpty())
        m_host->showStatusMessage(tr("Your voice commands have mistakes: %1").arg(problems.join(QStringLiteral("; "))), 10000);
    return problems;
}

QString SpeechPlugin::commandLanguage() const
{
    const QString language = SpeechSettings::load(*m_host).languageFor(m_host->uiLanguage());
    return language == QLatin1String("auto") ? m_host->uiLanguage() : language;
}

std::vector<CustomCommand> SpeechPlugin::customCommands()
{
    std::vector<CustomCommand> commands = m_ownCommands;
    m_providers.clear();
    const QString language = commandLanguage();
    for (void *extension : m_host->pluginExtensions(wplus::kVoiceCommandsExtension)) {
        auto *provider = static_cast<wplus::VoiceCommandProvider *>(extension);
        const int index = int(m_providers.size());
        m_providers.push_back(provider);
        for (const wplus::VoiceCommandInfo &info : provider->voiceCommands(language)) {
            CustomCommand command;
            command.action = CustomCommand::Action::Plugin;
            command.phrases = info.phrases;
            command.command = info.id;
            command.provider = index;
            commands.push_back(std::move(command));
        }
    }
    return commands;
}


void SpeechPlugin::startListening()
{
    const SpeechSettings settings = SpeechSettings::load(*m_host);
    const QString data = m_host->dataDirectory();
    const QString modelFile = settings.modelFile(data);
    if (modelFile.isEmpty()) {
        const ModelInfo *model = Models::find(settings.model == QLatin1String("custom") ? QStringLiteral("whisper-small") : settings.model);
        if (!model)
            model = Models::find(QStringLiteral("whisper-small"));
        const Mode wanted = m_mode;
        m_mode = Mode::Off; // nothing was started
        updateButtons();
        QString question = tr("No speech model is installed yet. Download \"%1\" (%2) now?\n\nIt is stored in %3.")
                               .arg(model->name, QLocale().formattedDataSize(model->size, 0), QDir::toNativeSeparators(Models::folder(data)));
        if (m_host->isOffline())
            question += QStringLiteral("\n\n") + tr("w+ is in offline mode; this download happens only because you ask for it.");
        log(QStringLiteral("no model installed; asking to download ") + model->id);
        if (QMessageBox::question(m_host->window(), tr("Speech"), question) != QMessageBox::Yes)
            return;
        SpeechSettings chosen = settings;
        chosen.model = model->id;
        chosen.save(*m_host);
        download(model->id, [this, wanted](bool ok) {
            if (ok)
                setMode(wanted);
        });
        return;
    }
    WhisperRecognizer::Options options;
    options.modelFile = modelFile;
    options.language = settings.languageFor(m_host->uiLanguage());
    options.useGpu = settings.useGpu;
    options.flashAttention = 1; // faster on the CPU too (measured 2026-11-27)
    options.shortContext = settings.shortContext;
    log(QStringLiteral("start %1: model %2, language %3, gpu %4, microphone \"%5\"")
            .arg(m_mode == Mode::Dictation ? QStringLiteral("dictation") : QStringLiteral("commands"),
                 QDir::toNativeSeparators(modelFile), options.language, options.useGpu ? QStringLiteral("on") : QStringLiteral("off"),
                 settings.microphone.isEmpty() ? QStringLiteral("default") : settings.microphone));
    m_releaseTimer->stop();
    m_session->setRecordingsFolder(settings.keepRecordings ? data + QStringLiteral("/speech/recordings") : QString());
    const QString key = QStringLiteral("%1|%2|%3|%4").arg(modelFile, options.language).arg(options.useGpu).arg(options.shortContext);
    if (!m_session->hasRecognizer())
        m_host->showStatusMessage(tr("Loading the speech model (%1)...").arg(QFileInfo(modelFile).fileName()), 0);
    m_session->start([options, folder = pluginFolder()](QString *error) -> std::unique_ptr<Recognizer> {
        return WhisperRecognizer::create(options, folder, error);
    }, key, settings.microphone);
}

void SpeechPlugin::onRecognized(const QString &text, int pauseBeforeMs)
{
    Q_UNUSED(pauseBeforeMs) // paragraphs and lists: step 4
    if (m_mode == Mode::Dictation)
        dictate(text);
    else if (m_mode == Mode::Commands)
        command(text);
}

namespace {

// The dialog in front of the window: a modal one, or the active window when it is a dialog.
QWidget *frontDialog()
{
    if (QWidget *modal = QApplication::activeModalWidget())
        return modal;
    QWidget *active = QApplication::activeWindow();
    return qobject_cast<QDialog *>(active) ? active : nullptr;
}

// A label as said: without "&", ":" and "...".
QString spokenLabel(QString text)
{
    text = text.section(QLatin1Char('\t'), 0, 0);
    text.replace(QStringLiteral("&&"), QStringLiteral("\x01"));
    text.remove(QLatin1Char('&'));
    text.replace(QLatin1Char('\x01'), QLatin1Char('&'));
    return text.trimmed();
}

// A text field with the focus (in a dialog, the find bar), for dictation; not the editor.
QWidget *focusedField()
{
    QWidget *focus = QApplication::focusWidget();
    if (auto *line = qobject_cast<QLineEdit *>(focus))
        return line->isReadOnly() ? nullptr : line;
    if (auto *combo = qobject_cast<QComboBox *>(focus))
        return combo->isEditable() && combo->lineEdit() ? combo->lineEdit() : nullptr;
    if (auto *plain = qobject_cast<QPlainTextEdit *>(focus))
        return plain->isReadOnly() ? nullptr : plain;
    if (auto *rich = qobject_cast<QTextEdit *>(focus))
        return rich->isReadOnly() ? nullptr : rich;
    return nullptr;
}

} // namespace

bool SpeechPlugin::dialogCommand(QWidget *dialog, const QString &text)
{
    std::vector<DialogControl> controls;
    std::vector<std::function<void(int)>> actions; // the state: -1 click/toggle/focus, 0/1 a switch
    for (QWidget *widget : dialog->findChildren<QWidget *>()) {
        if (!widget->isVisible() || widget->window() != dialog)
            continue;
        if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
            QString label = spokenLabel(button->text());
            if (label.isEmpty())
                label = spokenLabel(button->toolTip());
            if (label.isEmpty())
                continue;
            const bool box = button->isCheckable();
            controls.push_back({box ? DialogControl::Type::CheckBox : DialogControl::Type::Button, label, button->isEnabled(),
                                button->isChecked()});
            actions.push_back([b = QPointer<QAbstractButton>(button)](int state) {
                if (b && (state < 0 || b->isChecked() != bool(state)))
                    b->click();
            });
        } else if (auto *tabs = qobject_cast<QTabBar *>(widget)) {
            for (int i = 0; i < tabs->count(); ++i) {
                if (!tabs->isTabVisible(i))
                    continue;
                controls.push_back({DialogControl::Type::Tab, spokenLabel(tabs->tabText(i)), tabs->isTabEnabled(i), false});
                actions.push_back([t = QPointer<QTabBar>(tabs), i](int) {
                    if (t)
                        t->setCurrentIndex(i);
                });
            }
        } else if (auto *group = qobject_cast<QGroupBox *>(widget); group && group->isCheckable()) {
            controls.push_back({DialogControl::Type::CheckBox, spokenLabel(group->title()), group->isEnabled(), group->isChecked()});
            actions.push_back([g = QPointer<QGroupBox>(group)](int state) {
                if (g)
                    g->setChecked(state < 0 ? !g->isChecked() : bool(state));
            });
        } else if (auto *label = qobject_cast<QLabel *>(widget); label && label->buddy()) {
            QString name = spokenLabel(label->text());
            while (name.endsWith(QLatin1Char(':')))
                name.chop(1);
            controls.push_back({DialogControl::Type::Field, name, label->buddy()->isEnabled(), false});
            actions.push_back([f = QPointer<QWidget>(label->buddy())](int) {
                if (!f)
                    return;
                f->setFocus(Qt::OtherFocusReason);
                if (auto *line = qobject_cast<QLineEdit *>(f.data()))
                    line->selectAll();
            });
        } else if (auto *line = qobject_cast<QLineEdit *>(widget); line && !line->placeholderText().isEmpty()) {
            controls.push_back({DialogControl::Type::Field, line->placeholderText(), line->isEnabled(), false});
            actions.push_back([f = QPointer<QLineEdit>(line)](int) {
                if (f) {
                    f->setFocus(Qt::OtherFocusReason);
                    f->selectAll();
                }
            });
        }
    }
    const VoiceCommand command = VoiceCommands::findControl(text, controls);
    log(QStringLiteral("dialog \"%1\" (%2 controls) -> kind %3 %4")
            .arg(text).arg(controls.size()).arg(int(command.kind)).arg(command.commandPath));
    if (command.kind == VoiceCommand::Kind::AlreadyDone) {
        m_host->showStatusMessage(tr("\"%1\" is already set").arg(command.commandPath), 4000);
        return true;
    }
    if (command.kind != VoiceCommand::Kind::Control)
        return false;
    // Later: a button may open a dialog of its own, which waits in its own event loop.
    QTimer::singleShot(0, this, [action = actions[size_t(command.control)], state = command.state] { action(state); });
    return true;
}

void SpeechPlugin::command(const QString &text)
{
    if (Dictation::isHallucination(text))
        return;
    if (QWidget *dialog = frontDialog(); dialog && dialogCommand(dialog, text)) {
        m_session->setPrompt(commandPrompt());
        return;
    }
    std::vector<MenuCommand> menu;
    for (const wplus::HostCommand &command : m_host->commands()) {
        if (command.id.startsWith(QLatin1String("plugin:org.wplus.speech:")))
            continue; // the plugin's own buttons: "Diktat" is a phrase of its own
        menu.push_back({command.id, command.path, command.enabled, command.checkable, command.checked});
    }
    const std::vector<CustomCommand> custom = customCommands();
    const VoiceCommand command = VoiceCommands::parse(text, menu, custom, commandLanguage());
    log(QStringLiteral("command \"%1\" -> kind %2 %3 %4 (%5 steps)")
            .arg(text).arg(int(command.kind)).arg(command.text, command.commandId).arg(command.steps.size()));
    runVoiceCommand(command, text);
    if (m_mode == Mode::Commands)
        m_session->setPrompt(commandPrompt()); // the command words, not what was said before
}

QString SpeechPlugin::commandPrompt() const
{
    QString prompt = VoiceCommands::commandVocabulary(commandLanguage());
    // The user's own phrases too (without placeholders), so Whisper hears them as said.
    for (const CustomCommand &command : m_ownCommands) {
        for (const QString &phrase : command.phrases) {
            if (prompt.size() > 400)
                return prompt;
            if (CustomCommands::placeholders(phrase).isEmpty())
                prompt += QLatin1Char(' ') + phrase + QLatin1Char('.');
        }
    }
    return prompt;
}

void SpeechPlugin::runVoiceCommand(const VoiceCommand &command, const QString &text)
{
    wplus::EditorAccess *editor = m_host->activeEditor();
    const QString formatId = editor ? editor->formatId() : QString();
    using Kind = VoiceCommand::Kind;
    switch (command.kind) {
    case Kind::Sequence:
        // One after another: a new document from one step is the active one for the next.
        for (const VoiceCommand &step : command.steps)
            runVoiceCommand(step, text);
        return;
    case Kind::SelectWord:
    case Kind::SelectLine:
        selectAtCaret(command.kind == Kind::SelectLine);
        return;
    case Kind::StartDictation:
        setMode(Mode::Dictation);
        return;
    case Kind::StopListening:
        setMode(Mode::Off);
        return;
    case Kind::Find:
        m_host->findText(command.text, false, command.wholeWord);
        return;
    case Kind::Count:
        m_host->countText(command.text, false, command.wholeWord);
        return;
    case Kind::Heading:
        insertLines(Snippets::heading(formatId, command.text, command.level));
        return;
    case Kind::Property: {
        const QString code = Snippets::property(formatId, command.text, command.type, command.getter, command.setter);
        if (code.isEmpty())
            m_host->showStatusMessage(tr("Properties are not known for this language"), 5000);
        else
            insertLines(code);
        return;
    }
    case Kind::NewLine:
        if (editor)
            insertText(editor->decodeText(editor->lineEnding()).repeated(command.level));
        return;
    case Kind::Run:
        if (!m_host->runCommand(command.commandId))
            m_host->showStatusMessage(tr("\"%1\" is not possible now").arg(command.commandPath), 5000);
        return;
    case Kind::AlreadyDone:
        m_host->showStatusMessage(tr("\"%1\" is already set").arg(command.commandPath), 4000);
        return;
    case Kind::Ambiguous:
        m_host->showStatusMessage(tr("Which one? %1").arg(command.candidates.join(QStringLiteral("; "))), 8000);
        return;
    case Kind::DeleteLast: {
        const DictationEdit edit = Dictation::removeLast(textBeforeCaret(4000), TextUnit(command.unit));
        if (edit.isEmpty())
            m_host->showStatusMessage(tr("Nothing to delete"), 4000);
        else
            applyEdit(edit);
        return;
    }
    case Kind::Emphasis:
        emphasize(command.text, command.type);
        return;
    case Kind::Insert:
        insertOwnText(command.text);
        return;
    case Kind::PluginCommand: {
        wplus::VoiceCommandProvider *provider =
            command.control >= 0 && command.control < int(m_providers.size()) ? m_providers[size_t(command.control)] : nullptr;
        if (!provider || !provider->runVoiceCommand(command.commandId, command.values))
            m_host->showStatusMessage(tr("\"%1\" is not possible now").arg(text), 5000);
        return;
    }
    case Kind::Control:
    case Kind::None:
        break;
    }
    // A step of the user's own command names what was not understood.
    m_host->showStatusMessage(tr("Not understood: \"%1\"").arg(command.text.isEmpty() ? text : command.text), 5000);
}

void SpeechPlugin::selectAtCaret(bool wholeLine)
{
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    const qint64 caret = editor->caretPosition();
    const QString before = textBeforeCaret(wholeLine ? 4000 : 200);
    const QString after = editor->decodeText(editor->textReader()(caret, wholeLine ? 16000 : 800));
    qsizetype from = before.size();
    qsizetype to = 0;
    if (wholeLine) {
        from = before.lastIndexOf(QLatin1Char('\n')) + 1;
        const qsizetype end = after.indexOf(QLatin1Char('\n'));
        to = end < 0 ? after.size() : end + 1; // with its line ending
    } else {
        const auto isWord = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };
        while (from > 0 && isWord(before[from - 1]))
            --from;
        while (to < after.size() && isWord(after[to]))
            ++to;
    }
    // Back to byte offsets in the document's encoding.
    const qint64 start = caret - editor->encodeText(before.mid(from)).size();
    const qint64 end = caret + editor->encodeText(after.left(to)).size();
    editor->setSelection(start, end);
}

void SpeechPlugin::insertText(const QString &text)
{
    if (QWidget *field = focusedField()) {
        if (auto *line = qobject_cast<QLineEdit *>(field))
            line->insert(QString(text).replace(QLatin1Char('\n'), QLatin1Char(' ')));
        else if (auto *plain = qobject_cast<QPlainTextEdit *>(field))
            plain->insertPlainText(text);
        else if (auto *rich = qobject_cast<QTextEdit *>(field))
            rich->insertPlainText(text);
        return;
    }
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor) {
        m_host->showStatusMessage(tr("No document is open"), 5000);
        return;
    }
    if (editor->replaceSelection(editor->encodeText(text))) {
        const qint64 end = editor->selectionEnd();
        editor->setSelection(end, end);
    } else {
        m_host->showStatusMessage(tr("The document is read-only"), 5000);
    }
}

void SpeechPlugin::insertOwnText(const QString &text)
{
    QString lines = text;
    if (wplus::EditorAccess *editor = m_host->activeEditor(); editor && !focusedField())
        lines.replace(QLatin1Char('\n'), editor->decodeText(editor->lineEnding()));
    insertText(lines);
}

void SpeechPlugin::applyEdit(const DictationEdit &edit)
{
    if (QWidget *field = focusedField()) {
        if (auto *line = qobject_cast<QLineEdit *>(field)) {
            const int caret = line->cursorPosition();
            line->setSelection(caret - int(std::min<qsizetype>(edit.remove, caret)), int(std::min<qsizetype>(edit.remove, caret)));
            line->insert(QString(edit.insert).replace(QLatin1Char('\n'), QLatin1Char(' ')));
        } else if (auto *plain = qobject_cast<QPlainTextEdit *>(field)) {
            QTextCursor cursor = plain->textCursor();
            cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, int(edit.remove));
            cursor.insertText(edit.insert);
            plain->setTextCursor(cursor);
        } else if (auto *rich = qobject_cast<QTextEdit *>(field)) {
            QTextCursor cursor = rich->textCursor();
            cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, int(edit.remove));
            cursor.insertText(edit.insert);
            rich->setTextCursor(cursor);
        }
        return;
    }
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    const qint64 caret = editor->caretPosition();
    if (edit.remove > 0) {
        const QString before = textBeforeCaret(int(std::max<qsizetype>(edit.remove, 1)));
        editor->setSelection(caret - editor->encodeText(before.right(edit.remove)).size(), caret);
    } else {
        editor->setSelection(caret, caret);
    }
    insertText(edit.insert);
}

void SpeechPlugin::emphasize(const QString &text, const QString &style)
{
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return;
    const QString formatId = editor->formatId();
    if (Snippets::emphasis(formatId, style, text).isEmpty()) {
        m_host->showStatusMessage(tr("Bold, italic and the like are not known for this language"), 5000);
        return;
    }
    // The whole word or words, in any case: Whisper may write it with a capital.
    const QRegularExpression pattern(QStringLiteral("(?<![\\p{L}\\p{N}_])%1(?![\\p{L}\\p{N}_])").arg(QRegularExpression::escape(text)),
                                     QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const qint64 caret = editor->caretPosition();
    const QString before = textBeforeCaret(4000);
    qint64 start = -1;
    QString found;
    QRegularExpressionMatch last;
    for (auto it = pattern.globalMatch(before); it.hasNext();)
        last = it.next();
    if (last.hasMatch()) {
        found = last.captured();
        start = caret - editor->encodeText(before.mid(last.capturedStart())).size();
    } else {
        const QString after = editor->decodeText(editor->textReader()(caret, 16000));
        const QRegularExpressionMatch first = pattern.match(after);
        if (first.hasMatch()) {
            found = first.captured();
            start = caret + editor->encodeText(after.left(first.capturedStart())).size();
        }
    }
    if (start < 0) {
        m_host->showStatusMessage(tr("\"%1\" was not found").arg(text), 5000);
        return;
    }
    const QString wrapped = Snippets::emphasis(formatId, style, found);
    const qint64 length = editor->encodeText(found).size();
    editor->setSelection(start, start + length);
    if (!editor->replaceSelection(editor->encodeText(wrapped))) {
        m_host->showStatusMessage(tr("The document is read-only"), 5000);
        return;
    }
    // The caret where it was, behind the text it was behind.
    const qint64 grown = editor->encodeText(wrapped).size() - length;
    const qint64 back = start < caret ? caret + grown : caret;
    editor->setSelection(back, back);
}

void SpeechPlugin::insertLines(const QString &lines)
{
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor || lines.isEmpty())
        return;
    const QString newline = editor->decodeText(editor->lineEnding());
    // The current line up to the caret: its indentation for every line, and a line break
    // first when there is text before the caret.
    const QString before = textBeforeCaret(400);
    const QString line = before.mid(before.lastIndexOf(QLatin1Char('\n')) + 1);
    qsizetype indentLength = 0;
    while (indentLength < line.size() && (line[indentLength] == QLatin1Char(' ') || line[indentLength] == QLatin1Char('\t')))
        ++indentLength;
    const QString indent = line.left(indentLength);
    const bool atLineStart = indentLength == line.size();
    QString text = atLineStart ? QString() : newline + indent;
    const QStringList parts = lines.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (i > 0)
            text += newline + (parts[i].isEmpty() ? QString() : indent);
        text += parts[i];
    }
    insertText(text);
}

void SpeechPlugin::dictate(const QString &text)
{
    if (Dictation::isHallucination(text))
        return;
    // "Lösche den letzten Satz", "Schreibe schönes fett": the whole utterance is the command.
    const VoiceCommand edit = VoiceCommands::textEdit(text);
    if (edit.kind != VoiceCommand::Kind::None) {
        log(QStringLiteral("dictation command \"%1\" -> kind %2").arg(text).arg(int(edit.kind)));
        runVoiceCommand(edit, text);
        m_session->setPrompt(dictationPrompt());
        return;
    }
    bool stop = false;
    const QString spoken = Dictation::withoutStopPhrase(text, &stop);
    if (wplus::EditorAccess *editor = m_host->activeEditor(); editor && !focusedField()) {
        m_writer.setMarkdown(editor->formatId() == QLatin1String("markdown"));
        m_writer.setNewline(editor->decodeText(editor->lineEnding()));
    } else {
        m_writer.setMarkdown(false);
        m_writer.setNewline(QStringLiteral("\n"));
    }
    const bool german = SpeechSettings::load(*m_host).languageFor(m_host->uiLanguage()).startsWith(QLatin1String("de"))
                        || m_host->uiLanguage().startsWith(QLatin1String("de"));
    m_writer.setQuotationMarks(german ? QString(QChar(0x201E)) : QString(QChar(0x201C)),
                               german ? QString(QChar(0x201C)) : QString(QChar(0x201D)));
    // Sentence by sentence: "Gut. Neue Zeile. Weiter." has a command in the middle.
    QStringList pending;
    const auto flush = [&] {
        if (!pending.isEmpty())
            applyEdit(m_writer.write(pending.join(QLatin1Char(' ')), textBeforeCaret(400)));
        pending.clear();
    };
    for (const QString &sentence : Dictation::sentences(spoken)) {
        if (const CustomMatch own = CustomCommands::match(sentence, m_dictationCommands, commandLanguage(), false); own.command) {
            flush();
            log(QStringLiteral("own command in dictation \"%1\"").arg(sentence));
            const VoiceCommand ownCommand = VoiceCommands::fromCustom(own, {});
            if (ownCommand.kind == VoiceCommand::Kind::Insert) {
                const QString before = textBeforeCaret(1);
                const bool space = !before.isEmpty() && !before.back().isSpace();
                insertOwnText((space ? QStringLiteral(" ") : QString()) + ownCommand.text);
            } else {
                command(sentence); // a w+ command: as in command mode
            }
            continue;
        }
        const DictationCommand command = Dictation::command(sentence);
        if (command == DictationCommand::None) {
            pending << sentence;
            continue;
        }
        flush();
        log(QStringLiteral("dictation command \"%1\" -> %2").arg(sentence).arg(int(command)));
        applyEdit(m_writer.command(command, textBeforeCaret(400)));
    }
    flush();
    m_session->setPrompt(dictationPrompt());
    if (stop) {
        // A quote or list still open ends with the dictation.
        if (m_writer.inList())
            applyEdit(m_writer.command(DictationCommand::ListEnd, textBeforeCaret(400)));
        if (m_writer.inQuote())
            applyEdit(m_writer.command(DictationCommand::QuoteEnd, textBeforeCaret(400)));
        setMode(Mode::Off);
    }
}

QString SpeechPlugin::textBeforeCaret(int length) const
{
    if (QWidget *field = focusedField()) {
        QString before;
        if (auto *line = qobject_cast<QLineEdit *>(field))
            before = line->text().left(line->cursorPosition());
        else if (auto *plain = qobject_cast<QPlainTextEdit *>(field))
            before = plain->toPlainText().left(plain->textCursor().position());
        else if (auto *rich = qobject_cast<QTextEdit *>(field))
            before = rich->toPlainText().left(rich->textCursor().position());
        return before.right(length);
    }
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return {};
    const qint64 caret = editor->caretPosition();
    const qint64 from = std::max<qint64>(0, caret - qint64(length) * 4);
    return editor->decodeText(editor->textReader()(from, caret - from)).right(length);
}

QString SpeechPlugin::dictationPrompt() const
{
    if (focusedField())
        return {};
    wplus::EditorAccess *editor = m_host->activeEditor();
    if (!editor)
        return {};
    const QString format = editor->formatId();
    if (!format.isEmpty() && format != QLatin1String("markdown"))
        return {};
    return textBeforeCaret(220);
}

QChar SpeechPlugin::charBeforeCaret() const
{
    const QString before = textBeforeCaret(1);
    return before.isEmpty() ? QChar() : before.back();
}

void SpeechPlugin::download(const QString &modelId, std::function<void(bool)> done)
{
    const ModelInfo *model = Models::find(modelId);
    if (!model || m_downloading) {
        done(false);
        return;
    }
    m_downloading = true;
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    const QString target = Models::path(m_host->dataDirectory(), *model);
    QDir().mkpath(QFileInfo(target).absolutePath());
    auto file = std::make_shared<QFile>(target + QStringLiteral(".part"));
    if (!file->open(QIODevice::WriteOnly)) {
        m_host->showStatusMessage(tr("Speech: cannot write %1").arg(QDir::toNativeSeparators(file->fileName())), 10000);
        m_downloading = false;
        done(false);
        return;
    }
    wplus::ProgressReporter *progress = m_host->beginProgress(tr("Downloading %1").arg(model->name));
    progress->setRange(100);
    QNetworkRequest request{QUrl(model->url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file] { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::downloadProgress, this, [progress, size = model->size](qint64 received, qint64 total) {
        const qint64 all = total > 0 ? total : size;
        progress->setValue(all > 0 ? std::min<qint64>(99, received * 100 / all) : 0);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, target, progress, done, name = model->name] {
        reply->deleteLater();
        file->write(reply->readAll());
        file->close();
        m_downloading = false;
        if (reply->error() != QNetworkReply::NoError || file->size() < 1'000'000) {
            QFile::remove(file->fileName());
            log(QStringLiteral("download failed: ") + reply->errorString());
            progress->fail(tr("The download of %1 failed: %2").arg(name, reply->errorString()));
            done(false);
            return;
        }
        QFile::remove(target);
        if (!QFile::rename(file->fileName(), target)) {
            progress->fail(tr("The model could not be stored in %1").arg(QDir::toNativeSeparators(target)));
            done(false);
            return;
        }
        progress->finish();
        m_host->showStatusMessage(tr("%1 is installed").arg(name), 4000);
        done(true);
    });
}

} // namespace speech
