#include "AssistantPanel.h"

#include "ChatView.h"
#include "CliTools.h"
#include "GitTools.h"
#include "McpServer.h"

#include <wplus/PluginApi.h>

#include <QCoreApplication>

#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

namespace assistant {

namespace {

constexpr qint64 kMaxDocumentBytes = 400 * 1024;

// The tools' view of w+: the plugin API (1.46).
class PanelToolHost : public ToolHost
{
public:
    PanelToolHost(wplus::PluginHost &host, QWidget *panel) : m_host(host), m_panel(panel) {}
    std::vector<DocumentInfo> documents() override
    {
        std::vector<DocumentInfo> list;
        for (const wplus::OpenDocument &d : m_host.openDocuments())
            list.push_back({d.filePath, d.name, d.formatId, d.active, d.modified, d.proposal});
        return list;
    }
    std::optional<QString> text(const QString &document) override { return m_host.documentText(document); }
    std::optional<QString> proposal(const QString &document) override { return m_host.proposalText(document); }
    bool propose(const QString &document, const QString &text, const QString &title) override
    {
        wplus::ProposedChange change;
        change.text = text;
        change.title = title;
        return m_host.proposeDocumentChange(document, change);
    }
    void structure(const QString &document, const QString &path, int maxEntries,
                   std::function<void(const StructureResult &)> done) override
    {
        auto convert = [done = std::move(done)](const wplus::StructureAnswer &answer) {
            StructureResult result{answer.ok, answer.error, answer.formatId, {}, answer.truncated};
            for (const wplus::StructureEntry &entry : answer.entries)
                result.items.push_back({entry.label, entry.detail, entry.depth, entry.line});
            done(result);
        };
        if (path.isEmpty())
            m_host.documentOutline(document, maxEntries, std::move(convert));
        else
            m_host.queryDocument(document, path, maxEntries, std::move(convert));
    }
    std::vector<ApiRequestItem> apiRequests() override
    {
        std::vector<ApiRequestItem> list;
        for (const wplus::ApiRequestInfo &r : m_host.apiRequests())
            list.push_back({r.id, r.path, r.method, r.url, r.headers, r.body, r.parameters});
        return list;
    }
    QString apiEnvironment() override { return m_host.apiEnvironment(); }
    void sendApi(const ApiSend &request, std::function<void(const ApiAnswer &)> done) override
    {
        wplus::ApiSendRequest send;
        send.requestId = request.requestId;
        send.values = request.values;
        send.method = request.method;
        send.url = request.url;
        send.headers = request.headers;
        send.body = request.body;
        send.contentType = request.contentType;
        m_host.sendApiRequest(send, [done = std::move(done)](const wplus::ApiSendAnswer &a) {
            done({a.sent, a.error, a.status, a.reason, a.headers, a.body, a.binary, a.elapsedMs, a.method, a.url});
        });
    }
    bool runCommand(const QString &id) override { return m_host.runCommand(id); }
    void confirm(const QString &title, const QString &question, const QString &details, std::function<void(bool)> done) override
    {
        // Not modal for the window: the answer comes later, the editor stays usable.
        auto *box = new QMessageBox(QMessageBox::Question, title, question, QMessageBox::Yes | QMessageBox::No, m_panel);
        box->setObjectName(QStringLiteral("assistantConfirm"));
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setDefaultButton(QMessageBox::No);
        box->setInformativeText(details.left(1500));
        if (details.size() > 1500)
            box->setDetailedText(details);
        QObject::connect(box, &QMessageBox::finished, box, [box, done = std::move(done)](int) {
            done(box->clickedButton() == box->button(QMessageBox::Yes));
        });
        box->open();
    }

private:
    wplus::PluginHost &m_host;
    QWidget *m_panel;
};

} // namespace

AssistantPanel::AssistantPanel(wplus::PluginHost &host, AssistantSettings &settings,
                               std::function<std::optional<QString>(const Provider &)> key, QWidget *parent)
    : QWidget(parent)
    , m_host(host)
    , m_settings(settings)
    , m_key(std::move(key))
    , m_session(new ChatSession(this))
    , m_toolHost(std::make_unique<PanelToolHost>(host, this))
    , m_tools(std::make_unique<ToolBox>(*m_toolHost))
{
    m_session->setToolRunner([this](const QString &name, const QJsonObject &input, ToolDone done) {
        runTool(name, input, std::move(done));
    });
    loadUserTools();
    connect(m_session, &ChatSession::toolRound, this, [this](const ChatMessage &assistant, const ChatMessage &results) {
        m_messages.push_back(assistant);
        m_messages.push_back(results);
    });
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);

