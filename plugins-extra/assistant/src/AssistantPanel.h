#pragma once

#include "AssistantSettings.h"
#include "ChatView.h"
#include "ChatSession.h"
#include "ProjectContext.h"
#include "SecretMask.h"
#include "Tools.h"

#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTextBrowser;
class QTimer;
class QToolButton;

namespace wplus {
class PluginHost;
}

namespace assistant {

class McpServer;

// The chat in the side panel: the model, the conversation, the question, what the editor
// sends with it (nothing, the selection, the document) and the project's CLAUDE.md.
class AssistantPanel : public QWidget
{
    Q_OBJECT

public:
    // `settings` belongs to the plugin; `key` gives a provider's API key (nullopt: none).
    AssistantPanel(wplus::PluginHost &host, AssistantSettings &settings,
                   std::function<std::optional<QString>(const Provider &)> key, QWidget *parent = nullptr);

    // The settings changed (another model, the preferences): the lists follow.
    void settingsChanged();
    void focusQuestion();
    void newChat();
    // For tests and voice: asks `question` as if typed.
    void ask(const QString &question);

signals:
    // The user picked another model here.
    void modelChosen();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    // What a revised version would replace: the selection sent, or the whole document.
    struct Target
    {
        QString document;      // its path, or its name when unsaved
        qint64 start = -1;     // bytes of the selection; -1: the whole document
        qint64 end = -1;
        QByteArray bytes;      // the selection's bytes (to see it is still there)
        QString original;      // its text
    };
    struct Turn
    {
        Target target;
        size_t messageStart = 0; // its question's index in m_messages
        QString question; // as typed
        QString note;     // "with the selection of x.cpp"
        QString answer; // as it came: with the placeholders of masked secrets
        QString model;
        QString error;
        QStringList activity; // Claude Code's tool calls
        QString limit;        // Claude Code: the subscription's limit used
        QString note2;        // after the answer: "opened as a comparison"
        bool thinking = false;
        bool done = false;
        int secretsBefore = 0; // the chat's masked secrets before this question
        int secretsAfter = -1; // and after its answer (-1: still going)
    };

    void fillModels();
    void send();
    void stop();
    void insertAnswer();
    // The last answer's code as a comparison with the selection (or the document).
    void compareAnswer();
    // Opens the comparison for `text` replacing `target`; false when the document changed.
    bool propose(const Target &target, const QString &text, const QString &model);
    Target currentTarget() const;
    void render();
    void scheduleRender();
    void updateContext();
    void updateButtons();
    EditorInfo editorInfo(QString *note);
    // Claude Code: what its worker is started with (session, folder, model, effort, prompt).
    ChatRequest claudeCodeRequest();
    // Starts Claude Code's worker before the first question, when it is the current provider.
    void prepareClaudeCode();
    QString documentFolder() const;
    // The user's tools from <plugin data>/tools, read again for each chat.
    void loadUserTools();
    // Runs a tool of the model: its input with the real values, its result masked.
    void runTool(const QString &name, const QJsonObject &input, ToolDone done);
    // `text` masked when the user wants it.
    QString masked(const QString &text);
    // What the model is told about the placeholders (empty without masking).
    QString secretsInstruction() const;

    wplus::PluginHost &m_host;
    AssistantSettings &m_settings;
    std::function<std::optional<QString>(const Provider &)> m_key;
    ChatSession *m_session = nullptr;
    // The conversation as sent; the system prompt stays the same during a chat.
    std::vector<ChatMessage> m_messages;
    std::vector<Turn> m_turns;
    QString m_system;
    // Claude Code keeps the conversation itself: its session, started in the document's folder.
    QString m_claudeSession;
    bool m_claudeStarted = false;
    QString m_claudeDirectory;
    std::vector<ContextFile> m_contextFiles;
    // The secrets replaced in this chat (before the tools: they use it until they are gone).
    SecretMask m_secrets;
    // The tools w+ gives the model (Claude API, Claude Code through the MCP server).
    std::unique_ptr<ToolHost> m_toolHost;
    std::unique_ptr<ToolBox> m_tools;
    McpServer *m_mcp = nullptr;
    QString mcpConfig(); // starts the server when needed; empty when it cannot

    QComboBox *m_model = nullptr;
    QComboBox *m_effort = nullptr;
    QToolButton *m_newChat = nullptr;
    ChatView *m_view = nullptr;
    QLabel *m_context = nullptr;
    QComboBox *m_attach = nullptr;
    QPlainTextEdit *m_input = nullptr;
    QPushButton *m_send = nullptr;
    QPushButton *m_insert = nullptr;
    QPushButton *m_compare = nullptr;
    QTimer *m_renderTimer = nullptr;
};

} // namespace assistant
