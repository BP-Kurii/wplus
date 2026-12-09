#pragma once

#include "AssistantSettings.h"

#include <wplus/PluginApi.h>

#include <QHash>
#include <QObject>
#include <QPointer>

#include <optional>

class QAction;
class QDockWidget;
class QToolButton;

namespace assistant {

class AssistantPanel;

// An AI assistant next to the document: Claude, ChatGPT, Gemini, Ollama and
// OpenAI-compatible servers, the model switched from the status bar, the project's CLAUDE.md
// and AGENTS.md sent along. Not part of w+ (plugins-extra).
class AssistantPlugin : public QObject, public wplus::Plugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID WPLUS_PLUGIN_IID FILE "../assistant.json")
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.assistant"); }
    QString name() const override { return tr("Assistant"); }
    QString description() const override
    {
        return tr("Chat with Claude, ChatGPT, Gemini or a local model (Ollama) about the document; the project's CLAUDE.md is sent along.");
    }
    void initialize(wplus::PluginHost &host) override;
    void shutdown() override;
    wplus::PluginSettingsPage *createSettingsPage(QWidget *parent) override;

private:
    void ensurePanel();
    void showPanel(bool show);
    void fillModelMenu();
    void updateModelButton();
    void reload(); // after the preferences changed
    std::optional<QString> key(const Provider &provider);

    wplus::PluginHost *m_host = nullptr;
    AssistantSettings m_settings;
    QAction *m_toggle = nullptr;
    QAction *m_viewToggle = nullptr; // View > Assistant
    QPointer<QDockWidget> m_dock;
    QPointer<AssistantPanel> m_panel;
    QToolButton *m_modelButton = nullptr; // owned by the status bar
    QHash<QString, QString> m_keys;       // read once per session (the vault asks for its password once)
};

} // namespace assistant