    auto *top = new QHBoxLayout;
    m_model = new QComboBox;
    m_model->setObjectName(QStringLiteral("assistantModel"));
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_model->setMinimumContentsLength(12);
    m_model->setToolTip(tr("The model that answers"));
    m_effort = new QComboBox;
    m_effort->setObjectName(QStringLiteral("assistantEffort"));
    m_effort->setToolTip(tr("How thoroughly Claude thinks (more effort: better answers to hard questions, slower and dearer)"));
    m_effort->addItem(tr("Effort: default"), QString());
    for (const char *level : {"low", "medium", "high", "xhigh", "max"})
        m_effort->addItem(QString::fromLatin1(level), QString::fromLatin1(level));
    m_newChat = new QToolButton;
    m_newChat->setText(tr("New Chat"));
    m_newChat->setToolTip(tr("Start a new chat (the model forgets this one)"));
    top->addWidget(m_model, 1);
    top->addWidget(m_effort);
    top->addWidget(m_newChat);
    layout->addLayout(top);

    m_view = new ChatView;
    m_view->setObjectName(QStringLiteral("assistantChat"));
    m_view->setPlaceholderText(tr("Ask about the document, have text written or rewritten, get code explained.\n\n"
                                  "The project's CLAUDE.md / AGENTS.md (in the document's folder and above) is sent along."));
    layout->addWidget(m_view, 1);

    auto *contextRow = new QHBoxLayout;
    m_context = new QLabel;
    m_context->setObjectName(QStringLiteral("assistantContext"));
    m_attach = new QComboBox;
    m_attach->setObjectName(QStringLiteral("assistantAttach"));
    m_attach->setToolTip(tr("What the editor sends with the question"));
    m_attach->addItem(tr("Send nothing"), int(Attach::Nothing));
    m_attach->addItem(tr("Send the selection"), int(Attach::Selection));
    m_attach->addItem(tr("Send the document"), int(Attach::Document));
    contextRow->addWidget(m_context, 1);
    contextRow->addWidget(m_attach);
    layout->addLayout(contextRow);

    m_input = new QPlainTextEdit;
    m_input->setObjectName(QStringLiteral("assistantQuestion"));
    m_input->setPlaceholderText(tr("Your question (Enter sends, Shift+Enter starts a new line)"));
    m_input->setMaximumHeight(fontMetrics().lineSpacing() * 6);
    m_input->installEventFilter(this);
    layout->addWidget(m_input);

    auto *buttons = new QHBoxLayout;
    m_insert = new QPushButton(tr("Insert Answer"));
    m_insert->setToolTip(tr("Puts the answer's first code block (or the whole answer) at the cursor, in place of the selection"));
    m_compare = new QPushButton(tr("Show as Comparison"));
    m_compare->setObjectName(QStringLiteral("assistantCompare"));
    m_compare->setToolTip(tr("The answer's code next to the selection (or the document): take it over piece by piece, "
                             "all of it, or discard it"));
    m_send = new QPushButton(tr("Send"));
    m_send->setDefault(true);
    buttons->addWidget(m_compare);
    buttons->addWidget(m_insert);
    buttons->addStretch(1);
    buttons->addWidget(m_send);
    layout->addLayout(buttons);

    m_renderTimer = new QTimer(this);
    m_renderTimer->setSingleShot(true);
    m_renderTimer->setInterval(60);
    connect(m_renderTimer, &QTimer::timeout, this, &AssistantPanel::render);

    connect(m_model, &QComboBox::activated, this, [this] {
        const QStringList choice = m_model->currentData().toStringList();
        if (choice.size() != 2)
            return;
        m_settings.provider = choice.at(0);
        m_settings.model = choice.at(1);
        m_settings.save(m_host);
        updateContext();
        updateButtons();
        prepareClaudeCode();
        emit modelChosen();
    });
    connect(m_effort, &QComboBox::activated, this, [this] {
        m_settings.effort = m_effort->currentData().toString();
        m_settings.save(m_host);
    });
    connect(m_attach, &QComboBox::activated, this, [this] {
        m_settings.attach = Attach(m_attach->currentData().toInt());
        m_settings.save(m_host);
    });
    connect(m_newChat, &QToolButton::clicked, this, &AssistantPanel::newChat);
    connect(m_send, &QPushButton::clicked, this, [this] { m_session->isBusy() ? stop() : send(); });
    connect(m_insert, &QPushButton::clicked, this, &AssistantPanel::insertAnswer);
    connect(m_compare, &QPushButton::clicked, this, &AssistantPanel::compareAnswer);

    connect(m_session, &ChatSession::textAdded, this, [this](const QString &text) {
        if (m_turns.empty())
            return;
        m_turns.back().answer += text;
        m_turns.back().thinking = false;
        scheduleRender();
    });
    connect(m_session, &ChatSession::thinking, this, [this] {
        if (!m_turns.empty() && m_turns.back().answer.isEmpty() && !m_turns.back().thinking) {
            m_turns.back().thinking = true;
            scheduleRender();
        }
    });
    connect(m_session, &ChatSession::activity, this, [this](const QString &text) {
        if (!m_turns.empty()) {
            m_turns.back().activity << text;
            scheduleRender();
        }
    });
    connect(m_session, &ChatSession::limit, this, [this](const QString &window, double used) {
        if (m_turns.empty())
            return;
        const int percent = int(used * 100 + 0.5);
        m_turns.back().limit = window == QLatin1String("five_hour") ? tr("%1 % of the 5-hour limit used").arg(percent)
                               : window == QLatin1String("seven_day") ? tr("%1 % of the weekly limit used").arg(percent)
                                                                      : tr("%1 % of the limit used (%2)").arg(percent).arg(window);
    });
    connect(m_session, &ChatSession::finished, this, [this](const QString &stopReason, const QJsonArray &content) {
        if (m_turns.empty())
            return;
        if (const Provider *provider = m_settings.current(); provider && provider->kind == ProviderKind::ClaudeCode)
            m_claudeStarted = true; // the next question continues the session
        Turn &turn = m_turns.back();
        turn.done = true;
        turn.thinking = false;
        turn.secretsAfter = m_secrets.count();
        if (stopReason == QLatin1String("refusal"))
            turn.error = tr("The model declined to answer this.");
        else if (stopReason == QLatin1String("max_tokens") || stopReason == QLatin1String("length")
                 || stopReason == QLatin1String("MAX_TOKENS"))
            turn.error = tr("The answer was cut off: it reached the token limit (Preferences > Plugins > Assistant).");
        if (turn.answer.isEmpty() && content.isEmpty())
            m_messages.pop_back(); // nothing to answer to: the question goes again with the next one
        else
            m_messages.push_back({ChatMessage::Role::Assistant, turn.answer, content});
        // Proposals through the tools; else "Comment the variables" with the text again in the
        // answer: shown as a comparison too.
        if (const int proposals = m_tools->takeProposalCount(); proposals > 0) {
            turn.note2 = tr("%n proposal(s) opened as a comparison: take them over piece by piece (Parallel menu), all, or discard them",
                            nullptr, proposals);
        } else if (m_settings.autoCompare && turn.error.isEmpty()) {
            const QString revised = revisedVersion(turn.target.original, m_secrets.unmask(turn.answer));
            if (!revised.isEmpty() && propose(turn.target, revised, turn.model))
                turn.note2 = tr("opened as a comparison: take it over piece by piece (Parallel menu), all of it, or discard it");
        }
        render();
        updateButtons();
    });
    connect(m_session, &ChatSession::failed, this, [this](const QString &error) {
        if (!m_turns.empty()) {
            m_turns.back().error = error;
            m_turns.back().secretsAfter = m_secrets.count();
            m_turns.back().done = true;
            m_turns.back().thinking = false;
        }
        if (!m_turns.empty() && m_turns.back().messageStart < m_messages.size())
            m_messages.resize(m_turns.back().messageStart); // the question goes again with the next one
        m_tools->takeProposalCount();
        if (!m_claudeStarted)
            m_claudeSession.clear(); // a failed start may have left the session half made: a new one
        render();
        updateButtons();
    });

    settingsChanged();
}

void AssistantPanel::settingsChanged()
{
    m_tools->git().setProtected(m_settings.gitProtect);
    fillModels();
    {
        const QSignalBlocker blocker(m_effort);
        m_effort->setCurrentIndex(std::max(0, m_effort->findData(m_settings.effort)));
    }
    {
        const QSignalBlocker blocker(m_attach);
        m_attach->setCurrentIndex(std::max(0, m_attach->findData(int(m_settings.attach))));
    }
    updateContext();
    updateButtons();
}

void AssistantPanel::fillModels()
{
    const QSignalBlocker blocker(m_model);
    m_model->clear();
    const Provider *current = m_settings.current();
    const QString currentModel = m_settings.currentModel();
    for (const Provider &provider : m_settings.providers) {
        if (!provider.enabled)
            continue;
        for (const QString &model : provider.models) {
            m_model->addItem(QStringLiteral("%1 · %2").arg(provider.name, model), QStringList{provider.id, model});
            if (current && current->id == provider.id && model == currentModel)
                m_model->setCurrentIndex(m_model->count() - 1);
        }
    }
    if (m_model->count() == 0)
        m_model->addItem(tr("No model: set one up in Preferences > Plugins > Assistant"));
}

void AssistantPanel::updateButtons()
{
    const bool busy = m_session->isBusy();
    m_send->setText(busy ? tr("Stop") : tr("Send"));
    m_send->setEnabled(busy || m_settings.current());
    const Provider *provider = m_settings.current();
    m_effort->setVisible(provider && (provider->kind == ProviderKind::Anthropic || provider->kind == ProviderKind::ClaudeCode));
    m_model->setEnabled(!busy);
    const bool hasAnswer = std::any_of(m_turns.begin(), m_turns.end(), [](const Turn &t) { return !t.answer.isEmpty(); });
    m_insert->setEnabled(!busy && hasAnswer);
    m_compare->setEnabled(!busy && hasAnswer);
}

QString AssistantPanel::documentFolder() const
{
    wplus::EditorAccess *editor = m_host.activeEditor();
    if (!editor || editor->filePath().isEmpty())
        return {};
    return QFileInfo(editor->filePath()).absolutePath();
}

void AssistantPanel::updateContext()
{
    // During a chat the files stay those it started with.
    if (m_messages.empty()) {
        m_contextFiles.clear();
        if (m_settings.contextFiles) {
            ContextOptions options;
            options.names = m_settings.contextNames;
            options.homeFolder = QDir::homePath();
            m_contextFiles = findContextFiles(documentFolder(), options);
        }
    }
    if (const Provider *provider = m_settings.current(); provider && provider->kind == ProviderKind::ClaudeCode) {
        m_context->setVisible(true);
        m_context->setText(tr("Claude Code reads CLAUDE.md itself"));
        const QString folder = m_claudeStarted ? m_claudeDirectory : documentFolder();
        const QString shown = QDir::toNativeSeparators(folder.isEmpty() ? QDir::homePath() : folder);
        m_context->setToolTip(m_settings.maskSecrets
                                  ? tr("It runs in %1 and reads files only through w+'s tools, which mask secrets").arg(shown)
                                  : tr("It runs in %1 and may read files there (Read, Glob, Grep), nothing else").arg(shown));
        return;
    }
    m_context->setVisible(m_settings.contextFiles);
    if (m_contextFiles.empty()) {
        m_context->setText(tr("No CLAUDE.md / AGENTS.md"));
        m_context->setToolTip(tr("None was found in the document's folder or above it"));
        return;
    }
    QStringList names;
    QStringList paths;
    for (const ContextFile &file : m_contextFiles) {
        names << QFileInfo(file.path).fileName();
        paths << file.path + (file.shortened ? tr(" (only its start: too long)") : QString());
    }
    names.removeDuplicates();
    m_context->setText(tr("Context: %1").arg(names.join(QStringLiteral(", "))));
    m_context->setToolTip(paths.join(QLatin1Char('\n')));
}

EditorInfo AssistantPanel::editorInfo(QString *note)
{
    EditorInfo info;
    wplus::EditorAccess *editor = m_host.activeEditor();
    const Attach attach = Attach(m_attach->currentData().toInt());
    if (!editor || attach == Attach::Nothing)
        return info;
    info.filePath = editor->filePath();
    info.displayName = editor->displayName();
    info.language = editor->formatId();
    if (attach == Attach::Selection) {
        if (!editor->hasSelection())
            return info;
        info.selection = editor->decodeText(editor->selectedBytes());
        *note = tr("with the selection of %1").arg(info.displayName);
    } else {
        const qint64 size = editor->size();
        info.document = editor->decodeText(editor->textReader()(0, std::min(size, kMaxDocumentBytes)));
        info.documentShortened = size > kMaxDocumentBytes;
        *note = info.documentShortened ? tr("with the first %1 KB of %2").arg(kMaxDocumentBytes / 1024).arg(info.displayName)
                                       : tr("with %1").arg(info.displayName);
        if (editor->hasSelection())
            info.selection = editor->decodeText(editor->selectedBytes());
    }
    return info;
}

void AssistantPanel::ask(const QString &question)
{
    m_input->setPlainText(question);
    send();
}

void AssistantPanel::send()
{
    if (m_session->isBusy())
        return;
    const QString question = m_input->toPlainText().trimmed();
    if (question.isEmpty())
        return;
    const Provider *provider = m_settings.current();
    Turn turn;
    turn.question = question;
    const auto fail = [&](const QString &error) {
        turn.error = error;
        turn.done = true;
        m_turns.push_back(turn);
        render();
    };
    if (!provider) {
        fail(tr("No model is set up: Preferences > Plugins > Assistant."));
        return;
    }
    if (m_host.isOffline() && !provider->isLocal()) {
        fail(tr("w+ is offline: only models on this computer or in the local network can be used (Preferences > Network)."));
        return;
    }
    QString key;
    // Only where a key is used: reading the store may ask for the vault's password.
    if (provider->needsKey() || provider->kind == ProviderKind::OpenAICompatible)
        if (const std::optional<QString> stored = m_key(*provider))
            key = *stored;
    if (provider->needsKey() && key.isEmpty()) {
        fail(tr("There is no API key for %1: Preferences > Plugins > Assistant.").arg(provider->name));
        return;
    }
    const bool claudeApi = provider->kind == ProviderKind::Anthropic;
    m_secrets.setPatterns(m_settings.secretPatterns);
    if (m_settings.maskSecrets) {
        m_secrets.addKnownValue(key);
        if (!m_secrets.patternErrors().isEmpty())
            m_host.showStatusMessage(tr("A secret pattern is not valid and is left out: %1").arg(m_secrets.patternErrors().first()), 8000);
    }
    turn.secretsBefore = m_secrets.count();
    if (m_messages.empty()) {
        updateContext();
        m_system = masked(systemPrompt(m_host.uiLanguage(), m_settings.systemAddition, m_contextFiles)) + secretsInstruction();
        loadUserTools();
        m_tools->setFolder(documentFolder());
    }
    m_tools->setProposalTitle(tr("Proposal (%1)").arg(m_settings.currentModel()));
    // What the user did with the proposals since the last question.
    const QString feedback = m_tools->feedback();
    const EditorInfo editor = editorInfo(&turn.note);
    turn.model = m_settings.currentModel();
    turn.target = currentTarget();
    // What the model has not seen yet when Claude Code joins a chat begun with another one.
    const bool claudeCode = provider->kind == ProviderKind::ClaudeCode;
    QString earlier;
    if (claudeCode && !m_claudeStarted) {
        for (const ChatMessage &message : m_messages)
            earlier += (message.role == ChatMessage::Role::User ? QStringLiteral("User: ") : QStringLiteral("Assistant: ")) + message.text
                       + QStringLiteral("\n\n");
    }
    QString sent = questionWithEditor(question, editor);
    if (!feedback.isEmpty())
        sent = QStringLiteral("<wplus_note>\n") + feedback + QStringLiteral("\n</wplus_note>\n\n") + sent;
    sent = masked(sent);
    turn.messageStart = m_messages.size();
    m_messages.push_back({ChatMessage::Role::User, sent, {}});
    m_turns.push_back(turn);
    m_input->clear();

    ChatRequest request;
    request.model = turn.model;
    request.system = m_system;
    request.messages = m_messages;
    request.maxTokens = m_settings.maxTokens;
    if (claudeApi || claudeCode)
        request.effort = m_settings.effort;
    // Every model reads and changes the documents through w+'s tools (Claude Code through the
    // MCP server); a local model that cannot gets the text only.
    if (!claudeCode) {
        request.tools = m_tools->allDefinitions();
        request.toolInstructions = ToolBox::instructions();
    }
    if (claudeCode) {
        const ChatRequest base = claudeCodeRequest();
        request.system = base.system;
        request.sessionId = base.sessionId;
        request.resume = base.resume;
        request.workingDirectory = base.workingDirectory;
        request.mcpConfig = base.mcpConfig;
        request.readFiles = base.readFiles;
        if (!earlier.isEmpty())
            request.messages.back().text = QStringLiteral("<earlier_conversation>\n") + earlier
                                           + QStringLiteral("</earlier_conversation>\n\n") + request.messages.back().text;
    }
    m_session->send(*provider, key, request);
    render();
    updateButtons();
}

void AssistantPanel::stop()
{
    m_session->cancel();
    if (!m_turns.empty() && !m_turns.back().done) {
        Turn &turn = m_turns.back();
        turn.done = true;
        turn.thinking = false;
        turn.error = tr("Stopped.");
        // Tool rounds of the stopped answer go: an unanswered tool call would be invalid.
        if (turn.messageStart < m_messages.size())
            m_messages.resize(turn.messageStart + 1);
        if (turn.answer.isEmpty())
            m_messages.pop_back();
        else
            m_messages.push_back({ChatMessage::Role::Assistant, turn.answer, {}});
    }
    render();
    updateButtons();
}

void AssistantPanel::newChat()
{
    if (m_session->isBusy())
        m_session->cancel();
    m_messages.clear();
    m_turns.clear();
    m_system.clear();
    m_claudeSession.clear();
    m_claudeStarted = false;
    m_claudeDirectory.clear();
    m_tools->reset();
    m_secrets.clear();
    m_view->clear();
    updateContext();
    updateButtons();
    focusQuestion();
}

void AssistantPanel::focusQuestion()
{
    if (m_messages.empty())
        updateContext();
    m_input->setFocus();
    prepareClaudeCode();
}

ChatRequest AssistantPanel::claudeCodeRequest()
{
    ChatRequest request;
    request.model = m_settings.currentModel();
    request.effort = m_settings.effort;
    // CLAUDE.md is read by Claude Code itself: not twice.
    request.system = masked(systemPrompt(m_host.uiLanguage(), m_settings.systemAddition, {}));
    request.mcpConfig = mcpConfig();
    if (!request.mcpConfig.isEmpty()) {
        request.system += ToolBox::instructions();
        // w+'s command line beside the plugin's tools.
        request.mcpConfig = withCliServer(request.mcpConfig, m_settings.cliTools, cliProgram(QCoreApplication::applicationFilePath()));
        request.system += cliInstructions(m_settings.cliTools);
    }
    request.system += secretsInstruction();
    // Its own Read/Grep would send files past the masking.
    request.readFiles = !m_settings.maskSecrets;
    if (!m_claudeStarted) {
        if (m_claudeSession.isEmpty())
            m_claudeSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_claudeDirectory = documentFolder(); // until the first answer it follows the document
    }
    request.sessionId = m_claudeSession;
    request.resume = m_claudeStarted;
    request.workingDirectory = m_claudeDirectory;
    return request;
}

QString AssistantPanel::mcpConfig()
{
    if (!m_mcp) {
        m_mcp = new McpServer([this](const QString &name, const QJsonObject &input, ToolDone done) {
            runTool(name, input, std::move(done));
        }, this);
        m_mcp->setDefinitions([this] { return m_tools->allDefinitions(); });
        if (!m_mcp->start())
            m_host.showStatusMessage(tr("w+'s tools for Claude Code could not be started (no local port)"), 8000);
    }
    if (!m_mcp->isListening())
        return {};
    if (m_tools->folder().isEmpty())
        m_tools->setFolder(documentFolder());
    return m_mcp->claudeConfig();
}

void AssistantPanel::prepareClaudeCode()
{
    const Provider *provider = m_settings.current();
    if (!provider || provider->kind != ProviderKind::ClaudeCode || m_session->isBusy() || m_host.isOffline())
        return;
    m_session->prepare(*provider, claudeCodeRequest());
}

void AssistantPanel::runTool(const QString &name, const QJsonObject &input, ToolDone done)
{
    QPointer<AssistantPanel> self(this);
    m_tools->start(name, m_secrets.unmask(QJsonValue(input)).toObject(), [self, done = std::move(done)](const ToolResult &result) {
        if (!self)
            return; // the chat and its server are gone with it
        ToolResult sent = result;
        sent.text = self->masked(result.text);
        done(sent);
    });
}

void AssistantPanel::loadUserTools()
{
    QStringList problems;
    m_tools->setUserTools(assistant::loadUserTools(m_host.dataDirectory() + QStringLiteral("/tools"), ToolBox::builtInNames(), &problems));
    if (!problems.isEmpty())
        m_host.showStatusMessage(tr("Assistant tools: %1").arg(problems.join(QStringLiteral("; "))), 10000);
}

QString AssistantPanel::masked(const QString &text)
{
    return m_settings.maskSecrets ? m_secrets.mask(text) : text;
}

QString AssistantPanel::secretsInstruction() const
{
    if (!m_settings.maskSecrets)
        return {};
    return QStringLiteral(
        "\n# Secrets\n\n"
        "Before sending, w+ replaced passwords, keys and tokens by placeholders like \u00abSECRET_1\u00bb (in messages, "
        "documents and tool results). Write a placeholder exactly as it is where its value belongs (in code, proposals, "
        "tool calls): w+ puts the real value back before the user sees it. Never ask for the values or guess them.\n");
}

void AssistantPanel::insertAnswer()
{
    for (auto it = m_turns.rbegin(); it != m_turns.rend(); ++it) {
        if (it->answer.isEmpty())
            continue;
        wplus::EditorAccess *editor = m_host.activeEditor();
        if (!editor) {
            m_host.showStatusMessage(tr("No document to insert into"), 4000);
            return;
        }
        if (!editor->replaceSelection(editor->encodeText(insertableText(m_secrets.unmask(it->answer)))))
            m_host.showStatusMessage(tr("The document is read-only"), 4000);
        return;
    }
}

AssistantPanel::Target AssistantPanel::currentTarget() const
{
    Target target;
    wplus::EditorAccess *editor = m_host.activeEditor();
    if (!editor)
        return target;
    target.document = editor->filePath().isEmpty() ? editor->displayName() : editor->filePath();
    if (editor->hasSelection()) {
        target.start = editor->selectionStart();
        target.end = editor->selectionEnd();
        target.bytes = editor->selectedBytes();
        target.original = editor->decodeText(target.bytes);
    } else if (editor->size() <= 2 * 1024 * 1024) {
        target.original = editor->decodeText(editor->textReader()(0, editor->size()));
    }
    return target;
}

bool AssistantPanel::propose(const Target &target, const QString &text, const QString &model)
{
    wplus::EditorAccess *editor = m_host.activeEditor();
    if (!editor || target.document.isEmpty()
        || target.document != (editor->filePath().isEmpty() ? editor->displayName() : editor->filePath()))
        return false; // another document is in front now
    if (target.start >= 0 && editor->textReader()(target.start, target.end - target.start) != target.bytes) {
        m_host.showStatusMessage(tr("The selection changed meanwhile: select the text again and use \"Show as Comparison\""), 8000);
        return false;
    }
    wplus::ProposedChange change;
    change.text = withTrailingBreakOf(target.original, text);
    change.start = target.start;
    change.end = target.end;
    change.title = tr("Proposal (%1)").arg(model);
    return m_host.proposeChange(change);
}

void AssistantPanel::compareAnswer()
{
    for (auto it = m_turns.rbegin(); it != m_turns.rend(); ++it) {
        if (it->answer.isEmpty())
            continue;
        const QStringList blocks = codeBlocks(m_secrets.unmask(it->answer));
        if (blocks.isEmpty()) {
            m_host.showStatusMessage(tr("The answer has no code block to compare"), 5000);
            return;
        }
        // The largest block: the revised text, not a one-line example around it.
        QString largest;
        for (const QString &block : blocks)
            if (block.size() > largest.size())
                largest = block;
        const Target target = currentTarget();
        if (target.document.isEmpty()) {
            m_host.showStatusMessage(tr("No document to compare with"), 5000);
            return;
        }
        if (!propose(target, largest, it->model))
            m_host.showStatusMessage(tr("The comparison could not be opened"), 5000);
        return;
    }
}

void AssistantPanel::scheduleRender()
{
    if (!m_renderTimer->isActive())
        m_renderTimer->start();
}

void AssistantPanel::render()
{
    m_renderTimer->stop();
    QScrollBar *bar = m_view->verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum() - 4;
    QString markdown;
    for (const Turn &turn : m_turns) {
        markdown += QStringLiteral("**%1**").arg(tr("You"));
        if (!turn.note.isEmpty())
            markdown += QStringLiteral(" *(%1)*").arg(turn.note);
        markdown += QStringLiteral("\n\n") + turn.question + QStringLiteral("\n\n");
        if (!turn.model.isEmpty())
            markdown += QStringLiteral("**%1**\n\n").arg(turn.model);
        const int secrets = (turn.secretsAfter >= 0 ? turn.secretsAfter : m_secrets.count()) - turn.secretsBefore;
        if (secrets > 0)
            markdown += QStringLiteral("*%1*\n\n").arg(tr("%n secret(s) replaced by placeholders before sending", nullptr, secrets));
        for (const QString &step : turn.activity)
            markdown += QStringLiteral("*\u2192 %1*  \n").arg(step);
        if (!turn.activity.isEmpty())
            markdown += QLatin1Char('\n');
        if (!turn.answer.isEmpty())
            markdown += turn.answer + QStringLiteral("\n\n");
        else if (turn.thinking)
            markdown += QStringLiteral("*%1*\n\n").arg(tr("thinking..."));
        else if (!turn.done)
            markdown += QStringLiteral("*%1*\n\n").arg(tr("waiting for the answer..."));
        if (!turn.error.isEmpty())
            markdown += QStringLiteral("> %1\n\n").arg(turn.error);
        if (!turn.note2.isEmpty())
            markdown += QStringLiteral("*\u2194 %1*\n\n").arg(turn.note2);
        if (turn.done && !turn.limit.isEmpty())
            markdown += QStringLiteral("*%1*\n\n").arg(turn.limit);
        markdown += QStringLiteral("---\n\n");
    }
    m_view->showMarkdown(markdown, m_secrets); // the values only in the text, never in addresses
    if (atEnd)
        bar->setValue(bar->maximum());
}

bool AssistantPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_input && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            if (!m_session->isBusy())
                send();
            return true;
        }
        if (key->key() == Qt::Key_Escape && m_session->isBusy()) {
            stop();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace assistant
